#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <shellapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <vector>
#include <string>
#include <atomic>
#include <algorithm>
#include <random>
#include "joc_oamd_reader.h"
#include "joc_714_engine.h"
#include "spatial_audio_engine.h"
#include "visualizer_d2d.h"
#include "adm_bwf_engine.h"
#include "iamf_ambisonics_714.h"
#include "joc_objects_engine.h"
#include "resource.h"
#include "i18n.h"
#include "config_ini.h"
#include "ui_dialogs.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/iamf.h>
}

#include "media_artwork.h"
#include "lyrics_engine.h"
#include "video_exporter.h"

static const CLSID CLSID_MMDeviceEnumerator_Local = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const IID   IID_IMMDeviceEnumerator_Local  = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const IID   IID_IAudioClient_Local         = { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const IID   IID_IAudioClient2_Local        = { 0x726778CD, 0xF60A, 0x4EDA, { 0x82, 0xDE, 0xE4, 0x76, 0x10, 0xCD, 0x78, 0xAA } };
static const IID   IID_IAudioRenderClient_Local   = { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const GUID  SUBTYPE_IEEE_FLOAT_Local       = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif
#ifndef KSAUDIO_SPEAKER_7POINT1_SURROUND
#define KSAUDIO_SPEAKER_7POINT1_SURROUND 0x63F
#endif

constexpr UINT WM_APP_YT_FETCH_DONE = WM_APP + 101;
constexpr UINT   WM_APP_JOC_PRELOAD_READY = WM_APP + 102;
constexpr size_t MAX_JOC_RAM_CACHE_BYTES  = 1024ULL * 1024ULL * 1024ULL; // 1 GiB LRU en RAM
constexpr UINT   WM_APP_YT_RESOLVE_LIST_DONE = WM_APP + 103;
constexpr UINT   WM_APP_YT_PROBE_DONE = WM_APP + 104;
constexpr int    MAX_YT_PLAYLIST_IMPORT = 50;
constexpr size_t CACHE_LINE_BYTES = 64;

std::atomic<int>  g_ytCodecPreference{ 0 };
std::atomic<bool> g_isResolvingYtPlaylist{ false };
HWND hComboYtCodec = NULL;
bool g_ytCodecRestartPending = false;
int g_ytCodecRestartIndex = -1;
uint64_t g_ytCodecRestartFrame = 0;
bool g_ytCodecRestartPlaying = false;

struct AudioClientProperties_Local {
    UINT32 cbSize;
    BOOL   bIsOffload;
    int    eCategory;
    UINT32 Options;
};

MIDL_INTERFACE("726778CD-F60A-4EDA-82DE-E47610CD78AA")
IAudioClient2_Local : public IAudioClient {
public:
    virtual HRESULT STDMETHODCALLTYPE IsOffloadCapable(int Category, BOOL* pbOffloadCapable) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetClientProperties(const AudioClientProperties_Local* pProperties) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBufferSizeLimits(const WAVEFORMATEX* pFormat, BOOL bEventDriven,
                                                          REFERENCE_TIME* phnsMinBufferDuration, REFERENCE_TIME* phnsMaxBufferDuration) = 0;
};

using FnAvSetMmThreadCharacteristicsW   = HANDLE(WINAPI*)(LPCWSTR TaskName, LPDWORD TaskIndex);
using FnAvRevertMmThreadCharacteristics = BOOL(WINAPI*)(HANDLE AvrtHandle);

constexpr float PI = 3.14159265358979323846f;
constexpr float DEG2RAD = PI / 180.0f;
constexpr int DELAY_BUFFER_SIZE = 512;
constexpr int DELAY_MASK = DELAY_BUFFER_SIZE - 1;
constexpr int MAX_LOGICAL_CHANNELS = 12;
constexpr size_t RING_CAPACITY_FRAMES = 65536;
static_assert((RING_CAPACITY_FRAMES & (RING_CAPACITY_FRAMES - 1)) == 0, "RING_CAPACITY_FRAMES debe ser potencia de dos");

enum WasapiSessionState {
    WASAPI_STATE_STOPPED  = 0,
    WASAPI_STATE_STARTING = 1,
    WASAPI_STATE_READY    = 2,
    WASAPI_STATE_STOPPING = 3,
    WASAPI_STATE_FAILED   = 4
};

enum IamfProfileMode {
    IAMF_PROF_AUTO = 0,
    IAMF_PROF_51   = 1,
    IAMF_PROF_512  = 2,
    IAMF_PROF_514  = 3,
    IAMF_PROF_71   = 4,
    IAMF_PROF_712  = 5,
    IAMF_PROF_714  = 6
};

std::atomic<bool> g_isProbingYtFormats{ false };
std::atomic<bool> g_showingYtProbeOutput{ false };
std::atomic<int>  g_sourceNativeProfile{ IAMF_PROF_51 };
std::atomic<int>  g_activeOutputProfile{ IAMF_PROF_51 };

struct ChannelRoute {
    int   sourceIndex = -1;
    int   destinationIndex = -1;
    float gain = 1.0f;
    bool  enabled = false;
};

struct SpatialObjectSlot {
    int   objectId = -1;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float gain = 1.0f;
    bool  active = false;
};

struct SpatialScene {
    float bedSamples[MAX_LOGICAL_CHANNELS] = { 0.0f };
    SpatialObjectSlot objects[16];
    int activeObjectCount = 0;

    void Clear() {
        std::fill(bedSamples, bedSamples + MAX_LOGICAL_CHANNELS, 0.0f);
        activeObjectCount = 0;
        for (auto& o : objects) o.active = false;
    }
};

const float ANGLES_ITU_51[12]    = { -30.0f, 30.0f, 0.0f, 0.0f, -110.0f, 110.0f, -150.0f, 150.0f, -45.0f, 45.0f, -135.0f, 135.0f };
const float ANGLES_ITU_71[12]    = { -30.0f, 30.0f, 0.0f, 0.0f,  -90.0f,  90.0f, -145.0f, 145.0f, -45.0f, 45.0f, -135.0f, 135.0f };
const float ANGLES_SQUARE_51[12] = { -45.0f, 45.0f, 0.0f, 0.0f, -135.0f, 135.0f, -155.0f, 155.0f, -45.0f, 45.0f, -135.0f, 135.0f };
const float ANGLES_SQUARE_71[12] = { -45.0f, 45.0f, 0.0f, 0.0f,  -90.0f,  90.0f, -135.0f, 135.0f, -45.0f, 45.0f, -135.0f, 135.0f };

inline bool IsCeilingChannel(int ch) { return (ch >= 8 && ch <= 11); }
inline bool IsTwoTopProfile(int profile) { return (profile == IAMF_PROF_512 || profile == IAMF_PROF_712); }

inline float GetSpeakerAngle(int ch, int layoutMode, int activeProfile) {
    if (ch < 0 || ch >= MAX_LOGICAL_CHANNELS) return 0.0f;
    if ((ch == 8 || ch == 9) && IsTwoTopProfile(activeProfile)) {
        return (ch == 8) ? -90.0f : 90.0f;
    }
    bool hasBackBed = (activeProfile == IAMF_PROF_71 || activeProfile == IAMF_PROF_712 || activeProfile == IAMF_PROF_714);
    if (layoutMode == 1) return hasBackBed ? ANGLES_SQUARE_71[ch] : ANGLES_SQUARE_51[ch];
    return hasBackBed ? ANGLES_ITU_71[ch] : ANGLES_ITU_51[ch];
}

inline bool IsChannelActiveInProfile(int ch, int profile, int rawChannels) {
    if (rawChannels == 1) return (ch == 2);
    if (rawChannels == 2) return (ch == 0 || ch == 1);
    switch (profile) {
        case IAMF_PROF_51:  return (ch >= 0 && ch <= 5);
        case IAMF_PROF_512: return (ch >= 0 && ch <= 5) || (ch == 8 || ch == 9);
        case IAMF_PROF_514: return (ch >= 0 && ch <= 5) || (ch >= 8 && ch <= 11);
        case IAMF_PROF_71:  return (ch >= 0 && ch <= 7);
        case IAMF_PROF_712: return (ch >= 0 && ch <= 9);
        case IAMF_PROF_714: return (ch >= 0 && ch <= 11);
        default:            return (ch < rawChannels);
    }
}

const wchar_t* GetProfileDisplayName(int profile) {
    switch (profile) {
        case IAMF_PROF_51:  return L"5.1";
        case IAMF_PROF_512: return L"5.1.2";
        case IAMF_PROF_514: return L"5.1.4";
        case IAMF_PROF_71:  return L"7.1";
        case IAMF_PROF_712: return L"7.1.2";
        case IAMF_PROF_714: return L"7.1.4";
        default:            return L"Auto";
    }
}

inline int MapAvChannelIdToLogicalBus(enum AVChannel id) {
    switch (id) {
        case AV_CHAN_FRONT_LEFT:            return 0;
        case AV_CHAN_FRONT_RIGHT:           return 1;
        case AV_CHAN_FRONT_CENTER:          return 2;
        case AV_CHAN_LOW_FREQUENCY:         return 3;
        case AV_CHAN_SIDE_LEFT:             return 4;
        case AV_CHAN_SIDE_RIGHT:            return 5;
        case AV_CHAN_BACK_LEFT:             return 6;
        case AV_CHAN_BACK_RIGHT:            return 7;
        case AV_CHAN_TOP_FRONT_LEFT:        return 8;
        case AV_CHAN_TOP_FRONT_RIGHT:       return 9;
        case AV_CHAN_TOP_BACK_LEFT:         return 10;
        case AV_CHAN_TOP_BACK_RIGHT:        return 11;
        case AV_CHAN_TOP_SIDE_LEFT:         return 8;
        case AV_CHAN_TOP_SIDE_RIGHT:        return 9;
        case AV_CHAN_SURROUND_DIRECT_LEFT:  return 4;
        case AV_CHAN_SURROUND_DIRECT_RIGHT: return 5;
        default:                            return -1;
    }
}

std::string WideToUtf8(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int sz = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), NULL, 0, NULL, NULL);
    std::string res(sz, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()), &res[0], sz, NULL, NULL);
    return res;
}

std::wstring Utf8ToWide(const std::string& str) {
    if (str.empty()) return L"";
    int sz = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), NULL, 0);
    std::wstring res(sz, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), &res[0], sz);
    return res;
}

std::wstring ConsoleOutToWide(const std::string& str) {
    if (str.empty()) return L"";
    int sz = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, str.c_str(),
                                 static_cast<int>(str.size()), NULL, 0);
    UINT cp = (sz > 0) ? CP_UTF8 : CP_ACP;
    if (sz <= 0) sz = MultiByteToWideChar(cp, 0, str.c_str(), static_cast<int>(str.size()), NULL, 0);
    if (sz <= 0) return L"";
    std::wstring res(static_cast<size_t>(sz), L'\0');
    MultiByteToWideChar(cp, 0, str.c_str(), static_cast<int>(str.size()), &res[0], sz);
    return res;
}

struct YtDiskCacheUtils {
    static constexpr uint64_t MAX_YT_DISK_BYTES = 2ULL * 1024ULL * 1024ULL * 1024ULL;

    static std::wstring GetCacheDir() {
        wchar_t tmp[MAX_PATH] = L"";
        DWORD len = GetTempPathW(MAX_PATH, tmp);
        if (len == 0 || len >= MAX_PATH) return L"";
        std::wstring dir = std::wstring(tmp) + L"Monitor360_YtCache";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    static std::wstring ExtractVideoIdFromUrl(const std::wstring& url) {
        size_t p = url.find(L"v=");
        if (p != std::wstring::npos) {
            p += 2;
            size_t end = url.find_first_of(L"&?#/", p);
            return url.substr(p, (end != std::wstring::npos) ? (end - p) : std::wstring::npos);
        }
        p = url.find(L"youtu.be/");
        if (p != std::wstring::npos) {
            p += 9;
            size_t end = url.find_first_of(L"&?#/", p);
            return url.substr(p, (end != std::wstring::npos) ? (end - p) : std::wstring::npos);
        }
        return L"";
    }

    static bool FormatIdMatches(const std::wstring& id, const wchar_t* baseId) {
        size_t len = std::wcslen(baseId);
        if (id.size() < len || id.compare(0, len, baseId) != 0) return false;
        return id.size() == len || id[len] == L'-';
    }

    static std::wstring FindCachedFile(const std::wstring& videoId, int codecPref,
                                      bool avoidDrc,
                                      std::wstring& outFoundFmtId) {
        outFoundFmtId.clear();
        if (videoId.empty()) return L"";
        std::wstring dir = GetCacheDir();
        if (dir.empty()) return L"";

        std::wstring prefix = L"yt_" + videoId + L"_";
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\" + prefix + L"*.*").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return L"";

        struct Candidate { std::wstring fmtId; std::wstring path; bool isDedicated; };
        std::vector<Candidate> found;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring fn = fd.cFileName;
            if ((fn.size() >= 5 && _wcsicmp(fn.c_str() + fn.size() - 5, L".part") == 0) ||
                (fn.size() >= 5 && _wcsicmp(fn.c_str() + fn.size() - 5, L".ytdl") == 0) ||
                (fn.size() >= 5 && _wcsicmp(fn.c_str() + fn.size() - 5, L".meta") == 0) ||
                (fn.size() >= 4 && _wcsicmp(fn.c_str() + fn.size() - 4, L".ini")  == 0)) continue;
            size_t dot = fn.find_last_of(L'.');
            if (dot == std::wstring::npos || dot <= prefix.size()) continue;
            bool isDed = (fn.size() >= 7 && _wcsicmp(fn.c_str() + fn.size() - 7, L".m360yt") == 0);
            found.push_back({ fn.substr(prefix.size(), dot - prefix.size()), dir + L"\\" + fn, isDed });
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
        if (found.empty()) return L"";

        std::vector<const wchar_t*> priority;
        if (codecPref == 1) priority = { L"773" };
        else if (codecPref == 2) priority = { L"328", L"380" };
        else if (codecPref == 3) priority = { L"251", L"140" };
        else priority = { L"773", L"328", L"380", L"258", L"256", L"251", L"140" };

        for (const wchar_t* wanted : priority) {
            const Candidate* best = nullptr;
            for (const auto& candidate : found) {
                if (!FormatIdMatches(candidate.fmtId, wanted)) continue;
                bool isDrc = candidate.fmtId.find(L"drc") != std::wstring::npos;
                bool bestIsDrc = best ? (best->fmtId.find(L"drc") != std::wstring::npos) : false;
                if (!best) {
                    best = &candidate;
                } else if (avoidDrc && !isDrc && bestIsDrc) {
                    best = &candidate;
                } else if ((!avoidDrc || isDrc == bestIsDrc) && candidate.isDedicated && !best->isDedicated) {
                    best = &candidate;
                }
            }
            if (best) {
                outFoundFmtId = best->fmtId;
                return best->path;
            }
        }
        return L"";
    }

    static std::wstring ConvertToDedicatedExtension(const std::wstring& downloadedPath,
                                                    const std::wstring& videoId,
                                                    const std::wstring& formatId) {
        if (downloadedPath.empty() || videoId.empty() || formatId.empty()) return downloadedPath;
        if (downloadedPath.size() >= 7 &&
            _wcsicmp(downloadedPath.c_str() + downloadedPath.size() - 7, L".m360yt") == 0) {
            return downloadedPath;
        }
        std::wstring dir = GetCacheDir();
        if (dir.empty()) return downloadedPath;
        std::wstring target = dir + L"\\yt_" + videoId + L"_" + formatId + L".m360yt";
        if (MoveFileExW(downloadedPath.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            return target;
        }
        return downloadedPath;
    }

    static void EnforceDiskBudget(const std::wstring& keepFilePath) {
        std::wstring dir = GetCacheDir();
        if (dir.empty()) return;

        struct Entry { std::wstring path; uint64_t size; uint64_t writeTime; };
        std::vector<Entry> files;
        uint64_t totalBytes = 0;
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\yt_*.*").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring path = dir + L"\\" + fd.cFileName;
            uint64_t size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            uint64_t writeTime = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                                 fd.ftLastWriteTime.dwLowDateTime;
            files.push_back({ path, size, writeTime });
            totalBytes += size;
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        if (totalBytes <= MAX_YT_DISK_BYTES) return;
        std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) {
            return a.writeTime < b.writeTime;
        });
        for (const auto& file : files) {
            if (totalBytes <= MAX_YT_DISK_BYTES) break;
            if (_wcsicmp(file.path.c_str(), keepFilePath.c_str()) == 0) continue;
            if (DeleteFileW(file.path.c_str())) {
                totalBytes = (totalBytes > file.size) ? (totalBytes - file.size) : 0;
            }
        }
    }
};

static std::string TrimAscii(const std::string& value);

struct YtFormatRegistry {
    static constexpr int64_t META_TTL_SECONDS = 24LL * 3600LL;

    struct Record {
        bool valid = false;
        bool hasFullList = false;
        bool has773 = false;
        bool has328 = false;
        bool has251 = false;
        bool knownNo773 = false;
        bool knownNo328 = false;
    };

    static std::wstring BuildMetaPath(const std::wstring& videoId) {
        if (videoId.empty()) return L"";
        std::wstring dir = YtDiskCacheUtils::GetCacheDir();
        return dir.empty() ? L"" : (dir + L"\\yt_" + videoId + L".meta");
    }

    static Record Load(const std::wstring& videoId) {
        Record record{};
        std::wstring path = BuildMetaPath(videoId);
        if (path.empty()) return record;
        FILE* file = _wfopen(path.c_str(), L"rb");
        if (!file) return record;
        char buffer[512] = {};
        size_t bytesRead = std::fread(buffer, 1, sizeof(buffer) - 1, file);
        std::fclose(file);
        if (bytesRead == 0) return record;

        int64_t savedTimestamp = 0;
        int full = 0, has773 = 0, has328 = 0, has251 = 0, no773 = 0, no328 = 0;
        if (std::sscanf(buffer, "ts=%lld;full=%d;773=%d;328=%d;251=%d;no773=%d;no328=%d",
                        &savedTimestamp, &full, &has773, &has328, &has251, &no773, &no328) >= 7) {
            int64_t now = static_cast<int64_t>(std::time(nullptr));
            if (now >= savedTimestamp && (now - savedTimestamp) <= META_TTL_SECONDS) {
                record.valid = true;
                record.hasFullList = full != 0;
                record.has773 = has773 != 0;
                record.has328 = has328 != 0;
                record.has251 = has251 != 0;
                record.knownNo773 = no773 != 0;
                record.knownNo328 = no328 != 0;
            }
        }
        return record;
    }

    static void Save(const std::wstring& videoId, const Record& record) {
        std::wstring path = BuildMetaPath(videoId);
        if (path.empty()) return;
        FILE* file = _wfopen(path.c_str(), L"wb");
        if (!file) return;
        int64_t now = static_cast<int64_t>(std::time(nullptr));
        std::fprintf(file, "ts=%lld;full=%d;773=%d;328=%d;251=%d;no773=%d;no328=%d\n",
                     static_cast<long long>(now),
                     record.hasFullList ? 1 : 0,
                     record.has773 ? 1 : 0,
                     record.has328 ? 1 : 0,
                     record.has251 ? 1 : 0,
                     record.knownNo773 ? 1 : 0,
                     record.knownNo328 ? 1 : 0);
        std::fclose(file);
    }

    static void SaveFromFormatIdCsv(const std::wstring& videoId, const std::string& csvIds) {
        if (videoId.empty() || csvIds.empty()) return;
        Record record{};
        record.valid = true;
        record.hasFullList = true;
        size_t pos = 0;
        while (pos <= csvIds.size()) {
            size_t comma = csvIds.find(',', pos);
            std::string token = TrimAscii(comma == std::string::npos
                ? csvIds.substr(pos) : csvIds.substr(pos, comma - pos));
            if (!token.empty()) {
                std::wstring wideToken = ConsoleOutToWide(token);
                if (YtDiskCacheUtils::FormatIdMatches(wideToken, L"773")) record.has773 = true;
                if (YtDiskCacheUtils::FormatIdMatches(wideToken, L"328") ||
                    YtDiskCacheUtils::FormatIdMatches(wideToken, L"380")) record.has328 = true;
                if (YtDiskCacheUtils::FormatIdMatches(wideToken, L"251") ||
                    YtDiskCacheUtils::FormatIdMatches(wideToken, L"140")) record.has251 = true;
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        record.knownNo773 = !record.has773;
        record.knownNo328 = !record.has328;
        Save(videoId, record);
    }

    static void MarkMissingFormat(const std::wstring& videoId, int codecPref) {
        if (videoId.empty()) return;
        Record record = Load(videoId);
        if (record.valid && record.hasFullList &&
            ((codecPref == 1 && record.has773) ||
             (codecPref == 2 && record.has328) ||
             (codecPref == 3 && record.has251))) {
            return;
        }
        record.valid = true;
        if (codecPref == 1) {
            record.has773 = false;
            record.knownNo773 = true;
        } else if (codecPref == 2) {
            record.has328 = false;
            record.knownNo328 = true;
        } else if (codecPref == 3) {
            record.has251 = false;
        }
        Save(videoId, record);
    }
};

std::wstring BuildYtDownloadFormatExpr(int codecPref, bool avoidDrc) {
    const wchar_t* iamfChain = L"773/best[format_id^=773]";
    const wchar_t* ec3Chain = avoidDrc
        ? L"328/best[format_id^=328][format_id!*=-drc]/best[format_id^=328]/380/best[format_id^=380]"
        : L"328/best[format_id^=328]/380/best[format_id^=380]";
    const wchar_t* opusChain = avoidDrc
        ? L"251/best[format_id^=251][format_id!*=-drc]/best[format_id^=251]/140/bestaudio/best"
        : L"251/best[format_id^=251]/140/bestaudio/best";
    if (codecPref == 1) return std::wstring(iamfChain);
    if (codecPref == 2) return std::wstring(ec3Chain);
    if (codecPref == 3) return std::wstring(opusChain);
    return std::wstring(iamfChain) + L"/" + ec3Chain + L"/258/256/" + opusChain;
}

struct PlaylistItem {
    std::wstring title;
    std::wstring sourcePathOrUrl;
    std::wstring ytVideoId;
    bool isYouTubeUrl = false;
    bool ytKnownNo773 = false;
    bool ytKnownNo328 = false;
    bool ytPreloadAttempted[4] = { false, false, false, false };
    std::shared_ptr<Joc714TrackCache> joc714Cache;
    std::shared_ptr<JocObjTrackCache> jocObjCache;
    uint64_t jocLastUsedSeq = 0;
    bool jocPreloadAttempted = false;
};

struct AsyncJocPreloadResult {
    int targetPlaylistIndex = -1;
    std::wstring sourcePath;
    std::shared_ptr<Joc714TrackCache> cache;
};

struct AsyncYouTubeDownloadResult {
    int targetPlaylistIndex = -1;
    int requestedCodecPref = 0;
    uint64_t resumeFrame = 0;
    bool startPlaybackOnReady = false;
    bool success = false;
    bool wasCancelled = false;
    std::wstring videoId;
    std::wstring downloadedFormatId;
    std::wstring localFilePath;
    std::wstring errorSummary;
};

struct ResolvedYtEntry {
    std::wstring title;
    std::wstring url;
    std::wstring videoId;
};

struct AsyncYtResolveResult {
    bool playIfIdle = true;
    std::vector<ResolvedYtEntry> entries;
};

std::vector<PlaylistItem> g_playlist;
std::wstring g_activeYtFormatId = L"";
std::wstring g_activeYtLocalFile = L"";
std::mutex g_ytLiveStatusMtx;
std::wstring g_ytLiveStatusText = L"";
std::wstring g_ytDownloadingFmtId = L"";
std::atomic<int> g_ytDownloadingIdx{ -1 };
std::atomic<int> g_ytDownloadPct{ -1 };
std::atomic<bool> g_cancelActiveYtDownload{ false };

void SetYtLiveStatus(const std::wstring& msg) {
    std::lock_guard<std::mutex> lock(g_ytLiveStatusMtx);
    g_ytLiveStatusText = msg;
}

std::wstring GetYtLiveStatus() {
    std::lock_guard<std::mutex> lock(g_ytLiveStatusMtx);
    return g_ytLiveStatusText;
}
int g_currentPlaylistIndex = -1;
std::atomic<bool> g_trackFinishedTrigger{ false };
std::atomic<bool> g_isFetchingYouTube{ false };
std::atomic<bool>     g_isPreparingJocPreload{ false };
std::atomic<uint64_t> g_jocLruClock{ 1 };
std::atomic<uint64_t> g_wasapiUnderruns{ 0 };
std::atomic<uint32_t> g_lastBufferFillPct{ 0 };
std::atomic<int>      g_wasapiState{ WASAPI_STATE_STOPPED };
std::atomic<bool>     g_wasapiDeviceInvalidated{ false };
std::atomic<bool> g_wasapiInCallback{ false };
std::atomic<bool>     g_spatialCapsAvailable{ false };
std::atomic<uint32_t> g_spatialNativeSampleRate{ 48000 };
std::atomic<bool>     g_spatialAudioActive{ false };
std::atomic<bool>     g_spatialDynamicMode{ false };

// =========================================================================
// MÓDULO 1: RING BUFFER SPSC CON EPOCH COORDINADA ENTRE PRODUCTOR Y CONSUMIDOR
// =========================================================================
struct SpscAudioRingBuffer {
    std::vector<float> storage;
    size_t capacityFrames = RING_CAPACITY_FRAMES;
    uint32_t channels = MAX_LOGICAL_CHANNELS;

    alignas(CACHE_LINE_BYTES) std::atomic<size_t> writeFrames{ 0 };
    alignas(CACHE_LINE_BYTES) std::atomic<size_t> readFrames{ 0 };
    alignas(CACHE_LINE_BYTES) std::atomic<uint64_t> producerEpoch{ 0 };
    alignas(CACHE_LINE_BYTES) std::atomic<uint64_t> consumerAckEpoch{ 0 };
    alignas(CACHE_LINE_BYTES) std::atomic<bool> flushingRequested{ false };
    alignas(CACHE_LINE_BYTES) std::atomic<bool> streamEof{ false };

    void Allocate(uint32_t chCount) {
        channels = std::clamp<uint32_t>(chCount, 1, MAX_LOGICAL_CHANNELS);
        storage.assign(capacityFrames * channels, 0.0f);
        ForceResetOnOpen();
    }

    void ForceResetOnOpen() {
        flushingRequested.store(false, std::memory_order_relaxed);
        writeFrames.store(0, std::memory_order_relaxed);
        readFrames.store(0, std::memory_order_relaxed);
        streamEof.store(false, std::memory_order_relaxed);
        uint64_t nextEp = producerEpoch.load(std::memory_order_relaxed) + 1;
        producerEpoch.store(nextEp, std::memory_order_release);
        consumerAckEpoch.store(nextEp, std::memory_order_release);
    }

    // Solicita vaciado seguro: el consumidor confirma el epoch antes de que el productor escriba el nuevo epoch
    void BeginCoordinatedFlush() {
        uint64_t curEp = producerEpoch.load(std::memory_order_acquire);
        flushingRequested.store(true, std::memory_order_release);
        for (int i = 0; i < 40; ++i) {
            if (consumerAckEpoch.load(std::memory_order_acquire) == curEp) break;
            Sleep(1);
        }
        writeFrames.store(0, std::memory_order_relaxed);
        readFrames.store(0, std::memory_order_relaxed);
        streamEof.store(false, std::memory_order_relaxed);
        producerEpoch.store(curEp + 1, std::memory_order_release);
        flushingRequested.store(false, std::memory_order_release);
    }

    size_t AvailableToRead() const {
        size_t w = writeFrames.load(std::memory_order_acquire);
        size_t r = readFrames.load(std::memory_order_acquire);
        return (w >= r) ? (w - r) : 0;
    }

    size_t AvailableToWrite() const {
        size_t w = writeFrames.load(std::memory_order_relaxed);
        size_t r = readFrames.load(std::memory_order_acquire);
        size_t used = (w >= r) ? (w - r) : 0;
        return (capacityFrames > used + 1) ? (capacityFrames - 1 - used) : 0;
    }

    size_t WriteFrames(const float* srcInterleaved, size_t framesToWrite, uint64_t expectedEpoch) {
        if (flushingRequested.load(std::memory_order_acquire)) return 0;
        if (producerEpoch.load(std::memory_order_acquire) != expectedEpoch) return 0;

        size_t freeSpace = AvailableToWrite();
        size_t toPush = std::min<size_t>(framesToWrite, freeSpace);
        if (toPush == 0) return 0;

        size_t w = writeFrames.load(std::memory_order_relaxed);
        size_t mask = capacityFrames - 1;

        for (size_t f = 0; f < toPush; ++f) {
            size_t slot = (w + f) & mask;
            std::memcpy(&storage[slot * channels], srcInterleaved + f * channels, channels * sizeof(float));
        }

        writeFrames.store(w + toPush, std::memory_order_release);
        return toPush;
    }

    size_t ReadFrames(float* dstInterleaved, size_t framesToRead, bool& outEofEmpty, bool isPlayingActive) {
        outEofEmpty = false;
        uint64_t pEp = producerEpoch.load(std::memory_order_acquire);
        consumerAckEpoch.store(pEp, std::memory_order_release);

        if (flushingRequested.load(std::memory_order_acquire)) {
            std::fill(dstInterleaved, dstInterleaved + framesToRead * channels, 0.0f);
            return 0;
        }

        size_t w = writeFrames.load(std::memory_order_acquire);
        size_t r = readFrames.load(std::memory_order_relaxed);
        size_t avail = (w >= r) ? (w - r) : 0;
        size_t toPop = std::min<size_t>(framesToRead, avail);
        size_t mask = capacityFrames - 1;

        for (size_t f = 0; f < toPop; ++f) {
            size_t slot = (r + f) & mask;
            std::memcpy(dstInterleaved + f * channels, &storage[slot * channels], channels * sizeof(float));
        }

        readFrames.store(r + toPop, std::memory_order_release);

        if (toPop < framesToRead) {
            std::fill(dstInterleaved + toPop * channels, dstInterleaved + framesToRead * channels, 0.0f);
            if (streamEof.load(std::memory_order_acquire) && AvailableToRead() == 0) {
                outEofEmpty = true;
            } else if (isPlayingActive) {
  		  g_wasapiUnderruns.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return toPop;
    }
};

SpscAudioRingBuffer g_ringBuffer;
OamdLiveSyncBuffer g_oamdSync;
std::atomic<bool>  g_hasLiveOamdObjects{ false };
Joc714RamEngine   g_joc714Engine;
AdmBwfEngine      g_admEngine;
std::atomic<bool> g_wasapiRunningAdmMode{ false };
std::atomic<bool> g_admNativeSpatialActive{ false };
JocObjectsEngine  g_jocObjEngine;
std::atomic<bool> g_wasapiRunningJocObjMode{ false };
std::atomic<bool> g_jocObjNativeSpatialActive{ false };
// 0 = Desactivado (Cama 5.1 FFmpeg), 1 = Cavern 2.1 (Separacion), 2 = OpenJOC (Agudos SPX)
std::atomic<int> g_jocMode{ 0 };
inline JocBackendType GetSelectedJocBackend() {
    return (g_jocMode.load(std::memory_order_acquire) == 2) ? JOC_BACKEND_OPENJOC : JOC_BACKEND_CAVERN;
}
std::atomic<bool> g_joc714Buffering{ false };

// =========================================================================
// MÓDULO 2: METADATOS IAMF & DECODER CON RUTAS COMPLETAS (MAX_LOGICAL_CHANNELS)
// =========================================================================
static uint64_t ReadLeb128(const uint8_t* data, size_t len, size_t& pos) {
    uint64_t val = 0;
    int shift = 0;
    while (pos < len && shift < 56) {
        uint8_t byte = data[pos++];
        val |= static_cast<uint64_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0) break;
        shift += 7;
    }
    return val;
}

int ParseIamfLoudspeakerLayoutFromBuffer(const uint8_t* data, size_t len, bool& outHasIamfSignature, bool& outHasJocSignaling) {
    outHasIamfSignature = false;
    outHasJocSignaling = false;
    if (!data || len < 16) return -1;

    for (size_t i = 4; i + 8 < len; ++i) {
        if (std::memcmp(&data[i], "iamf", 4) == 0) outHasIamfSignature = true;
        if (std::memcmp(&data[i], "dec3", 4) == 0) {
            uint32_t boxSize = (static_cast<uint32_t>(data[i - 4]) << 24) |
                               (static_cast<uint32_t>(data[i - 3]) << 16) |
                               (static_cast<uint32_t>(data[i - 2]) << 8)  |
                                static_cast<uint32_t>(data[i - 1]);
            size_t boxStart = i - 4;
            if (boxSize >= 13 && boxStart + boxSize <= len) {
                size_t boxEnd = boxStart + boxSize;
                size_t p = boxStart + 8; // Tras size + 'dec3'
                if (p + 2 <= boxEnd) {
                    int numIndSub = (data[p + 1] & 0x07) + 1;
                    p += 2;
                    bool validWalk = true;
                    for (int s = 0; s < numIndSub; ++s) {
                        if (p + 3 > boxEnd) { validWalk = false; break; }
                        uint8_t numDepSub = (data[p + 2] >> 1) & 0x0F;
                        p += (numDepSub > 0) ? 4 : 3;
                    }
                    // Solo existe JOC si sobran al menos 2 bytes reales de extension tras los sub-flujos
                    if (validWalk && p + 2 <= boxEnd) {
                        bool flagExtA = (data[p] & 0x01) != 0;
                        uint8_t complexityIdx = data[p + 1];
                        if (flagExtA && complexityIdx > 0) {
                            outHasJocSignaling = true;
                        }
                    }
                }
            }
        }
        if (std::memcmp(&data[i], "iacb", 4) == 0) {
            outHasIamfSignature = true;
            uint32_t boxSize = (static_cast<uint32_t>(data[i - 4]) << 24) |
                               (static_cast<uint32_t>(data[i - 3]) << 16) |
                               (static_cast<uint32_t>(data[i - 2]) << 8)  |
                                static_cast<uint32_t>(data[i - 1]);
            size_t boxStart = i - 4;
            size_t boxEnd = (boxSize >= 12 && boxStart + boxSize <= len) ? (boxStart + boxSize) : std::min<size_t>(len, i + 1024);

            size_t p = i + 5;
            while (p + 2 < boxEnd) {
                uint8_t obuHeader = data[p++];
                uint8_t obuType = (obuHeader >> 3) & 0x1F;
                bool hasExt = (obuHeader & 0x02) != 0;
                if (hasExt && p < boxEnd) p++;

                uint64_t obuSize = ReadLeb128(data, boxEnd, p);
                if (obuSize == 0 || p + obuSize > boxEnd) break;

                size_t payloadEnd = p + static_cast<size_t>(obuSize);
                if (obuType == 2) {
                    size_t q = p;
                    ReadLeb128(data, payloadEnd, q);
                    if (q < payloadEnd) {
                        uint8_t elemType = (data[q++] >> 5) & 0x07;
                        ReadLeb128(data, payloadEnd, q);
                        uint64_t numSubstreams = ReadLeb128(data, payloadEnd, q);
                        for (uint64_t s = 0; s < numSubstreams && q < payloadEnd; ++s) {
                            ReadLeb128(data, payloadEnd, q);
                        }
                        uint64_t numParams = ReadLeb128(data, payloadEnd, q);
                        for (uint64_t pr = 0; pr < numParams && q < payloadEnd; ++pr) {
                            uint64_t paramType = ReadLeb128(data, payloadEnd, q);
                            if (paramType == 1 || paramType == 2) q += 4;
                        }
                        if (elemType == 0 && q < payloadEnd) {
                            uint8_t numLayers = (data[q++] >> 5) & 0x07;
                            int highestLayout = -1;
                            for (uint8_t l = 0; l < numLayers && q + 2 < payloadEnd; ++l) {
                                uint8_t layerFlags = data[q++];
                                int layoutCode = (layerFlags >> 4) & 0x0F;
                                bool hasReconGain = (layerFlags & 0x04) != 0;
                                q += 2;
                                if (hasReconGain && q < payloadEnd) q++;
                                if (layoutCode >= 2 && layoutCode <= 8) highestLayout = layoutCode;
                            }
                            if (highestLayout >= 2) return highestLayout;
                        }
                    }
                }
                p = payloadEnd;
            }
        }
    }
    return -1;
}

struct SubStreamDecoder {
    int              streamIdx = -1;
    int              iamfElementIdx = 0;
    bool             isAmbisonicsScene = false;
    int              ambisonicsAcnIdx = -1;
    AVCodecContext*  codecCtx = nullptr;
    SwrContext*      swrCtx = nullptr;
    uint32_t         subChannels = 1;
    std::vector<float> fifo;
    size_t           readFrames = 0;
    ChannelRoute     routes[MAX_LOGICAL_CHANNELS];

    void ClearRoutes() {
        for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
            routes[c] = { c, -1, 1.0f, false };
        }
    }
};

struct IamfStreamMeta {
    int streamIdx;
    int elemIdx;
    bool isScene;
};

struct AudioDecoder {
    CRITICAL_SECTION lock;
    AVFormatContext* fmtCtx = nullptr;
    AVPacket*        pkt = nullptr;
    AVFrame*         frame = nullptr;

    std::vector<SubStreamDecoder> subStreams;
    AmbisonicsDecoder714 ambiDecoder;
    bool             isIamfMultiStream = false;
    bool             isIamfAmbisonics = false;
    bool             hasExplicitChannelLayout = false;
    bool             hasIamfBoxInFile = false;
    bool             hasEac3Codec = false;
    bool             hasJocSignaling = false;
    int              detectedObuLayoutCode = -1;
    int              iamfAudioElementCount = 0;
    int              iamfMixPresentationCount = 0;
    int              ambisonicsChCount = 0;
    int              totalRawChannels = 2;
    int              stereoPairCount = 0;
    int              monoCount = 0;
    int              effectiveProfile = IAMF_PROF_51;

    uint32_t         channels = 2;
    uint32_t         sampleRate = 48000;
    uint32_t         forceSampleRate = 0;
    uint64_t         totalFrames = 0;
    std::string      codecShortName = "";
    std::string      codecLongName = "";
    int64_t          streamBitRate = 0;
    bool             iamfStereoOnlyWarning = false;
    std::wstring     codecSummary = L"";
    std::wstring     iamfStatusReport = L"";
    std::wstring     dolbyStatusReport = L"";

    bool             eofReached = false;
    int64_t oamdFallbackSampleCursor = 0;
    std::vector<uint8_t> oamdScratchBytes;

    void InitLock() { InitializeCriticalSection(&lock); }
    void DestroyLock() { Close(); DeleteCriticalSection(&lock); }

    void Close() {
        EnterCriticalSection(&lock);
        for (auto& sub : subStreams) {
            if (sub.swrCtx)   swr_free(&sub.swrCtx);
            if (sub.codecCtx) avcodec_free_context(&sub.codecCtx);
        }
        subStreams.clear();
        if (frame)   { av_frame_free(&frame); frame = nullptr; }
        if (pkt)     { av_packet_free(&pkt); pkt = nullptr; }
        if (fmtCtx)  { avformat_close_input(&fmtCtx); fmtCtx = nullptr; }
        eofReached = false;
        isIamfMultiStream = false;
        isIamfAmbisonics = false;
        hasExplicitChannelLayout = false;
        ambisonicsChCount = 0;
        ambiDecoder.Configure(0, false);
        forceSampleRate = 0;
        hasEac3Codec = false;
        hasJocSignaling = false;
        iamfAudioElementCount = 0;
        iamfMixPresentationCount = 0;
        codecShortName.clear();
        codecLongName.clear();
        streamBitRate = 0;
        iamfStereoOnlyWarning = false;
        iamfStatusReport.clear();
        dolbyStatusReport.clear();
        g_oamdSync.Clear();
        g_hasLiveOamdObjects.store(false, std::memory_order_release);
        oamdFallbackSampleCursor = 0;
        LeaveCriticalSection(&lock);
    }

    // Separa IAMF_AUDIO_ELEMENT de IAMF_MIX_PRESENTATION sin mezclar ambos en una colección única
    void CollectIamfStreamsFromFormat(int primaryIdx, std::vector<int>& outIndices,
                                      std::vector<IamfStreamMeta>& outMeta) {
        outIndices.clear();
        outMeta.clear();
        iamfAudioElementCount = 0;
        iamfMixPresentationCount = 0;

        std::vector<IamfStreamMeta> audioElementStreams;
        if (fmtCtx->nb_stream_groups > 0 && fmtCtx->stream_groups) {
            int elemIdx = 0;
            for (unsigned int g = 0; g < fmtCtx->nb_stream_groups; ++g) {
                const AVStreamGroup* grp = fmtCtx->stream_groups[g];
                if (!grp) continue;
                if (grp->type == AV_STREAM_GROUP_PARAMS_IAMF_AUDIO_ELEMENT) {
                    iamfAudioElementCount++;
                    const AVIAMFAudioElement* ae = grp->params.iamf_audio_element;
                    if (ae && ae->audio_element_type == AV_IAMF_AUDIO_ELEMENT_TYPE_CHANNEL &&
                        ae->nb_layers > 0 && ae->layers && detectedObuLayoutCode < 2) {
                        const AVIAMFLayer* topLayer = ae->layers[ae->nb_layers - 1];
                        if (topLayer && topLayer->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) {
                            uint64_t mask = topLayer->ch_layout.u.mask;
                            bool hasBack = (mask & (AV_CH_BACK_LEFT | AV_CH_BACK_RIGHT)) != 0;
                            bool hasTopF = (mask & (AV_CH_TOP_FRONT_LEFT | AV_CH_TOP_FRONT_RIGHT |
                                                    AV_CH_TOP_SIDE_LEFT | AV_CH_TOP_SIDE_RIGHT)) != 0;
                            bool hasTopB = (mask & (AV_CH_TOP_BACK_LEFT | AV_CH_TOP_BACK_RIGHT)) != 0;
                            if (hasBack && hasTopF && hasTopB) detectedObuLayoutCode = 7;
                            else if (hasBack && hasTopF) detectedObuLayoutCode = 6;
                            else if (hasBack) detectedObuLayoutCode = 5;
                            else if (hasTopF && hasTopB) detectedObuLayoutCode = 4;
                            else if (hasTopF) detectedObuLayoutCode = 3;
                            else if (topLayer->ch_layout.nb_channels == 6) detectedObuLayoutCode = 2;
                        }
                    }
                    bool isScene = (grp->params.iamf_audio_element &&
                        grp->params.iamf_audio_element->audio_element_type == AV_IAMF_AUDIO_ELEMENT_TYPE_SCENE);
                    for (unsigned int s = 0; s < grp->nb_streams; ++s) {
                        const AVStream* st = grp->streams[s];
                        if (st && st->codecpar && st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                            int idx = st->index;
                            auto existing = std::find_if(audioElementStreams.begin(), audioElementStreams.end(),
                                [idx](const IamfStreamMeta& meta) { return meta.streamIdx == idx; });
                            if (existing == audioElementStreams.end()) {
                                audioElementStreams.push_back({ idx, elemIdx, isScene });
                            }
                        }
                    }
                    ++elemIdx;
                } else if (grp->type == AV_STREAM_GROUP_PARAMS_IAMF_MIX_PRESENTATION) {
                    iamfMixPresentationCount++;
                }
            }
            if (!audioElementStreams.empty()) {
                for (const auto& meta : audioElementStreams) {
                    outIndices.push_back(meta.streamIdx);
                    outMeta.push_back(meta);
                }
                return;
            }
        }

        AVStream* primarySt = fmtCtx->streams[primaryIdx];
        std::vector<int> fallback;
        int sumCh = 0;
        bool allSmall = true;
        for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
            AVStream* st = fmtCtx->streams[i];
            if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO &&
                st->codecpar->codec_id == primarySt->codecpar->codec_id) {
                int ch = st->codecpar->ch_layout.nb_channels;
                if (ch <= 0 || ch > 2) allSmall = false;
                sumCh += std::max<int>(1, ch);
                fallback.push_back(static_cast<int>(i));
                outMeta.push_back({ static_cast<int>(i), -1, false });
            }
        }

        if (fallback.size() >= 2 && fallback.size() <= 32 && (hasIamfBoxInFile || (allSmall && sumCh >= 4))) {
            outIndices = std::move(fallback);
        } else {
            outMeta.clear();
            outMeta.push_back({ primaryIdx, -1, false });
            outIndices.push_back(primaryIdx);
        }
    }

    void ApplyRoutingProfile(int userSelectedProfile) {
        EnterCriticalSection(&lock);
        if (subStreams.empty()) {
            LeaveCriticalSection(&lock);
            return;
        }

        if (!isIamfMultiStream) {
            SubStreamDecoder& sub = subStreams[0];
            sub.ClearRoutes();

            const AVCodecContext* cCtx = sub.codecCtx;
            bool hasExplicitLayout = (cCtx && cCtx->ch_layout.nb_channels == static_cast<int>(sub.subChannels) &&
                                      (cCtx->ch_layout.order == AV_CHANNEL_ORDER_NATIVE ||
                                       cCtx->ch_layout.order == AV_CHANNEL_ORDER_CUSTOM));
            hasExplicitChannelLayout = hasExplicitLayout;

            int limitSrc = std::min<int>(static_cast<int>(sub.subChannels), MAX_LOGICAL_CHANNELS);
            channels = (limitSrc > 6) ? MAX_LOGICAL_CHANNELS : static_cast<uint32_t>(limitSrc);

            if (sub.subChannels == 1) {
                sub.routes[0] = { 0, 2, 1.0f, true };
                effectiveProfile = IAMF_PROF_51;
            } else if (sub.subChannels == 2) {
                sub.routes[0] = { 0, 0, 1.0f, true };
                sub.routes[1] = { 1, 1, 1.0f, true };
                effectiveProfile = IAMF_PROF_51;
            } else if (hasExplicitLayout) {
                bool hasSide = false, hasTopFront = false, hasTopBack = false;
                for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                    enum AVChannel chId = av_channel_layout_channel_from_index(&cCtx->ch_layout, static_cast<unsigned int>(srcCh));
                    if (chId == AV_CHAN_SIDE_LEFT || chId == AV_CHAN_SIDE_RIGHT ||
                        chId == AV_CHAN_SURROUND_DIRECT_LEFT || chId == AV_CHAN_SURROUND_DIRECT_RIGHT) {
                        hasSide = true;
                    } else if (chId == AV_CHAN_TOP_FRONT_LEFT || chId == AV_CHAN_TOP_FRONT_RIGHT) {
                        hasTopFront = true;
                    } else if (chId == AV_CHAN_TOP_BACK_LEFT || chId == AV_CHAN_TOP_BACK_RIGHT) {
                        hasTopBack = true;
                    }
                }

                bool busUsed[MAX_LOGICAL_CHANNELS] = { false };
                int mappedCount = 0;
                for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                    enum AVChannel chId = av_channel_layout_channel_from_index(&cCtx->ch_layout, static_cast<unsigned int>(srcCh));
                    int dstIdx = -1;
                    switch (chId) {
                        case AV_CHAN_FRONT_LEFT:            dstIdx = 0; break;
                        case AV_CHAN_FRONT_RIGHT:           dstIdx = 1; break;
                        case AV_CHAN_FRONT_CENTER:          dstIdx = 2; break;
                        case AV_CHAN_LOW_FREQUENCY:
                        case AV_CHAN_LOW_FREQUENCY_2:       dstIdx = 3; break;
                        case AV_CHAN_SIDE_LEFT:
                        case AV_CHAN_SURROUND_DIRECT_LEFT:  dstIdx = 4; break;
                        case AV_CHAN_SIDE_RIGHT:
                        case AV_CHAN_SURROUND_DIRECT_RIGHT: dstIdx = 5; break;
                        case AV_CHAN_BACK_LEFT:             dstIdx = hasSide ? 6 : 4; break;
                        case AV_CHAN_BACK_RIGHT:            dstIdx = hasSide ? 7 : 5; break;
                        case AV_CHAN_TOP_FRONT_LEFT:        dstIdx = 8; break;
                        case AV_CHAN_TOP_FRONT_RIGHT:       dstIdx = 9; break;
                        case AV_CHAN_TOP_SIDE_LEFT:         dstIdx = (hasTopFront && !hasTopBack) ? 10 : 8; break;
                        case AV_CHAN_TOP_SIDE_RIGHT:        dstIdx = (hasTopFront && !hasTopBack) ? 11 : 9; break;
                        case AV_CHAN_TOP_BACK_LEFT:         dstIdx = 10; break;
                        case AV_CHAN_TOP_BACK_RIGHT:        dstIdx = 11; break;
                        default:                            dstIdx = MapAvChannelIdToLogicalBus(chId); break;
                    }
                    if (dstIdx >= 0 && dstIdx < MAX_LOGICAL_CHANNELS) {
                        sub.routes[srcCh] = { srcCh, dstIdx, 1.0f, true };
                        busUsed[dstIdx] = true;
                        mappedCount++;
                    }
                }
                if (mappedCount == 0) {
                    for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                        sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                        busUsed[srcCh] = true;
                    }
                }
                bool bedBack = busUsed[6] || busUsed[7];
                bool topF    = busUsed[8] || busUsed[9];
                bool topB    = busUsed[10] || busUsed[11];
                if (bedBack && topF && topB)      effectiveProfile = IAMF_PROF_714;
                else if (bedBack && topF)         effectiveProfile = IAMF_PROF_712;
                else if (bedBack)                 effectiveProfile = IAMF_PROF_71;
                else if (topF && topB)            effectiveProfile = IAMF_PROF_514;
                else if (topF)                    effectiveProfile = IAMF_PROF_512;
                else                              effectiveProfile = IAMF_PROF_51;
            } else {
                // WAV/FLAC simple sin mascara WAVE_FORMAT_EXTENSIBLE: mapeo discreto hasta 12 canales (7.1.4)
                if (limitSrc >= 11) {
                    // 12 ch (7.1.4): L, R, C, LFE, Ls, Rs, Lb, Rb, TopL, TopR, Ltb, Rtb
                    for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                        sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                    }
                    effectiveProfile = IAMF_PROF_714;
                } else if (limitSrc >= 9) {
                    // 10 ch: 7.1.2 si el usuario lo elige, o 5.1.4 por defecto
                    if (userSelectedProfile == IAMF_PROF_712) {
                        for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                            sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                        }
                        effectiveProfile = IAMF_PROF_712;
                    } else {
                        for (int srcCh = 0; srcCh < 6; ++srcCh) sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                        if (limitSrc > 6) sub.routes[6] = { 6, 8,  1.0f, true }; // TopL
                        if (limitSrc > 7) sub.routes[7] = { 7, 9,  1.0f, true }; // TopR
                        if (limitSrc > 8) sub.routes[8] = { 8, 10, 1.0f, true }; // Ltb
                        if (limitSrc > 9) sub.routes[9] = { 9, 11, 1.0f, true }; // Rtb
                        effectiveProfile = IAMF_PROF_514;
                    }
                } else if (limitSrc >= 7) {
                    // 8 ch: 5.1.2 si el usuario lo elige, o 7.1 por defecto
                    if (userSelectedProfile == IAMF_PROF_512) {
                        for (int srcCh = 0; srcCh < 6; ++srcCh) sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                        if (limitSrc > 6) sub.routes[6] = { 6, 8, 1.0f, true }; // TopL
                        if (limitSrc > 7) sub.routes[7] = { 7, 9, 1.0f, true }; // TopR
                        effectiveProfile = IAMF_PROF_512;
                    } else {
                        for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                            sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                        }
                        effectiveProfile = IAMF_PROF_71;
                    }
                } else {
                    for (int srcCh = 0; srcCh < limitSrc; ++srcCh) {
                        sub.routes[srcCh] = { srcCh, srcCh, 1.0f, true };
                    }
                    effectiveProfile = IAMF_PROF_51;
                }
            }

            LeaveCriticalSection(&lock);
            return;
        }

        int channelStereoPairCount = 0;
        int channelMonoCount = 0;
        bool hasChannelElementLfe = false;
        ambisonicsChCount = 0;
        for (auto& sub : subStreams) {
            sub.ClearRoutes();
            if (sub.isAmbisonicsScene) {
                sub.ambisonicsAcnIdx = ambisonicsChCount++;
                continue;
            }
            sub.ambisonicsAcnIdx = -1;
            if (sub.subChannels == 2) ++channelStereoPairCount;
            else if (sub.subChannels == 1) ++channelMonoCount;

            if (sub.codecCtx && sub.codecCtx->ch_layout.nb_channels > 0) {
                for (int c = 0; c < sub.codecCtx->ch_layout.nb_channels; ++c) {
                    if (av_channel_layout_channel_from_index(&sub.codecCtx->ch_layout,
                            static_cast<unsigned int>(c)) == AV_CHAN_LOW_FREQUENCY) {
                        hasChannelElementLfe = true;
                        break;
                    }
                }
            }
        }
        hasChannelElementLfe = hasChannelElementLfe || channelMonoCount >= 2;
        isIamfAmbisonics = (ambisonicsChCount >= 4);

        int resolved = userSelectedProfile;
        if (isIamfAmbisonics) {
            effectiveProfile = IAMF_PROF_714;
            channels = MAX_LOGICAL_CHANNELS;
            ambiDecoder.Configure(ambisonicsChCount, !hasChannelElementLfe);
            resolved = IAMF_PROF_714;
        } else if (resolved == IAMF_PROF_AUTO) {
            if (detectedObuLayoutCode == 2)      resolved = IAMF_PROF_51;
            else if (detectedObuLayoutCode == 3) resolved = IAMF_PROF_512;
            else if (detectedObuLayoutCode == 4) resolved = IAMF_PROF_514;
            else if (detectedObuLayoutCode == 5) resolved = IAMF_PROF_71;
            else if (detectedObuLayoutCode == 6) resolved = IAMF_PROF_712;
            else if (detectedObuLayoutCode == 7) resolved = IAMF_PROF_714;
            else {
                if (totalRawChannels <= 6)       resolved = IAMF_PROF_51;
                else if (totalRawChannels == 8)  resolved = IAMF_PROF_71;
                else if (totalRawChannels == 10) resolved = IAMF_PROF_514;
                else                             resolved = IAMF_PROF_714;
            }
        }

        if (!isIamfAmbisonics) effectiveProfile = resolved;
        channels = MAX_LOGICAL_CHANNELS;

        int stIdx = 0;
        int moIdx = 0;
        for (auto& sub : subStreams) {
            sub.ClearRoutes();
            if (sub.isAmbisonicsScene) continue;

            if (sub.subChannels == 2) {
                if (stIdx == 0) {
                    sub.routes[0] = { 0, 0, 1.0f, true };
                    sub.routes[1] = { 1, 1, 1.0f, true };
                } else if (stIdx == 1) {
                    sub.routes[0] = { 0, 4, 1.0f, true };
                    sub.routes[1] = { 1, 5, 1.0f, true };
                } else if (stIdx == 2) {
                    if (resolved == IAMF_PROF_512 || resolved == IAMF_PROF_514) {
                        sub.routes[0] = { 0, 8, 1.0f, true };
                        sub.routes[1] = { 1, 9, 1.0f, true };
                    } else {
                        sub.routes[0] = { 0, 6, 1.0f, true };
                        sub.routes[1] = { 1, 7, 1.0f, true };
                    }
                } else if (stIdx == 3) {
                    if (resolved == IAMF_PROF_514) {
                        sub.routes[0] = { 0, 10, 1.0f, true };
                        sub.routes[1] = { 1, 11, 1.0f, true };
                    } else if (resolved == IAMF_PROF_712 || resolved == IAMF_PROF_714) {
                        sub.routes[0] = { 0, 8, 1.0f, true };
                        sub.routes[1] = { 1, 9, 1.0f, true };
                    }
                } else if (stIdx == 4) {
                    if (resolved == IAMF_PROF_714) {
                        sub.routes[0] = { 0, 10, 1.0f, true };
                        sub.routes[1] = { 1, 11, 1.0f, true };
                    }
                }
                stIdx++;
            } else {
                if (moIdx == 0) sub.routes[0] = { 0, 2, 1.0f, true };
                else if (moIdx == 1) sub.routes[0] = { 0, 3, 1.0f, true };
                moIdx++;
            }
        }

        const wchar_t* originNote = (userSelectedProfile != IAMF_PROF_AUTO)
            ? L"Manual"
            : ((iamfAudioElementCount > 0 || detectedObuLayoutCode >= 2) ? L"Audio Element IAMF" : L"Deducci\u00F3n");

        wchar_t iamfRep[320];
        if (isIamfAmbisonics) {
            const wchar_t* ambisonicsOrder = (ambisonicsChCount >= 16) ? L"3OA" :
                ((ambisonicsChCount >= 9) ? L"2OA" : L"1OA");
            const wchar_t* stereoLabel = (channelStereoPairCount == 1) ? L"par est\u00E9reo" : L"pares est\u00E9reo";
            std::swprintf(iamfRep, 320,
                L"\r\nEclipsa Audio IAMF Base Profile: Escena Ambisonics %ls (%d ch) + %d %ls + %d mono -> 7.1.4",
                ambisonicsOrder, ambisonicsChCount, channelStereoPairCount, stereoLabel, channelMonoCount);
        } else {
            std::swprintf(iamfRep, 320, L"\r\nArreglo Activo: %ls (%ls)  |  %d pares est\u00E9reo + %d mono",
                GetProfileDisplayName(effectiveProfile), originNote, stereoPairCount, monoCount);
        }
        iamfStatusReport = iamfRep;
        LeaveCriticalSection(&lock);
    }

    bool SetupDecoderFromFormatContext(bool disableDolbyDrc, int userSelectedProfile, uint32_t forceSampleRate = 0) {
        if (avformat_find_stream_info(fmtCtx, nullptr) < 0) return false;

        int primaryIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (primaryIdx < 0) return false;

        std::vector<int> candidateAudioIndices;
        std::vector<IamfStreamMeta> candidateAudioMeta;
        CollectIamfStreamsFromFormat(primaryIdx, candidateAudioIndices, candidateAudioMeta);

        isIamfMultiStream = (candidateAudioIndices.size() >= 2);
        AVStream* primarySt = fmtCtx->streams[primaryIdx];
        uint32_t nativeSr = (primarySt->codecpar->sample_rate > 0) ? static_cast<uint32_t>(primarySt->codecpar->sample_rate) : 48000;
        sampleRate = (forceSampleRate > 0) ? forceSampleRate : nativeSr;
        hasEac3Codec = (primarySt->codecpar->codec_id == AV_CODEC_ID_EAC3);

        totalRawChannels = 0;
        stereoPairCount  = 0;
        monoCount        = 0;

        for (int sIdx : candidateAudioIndices) {
            AVStream* st = fmtCtx->streams[sIdx];
            const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
            if (!codec) continue;

            AVCodecContext* cCtx = avcodec_alloc_context3(codec);
            avcodec_parameters_to_context(cCtx, st->codecpar);
            cCtx->pkt_timebase = st->time_base;

            AVDictionary* opts = nullptr;
            if (disableDolbyDrc) av_dict_set(&opts, "drc_scale", "0", 0);
            if (avcodec_open2(cCtx, codec, &opts) < 0) {
                av_dict_free(&opts);
                avcodec_free_context(&cCtx);
                continue;
            }
            av_dict_free(&opts);

            int rawCh = cCtx->ch_layout.nb_channels;
            if (rawCh <= 0) rawCh = st->codecpar->ch_layout.nb_channels;
            if (rawCh <= 0) rawCh = 2;

            uint32_t outSubCh = isIamfMultiStream
                ? static_cast<uint32_t>(std::clamp<int>(rawCh, 1, 2))
                : static_cast<uint32_t>(std::clamp<int>(rawCh, 1, MAX_LOGICAL_CHANNELS));

            AVChannelLayout inLayout = {};
            AVChannelLayout outLayout = {};
            if (static_cast<int>(outSubCh) == rawCh) {
                // Identidad estricta 1:1 hasta 12 canales (evita que libswresample mezcle/unifique WAV 5.1.4 / 7.1.2 / 7.1.4)
                if (cCtx->ch_layout.nb_channels == rawCh && cCtx->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
                    av_channel_layout_copy(&inLayout, &cCtx->ch_layout);
                    av_channel_layout_copy(&outLayout, &inLayout);
                } else {
                    inLayout.order = AV_CHANNEL_ORDER_UNSPEC;
                    inLayout.nb_channels = rawCh;
                    outLayout.order = AV_CHANNEL_ORDER_UNSPEC;
                    outLayout.nb_channels = rawCh;
                }
            } else {
                if (cCtx->ch_layout.nb_channels > 0 && cCtx->ch_layout.order != AV_CHANNEL_ORDER_UNSPEC) {
                    av_channel_layout_copy(&inLayout, &cCtx->ch_layout);
                } else {
                    av_channel_layout_default(&inLayout, rawCh);
                }
                av_channel_layout_default(&outLayout, static_cast<int>(outSubCh));
            }

            SwrContext* sCtx = nullptr;
            if (swr_alloc_set_opts2(&sCtx, &outLayout, AV_SAMPLE_FMT_FLT, static_cast<int>(sampleRate),
                                    &inLayout, cCtx->sample_fmt, cCtx->sample_rate, 0, nullptr) < 0 ||
                swr_init(sCtx) < 0) {
                av_channel_layout_uninit(&inLayout);
                av_channel_layout_uninit(&outLayout);
                if (sCtx) swr_free(&sCtx);
                avcodec_free_context(&cCtx);
                continue;
            }
            av_channel_layout_uninit(&inLayout);
            av_channel_layout_uninit(&outLayout);

            SubStreamDecoder sub;
            sub.streamIdx   = sIdx;
            auto metaIt = std::find_if(candidateAudioMeta.begin(), candidateAudioMeta.end(),
                [sIdx](const IamfStreamMeta& meta) { return meta.streamIdx == sIdx; });
            if (metaIt != candidateAudioMeta.end()) {
                sub.iamfElementIdx = metaIt->elemIdx;
                sub.isAmbisonicsScene = metaIt->isScene;
            }
            sub.codecCtx    = cCtx;
            sub.swrCtx      = sCtx;
            sub.subChannels = outSubCh;
            sub.fifo.reserve(8192 * outSubCh);
            sub.ClearRoutes();

            if (!sub.isAmbisonicsScene) {
                if (outSubCh == 2) stereoPairCount++;
                else if (outSubCh == 1) monoCount++;
            }
            totalRawChannels += static_cast<int>(outSubCh);

            subStreams.push_back(std::move(sub));
        }

        if (subStreams.empty()) return false;

        if (!isIamfMultiStream) {
            channels = subStreams[0].subChannels;
        }

        ApplyRoutingProfile(userSelectedProfile);

        if (hasEac3Codec) {
        dolbyStatusReport = hasJocSignaling
        ? L"\r\nE-AC-3 JOC detectado (Audio: Cama 5.1 | Escena: Trazado de objetos OAMD en RAM)."
        : L"\r\nE-AC-3 detectado (Audio: Cama multicanal).";
        }

        pkt   = av_packet_alloc();
        frame = av_frame_alloc();

        double durationSec = 0.0;
        if (primarySt->duration != AV_NOPTS_VALUE && primarySt->duration > 0) {
            durationSec = static_cast<double>(primarySt->duration) * av_q2d(primarySt->time_base);
        } else if (fmtCtx->duration != AV_NOPTS_VALUE && fmtCtx->duration > 0) {
            durationSec = static_cast<double>(fmtCtx->duration) / static_cast<double>(AV_TIME_BASE);
        }
        totalFrames = static_cast<uint64_t>(durationSec * sampleRate);

        const AVCodec* mainCodec = subStreams[0].codecCtx->codec;
        int64_t bitRate = (fmtCtx->bit_rate > 0) ? fmtCtx->bit_rate : subStreams[0].codecCtx->bit_rate;
        codecShortName = (mainCodec && mainCodec->name) ? mainCodec->name : (isIamfMultiStream ? "opus" : "audio");
        codecLongName  = (mainCodec && mainCodec->long_name) ? mainCodec->long_name : "";
        streamBitRate  = bitRate;
        iamfStereoOnlyWarning = (!isIamfMultiStream && hasIamfBoxInFile && channels == 2);

        wchar_t sumBuf[360];
        if (isIamfMultiStream) {
            std::swprintf(sumBuf, 360,
                L"Formato: Eclipsa Audio / IAMF (%hs)  |  %zu sub-flujos (%d canales)  |  %u Hz",
                codecShortName.c_str(),
                subStreams.size(), totalRawChannels, sampleRate);
        } else {
            wchar_t layoutNameW[32];
            if (totalRawChannels == 1)      std::swprintf(layoutNameW, 32, L"1.0 Mono");
            else if (totalRawChannels == 2) std::swprintf(layoutNameW, 32, L"2.0 Est\u00E9reo");
            else                            std::swprintf(layoutNameW, 32, L"%ls Surround", GetProfileDisplayName(effectiveProfile));
            if (bitRate > 0) {
                std::swprintf(sumBuf, 360, L"Formato: %hs (%hs)  |  Distribuci\u00F3n: %ls  |  %u Hz  |  %lld kbps",
                    codecShortName.c_str(),
                    codecLongName.c_str(),
                    layoutNameW, sampleRate, static_cast<long long>(bitRate / 1000));
            } else {
                std::swprintf(sumBuf, 360, L"Formato: %hs (%hs)  |  Distribuci\u00F3n: %ls  |  %u Hz",
                    codecShortName.c_str(),
                    codecLongName.c_str(),
                    layoutNameW, sampleRate);
            }
            if (iamfStereoOnlyWarning) {
                iamfStatusReport = L"\r\nAviso IAMF: Este archivo conserva solo 1 sub-flujo est\u00E9reo.";
            }
        }
        codecSummary = sumBuf;
        eofReached  = false;
        return true;
    }

    void ScanLocalFileAuxIamfMetadata(const wchar_t* filepath) {
        hasIamfBoxInFile = false;
        hasJocSignaling = false;
        detectedObuLayoutCode = -1;
        if (!filepath || std::wcsncmp(filepath, L"http", 4) == 0) return;

        FILE* fp = _wfopen(filepath, L"rb");
        if (!fp) return;

        _fseeki64(fp, 0, SEEK_END);
        uint64_t fSize = static_cast<uint64_t>(_ftelli64(fp));
        _fseeki64(fp, 0, SEEK_SET);

        size_t readSize = static_cast<size_t>(std::min<uint64_t>(fSize, 4ULL * 1024ULL * 1024ULL));
        std::vector<uint8_t> buf(readSize);
        size_t rd = std::fread(buf.data(), 1, readSize, fp);
        std::fclose(fp);

        detectedObuLayoutCode = ParseIamfLoudspeakerLayoutFromBuffer(buf.data(), rd, hasIamfBoxInFile, hasJocSignaling);
    }

    bool OpenFileOrUrl(const std::wstring& pathOrUrl, bool disableDolbyDrc, int userSelectedProfile,
                       uint32_t forceSampleRate = 0, const std::string& customUserAgent = "") {
        Close();
        EnterCriticalSection(&lock);

        ScanLocalFileAuxIamfMetadata(pathOrUrl.c_str());

        std::string utf8Url = WideToUtf8(pathOrUrl);
        AVDictionary* netOpts = nullptr;
        if (utf8Url.find("http://") == 0 || utf8Url.find("https://") == 0) {
            av_dict_set(&netOpts, "reconnect", "1", 0);
            av_dict_set(&netOpts, "reconnect_streamed", "1", 0);
            av_dict_set(&netOpts, "reconnect_delay_max", "5", 0);
            av_dict_set(&netOpts, "rw_timeout", "10000000", 0);
            std::string ua = customUserAgent.empty()
                ? "Mozilla/5.0 (Windows NT 10.0; Win64; x64)"
                : customUserAgent;
            av_dict_set(&netOpts, "user_agent", ua.c_str(), 0);
        }

        int openRes = avformat_open_input(&fmtCtx, utf8Url.c_str(), nullptr, &netOpts);
        av_dict_free(&netOpts);

        if (openRes < 0 || !SetupDecoderFromFormatContext(disableDolbyDrc, userSelectedProfile, forceSampleRate)) {
            LeaveCriticalSection(&lock);
            Close();
            return false;
        }

        LeaveCriticalSection(&lock);
        return true;
    }

    void SeekToFrame(uint64_t targetFrame) {
        EnterCriticalSection(&lock);
        if (fmtCtx && !subStreams.empty() && sampleRate > 0) {
            double targetSec = static_cast<double>(targetFrame) / static_cast<double>(sampleRate);
            if (isIamfMultiStream) {
                int64_t targetUs = static_cast<int64_t>(targetSec * static_cast<double>(AV_TIME_BASE));
                av_seek_frame(fmtCtx, -1, targetUs, AVSEEK_FLAG_BACKWARD);
            } else {
                int mainStIdx = subStreams[0].streamIdx;
                AVStream* st = fmtCtx->streams[mainStIdx];
                int64_t targetTs = static_cast<int64_t>(targetSec / av_q2d(st->time_base));
                av_seek_frame(fmtCtx, mainStIdx, targetTs, AVSEEK_FLAG_BACKWARD);
            }
            for (auto& sub : subStreams) {
                if (sub.codecCtx) avcodec_flush_buffers(sub.codecCtx);
                if (sub.swrCtx)   swr_init(sub.swrCtx);
                sub.fifo.clear();
                sub.readFrames = 0;
            }
            eofReached = false;
            g_oamdSync.Clear();
            oamdFallbackSampleCursor = static_cast<int64_t>(targetFrame);
        }
        LeaveCriticalSection(&lock);
    }

    void DrainSubStreamFrames(SubStreamDecoder& sub) {
        while (true) {
            int ret = avcodec_receive_frame(sub.codecCtx, frame);
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF || ret < 0) break;

            int maxOut = swr_get_out_samples(sub.swrCtx, frame->nb_samples);
            if (maxOut > 0) {
                size_t prevSize = sub.fifo.size();
                sub.fifo.resize(prevSize + static_cast<size_t>(maxOut) * sub.subChannels);
                uint8_t* outData[1] = { reinterpret_cast<uint8_t*>(sub.fifo.data() + prevSize) };
                int conv = swr_convert(sub.swrCtx, outData, maxOut,
                                       const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
                if (conv > 0) sub.fifo.resize(prevSize + static_cast<size_t>(conv) * sub.subChannels);
                else sub.fifo.resize(prevSize);
            }
            av_frame_unref(frame);
        }
    }

    bool pushToLiveOamdSync = true;

    uint32_t DecodeIntoScratchBlock(float* outInterleaved, uint32_t framesRequested, bool& outHitEof, uint32_t& outBusChannels) {
        EnterCriticalSection(&lock);
        outHitEof = false;
        outBusChannels = channels;
        if (!fmtCtx || subStreams.empty()) {
            std::fill(outInterleaved, outInterleaved + framesRequested * channels, 0.0f);
            LeaveCriticalSection(&lock);
            return 0;
        }

        if (!isIamfMultiStream) {
            SubStreamDecoder& sub = subStreams[0];
            while (((sub.fifo.size() / sub.subChannels) - sub.readFrames) < framesRequested && !eofReached) {
                DrainSubStreamFrames(sub);
                if (((sub.fifo.size() / sub.subChannels) - sub.readFrames) >= framesRequested) break;

                int pktRet = av_read_frame(fmtCtx, pkt);
                if (pktRet < 0) {
                    avcodec_send_packet(sub.codecCtx, nullptr);
                    DrainSubStreamFrames(sub);
                    eofReached = true;
                    break;
                } else {
                    if (pkt->stream_index == sub.streamIdx) {
                        int sendRet = avcodec_send_packet(sub.codecCtx, pkt);
                        if (hasEac3Codec && pkt->data && pkt->size > 0) {
                            if (ExtractOamdPayloadFromEac3Packet(pkt->data, static_cast<size_t>(pkt->size), oamdScratchBytes)) {
                                OamdFrameSnapshot oamdSnap{};
                                if (ParseOamdAbsoluteFrame(oamdScratchBytes, oamdSnap)) {
                                    int64_t pktSamplePos = oamdFallbackSampleCursor;
                                    AVStream* st = fmtCtx->streams[sub.streamIdx];
                                    if (pkt->pts != AV_NOPTS_VALUE && st->time_base.den > 0) {
                                        int64_t relPts = pkt->pts;
                                        if (st->start_time != AV_NOPTS_VALUE) relPts -= st->start_time;
                                        double sec = static_cast<double>(relPts) * av_q2d(st->time_base);
                                        if (sec < 0.0) sec = 0.0;
                                        pktSamplePos = static_cast<int64_t>(std::llround(sec * static_cast<double>(sampleRate)));
                                    }
                                    oamdFallbackSampleCursor = pktSamplePos + 1536;
                                    if (pushToLiveOamdSync) {
                                        g_oamdSync.Push(pktSamplePos, oamdSnap);
                                        if (!g_hasLiveOamdObjects.exchange(true, std::memory_order_acq_rel)) {
                                            hasJocSignaling = true;
                                            dolbyStatusReport = L"\r\nE-AC-3 JOC activo (Audio: Cama 5.1 | Escena: 15 Objetos OAMD en tiempo real).";
                                        }
                                    } else {
                                        hasJocSignaling = true;
                                    }
                                }
                            }
                        }
                        if (sendRet == AVERROR(EAGAIN)) {
                            DrainSubStreamFrames(sub);
                            avcodec_send_packet(sub.codecCtx, pkt);
                        }
                        DrainSubStreamFrames(sub);
                    }
                    
                    av_packet_unref(pkt);
                }
            }

            size_t availFrames = (sub.fifo.size() / sub.subChannels) - sub.readFrames;
            uint32_t toCopy = static_cast<uint32_t>(std::min<size_t>(framesRequested, availFrames));
            std::fill(outInterleaved, outInterleaved + framesRequested * channels, 0.0f);

            if (toCopy > 0) {
                const float* src = sub.fifo.data() + sub.readFrames * sub.subChannels;
                for (uint32_t f = 0; f < toCopy; ++f) {
                    float* dst = outInterleaved + f * channels;
                    for (uint32_t c = 0; c < sub.subChannels; ++c) {
                        const ChannelRoute& rt = sub.routes[c];
                        if (rt.enabled && rt.destinationIndex >= 0 && rt.destinationIndex < static_cast<int>(channels)) {
                            dst[rt.destinationIndex] += src[f * sub.subChannels + c] * rt.gain;
                        } else if (c < channels) {
                            dst[c] = src[f * sub.subChannels + c];
                        }
                    }
                }
                sub.readFrames += toCopy;
            }
            if (toCopy < framesRequested && eofReached) {
                outHitEof = true;
            }
            if (sub.readFrames >= 16384) {
                sub.fifo.erase(sub.fifo.begin(), sub.fifo.begin() + static_cast<std::ptrdiff_t>(sub.readFrames * sub.subChannels));
                sub.readFrames = 0;
            }
            LeaveCriticalSection(&lock);
            return toCopy;
        }

        auto GetMinSubFramesAvailable = [&]() -> size_t {
            size_t minAvail = SIZE_MAX;
            for (const auto& sub : subStreams) {
                size_t av = (sub.fifo.size() / sub.subChannels) - sub.readFrames;
                if (av < minAvail) minAvail = av;
            }
            return (minAvail == SIZE_MAX) ? 0 : minAvail;
        };

        while (GetMinSubFramesAvailable() < framesRequested && !eofReached) {
            int pktRet = av_read_frame(fmtCtx, pkt);
            if (pktRet < 0) {
                for (auto& sub : subStreams) {
                    avcodec_send_packet(sub.codecCtx, nullptr);
                    DrainSubStreamFrames(sub);
                }
                eofReached = true;
                break;
            } else {
                for (auto& sub : subStreams) {
                    if (pkt->stream_index == sub.streamIdx) {
                        int sendRet = avcodec_send_packet(sub.codecCtx, pkt);
                        if (sendRet == AVERROR(EAGAIN)) {
                            DrainSubStreamFrames(sub);
                            avcodec_send_packet(sub.codecCtx, pkt);
                        }
                        DrainSubStreamFrames(sub);
                        break;
                    }
                }
                av_packet_unref(pkt);
            }
        }

        size_t minAvail = GetMinSubFramesAvailable();
        size_t maxAvail = 0;
        for (const auto& sub : subStreams) {
            size_t av = (sub.fifo.size() / sub.subChannels) - sub.readFrames;
            if (av > maxAvail) maxAvail = av;
        }

        size_t readyFrames = eofReached ? maxAvail : minAvail;
        uint32_t toCopy = static_cast<uint32_t>(std::min<size_t>(framesRequested, readyFrames));

        std::fill(outInterleaved, outInterleaved + framesRequested * channels, 0.0f);

        if (toCopy > 0) {
            if (isIamfAmbisonics) {
                for (uint32_t f = 0; f < toCopy; ++f) {
                    float acnSamples[16] = {};
                    float* dst = outInterleaved + f * channels;
                    for (const auto& sub : subStreams) {
                        if (!sub.isAmbisonicsScene || sub.ambisonicsAcnIdx < 0 ||
                            sub.ambisonicsAcnIdx >= std::min(ambisonicsChCount, 16)) continue;
                        size_t frameIdx = sub.readFrames + f;
                        size_t subFrames = sub.fifo.size() / sub.subChannels;
                        if (frameIdx < subFrames) {
                            acnSamples[sub.ambisonicsAcnIdx] =
                                sub.fifo[frameIdx * sub.subChannels];
                        }
                    }
                    ambiDecoder.AccumulateFrame(acnSamples, std::min(ambisonicsChCount, 16), dst);

                    for (const auto& sub : subStreams) {
                        if (sub.isAmbisonicsScene) continue;
                        size_t frameIdx = sub.readFrames + f;
                        size_t subFrames = sub.fifo.size() / sub.subChannels;
                        if (frameIdx >= subFrames) continue;
                        const float* src = sub.fifo.data() + frameIdx * sub.subChannels;
                        for (uint32_t c = 0; c < sub.subChannels; ++c) {
                            const ChannelRoute& rt = sub.routes[c];
                            if (rt.enabled && rt.destinationIndex >= 0 &&
                                rt.destinationIndex < static_cast<int>(channels)) {
                                dst[rt.destinationIndex] += src[c] * rt.gain;
                            }
                        }
                    }
                }
            } else {
                for (const auto& sub : subStreams) {
                    size_t availInSub = (sub.fifo.size() / sub.subChannels) - sub.readFrames;
                    uint32_t subCopy = static_cast<uint32_t>(std::min<size_t>(toCopy, availInSub));
                    const float* src = sub.fifo.data() + sub.readFrames * sub.subChannels;

                    for (uint32_t f = 0; f < subCopy; ++f) {
                        float* dst = outInterleaved + f * channels;
                        for (uint32_t c = 0; c < sub.subChannels; ++c) {
                            const ChannelRoute& rt = sub.routes[c];
                            if (rt.enabled && rt.destinationIndex >= 0 && rt.destinationIndex < static_cast<int>(channels)) {
                                dst[rt.destinationIndex] += src[f * sub.subChannels + c] * rt.gain;
                            }
                        }
                    }
                }
            }

            for (auto& sub : subStreams) {
                size_t availInSub = (sub.fifo.size() / sub.subChannels) - sub.readFrames;
                size_t adv = std::min<size_t>(toCopy, availInSub);
                sub.readFrames += adv;
                if (sub.readFrames >= 16384) {
                    sub.fifo.erase(sub.fifo.begin(), sub.fifo.begin() + static_cast<std::ptrdiff_t>(sub.readFrames * sub.subChannels));
                    sub.readFrames = 0;
                }
            }
        }

        if (toCopy < framesRequested && eofReached) outHitEof = true;
        LeaveCriticalSection(&lock);
        return toCopy;
    }
};

AudioDecoder g_decoder;

// =========================================================================
// MÓDULO 3: SPATIALDSP + ROOMDSP + OUTPUTMIXER + AUDIOMONITOR
// =========================================================================
struct BiquadFilter {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
    void Reset() { x1 = x2 = y1 = y2 = 0.0f; }

    void SetPeakingEQ(float freqHz, float Q, float gainDB, float sampleRate) {
        float A = std::pow(10.0f, gainDB / 40.0f);
        float omega = 2.0f * PI * freqHz / sampleRate;
        float sn = std::sin(omega), cs = std::cos(omega);
        float alpha = sn / (2.0f * Q);
        float a0 = 1.0f + alpha / A;
        b0 = (1.0f + alpha * A) / a0; b1 = (-2.0f * cs) / a0; b2 = (1.0f - alpha * A) / a0;
        a1 = (-2.0f * cs) / a0;       a2 = (1.0f - alpha / A) / a0;
    }

    void SetHighShelf(float freqHz, float gainDB, float sampleRate) {
        float A = std::pow(10.0f, gainDB / 40.0f);
        float omega = 2.0f * PI * freqHz / sampleRate;
        float sn = std::sin(omega), cs = std::cos(omega);
        float beta = std::sqrt(A) / 0.7071f;
        float a0 = (A + 1.0f) - (A - 1.0f) * cs + beta * sn;
        b0 = (A * ((A + 1.0f) + (A - 1.0f) * cs + beta * sn)) / a0;
        b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cs)) / a0;
        b2 = (A * ((A + 1.0f) + (A - 1.0f) * cs - beta * sn)) / a0;
        a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cs)) / a0;
        a2 = ((A + 1.0f) - (A - 1.0f) * cs - beta * sn) / a0;
    }

    inline float Process(float in) {
        float out = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = in; y2 = y1; y1 = out;
        return out;
    }
};

struct LfeLowPassFilter {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float x1_s1 = 0.0f, x2_s1 = 0.0f, y1_s1 = 0.0f, y2_s1 = 0.0f;
    float x1_s2 = 0.0f, x2_s2 = 0.0f, y1_s2 = 0.0f, y2_s2 = 0.0f;
    float currentCutoff = -1.0f, currentSr = -1.0f;

    void Reset() { x1_s1 = x2_s1 = y1_s1 = y2_s1 = x1_s2 = x2_s2 = y1_s2 = y2_s2 = 0.0f; }

    void UpdateCoefficients(float cutoffHz, float sampleRate) {
        if (std::fabs(cutoffHz - currentCutoff) < 0.1f && std::fabs(sampleRate - currentSr) < 1.0f) return;
        currentCutoff = cutoffHz; currentSr = sampleRate;
        float omega = 2.0f * PI * cutoffHz / sampleRate;
        float sn = std::sin(omega), cs = std::cos(omega);
        float alpha = sn / std::sqrt(2.0f);
        float a0 = 1.0f + alpha;
        b0 = ((1.0f - cs) * 0.5f) / a0; b1 = (1.0f - cs) / a0; b2 = ((1.0f - cs) * 0.5f) / a0;
        a1 = (-2.0f * cs) / a0;         a2 = (1.0f - alpha) / a0;
    }

    inline float Process(float in) {
        float out1 = b0 * in + b1 * x1_s1 + b2 * x2_s1 - a1 * y1_s1 - a2 * y2_s1;
        x2_s1 = x1_s1; x1_s1 = in; y2_s1 = y1_s1; y1_s1 = out1;
        float out2 = b0 * out1 + b1 * x1_s2 + b2 * x2_s2 - a1 * y1_s2 - a2 * y2_s2;
        x2_s2 = x1_s2; x1_s2 = out1; y2_s2 = y1_s2; y1_s2 = out2;
        return out2;
    }
};

struct ChannelDSP {
    float delayLineL[DELAY_BUFFER_SIZE] = { 0.0f };
    float delayLineR[DELAY_BUFFER_SIZE] = { 0.0f };
    int writePos = 0;
    float lowFreqSplitL = 0.0f, lowFreqSplitR = 0.0f;
    float headShadowL = 0.0f, headShadowR = 0.0f;
    BiquadFilter frontConchaL, frontConchaR, frontNotchL, frontNotchR;
    BiquadFilter rearBlauertL, rearBlauertR, rearNotchL, rearNotchR, rearShelfL, rearShelfR;
    BiquadFilter elevNotchL,   elevNotchR,   elevZenithL, elevZenithR;
    bool filtersInitialized = false;

    void Reset(float sampleRate = 48000.0f) {
        std::fill(&delayLineL[0], &delayLineL[DELAY_BUFFER_SIZE], 0.0f);
        std::fill(&delayLineR[0], &delayLineR[DELAY_BUFFER_SIZE], 0.0f);
        writePos = 0;
        lowFreqSplitL = lowFreqSplitR = headShadowL = headShadowR = 0.0f;
        frontConchaL.Reset(); frontConchaR.Reset(); frontNotchL.Reset(); frontNotchR.Reset();
        rearBlauertL.Reset(); rearBlauertR.Reset(); rearNotchL.Reset();  rearNotchR.Reset();
        rearShelfL.Reset();   rearShelfR.Reset();
        elevNotchL.Reset();   elevNotchR.Reset();   elevZenithL.Reset(); elevZenithR.Reset();

        frontConchaL.SetPeakingEQ(3700.0f, 1.35f, +5.2f, sampleRate);
        frontConchaR.SetPeakingEQ(3700.0f, 1.35f, +5.2f, sampleRate);
        frontNotchL.SetPeakingEQ(8600.0f,  3.0f,  -6.5f, sampleRate);
        frontNotchR.SetPeakingEQ(8600.0f,  3.0f,  -6.5f, sampleRate);

        rearBlauertL.SetPeakingEQ(1120.0f, 1.5f,  +6.2f, sampleRate);
        rearBlauertR.SetPeakingEQ(1120.0f, 1.5f,  +6.2f, sampleRate);
        rearNotchL.SetPeakingEQ(4100.0f,   2.0f, -11.5f, sampleRate);
        rearNotchR.SetPeakingEQ(4100.0f,   2.0f, -11.5f, sampleRate);
        rearShelfL.SetHighShelf(2800.0f,   -4.5f, sampleRate);
        rearShelfR.SetHighShelf(2800.0f,   -4.5f, sampleRate);

        elevNotchL.SetPeakingEQ(7200.0f,   2.8f,  -9.5f, sampleRate);
        elevNotchR.SetPeakingEQ(7200.0f,   2.8f,  -9.5f, sampleRate);
        elevZenithL.SetPeakingEQ(9800.0f,  2.2f,  +5.5f, sampleRate);
        elevZenithR.SetPeakingEQ(9800.0f,  2.2f,  +5.5f, sampleRate);
        filtersInitialized = true;
    }
};

struct RoomDSP {
    float erBufferL[4096] = { 0.0f }, erBufferR[4096] = { 0.0f };
    int erPos = 0;
    static constexpr int COMB_LEN_L[4] = { 1557, 1617, 1491, 1422 };
    static constexpr int COMB_LEN_R[4] = { 1580, 1640, 1514, 1445 };
    float combBufL[4][2048] = { {0.0f} }, combBufR[4][2048] = { {0.0f} };
    int combIdxL[4] = { 0 }, combIdxR[4] = { 0 };
    float combStateL[4] = { 0.0f }, combStateR[4] = { 0.0f };
    static constexpr int AP_LEN_L[2] = { 225, 556 }, AP_LEN_R[2] = { 248, 579 };
    float apBufL[2][1024] = { {0.0f} }, apBufR[2][1024] = { {0.0f} };
    int apIdxL[2] = { 0 }, apIdxR[2] = { 0 };

    void Reset() {
        std::fill(&erBufferL[0], &erBufferL[4096], 0.0f);
        std::fill(&erBufferR[0], &erBufferR[4096], 0.0f);
        for (int i = 0; i < 4; ++i) {
            std::fill(&combBufL[i][0], &combBufL[i][2048], 0.0f);
            std::fill(&combBufR[i][0], &combBufR[i][2048], 0.0f);
            combStateL[i] = combStateR[i] = 0.0f; combIdxL[i] = combIdxR[i] = 0;
        }
        for (int i = 0; i < 2; ++i) {
            std::fill(&apBufL[i][0], &apBufL[i][1024], 0.0f);
            std::fill(&apBufR[i][0], &apBufR[i][1024], 0.0f);
            apIdxL[i] = apIdxR[i] = 0;
        }
        erPos = 0;
    }

    inline void Process(float inL, float inR, float roomAmount, float& outWetL, float& outWetR) {
        erBufferL[erPos] = inL; erBufferR[erPos] = inR;
        float erL = 0.42f * erBufferL[(erPos - 192 + 4096) & 4095] + 0.32f * erBufferR[(erPos - 480 + 4096) & 4095] + 0.22f * erBufferL[(erPos - 880 + 4096) & 4095];
        float erR = 0.42f * erBufferR[(erPos - 204 + 4096) & 4095] + 0.32f * erBufferL[(erPos - 496 + 4096) & 4095] + 0.22f * erBufferR[(erPos - 904 + 4096) & 4095];
        erPos = (erPos + 1) & 4095;

        float reverbL = 0.0f, reverbR = 0.0f;
        const float feedback = 0.70f, damp = 0.32f;
        float inMixL = (inL + erL * 0.5f) * 0.24f, inMixR = (inR + erR * 0.5f) * 0.24f;

        for (int i = 0; i < 4; ++i) {
            float rL = combBufL[i][combIdxL[i]];
            combStateL[i] = rL * (1.0f - damp) + combStateL[i] * damp;
            combBufL[i][combIdxL[i]] = inMixL + combStateL[i] * feedback;
            if (++combIdxL[i] >= COMB_LEN_L[i]) combIdxL[i] = 0;
            reverbL += rL;

            float rR = combBufR[i][combIdxR[i]];
            combStateR[i] = rR * (1.0f - damp) + combStateR[i] * damp;
            combBufR[i][combIdxR[i]] = inMixR + combStateR[i] * feedback;
            if (++combIdxR[i] >= COMB_LEN_R[i]) combIdxR[i] = 0;
            reverbR += rR;
        }
        for (int i = 0; i < 2; ++i) {
            float bL = apBufL[i][apIdxL[i]], tL = reverbL + bL * 0.5f;
            apBufL[i][apIdxL[i]] = tL; reverbL = bL - tL * 0.5f;
            if (++apIdxL[i] >= AP_LEN_L[i]) apIdxL[i] = 0;

            float bR = apBufR[i][apIdxR[i]], tR = reverbR + bR * 0.5f;
            apBufR[i][apIdxR[i]] = tR; reverbR = bR - tR * 0.5f;
            if (++apIdxR[i] >= AP_LEN_R[i]) apIdxR[i] = 0;
        }
        outWetL = (erL * 0.68f + reverbL * 0.32f) * roomAmount;
        outWetR = (erR * 0.68f + reverbR * 0.32f) * roomAmount;
    }
};

std::atomic<float> g_targetYawDegrees{ 0.0f };
float              g_animGoalYawDegrees = 0.0f;
bool               g_isAnimatingYaw = false;
bool               g_autoOrbit360 = false;
float              g_transitionSpeedFactor = 0.16f;

std::atomic<bool>  g_useWindowsSpatializer{ true };
std::atomic<int>   g_wasapiActiveOutChannels{ 8 };
std::atomic<int>   g_speakerLayoutMode{ 0 };
std::atomic<int>   g_userIamfProfile{ IAMF_PROF_AUTO };
std::atomic<float> g_roomReverbAmount{ 0.20f };
std::atomic<float> g_spatialIntensity{ 0.85f };
std::atomic<float> g_masterGain{ 0.85f };
std::atomic<bool>  g_bypassVirtualization{ false };
std::atomic<bool>  g_lfeFilterEnabled{ true };
std::atomic<float> g_lfeCutoffHz{ 100.0f };
std::atomic<bool>  g_disableDolbyDrc{ true };
std::atomic<bool>  g_channelMute[MAX_LOGICAL_CHANNELS] = { false };
std::atomic<bool>  g_channelSolo[MAX_LOGICAL_CHANNELS] = { false };

std::atomic<bool>  g_decoderReady{ false };
std::atomic<bool>  g_isPlaying{ false };
std::atomic<bool>  g_fileLoaded{ false };
std::atomic<int>   g_loadedFileChannels{ 6 };

std::atomic<uint64_t> g_totalFrames{ 0 };
std::atomic<uint64_t> g_currentFrame{ 0 };
std::atomic<int64_t>  g_pendingSeekFrame{ -1 };
std::atomic<bool>     g_flushRingOnSeek{ false };
bool g_userDraggingSeek = false;

std::atomic<float> g_meterRaw[MAX_LOGICAL_CHANNELS] = { 0.0f };
std::atomic<float> g_meterOutL{ 0.0f }, g_meterOutR{ 0.0f };
float g_peakHold[14] = { 0.0f };
Direct2DVisualizer g_d2dVisualizer;
std::atomic<bool>  g_showJocObjectIds{ true };

std::wstring g_currentSourceFile = L"";
float g_smoothedYaw = 0.0f;
ChannelDSP g_dsp[MAX_LOGICAL_CHANNELS];
RoomDSP g_roomDsp;
LfeLowPassFilter g_lfeFilter;
SpatialScene g_scene;

HANDLE g_hDecoderThread = NULL;
HANDLE g_hStopDecoderEvent = NULL;
std::atomic<bool> g_stopDecoderFlag{ false };

HANDLE g_hWasapiThread = NULL;
HANDLE g_hStopWasapiEvent = NULL;
std::atomic<bool> g_stopWasapiFlag{ false };
uint32_t g_activeSampleRate = 48000;

HWND hBtnAddFiles, hBtnPrevTrack, hBtnRew5s, hBtnPlay, hBtnFwd5s, hBtnNextTrack, hBtnShuffle, hBtnRepeat, hBtnLayout, hLabelTime;
HWND hLblYtUrl, hEditYtUrl, hBtnYtProbe, hBtnYtAddPlay;
HWND hLblSeek, hSliderSeek;
HWND hGrpMediaInfo, hCanvasArtwork, hEditMediaInfo, hTabMain;
HWND hGrpPlaylist, hListPlaylist, hBtnPlAdd, hBtnPlDel, hBtnPlUp, hBtnPlDown, hBtnPlClear;
HWND hLblLyricsStatus, hBtnLyrOffDec, hBtnLyrOffRst, hBtnLyrOffInc, hBtnLyricsLoad, hCanvasLyrics;
HWND hGrpRot, hSliderYaw, hLabelAngle, hBtnRotPreset[5], hBtnPlusAngles, hLblHeadHint;
HWND hGrpParams, hChkWinSpatial, hBtnOpenMmsys, hChkBypass, hChkDrcScale;
HWND hLblIamfProf, hComboIamfProfile, hLblJocMode;
HWND hSliderReverb, hLabelReverb, hSliderDepth, hLabelDepth, hSliderGain, hLabelGain;
HWND hChkLfeFilter, hComboJocMode, hSliderLfeHz, hLabelLfeHz;
HWND hGrpVisualizer, hCanvasVisualizer;

HFONT hFontRegular = NULL, hFontBold = NULL, hFontMono = NULL, hFontSmall = NULL;

enum MainTabIndex : int {
    TAB_PLAYLIST = 0,
    TAB_LYRICS   = 1,
    TAB_HEAD360  = 2,
    TAB_AUDIO    = 3,
    TAB_COUNT    = 4
};

struct PanelVisibilityState {
    bool youtubeBar  = true;
    bool controlDeck = true;
};

enum RepeatMode : int {
    REPEAT_OFF = 0,
    REPEAT_ALL = 1,
    REPEAT_ONE = 2
};

std::atomic<int>     g_repeatMode{ REPEAT_ALL };
std::atomic<bool>    g_shuffleEnabled{ false };
std::mt19937         g_shuffleRng{ static_cast<unsigned int>(GetTickCount()) };

AppConfig            g_appConfig;
PanelVisibilityState g_panelVis;
int                  g_activeTab = TAB_PLAYLIST;
bool                 g_compactTransportLabels = false;
bool                 g_showTechnicalInfo = false;
bool                 g_isRebuildingCombos = false;
bool                 g_configSavedOnClose = false;
UINT                 g_currentDpi = 96;

TrackMetadata        g_currentTrackMeta;
std::wstring         g_lastArtworkSourceKey;
ArtworkCardRenderer  g_artworkRenderer;
LyricsDocument       g_lyricsDoc;
LyricsViewRenderer   g_lyricsRenderer;
double               g_lyricsUserOffsetSec = 0.0;

void RefreshCurrentMediaInfoUI(bool forceRefresh = false);
void RefreshPlaylistUI(bool forceSelectCurrent = false);
void UpdateSliderValueLabels();
void UpdatePlaybackModeButtons();
void UpdateTransportBarTexts();
void UpdateChannelMatrixButtonTexts();
void RegisterOrUpdateChannelTooltips(HWND hwndOwner);
void UpdateLyricsStatusLabel();
void SwitchActiveTab(HWND hwnd, int tabIdx);
bool PlayDirectSource(HWND hwnd, int playlistIdx, uint64_t resumeFrame, bool startImmediately);
void PlayPlaylistIndex(HWND hwnd, int index);
void StepPlaylistTrack(HWND hwnd, int delta);
void RequestSeekFrame(uint64_t targetFrame);
bool StartWasapiEngine(uint32_t sampleRate);
bool StopWasapiEngine();
bool StopDecoderThread();
void QueueYouTubeUrl(HWND hwnd, bool playIfIdle);
void RemoveSelectedPlaylistItem(HWND hwnd);
void PasteYouTubeUrlFromClipboardAndQueue(HWND hwnd);
void UpdateAngleLabel(float angle);
void SyncAudioControlEnableStates();
void SyncMainMenuStates(HWND hwnd);
void RebuildAndAttachMainMenu(HWND hwnd);
void RelayoutWindow(HWND hwnd, int clientW, int clientH);
BOOL CALLBACK EnumChildFontProc(HWND hwndChild, LPARAM lParam);

inline int DpiScale(int px) {
    return MulDiv(px, static_cast<int>(g_currentDpi), 96);
}

void EnablePerMonitorDpiAwareness() {
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32) {
        using FnSetDpiCtx = BOOL(WINAPI*)(HANDLE);
        auto fnSetCtx = reinterpret_cast<FnSetDpiCtx>(
            reinterpret_cast<void*>(GetProcAddress(hUser32, "SetProcessDpiAwarenessContext")));
        if (fnSetCtx) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4
            if (fnSetCtx(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) return;
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE = (HANDLE)-3
            if (fnSetCtx(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-3)))) return;
        }
        using FnSetAware = BOOL(WINAPI*)();
        auto fnSetAware = reinterpret_cast<FnSetAware>(
            reinterpret_cast<void*>(GetProcAddress(hUser32, "SetProcessDPIAware")));
        if (fnSetAware) fnSetAware();
    }
}

UINT QueryWindowDpi(HWND hwnd) {
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32 && hwnd) {
        using FnGetDpiForWindow = UINT(WINAPI*)(HWND);
        auto fnGetDpi = reinterpret_cast<FnGetDpiForWindow>(
            reinterpret_cast<void*>(GetProcAddress(hUser32, "GetDpiForWindow")));
        if (fnGetDpi) {
            UINT d = fnGetDpi(hwnd);
            if (d >= 72 && d <= 384) return d;
        }
    }
    HDC hdc = GetDC(hwnd);
    UINT dpi = 96;
    if (hdc) {
        int px = GetDeviceCaps(hdc, LOGPIXELSX);
        if (px >= 72 && px <= 384) dpi = static_cast<UINT>(px);
        ReleaseDC(hwnd, hdc);
    }
    return dpi;
}

void RecreateUiFonts(HWND hwnd, UINT dpi) {
    g_currentDpi = std::clamp<UINT>(dpi, 72, 384);
    HFONT newRegular = CreateFontW(-DpiScale(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT newBold    = CreateFontW(-DpiScale(13), 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT newMono    = CreateFontW(-DpiScale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    HFONT newSmall   = CreateFontW(-DpiScale(11), 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    HFONT oldRegular = hFontRegular, oldBold = hFontBold, oldMono = hFontMono, oldSmall = hFontSmall;
    hFontRegular = newRegular;
    hFontBold    = newBold;
    hFontMono    = newMono;
    hFontSmall   = newSmall;

    if (hwnd) {
        EnumChildWindows(hwnd, EnumChildFontProc, reinterpret_cast<LPARAM>(hFontRegular));
        if (hLabelAngle)      SendMessageW(hLabelAngle,      WM_SETFONT, reinterpret_cast<WPARAM>(hFontBold), TRUE);
        if (hChkWinSpatial)   SendMessageW(hChkWinSpatial,   WM_SETFONT, reinterpret_cast<WPARAM>(hFontBold), TRUE);
        if (hBtnAddFiles)     SendMessageW(hBtnAddFiles,     WM_SETFONT, reinterpret_cast<WPARAM>(hFontBold), TRUE);
        if (hLblLyricsStatus) SendMessageW(hLblLyricsStatus, WM_SETFONT, reinterpret_cast<WPARAM>(hFontBold), TRUE);
        if (hEditMediaInfo) {
            SendMessageW(hEditMediaInfo, WM_SETFONT,
                         reinterpret_cast<WPARAM>(g_showTechnicalInfo ? hFontMono : hFontRegular), TRUE);
        }
    }

    if (oldRegular) DeleteObject(oldRegular);
    if (oldBold)    DeleteObject(oldBold);
    if (oldMono)    DeleteObject(oldMono);
    if (oldSmall)   DeleteObject(oldSmall);
}

VisualizerLabels BuildCurrentVisualizerLabels() {
    VisualizerLabels lbl{};
    lbl.roomPrefix   = Tr(StrId::VIS_ROOM_PREFIX);
    lbl.objShort     = Tr(StrId::VIS_OBJ_SHORT);
    lbl.idsOn        = Tr(StrId::VIS_IDS_ON);
    lbl.idsOff       = Tr(StrId::VIS_IDS_OFF);
    lbl.modeRaw      = Tr(StrId::VIS_MODE_RAW);
    lbl.modeSpatial  = Tr(StrId::VIS_MODE_SPATIAL);
    lbl.modeWinMulti = Tr(StrId::VIS_MODE_WIN_MULTI);
    lbl.modeBinaural = Tr(StrId::VIS_MODE_BINAURAL);
    static constexpr StrId kMeterIds[14] = {
        StrId::VIS_MTR_0,  StrId::VIS_MTR_1,  StrId::VIS_MTR_2,  StrId::VIS_MTR_3,
        StrId::VIS_MTR_4,  StrId::VIS_MTR_5,  StrId::VIS_MTR_6,  StrId::VIS_MTR_7,
        StrId::VIS_MTR_8,  StrId::VIS_MTR_9,  StrId::VIS_MTR_10, StrId::VIS_MTR_11,
        StrId::VIS_MTR_12, StrId::VIS_MTR_13
    };
    for (int i = 0; i < 14; ++i) lbl.meterNames[i] = Tr(kMeterIds[i]);
    return lbl;
}

void ShowControlGroup(const HWND* controls, size_t count, bool visible) {
    int cmd = visible ? SW_SHOW : SW_HIDE;
    for (size_t i = 0; i < count; ++i) {
        if (controls[i]) ShowWindow(controls[i], cmd);
    }
}

bool IsTabPageControl(HWND hCtrl) {
    if (!hCtrl) return false;
    if (hCtrl == hLblLyricsStatus || hCtrl == hLabelAngle || hCtrl == hSliderYaw || hCtrl == hLblHeadHint ||
        hCtrl == hChkWinSpatial || hCtrl == hLblIamfProf || hCtrl == hLblJocMode ||
        hCtrl == hChkBypass || hCtrl == hChkDrcScale ||
        hCtrl == hLabelReverb || hCtrl == hSliderReverb ||
        hCtrl == hLabelDepth || hCtrl == hSliderDepth ||
        hCtrl == hLabelGain || hCtrl == hSliderGain ||
        hCtrl == hChkLfeFilter || hCtrl == hLabelLfeHz || hCtrl == hSliderLfeHz) {
        return true;
    }
    return false;
}

void ApplyPanelVisibilityToControls() {
    const HWND ytCtrls[] = { hLblYtUrl, hEditYtUrl, hComboYtCodec, hBtnYtProbe, hBtnYtAddPlay };
    ShowControlGroup(ytCtrls, sizeof(ytCtrls) / sizeof(ytCtrls[0]), g_panelVis.youtubeBar);

    const bool deck = g_panelVis.controlDeck;
    const HWND deckLeftCtrls[] = { hGrpMediaInfo, hCanvasArtwork, hEditMediaInfo, hTabMain };
    ShowControlGroup(deckLeftCtrls, sizeof(deckLeftCtrls) / sizeof(deckLeftCtrls[0]), deck);

    const HWND tab0Ctrls[] = { hListPlaylist, hBtnPlAdd, hBtnPlDel, hBtnPlUp, hBtnPlDown, hBtnPlClear };
    ShowControlGroup(tab0Ctrls, sizeof(tab0Ctrls) / sizeof(tab0Ctrls[0]), deck && g_activeTab == TAB_PLAYLIST);

    const HWND tab1Ctrls[] = { hLblLyricsStatus, hBtnLyrOffDec, hBtnLyrOffRst, hBtnLyrOffInc, hBtnLyricsLoad, hCanvasLyrics };
    ShowControlGroup(tab1Ctrls, sizeof(tab1Ctrls) / sizeof(tab1Ctrls[0]), deck && g_activeTab == TAB_LYRICS);

    const HWND tab2Ctrls[] = { hLabelAngle, hSliderYaw,
                               hBtnRotPreset[0], hBtnRotPreset[1], hBtnRotPreset[2],
                               hBtnRotPreset[3], hBtnRotPreset[4], hBtnPlusAngles, hLblHeadHint };
    ShowControlGroup(tab2Ctrls, sizeof(tab2Ctrls) / sizeof(tab2Ctrls[0]), deck && g_activeTab == TAB_HEAD360);

    const HWND tab3Ctrls[] = { hChkWinSpatial, hLblIamfProf, hComboIamfProfile,
                               hChkBypass, hChkDrcScale, hLabelReverb, hSliderReverb,
                               hLabelDepth, hSliderDepth, hLabelGain, hSliderGain,
                               hChkLfeFilter, hLblJocMode, hComboJocMode, hLabelLfeHz, hSliderLfeHz };
    ShowControlGroup(tab3Ctrls, sizeof(tab3Ctrls) / sizeof(tab3Ctrls[0]), deck && g_activeTab == TAB_AUDIO);
}

int ComputeMinClientHeightPx() {
    int minH = DpiScale(8) + DpiScale(28) + DpiScale(4) + DpiScale(23) + DpiScale(4); // Transporte + Seek
    if (g_panelVis.youtubeBar)  minH += DpiScale(25) + DpiScale(4);
    if (g_panelVis.controlDeck) minH += DpiScale(218) + DpiScale(4);
    minH += DpiScale(210) + DpiScale(8); // Visualizador minimo
    return minH;
}

int ComputeMinOuterHeightPx(HWND hwnd) {
    RECT rcMin{ 0, 0, DpiScale(760), ComputeMinClientHeightPx() };
    DWORD style   = hwnd ? static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)) : WS_OVERLAPPEDWINDOW;
    DWORD exStyle = hwnd ? static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)) : 0;
    BOOL hasMenu  = (hwnd && GetMenu(hwnd) != NULL) ? TRUE : FALSE;
    AdjustWindowRectEx(&rcMin, style, hasMenu, exStyle);
    return rcMin.bottom - rcMin.top;
}

HMENU BuildMainMenu() {
    HMENU hMenuBar = CreateMenu();

    // Archivo
    HMENU hFile = CreatePopupMenu();
    AppendMenuW(hFile, MF_STRING, IDM_FILE_OPEN,           Tr(StrId::MENU_FILE_OPEN));
    AppendMenuW(hFile, MF_STRING, IDM_FILE_ADD_QUEUE,      Tr(StrId::MENU_FILE_QUEUE));
    AppendMenuW(hFile, MF_STRING, IDM_FILE_PASTE_YT,       Tr(StrId::MENU_FILE_PASTE_YT));
    AppendMenuW(hFile, MF_STRING, IDM_FILE_CLEAR_PLAYLIST, Tr(StrId::MENU_FILE_CLEAR_PL));
    AppendMenuW(hFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_RERENDER_JOC,   Tr(StrId::MENU_FILE_RERENDER));
    AppendMenuW(hFile, MF_STRING, IDM_FILE_CLEAR_CACHE,    Tr(StrId::MENU_FILE_CLEARCACHE));
    AppendMenuW(hFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXPORT_VIDEO,   Tr(StrId::MENU_FILE_EXPORT));
    AppendMenuW(hFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hFile, MF_STRING, IDM_FILE_EXIT,           Tr(StrId::MENU_FILE_EXIT));
    AppendMenuW(hMenuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hFile), Tr(StrId::MENU_FILE));

    // Reproduccion
    HMENU hPlay = CreatePopupMenu();
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_TOGGLE,       Tr(StrId::MENU_PLAY_TOGGLE));
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_PREV,         Tr(StrId::MENU_PLAY_PREV));
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_NEXT,         Tr(StrId::MENU_PLAY_NEXT));
    AppendMenuW(hPlay, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_REW_5S,       Tr(StrId::MENU_PLAY_REW));
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_FWD_5S,       Tr(StrId::MENU_PLAY_FWD));
    AppendMenuW(hPlay, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_VOL_UP,       Tr(StrId::MENU_PLAY_VOL_UP));
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_VOL_DOWN,     Tr(StrId::MENU_PLAY_VOL_DN));
    AppendMenuW(hPlay, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_SHUFFLE, Tr(StrId::MENU_PLAY_SHUFFLE));
    HMENU hRep = CreatePopupMenu();
    AppendMenuW(hRep, MF_STRING, IDM_PLAY_REPEAT_OFF, Tr(StrId::MENU_PLAY_REP_OFF));
    AppendMenuW(hRep, MF_STRING, IDM_PLAY_REPEAT_ALL, Tr(StrId::MENU_PLAY_REP_ALL));
    AppendMenuW(hRep, MF_STRING, IDM_PLAY_REPEAT_ONE, Tr(StrId::MENU_PLAY_REP_ONE));
    AppendMenuW(hPlay, MF_POPUP, reinterpret_cast<UINT_PTR>(hRep), Tr(StrId::MENU_PLAY_REPEAT));
    AppendMenuW(hPlay, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_HEAD_FRONT,   Tr(StrId::MENU_PLAY_FRONT));
    AppendMenuW(hPlay, MF_STRING, IDM_PLAY_TOGGLE_ORBIT, Tr(StrId::MENU_PLAY_ORBIT));
    AppendMenuW(hMenuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hPlay), Tr(StrId::MENU_PLAY));

    // Audio
    HMENU hAudio = CreatePopupMenu();
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_WIN_SPATIAL, Tr(StrId::MENU_AUDIO_SPATIAL));
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_BYPASS,      Tr(StrId::MENU_AUDIO_RAW));
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_DRC_DISABLE, Tr(StrId::MENU_AUDIO_DRC));
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_LFE_FILTER,  Tr(StrId::MENU_AUDIO_LFE));
    AppendMenuW(hAudio, MF_SEPARATOR, 0, NULL);

    HMENU hGeom = CreatePopupMenu();
    AppendMenuW(hGeom, MF_STRING, IDM_AUDIO_LAYOUT_TRAPEZOID, Tr(StrId::MENU_AUDIO_TRAP));
    AppendMenuW(hGeom, MF_STRING, IDM_AUDIO_LAYOUT_SQUARE,    Tr(StrId::MENU_AUDIO_SQ));
    AppendMenuW(hAudio, MF_POPUP, reinterpret_cast<UINT_PTR>(hGeom), Tr(StrId::MENU_AUDIO_GEOM));

    HMENU hJoc = CreatePopupMenu();
    AppendMenuW(hJoc, MF_STRING, IDM_AUDIO_JOC_OFF,       Tr(StrId::JOC_MODE_OFF));
    AppendMenuW(hJoc, MF_STRING, IDM_AUDIO_JOC_CAVERN714, Tr(StrId::JOC_MODE_CAVERN714));
    AppendMenuW(hJoc, MF_STRING, IDM_AUDIO_JOC_OPENJOC,   Tr(StrId::JOC_MODE_OPENJOC));
    AppendMenuW(hJoc, MF_STRING, IDM_AUDIO_JOC_CAVERN3D,  Tr(StrId::JOC_MODE_CAVERN3D));
    AppendMenuW(hAudio, MF_POPUP, reinterpret_cast<UINT_PTR>(hJoc), Tr(StrId::MENU_AUDIO_JOC));

    AppendMenuW(hAudio, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_RESET_CHANNELS, Tr(StrId::MENU_AUDIO_RESET_CH));
    AppendMenuW(hAudio, MF_STRING, IDM_AUDIO_OPEN_MMSYS,     Tr(StrId::MENU_AUDIO_MMSYS));
    AppendMenuW(hMenuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hAudio), Tr(StrId::MENU_AUDIO));

    // Ver
    HMENU hView = CreatePopupMenu();
    AppendMenuW(hView, MF_STRING, IDM_VIEW_YOUTUBE_BAR,    Tr(StrId::MENU_VIEW_YT));
    AppendMenuW(hView, MF_STRING, IDM_VIEW_CONTROL_DECK,   Tr(StrId::MENU_VIEW_DECK));
    AppendMenuW(hView, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hView, MF_STRING, IDM_VIEW_TAB_PLAYLIST,   Tr(StrId::MENU_VIEW_TAB_PL));
    AppendMenuW(hView, MF_STRING, IDM_VIEW_TAB_LYRICS,     Tr(StrId::MENU_VIEW_TAB_LYR));
    AppendMenuW(hView, MF_STRING, IDM_VIEW_TAB_HEAD360,    Tr(StrId::MENU_VIEW_TAB_HEAD));
    AppendMenuW(hView, MF_STRING, IDM_VIEW_TAB_AUDIO,      Tr(StrId::MENU_VIEW_TAB_AUDIO));
    AppendMenuW(hView, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hView, MF_STRING, IDM_VIEW_SHOW_ALL,       Tr(StrId::MENU_VIEW_ALL));
    AppendMenuW(hView, MF_STRING, IDM_VIEW_MONITOR_ONLY,   Tr(StrId::MENU_VIEW_MONITOR));
    AppendMenuW(hView, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hView, MF_STRING, IDM_VIEW_TECH_INFO,      Tr(StrId::MENU_VIEW_TECH));
    AppendMenuW(hView, MF_STRING, IDM_VIEW_OBJECT_IDS,     Tr(StrId::MENU_VIEW_OBJ_IDS));

    HMENU hCam3D = CreatePopupMenu();
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_ISO,        Tr(StrId::CAM3D_ISO));
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_FRONT,      Tr(StrId::CAM3D_FRONT));
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_ELEVATED,   Tr(StrId::CAM3D_ELEVATED));
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_TOP,        Tr(StrId::CAM3D_TOP));
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_SIDE,       Tr(StrId::CAM3D_SIDE));
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_REAR,       Tr(StrId::CAM3D_REAR));
    AppendMenuW(hCam3D, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hCam3D, MF_STRING, IDM_CAM3D_RESET_ZOOM, Tr(StrId::CAM3D_RESET_ZOOM));
    AppendMenuW(hView, MF_POPUP, reinterpret_cast<UINT_PTR>(hCam3D), Tr(StrId::MENU_VIEW_CAM3D));

    AppendMenuW(hMenuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hView), Tr(StrId::MENU_VIEW));

    // Idioma (generado dinamicamente para soportar futuros idiomas sin editar aqui)
    HMENU hLang = CreatePopupMenu();
    for (int i = 0; i < static_cast<int>(UiLang::COUNT); ++i) {
        AppendMenuW(hLang, MF_STRING, static_cast<UINT_PTR>(IDM_LANG_BASE + i), kSupportedLanguages[i].nativeName);
    }
    AppendMenuW(hMenuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hLang), Tr(StrId::MENU_LANG));

    // Ayuda
    HMENU hHelp = CreatePopupMenu();
    AppendMenuW(hHelp, MF_STRING, IDM_HELP_SHORTCUTS,   Tr(StrId::MENU_HELP_SHORTCUTS));
    AppendMenuW(hHelp, MF_STRING, IDM_HELP_DIAGNOSTICS, Tr(StrId::MENU_HELP_DIAG));
    AppendMenuW(hHelp, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hHelp, MF_STRING, IDM_HELP_ABOUT,       Tr(StrId::MENU_HELP_ABOUT));
    AppendMenuW(hMenuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(hHelp), Tr(StrId::MENU_HELP));

    return hMenuBar;
}

void SyncMainMenuStates(HWND hwnd) {
    HMENU hMenu = hwnd ? GetMenu(hwnd) : NULL;
    if (!hMenu) return;

    auto SetChk = [&](UINT id, bool checked) {
        CheckMenuItem(hMenu, id, MF_BYCOMMAND | (checked ? MF_CHECKED : MF_UNCHECKED));
    };

    bool bypass = g_bypassVirtualization.load(std::memory_order_acquire);
    SetChk(IDM_PLAY_TOGGLE_ORBIT, g_autoOrbit360);
    SetChk(IDM_PLAY_SHUFFLE,      g_shuffleEnabled.load(std::memory_order_acquire));
    int repMode = std::clamp(g_repeatMode.load(std::memory_order_acquire), 0, 2);
    CheckMenuRadioItem(hMenu, IDM_PLAY_REPEAT_OFF, IDM_PLAY_REPEAT_ONE,
                       static_cast<UINT>(IDM_PLAY_REPEAT_OFF + repMode), MF_BYCOMMAND);
    SetChk(IDM_AUDIO_WIN_SPATIAL, g_useWindowsSpatializer.load(std::memory_order_acquire));
    EnableMenuItem(hMenu, IDM_AUDIO_WIN_SPATIAL, MF_BYCOMMAND | (bypass ? MF_GRAYED : MF_ENABLED));
    SetChk(IDM_AUDIO_BYPASS,      bypass);
    SetChk(IDM_AUDIO_DRC_DISABLE, g_disableDolbyDrc.load(std::memory_order_acquire));
    SetChk(IDM_AUDIO_LFE_FILTER,  g_lfeFilterEnabled.load(std::memory_order_acquire));

    int layout = g_speakerLayoutMode.load(std::memory_order_acquire);
    CheckMenuRadioItem(hMenu, IDM_AUDIO_LAYOUT_TRAPEZOID, IDM_AUDIO_LAYOUT_SQUARE,
                       (layout == 1) ? IDM_AUDIO_LAYOUT_SQUARE : IDM_AUDIO_LAYOUT_TRAPEZOID, MF_BYCOMMAND);

    int jocMode = std::clamp(g_jocMode.load(std::memory_order_acquire), 0, 3);
    CheckMenuRadioItem(hMenu, IDM_AUDIO_JOC_OFF, IDM_AUDIO_JOC_CAVERN3D,
                       static_cast<UINT>(IDM_AUDIO_JOC_OFF + jocMode), MF_BYCOMMAND);

    SetChk(IDM_VIEW_YOUTUBE_BAR,    g_panelVis.youtubeBar);
    SetChk(IDM_VIEW_CONTROL_DECK,   g_panelVis.controlDeck);
    CheckMenuRadioItem(hMenu, IDM_VIEW_TAB_PLAYLIST, IDM_VIEW_TAB_AUDIO,
                       static_cast<UINT>(IDM_VIEW_TAB_BASE + std::clamp(g_activeTab, 0, TAB_COUNT - 1)),
                       MF_BYCOMMAND);
    SetChk(IDM_VIEW_TECH_INFO,      g_showTechnicalInfo);
    SetChk(IDM_VIEW_OBJECT_IDS,     g_showJocObjectIds.load(std::memory_order_acquire));

    int langIdx = static_cast<int>(GetCurrentLang());
    CheckMenuRadioItem(hMenu, IDM_LANG_BASE,
                       static_cast<UINT>(IDM_LANG_BASE + static_cast<int>(UiLang::COUNT) - 1),
                       static_cast<UINT>(IDM_LANG_BASE + langIdx), MF_BYCOMMAND);
}

void RebuildAndAttachMainMenu(HWND hwnd) {
    if (!hwnd) return;
    HMENU hOld = GetMenu(hwnd);
    HMENU hNew = BuildMainMenu();
    SetMenu(hwnd, hNew);
    if (hOld) DestroyMenu(hOld);
    SyncMainMenuStates(hwnd);
    DrawMenuBar(hwnd);
}

void ApplyPanelVisibilityAndRelayout(HWND hwnd) {
    if (!hwnd) return;
    ApplyPanelVisibilityToControls();
    SyncMainMenuStates(hwnd);

    if (!IsZoomed(hwnd) && !IsIconic(hwnd)) {
        RECT rcWin{};
        GetWindowRect(hwnd, &rcWin);
        int curH = rcWin.bottom - rcWin.top;
        int minH = ComputeMinOuterHeightPx(hwnd);
        if (curH < minH) {
            HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            int targetH = minH;
            int targetY = rcWin.top;
            if (GetMonitorInfoW(hMon, &mi)) {
                int workH = mi.rcWork.bottom - mi.rcWork.top;
                if (targetH > workH) targetH = workH;
                if (targetY + targetH > mi.rcWork.bottom) targetY = std::max<int>(mi.rcWork.top, mi.rcWork.bottom - targetH);
            }
            SetWindowPos(hwnd, NULL, rcWin.left, targetY, rcWin.right - rcWin.left, targetH, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    RECT rcCl{};
    GetClientRect(hwnd, &rcCl);
    RelayoutWindow(hwnd, rcCl.right - rcCl.left, rcCl.bottom - rcCl.top);
}

void SwitchActiveTab(HWND hwnd, int tabIdx) {
    g_activeTab = std::clamp(tabIdx, 0, TAB_COUNT - 1);
    if (hTabMain) {
        int cur = static_cast<int>(SendMessageW(hTabMain, TCM_GETCURSEL, 0, 0));
        if (cur != g_activeTab) SendMessageW(hTabMain, TCM_SETCURSEL, g_activeTab, 0);
    }
    ApplyPanelVisibilityToControls();
    SyncMainMenuStates(hwnd);
    if (hwnd) {
        RECT rcCl{};
        GetClientRect(hwnd, &rcCl);
        RelayoutWindow(hwnd, rcCl.right - rcCl.left, rcCl.bottom - rcCl.top);
    }
}

void UpdateTransportBarTexts() {
    if (hBtnAddFiles)  SetWindowTextW(hBtnAddFiles,  Tr(g_compactTransportLabels ? StrId::BTN_ADD_SHORT  : StrId::BTN_ADD_FILES));
    if (hBtnPrevTrack) SetWindowTextW(hBtnPrevTrack, Tr(g_compactTransportLabels ? StrId::BTN_PREV_SHORT : StrId::BTN_PREV_TRACK));
    if (hBtnRew5s)     SetWindowTextW(hBtnRew5s,     Tr(g_compactTransportLabels ? StrId::BTN_REW_SHORT  : StrId::BTN_REW_5S));
    if (hBtnPlay)      SetWindowTextW(hBtnPlay,      Tr(g_compactTransportLabels ? StrId::BTN_PLAY_SHORT : StrId::BTN_PLAY_PAUSE));
    if (hBtnFwd5s)     SetWindowTextW(hBtnFwd5s,     Tr(g_compactTransportLabels ? StrId::BTN_FWD_SHORT  : StrId::BTN_FWD_5S));
    if (hBtnNextTrack) SetWindowTextW(hBtnNextTrack, Tr(g_compactTransportLabels ? StrId::BTN_NEXT_SHORT : StrId::BTN_NEXT_TRACK));
    if (hBtnLayout) {
        int layout = g_speakerLayoutMode.load(std::memory_order_acquire);
        StrId sid = g_compactTransportLabels
            ? ((layout == 0) ? StrId::BTN_LAY_TRAP_S  : StrId::BTN_LAY_SQ_S)
            : ((layout == 0) ? StrId::BTN_LAYOUT_TRAP : StrId::BTN_LAYOUT_SQUARE);
        SetWindowTextW(hBtnLayout, Tr(sid));
    }
    UpdatePlaybackModeButtons();
}

void UpdateLyricsStatusLabel() {
    if (!hLblLyricsStatus) return;
    if (g_lyricsDoc.lines.empty() || g_lyricsDoc.source == LyricsSourceKind::None) {
        SetWindowTextW(hLblLyricsStatus, Tr(StrId::LYR_SRC_NONE));
        return;
    }
    StrId srcSid = StrId::LYR_SRC_PLAIN;
    if (g_lyricsDoc.source == LyricsSourceKind::SidecarLrc)      srcSid = StrId::LYR_SRC_LRC;
    else if (g_lyricsDoc.source == LyricsSourceKind::Embedded)   srcSid = StrId::LYR_SRC_EMBED;
    else if (g_lyricsDoc.source == LyricsSourceKind::CustomLrc)  srcSid = StrId::LYR_SRC_CUSTOM;

    if (g_lyricsDoc.isSynced) {
        wchar_t buf[160];
        std::swprintf(buf, 160, Tr(StrId::LYR_SYNC_FMT), Tr(srcSid), g_lyricsUserOffsetSec);
        SetWindowTextW(hLblLyricsStatus, buf);
    } else {
        SetWindowTextW(hLblLyricsStatus, Tr(srcSid));
    }
}

void ResetTrackArtworkAndLyrics() {
    g_currentTrackMeta = TrackMetadata{};
    g_lastArtworkSourceKey.clear();
    g_artworkRenderer.ClearArtwork();
    g_lyricsDoc.Clear();
    g_lyricsUserOffsetSec = 0.0;
    g_lyricsRenderer.SetDocument(&g_lyricsDoc);
    UpdateLyricsStatusLabel();
    if (hCanvasArtwork) InvalidateRect(hCanvasArtwork, NULL, FALSE);
    if (hCanvasLyrics)  InvalidateRect(hCanvasLyrics,  NULL, FALSE);
}

void LoadTrackArtworkAndLyrics(const PlaylistItem& item, const std::wstring& localAudioPath, AVFormatContext* existingFmtCtx) {
    std::wstring key = item.sourcePathOrUrl + L"|" + localAudioPath;
    if (key == g_lastArtworkSourceKey) return;
    g_lastArtworkSourceKey = key;

    g_currentTrackMeta = ExtractTrackMetadata(localAudioPath, existingFmtCtx, item.title, item.isYouTubeUrl);
    if (!g_currentTrackMeta.coverBytes.empty()) {
        g_artworkRenderer.SetArtworkFromMemory(g_currentTrackMeta.coverBytes.data(),
                                               g_currentTrackMeta.coverBytes.size());
    } else {
        g_artworkRenderer.ClearArtwork();
    }

    g_lyricsDoc.LoadForTrack(item.isYouTubeUrl ? L"" : localAudioPath, g_currentTrackMeta.embeddedLyrics);
    g_lyricsUserOffsetSec = 0.0;
    g_lyricsRenderer.SetDocument(&g_lyricsDoc);
    UpdateLyricsStatusLabel();

    if (hCanvasArtwork) InvalidateRect(hCanvasArtwork, NULL, FALSE);
    if (hCanvasLyrics)  InvalidateRect(hCanvasLyrics,  NULL, FALSE);
}

void OpenCustomLyricsDialog(HWND hwnd) {
    std::vector<wchar_t> fileBuf(4096, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = hwnd;
    ofn.lpstrFilter = GetLyricsFileDialogFilter();
    ofn.lpstrFile   = fileBuf.data();
    ofn.nMaxFile    = static_cast<DWORD>(fileBuf.size());
    ofn.lpstrTitle  = Tr(StrId::LYR_OPEN_TITLE);
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) {
        if (g_lyricsDoc.LoadCustomFile(fileBuf.data())) {
            g_lyricsUserOffsetSec = 0.0;
            g_lyricsRenderer.SetDocument(&g_lyricsDoc);
            UpdateLyricsStatusLabel();
            if (hCanvasLyrics) InvalidateRect(hCanvasLyrics, NULL, FALSE);
        }
    }
}

void UpdatePlaybackModeButtons() {
    if (hBtnShuffle) {
        bool shuf = g_shuffleEnabled.load(std::memory_order_acquire);
        StrId sid = g_compactTransportLabels
            ? (shuf ? StrId::BTN_SHUF_ON_S : StrId::BTN_SHUF_OFF_S)
            : (shuf ? StrId::BTN_SHUFFLE_ON : StrId::BTN_SHUFFLE_OFF);
        SetWindowTextW(hBtnShuffle, Tr(sid));
    }
    if (hBtnRepeat) {
        int rep = std::clamp(g_repeatMode.load(std::memory_order_acquire), 0, 2);
        StrId sid = g_compactTransportLabels
            ? ((rep == REPEAT_ONE) ? StrId::BTN_REP_ONE_S
                                   : ((rep == REPEAT_ALL) ? StrId::BTN_REP_ALL_S : StrId::BTN_REP_OFF_S))
            : ((rep == REPEAT_ONE) ? StrId::BTN_REPEAT_ONE
                                   : ((rep == REPEAT_ALL) ? StrId::BTN_REPEAT_ALL : StrId::BTN_REPEAT_OFF));
        SetWindowTextW(hBtnRepeat, Tr(sid));
    }
}

void HandleTrackFinished(HWND hwnd) {
    if (g_playlist.empty()) return;
    int count = static_cast<int>(g_playlist.size());
    int rep = std::clamp(g_repeatMode.load(std::memory_order_acquire), 0, 2);
    if (rep == REPEAT_ONE) {
        RequestSeekFrame(0);
        g_isPlaying.store(true, std::memory_order_release);
        return;
    }
    if (g_shuffleEnabled.load(std::memory_order_acquire) && count > 1) {
        std::uniform_int_distribution<int> dist(0, count - 2);
        int pick = dist(g_shuffleRng);
        if (pick >= g_currentPlaylistIndex) pick++;
        PlayPlaylistIndex(hwnd, pick);
        return;
    }
    if (rep == REPEAT_ALL) {
        if (count == 1) {
            RequestSeekFrame(0);
            g_isPlaying.store(true, std::memory_order_release);
        } else {
            StepPlaylistTrack(hwnd, +1);
        }
        return;
    }
    // REPEAT_OFF
    if (g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex + 1 < count) {
        PlayPlaylistIndex(hwnd, g_currentPlaylistIndex + 1);
    } else {
        g_isPlaying.store(false, std::memory_order_release);
        RequestSeekFrame(0);
    }
}

void OpenCacheManagerDialog(HWND hwnd) {
    CacheManagerCallbacks cb{};
    cb.collectPlaylistHints = [](std::vector<PlaylistCacheHint>& outHints) {
        outHints.clear();
        outHints.reserve(g_playlist.size());
        for (const auto& it : g_playlist) {
            PlaylistCacheHint h{};
            h.title           = it.title;
            h.sourcePathOrUrl = it.sourcePathOrUrl;
            h.ytVideoId       = it.ytVideoId.empty() && it.isYouTubeUrl
                ? YtDiskCacheUtils::ExtractVideoIdFromUrl(it.sourcePathOrUrl)
                : it.ytVideoId;
            h.isYouTubeUrl    = it.isYouTubeUrl;
            outHints.push_back(std::move(h));
        }
    };
    cb.isCachePathInUse = [](const std::wstring& fullPath) -> bool {
        if (!g_activeYtLocalFile.empty() && _wcsicmp(g_activeYtLocalFile.c_str(), fullPath.c_str()) == 0) {
            return true;
        }
        if (g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex < static_cast<int>(g_playlist.size())) {
            const auto& cur = g_playlist[g_currentPlaylistIndex];
            if (cur.joc714Cache && !cur.joc714Cache->diskCachePath.empty() &&
                _wcsicmp(cur.joc714Cache->diskCachePath.c_str(), fullPath.c_str()) == 0) return true;
            if (cur.jocObjCache && !cur.jocObjCache->diskCachePath.empty() &&
                _wcsicmp(cur.jocObjCache->diskCachePath.c_str(), fullPath.c_str()) == 0) return true;
        }
        return false;
    };
    cb.releaseInactiveHandles = [](const std::vector<std::wstring>& targetPaths) {
        auto MatchesTarget = [&](const std::wstring& p) {
            if (p.empty()) return false;
            for (const auto& t : targetPaths) {
                if (_wcsicmp(t.c_str(), p.c_str()) == 0) return true;
            }
            return false;
        };
        for (size_t i = 0; i < g_playlist.size(); ++i) {
            if (static_cast<int>(i) == g_currentPlaylistIndex) continue;
            if (g_playlist[i].joc714Cache && MatchesTarget(g_playlist[i].joc714Cache->diskCachePath)) {
                g_playlist[i].joc714Cache.reset();
                g_playlist[i].jocPreloadAttempted = false;
            }
            if (g_playlist[i].jocObjCache && MatchesTarget(g_playlist[i].jocObjCache->diskCachePath)) {
                g_playlist[i].jocObjCache.reset();
                g_playlist[i].jocPreloadAttempted = false;
            }
        }
        g_joc714Engine.ClearPreloadCache();
    };
    cb.onCacheModified = []() {
        RefreshPlaylistUI();
    };
    UiDialogs::ShowCacheManagerDialog(hwnd, g_currentDpi, cb);
}

void OpenDiagnosticsDialog(HWND hwnd) {
    unsigned vf = avformat_version();
    unsigned vc = avcodec_version();
    unsigned vs = swresample_version();
    wchar_t ffBuf[160];
    std::swprintf(ffBuf, 160, L"libavformat %u.%u.%u / libavcodec %u.%u.%u / libswresample %u.%u.%u",
                  AV_VERSION_MAJOR(vf), AV_VERSION_MINOR(vf), AV_VERSION_MICRO(vf),
                  AV_VERSION_MAJOR(vc), AV_VERSION_MINOR(vc), AV_VERSION_MICRO(vc),
                  AV_VERSION_MAJOR(vs), AV_VERSION_MINOR(vs), AV_VERSION_MICRO(vs));

    DiagnosticsContext ctx{};
    ctx.probeSpatialFn       = &ProbeWindowsSpatialAudioCaps;
    ctx.ffmpegVersionSummary = ffBuf;
    ctx.iniFilePath          = ConfigIni::GetIniPath();
    ctx.d2dActive            = true;
    ctx.activeOutChannels    = g_wasapiActiveOutChannels.load(std::memory_order_acquire);
    ctx.spatialActive        = g_spatialAudioActive.load(std::memory_order_acquire);
    ctx.spatialDynamic       = g_spatialDynamicMode.load(std::memory_order_acquire);
    ctx.windowDpi            = g_currentDpi;
    UiDialogs::ShowEngineDiagnosticsDialog(hwnd, g_currentDpi, ctx);
}

void CleanTempCachesWithConfirmation(HWND hwnd) {
    OpenCacheManagerDialog(hwnd);
}

void AdjustMasterGainByDelta(int deltaPct) {
    int curPct = static_cast<int>(std::lround(g_masterGain.load(std::memory_order_acquire) * 100.0f));
    int nextPct = std::clamp(curPct + deltaPct, 10, 150);
    g_masterGain.store(nextPct / 100.0f, std::memory_order_release);
    if (hSliderGain) SendMessageW(hSliderGain, TBM_SETPOS, TRUE, nextPct);
    UpdateSliderValueLabels();
}

void ResetAllChannelsAndPeaks() {
    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        g_channelMute[c].store(false);
        g_channelSolo[c].store(false);
    }
    for (int i = 0; i < 14; ++i) g_peakHold[i] = 0.0f;
    g_wasapiUnderruns.store(0, std::memory_order_relaxed);
    if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
}

void ClearPlaylistAndStop(HWND hwnd) {
    g_playlist.clear();
    g_currentPlaylistIndex = -1;
    g_isPlaying.store(false);
    g_fileLoaded.store(false);
    g_d2dVisualizer.ResetTrails();
    g_joc714Engine.SetWorkersPaused(true);
    g_joc714Engine.DetachActiveCache();
    g_joc714Engine.ClearPreloadCache();
    g_jocObjEngine.SetWorkersPaused(true);
    g_jocObjEngine.DetachActiveCache();
    StopWasapiEngine();
    StopDecoderThread();
    g_admEngine.Close();
    g_decoder.Close();
    g_ringBuffer.ForceResetOnOpen();
    ResetTrackArtworkAndLyrics();
    RefreshPlaylistUI();
    if (hEditMediaInfo) SetWindowTextW(hEditMediaInfo, Tr(StrId::PLAYLIST_EMPTY));
    SyncAudioControlEnableStates();
    SyncMainMenuStates(hwnd);
}

void SetJocModeAndApply(HWND hwnd, int newMode) {
    newMode = std::clamp(newMode, 0, 3);
    int prevMode = g_jocMode.exchange(newMode, std::memory_order_acq_rel);
    g_isRebuildingCombos = true;
    if (hComboJocMode) SendMessageW(hComboJocMode, CB_SETCURSEL, newMode, 0);
    g_isRebuildingCombos = false;
    SyncMainMenuStates(hwnd);

    if (newMode != prevMode) {
        g_joc714Engine.SetWorkersPaused(true);
        g_joc714Engine.DetachActiveCache();
        g_joc714Engine.ClearPreloadCache();
        g_jocObjEngine.SetWorkersPaused(true);
        g_jocObjEngine.DetachActiveCache();
        g_d2dVisualizer.ResetTrails();

        JocBackendType targetBackend = (newMode == 2) ? JOC_BACKEND_OPENJOC : JOC_BACKEND_CAVERN;
        for (auto& it : g_playlist) {
            if (it.joc714Cache && (newMode == 0 || it.joc714Cache->backend != targetBackend)) {
                it.joc714Cache.reset();
                it.jocPreloadAttempted = false;
            }
        }
        if (g_fileLoaded.load() && g_currentPlaylistIndex >= 0 &&
            g_currentPlaylistIndex < static_cast<int>(g_playlist.size())) {
            PlayDirectSource(hwnd, g_currentPlaylistIndex, g_currentFrame.load(), g_isPlaying.load());
        }
    }
}

HACCEL CreateMainAccelerators() {
    ACCEL accels[] = {
        { FVIRTKEY | FCONTROL, 'O',      IDM_FILE_OPEN },
        { FVIRTKEY | FCONTROL, 'R',      IDM_FILE_RERENDER_JOC },
        { FVIRTKEY | FCONTROL, 'E',      IDM_FILE_EXPORT_VIDEO },
        { FVIRTKEY | FCONTROL, VK_LEFT,  IDM_PLAY_PREV },
        { FVIRTKEY | FCONTROL, VK_RIGHT, IDM_PLAY_NEXT },
        { FVIRTKEY,            VK_F1,    IDM_HELP_SHORTCUTS }
    };
    return CreateAcceleratorTableW(accels, static_cast<int>(sizeof(accels) / sizeof(accels[0])));
}

bool IsWindowClassName(HWND h, const wchar_t* expected) {
    if (!h) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(h, cls, 64);
    return _wcsicmp(cls, expected) == 0;
}

// Atajos rapidos seguros por foco: jamas interfieren al escribir/pegar en YouTube ni al navegar la lista
bool HandleFocusSafeKeyMessage(HWND hwnd, const MSG& msg) {
    if (msg.message != WM_KEYDOWN) return false;
    HWND hFocus = GetFocus();
    bool isEdit     = IsWindowClassName(hFocus, L"Edit");
    bool isListBox  = IsWindowClassName(hFocus, L"ListBox");
    bool isComboBox = IsWindowClassName(hFocus, L"ComboBox");
    bool isTrackbar = IsWindowClassName(hFocus, TRACKBAR_CLASSW);

    bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool altDown  = (GetKeyState(VK_MENU)    & 0x8000) != 0;

    if (msg.wParam == VK_RETURN && hFocus == hEditYtUrl) {
        QueueYouTubeUrl(hwnd, true);
        return true;
    }
    if (msg.wParam == VK_RETURN && hFocus == hListPlaylist) {
        int sel = static_cast<int>(SendMessageW(hListPlaylist, LB_GETCURSEL, 0, 0));
        if (sel >= 0) PlayPlaylistIndex(hwnd, sel);
        return true;
    }
    if (msg.wParam == VK_DELETE && hFocus == hListPlaylist) {
        RemoveSelectedPlaylistItem(hwnd);
        return true;
    }
    if (ctrlDown && !altDown && msg.wParam == 'V' && !isEdit) {
        PasteYouTubeUrlFromClipboardAndQueue(hwnd);
        return true;
    }

    // Permitir Ctrl+Izq / Ctrl+Der para mover cursor por palabra dentro de cuadros de texto
    if (ctrlDown && isEdit && (msg.wParam == VK_LEFT || msg.wParam == VK_RIGHT)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        return true;
    }

    if (ctrlDown || altDown || isEdit) return false;

    if (msg.wParam == VK_SPACE) {
        if (isComboBox) return false;
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_PLAY_TOGGLE, 0), 0);
        return true;
    }
    if (msg.wParam == VK_LEFT || msg.wParam == VK_RIGHT || msg.wParam == VK_UP || msg.wParam == VK_DOWN) {
        if (isListBox || isComboBox || isTrackbar) return false;
        if (msg.wParam == VK_LEFT)  SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_PLAY_REW_5S, 0), 0);
        if (msg.wParam == VK_RIGHT) SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_PLAY_FWD_5S, 0), 0);
        if (msg.wParam == VK_UP)    SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_PLAY_VOL_UP, 0), 0);
        if (msg.wParam == VK_DOWN)  SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_PLAY_VOL_DOWN, 0), 0);
        return true;
    }

    if (isListBox || isComboBox) return false;

    if (msg.wParam == 'G') {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_AUDIO_LAYOUT_TOGGLE, 0), 0);
        return true;
    }
    if (msg.wParam == 'I') {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_VIEW_OBJECT_IDS, 0), 0);
        return true;
    }
    if (msg.wParam == '0' || msg.wParam == VK_NUMPAD0) {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDM_PLAY_HEAD_FRONT, 0), 0);
        return true;
    }
    return false;
}

void UpdateSliderValueLabels() {
    wchar_t buf[128];
    int rev = static_cast<int>(std::lround(g_roomReverbAmount.load() * 100.0f));
    std::swprintf(buf, 128, Tr(StrId::LBL_REVERB_FMT), rev);
    if (hLabelReverb) SetWindowTextW(hLabelReverb, buf);

    int dep = static_cast<int>(std::lround(g_spatialIntensity.load() * 100.0f));
    std::swprintf(buf, 128, Tr(StrId::LBL_DEPTH_FMT), dep);
    if (hLabelDepth) SetWindowTextW(hLabelDepth, buf);

    int gain = static_cast<int>(std::lround(g_masterGain.load() * 100.0f));
    std::swprintf(buf, 128, Tr(StrId::LBL_GAIN_FMT), gain);
    if (hLabelGain) SetWindowTextW(hLabelGain, buf);

    int lfe = static_cast<int>(std::lround(g_lfeCutoffHz.load()));
    std::swprintf(buf, 128, Tr(StrId::LBL_LFE_HZ_FMT), lfe);
    if (hLabelLfeHz) SetWindowTextW(hLabelLfeHz, buf);
}

void RepopulateComboPreservingSelection(HWND hCombo, const StrId* items, int count, int fallbackSel) {
    if (!hCombo) return;
    g_isRebuildingCombos = true;
    int sel = static_cast<int>(SendMessageW(hCombo, CB_GETCURSEL, 0, 0));
    if (sel < 0 || sel >= count) sel = fallbackSel;
    SendMessageW(hCombo, WM_SETREDRAW, FALSE, 0);
    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < count; ++i) {
        SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(items[i])));
    }
    SendMessageW(hCombo, CB_SETCURSEL, sel, 0);
    SendMessageW(hCombo, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hCombo, NULL, TRUE);
    g_isRebuildingCombos = false;
}

void UpdateChannelLabelsForLayout() {
    int layout = g_speakerLayoutMode.load();
    if (hBtnLayout) {
        StrId sid = g_compactTransportLabels
            ? ((layout == 0) ? StrId::BTN_LAY_TRAP_S  : StrId::BTN_LAY_SQ_S)
            : ((layout == 0) ? StrId::BTN_LAYOUT_TRAP : StrId::BTN_LAYOUT_SQUARE);
        SetWindowTextW(hBtnLayout, Tr(sid));
    }
    if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
}

void RefreshPlaylistUI(bool forceSelectCurrent) {
    if (!hListPlaylist) return;
    static std::vector<std::wstring> s_lastLines;
    static int s_lastPlayingIdx = -1;

    int curYtPref = std::clamp(g_ytCodecPreference.load(std::memory_order_relaxed), 0, 3);
    std::vector<std::wstring> newLines;
    newLines.reserve(g_playlist.size());

    for (size_t i = 0; i < g_playlist.size(); ++i) {
        wchar_t line[512];
        const wchar_t* prefix = (static_cast<int>(i) == g_currentPlaylistIndex) ? L"\u25B6 " : L"   ";
        wchar_t extraTag[96] = L"";
        if (g_playlist[i].jocObjCache) {
            std::swprintf(extraTag, 96, L" [Cav 3D %.0f%%]",
                          g_playlist[i].jocObjCache->GetDecodedPercent());
        } else if (g_playlist[i].joc714Cache) {
            std::swprintf(extraTag, 96, L" [%ls 7.1.4 %.0f%%]",
                          GetJocBackendShortTag(g_playlist[i].joc714Cache->backend),
                          g_playlist[i].joc714Cache->GetDecodedPercent());
        } else if (g_playlist[i].isYouTubeUrl) {
            if (static_cast<int>(i) == g_ytDownloadingIdx.load(std::memory_order_relaxed)) {
                int pct = g_ytDownloadPct.load(std::memory_order_relaxed);
                std::wstring formatTag;
                {
                    std::lock_guard<std::mutex> lock(g_ytLiveStatusMtx);
                    formatTag = g_ytDownloadingFmtId;
                }
                if (formatTag.empty()) std::swprintf(extraTag, 96, L"%ls", Tr(StrId::PL_TAG_YT_CONN));
                else std::swprintf(extraTag, 96, Tr(StrId::PL_TAG_YT_DL_FMT), formatTag.c_str(), std::max(0, pct));
            } else {
                std::wstring cachedFormatId;
                std::wstring videoId = g_playlist[i].ytVideoId.empty()
                    ? YtDiskCacheUtils::ExtractVideoIdFromUrl(g_playlist[i].sourcePathOrUrl)
                    : g_playlist[i].ytVideoId;
                std::wstring cachedPath = YtDiskCacheUtils::FindCachedFile(
                    videoId, curYtPref, g_disableDolbyDrc.load(), cachedFormatId);
                if (!cachedPath.empty()) {
                    std::swprintf(extraTag, 96, Tr(StrId::PL_TAG_YT_CACHE_FMT), cachedFormatId.c_str());
                } else if (curYtPref == 1 && g_playlist[i].ytKnownNo773) {
                    std::swprintf(extraTag, 96, L"%ls", Tr(StrId::PL_TAG_NO_773));
                } else if (curYtPref == 2 && g_playlist[i].ytKnownNo328) {
                    std::swprintf(extraTag, 96, L"%ls", Tr(StrId::PL_TAG_NO_328));
                }
            }
        }
        std::swprintf(line, 512, L"%ls%02zu. %ls%ls", prefix, i + 1, g_playlist[i].title.c_str(), extraTag);
        newLines.emplace_back(line);
    }

    bool trackChanged = (g_currentPlaylistIndex != s_lastPlayingIdx);
    if (newLines == s_lastLines && !forceSelectCurrent && !trackChanged) return;

    int prevTop = static_cast<int>(SendMessageW(hListPlaylist, LB_GETTOPINDEX, 0, 0));
    int prevSel = static_cast<int>(SendMessageW(hListPlaylist, LB_GETCURSEL, 0, 0));

    SendMessageW(hListPlaylist, WM_SETREDRAW, FALSE, 0);
    if (newLines.size() == s_lastLines.size()) {
        for (size_t i = 0; i < newLines.size(); ++i) {
            if (newLines[i] != s_lastLines[i]) {
                SendMessageW(hListPlaylist, LB_DELETESTRING, static_cast<WPARAM>(i), 0);
                SendMessageW(hListPlaylist, LB_INSERTSTRING, static_cast<WPARAM>(i),
                             reinterpret_cast<LPARAM>(newLines[i].c_str()));
            }
        }
    } else {
        SendMessageW(hListPlaylist, LB_RESETCONTENT, 0, 0);
        for (const auto& line : newLines) {
            SendMessageW(hListPlaylist, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
        }
    }

    int desiredSel = (forceSelectCurrent || trackChanged) ? g_currentPlaylistIndex : prevSel;
    if (desiredSel >= 0 && desiredSel < static_cast<int>(newLines.size())) {
        SendMessageW(hListPlaylist, LB_SETCURSEL, desiredSel, 0);
    }
    if (!forceSelectCurrent && !trackChanged && prevTop >= 0 &&
        prevTop < static_cast<int>(newLines.size())) {
        SendMessageW(hListPlaylist, LB_SETTOPINDEX, prevTop, 0);
    }
    SendMessageW(hListPlaylist, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hListPlaylist, NULL, FALSE);

    s_lastLines = std::move(newLines);
    s_lastPlayingIdx = g_currentPlaylistIndex;
}

void ApplyLanguageToUI(HWND hwnd) {
    if (hwnd) SetWindowTextW(hwnd, Tr(StrId::APP_TITLE));

    UpdateTransportBarTexts();

    if (hLblYtUrl)     SetWindowTextW(hLblYtUrl,     Tr(StrId::LBL_YT_URL));
    if (hBtnYtProbe)   SetWindowTextW(hBtnYtProbe,   Tr(StrId::BTN_YT_PROBE));
    if (hBtnYtAddPlay) {
        SetWindowTextW(hBtnYtAddPlay, g_isResolvingYtPlaylist.load(std::memory_order_acquire)
                       ? Tr(StrId::BTN_YT_RESOLVING) : Tr(StrId::BTN_YT_QUEUE_PLAY));
    }

    static constexpr StrId kYtCodecIds[4] = {
        StrId::YT_CODEC_AUTO, StrId::YT_CODEC_773, StrId::YT_CODEC_328, StrId::YT_CODEC_251
    };
    RepopulateComboPreservingSelection(hComboYtCodec, kYtCodecIds, 4, g_ytCodecPreference.load());

    if (hLblSeek)       SetWindowTextW(hLblSeek,       Tr(StrId::LBL_SEEK));
    if (hGrpMediaInfo)  SetWindowTextW(hGrpMediaInfo,  Tr(StrId::GRP_NOW_PLAYING));

    if (hTabMain) {
        static constexpr StrId kTabIds[TAB_COUNT] = {
            StrId::TAB_PLAYLIST, StrId::TAB_LYRICS, StrId::TAB_HEAD360, StrId::TAB_AUDIO_DSP
        };
        for (int t = 0; t < TAB_COUNT; ++t) {
            TCITEMW tie{};
            tie.mask    = TCIF_TEXT;
            tie.pszText = const_cast<LPWSTR>(Tr(kTabIds[t]));
            SendMessageW(hTabMain, TCM_SETITEMW, static_cast<WPARAM>(t), reinterpret_cast<LPARAM>(&tie));
        }
    }

    if (hBtnPlAdd)      SetWindowTextW(hBtnPlAdd,      Tr(StrId::BTN_PL_ADD));
    if (hBtnPlDel)      SetWindowTextW(hBtnPlDel,      Tr(StrId::BTN_PL_DEL));
    if (hBtnPlUp)       SetWindowTextW(hBtnPlUp,       Tr(StrId::BTN_PL_UP));
    if (hBtnPlDown)     SetWindowTextW(hBtnPlDown,     Tr(StrId::BTN_PL_DOWN));
    if (hBtnPlClear)    SetWindowTextW(hBtnPlClear,    Tr(StrId::BTN_PL_CLEAR));
    if (hBtnLyricsLoad) SetWindowTextW(hBtnLyricsLoad, Tr(StrId::LYR_BTN_LOAD));
    UpdateLyricsStatusLabel();

    static constexpr StrId kRotPresetIds[5] = {
        StrId::ROT_PRESET_LS, StrId::ROT_PRESET_LEFT, StrId::ROT_PRESET_FRONT,
        StrId::ROT_PRESET_RS, StrId::ROT_PRESET_BACK
    };
    for (int b = 0; b < 5; ++b) {
        if (hBtnRotPreset[b]) SetWindowTextW(hBtnRotPreset[b], Tr(kRotPresetIds[b]));
    }
    if (hBtnPlusAngles) SetWindowTextW(hBtnPlusAngles, Tr(StrId::BTN_MORE_ANGLES));
    if (hLblHeadHint)   SetWindowTextW(hLblHeadHint,   Tr(StrId::HEAD360_HINT));

    if (hChkWinSpatial) SetWindowTextW(hChkWinSpatial, Tr(StrId::CHK_WIN_SPATIAL));
    if (hLblIamfProf)   SetWindowTextW(hLblIamfProf,   Tr(StrId::LBL_IAMF_PROF));
    if (hLblJocMode)    SetWindowTextW(hLblJocMode,    Tr(StrId::LBL_JOC_ENGINE));
    static constexpr StrId kProfIds[7] = {
        StrId::PROF_AUTO, StrId::PROF_51, StrId::PROF_512, StrId::PROF_514,
        StrId::PROF_71, StrId::PROF_712, StrId::PROF_714
    };
    RepopulateComboPreservingSelection(hComboIamfProfile, kProfIds, 7, g_userIamfProfile.load());

    if (hBtnOpenMmsys)  SetWindowTextW(hBtnOpenMmsys,  Tr(StrId::BTN_OPEN_MMSYS));
    if (hChkBypass)     SetWindowTextW(hChkBypass,     Tr(StrId::CHK_BYPASS));
    if (hChkDrcScale)   SetWindowTextW(hChkDrcScale,   Tr(StrId::CHK_DRC_DISABLE));
    if (hChkLfeFilter)  SetWindowTextW(hChkLfeFilter,  Tr(StrId::CHK_LFE_FILTER));
    static constexpr StrId kJocIds[4] = {
        StrId::JOC_MODE_OFF, StrId::JOC_MODE_CAVERN714, StrId::JOC_MODE_OPENJOC, StrId::JOC_MODE_CAVERN3D
    };
    RepopulateComboPreservingSelection(hComboJocMode, kJocIds, 4, g_jocMode.load());

    if (hGrpVisualizer) SetWindowTextW(hGrpVisualizer, Tr(StrId::GRP_VISUALIZER));

    RebuildAndAttachMainMenu(hwnd);
    UpdateSliderValueLabels();
    UpdateChannelLabelsForLayout();
    UpdateAngleLabel(g_targetYawDegrees.load());
    RefreshPlaylistUI();
    RefreshCurrentMediaInfoUI(true);
    if (hCanvasArtwork)    InvalidateRect(hCanvasArtwork, NULL, FALSE);
    if (hCanvasLyrics)     InvalidateRect(hCanvasLyrics, NULL, FALSE);
    if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
}

void ApplyConfigToStateAndControls(HWND hwnd, const AppConfig& cfg) {
    SetCurrentLang(cfg.language);
    g_showTechnicalInfo = cfg.showTechnicalInfo;

    g_panelVis.youtubeBar  = cfg.showYouTubeBar;
    g_panelVis.controlDeck = cfg.showControlDeck;
    g_activeTab            = std::clamp(cfg.activeTab, 0, TAB_COUNT - 1);
    if (hTabMain) SendMessageW(hTabMain, TCM_SETCURSEL, g_activeTab, 0);

    g_speakerLayoutMode.store(cfg.speakerLayoutMode, std::memory_order_release);
    g_useWindowsSpatializer.store(cfg.useWindowsSpatial, std::memory_order_release);
    g_bypassVirtualization.store(cfg.bypassVirtualization, std::memory_order_release);
    g_disableDolbyDrc.store(cfg.disableDolbyDrc, std::memory_order_release);
    g_userIamfProfile.store(cfg.iamfProfile, std::memory_order_release);
    g_jocMode.store(cfg.jocMode, std::memory_order_release);
    g_masterGain.store(cfg.masterGainPct / 100.0f, std::memory_order_release);
    g_roomReverbAmount.store(cfg.roomReverbPct / 100.0f, std::memory_order_release);
    g_spatialIntensity.store(cfg.spatialDepthPct / 100.0f, std::memory_order_release);
    g_lfeFilterEnabled.store(cfg.lfeFilterEnabled, std::memory_order_release);
    g_lfeCutoffHz.store(static_cast<float>(cfg.lfeCutoffHz), std::memory_order_release);
    g_showJocObjectIds.store(cfg.showJocObjectIds, std::memory_order_release);
    g_ytCodecPreference.store(cfg.ytCodecPreference, std::memory_order_release);
    g_repeatMode.store(cfg.repeatMode, std::memory_order_release);
    g_shuffleEnabled.store(cfg.shuffleEnabled, std::memory_order_release);

    if (cfg.transitionSpeedMode == 0)      g_transitionSpeedFactor = 0.08f;
    else if (cfg.transitionSpeedMode == 2) g_transitionSpeedFactor = 1.00f;
    else                                   g_transitionSpeedFactor = 0.16f;

    g_isRebuildingCombos = true;
    SendMessageW(hChkWinSpatial, BM_SETCHECK, cfg.useWindowsSpatial ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hChkBypass,     BM_SETCHECK, cfg.bypassVirtualization ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hChkDrcScale,   BM_SETCHECK, cfg.disableDolbyDrc ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(hChkLfeFilter,  BM_SETCHECK, cfg.lfeFilterEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(hSliderLfeHz,   cfg.lfeFilterEnabled ? TRUE : FALSE);

    SendMessageW(hSliderReverb,  TBM_SETPOS, TRUE, cfg.roomReverbPct);
    SendMessageW(hSliderDepth,   TBM_SETPOS, TRUE, cfg.spatialDepthPct);
    SendMessageW(hSliderGain,    TBM_SETPOS, TRUE, cfg.masterGainPct);
    SendMessageW(hSliderLfeHz,   TBM_SETPOS, TRUE, cfg.lfeCutoffHz);

    SendMessageW(hComboYtCodec,     CB_SETCURSEL, cfg.ytCodecPreference, 0);
    SendMessageW(hComboIamfProfile, CB_SETCURSEL, cfg.iamfProfile, 0);
    SendMessageW(hComboJocMode,     CB_SETCURSEL, cfg.jocMode, 0);
    g_isRebuildingCombos = false;

    if (hEditMediaInfo) {
        SendMessageW(hEditMediaInfo, WM_SETFONT,
                     reinterpret_cast<WPARAM>(g_showTechnicalInfo ? hFontMono : hFontRegular), TRUE);
    }
    g_d2dVisualizer.SetCameraImmediate(static_cast<float>(cfg.cam3DYawDeg),
                                       static_cast<float>(cfg.cam3DPitchDeg),
                                       static_cast<float>(cfg.cam3DZoomPct) / 100.0f);
    ApplyPanelVisibilityToControls();
    ApplyLanguageToUI(hwnd);
    SyncAudioControlEnableStates();
}

void SaveCurrentConfigToDisk(HWND hwnd) {
    g_appConfig.language             = GetCurrentLang();
    g_appConfig.showTechnicalInfo    = g_showTechnicalInfo;
    g_appConfig.showYouTubeBar       = g_panelVis.youtubeBar;
    g_appConfig.showControlDeck      = g_panelVis.controlDeck;
    g_appConfig.activeTab            = std::clamp(g_activeTab, 0, TAB_COUNT - 1);
    g_appConfig.showJocObjectIds     = g_showJocObjectIds.load(std::memory_order_acquire);
    {
        float cy = -22.0f, cp = 18.0f, cz = 1.0f;
        g_d2dVisualizer.GetCameraState(cy, cp, cz);
        g_appConfig.cam3DYawDeg   = std::clamp(static_cast<int>(std::lround(cy)), -180, 180);
        g_appConfig.cam3DPitchDeg = std::clamp(static_cast<int>(std::lround(cp)), -80, 85);
        g_appConfig.cam3DZoomPct  = std::clamp(static_cast<int>(std::lround(cz * 100.0f)), 55, 220);
    }
    g_appConfig.speakerLayoutMode    = g_speakerLayoutMode.load(std::memory_order_acquire);
    g_appConfig.useWindowsSpatial    = g_useWindowsSpatializer.load(std::memory_order_acquire);
    g_appConfig.bypassVirtualization = g_bypassVirtualization.load(std::memory_order_acquire);
    g_appConfig.disableDolbyDrc      = g_disableDolbyDrc.load(std::memory_order_acquire);
    g_appConfig.iamfProfile          = g_userIamfProfile.load(std::memory_order_acquire);
    g_appConfig.jocMode              = g_jocMode.load(std::memory_order_acquire);
    g_appConfig.masterGainPct        = std::clamp(static_cast<int>(std::lround(g_masterGain.load() * 100.0f)), 10, 150);
    g_appConfig.roomReverbPct        = std::clamp(static_cast<int>(std::lround(g_roomReverbAmount.load() * 100.0f)), 0, 100);
    g_appConfig.spatialDepthPct      = std::clamp(static_cast<int>(std::lround(g_spatialIntensity.load() * 100.0f)), 0, 100);
    g_appConfig.lfeFilterEnabled     = g_lfeFilterEnabled.load(std::memory_order_acquire);
    g_appConfig.lfeCutoffHz          = std::clamp(static_cast<int>(std::lround(g_lfeCutoffHz.load())), 60, 160);
    g_appConfig.ytCodecPreference    = std::clamp(g_ytCodecPreference.load(std::memory_order_acquire), 0, 3);
    g_appConfig.repeatMode           = std::clamp(g_repeatMode.load(std::memory_order_acquire), 0, 2);
    g_appConfig.shuffleEnabled       = g_shuffleEnabled.load(std::memory_order_acquire);
    if (std::fabs(g_transitionSpeedFactor - 0.08f) < 0.02f)      g_appConfig.transitionSpeedMode = 0;
    else if (g_transitionSpeedFactor >= 0.99f)                   g_appConfig.transitionSpeedMode = 2;
    else                                                         g_appConfig.transitionSpeedMode = 1;

    ConfigIni::CaptureWindowPlacement(hwnd, g_appConfig);
    ConfigIni::Save(g_appConfig);
}

void RelayoutWindow(HWND hwnd, int clientW, int clientH) {
    if (!hGrpVisualizer || !hCanvasVisualizer || clientW <= 100 || clientH <= 100) return;

    int margin = DpiScale(12);
    int gap    = DpiScale(4);
    int fullW  = std::max<int>(DpiScale(640), clientW - margin * 2);

    int hRow1 = DpiScale(28);
    int hRow2 = DpiScale(25);
    int hRow3 = DpiScale(23);

    int curY = DpiScale(8);
    int yRow1 = curY; curY += hRow1 + gap;

    int yRow2 = curY;
    if (g_panelVis.youtubeBar) curY += hRow2 + gap;

    int yRow3 = curY; curY += hRow3 + gap;

    int availMidAndVis = std::max<int>(DpiScale(220), clientH - curY - DpiScale(8));
    int hMidBand = g_panelVis.controlDeck
        ? std::clamp<int>(static_cast<int>(availMidAndVis * 0.34f), DpiScale(218), DpiScale(276))
        : 0;

    int yMid = curY;
    if (g_panelVis.controlDeck) curY += hMidBand + gap;
    int yVis = curY;
    int hVis = std::max<int>(DpiScale(180), clientH - yVis - DpiScale(8));

    HDWP hdwp = BeginDeferWindowPos(96);
    auto Place = [&](HWND h, int x, int y, int w, int ht) {
        if (!h) return;
        if (hdwp) hdwp = DeferWindowPos(hdwp, h, NULL, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);
        else SetWindowPos(h, NULL, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);
    };

    // Fila 1: Transporte responsivo (etiquetas completas >=1160 DIPs, compactas sin recortes <1160 DIPs)
    bool wantCompactTransport = (clientW < DpiScale(1160));
    if (wantCompactTransport != g_compactTransportLabels) {
        g_compactTransportLabels = wantCompactTransport;
        UpdateTransportBarTexts();
    }

    int timeW = DpiScale(116);
    int barW  = std::max<int>(DpiScale(460), fullW - timeW - DpiScale(6));
    int wAdd  = 0, wPrev = 0, wRew = 0, wPlay = 0, wFwd = 0, wNext = 0, wShuf = 0, wRep = 0;
    if (g_compactTransportLabels) {
        wAdd  = static_cast<int>(barW * 0.125f);
        wPrev = static_cast<int>(barW * 0.080f);
        wRew  = static_cast<int>(barW * 0.075f);
        wPlay = static_cast<int>(barW * 0.135f);
        wFwd  = static_cast<int>(barW * 0.075f);
        wNext = static_cast<int>(barW * 0.080f);
        wShuf = static_cast<int>(barW * 0.115f);
        wRep  = static_cast<int>(barW * 0.125f);
    } else {
        wAdd  = static_cast<int>(barW * 0.145f);
        wPrev = static_cast<int>(barW * 0.105f);
        wRew  = static_cast<int>(barW * 0.072f);
        wPlay = static_cast<int>(barW * 0.145f);
        wFwd  = static_cast<int>(barW * 0.072f);
        wNext = static_cast<int>(barW * 0.105f);
        wShuf = static_cast<int>(barW * 0.095f);
        wRep  = static_cast<int>(barW * 0.098f);
    }
    int wLay = std::max<int>(DpiScale(84), barW - (wAdd + wPrev + wRew + wPlay + wFwd + wNext + wShuf + wRep) - gap * 8);

    int curX = margin;
    Place(hBtnAddFiles,  curX, yRow1, wAdd,  hRow1); curX += wAdd  + gap;
    Place(hBtnPrevTrack, curX, yRow1, wPrev, hRow1); curX += wPrev + gap;
    Place(hBtnRew5s,     curX, yRow1, wRew,  hRow1); curX += wRew  + gap;
    Place(hBtnPlay,      curX, yRow1, wPlay, hRow1); curX += wPlay + gap;
    Place(hBtnFwd5s,     curX, yRow1, wFwd,  hRow1); curX += wFwd  + gap;
    Place(hBtnNextTrack, curX, yRow1, wNext, hRow1); curX += wNext + gap;
    Place(hBtnShuffle,   curX, yRow1, wShuf, hRow1); curX += wShuf + gap;
    Place(hBtnRepeat,    curX, yRow1, wRep,  hRow1); curX += wRep  + gap;
    Place(hBtnLayout,    curX, yRow1, wLay,  hRow1); curX += wLay  + DpiScale(6);
    Place(hLabelTime,    curX, yRow1 + DpiScale(5), timeW, DpiScale(20));

    // Fila 2: Barra de YouTube responsiva (colapsable)
    if (g_panelVis.youtubeBar) {
        int lblYtW     = (clientW < DpiScale(920)) ? DpiScale(76)  : DpiScale(84);
        int ytCodecW   = (clientW < DpiScale(920)) ? DpiScale(145) : DpiScale(170);
        int btnProbeW  = (clientW < DpiScale(920)) ? DpiScale(118) : DpiScale(138);
        int btnYtPlayW = (clientW < DpiScale(920)) ? DpiScale(150) : DpiScale(180);
        int editYtW    = std::max<int>(DpiScale(100), fullW - (lblYtW + ytCodecW + btnProbeW + btnYtPlayW + DpiScale(24)));
        curX = margin;
        Place(hLblYtUrl,     curX, yRow2 + DpiScale(3), lblYtW, DpiScale(20)); curX += lblYtW + gap;
        Place(hEditYtUrl,    curX, yRow2, editYtW, hRow2);                     curX += editYtW + DpiScale(5);
        Place(hComboYtCodec, curX, yRow2, ytCodecW, DpiScale(160));            curX += ytCodecW + DpiScale(5);
        Place(hBtnYtProbe,   curX, yRow2, btnProbeW, hRow2);                   curX += btnProbeW + DpiScale(5);
        Place(hBtnYtAddPlay, curX, yRow2, btnYtPlayW, hRow2);
    }

    // Fila 3: Barra de progreso
    int lblSeekW = DpiScale(64);
    Place(hLblSeek,    margin, yRow3 + DpiScale(2), lblSeekW, DpiScale(19));
    Place(hSliderSeek, margin + lblSeekW + DpiScale(3), yRow3, fullW - lblSeekW - DpiScale(3), hRow3);

    // Banda media unificada: Izquierda (Caratula + Info) | Derecha (TabControl 5 pestanas)
    if (g_panelVis.controlDeck) {
        float leftRatio = g_showTechnicalInfo ? 0.48f : 0.42f;
        int leftMin = g_showTechnicalInfo ? DpiScale(360) : DpiScale(320);
        int leftMax = g_showTechnicalInfo ? DpiScale(920) : DpiScale(780);
        int leftW  = std::clamp<int>(static_cast<int>(fullW * leftRatio), leftMin, leftMax);
        if (fullW - leftW - DpiScale(8) < DpiScale(380)) {
            leftW = std::max<int>(DpiScale(280), fullW - DpiScale(388));
        }
        int rightX = margin + leftW + DpiScale(8);
        int rightW = std::max<int>(DpiScale(320), fullW - leftW - DpiScale(8));

        // Tarjeta izquierda: En Reproduccion (Caratula cuadrada + Info legible)
        Place(hGrpMediaInfo, margin, yMid, leftW, hMidBand);
        int cardPadX   = DpiScale(10);
        int cardTop    = yMid + DpiScale(20);
        int cardInnerH = std::max<int>(DpiScale(60), hMidBand - DpiScale(28));
        int cardInnerW = std::max<int>(DpiScale(120), leftW - cardPadX * 2);
        int artSide    = std::clamp<int>(std::min<int>(cardInnerH, static_cast<int>(cardInnerW * 0.36f)),
                                         DpiScale(88), DpiScale(210));
        int artY       = cardTop + (cardInnerH - artSide) / 2;
        Place(hCanvasArtwork, margin + cardPadX, artY, artSide, artSide);

        int infoX = margin + cardPadX + artSide + DpiScale(10);
        int infoW = std::max<int>(DpiScale(80), (margin + leftW - cardPadX) - infoX);
        Place(hEditMediaInfo, infoX, cardTop, infoW, cardInnerH);

        // Panel derecho con 5 pestanas nativas Common Controls v6
        Place(hTabMain, rightX, yMid, rightW, hMidBand);

        RECT rcPage{ rightX, yMid, rightX + rightW, yMid + hMidBand };
        if (hTabMain) SendMessageW(hTabMain, TCM_ADJUSTRECT, FALSE, reinterpret_cast<LPARAM>(&rcPage));
        int pagePad = DpiScale(8);
        int pageX   = rcPage.left + pagePad;
        int pageY   = rcPage.top + DpiScale(6);
        int pageW   = std::max<int>(DpiScale(160), (rcPage.right - rcPage.left) - pagePad * 2);
        int pageH   = std::max<int>(DpiScale(80),  (rcPage.bottom - rcPage.top) - DpiScale(12));

        // Tab 0: Lista de Reproduccion
        int plBtnH    = DpiScale(24);
        int plListH   = std::max<int>(DpiScale(50), pageH - plBtnH - DpiScale(6));
        int plBtnArea = pageW;
        int plBtnW    = (plBtnArea - gap * 4) / 5;
        int plBtnY    = pageY + plListH + DpiScale(6);
        Place(hListPlaylist, pageX, pageY, pageW, plListH);
        Place(hBtnPlAdd,   pageX + 0 * (plBtnW + gap), plBtnY, plBtnW, plBtnH);
        Place(hBtnPlDel,   pageX + 1 * (plBtnW + gap), plBtnY, plBtnW, plBtnH);
        Place(hBtnPlUp,    pageX + 2 * (plBtnW + gap), plBtnY, plBtnW, plBtnH);
        Place(hBtnPlDown,  pageX + 3 * (plBtnW + gap), plBtnY, plBtnW, plBtnH);
        Place(hBtnPlClear, pageX + 4 * (plBtnW + gap), plBtnY, plBtnArea - 4 * (plBtnW + gap), plBtnH);

        // Tab 1: Letras (.lrc / texto)
        int lyrTopH   = DpiScale(24);
        int btnLoadW  = DpiScale(106);
        int btnOffW   = DpiScale(42);
        int btnOffRst = DpiScale(36);
        int rightCtrlW = btnOffW * 2 + btnOffRst + btnLoadW + DpiScale(12);
        int lblStatW  = std::max<int>(DpiScale(80), pageW - rightCtrlW - DpiScale(8));
        Place(hLblLyricsStatus, pageX, pageY + DpiScale(3), lblStatW, DpiScale(18));
        int lyrCtrlX = pageX + lblStatW + DpiScale(8);
        Place(hBtnLyrOffDec,  lyrCtrlX, pageY, btnOffW,  lyrTopH); lyrCtrlX += btnOffW + DpiScale(3);
        Place(hBtnLyrOffRst,  lyrCtrlX, pageY, btnOffRst,lyrTopH); lyrCtrlX += btnOffRst + DpiScale(3);
        Place(hBtnLyrOffInc,  lyrCtrlX, pageY, btnOffW,  lyrTopH); lyrCtrlX += btnOffW + DpiScale(6);
        Place(hBtnLyricsLoad, lyrCtrlX, pageY, pageX + pageW - lyrCtrlX, lyrTopH);
        Place(hCanvasLyrics,  pageX, pageY + lyrTopH + DpiScale(6), pageW,
              std::max<int>(DpiScale(50), pageH - lyrTopH - DpiScale(6)));

        // Tab 2: Giro de Cabeza 360
        Place(hLabelAngle, pageX + DpiScale(2), pageY + DpiScale(2), pageW - DpiScale(4), DpiScale(19));
        Place(hSliderYaw,  pageX, pageY + DpiScale(22), pageW, DpiScale(30));

        int rotGapX = DpiScale(6);
        int rotGapY = DpiScale(5);
        int rotBtnW = (pageW - rotGapX * 2) / 3;
        int rotBtnH = DpiScale(26);
        int rotRow1Y = pageY + DpiScale(58);
        int rotRow2Y = rotRow1Y + rotBtnH + rotGapY;
        Place(hBtnRotPreset[0], pageX + 0 * (rotBtnW + rotGapX), rotRow1Y, rotBtnW, rotBtnH);
        Place(hBtnRotPreset[1], pageX + 1 * (rotBtnW + rotGapX), rotRow1Y, rotBtnW, rotBtnH);
        Place(hBtnRotPreset[2], pageX + 2 * (rotBtnW + rotGapX), rotRow1Y, pageW - 2 * (rotBtnW + rotGapX), rotBtnH);
        Place(hBtnRotPreset[3], pageX + 0 * (rotBtnW + rotGapX), rotRow2Y, rotBtnW, rotBtnH);
        Place(hBtnRotPreset[4], pageX + 1 * (rotBtnW + rotGapX), rotRow2Y, rotBtnW, rotBtnH);
        Place(hBtnPlusAngles,  pageX + 2 * (rotBtnW + rotGapX), rotRow2Y, pageW - 2 * (rotBtnW + rotGapX), rotBtnH);
        Place(hLblHeadHint,    pageX + DpiScale(2), rotRow2Y + rotBtnH + DpiScale(10), pageW - DpiScale(4),
              std::max<int>(DpiScale(20), pageY + pageH - (rotRow2Y + rotBtnH + DpiScale(10))));

        // Tab 3: Audio y DSP (2 columnas simetricas, etiquetas encima de cada slider)
        int colGap = DpiScale(14);
        int colW   = (pageW - colGap) / 2;
        int col1X  = pageX;
        int col2X  = pageX + colW + colGap;

        int rowStep = std::max<int>(DpiScale(38), (pageH - DpiScale(48)) / 3);
        Place(hChkWinSpatial, col1X, pageY + DpiScale(2),  colW, DpiScale(20));
        Place(hChkBypass,     col1X, pageY + DpiScale(24), colW, DpiScale(20));

        int sldBaseY = pageY + DpiScale(48);
        Place(hLabelReverb,  col1X, sldBaseY + 0 * rowStep, colW, DpiScale(16));
        Place(hSliderReverb, col1X - gap, sldBaseY + 0 * rowStep + DpiScale(16), colW + gap, DpiScale(22));

        Place(hLabelDepth,   col1X, sldBaseY + 1 * rowStep, colW, DpiScale(16));
        Place(hSliderDepth,  col1X - gap, sldBaseY + 1 * rowStep + DpiScale(16), colW + gap, DpiScale(22));

        Place(hLabelGain,    col1X, sldBaseY + 2 * rowStep, colW, DpiScale(16));
        Place(hSliderGain,   col1X - gap, sldBaseY + 2 * rowStep + DpiScale(16), colW + gap, DpiScale(22));

        int rightColW = pageX + pageW - col2X;
        Place(hLblIamfProf,      col2X, pageY + DpiScale(1),  rightColW, DpiScale(16));
        Place(hComboIamfProfile, col2X, pageY + DpiScale(18), rightColW, DpiScale(200));
        Place(hChkDrcScale,      col2X, pageY + DpiScale(44), rightColW, DpiScale(20));
        Place(hLblJocMode,       col2X, pageY + DpiScale(67), rightColW, DpiScale(16));
        Place(hComboJocMode,     col2X, pageY + DpiScale(84), rightColW, DpiScale(180));

        int lfeRowY = pageY + DpiScale(114);
        int lfeChkW = std::clamp<int>(static_cast<int>(rightColW * 0.48f), DpiScale(115), DpiScale(165));
        Place(hChkLfeFilter, col2X, lfeRowY, lfeChkW, DpiScale(20));
        Place(hLabelLfeHz,   col2X + lfeChkW + DpiScale(4), lfeRowY + DpiScale(2),
              std::max<int>(DpiScale(60), rightColW - lfeChkW - DpiScale(4)), DpiScale(18));
        Place(hSliderLfeHz,  col2X - gap, lfeRowY + DpiScale(22), rightColW + gap, DpiScale(27));
    }

    // Visualizador Direct2D (siempre visible, expande su altura util dinamicamente)
    Place(hGrpVisualizer,    margin, yVis, fullW, hVis);
    Place(hCanvasVisualizer, margin + DpiScale(8), yVis + DpiScale(18),
          std::max<int>(DpiScale(100), fullW - DpiScale(16)),
          std::max<int>(DpiScale(100), hVis - DpiScale(25)));

    if (hdwp) EndDeferWindowPos(hdwp);
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    if (hCanvasArtwork && g_panelVis.controlDeck) InvalidateRect(hCanvasArtwork, NULL, FALSE);
    if (hCanvasLyrics  && g_panelVis.controlDeck && g_activeTab == TAB_LYRICS) InvalidateRect(hCanvasLyrics, NULL, FALSE);
    if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
}

inline float ReadCubicFractionalDelay(const float* buffer, int writePos, float delaySamples) {
    float readPos = static_cast<float>(writePos) - delaySamples;
    while (readPos < 0.0f) readPos += static_cast<float>(DELAY_BUFFER_SIZE);

    int idx1 = static_cast<int>(readPos);
    float frac = readPos - static_cast<float>(idx1);

    int i0 = (idx1 - 1 + DELAY_BUFFER_SIZE) & DELAY_MASK;
    int i1 = idx1 & DELAY_MASK;
    int i2 = (idx1 + 1) & DELAY_MASK;
    int i3 = (idx1 + 2) & DELAY_MASK;

    float y0 = buffer[i0], y1 = buffer[i1], y2 = buffer[i2], y3 = buffer[i3];
    float c0 = y1;
    float c1 = 0.5f * (y2 - y0);
    float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);

    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

inline void PanRotatedChannelToWindows71(float sample, float relAngleDeg, float winBus71[8]) {
    float cwDeg = std::fmod(relAngleDeg, 360.0f);
    if (cwDeg < 0.0f) cwDeg += 360.0f;

    static constexpr float RING_DEG[8] = { 0.0f, 30.0f, 95.0f, 145.0f, 215.0f, 265.0f, 330.0f, 360.0f };
    static constexpr int   RING_CH[8]  = { 2,    1,     7,     5,      4,      6,      0,      2      };

    for (int seg = 0; seg < 7; ++seg) {
        if (cwDeg >= RING_DEG[seg] && cwDeg <= RING_DEG[seg + 1]) {
            float span = RING_DEG[seg + 1] - RING_DEG[seg];
            float u = (span > 0.01f) ? ((cwDeg - RING_DEG[seg]) / span) : 0.0f;
            winBus71[RING_CH[seg]]     += sample * std::cos(u * (PI * 0.5f));
            winBus71[RING_CH[seg + 1]] += sample * std::sin(u * (PI * 0.5f));
            return;
        }
    }
    winBus71[2] += sample;
}

DWORD WINAPI DecoderThreadProc(LPVOID) {
    constexpr size_t CHUNK_FRAMES = 1024;
    std::vector<float> decodeScratch(CHUNK_FRAMES * MAX_LOGICAL_CHANNELS, 0.0f);

    while (!g_stopDecoderFlag.load(std::memory_order_acquire)) {
        if (WaitForSingleObject(g_hStopDecoderEvent, 5) == WAIT_OBJECT_0) {
            break;
        }

        bool directSpatial = g_admNativeSpatialActive.load(std::memory_order_acquire) ||
                             g_jocObjNativeSpatialActive.load(std::memory_order_acquire);
        if (!directSpatial && g_flushRingOnSeek.exchange(false, std::memory_order_acq_rel)) {
            int64_t seekFrame = g_pendingSeekFrame.exchange(-1, std::memory_order_acq_rel);
            if (seekFrame >= 0) {
                if (g_admEngine.IsActive()) {
                    g_admEngine.SeekToSample(static_cast<uint64_t>(seekFrame));
                } else if (g_jocObjEngine.IsActive()) {
                    g_jocObjEngine.SeekToSample(static_cast<uint64_t>(seekFrame));
                } else if (g_joc714Engine.IsActive()) {
                    g_joc714Engine.SeekToSample(static_cast<uint64_t>(seekFrame));
                } else {
                    g_decoder.SeekToFrame(static_cast<uint64_t>(seekFrame));
                }
                g_currentFrame.store(static_cast<uint64_t>(seekFrame), std::memory_order_release);
            }
            g_ringBuffer.BeginCoordinatedFlush();
        }

        if (!g_decoderReady.load(std::memory_order_acquire)) {
            continue;
        }

        uint64_t activeEpoch = g_ringBuffer.producerEpoch.load(std::memory_order_acquire);
        size_t availRead = g_ringBuffer.AvailableToRead();
        uint32_t pct = static_cast<uint32_t>(std::min<size_t>(100, (availRead * 100) / (g_ringBuffer.capacityFrames - 1)));
        g_lastBufferFillPct.store(pct, std::memory_order_relaxed);

        if (directSpatial) continue;

        if (g_ringBuffer.AvailableToWrite() >= CHUNK_FRAMES) {
            bool hitEof = false;
            bool needsBuffering = false;
            uint32_t busCh = g_ringBuffer.channels;
            uint32_t decoded = 0;

            if (g_admEngine.IsActive()) {
                g_joc714Buffering.store(false, std::memory_order_release);
                decoded = g_admEngine.ReadProjected12ChBlock(
                    decodeScratch.data(), static_cast<uint32_t>(CHUNK_FRAMES), hitEof);
            } else if (g_joc714Engine.IsActive()) {
                decoded = g_joc714Engine.ReadFramesInterleaved(
                    decodeScratch.data(), static_cast<uint32_t>(CHUNK_FRAMES), hitEof, needsBuffering);
                g_joc714Buffering.store(needsBuffering, std::memory_order_release);
            } else if (g_jocObjEngine.IsActive()) {
                decoded = g_jocObjEngine.ReadProjected12ChBlock(
                    decodeScratch.data(), static_cast<uint32_t>(CHUNK_FRAMES), hitEof, needsBuffering);
                g_joc714Buffering.store(needsBuffering, std::memory_order_release);
            } else {
                g_joc714Buffering.store(false, std::memory_order_release);
                decoded = g_decoder.DecodeIntoScratchBlock(
                    decodeScratch.data(), static_cast<uint32_t>(CHUNK_FRAMES), hitEof, busCh);
            }

            if (g_stopDecoderFlag.load(std::memory_order_acquire)) break;
            if (decoded > 0) {
                g_ringBuffer.WriteFrames(decodeScratch.data(), decoded, activeEpoch);
            }
            if (hitEof) {
                g_ringBuffer.streamEof.store(true, std::memory_order_release);
                if (g_ringBuffer.AvailableToRead() == 0) {
                    if (g_playlist.size() > 1) {
                        g_trackFinishedTrigger.store(true, std::memory_order_release);
                    } else {
                        if (g_admEngine.IsActive()) g_admEngine.SeekToSample(0);
                        else if (g_jocObjEngine.IsActive()) g_jocObjEngine.SeekToSample(0);
                        else if (g_joc714Engine.IsActive()) g_joc714Engine.SeekToSample(0);
                        else g_decoder.SeekToFrame(0);
                        g_currentFrame.store(0, std::memory_order_release);
                        g_ringBuffer.BeginCoordinatedFlush();
                    }
                }
            }
        }
    }
    return 0;
}

bool StopDecoderThread() {
    g_decoderReady.store(false, std::memory_order_release);
    g_stopDecoderFlag.store(true, std::memory_order_release);
    if (g_hStopDecoderEvent) SetEvent(g_hStopDecoderEvent);
    if (g_hDecoderThread) {
        DWORD w = WaitForSingleObject(g_hDecoderThread, 4000);
        if (w == WAIT_OBJECT_0) {
            CloseHandle(g_hDecoderThread);
            g_hDecoderThread = NULL;
            return true;
        }
        return false;
    }
    return true;
}

bool StartDecoderThread() {
    if (!StopDecoderThread()) return false;
    g_stopDecoderFlag.store(false, std::memory_order_release);
    if (!g_hStopDecoderEvent) {
        g_hStopDecoderEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!g_hStopDecoderEvent) return false;
    }
    ResetEvent(g_hStopDecoderEvent);

    g_hDecoderThread = CreateThread(NULL, 0, DecoderThreadProc, NULL, 0, NULL);
    if (!g_hDecoderThread) return false;
    g_decoderReady.store(true, std::memory_order_release);
    return true;
}

void PreloadRingBufferBeforePlayback(uint32_t sampleRate) {
    size_t targetFrames = std::min<size_t>(
        g_ringBuffer.capacityFrames / 4,
        static_cast<size_t>((sampleRate * 160ULL) / 1000ULL)
    );
    for (int step = 0; step < 60; ++step) {
        if (g_ringBuffer.AvailableToRead() >= targetFrames || g_ringBuffer.streamEof.load(std::memory_order_acquire)) {
            break;
        }
        Sleep(4);
    }
}

void RenderSpatialAndRoomMix(const float* ringScratch, size_t framesRead, uint32_t frameCount,
                             uint32_t busCh, uint32_t outChannels, float sampleRate,
                             float* pOutBuffer, SpatialScene& scene) {
    float targetYaw     = g_targetYawDegrees.load(std::memory_order_relaxed);
    int   layoutMode    = g_speakerLayoutMode.load(std::memory_order_relaxed);
    int   activeProf    = g_activeOutputProfile.load(std::memory_order_relaxed);
    float roomAmt       = g_roomReverbAmount.load(std::memory_order_relaxed);
    float intensity     = g_spatialIntensity.load(std::memory_order_relaxed);
    float masterVol     = g_masterGain.load(std::memory_order_relaxed);
    bool  bypass3D      = g_bypassVirtualization.load(std::memory_order_relaxed);
    bool  useWinSpatial = g_useWindowsSpatializer.load(std::memory_order_relaxed) && !bypass3D;
    bool  useLfeLp      = g_lfeFilterEnabled.load(std::memory_order_relaxed);
    float lfeHz         = g_lfeCutoffHz.load(std::memory_order_relaxed);

    g_lfeFilter.UpdateCoefficients(lfeHz, sampleRate);

    bool anySolo = false, muteState[MAX_LOGICAL_CHANNELS], soloState[MAX_LOGICAL_CHANNELS];
    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        muteState[c] = g_channelMute[c].load(std::memory_order_relaxed);
        soloState[c] = g_channelSolo[c].load(std::memory_order_relaxed);
        if (soloState[c]) anySolo = true;
    }

    float maxITDSamples = 0.00069f * sampleRate;
    float lowSplitAlpha = std::clamp<float>(2.0f * PI * 340.0f / sampleRate, 0.01f, 0.25f);

    float blockPeakRaw[MAX_LOGICAL_CHANNELS] = { 0.0f };
    float blockPeakOutL = 0.0f, blockPeakOutR = 0.0f;

    for (uint32_t i = 0; i < frameCount; ++i) {
        float* frameOut = pOutBuffer + i * outChannels;
        if (i >= framesRead) {
            std::fill(frameOut, frameOut + outChannels, 0.0f);
            continue;
        }

        float diffYaw = targetYaw - g_smoothedYaw;
        while (diffYaw > 180.0f)  diffYaw -= 360.0f;
        while (diffYaw < -180.0f) diffYaw += 360.0f;
        g_smoothedYaw += 0.0008f * diffYaw;
        if (g_smoothedYaw > 180.0f)  g_smoothedYaw -= 360.0f;
        if (g_smoothedYaw < -180.0f) g_smoothedYaw += 360.0f;

        scene.Clear();
        if (busCh == 1) {
            scene.bedSamples[2] = ringScratch[i];
        } else {
            uint32_t limitCh = std::min<uint32_t>(busCh, MAX_LOGICAL_CHANNELS);
            for (uint32_t ch = 0; ch < limitCh; ++ch) {
                scene.bedSamples[ch] = ringScratch[i * busCh + ch];
            }
        }
        ApplyOutputDownmix12(
            scene.bedSamples,
            g_sourceNativeProfile.load(std::memory_order_relaxed),
            activeProf);

        int maxLogical = (busCh == 1) ? 3 : static_cast<int>(std::min<uint32_t>(busCh, MAX_LOGICAL_CHANNELS));

        if (useWinSpatial && outChannels == 8) {
            float winBus71[8] = { 0.0f };

            for (int ch = 0; ch < maxLogical; ++ch) {
                if (busCh == 1 && ch != 2) continue;
                float sample = scene.bedSamples[ch];
                if (ch == 3 && useLfeLp) sample = g_lfeFilter.Process(sample);

                float absRaw = std::fabs(sample);
                if (absRaw > blockPeakRaw[ch]) blockPeakRaw[ch] = absRaw;
                if (muteState[ch] || (anySolo && !soloState[ch])) continue;

                if (ch == 3) {
                    winBus71[3] += sample;
                } else {
                    float procSample = sample;
                    if (IsCeilingChannel(ch)) {
                        ChannelDSP& dsp = g_dsp[ch];
                        if (!dsp.filtersInitialized) dsp.Reset(sampleRate);
                        float elevShaped = dsp.elevZenithL.Process(dsp.elevNotchL.Process(sample));
                        procSample = sample * 0.45f + elevShaped * 0.55f;
                    }
                    float spkDeg = GetSpeakerAngle(ch, layoutMode, activeProf);
                    PanRotatedChannelToWindows71(procSample, spkDeg - g_smoothedYaw, winBus71);
                }
            }

            if (roomAmt > 0.01f) {
                float wL = 0.0f, wR = 0.0f;
                g_roomDsp.Process(winBus71[0] + winBus71[2] * 0.7f, winBus71[1] + winBus71[2] * 0.7f, roomAmt * 0.45f, wL, wR);
                winBus71[6] += wL * 0.30f;
                winBus71[7] += wR * 0.30f;
            }

            for (int c = 0; c < 8; ++c) frameOut[c] = std::tanh(winBus71[c] * masterVol * 0.85f);

            float estL = std::fabs(frameOut[0] + frameOut[2] * 0.707f + frameOut[6] * 0.8f + frameOut[4] * 0.7f + frameOut[3] * 0.35f);
            float estR = std::fabs(frameOut[1] + frameOut[2] * 0.707f + frameOut[7] * 0.8f + frameOut[5] * 0.7f + frameOut[3] * 0.35f);
            if (estL > blockPeakOutL) blockPeakOutL = std::min<float>(1.0f, estL * 0.7f);
            if (estR > blockPeakOutR) blockPeakOutR = std::min<float>(1.0f, estR * 0.7f);
            continue;
        }

        float dryL = 0.0f, dryR = 0.0f;

        for (int ch = 0; ch < maxLogical; ++ch) {
            if (busCh == 1 && ch != 2) continue;
            float sample = scene.bedSamples[ch];
            if (ch == 3 && useLfeLp) sample = g_lfeFilter.Process(sample);

            float absRaw = std::fabs(sample);
            if (absRaw > blockPeakRaw[ch]) blockPeakRaw[ch] = absRaw;
            if (muteState[ch] || (anySolo && !soloState[ch])) continue;

            if (bypass3D) {
                if (ch == 0) dryL += sample;
                else if (ch == 1) dryR += sample;
                else if (ch == 2) { dryL += sample * 0.7071f; dryR += sample * 0.7071f; }
                else if (ch == 3) { dryL += sample * 0.50f;   dryR += sample * 0.50f; }
                else if (ch == 4 || ch == 6 || ch == 8 || ch == 10) dryL += sample * 0.7071f;
                else if (ch == 5 || ch == 7 || ch == 9 || ch == 11) dryR += sample * 0.7071f;
                continue;
            }

            if (ch == 3) { dryL += sample * 0.45f; dryR += sample * 0.45f; continue; }

            bool isTop = IsCeilingChannel(ch);
            float spkDeg = GetSpeakerAngle(ch, layoutMode, activeProf);
            float relAngleRad = (spkDeg - g_smoothedYaw) * DEG2RAD;
            float sinTheta = std::sin(relAngleRad), cosTheta = std::cos(relAngleRad);
            float absSin = std::fabs(sinTheta);

            float elevScale = isTop ? 0.643f : 1.0f;
            float woodworth = 0.5f * (absSin + std::asin(absSin)) * elevScale;
            float delayL = (sinTheta > 0.0f) ? (woodworth * maxITDSamples) : 0.0f;
            float delayR = (sinTheta < 0.0f) ? (woodworth * maxITDSamples) : 0.0f;

            ChannelDSP& dsp = g_dsp[ch];
            if (!dsp.filtersInitialized) dsp.Reset(sampleRate);

            dsp.delayLineL[dsp.writePos] = sample;
            dsp.delayLineR[dsp.writePos] = sample;
            float delL = ReadCubicFractionalDelay(dsp.delayLineL, dsp.writePos, delayL);
            float delR = ReadCubicFractionalDelay(dsp.delayLineR, dsp.writePos, delayR);

            if (!isTop) {
                float torsoDelay = (cosTheta >= 0.0f) ? (0.00025f * sampleRate) : (0.00045f * sampleRate);
                float torsoEchoL = ReadCubicFractionalDelay(dsp.delayLineL, dsp.writePos, delayL + torsoDelay);
                float torsoEchoR = ReadCubicFractionalDelay(dsp.delayLineR, dsp.writePos, delayR + torsoDelay);
                delL += torsoEchoL * (cosTheta >= 0.0f ? 0.12f : -0.15f) * intensity;
                delR += torsoEchoR * (cosTheta >= 0.0f ? 0.12f : -0.15f) * intensity;
            }
            dsp.writePos = (dsp.writePos + 1) & DELAY_MASK;

            dsp.lowFreqSplitL += lowSplitAlpha * (delL - dsp.lowFreqSplitL);
            dsp.lowFreqSplitR += lowSplitAlpha * (delR - dsp.lowFreqSplitR);
            float highBandL = delL - dsp.lowFreqSplitL;
            float highBandR = delR - dsp.lowFreqSplitR;

            float ildDepth = isTop ? (0.48f + 0.22f * intensity) : (0.64f + 0.30f * intensity);
            float ildPanL = std::pow(std::clamp<float>(0.5f * (1.0f - sinTheta * ildDepth), 0.06f, 1.0f), 0.72f);
            float ildPanR = std::pow(std::clamp<float>(0.5f * (1.0f + sinTheta * ildDepth), 0.06f, 1.0f), 0.72f);
            float lowPanL = 0.5f * (1.0f - sinTheta * 0.22f * elevScale);
            float lowPanR = 0.5f * (1.0f + sinTheta * 0.22f * elevScale);

            float shCoeffL = (sinTheta > 0.0f) ? (1.0f - sinTheta * 0.55f * intensity * elevScale) : 1.0f;
            float shCoeffR = (sinTheta < 0.0f) ? (1.0f + sinTheta * 0.55f * intensity * elevScale) : 1.0f;
            dsp.headShadowL += shCoeffL * (highBandL - dsp.headShadowL);
            dsp.headShadowR += shCoeffR * (highBandR - dsp.headShadowR);

            float earL = dsp.lowFreqSplitL * lowPanL + (highBandL * (1.0f - 0.50f * intensity) + dsp.headShadowL * (0.50f * intensity)) * ildPanL;
            float earR = dsp.lowFreqSplitR * lowPanR + (highBandR * (1.0f - 0.50f * intensity) + dsp.headShadowR * (0.50f * intensity)) * ildPanR;

            if (isTop) {
                float topL = dsp.elevZenithL.Process(dsp.elevNotchL.Process(earL));
                float topR = dsp.elevZenithR.Process(dsp.elevNotchR.Process(earR));
                dryL += earL * (1.0f - intensity) + topL * intensity;
                dryR += earR * (1.0f - intensity) + topR * intensity;
            } else {
                float frontFilteredL = dsp.frontNotchL.Process(dsp.frontConchaL.Process(earL));
                float frontFilteredR = dsp.frontNotchR.Process(dsp.frontConchaR.Process(earR));
                float rearFilteredL  = dsp.rearShelfL.Process(dsp.rearNotchL.Process(dsp.rearBlauertL.Process(earL)));
                float rearFilteredR  = dsp.rearShelfR.Process(dsp.rearNotchR.Process(dsp.rearBlauertR.Process(earR)));

                float frontWeight   = (cosTheta > 0.0f) ? (cosTheta * intensity) : 0.0f;
                float rearWeight    = (cosTheta < 0.0f) ? (-cosTheta * intensity) : 0.0f;
                float neutralWeight = 1.0f - frontWeight - rearWeight;

                dryL += earL * neutralWeight + frontFilteredL * frontWeight + rearFilteredL * rearWeight;
                dryR += earR * neutralWeight + frontFilteredR * frontWeight + rearFilteredR * rearWeight;
            }
        }

        float wetL = 0.0f, wetR = 0.0f;
        if (!bypass3D && roomAmt > 0.01f) g_roomDsp.Process(dryL, dryR, roomAmt, wetL, wetR);

        float outL = bypass3D ? std::tanh(dryL * masterVol * 0.70f) : std::tanh((dryL * (1.0f - roomAmt * 0.22f) + wetL) * masterVol * 0.66f);
        float outR = bypass3D ? std::tanh(dryR * masterVol * 0.70f) : std::tanh((dryR * (1.0f - roomAmt * 0.22f) + wetR) * masterVol * 0.66f);

        frameOut[0] = outL;
        frameOut[1] = outR;
        if (outChannels > 2) std::fill(frameOut + 2, frameOut + outChannels, 0.0f);

        if (std::fabs(outL) > blockPeakOutL) blockPeakOutL = std::fabs(outL);
        if (std::fabs(outR) > blockPeakOutR) blockPeakOutR = std::fabs(outR);
    }

    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        float prev = g_meterRaw[c].load(std::memory_order_relaxed);
        g_meterRaw[c].store((blockPeakRaw[c] > prev) ? blockPeakRaw[c] : (prev * 0.88f), std::memory_order_relaxed);
    }
    g_meterOutL.store((blockPeakOutL > g_meterOutL.load(std::memory_order_relaxed)) ? blockPeakOutL : (g_meterOutL.load(std::memory_order_relaxed) * 0.88f), std::memory_order_relaxed);
    g_meterOutR.store((blockPeakOutR > g_meterOutR.load(std::memory_order_relaxed)) ? blockPeakOutR : (g_meterOutR.load(std::memory_order_relaxed) * 0.88f), std::memory_order_relaxed);
}

void ConsumeAndRenderWasapiBlock(float* pOutBuffer, uint32_t frameCount, uint32_t outChannels, float sampleRate,
                                 float* ringScratch, SpatialScene& scene) {
    struct CallbackScope {
        CallbackScope()  { g_wasapiInCallback.store(true, std::memory_order_seq_cst); }
        ~CallbackScope() { g_wasapiInCallback.store(false, std::memory_order_release); }
    } cbScope;

    bool playingNow = g_isPlaying.load(std::memory_order_acquire);
    if (!g_fileLoaded.load(std::memory_order_acquire) || !playingNow) {
        std::fill(pOutBuffer, pOutBuffer + frameCount * outChannels, 0.0f);
        for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) g_meterRaw[c].store(g_meterRaw[c].load() * 0.85f);
        g_meterOutL.store(g_meterOutL.load() * 0.85f);
        g_meterOutR.store(g_meterOutR.load() * 0.85f);
        return;
    }

    uint32_t busCh = g_ringBuffer.channels;
    bool hitEofEmpty = false;
    bool isBuffering714 = g_joc714Buffering.load(std::memory_order_acquire) && (g_ringBuffer.AvailableToRead() < frameCount);
    size_t framesRead = g_ringBuffer.ReadFrames(ringScratch, frameCount, hitEofEmpty, playingNow && !isBuffering714);

    if (framesRead > 0) {
        g_currentFrame.fetch_add(framesRead, std::memory_order_release);
    } else if (hitEofEmpty) {
        if (g_playlist.size() > 1 || g_repeatMode.load(std::memory_order_relaxed) != REPEAT_ONE) {
            g_trackFinishedTrigger.store(true, std::memory_order_release);
        } else {
            g_pendingSeekFrame.store(0, std::memory_order_release);
            g_flushRingOnSeek.store(true, std::memory_order_release);
            g_currentFrame.store(0, std::memory_order_release);
        }
    }

    RenderSpatialAndRoomMix(ringScratch, framesRead, frameCount, busCh, outChannels, sampleRate, pOutBuffer, scene);
}

static int SpatialBridge_GetActiveProfile() { return g_activeOutputProfile.load(std::memory_order_relaxed); }
static int SpatialBridge_GetNativeProfile() { return g_sourceNativeProfile.load(std::memory_order_relaxed); }
static bool SpatialBridge_HasMultiTracks()  { return g_playlist.size() > 1 || g_repeatMode.load(std::memory_order_relaxed) != REPEAT_ONE; }
static size_t SpatialBridge_GetRingAvail()  { return g_ringBuffer.AvailableToRead(); }
static float SpatialBridge_ProcessLfe(float sample, float cutoffHz, float sr) {
    g_lfeFilter.UpdateCoefficients(cutoffHz, sr);
    return g_lfeFilter.Process(sample);
}
static size_t SpatialBridge_ReadRing(float* dst, size_t count, bool& outEof, bool playingNow,
                                     bool isBuf714, uint32_t& outBusCh) {
    outBusCh = g_ringBuffer.channels;
    return g_ringBuffer.ReadFrames(dst, count, outEof, playingNow && !isBuf714);
}

DWORD WINAPI WasapiRenderThreadProc(LPVOID) {    
    g_wasapiState.store(WASAPI_STATE_STARTING, std::memory_order_release);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    HMODULE hAvrt = LoadLibraryW(L"avrt.dll");
    FnAvSetMmThreadCharacteristicsW fnAvSet     = hAvrt ? reinterpret_cast<FnAvSetMmThreadCharacteristicsW>(GetProcAddress(hAvrt, "AvSetMmThreadCharacteristicsW")) : NULL;
    FnAvRevertMmThreadCharacteristics fnAvRevert = hAvrt ? reinterpret_cast<FnAvRevertMmThreadCharacteristics>(GetProcAddress(hAvrt, "AvRevertMmThreadCharacteristics")) : NULL;
    DWORD mmcssTaskIdx = 0;
    HANDLE hMmcss = fnAvSet ? fnAvSet(L"Pro Audio", &mmcssTaskIdx) : NULL;

    IMMDeviceEnumerator* pEnumerator = NULL;
    IMMDevice* pDevice = NULL;
    IAudioClient* pAudioClient = NULL;
    IAudioClient2_Local* pAudioClient2 = NULL;
    IAudioRenderClient* pRenderClient = NULL;
    HANDLE hBufferEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

    HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator_Local, NULL, CLSCTX_ALL,
                                  IID_IMMDeviceEnumerator_Local, reinterpret_cast<void**>(&pEnumerator));
    if (SUCCEEDED(hr)) hr = pEnumerator->GetDefaultAudioEndpoint(eRender, eConsole, &pDevice);
    if (SUCCEEDED(hr)) hr = pDevice->Activate(IID_IAudioClient_Local, CLSCTX_ALL, NULL, reinterpret_cast<void**>(&pAudioClient));

    bool wantWinSpatial = g_useWindowsSpatializer.load() && !g_bypassVirtualization.load();
    uint32_t activeChannels = wantWinSpatial ? 8 : 2;
    uint32_t sampleRate = (g_activeSampleRate > 0) ? g_activeSampleRate : 48000;

    g_wasapiRunningAdmMode.store(g_admEngine.IsActive(), std::memory_order_release);
    g_wasapiRunningJocObjMode.store(g_jocObjEngine.IsActive(), std::memory_order_release);
    if (wantWinSpatial && g_admEngine.IsActive()) {
        AdmHostBridge admBridge{};
        admBridge.hStopEvent                = g_hStopWasapiEvent;
        admBridge.expectedSampleRate        = sampleRate;
        admBridge.pSmoothedYaw              = &g_smoothedYaw;
        admBridge.pStopFlag                 = &g_stopWasapiFlag;
        admBridge.pInCallback               = &g_wasapiInCallback;
        admBridge.pDeviceInvalidated        = &g_wasapiDeviceInvalidated;
        admBridge.pWasapiState              = &g_wasapiState;
        admBridge.pActiveOutChannels        = &g_wasapiActiveOutChannels;
        admBridge.pSpatialActive            = &g_spatialAudioActive;
        admBridge.pSpatialDynamicMode       = &g_spatialDynamicMode;
        admBridge.pAdmNativeSpatialActive   = &g_admNativeSpatialActive;
        admBridge.pFileLoaded               = &g_fileLoaded;
        admBridge.pIsPlaying                = &g_isPlaying;
        admBridge.pCurrentFrame             = &g_currentFrame;
        admBridge.pPendingSeekFrame         = &g_pendingSeekFrame;
        admBridge.pFlushRingOnSeek          = &g_flushRingOnSeek;
        admBridge.pTrackFinishedTrigger     = &g_trackFinishedTrigger;
        admBridge.pTargetYawDegrees         = &g_targetYawDegrees;
        admBridge.pSpeakerLayoutMode        = &g_speakerLayoutMode;
        admBridge.pMasterGain               = &g_masterGain;
        admBridge.pLfeFilterEnabled         = &g_lfeFilterEnabled;
        admBridge.pLfeCutoffHz              = &g_lfeCutoffHz;
        admBridge.pChannelMute              = g_channelMute;
        admBridge.pChannelSolo              = g_channelSolo;
        admBridge.pMeterRaw                 = g_meterRaw;
        admBridge.pMeterOutL                 = &g_meterOutL;
        admBridge.pMeterOutR                 = &g_meterOutR;
        admBridge.getActiveProfile          = &SpatialBridge_GetActiveProfile;
        admBridge.getSpeakerAngle           = &GetSpeakerAngle;
        admBridge.hasMultiplePlaylistTracks = &SpatialBridge_HasMultiTracks;
        admBridge.processLfeFilter          = &SpatialBridge_ProcessLfe;

        SpatialRunResult admRes = g_admEngine.RunAdmSpatialSession(admBridge, WASAPI_STATE_READY);
        if (admRes == SPATIAL_RUN_STOPPED_NORMALLY) {
            if (hBufferEvent) CloseHandle(hBufferEvent);
            if (pAudioClient) pAudioClient->Release();
            if (pDevice)      pDevice->Release();
            if (pEnumerator)  pEnumerator->Release();
            if (hMmcss && fnAvRevert) fnAvRevert(hMmcss);
            if (hAvrt) FreeLibrary(hAvrt);
            CoUninitialize();
            g_wasapiState.store(WASAPI_STATE_STOPPED, std::memory_order_release);
            return 0;
        }
    }
    if (wantWinSpatial && g_jocObjEngine.IsActive()) {
        AdmHostBridge objBridge{};
        objBridge.hStopEvent                = g_hStopWasapiEvent;
        objBridge.expectedSampleRate        = sampleRate;
        objBridge.pSmoothedYaw              = &g_smoothedYaw;
        objBridge.pStopFlag                 = &g_stopWasapiFlag;
        objBridge.pInCallback               = &g_wasapiInCallback;
        objBridge.pDeviceInvalidated        = &g_wasapiDeviceInvalidated;
        objBridge.pWasapiState              = &g_wasapiState;
        objBridge.pActiveOutChannels        = &g_wasapiActiveOutChannels;
        objBridge.pSpatialActive            = &g_spatialAudioActive;
        objBridge.pSpatialDynamicMode       = &g_spatialDynamicMode;
        objBridge.pAdmNativeSpatialActive   = &g_jocObjNativeSpatialActive;
        objBridge.pFileLoaded               = &g_fileLoaded;
        objBridge.pIsPlaying                = &g_isPlaying;
        objBridge.pCurrentFrame             = &g_currentFrame;
        objBridge.pPendingSeekFrame         = &g_pendingSeekFrame;
        objBridge.pFlushRingOnSeek          = &g_flushRingOnSeek;
        objBridge.pTrackFinishedTrigger     = &g_trackFinishedTrigger;
        objBridge.pTargetYawDegrees         = &g_targetYawDegrees;
        objBridge.pSpeakerLayoutMode        = &g_speakerLayoutMode;
        objBridge.pMasterGain               = &g_masterGain;
        objBridge.pLfeFilterEnabled         = &g_lfeFilterEnabled;
        objBridge.pLfeCutoffHz              = &g_lfeCutoffHz;
        objBridge.pChannelMute              = g_channelMute;
        objBridge.pChannelSolo              = g_channelSolo;
        objBridge.pMeterRaw                 = g_meterRaw;
        objBridge.pMeterOutL                = &g_meterOutL;
        objBridge.pMeterOutR                = &g_meterOutR;
        objBridge.getActiveProfile          = &SpatialBridge_GetActiveProfile;
        objBridge.getSpeakerAngle           = &GetSpeakerAngle;
        objBridge.hasMultiplePlaylistTracks = &SpatialBridge_HasMultiTracks;
        objBridge.processLfeFilter          = &SpatialBridge_ProcessLfe;

        SpatialRunResult objRes = g_jocObjEngine.RunJocObjectsSpatialSession(
            objBridge, WASAPI_STATE_READY, &g_joc714Buffering);
        if (objRes == SPATIAL_RUN_STOPPED_NORMALLY) {
            if (hBufferEvent) CloseHandle(hBufferEvent);
            if (pAudioClient) pAudioClient->Release();
            if (pDevice)      pDevice->Release();
            if (pEnumerator)  pEnumerator->Release();
            if (hMmcss && fnAvRevert) fnAvRevert(hMmcss);
            if (hAvrt) FreeLibrary(hAvrt);
            CoUninitialize();
            g_wasapiState.store(WASAPI_STATE_STOPPED, std::memory_order_release);
            return 0;
        }
    }

    if (wantWinSpatial) {
        SpatialAudioHostBridge bridge{};
        bridge.hStopEvent           = g_hStopWasapiEvent;
        bridge.expectedSampleRate   = sampleRate;
        bridge.pSmoothedYaw         = &g_smoothedYaw;
        bridge.pStopFlag            = &g_stopWasapiFlag;
        bridge.pInCallback          = &g_wasapiInCallback;
        bridge.pDeviceInvalidated   = &g_wasapiDeviceInvalidated;
        bridge.pWasapiState         = &g_wasapiState;
        bridge.pActiveOutChannels   = &g_wasapiActiveOutChannels;
        bridge.pSpatialActive       = &g_spatialAudioActive;
        bridge.pSpatialDynamicMode  = &g_spatialDynamicMode;
        bridge.pFileLoaded          = &g_fileLoaded;
        bridge.pIsPlaying           = &g_isPlaying;
        bridge.pCurrentFrame        = &g_currentFrame;
        bridge.pPendingSeekFrame    = &g_pendingSeekFrame;
        bridge.pFlushRingOnSeek     = &g_flushRingOnSeek;
        bridge.pTrackFinishedTrigger= &g_trackFinishedTrigger;
        bridge.pJocBuffering        = &g_joc714Buffering;
        bridge.pTargetYawDegrees    = &g_targetYawDegrees;
        bridge.pSpeakerLayoutMode   = &g_speakerLayoutMode;
        bridge.pMasterGain          = &g_masterGain;
        bridge.pLfeFilterEnabled    = &g_lfeFilterEnabled;
        bridge.pLfeCutoffHz         = &g_lfeCutoffHz;
        bridge.pChannelMute         = g_channelMute;
        bridge.pChannelSolo         = g_channelSolo;
        bridge.pMeterRaw            = g_meterRaw;
        bridge.pMeterOutL           = &g_meterOutL;
        bridge.pMeterOutR           = &g_meterOutR;
        bridge.getActiveProfile     = &SpatialBridge_GetActiveProfile;
        bridge.getNativeProfile    = &SpatialBridge_GetNativeProfile;
        bridge.getSpeakerAngle      = &GetSpeakerAngle;
        bridge.hasMultiplePlaylistTracks = &SpatialBridge_HasMultiTracks;
        bridge.processLfeFilter     = &SpatialBridge_ProcessLfe;
        bridge.readRingFrames       = &SpatialBridge_ReadRing;
        bridge.getRingAvailRead     = &SpatialBridge_GetRingAvail;

        SpatialRunResult spRes = RunSpatialAudioSession(bridge, WASAPI_STATE_READY);
        if (spRes == SPATIAL_RUN_STOPPED_NORMALLY) {
            if (hBufferEvent) CloseHandle(hBufferEvent);
            if (pAudioClient) pAudioClient->Release();
            if (pDevice)      pDevice->Release();
            if (pEnumerator)  pEnumerator->Release();
            if (hMmcss && fnAvRevert) fnAvRevert(hMmcss);
            if (hAvrt) FreeLibrary(hAvrt);
            CoUninitialize();
            g_wasapiState.store(WASAPI_STATE_STOPPED, std::memory_order_release);
            return 0;
        }
    }

    if (SUCCEEDED(hr)) {
        if (SUCCEEDED(pAudioClient->QueryInterface(IID_IAudioClient2_Local, reinterpret_cast<void**>(&pAudioClient2))) && pAudioClient2) {
            AudioClientProperties_Local props = { 0 };
            props.cbSize     = sizeof(AudioClientProperties_Local);
            props.bIsOffload = FALSE;
            props.eCategory  = wantWinSpatial ? 4 : 0;
            props.Options    = wantWinSpatial ? 0x00 : 0x01;
            if (FAILED(pAudioClient2->SetClientProperties(&props)) && !wantWinSpatial) {
                props.Options = 0x00;
                pAudioClient2->SetClientProperties(&props);
            }
        }

        WAVEFORMATEXTENSIBLE wfx = { 0 };
        wfx.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
        wfx.Format.nChannels            = static_cast<WORD>(activeChannels);
        wfx.Format.nSamplesPerSec       = sampleRate;
        wfx.Format.wBitsPerSample       = 32;
        wfx.Format.nBlockAlign          = (wfx.Format.nChannels * wfx.Format.wBitsPerSample) / 8;
        wfx.Format.nAvgBytesPerSec      = wfx.Format.nSamplesPerSec * wfx.Format.nBlockAlign;
        wfx.Format.cbSize               = 22;
        wfx.Samples.wValidBitsPerSample = 32;
        wfx.dwChannelMask               = (activeChannels == 8) ? KSAUDIO_SPEAKER_7POINT1_SURROUND : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
        wfx.SubFormat                   = SUBTYPE_IEEE_FLOAT_Local;

        DWORD streamFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        hr = pAudioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, 300000, 0, reinterpret_cast<WAVEFORMATEX*>(&wfx), NULL);

        if (FAILED(hr) && activeChannels == 8) {
            activeChannels = 2;
            wfx.Format.nChannels       = 2;
            wfx.Format.nBlockAlign     = 8;
            wfx.Format.nAvgBytesPerSec = sampleRate * 8;
            wfx.dwChannelMask          = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
            hr = pAudioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, 300000, 0, reinterpret_cast<WAVEFORMATEX*>(&wfx), NULL);
        }

        if (FAILED(hr) && !wantWinSpatial && pAudioClient2) {
         AudioClientProperties_Local fallbackProps = { 0 };
         fallbackProps.cbSize     = sizeof(AudioClientProperties_Local);
         fallbackProps.bIsOffload = FALSE;
         fallbackProps.eCategory  = 0;
         fallbackProps.Options    = 0x00; // Desactivar RAW si el driver lo rechaza
         pAudioClient2->SetClientProperties(&fallbackProps);
         hr = pAudioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags, 300000, 0, reinterpret_cast<WAVEFORMATEX*>(&wfx), NULL);
     }
    }

    UINT32 bufferFrameCount = 0;
    if (SUCCEEDED(hr) && !hBufferEvent) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = pAudioClient->SetEventHandle(hBufferEvent);
    if (SUCCEEDED(hr)) hr = pAudioClient->GetBufferSize(&bufferFrameCount);
    if (SUCCEEDED(hr)) hr = pAudioClient->GetService(IID_IAudioRenderClient_Local, reinterpret_cast<void**>(&pRenderClient));

    if (FAILED(hr)) {
        g_wasapiState.store(WASAPI_STATE_FAILED, std::memory_order_release);
    } else {
        g_wasapiActiveOutChannels.store(static_cast<int>(activeChannels), std::memory_order_release);
        std::vector<float> ringScratch(static_cast<size_t>(bufferFrameCount + 256) * MAX_LOGICAL_CHANNELS, 0.0f);
        SpatialScene scene;

        BYTE* pData = NULL;
        if (SUCCEEDED(pRenderClient->GetBuffer(bufferFrameCount, &pData))) {
            std::memset(pData, 0, bufferFrameCount * activeChannels * sizeof(float));
            pRenderClient->ReleaseBuffer(bufferFrameCount, 0);
        }

        if (SUCCEEDED(pAudioClient->Start())) {
            g_wasapiState.store(WASAPI_STATE_READY, std::memory_order_release);
            HANDLE events[2] = { g_hStopWasapiEvent, hBufferEvent };

            while (!g_stopWasapiFlag.load(std::memory_order_acquire)) {
                DWORD waitRes = WaitForMultipleObjects(2, events, FALSE, INFINITE);
                if (waitRes == WAIT_OBJECT_0 || g_stopWasapiFlag.load(std::memory_order_acquire)) {
                    break;
                }
                if (waitRes != WAIT_OBJECT_0 + 1) {
                    break;
                }

                UINT32 numFramesPadding = 0;
                HRESULT padHr = pAudioClient->GetCurrentPadding(&numFramesPadding);
                if (padHr == AUDCLNT_E_DEVICE_INVALIDATED) {
                    g_wasapiDeviceInvalidated.store(true, std::memory_order_release);
                    break;
                }
                if (FAILED(padHr)) break;

                UINT32 numFramesAvailable = (bufferFrameCount > numFramesPadding) ? (bufferFrameCount - numFramesPadding) : 0;
                if (numFramesAvailable > 0) {
                    if (numFramesAvailable * MAX_LOGICAL_CHANNELS > ringScratch.size()) {
                        numFramesAvailable = static_cast<UINT32>(ringScratch.size() / MAX_LOGICAL_CHANNELS);
                    }
                    BYTE* pRenderBuffer = NULL;
                    HRESULT getHr = pRenderClient->GetBuffer(numFramesAvailable, &pRenderBuffer);
                    if (getHr == AUDCLNT_E_DEVICE_INVALIDATED) {
                        g_wasapiDeviceInvalidated.store(true, std::memory_order_release);
                        break;
                    }
                    if (SUCCEEDED(getHr)) {
                        ConsumeAndRenderWasapiBlock(reinterpret_cast<float*>(pRenderBuffer), numFramesAvailable,
                                                    activeChannels, static_cast<float>(sampleRate),
                                                    ringScratch.data(), scene);
                        pRenderClient->ReleaseBuffer(numFramesAvailable, 0);
                    }
                }
            }
            pAudioClient->Stop();
        } else {
            g_wasapiState.store(WASAPI_STATE_FAILED, std::memory_order_release);
        }
    }

    if (hBufferEvent) CloseHandle(hBufferEvent);
    if (pRenderClient) pRenderClient->Release();
    if (pAudioClient2) pAudioClient2->Release();
    if (pAudioClient) pAudioClient->Release();
    if (pDevice) pDevice->Release();
    if (pEnumerator) pEnumerator->Release();
    if (hMmcss && fnAvRevert) fnAvRevert(hMmcss);
    if (hAvrt) FreeLibrary(hAvrt);
    CoUninitialize();

    if (g_wasapiState.load(std::memory_order_acquire) != WASAPI_STATE_FAILED) {
        g_wasapiState.store(WASAPI_STATE_STOPPED, std::memory_order_release);
    }
    return 0;
}

bool StopWasapiEngine() {
    g_wasapiState.store(WASAPI_STATE_STOPPING, std::memory_order_release);
    g_stopWasapiFlag.store(true, std::memory_order_release);
    if (g_hStopWasapiEvent) SetEvent(g_hStopWasapiEvent);
    if (g_hWasapiThread) {
        DWORD w = WaitForSingleObject(g_hWasapiThread, 4000);
        if (w == WAIT_OBJECT_0) {
            CloseHandle(g_hWasapiThread);
            g_hWasapiThread = NULL;
            g_wasapiState.store(WASAPI_STATE_STOPPED, std::memory_order_release);
            return true;
        }
        return false;
    }
    g_wasapiState.store(WASAPI_STATE_STOPPED, std::memory_order_release);
    return true;
}

bool StartWasapiEngine(uint32_t sampleRate) {
    if (!StopWasapiEngine()) return false;
    g_wasapiDeviceInvalidated.store(false, std::memory_order_release);
    g_activeSampleRate = sampleRate;
    g_stopWasapiFlag.store(false, std::memory_order_release);
    if (!g_hStopWasapiEvent) {
        g_hStopWasapiEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!g_hStopWasapiEvent) return false;
    }
    ResetEvent(g_hStopWasapiEvent);
    g_wasapiState.store(WASAPI_STATE_STARTING, std::memory_order_release);

    g_hWasapiThread = CreateThread(NULL, 0, WasapiRenderThreadProc, NULL, 0, NULL);
    if (!g_hWasapiThread) {
        g_wasapiState.store(WASAPI_STATE_FAILED, std::memory_order_release);
        return false;
    }

    for (int i = 0; i < 300; ++i) {
        int st = g_wasapiState.load(std::memory_order_acquire);
        if (st == WASAPI_STATE_READY) return true;
        if (st == WASAPI_STATE_FAILED) return false;
        Sleep(5);
    }
    return (g_wasapiState.load(std::memory_order_acquire) != WASAPI_STATE_FAILED);
}

void UpdateAngleLabel(float angle) {
    wchar_t buf[256];
    const wchar_t* desc = Tr(StrId::ANGLE_DESC_FRONT);
    if (angle >= -52.0f && angle <= -22.0f) desc = Tr(StrId::ANGLE_DESC_FL);
    else if (angle >= 22.0f && angle <= 52.0f) desc = Tr(StrId::ANGLE_DESC_FR);
    else if (angle > 75.0f && angle < 122.0f) desc = Tr(StrId::ANGLE_DESC_RS);
    else if (angle < -75.0f && angle > -122.0f) desc = Tr(StrId::ANGLE_DESC_LS);
    else if (angle >= 122.0f && angle < 162.0f) desc = Tr(StrId::ANGLE_DESC_BR);
    else if (angle <= -122.0f && angle > -162.0f) desc = Tr(StrId::ANGLE_DESC_BL);
    else if (angle >= 162.0f || angle <= -162.0f) desc = Tr(StrId::ANGLE_DESC_BACK);

    std::swprintf(buf, 256, Tr(StrId::ANGLE_FMT),
        angle, desc, g_autoOrbit360 ? Tr(StrId::ANGLE_ORBIT_TAG) : L"");
    if (hLabelAngle) SetWindowTextW(hLabelAngle, buf);
}

void StartSmoothHeadTransition(int targetDegrees) {
    g_autoOrbit360 = false;
    g_animGoalYawDegrees = static_cast<float>(targetDegrees);
    if (g_transitionSpeedFactor >= 0.99f) {
        g_isAnimatingYaw = false;
        g_targetYawDegrees.store(g_animGoalYawDegrees);
        SendMessageW(hSliderYaw, TBM_SETPOS, TRUE, targetDegrees + 180);
        UpdateAngleLabel(g_animGoalYawDegrees);
    } else {
        g_isAnimatingYaw = true;
    }
}

bool RunHiddenProcess(wchar_t* cmdLine, std::string& outStdOut, DWORD& outExitCode, bool mergeStderr = false) {
    outStdOut.clear();
    outExitCode = 1;

    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
    HANDLE hReadOut = NULL, hWriteOut = NULL;
    if (!CreatePipe(&hReadOut, &hWriteOut, &sa, 0)) return false;
    SetHandleInformation(hReadOut, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNullErr = NULL;
    if (!mergeStderr) {
        hNullErr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }

    STARTUPINFOW si = { sizeof(STARTUPINFOW) };
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = hWriteOut;
    si.hStdError  = mergeStderr ? hWriteOut : hNullErr;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi = { 0 };
    BOOL started = CreateProcessW(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(hWriteOut);
    if (hNullErr) CloseHandle(hNullErr);

    if (!started) {
        CloseHandle(hReadOut);
        return false;
    }

    char buffer[4096];
    DWORD bytesRead = 0;
    while (ReadFile(hReadOut, buffer, sizeof(buffer), &bytesRead, NULL) && bytesRead > 0) {
        outStdOut.append(buffer, bytesRead);
    }
    CloseHandle(hReadOut);

    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &outExitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

size_t GetTotalJocCacheRamBytes() {
    size_t total = 0;
    for (const auto& it : g_playlist) {
        if (it.joc714Cache) total += it.joc714Cache->GetCurrentRamBytes();
        if (it.jocObjCache) total += it.jocObjCache->GetCurrentRamBytes();
    }
    return total;
}

void EnforceJoc714CacheBudget(int preserveIdxA, int preserveIdxB) {
    while (GetTotalJocCacheRamBytes() > MAX_JOC_RAM_CACHE_BYTES) {
        int evictIdx = -1;
        uint64_t oldestSeq = UINT64_MAX;
        for (size_t i = 0; i < g_playlist.size(); ++i) {
            int idx = static_cast<int>(i);
            if (idx == preserveIdxA || idx == preserveIdxB) continue;
            if ((g_playlist[i].joc714Cache || g_playlist[i].jocObjCache) &&
                g_playlist[i].jocLastUsedSeq < oldestSeq) {
                oldestSeq = g_playlist[i].jocLastUsedSeq;
                evictIdx = idx;
            }
        }
        if (evictIdx < 0) break;
        g_playlist[evictIdx].joc714Cache.reset();
        g_playlist[evictIdx].jocObjCache.reset();
        g_playlist[evictIdx].jocPreloadAttempted = false;
    }
}

void PrepareNextTrackJocPreloadWorker(HWND hwnd, int targetIdx, std::wstring path, uint32_t sr, JocBackendType backend) {
    auto* res = new AsyncJocPreloadResult();
    res->targetPlaylistIndex = targetIdx;
    res->sourcePath = path;
    std::wstring errNote;
    res->cache = Joc714RamEngine::BuildCacheFromFile(path, sr, backend, errNote);
    if (res->cache && !res->cache->diskCachePath.empty()) {
        CacheIndexUtils::RegisterCacheEntry(res->cache->diskCachePath, path);
    }
    g_isPreparingJocPreload.store(false, std::memory_order_release);
    PostMessageW(hwnd, WM_APP_JOC_PRELOAD_READY, 0, reinterpret_cast<LPARAM>(res));
}

std::wstring BuildMediaInfoReport(const wchar_t* displayTitle, uint32_t sampleRate, uint64_t totalFrames) {
    double durationSec = (sampleRate > 0) ? (static_cast<double>(totalFrames) / sampleRate) : 0.0;
    int mins = static_cast<int>(durationSec) / 60;
    double secs = durationSec - (mins * 60);
    int secsInt = static_cast<int>(secs);

    std::wstring ytLive = GetYtLiveStatus();
    std::wstring ytStatusLine = ytLive.empty() ? L"" : (L"\r\n" + ytLive);

    if (!g_showTechnicalInfo) {
        // Modo legible para usuario promedio: claro, ordenado y sin jerga innecesaria
        wchar_t fmtLine[256] = L"";
        const wchar_t* profName = GetProfileDisplayName(g_decoder.effectiveProfile);
        if (g_admEngine.IsActive()) {
            int dynObjs = g_admEngine.GetDynamicObjectCount();
            if (dynObjs > 0) {
                std::swprintf(fmtLine, 256, L"%ls  \u00B7  %d %ls", Tr(StrId::FMT_ADM_ATMOS), dynObjs, Tr(StrId::INFO_OBJ_UNIT));
            } else {
                std::swprintf(fmtLine, 256, L"%ls  \u00B7  %ls", Tr(StrId::FMT_ADM_ATMOS), profName);
            }
        } else if (g_jocObjEngine.IsActive() || g_joc714Engine.IsActive() || g_decoder.hasJocSignaling) {
            std::swprintf(fmtLine, 256, L"%ls  \u00B7  %ls", Tr(StrId::FMT_JOC_ATMOS), profName);
        } else if (g_decoder.isIamfAmbisonics) {
            std::swprintf(fmtLine, 256, L"%ls  \u00B7  %ls", Tr(StrId::FMT_IAMF_AMBI), profName);
        } else if (g_decoder.isIamfMultiStream) {
            std::swprintf(fmtLine, 256, L"%ls  \u00B7  %ls", Tr(StrId::FMT_IAMF_CH), profName);
        } else if (g_decoder.hasEac3Codec) {
            std::swprintf(fmtLine, 256, L"%ls  \u00B7  %ls", Tr(StrId::FMT_EAC3), profName);
        } else {
            wchar_t layTxt[64];
            if (g_decoder.totalRawChannels == 1)      std::swprintf(layTxt, 64, L"%ls", Tr(StrId::FMT_MONO));
            else if (g_decoder.totalRawChannels == 2) std::swprintf(layTxt, 64, L"%ls", Tr(StrId::FMT_STEREO));
            else                                      std::swprintf(layTxt, 64, L"%ls Surround", profName);
            std::wstring codecUpper = Utf8ToWide(g_decoder.codecShortName);
            for (auto& ch : codecUpper) {
                if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - L'a' + L'A');
            }
            if (!codecUpper.empty()) {
                std::swprintf(fmtLine, 256, L"%ls (%ls)", layTxt, codecUpper.c_str());
            } else {
                std::swprintf(fmtLine, 256, L"%ls", layTxt);
            }
        }

        const wchar_t* listenMode = Tr(StrId::MODE_READ_BINAURAL);
        if (g_bypassVirtualization.load()) {
            listenMode = Tr(StrId::MODE_READ_RAW);
        } else if (g_admNativeSpatialActive.load() || g_jocObjNativeSpatialActive.load()) {
            listenMode = Tr(StrId::MODE_READ_WIN_OBJ);
        } else if (g_spatialAudioActive.load()) {
            listenMode = Tr(StrId::MODE_READ_WIN_714);
        } else if (g_useWindowsSpatializer.load() && g_wasapiActiveOutChannels.load() == 8) {
            listenMode = Tr(StrId::MODE_READ_WIN_71);
        }

        std::wstring statusExtra;
        if (g_joc714Engine.IsActive() || g_jocObjEngine.IsActive()) {
            bool isBuf = g_joc714Buffering.load();
            bool hasErr = g_jocObjEngine.IsActive() ? g_jocObjEngine.HasFatalError() : g_joc714Engine.HasFatalError();
            bool isDone = g_jocObjEngine.IsActive() ? g_jocObjEngine.IsActiveFullyDecoded() : g_joc714Engine.IsActiveFullyDecoded();
            double pct  = g_jocObjEngine.IsActive() ? g_jocObjEngine.GetDecodedPercent() : g_joc714Engine.GetDecodedPercent();
            wchar_t stBuf[192];
            if (isBuf) {
                std::swprintf(stBuf, 192, L"\r\n%ls: %ls (%.0f%%)", Tr(StrId::INFO_STATUS), Tr(StrId::INFO_LOADING_BLK), pct);
            } else if (hasErr) {
                std::swprintf(stBuf, 192, L"\r\n%ls: %ls", Tr(StrId::INFO_STATUS), Tr(StrId::INFO_ENGINE_ERR));
            } else if (!isDone) {
                std::swprintf(stBuf, 192, L"\r\n%ls: %ls (%.0f%%)", Tr(StrId::INFO_STATUS), Tr(StrId::INFO_PREP_SPATIAL), pct);
            } else {
                std::swprintf(stBuf, 192, L"\r\n%ls: %ls", Tr(StrId::INFO_STATUS), Tr(StrId::INFO_READY));
            }
            statusExtra = stBuf;
        } else if (g_decoder.iamfStereoOnlyWarning) {
            statusExtra = std::wstring(L"\r\n") + Tr(StrId::FMT_IAMF_STEREO_WARN);
        }

        std::wstring cleanTitle = !g_currentTrackMeta.title.empty() ? g_currentTrackMeta.title : std::wstring(displayTitle);
        std::wstring artistAlbumLine;
        if (!g_currentTrackMeta.artist.empty() && !g_currentTrackMeta.album.empty()) {
            artistAlbumLine = std::wstring(L"\r\n") + Tr(StrId::INFO_ARTIST_ALBUM) + L": " +
                              g_currentTrackMeta.artist + L"  \u00B7  " + g_currentTrackMeta.album;
        } else if (!g_currentTrackMeta.artist.empty()) {
            artistAlbumLine = std::wstring(L"\r\n") + Tr(StrId::INFO_ARTIST_ALBUM) + L": " + g_currentTrackMeta.artist;
        } else if (!g_currentTrackMeta.album.empty()) {
            artistAlbumLine = std::wstring(L"\r\n") + g_currentTrackMeta.album;
        }

        wchar_t infoBuf[2048];
        std::swprintf(infoBuf, 2048,
            L"%ls: %ls%ls\r\n"
            L"%ls: %ls  \u00B7  %.1f kHz  \u00B7  %02d:%02d\r\n"
            L"%ls: %ls%ls%ls",
            Tr(StrId::INFO_TRACK), cleanTitle.c_str(), artistAlbumLine.c_str(),
            Tr(StrId::INFO_FORMAT), fmtLine, static_cast<double>(sampleRate) / 1000.0, mins, secsInt,
            Tr(StrId::INFO_LISTENING), listenMode, statusExtra.c_str(), ytStatusLine.c_str());
        return std::wstring(infoBuf);
    }

    // Modo tecnico completo de auditoria (traducido en caliente ES/EN)
    const wchar_t* engineStatus = Tr(StrId::MODE_TECH_INTERNAL);
    if (g_admNativeSpatialActive.load()) engineStatus = Tr(StrId::MODE_TECH_ADM_NAT);
    else if (g_jocObjNativeSpatialActive.load()) engineStatus = Tr(StrId::MODE_TECH_JOC_NAT);
    else if (g_bypassVirtualization.load()) engineStatus = Tr(StrId::MODE_TECH_RAW);
    else if (g_admEngine.IsActive()) engineStatus = Tr(StrId::MODE_TECH_ADM_PROJ);
    else if (g_jocObjEngine.IsActive()) engineStatus = Tr(StrId::MODE_TECH_JOC_PROJ);
    else if (g_spatialAudioActive.load()) engineStatus = g_spatialDynamicMode.load()
        ? Tr(StrId::MODE_TECH_SPAT_DYN)
        : Tr(StrId::MODE_TECH_SPAT_BED);
    else if (g_useWindowsSpatializer.load()) engineStatus = Tr(StrId::MODE_TECH_WIN_8CH);

    int displayCh = (g_admEngine.IsActive() || g_joc714Engine.IsActive() || g_jocObjEngine.IsActive())
        ? static_cast<int>(g_decoder.channels)
        : std::max<int>(g_decoder.totalRawChannels, static_cast<int>(g_decoder.channels));
    uint32_t bufPct = g_lastBufferFillPct.load(std::memory_order_relaxed);
    uint64_t underruns = g_wasapiUnderruns.load(std::memory_order_relaxed);
    int outCh = g_wasapiActiveOutChannels.load(std::memory_order_relaxed);

    // Reconstruir resumen de formato en el idioma activo
    std::wstring codecLine;
    if (g_admEngine.IsActive()) {
        codecLine = g_decoder.codecSummary;
    } else if (g_decoder.isIamfMultiStream) {
        wchar_t cBuf[360];
        std::swprintf(cBuf, 360, L"%ls: %ls (%hs)  |  %zu %ls (%d %ls)  |  %u Hz",
                      Tr(StrId::INFO_FORMAT), Tr(StrId::FMT_IAMF_CH),
                      g_decoder.codecShortName.empty() ? "opus" : g_decoder.codecShortName.c_str(),
                      g_decoder.subStreams.size(), Tr(StrId::INFO_SUBSTREAMS),
                      g_decoder.totalRawChannels, Tr(StrId::INFO_CH_UNIT), sampleRate);
        codecLine = cBuf;
    } else {
        wchar_t layTxt[64];
        if (g_decoder.totalRawChannels == 1)      std::swprintf(layTxt, 64, L"%ls", Tr(StrId::FMT_MONO));
        else if (g_decoder.totalRawChannels == 2) std::swprintf(layTxt, 64, L"%ls", Tr(StrId::FMT_STEREO));
        else                                      std::swprintf(layTxt, 64, L"%ls Surround", GetProfileDisplayName(g_decoder.effectiveProfile));
        wchar_t cBuf[360];
        if (g_decoder.streamBitRate > 0) {
            std::swprintf(cBuf, 360, L"%ls: %hs (%hs)  |  %ls: %ls  |  %u Hz  |  %lld kbps",
                          Tr(StrId::INFO_FORMAT),
                          g_decoder.codecShortName.empty() ? "audio" : g_decoder.codecShortName.c_str(),
                          g_decoder.codecLongName.c_str(),
                          Tr(StrId::INFO_DISTRIBUTION), layTxt, sampleRate,
                          static_cast<long long>(g_decoder.streamBitRate / 1000));
        } else {
            std::swprintf(cBuf, 360, L"%ls: %hs (%hs)  |  %ls: %ls  |  %u Hz",
                          Tr(StrId::INFO_FORMAT),
                          g_decoder.codecShortName.empty() ? "audio" : g_decoder.codecShortName.c_str(),
                          g_decoder.codecLongName.c_str(),
                          Tr(StrId::INFO_DISTRIBUTION), layTxt, sampleRate);
        }
        codecLine = cBuf;
    }

    std::wstring iamfExtra = g_decoder.iamfStereoOnlyWarning
        ? (std::wstring(L"\r\n") + Tr(StrId::FMT_IAMF_STEREO_WARN))
        : g_decoder.iamfStatusReport;

    std::wstring jocRamLine = L"";
    if (g_joc714Engine.IsActive()) {
        wchar_t jBuf[280];
        const wchar_t* engName = GetJocBackendDisplayName(g_joc714Engine.GetActiveBackend());
        const wchar_t* stateTxt = g_joc714Buffering.load() ? Tr(StrId::INFO_LOADING_BLK)
                        : (g_joc714Engine.HasFatalError() ? Tr(StrId::INFO_ENGINE_ERR)
                        : (g_joc714Engine.IsActiveFullyDecoded() ? Tr(StrId::INFO_COMPLETE) : Tr(StrId::INFO_DECODING)));
        double totalCacheMiB = static_cast<double>(GetTotalJocCacheRamBytes()) / (1024.0 * 1024.0);
        if (g_joc714Engine.IsPreloading()) {
            std::swprintf(jBuf, 280, L"\r\nJOC 7.1.4 (%ls): %.1f%% (%ls | %.2fx) | %ls: %.0f%% | %ls: %.0f/1024 MiB",
                        engName, g_joc714Engine.GetDecodedPercent(), stateTxt, g_joc714Engine.GetAverageSpeedX(),
                        Tr(StrId::INFO_PRELOAD), g_joc714Engine.GetPreloadPercent(), Tr(StrId::INFO_CACHE), totalCacheMiB);
        } else {
            std::swprintf(jBuf, 280, L"\r\nJOC 7.1.4 (%ls): %.1f%% (%ls | %.2fx) | %ls: %.0f/1024 MiB",
                        engName, g_joc714Engine.GetDecodedPercent(), stateTxt, g_joc714Engine.GetAverageSpeedX(),
                        Tr(StrId::INFO_CACHE), totalCacheMiB);
        }
        jocRamLine = jBuf;
    } else if (g_jocObjEngine.IsActive()) {
        wchar_t jBuf[280];
        const wchar_t* stateTxt = g_joc714Buffering.load() ? Tr(StrId::INFO_LOADING_BLK)
                        : (g_jocObjEngine.HasFatalError() ? Tr(StrId::INFO_ENGINE_ERR)
                        : (g_jocObjEngine.IsActiveFullyDecoded() ? Tr(StrId::INFO_COMPLETE) : Tr(StrId::INFO_DECODING)));
        double totalCacheMiB = static_cast<double>(GetTotalJocCacheRamBytes()) / (1024.0 * 1024.0);
        std::swprintf(jBuf, 280, L"\r\nJOC 3D: %.1f%% (%ls | %.2fx) | %ls: %.0f/1024 MiB",
                      g_jocObjEngine.GetDecodedPercent(), stateTxt, g_jocObjEngine.GetAverageSpeedX(),
                      Tr(StrId::INFO_CACHE), totalCacheMiB);
        jocRamLine = jBuf;
    }

    wchar_t infoBuf[2048];
    std::swprintf(infoBuf, 2048,
        L"%ls: %ls\r\n"
        L"%ls: %02d:%05.2f  |  %ls: %d  |  %ls: %u Hz\r\n"
        L"%ls%ls%ls%ls%ls\r\n"
        L"%ls: %ls  |  %ls: %d ch  |  %ls: %u%%  |  %ls: %llu",
        Tr(StrId::INFO_TRACK), displayTitle,
        Tr(StrId::INFO_DURATION), mins, secs, Tr(StrId::INFO_CHANNELS), displayCh, Tr(StrId::INFO_SAMPLERATE), sampleRate,
        codecLine.c_str(), iamfExtra.c_str(),
        g_decoder.dolbyStatusReport.c_str(), jocRamLine.c_str(), ytStatusLine.c_str(),
        Tr(StrId::INFO_STATUS), engineStatus, Tr(StrId::INFO_OUTPUT), outCh,
        Tr(StrId::INFO_BUFFER), bufPct, Tr(StrId::INFO_UNDERRUNS), static_cast<unsigned long long>(underruns));
    return std::wstring(infoBuf);
}

void RefreshCurrentMediaInfoUI(bool forceRefresh) {
    if (g_showingYtProbeOutput.load(std::memory_order_acquire)) return;
    static std::wstring lastShown;
    std::wstring report;
    if (g_fileLoaded.load()) {
        const wchar_t* title = (g_currentPlaylistIndex >= 0 &&
                                g_currentPlaylistIndex < static_cast<int>(g_playlist.size()))
            ? g_playlist[g_currentPlaylistIndex].title.c_str() : g_currentSourceFile.c_str();
        report = BuildMediaInfoReport(title, g_decoder.sampleRate, g_totalFrames.load());
    } else {
        report = GetYtLiveStatus();
        if (report.empty()) {
            if (!forceRefresh) return;
            report = g_playlist.empty() ? Tr(StrId::WELCOME_MSG) : Tr(StrId::PLAYLIST_EMPTY);
        }
    }
    if (forceRefresh || report != lastShown) {
        lastShown = report;
        if (hEditMediaInfo) SetWindowTextW(hEditMediaInfo, report.c_str());
    }
}

uint32_t GetDesiredForceSampleRate() {
    bool wantSpatial = g_useWindowsSpatializer.load() && !g_bypassVirtualization.load() && g_spatialCapsAvailable.load();
    return wantSpatial ? g_spatialNativeSampleRate.load() : 0;
}

void SyncAudioControlEnableStates() {
    bool bypass   = g_bypassVirtualization.load();
    bool winSp    = g_useWindowsSpatializer.load();
    bool spActive = g_spatialAudioActive.load(std::memory_order_acquire);
    bool spDyn    = g_spatialDynamicMode.load(std::memory_order_acquire);

    EnableWindow(hSliderDepth,   !bypass && !winSp);
    EnableWindow(hSliderReverb,  !bypass && !spActive);
    EnableWindow(hSliderYaw,     !bypass && (!spActive || spDyn));
    EnableWindow(hChkWinSpatial, !bypass);

    int nativeProf = g_sourceNativeProfile.load(std::memory_order_acquire);
    bool isAmbiguousPlainMulti = !g_decoder.isIamfMultiStream && !g_decoder.hasExplicitChannelLayout &&
        (g_decoder.totalRawChannels == 8 || g_decoder.totalRawChannels == 10);
    bool canDownmixOrSelect = g_fileLoaded.load(std::memory_order_acquire) &&
        !g_admNativeSpatialActive.load(std::memory_order_acquire) &&
        !g_jocObjNativeSpatialActive.load(std::memory_order_acquire) &&
        (nativeProf != IAMF_PROF_51 || isAmbiguousPlainMulti ||
         (g_decoder.isIamfMultiStream && g_decoder.detectedObuLayoutCode < 2));
    EnableWindow(hComboIamfProfile, canDownmixOrSelect);
}

void HotSwapWasapiSession(HWND hwnd) {
    bool bypass = g_bypassVirtualization.load();
    bool winSp  = g_useWindowsSpatializer.load();

    // Si activamos Spatial sobre una pista cargada a 44.1 kHz / 96 kHz, recargar remuestreando a 48 kHz
    if (g_fileLoaded.load() && winSp && !bypass && g_spatialCapsAvailable.load() &&
        g_decoder.sampleRate != g_spatialNativeSampleRate.load() &&
        g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex < static_cast<int>(g_playlist.size())) {
        uint32_t oldSr = std::max<uint32_t>(1, g_decoder.sampleRate);
        uint32_t newSr = g_spatialNativeSampleRate.load();
        uint64_t newFrame = (g_currentFrame.load() * static_cast<uint64_t>(newSr)) / static_cast<uint64_t>(oldSr);
        PlayDirectSource(hwnd, g_currentPlaylistIndex, newFrame, g_isPlaying.load());
        return;
    }

    if (g_fileLoaded.load()) {
        bool wasPlaying = g_isPlaying.load(std::memory_order_acquire);
        if (g_admEngine.IsActive() || g_jocObjEngine.IsActive()) {
            g_isPlaying.store(false, std::memory_order_release);
            StopDecoderThread();
            g_ringBuffer.ForceResetOnOpen();
        }
        g_joc714Engine.SetWorkersPaused(true);
        g_jocObjEngine.SetWorkersPaused(true);
        bool ok = StartWasapiEngine(g_decoder.sampleRate);
        g_joc714Engine.SetWorkersPaused(false);
        g_jocObjEngine.SetWorkersPaused(false);
        if (!ok) {
            g_isPlaying.store(false);
            MessageBoxW(hwnd, Tr(StrId::MSG_WASAPI_SWAP_ERR), Tr(StrId::MSG_WASAPI_SWAP_TIT), MB_ICONWARNING);
        } else if (g_admEngine.IsActive() || g_jocObjEngine.IsActive()) {
            StartDecoderThread();
            if (!g_admNativeSpatialActive.load(std::memory_order_acquire) &&
                !g_jocObjNativeSpatialActive.load(std::memory_order_acquire)) {
                PreloadRingBufferBeforePlayback(g_decoder.sampleRate);
            }
            g_isPlaying.store(wasPlaying, std::memory_order_release);
        }
        RefreshCurrentMediaInfoUI();
    }
    SyncAudioControlEnableStates();
}

bool FinalizeStreamPlayback(HWND hwnd, int playlistIdx, uint64_t resumeFrame, bool startImmediately) {
    if (playlistIdx < 0 || playlistIdx >= static_cast<int>(g_playlist.size())) return false;
    PlaylistItem& item = g_playlist[playlistIdx];

    g_showingYtProbeOutput.store(false, std::memory_order_release);
    g_currentSourceFile = item.sourcePathOrUrl;
    int selectedJocMode = g_jocMode.load(std::memory_order_acquire);
    if (!g_admEngine.IsActive() && selectedJocMode > 0 && !item.isYouTubeUrl &&
        g_decoder.hasEac3Codec && !g_decoder.isIamfMultiStream) {
        std::wstring errNote;
        if (selectedJocMode == 3) {
            if (g_jocObjEngine.EnsureEngineReady(errNote)) {
                if (!item.jocObjCache) {
                    item.jocObjCache = JocObjectsEngine::BuildCacheFromFile(
                        item.sourcePathOrUrl, g_decoder.sampleRate, errNote);
                }
                if (item.jocObjCache) {
                    if (!item.jocObjCache->diskCachePath.empty()) {
                        CacheIndexUtils::RegisterCacheEntry(item.jocObjCache->diskCachePath, item.sourcePathOrUrl);
                    }
                    item.jocLastUsedSeq = g_jocLruClock.fetch_add(1, std::memory_order_relaxed);
                    EnforceJoc714CacheBudget(playlistIdx, -1);
                    g_jocObjEngine.AttachActiveCache(item.jocObjCache, resumeFrame);
                    g_decoder.channels = MAX_LOGICAL_CHANNELS;
                    g_decoder.effectiveProfile = IAMF_PROF_714;
                    g_decoder.totalFrames = item.jocObjCache->totalSamples;
                    g_hasLiveOamdObjects.store(true, std::memory_order_release);
                    g_decoder.dolbyStatusReport = L"\r\n" + item.jocObjCache->statusNote;
                } else if (!errNote.empty()) {
                    g_decoder.dolbyStatusReport = L"\r\n" + errNote;
                }
            } else if (!errNote.empty()) {
                g_decoder.dolbyStatusReport = L"\r\n" + errNote;
            }
        } else {
            JocBackendType reqBackend = GetSelectedJocBackend();
            if (g_joc714Engine.EnsureEngineReady(reqBackend, errNote)) {
                if (item.joc714Cache && item.joc714Cache->backend != reqBackend) {
                    item.joc714Cache.reset();
                    item.jocPreloadAttempted = false;
                }
                if (!item.joc714Cache) {
                    item.joc714Cache = Joc714RamEngine::BuildCacheFromFile(
                        item.sourcePathOrUrl, g_decoder.sampleRate, reqBackend, errNote);
                }
                if (item.joc714Cache) {
                    if (!item.joc714Cache->diskCachePath.empty()) {
                        CacheIndexUtils::RegisterCacheEntry(item.joc714Cache->diskCachePath, item.sourcePathOrUrl);
                    }
                    item.jocLastUsedSeq = g_jocLruClock.fetch_add(1, std::memory_order_relaxed);
                    int nextIdx = (g_playlist.size() > 1) ? ((playlistIdx + 1) % static_cast<int>(g_playlist.size())) : -1;
                    EnforceJoc714CacheBudget(playlistIdx, nextIdx);
                    g_joc714Engine.AttachActiveCache(item.joc714Cache, resumeFrame);

                    g_decoder.channels = MAX_LOGICAL_CHANNELS;
                    g_decoder.effectiveProfile = IAMF_PROF_714;
                    g_decoder.totalFrames = item.joc714Cache->totalSamples;
                    g_hasLiveOamdObjects.store(item.joc714Cache->hasOamdTimeline, std::memory_order_release);
                    g_decoder.dolbyStatusReport = L"\r\n" + item.joc714Cache->statusNote;
                } else if (!errNote.empty()) {
                    g_decoder.dolbyStatusReport = L"\r\n" + errNote;
                }
            } else if (!errNote.empty()) {
                g_decoder.dolbyStatusReport = L"\r\n" + errNote;
            }
        }
    }
    int nativeProf = g_decoder.effectiveProfile;
    if (g_joc714Engine.IsActive() || g_jocObjEngine.IsActive() ||
        g_admEngine.IsActive() || g_decoder.isIamfAmbisonics) {
        nativeProf = IAMF_PROF_714;
    }
    g_sourceNativeProfile.store(nativeProf, std::memory_order_release);
    int effectiveOutputProf = ResolveDownmixProfile(
        nativeProf, g_userIamfProfile.load(std::memory_order_acquire));
    g_activeOutputProfile.store(effectiveOutputProf, std::memory_order_release);
    g_decoder.effectiveProfile = effectiveOutputProf;

    int rawReportedCh = (g_admEngine.IsActive() || g_joc714Engine.IsActive() || g_jocObjEngine.IsActive())
        ? MAX_LOGICAL_CHANNELS
        : (g_decoder.totalRawChannels > 0 ? g_decoder.totalRawChannels : static_cast<int>(g_decoder.channels));
    g_loadedFileChannels.store(rawReportedCh);
    UpdateChannelLabelsForLayout();

    g_ringBuffer.Allocate(g_decoder.channels);
    g_totalFrames.store(g_decoder.totalFrames);
    g_wasapiUnderruns.store(0, std::memory_order_relaxed);
    g_lastBufferFillPct.store(0, std::memory_order_relaxed);

    if (resumeFrame > 0 && resumeFrame < g_decoder.totalFrames) {
        if (g_admEngine.IsActive()) g_admEngine.SeekToSample(resumeFrame);
        else if (g_jocObjEngine.IsActive()) g_jocObjEngine.SeekToSample(resumeFrame);
        else if (!g_joc714Engine.IsActive()) g_decoder.SeekToFrame(resumeFrame);
        g_currentFrame.store(resumeFrame);
    } else {
        g_currentFrame.store(0);
    }
    g_pendingSeekFrame.store(-1);
    g_flushRingOnSeek.store(false);

    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) g_dsp[c].Reset(static_cast<float>(g_decoder.sampleRate));
    for (int i = 0; i < 14; ++i) g_peakHold[i] = 0.0f;
    g_d2dVisualizer.ResetTrails();
    g_roomDsp.Reset();
    g_lfeFilter.Reset();

    bool needWasapiRestart = (g_wasapiState.load(std::memory_order_acquire) != WASAPI_STATE_READY) ||
                             (g_activeSampleRate != g_decoder.sampleRate) ||
                             g_wasapiDeviceInvalidated.load(std::memory_order_acquire) ||
                             (g_admEngine.IsActive() != g_wasapiRunningAdmMode.load(std::memory_order_acquire)) ||
                             (g_jocObjEngine.IsActive() != g_wasapiRunningJocObjMode.load(std::memory_order_acquire));
    if (needWasapiRestart) {
        g_joc714Engine.SetWorkersPaused(true);
        g_jocObjEngine.SetWorkersPaused(true);
        bool ok = StartWasapiEngine(g_decoder.sampleRate);
        g_joc714Engine.SetWorkersPaused(false);
        g_jocObjEngine.SetWorkersPaused(false);
        if (!ok) {
            g_decoder.Close();
            MessageBoxW(hwnd, Tr(StrId::MSG_ERR_WASAPI_INIT), Tr(StrId::MSG_ERR_WASAPI_TITLE), MB_ICONERROR);
            return false;
        }
    }

    // Extraer metadatos, caratula y letras (.lrc) antes de arrancar DecoderThreadProc
    LoadTrackArtworkAndLyrics(
        item,
        item.isYouTubeUrl ? g_activeYtLocalFile : item.sourcePathOrUrl,
        item.isYouTubeUrl ? g_decoder.fmtCtx : (g_admEngine.IsActive() ? nullptr : g_decoder.fmtCtx));

    if (!StartDecoderThread()) {
        g_decoder.Close();
        MessageBoxW(hwnd, Tr(StrId::MSG_ERR_THREAD_INIT), Tr(StrId::MSG_ERR_THREAD_TITLE), MB_ICONERROR);
        return false;
    }

    if (!g_admNativeSpatialActive.load(std::memory_order_acquire) &&
        !g_jocObjNativeSpatialActive.load(std::memory_order_acquire)) {
        PreloadRingBufferBeforePlayback(g_decoder.sampleRate);
    }

    g_fileLoaded.store(true, std::memory_order_release);
    g_isPlaying.store(startImmediately, std::memory_order_release);
    SyncAudioControlEnableStates();
    RefreshCurrentMediaInfoUI();
    RefreshPlaylistUI();
    InvalidateRect(hSliderSeek, NULL, TRUE);
    return true;
}

void ResolveYouTubeEntriesWorker(HWND hwnd, std::wstring rawUrl, bool playIfIdle) {
    auto* res = new AsyncYtResolveResult();
    res->playIfIdle = playIfIdle;

    wchar_t cmd[2048];
    std::swprintf(cmd, 2048,
        L"yt-dlp --flat-playlist --playlist-end %d --quiet --no-warnings "
        L"--print \"%%(id)s\" --print \"%%(channel,uploader,playlist_uploader)s\" --print \"%%(title)s\" \"%ls\"",
        MAX_YT_PLAYLIST_IMPORT, rawUrl.c_str());

    std::string out;
    DWORD exitCode = 1;
    if (RunHiddenProcess(cmd, out, exitCode, false) && !out.empty()) {
        std::vector<std::wstring> lines;
        size_t pos = 0;
        while (pos < out.size()) {
            size_t end = out.find_first_of("\r\n", pos);
            std::string ln = out.substr(pos,
                (end != std::string::npos) ? (end - pos) : std::string::npos);
            lines.push_back(ConsoleOutToWide(ln));
            if (end == std::string::npos) break;
            pos = out.find_first_not_of("\r\n", end);
            if (pos == std::string::npos) break;
        }

        for (size_t i = 0; i + 2 < lines.size(); i += 3) {
            const std::wstring& vidId = lines[i];
            const std::wstring& channel = lines[i + 1];
            const std::wstring& title = lines[i + 2];
            if (vidId.empty() || vidId == L"NA") continue;

            std::wstring fullTitle = L"[YT] ";
            if (!channel.empty() && channel != L"NA") fullTitle += channel + L" \u2014 ";
            fullTitle += (!title.empty() && title != L"NA") ? title : vidId;
            res->entries.push_back({
                fullTitle, L"https://www.youtube.com/watch?v=" + vidId, vidId
            });
        }
    }

    if (res->entries.empty()) {
        res->entries.push_back({
            std::wstring(L"[YouTube] ") + rawUrl,
            rawUrl,
            YtDiskCacheUtils::ExtractVideoIdFromUrl(rawUrl)
        });
    }

    g_isResolvingYtPlaylist.store(false, std::memory_order_release);
    PostMessageW(hwnd, WM_APP_YT_RESOLVE_LIST_DONE, 0, reinterpret_cast<LPARAM>(res));
}

static std::string TrimAscii(const std::string& value) {
    size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

static std::vector<std::string> SplitPipeFields(const std::string& line) {
    std::vector<std::string> fields;
    size_t pos = 0;
    while (pos <= line.size()) {
        size_t sep = line.find('|', pos);
        if (sep == std::string::npos) {
            fields.push_back(TrimAscii(line.substr(pos)));
            break;
        }
        fields.push_back(TrimAscii(line.substr(pos, sep - pos)));
        pos = sep + 1;
    }
    return fields;
}

void DownloadYouTubeTrackWorker(HWND hwnd, int playlistIdx, std::wstring pageUrl,
                                std::wstring expectedVideoId, int codecPref,
                                bool avoidDrc,
                                uint64_t resumeFrame, bool startPlaybackOnReady) {
    auto* res = new AsyncYouTubeDownloadResult();
    res->targetPlaylistIndex = playlistIdx;
    res->requestedCodecPref = codecPref;
    res->resumeFrame = resumeFrame;
    res->startPlaybackOnReady = startPlaybackOnReady;
    res->videoId = expectedVideoId;

    g_ytDownloadingIdx.store(playlistIdx, std::memory_order_release);
    g_ytDownloadPct.store(0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_ytLiveStatusMtx);
        g_ytDownloadingFmtId.clear();
        const wchar_t* prefLabel = (codecPref == 1) ? L"773 IAMF" :
            ((codecPref == 2) ? L"328 E-AC-3" :
             ((codecPref == 3) ? L"251 Opus" : L"Auto 773>328>251"));
        wchar_t negBuf[256];
        std::swprintf(negBuf, 256, Tr(StrId::YT_NEGOTIATING_FMT), prefLabel);
        g_ytLiveStatusText = negBuf;
    }

    std::wstring cacheDir = YtDiskCacheUtils::GetCacheDir();
    std::wstring formatExpr = BuildYtDownloadFormatExpr(codecPref, avoidDrc);
    wchar_t cmd[4096];
    std::swprintf(cmd, 4096,
        L"yt-dlp --no-playlist --no-warnings --no-simulate --progress --newline --fixup never "
        L"--extractor-args \"youtube:player_client=all;formats=missing_pot\" "
        L"-f \"%ls\" "
        L"--print \"before_dl:M360META|%%(id)s|%%(format_id)s|%%(acodec)s\" "
        L"--print \"before_dl:M360AVAIL|%%(formats.:.format_id)l\" "
        L"--print \"after_move:M360FILE|%%(filepath)s\" "
        L"--progress-template \"download:M360PROG|%%(progress._percent_str)s|%%(progress._downloaded_bytes_str)s|%%(progress._total_bytes_str)s|%%(progress._total_bytes_estimate_str)s|%%(progress._speed_str)s|%%(progress._eta_str)s\" "
        L"-o \"%ls\\yt_%%(id)s_%%(format_id)s.%%(ext)s\" \"%ls\"",
        formatExpr.c_str(), cacheDir.c_str(), pageUrl.c_str());

    SECURITY_ATTRIBUTES securityAttributes = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
    HANDLE hReadOut = NULL;
    HANDLE hWriteOut = NULL;
    DWORD exitCode = 1;
    std::string lastErrorLine;

    if (CreatePipe(&hReadOut, &hWriteOut, &securityAttributes, 128 * 1024)) {
        SetHandleInformation(hReadOut, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW startupInfo = { sizeof(STARTUPINFOW) };
        startupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startupInfo.hStdOutput = hWriteOut;
        startupInfo.hStdError = hWriteOut;
        startupInfo.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION processInfo = { 0 };
        BOOL started = CreateProcessW(NULL, cmd, NULL, NULL, TRUE,
            CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, NULL, NULL, &startupInfo, &processInfo);
        CloseHandle(hWriteOut);

        if (started) {
            std::string pendingLine;
            char buffer[2048];
            auto handleLine = [&](const std::string& rawLine) {
                std::string line = TrimAscii(rawLine);
                if (line.empty()) return;

                if (line.rfind("M360META|", 0) == 0) {
                    std::vector<std::string> fields = SplitPipeFields(line);
                    if (fields.size() >= 4) {
                        if (!fields[1].empty() && fields[1] != "NA") {
                            res->videoId = ConsoleOutToWide(fields[1]);
                        }
                        res->downloadedFormatId = ConsoleOutToWide(fields[2]);
                        std::lock_guard<std::mutex> lock(g_ytLiveStatusMtx);
                        g_ytDownloadingFmtId = res->downloadedFormatId;
                        wchar_t rdyBuf[256];
                        std::swprintf(rdyBuf, 256, Tr(StrId::YT_READY_DL_FMT), res->downloadedFormatId.c_str());
                        g_ytLiveStatusText = rdyBuf;
                    }
                } else if (line.rfind("M360AVAIL|", 0) == 0) {
                    std::string csv = line.substr(10);
                    std::wstring videoId = res->videoId.empty()
                        ? YtDiskCacheUtils::ExtractVideoIdFromUrl(pageUrl) : res->videoId;
                    YtFormatRegistry::SaveFromFormatIdCsv(videoId, csv);
                } else if (line.rfind("M360PROG|", 0) == 0) {
                    std::vector<std::string> fields = SplitPipeFields(line);
                    if (fields.size() >= 7) {
                        std::string total = (fields[3] != "NA" && fields[3] != "N/A" &&
                                             !fields[3].empty()) ? fields[3] : fields[4];
                        int pct = std::clamp(static_cast<int>(std::lround(
                            std::atof(fields[1].c_str()))), 0, 100);
                        g_ytDownloadPct.store(pct, std::memory_order_release);

                        std::wstring formatTag = res->downloadedFormatId.empty()
                            ? L"YT" : res->downloadedFormatId;
                        std::wstring status = L"[YouTube " + formatTag + L"] " +
                            std::wstring(Tr(StrId::YT_DOWNLOADING_WORD)) + L": " +
                            ConsoleOutToWide(fields[1]) + L" (" + ConsoleOutToWide(fields[2]) +
                            L" / " + ConsoleOutToWide(total) + L") | " +
                            ConsoleOutToWide(fields[5]) + L" | ETA " + ConsoleOutToWide(fields[6]);
                        SetYtLiveStatus(status);
                    }
                } else if (line.rfind("M360FILE|", 0) == 0) {
                    res->localFilePath = ConsoleOutToWide(line.substr(9));
                } else if (line.find("ERROR:") != std::string::npos) {
                    lastErrorLine = line;
                }
            };

            while (true) {
                if (g_cancelActiveYtDownload.load(std::memory_order_acquire)) {
                    res->wasCancelled = true;
                    TerminateProcess(processInfo.hProcess, 1);
                    break;
                }
                DWORD available = 0;
                if (!PeekNamedPipe(hReadOut, NULL, 0, NULL, &available, NULL)) break;
                if (available > 0) {
                    DWORD bytesRead = 0;
                    DWORD toRead = std::min<DWORD>(available, static_cast<DWORD>(sizeof(buffer)));
                    if (!ReadFile(hReadOut, buffer, toRead, &bytesRead, NULL) || bytesRead == 0) break;
                    for (DWORD i = 0; i < bytesRead; ++i) {
                        if (buffer[i] == '\n' || buffer[i] == '\r') {
                            if (!pendingLine.empty()) {
                                handleLine(pendingLine);
                                pendingLine.clear();
                            }
                        } else {
                            pendingLine.push_back(buffer[i]);
                        }
                    }
                    continue;
                }
                if (WaitForSingleObject(processInfo.hProcess, 20) == WAIT_OBJECT_0) {
                    while (PeekNamedPipe(hReadOut, NULL, 0, NULL, &available, NULL) && available > 0) {
                        DWORD bytesRead = 0;
                        DWORD toRead = std::min<DWORD>(available, static_cast<DWORD>(sizeof(buffer)));
                        if (!ReadFile(hReadOut, buffer, toRead, &bytesRead, NULL) || bytesRead == 0) break;
                        for (DWORD i = 0; i < bytesRead; ++i) {
                            if (buffer[i] == '\n' || buffer[i] == '\r') {
                                if (!pendingLine.empty()) {
                                    handleLine(pendingLine);
                                    pendingLine.clear();
                                }
                            } else {
                                pendingLine.push_back(buffer[i]);
                            }
                        }
                    }
                    if (!pendingLine.empty()) handleLine(pendingLine);
                    break;
                }
            }

            CloseHandle(hReadOut);
            WaitForSingleObject(processInfo.hProcess, 2000);
            GetExitCodeProcess(processInfo.hProcess, &exitCode);
            CloseHandle(processInfo.hProcess);
            CloseHandle(processInfo.hThread);
        } else {
            CloseHandle(hReadOut);
            res->errorSummary = Tr(StrId::YT_ERR_EXEC);
        }
    } else {
        res->errorSummary = Tr(StrId::YT_ERR_PIPE);
    }

    if (!res->wasCancelled && exitCode == 0) {
        if (res->localFilePath.empty() && !res->videoId.empty()) {
            std::wstring fallbackFormatId;
            res->localFilePath = YtDiskCacheUtils::FindCachedFile(
                res->videoId, codecPref, avoidDrc, fallbackFormatId);
            if (res->downloadedFormatId.empty()) res->downloadedFormatId = fallbackFormatId;
        }
        DWORD attributes = res->localFilePath.empty()
            ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(res->localFilePath.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            res->localFilePath = YtDiskCacheUtils::ConvertToDedicatedExtension(
                res->localFilePath, res->videoId, res->downloadedFormatId);
            res->success = true;
            YtDiskCacheUtils::EnforceDiskBudget(res->localFilePath);
        }
    }

    if (!res->success && !res->wasCancelled && res->errorSummary.empty()) {
        res->errorSummary = lastErrorLine.empty()
            ? std::wstring(Tr(StrId::YT_ERR_FMT_UNAVAIL))
            : ConsoleOutToWide(lastErrorLine);
    }
    if (!res->success && !res->wasCancelled) {
        std::wstring videoId = res->videoId.empty()
            ? YtDiskCacheUtils::ExtractVideoIdFromUrl(pageUrl) : res->videoId;
        YtFormatRegistry::MarkMissingFormat(videoId, codecPref);
    }

    g_ytDownloadingIdx.store(-1, std::memory_order_release);
    g_ytDownloadPct.store(-1, std::memory_order_release);
    SetYtLiveStatus(L"");
    g_isFetchingYouTube.store(false, std::memory_order_release);
    if (!PostMessageW(hwnd, WM_APP_YT_FETCH_DONE, 0, reinterpret_cast<LPARAM>(res))) {
        delete res;
    }
}

bool PlayDirectSource(HWND hwnd, int playlistIdx, uint64_t resumeFrame = 0, bool startImmediately = true) {
    if (playlistIdx < 0 || playlistIdx >= static_cast<int>(g_playlist.size())) return false;
    PlaylistItem& item = g_playlist[playlistIdx];

    g_isPlaying.store(false, std::memory_order_release);
    g_fileLoaded.store(false, std::memory_order_seq_cst);
    bool closePreviousSpatial = g_admEngine.IsActive() ||
        g_wasapiRunningAdmMode.load(std::memory_order_acquire) ||
        g_jocObjEngine.IsActive() ||
        g_wasapiRunningJocObjMode.load(std::memory_order_acquire);
    g_joc714Engine.SetWorkersPaused(true);
    g_jocObjEngine.SetWorkersPaused(true);
    if (closePreviousSpatial && !StopWasapiEngine()) {
        g_joc714Engine.SetWorkersPaused(false);
        g_jocObjEngine.SetWorkersPaused(false);
        MessageBoxW(hwnd, Tr(StrId::MSG_BUSY_SPATIAL), Tr(StrId::MSG_BUSY_TITLE), MB_ICONWARNING);
        return false;
    }
    g_joc714Engine.DetachActiveCache();
    g_joc714Engine.ClearPreloadCache();
    g_jocObjEngine.DetachActiveCache();
    g_joc714Buffering.store(false, std::memory_order_release);

    if (!StopDecoderThread()) {
        MessageBoxW(hwnd, Tr(StrId::MSG_BUSY_DECODER), Tr(StrId::MSG_BUSY_TITLE), MB_ICONWARNING);
        return false;
    }
    if (closePreviousSpatial) g_admEngine.Close();

    // Esperar a que WASAPI termine su callback silencioso actual antes de tocar g_ringBuffer
    for (int i = 0; i < 40 && g_wasapiInCallback.load(std::memory_order_acquire); ++i) {
        Sleep(1);
    }
    g_ringBuffer.ForceResetOnOpen();

    int selectedProfile = g_userIamfProfile.load();

    if (item.isYouTubeUrl) {
        int codecPref = std::clamp(g_ytCodecPreference.load(std::memory_order_acquire), 0, 3);
        bool avoidDrc = g_disableDolbyDrc.load(std::memory_order_acquire);
        if (item.ytVideoId.empty()) {
            item.ytVideoId = YtDiskCacheUtils::ExtractVideoIdFromUrl(item.sourcePathOrUrl);
        }
        YtFormatRegistry::Record record = YtFormatRegistry::Load(item.ytVideoId);
        if (record.valid) {
            if (record.knownNo773) item.ytKnownNo773 = true;
            if (record.knownNo328) item.ytKnownNo328 = true;
        }
        if ((codecPref == 1 && item.ytKnownNo773) ||
            (codecPref == 2 && item.ytKnownNo328)) {
            g_activeYtFormatId.clear();
            g_activeYtLocalFile.clear();
            SetYtLiveStatus(codecPref == 1 ? Tr(StrId::YT_REG_NO_773) : Tr(StrId::YT_REG_NO_328));
            RefreshCurrentMediaInfoUI();
            RefreshPlaylistUI();
            return false;
        }

        std::wstring cachedFormatId;
        std::wstring cachedPath = YtDiskCacheUtils::FindCachedFile(
            item.ytVideoId, codecPref, avoidDrc, cachedFormatId);
        if (!cachedPath.empty() &&
            g_decoder.OpenFileOrUrl(cachedPath, avoidDrc, selectedProfile, GetDesiredForceSampleRate())) {
            SetYtLiveStatus(L"");
            g_activeYtFormatId = cachedFormatId;
            g_activeYtLocalFile = cachedPath;
            return FinalizeStreamPlayback(hwnd, playlistIdx, resumeFrame, startImmediately);
        }
        if (g_isFetchingYouTube.exchange(true, std::memory_order_acq_rel)) {
            g_ytCodecRestartPending = true;
            g_ytCodecRestartIndex = playlistIdx;
            g_ytCodecRestartFrame = resumeFrame;
            g_ytCodecRestartPlaying = startImmediately;
            g_cancelActiveYtDownload.store(true, std::memory_order_release);
            return true;
        }
        g_cancelActiveYtDownload.store(false, std::memory_order_release);
        item.ytPreloadAttempted[codecPref] = true;
        std::thread(DownloadYouTubeTrackWorker, hwnd, playlistIdx, item.sourcePathOrUrl,
                    item.ytVideoId, codecPref, avoidDrc, resumeFrame,
                    startImmediately).detach();
        return true;
    }

    g_activeYtFormatId.clear();
    g_activeYtLocalFile.clear();

    if (g_admEngine.TryOpenAdmBwf(item.sourcePathOrUrl)) {
        g_decoder.Close();
        g_decoder.sampleRate = g_admEngine.GetSampleRate();
        g_decoder.channels = MAX_LOGICAL_CHANNELS;
        g_decoder.effectiveProfile = IAMF_PROF_714;
        g_decoder.totalFrames = g_admEngine.GetTotalSamples();
        g_decoder.codecSummary = g_admEngine.GetStatusReport();
        g_decoder.iamfStatusReport.clear();
        g_decoder.dolbyStatusReport.clear();
        g_hasLiveOamdObjects.store(true, std::memory_order_release);
        return FinalizeStreamPlayback(hwnd, playlistIdx, resumeFrame, startImmediately);
    }

    if (!g_decoder.OpenFileOrUrl(item.sourcePathOrUrl, g_disableDolbyDrc.load(), selectedProfile, GetDesiredForceSampleRate())) {
        MessageBoxW(hwnd, Tr(StrId::MSG_ERR_OPEN_FILE), Tr(StrId::MSG_ERR_TITLE), MB_ICONERROR);
        return false;
    }

    return FinalizeStreamPlayback(hwnd, playlistIdx, resumeFrame, startImmediately);
}

void PlayPlaylistIndex(HWND hwnd, int index) {
    if (index < 0 || index >= static_cast<int>(g_playlist.size())) return;
    g_currentPlaylistIndex = index;
    PlayDirectSource(hwnd, index, 0, true);
}

void StepPlaylistTrack(HWND hwnd, int delta) {
    if (g_playlist.empty()) return;
    int count = static_cast<int>(g_playlist.size());
    int nextIdx = (g_currentPlaylistIndex < 0) ? 0 : ((g_currentPlaylistIndex + delta + count) % count);
    PlayPlaylistIndex(hwnd, nextIdx);
}

void ForceRerenderActiveJocTrack(HWND hwnd) {
    if (g_currentPlaylistIndex < 0 ||
        g_currentPlaylistIndex >= static_cast<int>(g_playlist.size())) return;
    PlaylistItem& item = g_playlist[g_currentPlaylistIndex];
    if (item.isYouTubeUrl || (!g_joc714Engine.IsActive() && !g_jocObjEngine.IsActive())) {
        MessageBoxW(hwnd, Tr(StrId::MSG_RERENDER_NONE), Tr(StrId::MSG_RERENDER_TITLE), MB_ICONINFORMATION);
        return;
    }

    int ans = MessageBoxW(hwnd, Tr(StrId::MSG_RERENDER_CONF_B), Tr(StrId::MSG_RERENDER_CONF_T), MB_YESNO | MB_ICONQUESTION);
    if (ans != IDYES) return;

    std::wstring path714 = item.joc714Cache ? item.joc714Cache->diskCachePath : L"";
    std::wstring pathObj = item.jocObjCache ? item.jocObjCache->diskCachePath : L"";

    g_isPlaying.store(false, std::memory_order_release);
    g_fileLoaded.store(false, std::memory_order_seq_cst);
    g_joc714Engine.SetWorkersPaused(true);
    g_jocObjEngine.SetWorkersPaused(true);
    StopWasapiEngine();
    StopDecoderThread();
    g_joc714Engine.DetachActiveCache();
    g_joc714Engine.ClearPreloadCache();
    g_jocObjEngine.DetachActiveCache();

    // Liberar shared_ptr para cerrar hDiskFile antes de borrar los archivos de %TEMP%
    item.joc714Cache.reset();
    item.jocObjCache.reset();
    item.jocPreloadAttempted = false;

    if (!path714.empty()) DeleteFileW(path714.c_str());
    if (!pathObj.empty()) DeleteFileW(pathObj.c_str());

    PlayDirectSource(hwnd, g_currentPlaylistIndex, 0, true);
}

void RequestSeekFrame(uint64_t targetFrame) {
    if (!g_fileLoaded.load()) return;
    uint64_t tot = g_totalFrames.load();
    uint64_t clamped = (tot > 0) ? std::min<uint64_t>(targetFrame, tot - 1) : targetFrame;
    g_pendingSeekFrame.store(static_cast<int64_t>(clamped), std::memory_order_release);
    g_d2dVisualizer.ResetTrails();
    g_flushRingOnSeek.store(true, std::memory_order_release);
}

void SeekRelativeSeconds(double deltaSeconds) {
    if (!g_fileLoaded.load() || g_decoder.sampleRate == 0) return;
    int64_t cur = static_cast<int64_t>(g_currentFrame.load());
    int64_t deltaFrames = static_cast<int64_t>(deltaSeconds * g_decoder.sampleRate);
    uint64_t target = static_cast<uint64_t>(std::max<int64_t>(0, cur + deltaFrames));
    RequestSeekFrame(target);
}

void AddFilesToPlaylistDialog(HWND hwnd, bool autoPlayFirstAdded) {
    std::vector<wchar_t> fileBuf(32768, L'\0');
    OPENFILENAMEW ofn = { 0 };
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = GetOpenFileDialogFilter();
    ofn.lpstrFile = fileBuf.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;

    if (GetOpenFileNameW(&ofn)) {
        int firstAddedIdx = static_cast<int>(g_playlist.size());
        const wchar_t* p = fileBuf.data();
        std::wstring dirOrFile = p;
        p += dirOrFile.length() + 1;

        if (*p == L'\0') {
            const wchar_t* shortName = std::wcsrchr(dirOrFile.c_str(), L'\\');
            shortName = shortName ? (shortName + 1) : dirOrFile.c_str();
            PlaylistItem item;
            item.title = shortName;
            item.sourcePathOrUrl = dirOrFile;
            g_playlist.push_back(std::move(item));
        } else {
            while (*p != L'\0') {
                std::wstring fileName = p;
                std::wstring fullPath = dirOrFile + L"\\" + fileName;
                PlaylistItem item;
                item.title = fileName;
                item.sourcePathOrUrl = fullPath;
                g_playlist.push_back(std::move(item));
                p += fileName.length() + 1;
            }
        }

        RefreshPlaylistUI();
        if ((autoPlayFirstAdded || !g_fileLoaded.load()) && firstAddedIdx < static_cast<int>(g_playlist.size())) {
            PlayPlaylistIndex(hwnd, firstAddedIdx);
        }
    }
}

void HandleDroppedFiles(HWND hwnd, HDROP hDrop) {
    UINT fileCount = DragQueryFileW(hDrop, 0xFFFFFFFF, NULL, 0);
    int firstAddedIdx = static_cast<int>(g_playlist.size());

    for (UINT i = 0; i < fileCount; ++i) {
        UINT len = DragQueryFileW(hDrop, i, NULL, 0);
        if (len > 0) {
            std::wstring path(len + 1, L'\0');
            DragQueryFileW(hDrop, i, &path[0], len + 1);
            path.resize(len);

            DWORD attrs = GetFileAttributesW(path.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                const wchar_t* shortName = std::wcsrchr(path.c_str(), L'\\');
                shortName = shortName ? (shortName + 1) : path.c_str();
                PlaylistItem item;
                item.title = shortName;
                item.sourcePathOrUrl = path;
                g_playlist.push_back(std::move(item));
            }
        }
    }
    DragFinish(hDrop);

    RefreshPlaylistUI();
    if ((!g_fileLoaded.load() || firstAddedIdx == 0) && firstAddedIdx < static_cast<int>(g_playlist.size())) {
        PlayPlaylistIndex(hwnd, firstAddedIdx);
    }
}

void RemoveSelectedPlaylistItem(HWND hwnd) {
    int sel = static_cast<int>(SendMessageW(hListPlaylist, LB_GETCURSEL, 0, 0));
    if (sel < 0 || sel >= static_cast<int>(g_playlist.size())) return;

    bool wasPlayingSelected = (sel == g_currentPlaylistIndex);
    g_playlist.erase(g_playlist.begin() + sel);

    if (g_playlist.empty()) {
        g_currentPlaylistIndex = -1;
        g_isPlaying.store(false);
        g_fileLoaded.store(false);
        g_joc714Engine.SetWorkersPaused(true); g_joc714Engine.DetachActiveCache(); g_joc714Engine.ClearPreloadCache();
        g_jocObjEngine.SetWorkersPaused(true); g_jocObjEngine.DetachActiveCache();
        StopWasapiEngine();
        StopDecoderThread();
        g_admEngine.Close();
        g_decoder.Close();
        g_ringBuffer.ForceResetOnOpen();
        ResetTrackArtworkAndLyrics();
        SetWindowTextW(hEditMediaInfo, Tr(StrId::PLAYLIST_EMPTY));
    } else if (wasPlayingSelected) {
        int nextIdx = std::min<int>(sel, static_cast<int>(g_playlist.size()) - 1);
        PlayPlaylistIndex(hwnd, nextIdx);
    } else if (sel < g_currentPlaylistIndex) {
        g_currentPlaylistIndex--;
    }

    RefreshPlaylistUI();
    int newSel = std::min<int>(sel, static_cast<int>(g_playlist.size()) - 1);
    if (newSel >= 0) SendMessageW(hListPlaylist, LB_SETCURSEL, newSel, 0);
}

void MoveSelectedPlaylistItem(int direction) {
    int sel = static_cast<int>(SendMessageW(hListPlaylist, LB_GETCURSEL, 0, 0));
    int target = sel + direction;
    if (sel < 0 || sel >= static_cast<int>(g_playlist.size())) return;
    if (target < 0 || target >= static_cast<int>(g_playlist.size())) return;

    std::swap(g_playlist[sel], g_playlist[target]);
    if (g_currentPlaylistIndex == sel) g_currentPlaylistIndex = target;
    else if (g_currentPlaylistIndex == target) g_currentPlaylistIndex = sel;

    RefreshPlaylistUI();
    SendMessageW(hListPlaylist, LB_SETCURSEL, target, 0);
}

void ProbeYouTubeFormatsWorker(HWND hwnd, std::wstring url) {
    wchar_t cmdLine[2048];
    std::swprintf(cmdLine, 2048,
        L"yt-dlp --no-playlist --extractor-args \"youtube:player_client=all;formats=missing_pot\" --list-formats \"%ls\"",
        url.c_str());

    std::string logOut;
    DWORD exitCode = 1;
    auto* outText = new std::wstring();
    if (!RunHiddenProcess(cmdLine, logOut, exitCode, true)) {
        *outText = Tr(StrId::YT_PROBE_NO_YTDLP);
    } else {
        std::wstring body;
        bool found51 = false;
        bool foundIamf773 = false;
        size_t pos = 0;
        while (pos < logOut.size()) {
            size_t endLine = logOut.find_first_of("\r\n", pos);
            std::string line = logOut.substr(
                pos, (endLine != std::string::npos) ? (endLine - pos) : std::string::npos);
            bool isHeader = line.find("ID ") == 0 && line.find("EXT") != std::string::npos;
            bool isAudio = line.find("audio only") != std::string::npos ||
                line.find("iamf") != std::string::npos ||
                line.find("ec-3") != std::string::npos ||
                line.find("ac-3") != std::string::npos ||
                line.find("773 ") == 0 || line.find("328 ") == 0 ||
                line.find("380 ") == 0 || line.find("258 ") == 0 ||
                line.find("256 ") == 0;
            if (isHeader || isAudio) {
                if (line.find("773") != std::string::npos ||
                    line.find("iamf") != std::string::npos) {
                    foundIamf773 = true;
                    found51 = true;
                }
                if (line.find("328") != std::string::npos ||
                    line.find("380") != std::string::npos ||
                    line.find("258") != std::string::npos ||
                    line.find("256") != std::string::npos ||
                    line.find("ec-3") != std::string::npos ||
                    line.find("ac-3") != std::string::npos) {
                    found51 = true;
                }
                body += ConsoleOutToWide(line) + L"\r\n";
            }
            if (endLine == std::string::npos) break;
            pos = logOut.find_first_not_of("\r\n", endLine);
            if (pos == std::string::npos) break;
        }

        std::wstring header = foundIamf773
            ? Tr(StrId::YT_PROBE_HDR_773)
            : (found51 ? Tr(StrId::YT_PROBE_HDR_51)
                       : Tr(StrId::YT_PROBE_HDR_20));
        *outText = header + Tr(StrId::YT_PROBE_TITLE) + body;
    }

    (void)exitCode;
    g_isProbingYtFormats.store(false, std::memory_order_release);
    if (!PostMessageW(hwnd, WM_APP_YT_PROBE_DONE, 0, reinterpret_cast<LPARAM>(outText))) {
        delete outText;
    }
}

void ProbeYouTubeFormats(HWND hwnd) {
    wchar_t url[1024] = L"";
    GetWindowTextW(hEditYtUrl, url, 1024);
    if (std::wcslen(url) < 8) {
        MessageBoxW(hwnd, Tr(StrId::MSG_URL_REQ_BODY), Tr(StrId::MSG_URL_REQ_TITLE), MB_ICONINFORMATION);
        return;
    }
    if (g_isProbingYtFormats.exchange(true, std::memory_order_acq_rel)) return;

    g_showingYtProbeOutput.store(true, std::memory_order_release);
    EnableWindow(hBtnYtProbe, FALSE);
    SetWindowTextW(hEditMediaInfo, Tr(StrId::YT_PROBE_RUNNING));
    std::thread(ProbeYouTubeFormatsWorker, hwnd, std::wstring(url)).detach();
}

// Agrega el enlace a la cola; si ya hay una pista reproduciéndose, queda en cola y se prepara en segundo plano sin alterar la actual
void QueueYouTubeUrl(HWND hwnd, bool playIfIdle) {
    wchar_t url[1024] = L"";
    GetWindowTextW(hEditYtUrl, url, 1024);
    if (std::wcslen(url) < 8) return;

    if (g_isResolvingYtPlaylist.exchange(true, std::memory_order_acq_rel)) return;
    g_showingYtProbeOutput.store(false, std::memory_order_release);
    EnableWindow(hBtnYtAddPlay, FALSE);
    SetWindowTextW(hBtnYtAddPlay, Tr(StrId::BTN_YT_RESOLVING));
    SetYtLiveStatus(Tr(StrId::YT_RESOLVING_STATUS));
    RefreshCurrentMediaInfoUI();
    std::thread(ResolveYouTubeEntriesWorker, hwnd, std::wstring(url), playIfIdle).detach();
}

void PasteYouTubeUrlFromClipboardAndQueue(HWND hwnd) {
    if (!OpenClipboard(hwnd)) return;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        const wchar_t* pszText = static_cast<const wchar_t*>(GlobalLock(hData));
        if (pszText) {
            std::wstring clipStr = pszText;
            GlobalUnlock(hData);
            CloseClipboard();

            size_t first = clipStr.find_first_not_of(L" \t\r\n");
            size_t last  = clipStr.find_last_not_of(L" \t\r\n");
            if (first != std::wstring::npos && last != std::wstring::npos) {
                clipStr = clipStr.substr(first, last - first + 1);
            }

            if (clipStr.find(L"http://") == 0 || clipStr.find(L"https://") == 0) {
                SetWindowTextW(hEditYtUrl, clipStr.c_str());
                QueueYouTubeUrl(hwnd, true);
            }
            return;
        }
    }
    CloseClipboard();
}

void ShowExtraAnglesMenu(HWND hwnd) {
    HMENU hMenu = CreatePopupMenu();
    int layout = g_speakerLayoutMode.load();
    int prof   = g_decoder.effectiveProfile;

    wchar_t itemBuf[160];
    std::swprintf(itemBuf, 160, Tr(StrId::ANG_LOOK_L_FMT), GetSpeakerAngle(0, layout, prof));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_LOOK_L, itemBuf);
    std::swprintf(itemBuf, 160, Tr(StrId::ANG_LOOK_R_FMT), GetSpeakerAngle(1, layout, prof));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_LOOK_R, itemBuf);
    std::swprintf(itemBuf, 160, Tr(StrId::ANG_LOOK_LS_FMT), GetSpeakerAngle(4, layout, prof));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_LOOK_LS, itemBuf);
    std::swprintf(itemBuf, 160, Tr(StrId::ANG_LOOK_RS_FMT), GetSpeakerAngle(5, layout, prof));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_LOOK_RS, itemBuf);
    std::swprintf(itemBuf, 160, Tr(StrId::ANG_LOOK_LB_FMT), GetSpeakerAngle(6, layout, prof));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_LOOK_LB, itemBuf);
    std::swprintf(itemBuf, 160, Tr(StrId::ANG_LOOK_RB_FMT), GetSpeakerAngle(7, layout, prof));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_LOOK_RB, itemBuf);

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_DIAG_FL, Tr(StrId::ANG_DIAG_FL));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_DIAG_FR, Tr(StrId::ANG_DIAG_FR));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_DIAG_BL, Tr(StrId::ANG_DIAG_BL));
    AppendMenuW(hMenu, MF_STRING, IDC_ANG_DIAG_BR, Tr(StrId::ANG_DIAG_BR));

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING | (g_autoOrbit360 ? MF_CHECKED : 0), IDC_ANG_AUTO_ORBIT, Tr(StrId::ANG_AUTO_ORBIT));

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING | (std::fabs(g_transitionSpeedFactor - 0.08f) < 0.02f ? MF_CHECKED : 0), IDC_ANG_SPEED_SLOW, Tr(StrId::ANG_SPEED_SLOW));
    AppendMenuW(hMenu, MF_STRING | (std::fabs(g_transitionSpeedFactor - 0.16f) < 0.02f ? MF_CHECKED : 0), IDC_ANG_SPEED_NATURAL, Tr(StrId::ANG_SPEED_NATURAL));
    AppendMenuW(hMenu, MF_STRING | (g_transitionSpeedFactor >= 0.99f ? MF_CHECKED : 0), IDC_ANG_SPEED_INSTANT, Tr(StrId::ANG_SPEED_INSTANT));

    RECT rcBtn; GetWindowRect(hBtnPlusAngles, &rcBtn);
    TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, rcBtn.left, rcBtn.bottom, 0, hwnd, NULL);
    DestroyMenu(hMenu);
}

static void ProjectAngleToSquarePerimeter(float relRad, int cx, int cy, float halfSide, int& outX, int& outY) {
    float s = std::sin(relRad);
    float c = std::cos(relRad);
    float m = std::max<float>(std::fabs(s), std::fabs(c));
    if (m < 0.0001f) m = 1.0f;
    outX = cx + static_cast<int>(std::lround((s / m) * halfSide));
    outY = cy - static_cast<int>(std::lround((c / m) * halfSide));
}

void DrawVisualizerAndMeters(HDC hdc, const RECT& rc) {
    int width = static_cast<int>(rc.right - rc.left);
    int height = static_cast<int>(rc.bottom - rc.top);
    if (width <= 80 || height <= 40) return;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, width, height);
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

    HBRUSH bgBrush = CreateSolidBrush(RGB(22, 25, 32));
    RECT localRc = { 0, 0, width, height };
    FillRect(memDC, &localRc, bgBrush);
    DeleteObject(bgBrush);
    SetBkMode(memDC, TRANSPARENT);

    float vals[14];
    for (int i = 0; i < MAX_LOGICAL_CHANNELS; ++i) vals[i] = g_meterRaw[i].load(std::memory_order_relaxed);
    vals[12] = g_meterOutL.load(std::memory_order_relaxed);
    vals[13] = g_meterOutR.load(std::memory_order_relaxed);

    for (int i = 0; i < 14; ++i) {
        if (vals[i] >= g_peakHold[i]) g_peakHold[i] = vals[i];
        else g_peakHold[i] = std::max<float>(0.0f, g_peakHold[i] * 0.996f);
    }

    bool muteState[MAX_LOGICAL_CHANNELS], soloState[MAX_LOGICAL_CHANNELS], anySolo = false;
    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        muteState[c] = g_channelMute[c].load();
        soloState[c] = g_channelSolo[c].load();
        if (soloState[c]) anySolo = true;
    }

    int layoutMode = g_speakerLayoutMode.load();
    int activeProf = g_decoder.effectiveProfile;
    int rawCh      = g_loadedFileChannels.load();
    float headYaw  = g_bypassVirtualization.load() ? 0.0f : g_targetYawDegrees.load();

    // Consultar instantanea OAMD sincronizada con g_currentFrame
    OamdFrameSnapshot oamdSnap{};
    bool hasJocRoom = false;
    if (g_fileLoaded.load(std::memory_order_acquire) && g_hasLiveOamdObjects.load(std::memory_order_acquire)) {
        uint64_t curSmp = g_currentFrame.load(std::memory_order_acquire);
        hasJocRoom = g_jocObjEngine.IsActive()
            ? (g_jocObjEngine.GetDynamicObjectCount() > 0)
            : (g_joc714Engine.IsActive()
                ? g_joc714Engine.SampleOamdInterpolated(curSmp, oamdSnap)
                : g_oamdSync.SampleInterpolated(static_cast<int64_t>(curSmp), oamdSnap));
    }
    // Distribucion de zonas:
    // - Con JOC activo: [Sala 3D (~32%)] | [Radar Cuadrado (~24%)] | [Medidores Dinamicos (~44%)]
    // - Sin JOC activo: [Radar Cuadrado (~34%)] | [Medidores Dinamicos (~66%)]
    RECT rcRoom3D = { 0, 0, 0, 0 };
    RECT rcRadar  = { 8, 6, 0, height - 6 };
    int meterStartX = 0;

    if (hasJocRoom) {
        int zoneH       = std::max<int>(80, height - 12);
        int roomAvailH  = std::max<int>(80, zoneH - 30);
        int radarAvailH = std::max<int>(80, zoneH - 26);
        int idealRoomW  = std::max<int>(215, roomAvailH + 20);
        int idealRadarW = std::max<int>(205, radarAvailH + 22);
        int minMeterW   = (width >= 760)
            ? std::clamp<int>(static_cast<int>(width * 0.25f), 275, 380)
            : std::max<int>(235, static_cast<int>(width * 0.32f));
        int maxSpatialW = std::max<int>(340, width - minMeterW - 42);
        int roomW = 0, radarW = 0;
        if (idealRoomW + idealRadarW <= maxSpatialW) {
            roomW  = idealRoomW;
            radarW = idealRadarW;
        } else {
            roomW  = static_cast<int>(maxSpatialW * 0.515f);
            radarW = static_cast<int>(maxSpatialW * 0.485f);
        }
        rcRoom3D    = { 8, 6, 8 + roomW, height - 6 };
        rcRadar     = { rcRoom3D.right + 12, 6, rcRoom3D.right + 12 + radarW, height - 6 };
        meterStartX = rcRadar.right + 14;
    } else {
        int zoneH       = std::max<int>(80, height - 12);
        int radarAvailH = std::max<int>(80, zoneH - 26);
        int idealRadarW = std::max<int>(205, radarAvailH + 22);
        int minMeterW   = (width >= 680)
            ? std::clamp<int>(static_cast<int>(width * 0.44f), 300, 620)
            : std::max<int>(240, static_cast<int>(width * 0.50f));
        int maxRadarW   = std::max<int>(195, std::min<int>(static_cast<int>(width * 0.52f), width - minMeterW - 28));
        int radarW      = std::min<int>(idealRadarW, maxRadarW);
        rcRadar         = { 8, 6, 8 + radarW, height - 6 };
        meterStartX     = rcRadar.right + 14;
    }

    HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(48, 56, 70));
    HPEN divPen  = CreatePen(PS_SOLID, 1, RGB(75, 86, 105));
    HPEN polyPen = CreatePen(PS_DOT, 1, (layoutMode == 1) ? RGB(70, 155, 235) : RGB(80, 145, 115));
    HPEN oldPen  = (HPEN)SelectObject(memDC, gridPen);

    // Recursos GDI compartidos para esferas OAMD
    HPEN dropPen     = CreatePen(PS_DOT, 1, RGB(65, 165, 95));
    HPEN spherePen   = CreatePen(PS_SOLID, 1, RGB(20, 90, 40));
    HPEN parkedPen   = CreatePen(PS_SOLID, 1, RGB(70, 95, 80));
    HBRUSH activeObjBr = CreateSolidBrush(RGB(42, 218, 86));
    HBRUSH hiObjBr     = CreateSolidBrush(RGB(175, 255, 190));
    HBRUSH parkedObjBr = CreateSolidBrush(RGB(52, 85, 62));

    std::vector<int> objDrawOrder;
    if (hasJocRoom) {
        for (int i = 1; i < 16; ++i) {
            if (oamdSnap.slots[i].valid) objDrawOrder.push_back(i);
        }
        std::sort(objDrawOrder.begin(), objDrawOrder.end(), [&](int a, int b) {
            return oamdSnap.slots[a].y < oamdSnap.slots[b].y;
        });
    }

    // =====================================================================
    // ZONA 1 (CONDICIONAL JOC): SALA 3D EN PERSPECTIVA ESTILO DAW
    // =====================================================================
    const VisualizerLabels visLbl = BuildCurrentVisualizerLabels();
    if (hasJocRoom) {
        int pad = 10;
        int availW = std::max<int>(80, static_cast<int>(rcRoom3D.right - rcRoom3D.left) - pad * 2);
        int availH = std::max<int>(80, static_cast<int>(rcRoom3D.bottom - rcRoom3D.top) - 30);
        int side   = std::min<int>(availW, availH);

        DawRoomBox rb{};
        rb.outL = static_cast<float>(rcRoom3D.left + pad + (availW - side) / 2);
        rb.outR = rb.outL + static_cast<float>(side);
        rb.outT = static_cast<float>(rcRoom3D.top + 8 + (availH - side) / 2);
        rb.outB = rb.outT + static_cast<float>(side);

        float sideF = static_cast<float>(side);
        rb.inL = rb.outL + sideF * 0.24f;
        rb.inR = rb.outR - sideF * 0.24f;
        rb.inT = rb.outT + sideF * 0.24f;
        rb.inB = rb.outB - sideF * 0.24f;

        // Pantalla frontal en pared de fondo (y = 0)
        RECT scrRc = {
            static_cast<LONG>(rb.inL + (rb.inR - rb.inL) * 0.14f),
            static_cast<LONG>(rb.inT + (rb.inB - rb.inT) * 0.14f),
            static_cast<LONG>(rb.inR - (rb.inR - rb.inL) * 0.14f),
            static_cast<LONG>(rb.inB - (rb.inB - rb.inT) * 0.22f)
        };
        HBRUSH scrBrush = CreateSolidBrush(RGB(44, 50, 58));
        FillRect(memDC, &scrRc, scrBrush);
        DeleteObject(scrBrush);

        // Cuadricula 3D en piso y paredes laterales
        SelectObject(memDC, gridPen);
        for (int i = 1; i <= 3; ++i) {
            float f = static_cast<float>(i) / 4.0f;
            POINT p1{}, p2{};
            float sc = 1.0f;
            ProjectDawRoomPoint(rb, f, 0.0f, 0.0f, p1, sc); ProjectDawRoomPoint(rb, f, 1.0f, 0.0f, p2, sc);
            MoveToEx(memDC, p1.x, p1.y, NULL); LineTo(memDC, p2.x, p2.y);

            ProjectDawRoomPoint(rb, 0.0f, f, 0.0f, p1, sc); ProjectDawRoomPoint(rb, 1.0f, f, 0.0f, p2, sc);
            MoveToEx(memDC, p1.x, p1.y, NULL); LineTo(memDC, p2.x, p2.y);

            ProjectDawRoomPoint(rb, 0.0f, 0.0f, f, p1, sc); ProjectDawRoomPoint(rb, 0.0f, 1.0f, f, p2, sc);
            MoveToEx(memDC, p1.x, p1.y, NULL); LineTo(memDC, p2.x, p2.y);

            ProjectDawRoomPoint(rb, 1.0f, 0.0f, f, p1, sc); ProjectDawRoomPoint(rb, 1.0f, 1.0f, f, p2, sc);
            MoveToEx(memDC, p1.x, p1.y, NULL); LineTo(memDC, p2.x, p2.y);
        }

        // Contorno de caja de sala
        SelectObject(memDC, divPen);
        SelectObject(memDC, GetStockObject(NULL_BRUSH));
        Rectangle(memDC, static_cast<int>(rb.inL), static_cast<int>(rb.inT), static_cast<int>(rb.inR), static_cast<int>(rb.inB));
        Rectangle(memDC, static_cast<int>(rb.outL), static_cast<int>(rb.outT), static_cast<int>(rb.outR), static_cast<int>(rb.outB));
        MoveToEx(memDC, static_cast<int>(rb.inL), static_cast<int>(rb.inT), NULL); LineTo(memDC, static_cast<int>(rb.outL), static_cast<int>(rb.outT));
        MoveToEx(memDC, static_cast<int>(rb.inR), static_cast<int>(rb.inT), NULL); LineTo(memDC, static_cast<int>(rb.outR), static_cast<int>(rb.outT));
        MoveToEx(memDC, static_cast<int>(rb.inL), static_cast<int>(rb.inB), NULL); LineTo(memDC, static_cast<int>(rb.outL), static_cast<int>(rb.outB));
        MoveToEx(memDC, static_cast<int>(rb.inR), static_cast<int>(rb.inB), NULL); LineTo(memDC, static_cast<int>(rb.outR), static_cast<int>(rb.outB));

        // Objetos OAMD ordenados back-to-front
        SelectObject(memDC, hFontSmall);
        for (int id : objDrawOrder) {
            const OamdObjPos3& o = oamdSnap.slots[id];
            bool parked = (o.x < 0.005f && o.y < 0.005f && o.z < 0.005f);

            POINT pt{}, floorPt{};
            float sc = 1.0f;
            ProjectDawRoomPoint(rb, o.x, o.y, o.z, pt, sc);
            ProjectDawRoomPoint(rb, o.x, o.y, 0.0f, floorPt, sc);

            if (!parked && o.z > 0.02f) {
                SelectObject(memDC, dropPen);
                MoveToEx(memDC, pt.x, pt.y, NULL); LineTo(memDC, floorPt.x, floorPt.y);
            }

            int rad = parked ? 3 : std::max<int>(5, static_cast<int>(std::lround(9.0f * sc)));
            SelectObject(memDC, parked ? parkedPen : spherePen);
            SelectObject(memDC, parked ? parkedObjBr : activeObjBr);
            Ellipse(memDC, pt.x - rad, pt.y - rad, pt.x + rad, pt.y + rad);

            if (!parked) {
                int hr = std::max<int>(2, rad / 3);
                SelectObject(memDC, GetStockObject(NULL_PEN));
                SelectObject(memDC, hiObjBr);
                Ellipse(memDC, pt.x - rad / 2, pt.y - rad / 2, pt.x - rad / 2 + hr, pt.y - rad / 2 + hr);

                wchar_t lbl[8];
                std::swprintf(lbl, 8, L"%d", id);
                SetTextColor(memDC, RGB(12, 24, 16));
                TextOutW(memDC, pt.x - (id >= 10 ? 5 : 3), pt.y - 6, lbl, static_cast<int>(std::wcslen(lbl)));
            }
        }

        RECT lblRoom = { rcRoom3D.left, rcRoom3D.bottom - 18, rcRoom3D.right, rcRoom3D.bottom };
        wchar_t roomTxt[96];
        std::swprintf(roomTxt, 96, L"%ls JOC (%d %ls)", visLbl.roomPrefix,
                      static_cast<int>(objDrawOrder.size()), visLbl.objShort);
        SetTextColor(memDC, RGB(90, 235, 130));
        DrawTextW(memDC, roomTxt, -1, &lblRoom, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(memDC, divPen);
        MoveToEx(memDC, rcRoom3D.right + 6, 8, NULL); LineTo(memDC, rcRoom3D.right + 6, height - 8);
    }

    // =====================================================================
    // ZONA 2: RADAR 360° ADAPTADO A CUADRADO (TOP VIEW + CAMA + OBJETOS)
    // =====================================================================
    int cx = static_cast<int>(rcRadar.left + rcRadar.right) / 2;
    int cy = static_cast<int>(rcRadar.top + rcRadar.bottom) / 2 - 8;
    int radarW = static_cast<int>(rcRadar.right - rcRadar.left);
    int radarH = static_cast<int>(rcRadar.bottom - rcRadar.top) - 26;
    int halfSide = std::max<int>(30, std::min<int>(radarW, radarH) / 2 - 18);

    HBRUSH radarBg = CreateSolidBrush(RGB(16, 18, 24));
    RECT sqOuter = { cx - halfSide, cy - halfSide, cx + halfSide, cy + halfSide };
    FillRect(memDC, &sqOuter, radarBg);
    DeleteObject(radarBg);

    // Cuadricula interna del radar cuadrado
    SelectObject(memDC, gridPen);
    for (int i = 1; i <= 3; ++i) {
        int gx = (cx - halfSide) + (halfSide * 2 * i) / 4;
        int gy = (cy - halfSide) + (halfSide * 2 * i) / 4;
        MoveToEx(memDC, gx, cy - halfSide, NULL); LineTo(memDC, gx, cy + halfSide);
        MoveToEx(memDC, cx - halfSide, gy, NULL); LineTo(memDC, cx + halfSide, gy);
    }

    // Marco exterior (cama) y cuadrado interior (techo)
    SelectObject(memDC, divPen);
    SelectObject(memDC, GetStockObject(NULL_BRUSH));
    Rectangle(memDC, cx - halfSide, cy - halfSide, cx + halfSide, cy + halfSide);

    int roofHalf = static_cast<int>(halfSide * 0.58f);
    SelectObject(memDC, gridPen);
    Rectangle(memDC, cx - roofHalf, cy - roofHalf, cx + roofHalf, cy + roofHalf);

    // Poligono de altavoces proyectado al cuadrado
    SelectObject(memDC, polyPen);
    bool hasBackBed = (activeProf == IAMF_PROF_71 || activeProf == IAMF_PROF_712 || activeProf == IAMF_PROF_714);
    int polyOrder51[5] = { 2, 1, 5, 4, 0 };
    int polyOrder71[7] = { 2, 1, 5, 7, 6, 4, 0 };
    const int* orderPtr = hasBackBed ? polyOrder71 : polyOrder51;
    int orderCount = hasBackBed ? 7 : 5;

    for (int p = 0; p < orderCount; ++p) {
        int chA = orderPtr[p], chB = orderPtr[(p + 1) % orderCount];
        float rA = (GetSpeakerAngle(chA, layoutMode, activeProf) - headYaw) * DEG2RAD;
        float rB = (GetSpeakerAngle(chB, layoutMode, activeProf) - headYaw) * DEG2RAD;
        int xA = 0, yA = 0, xB = 0, yB = 0;
        ProjectAngleToSquarePerimeter(rA, cx, cy, static_cast<float>(halfSide), xA, yA);
        ProjectAngleToSquarePerimeter(rB, cx, cy, static_cast<float>(halfSide), xB, yB);
        if (p == 0) MoveToEx(memDC, xA, yA, NULL);
        LineTo(memDC, xB, yB);
    }

    // Dibujar altavoces de cama y techo sobre el radar cuadrado
    const wchar_t* spkNames[12] = { L"L", L"R", L"C", L"LFE", L"Ls", L"Rs", L"Lrs", L"Rrs", L"Ltf", L"Rtf", L"Ltr", L"Rtr" };
    SelectObject(memDC, hFontSmall);

    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        bool chPresent = IsChannelActiveInProfile(c, activeProf, rawCh);
        if (!chPresent && IsCeilingChannel(c)) continue;

        bool chActive = chPresent && !muteState[c] && (!anySolo || soloState[c]);
        float level = chActive ? vals[c] : 0.0f;

        float relDeg = (c == 3) ? 0.0f : (GetSpeakerAngle(c, layoutMode, activeProf) - headYaw);
        float relRad = relDeg * DEG2RAD;

        int sx = cx, sy = cy;
        if (c == 3) {
            sx = cx;
            sy = cy - static_cast<int>(halfSide * 0.28f);
        } else {
            float targetHalf = IsCeilingChannel(c) ? static_cast<float>(roofHalf) : static_cast<float>(halfSide);
            ProjectAngleToSquarePerimeter(relRad, cx, cy, targetHalf, sx, sy);
        }

        if (level > 0.015f) {
            COLORREF beamCol = (c == 3) ? RGB(160, 95, 195) : (IsCeilingChannel(c) ? RGB(230, 170, 45) : RGB(45, 165, 115));
            HPEN beamPen = CreatePen(PS_SOLID, 1, beamCol);
            SelectObject(memDC, beamPen);
            MoveToEx(memDC, cx, cy, NULL); LineTo(memDC, sx, sy);
            DeleteObject(beamPen);
        }

        int dotR = 4 + static_cast<int>(std::clamp<float>(level * 6.0f, 0.0f, 5.0f));
        COLORREF dotCol = RGB(55, 62, 76);
        if (!chPresent) dotCol = RGB(38, 42, 50);
        else if (!chActive) dotCol = RGB(125, 45, 45);
        else if (level > 0.015f) {
            if (c == 3) dotCol = RGB(185, 115, 225);
            else if (IsCeilingChannel(c)) dotCol = RGB(245, 190, 55);
            else if (c >= 6) dotCol = RGB(55, 190, 245);
            else dotCol = RGB(46, 215, 120);
        }

        HBRUSH dotBrush = CreateSolidBrush(dotCol);
        SelectObject(memDC, dotBrush); SelectObject(memDC, divPen);
        Ellipse(memDC, sx - dotR, sy - dotR, sx + dotR, sy + dotR);
        DeleteObject(dotBrush);

        SetTextColor(memDC, chActive ? (IsCeilingChannel(c) ? RGB(250, 210, 100) : RGB(205, 215, 230)) : RGB(100, 108, 120));
        int tx = sx, ty = sy;
        if (c == 3) {
            tx = sx - 10; ty = sy - 16;
        } else {
            float lblHalf = IsCeilingChannel(c) ? (static_cast<float>(roofHalf) - 12.0f) : (static_cast<float>(halfSide) + 12.0f);
            ProjectAngleToSquarePerimeter(relRad, cx, cy, lblHalf, tx, ty);
            tx -= 9; ty -= 6;
        }
        TextOutW(memDC, tx, ty, spkNames[c], static_cast<int>(std::wcslen(spkNames[c])));
    }

    // Superponer objetos OAMD en el radar cuadrado cuando hay JOC activo (rotados con headYaw)
    if (hasJocRoom) {
        float yawRad = -headYaw * DEG2RAD;
        float cosY = std::cos(yawRad);
        float sinY = std::sin(yawRad);
        for (int id : objDrawOrder) {
            const OamdObjPos3& o = oamdSnap.slots[id];
            bool parked = (o.x < 0.005f && o.y < 0.005f && o.z < 0.005f);
            float dx = (o.x - 0.5f) * 2.0f;
            float dy = (o.y - 0.5f) * 2.0f;
            float rx = std::clamp<float>(dx * cosY - dy * sinY, -1.0f, 1.0f);
            float ry = std::clamp<float>(dx * sinY + dy * cosY, -1.0f, 1.0f);

            int ox = cx + static_cast<int>(std::lround(rx * halfSide));
            int oy = cy + static_cast<int>(std::lround(ry * halfSide));
            int orad = parked ? 3 : 6;

            SelectObject(memDC, parked ? parkedPen : spherePen);
            SelectObject(memDC, parked ? parkedObjBr : activeObjBr);
            Ellipse(memDC, ox - orad, oy - orad, ox + orad, oy + orad);
            if (!parked) {
                wchar_t lbl[8];
                std::swprintf(lbl, 8, L"%d", id);
                SetTextColor(memDC, RGB(12, 24, 16));
                TextOutW(memDC, ox - (id >= 10 ? 5 : 3), oy - 6, lbl, static_cast<int>(std::wcslen(lbl)));
            }
        }
    }

    // Oyente en el centro del radar cuadrado
    HBRUSH headBrush = CreateSolidBrush(RGB(241, 196, 15));
    HPEN headPen = CreatePen(PS_SOLID, 1, RGB(241, 196, 15));
    HBRUSH oldHeadBrush = (HBRUSH)SelectObject(memDC, headBrush);
    HPEN oldHeadPen = (HPEN)SelectObject(memDC, headPen);
    Ellipse(memDC, cx - 5, cy - 5, cx + 5, cy + 5);
    SelectObject(memDC, oldHeadBrush);
    SelectObject(memDC, oldHeadPen);
    DeleteObject(headBrush);
    DeleteObject(headPen);

    int activeBusCh = g_wasapiActiveOutChannels.load();
    RECT lblRadar = { rcRadar.left, rcRadar.bottom - 18, rcRadar.right, rcRadar.bottom };
    if (g_bypassVirtualization.load()) {
        SetTextColor(memDC, RGB(245, 185, 65));
        DrawTextW(memDC, visLbl.modeRaw, -1, &lblRadar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (g_spatialAudioActive.load()) {
        SetTextColor(memDC, RGB(80, 235, 150));
        wchar_t fTxt[80];
        std::swprintf(fTxt, 80, L"%ls (%ls)", visLbl.modeSpatial, GetProfileDisplayName(activeProf));
        DrawTextW(memDC, fTxt, -1, &lblRadar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (g_useWindowsSpatializer.load() && activeBusCh == 8) {
        SetTextColor(memDC, RGB(80, 235, 150));
        wchar_t fTxt[80];
        std::swprintf(fTxt, 80, L"%ls (%ls)", visLbl.modeWinMulti, GetProfileDisplayName(activeProf));
        DrawTextW(memDC, fTxt, -1, &lblRadar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        SetTextColor(memDC, RGB(115, 195, 255));
        wchar_t fTxt[80];
        std::swprintf(fTxt, 80, L"%ls (%ls)", visLbl.modeBinaural, GetProfileDisplayName(activeProf));
        DrawTextW(memDC, fTxt, -1, &lblRadar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(memDC, divPen);
    MoveToEx(memDC, rcRadar.right + 6, 8, NULL); LineTo(memDC, rcRadar.right + 6, height - 8);

    // =====================================================================
    // ZONA 3: MEDIDORES DE NIVEL DINAMICOS (SOLO CANALES ACTIVOS + OUT L/R)
    // =====================================================================
    SelectObject(memDC, hFontSmall);
    const wchar_t* const* labels = visLbl.meterNames;

    std::vector<int> visibleMeters;
    visibleMeters.reserve(14);
    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        if (IsChannelActiveInProfile(c, activeProf, rawCh)) {
            visibleMeters.push_back(c);
        }
    }
    visibleMeters.push_back(12); // OUT L
    visibleMeters.push_back(13); // OUT R

    int barX    = meterStartX + 130;
    int barMaxW = std::max<int>(45, width - barX - 130);
    int countM  = static_cast<int>(visibleMeters.size());
    int rowH    = std::clamp<int>((height - 10) / std::max<int>(1, countM), 12, 26);
    int totalMH = rowH * countM;
    int startY  = std::max<int>(5, (height - totalMH) / 2);

    for (int idx = 0; idx < countM; ++idx) {
        int i = visibleMeters[idx];
        int y = startY + idx * rowH;
        bool isMuted = (i < 12) && !(!muteState[i] && (!anySolo || soloState[i]));

        if (i >= 12) SetTextColor(memDC, RGB(105, 210, 255));
        else if (isMuted) SetTextColor(memDC, RGB(95, 100, 112));
        else if (i >= 8) SetTextColor(memDC, RGB(245, 200, 85));
        else SetTextColor(memDC, RGB(215, 222, 232));

        RECT txtRc = { meterStartX, y, barX - 6, y + rowH };
        DrawTextW(memDC, labels[i], -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        float lin  = vals[i], pk = g_peakHold[i];
        float db   = (lin > 0.0001f) ? (20.0f * std::log10(lin)) : -60.0f;
        float pkDb = (pk > 0.0001f) ? (20.0f * std::log10(pk)) : -60.0f;

        float norm   = std::clamp<float>((db + 60.0f) / 60.0f, 0.0f, 1.0f);
        float pkNorm = std::clamp<float>((pkDb + 60.0f) / 60.0f, 0.0f, 1.0f);

        int vPad = (rowH >= 18) ? 3 : 2;
        RECT trackRc = { barX, y + vPad, barX + barMaxW, y + rowH - vPad };
        HBRUSH trackBrush = CreateSolidBrush(RGB(15, 17, 22));
        FillRect(memDC, &trackRc, trackBrush);
        DeleteObject(trackBrush);

        int fillW = static_cast<int>(norm * barMaxW);
        if (fillW > 0) {
            COLORREF barColor = isMuted ? RGB(75, 80, 90) : RGB(46, 204, 113);
            if (!isMuted) {
                if (db > -6.0f) barColor = RGB(241, 196, 15);
                if (db > -1.0f) barColor = RGB(231, 76, 60);
                if (i >= 12 && db <= -6.0f) barColor = RGB(52, 152, 219);
                else if (i >= 8 && i < 12 && db <= -6.0f) barColor = RGB(230, 165, 45);
            }
            RECT fillRc = { barX, y + vPad, barX + fillW, y + rowH - vPad };
            HBRUSH fillBrush = CreateSolidBrush(barColor);
            FillRect(memDC, &fillRc, fillBrush);
            DeleteObject(fillBrush);
        }

        int pkX = barX + static_cast<int>(pkNorm * barMaxW);
        if (pkX > barX + 2) {
            HPEN pkPen = CreatePen(PS_SOLID, 2, (pkDb > -1.0f) ? RGB(255, 80, 80) : RGB(235, 240, 250));
            SelectObject(memDC, pkPen);
            MoveToEx(memDC, pkX, y + 1, NULL); LineTo(memDC, pkX, y + rowH - 1);
            DeleteObject(pkPen);
        }

        wchar_t dbText[64];
        if (db <= -59.5f && pkDb <= -59.5f) std::swprintf(dbText, 64, L"-inf dB");
        else std::swprintf(dbText, 64, L"%+5.1f dB (Pk %+4.1f)", std::max<float>(-60.0f, db), std::max<float>(-60.0f, pkDb));

        RECT dbRc = { barX + barMaxW + 6, y, width - 8, y + rowH };
        SetTextColor(memDC, RGB(175, 185, 198));
        DrawTextW(memDC, dbText, -1, &dbRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }

    // Limpieza completa de recursos GDI
    SelectObject(memDC, oldPen);
    DeleteObject(gridPen); DeleteObject(divPen); DeleteObject(polyPen);
    DeleteObject(dropPen); DeleteObject(spherePen); DeleteObject(parkedPen);
    DeleteObject(activeObjBr); DeleteObject(hiObjBr); DeleteObject(parkedObjBr);

    BitBlt(hdc, 0, 0, width, height, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp); DeleteObject(memBmp); DeleteDC(memDC);
}

bool RenderVisualizerDirect2D(HWND hwnd, const RECT& rcClient) {
    VisualizerFrameInput in{};
    for (int i = 0; i < MAX_LOGICAL_CHANNELS; ++i) in.vals[i] = g_meterRaw[i].load(std::memory_order_relaxed);
    in.vals[12] = g_meterOutL.load(std::memory_order_relaxed);
    in.vals[13] = g_meterOutR.load(std::memory_order_relaxed);

    for (int i = 0; i < 14; ++i) {
        if (in.vals[i] >= g_peakHold[i]) g_peakHold[i] = in.vals[i];
        else g_peakHold[i] = std::max<float>(0.0f, g_peakHold[i] * 0.998f);
        in.peakHold[i] = g_peakHold[i];
    }

    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        in.muteState[c] = g_channelMute[c].load(std::memory_order_relaxed);
        in.soloState[c] = g_channelSolo[c].load(std::memory_order_relaxed);
        if (in.soloState[c]) in.anySolo = true;
    }

    in.layoutMode            = g_speakerLayoutMode.load(std::memory_order_relaxed);
    in.activeProf            = g_decoder.effectiveProfile;
    in.rawCh                 = g_loadedFileChannels.load(std::memory_order_relaxed);
    in.bypassVirtualization  = g_bypassVirtualization.load(std::memory_order_relaxed);
    in.headYaw               = in.bypassVirtualization ? 0.0f : g_targetYawDegrees.load(std::memory_order_relaxed);
    in.dpi                   = static_cast<float>(g_currentDpi);
    in.spatialAudioActive    = g_spatialAudioActive.load(std::memory_order_relaxed);
    in.useWindowsSpatializer = g_useWindowsSpatializer.load(std::memory_order_relaxed);
    in.activeBusCh           = g_wasapiActiveOutChannels.load(std::memory_order_relaxed);
    in.isPlaying             = g_isPlaying.load(std::memory_order_acquire);
    in.showObjectIds         = g_showJocObjectIds.load(std::memory_order_acquire);

    if (g_fileLoaded.load(std::memory_order_acquire) && g_hasLiveOamdObjects.load(std::memory_order_acquire)) {
        uint64_t curSmp = g_currentFrame.load(std::memory_order_acquire);
        uint64_t visSmp = g_d2dVisualizer.ComputeVisualSample(curSmp, g_decoder.sampleRate, in.isPlaying);
        if (g_admEngine.IsActive()) {
            AdmVisualObject admObjs[MAX_VISUAL_OBJECTS];
            int cnt = g_admEngine.SampleVisualObjects(visSmp, admObjs, MAX_VISUAL_OBJECTS);
            in.isAdmNativeRoom = true;
            in.visObjectCount = cnt;
            for (int i = 0; i < cnt; ++i) {
                in.visObjects[i] = { admObjs[i].id, admObjs[i].x, admObjs[i].y, admObjs[i].z,
                                     admObjs[i].size, admObjs[i].valid, admObjs[i].level };
            }
            in.hasJocRoom = (g_admEngine.GetDynamicObjectCount() > 0);
        } else if (g_jocObjEngine.IsActive()) {
            AdmVisualObject admObjs[MAX_VISUAL_OBJECTS];
            int cnt = g_jocObjEngine.SampleVisualObjects(visSmp, admObjs, MAX_VISUAL_OBJECTS);
            in.isAdmNativeRoom = false;
            in.visObjectCount = cnt;
            for (int i = 0; i < cnt; ++i) {
                in.visObjects[i] = { admObjs[i].id, admObjs[i].x, admObjs[i].y, admObjs[i].z,
                                     admObjs[i].size, admObjs[i].valid, admObjs[i].level };
            }
            in.hasJocRoom = (g_jocObjEngine.GetDynamicObjectCount() > 0);
        } else {
            OamdFrameSnapshot oamdSnap{};
            bool ok = g_joc714Engine.IsActive()
                ? g_joc714Engine.SampleOamdInterpolated(visSmp, oamdSnap)
                : g_oamdSync.SampleInterpolated(static_cast<int64_t>(visSmp), oamdSnap);
            if (ok) {
                int cnt = 0;
                for (int i = 1; i < 16 && cnt < MAX_VISUAL_OBJECTS; ++i) {
                    if (oamdSnap.slots[i].valid) {
                        in.visObjects[cnt++] = { i, oamdSnap.slots[i].x, oamdSnap.slots[i].y,
                                                 oamdSnap.slots[i].z, 0.0f, true, -1.0f };
                    }
                }
                in.isAdmNativeRoom = false;
                in.visObjectCount = cnt;
                in.hasJocRoom = (cnt > 0);
            }
        }
    }

    const VisualizerLabels visLabels = BuildCurrentVisualizerLabels();
    in.labels                   = &visLabels;
    in.getSpeakerAngle          = &GetSpeakerAngle;
    in.isChannelActiveInProfile = &IsChannelActiveInProfile;
    in.getProfileDisplayName    = &GetProfileDisplayName;

    return g_d2dVisualizer.Render(hwnd, rcClient, in);
}

// ============================================================================
// Exportacion Offline Broadcast (extraccion de linea de tiempo 3D + Audio WAV)
// ============================================================================
static std::vector<std::pair<int64_t, OamdFrameSnapshot>> ExtractOamdTimelineFast(
    const std::wstring& filepath, uint32_t sampleRate, std::atomic<bool>& cancelFlag) {
    std::vector<std::pair<int64_t, OamdFrameSnapshot>> result;
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), NULL, 0, NULL, NULL);
    if (utf8Len <= 0) return result;
    std::string utf8Path(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), &utf8Path[0], utf8Len, NULL, NULL);

    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, utf8Path.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(fmt, nullptr) < 0) {
        if (fmt) avformat_close_input(&fmt);
        return result;
    }
    int audioIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioIdx < 0 || fmt->streams[audioIdx]->codecpar->codec_id != AV_CODEC_ID_EAC3) {
        avformat_close_input(&fmt);
        return result;
    }

    AVStream* st = fmt->streams[audioIdx];
    AVPacket* pkt = av_packet_alloc();
    std::vector<uint8_t> oamdBuf;
    int64_t pktIdx = 0;
    int64_t firstPts = AV_NOPTS_VALUE;
    int64_t auSamples = std::max<int64_t>(1, static_cast<int64_t>((1536.0 * sampleRate) / 48000.0));

    while (pkt && !cancelFlag.load(std::memory_order_acquire) && av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == audioIdx && pkt->data && pkt->size > 0) {
            OamdFrameSnapshot snap{};
            if (ExtractOamdPayloadFromEac3Packet(pkt->data, static_cast<size_t>(pkt->size), oamdBuf) &&
                ParseOamdAbsoluteFrame(oamdBuf, snap)) {
                int64_t smpPos = pktIdx * auSamples;
                if (pkt->pts != AV_NOPTS_VALUE) {
                    if (firstPts == AV_NOPTS_VALUE) firstPts = pkt->pts;
                    AVRational dstTb{ 1, static_cast<int>(sampleRate) };
                    int64_t ptsSmp = av_rescale_q(pkt->pts - firstPts, st->time_base, dstTb);
                    if (ptsSmp >= 0) smpPos = ptsSmp;
                }
                if (result.empty() || smpPos > result.back().first) {
                    result.emplace_back(smpPos, snap);
                }
            }
            pktIdx++;
        }
        av_packet_unref(pkt);
    }
    if (pkt) av_packet_free(&pkt);
    avformat_close_input(&fmt);
    return result;
}

static bool SampleLocalOamdTimeline(
    const std::vector<std::pair<int64_t, OamdFrameSnapshot>>& timeline,
    int64_t samplePos, OamdFrameSnapshot& outSnap) {
    if (timeline.empty()) return false;
    auto it = std::lower_bound(
        timeline.begin(), timeline.end(), samplePos,
        [](const std::pair<int64_t, OamdFrameSnapshot>& entry, int64_t target) {
            return entry.first < target;
        });
    if (it == timeline.begin()) {
        outSnap = it->second;
        return true;
    }
    if (it == timeline.end()) {
        outSnap = timeline.back().second;
        return true;
    }
    const auto& prev = *(it - 1);
    const auto& next = *it;
    int64_t span = next.first - prev.first;
    float alpha = (span > 0)
        ? std::clamp<float>(static_cast<float>(static_cast<double>(samplePos - prev.first) / static_cast<double>(span)), 0.0f, 1.0f)
        : 0.0f;
    outSnap = prev.second;
    outSnap.objectCount = std::max(prev.second.objectCount, next.second.objectCount);
    constexpr int kOamdSlotCount = static_cast<int>(sizeof(outSnap.slots) / sizeof(outSnap.slots[0]));
    for (int i = 0; i < kOamdSlotCount; ++i) {
        if (prev.second.slots[i].valid && next.second.slots[i].valid) {
            outSnap.slots[i].valid = true;
            outSnap.slots[i].x = prev.second.slots[i].x + (next.second.slots[i].x - prev.second.slots[i].x) * alpha;
            outSnap.slots[i].y = prev.second.slots[i].y + (next.second.slots[i].y - prev.second.slots[i].y) * alpha;
            outSnap.slots[i].z = prev.second.slots[i].z + (next.second.slots[i].z - prev.second.slots[i].z) * alpha;
        } else if (next.second.slots[i].valid && alpha >= 0.5f) {
            outSnap.slots[i] = next.second.slots[i];
        }
    }
    return true;
}

static void PatchWavHeaderFile(FILE* f, uint32_t sampleRate, uint16_t channels, uint16_t bitsPerSample, uint32_t dataBytes) {
    if (!f) return;
    uint16_t bps = (bitsPerSample == 24) ? 24 : 16;
    uint16_t blockAlign = static_cast<uint16_t>(channels * (bps / 8));
    uint32_t byteRate = sampleRate * blockAlign;
    uint32_t riffSize = 36u + dataBytes;
    uint8_t hdr[44] = {};
    std::memcpy(hdr + 0,  "RIFF", 4);
    std::memcpy(hdr + 4,  &riffSize, 4);
    std::memcpy(hdr + 8,  "WAVE", 4);
    std::memcpy(hdr + 12, "fmt ", 4);
    uint32_t fmtSz = 16;
    uint16_t audioFmt = 1;
    std::memcpy(hdr + 16, &fmtSz, 4);
    std::memcpy(hdr + 20, &audioFmt, 2);
    std::memcpy(hdr + 22, &channels, 2);
    std::memcpy(hdr + 24, &sampleRate, 4);
    std::memcpy(hdr + 28, &byteRate, 4);
    std::memcpy(hdr + 32, &blockAlign, 2);
    std::memcpy(hdr + 34, &bps, 2);
    std::memcpy(hdr + 36, "data", 4);
    std::memcpy(hdr + 40, &dataBytes, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(hdr, 1, sizeof(hdr), f);
}

static bool WriteFloatSamplesToWavFile(
    FILE* f, const float* samples, size_t totalFloats,
    uint16_t bitsPerSample, float gain, bool applySoftLimit, uint32_t& ioDataBytes) {
    if (!f || !samples || totalFloats == 0) return true;
    const uint16_t bytesPerSample = (bitsPerSample == 24) ? 3 : 2;
    constexpr size_t kChunkFloats = 16384;
    std::vector<uint8_t> ioBuf(kChunkFloats * bytesPerSample);

    for (size_t base = 0; base < totalFloats; base += kChunkFloats) {
        size_t n = std::min(kChunkFloats, totalFloats - base);
        if (bytesPerSample == 3) {
            uint8_t* p = ioBuf.data();
            for (size_t i = 0; i < n; ++i) {
                float v = samples[base + i] * gain;
                if (applySoftLimit) v = SoftLimitTransparent(v);
                v = std::clamp(v, -1.0f, 1.0f);
                int32_t s24 = static_cast<int32_t>(std::lround(v * 8388607.0f));
                if (s24 > 8388607) s24 = 8388607;
                if (s24 < -8388608) s24 = -8388608;
                p[0] = static_cast<uint8_t>(s24 & 0xFF);
                p[1] = static_cast<uint8_t>((s24 >> 8) & 0xFF);
                p[2] = static_cast<uint8_t>((s24 >> 16) & 0xFF);
                p += 3;
            }
        } else {
            int16_t* p = reinterpret_cast<int16_t*>(ioBuf.data());
            for (size_t i = 0; i < n; ++i) {
                float v = samples[base + i] * gain;
                if (applySoftLimit) v = SoftLimitTransparent(v);
                v = std::clamp(v, -1.0f, 1.0f);
                p[i] = static_cast<int16_t>(std::lround(v * 32767.0f));
            }
        }
        size_t bytesNow = n * bytesPerSample;
        if (fwrite(ioBuf.data(), 1, bytesNow, f) != bytesNow) return false;
        ioDataBytes += static_cast<uint32_t>(bytesNow);
    }
    return true;
}

static std::wstring GetExeDirOffline() {
    wchar_t buf[MAX_PATH] = L"";
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    std::wstring s(buf, n);
    size_t sl = s.find_last_of(L"\\/");
    return (sl != std::wstring::npos) ? s.substr(0, sl) : L"";
}

static inline void Fold12ChToGeometric51(
    const float bed[MAX_LOGICAL_CHANNELS], int nativeProf, uint32_t busCh, float out51[6]) {
    constexpr float kM3 = 0.70710678f;
    if (busCh == 1) {
        out51[0] = bed[2] * kM3;
        out51[1] = bed[2] * kM3;
        out51[2] = out51[3] = out51[4] = out51[5] = 0.0f;
        return;
    }
    if (busCh == 2) {
        out51[0] = bed[0];
        out51[1] = bed[1];
        out51[2] = out51[3] = out51[4] = out51[5] = 0.0f;
        return;
    }

    const bool hasBacks = (nativeProf == IAMF_PROF_71 || nativeProf == IAMF_PROF_712 || nativeProf == IAMF_PROF_714);
    const int  srcTops  = (nativeProf == IAMF_PROF_514 || nativeProf == IAMF_PROF_714) ? 4
                        : ((nativeProf == IAMF_PROF_512 || nativeProf == IAMF_PROF_712) ? 2 : 0);

    float outL = 0.0f, outR = 0.0f, outLs = 0.0f, outRs = 0.0f;
    if (hasBacks) {
        // Cama 7.x -> 5.x: laterales Ls/Rs (4,5) repartidos 50% energia (-3 dB) a L/R y 50% (-3 dB) a Ls/Rs de 5.1;
        // traseros Lrs/Rrs (6,7) directo 100% a Ls/Rs de 5.1 (nunca hacia L/R frontales).
        outL  = bed[0] + kM3 * bed[4];
        outR  = bed[1] + kM3 * bed[5];
        outLs = bed[6] + kM3 * bed[4];
        outRs = bed[7] + kM3 * bed[5];
    } else {
        // Cama 5.x: Ls/Rs (4,5) ya corresponden a los surrounds traseros del 5.1.
        outL  = bed[0];
        outR  = bed[1];
        outLs = bed[4];
        outRs = bed[5];
    }

    if (srcTops == 4) {
        // Techo .4: frontales Ltf/Rtf (8,9) al frente L/R; traseros Ltr/Rtr (10,11) atras Ls/Rs (-3 dB).
        outL  += kM3 * bed[8];
        outR  += kM3 * bed[9];
        outLs += kM3 * bed[10];
        outRs += kM3 * bed[11];
    } else if (srcTops == 2) {
        // Techo .2 intermedio (Ltm/Rtm en TopL/TopR 8,9): reparto exacto 50% frente y 50% atras.
        outL  += 0.5f * bed[8];
        outLs += 0.5f * bed[8];
        outR  += 0.5f * bed[9];
        outRs += 0.5f * bed[9];
    }

    out51[0] = outL;
    out51[1] = outR;
    out51[2] = bed[2];
    out51[3] = bed[3];
    out51[4] = outLs;
    out51[5] = outRs;
}

static int MapOpenJocOutputChannel(const char* lbl, uint16_t targetChannels, uint32_t rawIdx) {
    if (!lbl) return (rawIdx < targetChannels) ? static_cast<int>(rawIdx) : -1;
    if (targetChannels == 2) {
        if (_stricmp(lbl, "L") == 0 || _stricmp(lbl, "FL") == 0 || _stricmp(lbl, "Left") == 0) return 0;
        if (_stricmp(lbl, "R") == 0 || _stricmp(lbl, "FR") == 0 || _stricmp(lbl, "Right") == 0) return 1;
        return (rawIdx < 2) ? static_cast<int>(rawIdx) : -1;
    }
    if (targetChannels == 6) {
        if (_stricmp(lbl, "L") == 0 || _stricmp(lbl, "FL") == 0) return 0;
        if (_stricmp(lbl, "R") == 0 || _stricmp(lbl, "FR") == 0) return 1;
        if (_stricmp(lbl, "C") == 0 || _stricmp(lbl, "FC") == 0) return 2;
        if (_stricmp(lbl, "LFE") == 0) return 3;
        if (_stricmp(lbl, "Ls") == 0 || _stricmp(lbl, "SL") == 0 || _stricmp(lbl, "Lss") == 0 ||
            _stricmp(lbl, "BL") == 0 || _stricmp(lbl, "Lb") == 0 || _stricmp(lbl, "Lrs") == 0) return 4;
        if (_stricmp(lbl, "Rs") == 0 || _stricmp(lbl, "SR") == 0 || _stricmp(lbl, "Rss") == 0 ||
            _stricmp(lbl, "BR") == 0 || _stricmp(lbl, "Rb") == 0 || _stricmp(lbl, "Rrs") == 0) return 5;
        return -1;
    }
    if (targetChannels == 12) {
        if (_stricmp(lbl, "L") == 0 || _stricmp(lbl, "FL") == 0) return 0;
        if (_stricmp(lbl, "R") == 0 || _stricmp(lbl, "FR") == 0) return 1;
        if (_stricmp(lbl, "C") == 0 || _stricmp(lbl, "FC") == 0) return 2;
        if (_stricmp(lbl, "LFE") == 0) return 3;
        if (_stricmp(lbl, "Ls") == 0 || _stricmp(lbl, "SL") == 0 || _stricmp(lbl, "Lss") == 0) return 4;
        if (_stricmp(lbl, "Rs") == 0 || _stricmp(lbl, "SR") == 0 || _stricmp(lbl, "Rss") == 0) return 5;
        if (_stricmp(lbl, "Lb") == 0 || _stricmp(lbl, "BL") == 0 || _stricmp(lbl, "Lrs") == 0) return 6;
        if (_stricmp(lbl, "Rb") == 0 || _stricmp(lbl, "BR") == 0 || _stricmp(lbl, "Rrs") == 0) return 7;
        if (_stricmp(lbl, "Ltf") == 0 || _stricmp(lbl, "TFL") == 0 || _stricmp(lbl, "TopL") == 0) return 8;
        if (_stricmp(lbl, "Rtf") == 0 || _stricmp(lbl, "TFR") == 0 || _stricmp(lbl, "TopR") == 0) return 9;
        if (_stricmp(lbl, "Ltr") == 0 || _stricmp(lbl, "Ltb") == 0 || _stricmp(lbl, "TBL") == 0) return 10;
        if (_stricmp(lbl, "Rtr") == 0 || _stricmp(lbl, "Rtb") == 0 || _stricmp(lbl, "TBR") == 0) return 11;
        return -1;
    }
    return (rawIdx < targetChannels) ? static_cast<int>(rawIdx) : -1;
}

struct OpenJocDirectResult {
    bool               ok = false;
    uint32_t           sampleRate = 48000;
    uint16_t           channels = 0;
    float              peakAbs = 0.0f;
    std::vector<float> pcm;
    bool               streamedDirect = false;
    uint32_t           streamedDataBytes = 0;
    std::wstring       errorMsg;
};

static OpenJocDirectResult RenderOpenJocDirectOffline(
    const std::wstring& sourceFilePath,
    uint16_t wantChannels,
    ExportBinauralEngine binEngine,
    const std::wstring& streamFallbackWavPath,
    uint16_t streamFallbackBits,
    std::atomic<bool>& cancelFlag,
    std::atomic<bool>& pauseFlag,
    std::atomic<double>& outProgress01) {
    OpenJocDirectResult res{};
    res.channels = wantChannels;
    bool isEs = (GetCurrentLang() == UiLang::ES);

    std::wstring exeDir = GetExeDirOffline();
    std::vector<std::wstring> candidates;
    if (!exeDir.empty()) {
        candidates.push_back(exeDir + L"\\openjoc_capi.dll");
        candidates.push_back(exeDir + L"\\lib\\openjoc_capi.dll");
    }
    candidates.push_back(L"openjoc_capi.dll");
    candidates.push_back(L"lib\\openjoc_capi.dll");
    candidates.push_back(L"..\\lib\\openjoc_capi.dll");

    HMODULE hDll = NULL;
    for (const auto& p : candidates) {
        hDll = LoadLibraryW(p.c_str());
        if (hDll) break;
    }
    if (!hDll) {
        res.errorMsg = isEs ? L"No se pudo cargar openjoc_capi.dll." : L"Could not load openjoc_capi.dll.";
        return res;
    }
    struct DllGuard {
        HMODULE h;
        ~DllGuard() { if (h) FreeLibrary(h); }
    } dllGuard{ hDll };

    auto LoadSym = [&](const char* name, auto& fnOut) {
        FARPROC p = GetProcAddress(hDll, name);
        fnOut = nullptr;
        if (p) std::memcpy(&fnOut, &p, sizeof(fnOut));
    };

    openjoc_status (*fnCfgInit)(openjoc_decoder_config*) = nullptr;
    openjoc_status (*fnCreate)(const openjoc_decoder_config*, openjoc_stream_decoder**) = nullptr;
    openjoc_status (*fnSendChunk)(openjoc_stream_decoder*, const uint8_t*, size_t, int64_t, uint32_t) = nullptr;
    openjoc_status (*fnRecvFrame)(openjoc_stream_decoder*, openjoc_pcm_frame*) = nullptr;
    openjoc_status (*fnDrain)(openjoc_stream_decoder*) = nullptr;
    void           (*fnDestroy)(openjoc_stream_decoder*) = nullptr;
    const char*    (*fnGetLabel)(const openjoc_stream_decoder*, size_t) = nullptr;
    openjoc_status (*fnGetOutInfo)(openjoc_stream_decoder*, openjoc_output_info*) = nullptr;
    const char*    (*fnLastErr)(const openjoc_stream_decoder*) = nullptr;
    openjoc_status (*fnPcmInit)(openjoc_pcm_frame*) = nullptr;
    openjoc_status (*fnOutInfoInit)(openjoc_output_info*) = nullptr;

    LoadSym("openjoc_decoder_config_init_v1_7", fnCfgInit);
    if (!fnCfgInit) LoadSym("openjoc_decoder_config_init_v1_6", fnCfgInit);
    if (!fnCfgInit) LoadSym("openjoc_decoder_config_init", fnCfgInit);
    LoadSym("openjoc_stream_decoder_create", fnCreate);
    LoadSym("openjoc_stream_decoder_send_chunk", fnSendChunk);
    LoadSym("openjoc_stream_decoder_receive_frame", fnRecvFrame);
    LoadSym("openjoc_stream_decoder_drain", fnDrain);
    LoadSym("openjoc_stream_decoder_destroy", fnDestroy);
    LoadSym("openjoc_stream_decoder_get_channel_label", fnGetLabel);
    LoadSym("openjoc_stream_decoder_get_output_info", fnGetOutInfo);
    LoadSym("openjoc_stream_decoder_last_error", fnLastErr);
    LoadSym("openjoc_pcm_frame_init", fnPcmInit);
    LoadSym("openjoc_output_info_init", fnOutInfoInit);

    if (!fnCfgInit || !fnCreate || !fnSendChunk || !fnRecvFrame ||
        !fnDrain || !fnDestroy || !fnGetLabel || !fnPcmInit) {
        res.errorMsg = isEs ? L"Faltan funciones ABI en openjoc_capi.dll." : L"Missing ABI symbols in openjoc_capi.dll.";
        return res;
    }

    openjoc_decoder_config cfg{};
    fnCfgInit(&cfg);
    cfg.validation_profile = OPENJOC_VALIDATION_OBSERVED_VENDOR_COMPAT;
    cfg.drc                = OPENJOC_DRC_DISABLED;
    if (wantChannels == 2) {
        cfg.render_mode    = OPENJOC_RENDER_BINAURAL;
        cfg.speaker_layout = nullptr;
        cfg.virtual_layout = "7.1.4";
        cfg.lfe_policy     = OPENJOC_LFE_EQUAL_POWER_DUAL_MONO;
        cfg.hrtf_preset    = (binEngine == ExportBinauralEngine::OpenJocKemar)
            ? OPENJOC_HRTF_SADIE_D2_KEMAR
            : OPENJOC_HRTF_SADIE_D1_KU100;
    } else {
        cfg.render_mode    = OPENJOC_RENDER_SPEAKER;
        cfg.speaker_layout = "7.1.4";
    }

    openjoc_stream_decoder* dec = nullptr;
    openjoc_status stCreate = fnCreate(&cfg, &dec);
    if ((stCreate != OPENJOC_STATUS_OK || !dec) && wantChannels == 2) {
        cfg.speaker_layout = "7.1.4";
        stCreate = fnCreate(&cfg, &dec);
    }
    if (stCreate != OPENJOC_STATUS_OK || !dec) {
        res.errorMsg = isEs ? L"No se pudo crear la sesi\u00F3n directa de OpenJOC." : L"Failed to initialize direct OpenJOC renderer.";
        return res;
    }
    struct DecGuard {
        openjoc_stream_decoder* d;
        void (*destroyFn)(openjoc_stream_decoder*);
        ~DecGuard() { if (d && destroyFn) destroyFn(d); }
    } decGuard{ dec, fnDestroy };

    std::string utf8Path = WideToUtf8(sourceFilePath);
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, utf8Path.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(fmt, nullptr) < 0) {
        if (fmt) avformat_close_input(&fmt);
        res.errorMsg = isEs ? L"No se pudo abrir la pista E-AC-3 para OpenJOC." : L"Could not open E-AC-3 stream for OpenJOC.";
        return res;
    }
    struct FmtGuard {
        AVFormatContext* f;
        ~FmtGuard() { if (f) avformat_close_input(&f); }
    } fmtGuard{ fmt };

    int audioIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioIdx < 0) {
        res.errorMsg = isEs ? L"No se encontr\u00F3 flujo de audio." : L"No audio stream found.";
        return res;
    }

    AVStream* st = fmt->streams[audioIdx];
    int64_t totalDurEst = 0;
    if (st->duration > 0 && st->time_base.den > 0) {
        totalDurEst = av_rescale_q(st->duration, st->time_base, AVRational{ 1, 48000 });
    } else if (fmt->duration > 0) {
        totalDurEst = static_cast<int64_t>((static_cast<double>(fmt->duration) / static_cast<double>(AV_TIME_BASE)) * 48000.0);
    }
    int64_t fileByteSize = fmt->pb ? avio_size(fmt->pb) : -1;

    openjoc_pcm_frame frame{};
    fnPcmInit(&frame);

    int route[16];
    std::fill(route, route + 16, -1);
    bool routeReady = false;
    bool outInfoQueried = false;
    FILE* streamFp = nullptr;
    constexpr size_t kMaxFloatRamFloats = 134217728ULL; // 512 MiB cap en RAM para normalizacion 2-pasadas

    if (totalDurEst > 0) {
        size_t estFloats = static_cast<size_t>(totalDurEst + 16384LL) * wantChannels;
        if (estFloats <= kMaxFloatRamFloats) res.pcm.reserve(estFloats);
    }

    std::vector<float> tmpOut;
    auto FlushStreamFallback = [&](const float* data, size_t nFloats) -> bool {
        if (!streamFp && !streamFallbackWavPath.empty()) {
            streamFp = _wfopen(streamFallbackWavPath.c_str(), L"wb");
            if (!streamFp) return false;
            PatchWavHeaderFile(streamFp, res.sampleRate, wantChannels, streamFallbackBits, 0);
            res.streamedDirect = true;
            if (!res.pcm.empty()) {
                if (!WriteFloatSamplesToWavFile(streamFp, res.pcm.data(), res.pcm.size(),
                                                streamFallbackBits, 1.0f, true, res.streamedDataBytes)) {
                    return false;
                }
                std::vector<float>().swap(res.pcm);
            }
        }
        if (!streamFp) return false;
        return WriteFloatSamplesToWavFile(streamFp, data, nFloats, streamFallbackBits, 1.0f, true, res.streamedDataBytes);
    };

    auto DrainFrames = [&]() -> bool {
        while (!cancelFlag.load(std::memory_order_acquire)) {
            openjoc_status rSt = fnRecvFrame(dec, &frame);
            if (rSt != OPENJOC_STATUS_FRAME_AVAILABLE && rSt != OPENJOC_STATUS_OK) break;
            if (frame.sample_count == 0 || !frame.data) continue;

            if (!outInfoQueried) {
                outInfoQueried = true;
                if (frame.sample_rate > 0) res.sampleRate = frame.sample_rate;
                if (fnGetOutInfo && fnOutInfoInit) {
                    openjoc_output_info oi{};
                    fnOutInfoInit(&oi);
                    if (fnGetOutInfo(dec, &oi) == OPENJOC_STATUS_OK && oi.sample_rate > 0) {
                        res.sampleRate = oi.sample_rate;
                    }
                }
            }
            const uint16_t routeChTarget = (wantChannels == 6) ? 12 : wantChannels;
            if (!routeReady && frame.channel_count > 0) {
                for (uint32_t c = 0; c < frame.channel_count && c < 16; ++c) {
                    route[c] = MapOpenJocOutputChannel(fnGetLabel(dec, c), routeChTarget, c);
                }
                routeReady = true;
            }

            size_t smpCnt = frame.sample_count;
            uint32_t inCh = frame.channel_count;
            size_t outFloats = smpCnt * wantChannels;
            tmpOut.assign(outFloats, 0.0f);

            for (size_t s = 0; s < smpCnt; ++s) {
                const float* src = frame.data + s * inCh;
                float* dst = tmpOut.data() + s * wantChannels;
                if (wantChannels == 6) {
                    float bed12[MAX_LOGICAL_CHANNELS] = { 0.0f };
                    for (uint32_t c = 0; c < inCh && c < 16; ++c) {
                        int bus = route[c];
                        if (bus >= 0 && bus < MAX_LOGICAL_CHANNELS) {
                            bed12[bus] += src[c];
                        }
                    }
                    Fold12ChToGeometric51(bed12, IAMF_PROF_714, MAX_LOGICAL_CHANNELS, dst);
                } else {
                    for (uint32_t c = 0; c < inCh && c < 16; ++c) {
                        int bus = route[c];
                        if (bus >= 0 && bus < static_cast<int>(wantChannels)) {
                            dst[bus] += src[c];
                        }
                    }
                }
                for (uint16_t b = 0; b < wantChannels; ++b) {
                    float a = std::fabs(dst[b]);
                    if (a > res.peakAbs) res.peakAbs = a;
                }
            }

            if (res.streamedDirect || (res.pcm.size() + outFloats > kMaxFloatRamFloats)) {
                if (!FlushStreamFallback(tmpOut.data(), outFloats)) {
                    res.errorMsg = isEs ? L"No se pudo escribir el audio WAV temporal." : L"Failed writing temporary WAV audio.";
                    return false;
                }
            } else {
                res.pcm.insert(res.pcm.end(), tmpOut.begin(), tmpOut.end());
            }
        }
        return true;
    };

    AVPacket* pkt = av_packet_alloc();
    uint64_t pktCount = 0;
    bool ioOk = true;
    while (pkt && !cancelFlag.load(std::memory_order_acquire)) {
        while (pauseFlag.load(std::memory_order_acquire) && !cancelFlag.load(std::memory_order_acquire)) {
            Sleep(40);
        }
        if (cancelFlag.load(std::memory_order_acquire)) break;

        if (av_read_frame(fmt, pkt) < 0) break;
        if (pkt->stream_index == audioIdx && pkt->data && pkt->size > 0) {
            openjoc_status sSt = fnSendChunk(dec, pkt->data, static_cast<size_t>(pkt->size), OPENJOC_NO_PTS, 0);
            if (sSt == OPENJOC_STATUS_OUTPUT_PENDING) {
                if (!DrainFrames()) { ioOk = false; av_packet_unref(pkt); break; }
                sSt = fnSendChunk(dec, pkt->data, static_cast<size_t>(pkt->size), OPENJOC_NO_PTS, 0);
            }
            if (sSt != OPENJOC_STATUS_OK && sSt != OPENJOC_STATUS_OUTPUT_PENDING &&
                sSt != OPENJOC_STATUS_NEED_MORE_INPUT && sSt != OPENJOC_STATUS_FRAME_AVAILABLE) {
                const char* errC = fnLastErr ? fnLastErr(dec) : nullptr;
                res.errorMsg = (errC && *errC) ? ConsoleOutToWide(errC)
                    : (isEs ? L"Error decodificando trama JOC en OpenJOC." : L"OpenJOC stream decode error.");
                ioOk = false;
                av_packet_unref(pkt);
                break;
            }
            if (!DrainFrames()) { ioOk = false; av_packet_unref(pkt); break; }
            pktCount++;
            if ((pktCount % 25) == 0) {
                double frac = 0.0;
                if (fileByteSize > 0 && fmt->pb) {
                    int64_t pos = avio_tell(fmt->pb);
                    if (pos >= 0) frac = static_cast<double>(pos) / static_cast<double>(fileByteSize);
                } else if (totalDurEst > 0) {
                    frac = static_cast<double>(pktCount * 1536ULL) / static_cast<double>(totalDurEst);
                }
                outProgress01.store(std::clamp(frac, 0.0, 0.99), std::memory_order_relaxed);
            }
        }
        av_packet_unref(pkt);
    }
    if (pkt) av_packet_free(&pkt);

    if (ioOk && !cancelFlag.load(std::memory_order_acquire)) {
        fnDrain(dec);
        ioOk = DrainFrames();
    }

    if (streamFp) {
        PatchWavHeaderFile(streamFp, res.sampleRate, wantChannels, streamFallbackBits, res.streamedDataBytes);
        fclose(streamFp);
        streamFp = nullptr;
    }

    if (!ioOk || cancelFlag.load(std::memory_order_acquire) || (!res.streamedDirect && res.pcm.empty())) {
        if (res.streamedDirect && !streamFallbackWavPath.empty()) DeleteFileW(streamFallbackWavPath.c_str());
        if (res.errorMsg.empty() && !cancelFlag.load(std::memory_order_acquire)) {
            res.errorMsg = isEs ? L"OpenJOC no produjo muestras de audio." : L"OpenJOC produced no output samples.";
        }
        return res;
    }

    outProgress01.store(1.0, std::memory_order_relaxed);
    res.ok = true;
    return res;
}

static bool OfflineExtractTimelineAndAudio(
    const ExportHostContext& host,
    const VideoExportConfig& cfg,
    const std::wstring& tempWavPath,
    ExportTimelineData& outTimeline,
    std::wstring& outErr,
    std::atomic<bool>& cancelFlag,
    std::atomic<bool>& pauseFlag,
    ExportProgressFn progFn,
    void* progUser) {
    bool isEs = (GetCurrentLang() == UiLang::ES);
    auto Report = [&](double frac, const wchar_t* msg) {
        if (progFn) progFn(progUser, frac, msg);
    };
    auto WaitWhilePaused = [&]() -> bool {
        while (pauseFlag.load(std::memory_order_acquire) &&
               !cancelFlag.load(std::memory_order_acquire)) {
            Sleep(50);
        }
        return !cancelFlag.load(std::memory_order_acquire);
    };

    outTimeline = ExportTimelineData{};
    uint32_t sr = (host.sampleRate > 0) ? host.sampleRate : 48000;
    if (cfg.engine == ExportEngineKind::WmfMp4 && sr != 44100 && sr != 48000) {
        sr = 48000;
    }

    // Exportacion desacoplada por completo del estado temporal del reproductor (Modo Crudo, Volumen Master, Mute/Solo, Reverb)
    const int   userIamfProf = SPATIAL_PROF_AUTO;
    const bool  disableDrc   = true;
    const int   layoutMode   = host.layoutMode;
    const float roomAmt      = 0.0f;
    const float intensity    = 0.85f;
    const float targetYaw    = 0.0f;

    const bool useAdm     = host.isAdmNative;
    const bool useJocObj  = (!useAdm && host.isEac3Joc && cfg.jocObjectMode == 0);
    const bool useJocOamd = (!useAdm && host.isEac3Joc && !useJocObj);
    const bool useOpenJocDirect = (!useAdm && host.isEac3Joc && host.hasOpenJoc &&
                                   cfg.audioMode != ExportAudioMode::OriginalCopy &&
                                   (cfg.audioMode == ExportAudioMode::Surround51 ||
                                    cfg.binauralEngine != ExportBinauralEngine::InternalM360));
    const uint16_t wavBits = (cfg.engine == ExportEngineKind::WmfMp4) ? 16 : 24;

    uint16_t wavChannels = 0;
    if (cfg.audioMode == ExportAudioMode::Binaural360)      wavChannels = 2;
    else if (cfg.audioMode == ExportAudioMode::Surround51) wavChannels = 6;

    std::unique_ptr<AdmBwfEngine> admLocal;
    std::unique_ptr<AudioDecoder> decLocal;
    std::vector<std::pair<int64_t, OamdFrameSnapshot>> fastOamd;
    bool useOpenJoc714Fallback = false;
    bool reuseCachedJoc714Ram  = false;
    uint32_t busCh = MAX_LOGICAL_CHANNELS;
    int nativeProf = IAMF_PROF_714;
    uint64_t estTotalSamples = 0;

    OpenJocDirectResult ojcDirectRes{};
    std::atomic<double> ojcDirectProg{ 0.0 };
    std::thread         ojcDirectThread;
    if (useOpenJocDirect && wavChannels > 0) {
        ojcDirectThread = std::thread([&]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            ojcDirectRes = RenderOpenJocDirectOffline(
                host.sourceFilePath, wavChannels, cfg.binauralEngine,
                tempWavPath, wavBits, cancelFlag, pauseFlag, ojcDirectProg);
        });
    }

    auto JoinOjcDirectIfNeeded = [&]() {
        if (ojcDirectThread.joinable()) ojcDirectThread.join();
    };

    Report(0.02, isEs ? L"Preparando audio y telemetr\u00EDa espacial..." : L"Preparing audio and spatial telemetry...");

    if (useAdm) {
        admLocal.reset(new AdmBwfEngine());
        if (!admLocal->TryOpenAdmBwf(host.sourceFilePath)) {
            outErr = isEs ? L"No se pudo reabrir el archivo ADM BWF." : L"Could not reopen ADM BWF file.";
            return false;
        }
        sr = admLocal->GetSampleRate();
        estTotalSamples = admLocal->GetTotalSamples();
        busCh = MAX_LOGICAL_CHANNELS;
        nativeProf = IAMF_PROF_714;
        outTimeline.isAdmNative = true;
    } else if (host.isEac3Joc) {
        // 1. Visualizacion espacial 3D (Cavern Objetos 3D o trayectorias OAMD rapidas) en paralelo con OpenJOC directo
        if (useJocObj) {
            std::wstring jocErr;
            if (!g_jocObjEngine.EnsureEngineReady(jocErr)) {
                cancelFlag.store(true, std::memory_order_release);
                JoinOjcDirectIfNeeded();
                outErr = !jocErr.empty() ? jocErr : (isEs ? L"CavernCli.exe no est\u00E1 disponible." : L"CavernCli.exe is unavailable.");
                return false;
            }
            std::shared_ptr<JocObjTrackCache> cache;
            if (g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex < static_cast<int>(g_playlist.size()) &&
                _wcsicmp(g_playlist[g_currentPlaylistIndex].sourcePathOrUrl.c_str(), host.sourceFilePath.c_str()) == 0 &&
                g_playlist[g_currentPlaylistIndex].jocObjCache) {
                cache = g_playlist[g_currentPlaylistIndex].jocObjCache;
            } else {
                cache = JocObjectsEngine::BuildCacheFromFile(host.sourceFilePath, sr, jocErr);
            }
            if (!cache) {
                cancelFlag.store(true, std::memory_order_release);
                JoinOjcDirectIfNeeded();
                outErr = !jocErr.empty() ? jocErr : (isEs ? L"No se pudo inicializar el motor de Objetos 3D." : L"Could not initialize 3D Objects engine.");
                return false;
            }
            g_jocObjEngine.AttachActiveCache(cache, 0);
            g_jocObjEngine.SetWorkersPaused(false);
            while (!g_jocObjEngine.IsActiveFullyDecoded()) {
                if (!WaitWhilePaused()) {
                    JoinOjcDirectIfNeeded();
                    return false;
                }
                if (g_jocObjEngine.HasFatalError()) {
                    cancelFlag.store(true, std::memory_order_release);
                    JoinOjcDirectIfNeeded();
                    outErr = isEs ? L"Error decodificando Objetos 3D JOC en Cavern." : L"Error decoding JOC 3D objects in Cavern.";
                    return false;
                }
                double cavPct = std::clamp(g_jocObjEngine.GetDecodedPercent() / 100.0, 0.0, 1.0);
                double ojcPct = ojcDirectProg.load(std::memory_order_relaxed);
                double comb   = useOpenJocDirect ? (0.55 * cavPct + 0.45 * ojcPct) : cavPct;
                wchar_t msg[160];
                std::swprintf(msg, 160,
                    isEs ? L"Analizando escena 3D y audio estudio: %.0f%%..." : L"Analyzing 3D scene & studio audio: %.0f%%...",
                    comb * 100.0);
                Report(0.03 + (useOpenJocDirect ? 0.55 : 0.35) * comb, msg);
                Sleep(35);
            }
            g_jocObjEngine.SeekToSample(0);
            sr = cache->sampleRate;
            estTotalSamples = cache->totalSamples;
            busCh = MAX_LOGICAL_CHANNELS;
            nativeProf = IAMF_PROF_714;
        } else {
            Report(0.04, isEs ? L"Escaneando trayectorias espaciales OAMD..." : L"Scanning OAMD spatial trajectories...");
            fastOamd = ExtractOamdTimelineFast(host.sourceFilePath, sr, cancelFlag);
            if (!WaitWhilePaused()) {
                JoinOjcDirectIfNeeded();
                return false;
            }
        }

        // Si estamos en OpenJOC directo: esperar a que termine (si iba en paralelo)
        if (useOpenJocDirect) {
            while (ojcDirectProg.load(std::memory_order_relaxed) < 0.999 &&
                   !cancelFlag.load(std::memory_order_acquire) &&
                   ojcDirectThread.joinable()) {
                if (!WaitWhilePaused()) {
                    JoinOjcDirectIfNeeded();
                    return false;
                }
                // Si el hilo ya termino por exito o error temprano, salir del bucle de espera
                if (ojcDirectRes.ok || !ojcDirectRes.errorMsg.empty()) break;
                double ojcPct = ojcDirectProg.load(std::memory_order_relaxed);
                wchar_t msg[160];
                std::swprintf(msg, 160,
                    isEs ? L"Renderizando audio directo en OpenJOC: %.0f%%..." : L"Rendering direct audio in OpenJOC: %.0f%%...",
                    ojcPct * 100.0);
                Report(0.06 + 0.52 * std::clamp(ojcPct, 0.0, 1.0), msg);
                Sleep(35);
            }
            JoinOjcDirectIfNeeded();
            if (cancelFlag.load(std::memory_order_acquire)) {
                if (ojcDirectRes.streamedDirect) DeleteFileW(tempWavPath.c_str());
                return false;
            }
            if (!ojcDirectRes.ok) {
                outErr = !ojcDirectRes.errorMsg.empty() ? ojcDirectRes.errorMsg
                    : (isEs ? L"Error en el renderizado directo OpenJOC." : L"Direct OpenJOC rendering failed.");
                return false;
            }
            sr = (ojcDirectRes.sampleRate > 0) ? ojcDirectRes.sampleRate : sr;

            // En modo OAMD rapido o si hace falta lectura de medidores de cama
            if (!useJocObj) {
                if (g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex < static_cast<int>(g_playlist.size()) &&
                    _wcsicmp(g_playlist[g_currentPlaylistIndex].sourcePathOrUrl.c_str(), host.sourceFilePath.c_str()) == 0 &&
                    g_playlist[g_currentPlaylistIndex].joc714Cache &&
                    g_playlist[g_currentPlaylistIndex].joc714Cache->IsFullyInRam()) {
                    g_joc714Engine.AttachActiveCache(g_playlist[g_currentPlaylistIndex].joc714Cache, 0);
                    g_joc714Engine.SetWorkersPaused(false);
                    reuseCachedJoc714Ram = true;
                    busCh = MAX_LOGICAL_CHANNELS;
                    nativeProf = IAMF_PROF_714;
                    if (estTotalSamples == 0) estTotalSamples = g_playlist[g_currentPlaylistIndex].joc714Cache->totalSamples;
                } else {
                    decLocal.reset(new AudioDecoder());
                    decLocal->pushToLiveOamdSync = false;
                    if (!decLocal->OpenFileOrUrl(host.sourceFilePath, disableDrc, userIamfProf, sr)) {
                        outErr = isEs ? L"No se pudo abrir la cama de medidores fuente." : L"Could not open source bed for meters.";
                        return false;
                    }
                    busCh = std::clamp<uint32_t>(decLocal->channels, 1, MAX_LOGICAL_CHANNELS);
                    nativeProf = decLocal->effectiveProfile;
                    if (estTotalSamples == 0) estTotalSamples = decLocal->totalFrames;
                }
            }
        } else {
            // Modo interno Monitor 360 o OriginalCopy: usar OpenJOC 7.1.4 si hace falta audio o cama
            if (cfg.audioMode != ExportAudioMode::OriginalCopy &&
                (cfg.engine != ExportEngineKind::WmfMp4 || sr == 44100 || sr == 48000)) {
                std::wstring ojcErr;
                if (g_joc714Engine.EnsureEngineReady(JOC_BACKEND_OPENJOC, ojcErr)) {
                    std::shared_ptr<Joc714TrackCache> ojcCache;
                    if (g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex < static_cast<int>(g_playlist.size()) &&
                        _wcsicmp(g_playlist[g_currentPlaylistIndex].sourcePathOrUrl.c_str(), host.sourceFilePath.c_str()) == 0 &&
                        g_playlist[g_currentPlaylistIndex].joc714Cache &&
                        g_playlist[g_currentPlaylistIndex].joc714Cache->backend == JOC_BACKEND_OPENJOC) {
                        ojcCache = g_playlist[g_currentPlaylistIndex].joc714Cache;
                    } else {
                        ojcCache = Joc714RamEngine::BuildCacheFromFile(host.sourceFilePath, sr, JOC_BACKEND_OPENJOC, ojcErr);
                    }
                    if (ojcCache) {
                        if (!ojcCache->diskCachePath.empty()) {
                            CacheIndexUtils::RegisterCacheEntry(ojcCache->diskCachePath, host.sourceFilePath);
                        }
                        g_joc714Engine.AttachActiveCache(ojcCache, 0);
                        g_joc714Engine.SetWorkersPaused(false);
                        double startFrac = useJocObj ? 0.38 : 0.06;
                        double spanFrac  = useJocObj ? 0.30 : 0.45;
                        while (!g_joc714Engine.IsActiveFullyDecoded()) {
                            if (!WaitWhilePaused()) return false;
                            if (g_joc714Engine.HasFatalError()) {
                                ojcCache.reset();
                                g_joc714Engine.DetachActiveCache();
                                break;
                            }
                            double pct = g_joc714Engine.GetDecodedPercent();
                            wchar_t msg[160];
                            std::swprintf(msg, 160,
                                isEs ? L"Decodificando audio OpenJOC 7.1.4: %.0f%%..." : L"Decoding OpenJOC 7.1.4 audio: %.0f%%...",
                                pct);
                            Report(startFrac + spanFrac * std::clamp(pct / 100.0, 0.0, 1.0), msg);
                            Sleep(35);
                        }
                        if (ojcCache && g_joc714Engine.IsActiveFullyDecoded()) {
                            g_joc714Engine.SeekToSample(0);
                            useOpenJoc714Fallback = true;
                            sr = ojcCache->sampleRate;
                            if (estTotalSamples == 0) estTotalSamples = ojcCache->totalSamples;
                            busCh = MAX_LOGICAL_CHANNELS;
                            nativeProf = IAMF_PROF_714;
                        }
                    }
                }
            }

            if (!useJocObj && !useOpenJoc714Fallback) {
                decLocal.reset(new AudioDecoder());
                decLocal->pushToLiveOamdSync = false;
                if (!decLocal->OpenFileOrUrl(host.sourceFilePath, disableDrc, userIamfProf, sr)) {
                    outErr = isEs ? L"No se pudo decodificar el audio fuente." : L"Could not decode source audio.";
                    return false;
                }
                sr = decLocal->sampleRate;
                estTotalSamples = decLocal->totalFrames;
                busCh = std::clamp<uint32_t>(decLocal->channels, 1, MAX_LOGICAL_CHANNELS);
                nativeProf = decLocal->effectiveProfile;
            }
        }
    } else {
        decLocal.reset(new AudioDecoder());
        decLocal->pushToLiveOamdSync = false;
        if (!decLocal->OpenFileOrUrl(host.sourceFilePath, disableDrc, userIamfProf, sr)) {
            outErr = isEs ? L"No se pudo decodificar el audio fuente." : L"Could not decode source audio.";
            return false;
        }
        sr = decLocal->sampleRate;
        estTotalSamples = decLocal->totalFrames;
        busCh = std::clamp<uint32_t>(decLocal->channels, 1, MAX_LOGICAL_CHANNELS);
        nativeProf = decLocal->effectiveProfile;
        if (decLocal->isIamfAmbisonics) nativeProf = IAMF_PROF_714;
    }

    int effectiveProf = ResolveDownmixProfile(nativeProf, userIamfProf);
    outTimeline.sampleRate      = sr;
    outTimeline.resolvedProfile = effectiveProf;
    outTimeline.wavSampleRate   = sr;
    outTimeline.wavChannels     = wavChannels;

    const int fps = (cfg.fps == 30) ? 30 : 60;
    float curMeter[14]  = { 0.0f };
    float peakHold[14]  = { 0.0f };
    double peakAge[14]  = { 0.0 };
    const double dtFrame = 1.0 / static_cast<double>(fps);

    // =========================================================================
    // RUTA A: OPENJOC DIRECTO (BINAURAL HRTF O 5.1) -> ESCRITURA WAV 24-BIT LIMPIA
    // =========================================================================
    if (useOpenJocDirect) {
        const float ojcNormGain = (!ojcDirectRes.streamedDirect && ojcDirectRes.peakAbs > 1e-5f)
            ? std::clamp(0.94406f / ojcDirectRes.peakAbs, 0.05f, 4.0f)
            : 1.0f;
        const uint64_t ojcTotalFrames = !ojcDirectRes.streamedDirect
            ? static_cast<uint64_t>(ojcDirectRes.pcm.size() / std::max<uint16_t>(1, wavChannels))
            : estTotalSamples;

        if (!ojcDirectRes.streamedDirect) {
            Report(0.62, isEs ? L"Escribiendo pista maestra WAV sin compresi\u00F3n..." : L"Writing uncompressed WAV master track...");
            FILE* wf = _wfopen(tempWavPath.c_str(), L"wb");
            if (!wf) {
                outErr = isEs ? L"No se pudo crear el archivo temporal de audio WAV." : L"Could not create temporary WAV audio file.";
                return false;
            }
            PatchWavHeaderFile(wf, sr, wavChannels, wavBits, 0);
            uint32_t dataBytes = 0;
            bool wrOk = WriteFloatSamplesToWavFile(
                wf, ojcDirectRes.pcm.data(), ojcDirectRes.pcm.size(),
                wavBits, ojcNormGain, false, dataBytes);
            PatchWavHeaderFile(wf, sr, wavChannels, wavBits, dataBytes);
            fclose(wf);
            if (!wrOk) {
                DeleteFileW(tempWavPath.c_str());
                outErr = isEs ? L"Error escribiendo WAV temporal de audio." : L"Error writing temporary audio WAV.";
                return false;
            }
        }

        const uint64_t loopTotalSamples = (ojcTotalFrames > 0) ? ojcTotalFrames : estTotalSamples;
        std::vector<float> rawBlock;
        uint64_t sampleCursor = 0;
        uint64_t frameIndex   = 0;
        uint32_t emptyReads   = 0;
        bool     bedEnded     = false;

        while (!cancelFlag.load(std::memory_order_acquire)) {
            if (!WaitWhilePaused()) break;
            if (ojcTotalFrames > 0 && sampleCursor >= ojcTotalFrames) break;

            uint64_t nextEnd = static_cast<uint64_t>(std::llround((static_cast<double>(frameIndex + 1) * sr) / fps));
            uint32_t blockFrames = (nextEnd > sampleCursor) ? static_cast<uint32_t>(nextEnd - sampleCursor) : 1;
            if (ojcTotalFrames > 0 && sampleCursor + blockFrames > ojcTotalFrames) {
                blockFrames = static_cast<uint32_t>(ojcTotalFrames - sampleCursor);
            }
            if (blockFrames == 0) break;

            size_t neededFloats = static_cast<size_t>(blockFrames) * MAX_LOGICAL_CHANNELS;
            if (rawBlock.size() < neededFloats) rawBlock.resize(neededFloats);

            uint32_t got = 0;
            bool hitEof = false;
            if (!bedEnded) {
                if (useJocObj) {
                    bool needsBuf = false;
                    got = g_jocObjEngine.ReadProjected12ChBlock(rawBlock.data(), blockFrames, hitEof, needsBuf);
                    if (needsBuf && !hitEof) { Sleep(8); continue; }
                } else if (reuseCachedJoc714Ram) {
                    bool needsBuf = false;
                    got = g_joc714Engine.ReadFramesInterleaved(rawBlock.data(), blockFrames, hitEof, needsBuf);
                    if (needsBuf && !hitEof) { Sleep(8); continue; }
                } else if (decLocal) {
                    uint32_t actualBus = busCh;
                    got = decLocal->DecodeIntoScratchBlock(rawBlock.data(), blockFrames, hitEof, actualBus);
                    busCh = std::clamp<uint32_t>(actualBus, 1, MAX_LOGICAL_CHANNELS);
                }
                if (got == 0 && !hitEof && ++emptyReads <= 8 && ojcTotalFrames == 0) continue;
                emptyReads = 0;
                if (hitEof && got < blockFrames) bedEnded = true;
            }

            uint32_t frameSamples = (ojcTotalFrames > 0) ? blockFrames : got;
            if (frameSamples == 0) break;

            float blockPeakRaw[MAX_LOGICAL_CHANNELS] = { 0.0f };
            if (got > 0) {
                if (busCh == 1) {
                    float pkC = 0.0f;
                    for (uint32_t i = 0; i < got; ++i) {
                        float a = std::fabs(rawBlock[i]);
                        if (a > pkC) pkC = a;
                    }
                    blockPeakRaw[2] = pkC;
                } else {
                    const uint32_t lim = std::min<uint32_t>(busCh, MAX_LOGICAL_CHANNELS);
                    for (uint32_t i = 0; i < got; ++i) {
                        const float* row = rawBlock.data() + static_cast<size_t>(i) * busCh;
                        for (uint32_t ch = 0; ch < lim; ++ch) {
                            float a = std::fabs(row[ch]);
                            if (a > blockPeakRaw[ch]) blockPeakRaw[ch] = a;
                        }
                    }
                }
            }

            // Medidores reales OutL / OutR directo desde la salida OpenJOC (o pico normalizado)
            float blockPeakOutL = 0.0f, blockPeakOutR = 0.0f;
            if (!ojcDirectRes.streamedDirect && !ojcDirectRes.pcm.empty()) {
                uint64_t endS = std::min<uint64_t>(ojcTotalFrames, sampleCursor + frameSamples);
                if (wavChannels == 2) {
                    for (uint64_t s = sampleCursor; s < endS; ++s) {
                        float l = std::fabs(ojcDirectRes.pcm[s * 2 + 0] * ojcNormGain);
                        float r = std::fabs(ojcDirectRes.pcm[s * 2 + 1] * ojcNormGain);
                        if (l > blockPeakOutL) blockPeakOutL = l;
                        if (r > blockPeakOutR) blockPeakOutR = r;
                    }
                } else if (wavChannels == 6) {
                    for (uint64_t s = sampleCursor; s < endS; ++s) {
                        const float* p = &ojcDirectRes.pcm[s * 6];
                        float l = std::fabs((p[0] + 0.7071f * p[2] + 0.7071f * p[4]) * ojcNormGain);
                        float r = std::fabs((p[1] + 0.7071f * p[2] + 0.7071f * p[5]) * ojcNormGain);
                        if (l > blockPeakOutL) blockPeakOutL = l;
                        if (r > blockPeakOutR) blockPeakOutR = r;
                    }
                }
            } else {
                blockPeakOutL = blockPeakRaw[0];
                blockPeakOutR = blockPeakRaw[1];
            }

            ExportFrameSample fs{};
            for (int c = 0; c < 14; ++c) {
                float rawVal = (c < 12) ? blockPeakRaw[c] : ((c == 12) ? blockPeakOutL : blockPeakOutR);
                curMeter[c] = (rawVal > curMeter[c]) ? rawVal : (curMeter[c] * 0.82f);
                if (curMeter[c] >= peakHold[c]) {
                    peakHold[c] = curMeter[c];
                    peakAge[c]  = 0.0;
                } else {
                    peakAge[c] += dtFrame;
                    if (peakAge[c] > 0.85) peakHold[c] = std::max(curMeter[c], peakHold[c] * 0.90f);
                }
                fs.vals[c]     = curMeter[c];
                fs.peakHold[c] = peakHold[c];
            }

            uint64_t midSample = sampleCursor + (frameSamples / 2);
            fs.objOffset = static_cast<uint32_t>(outTimeline.objects.size());
            if (useJocObj) {
                AdmVisualObject objs[MAX_VISUAL_OBJECTS];
                int cnt = g_jocObjEngine.SampleVisualObjects(midSample, objs, MAX_VISUAL_OBJECTS);
                fs.objCount = static_cast<uint16_t>(cnt);
                fs.hasRoom  = (cnt > 0) ? 1 : 0;
                for (int k = 0; k < cnt; ++k) {
                    outTimeline.objects.push_back({ static_cast<int16_t>(objs[k].id), objs[k].x, objs[k].y, objs[k].z, objs[k].size, objs[k].level });
                }
            } else if (useJocOamd && !fastOamd.empty()) {
                OamdFrameSnapshot snap{};
                if (SampleLocalOamdTimeline(fastOamd, static_cast<int64_t>(midSample), snap)) {
                    int cnt = 0;
                    for (int id = 1; id < 16 && cnt < MAX_VISUAL_OBJECTS; ++id) {
                        if (snap.slots[id].valid) {
                            outTimeline.objects.push_back({
                                static_cast<int16_t>(id), snap.slots[id].x, snap.slots[id].y, snap.slots[id].z, 0.0f, -1.0f
                            });
                            cnt++;
                        }
                    }
                    fs.objCount = static_cast<uint16_t>(cnt);
                    fs.hasRoom  = (cnt > 0) ? 1 : 0;
                }
            }
            if (fs.hasRoom) outTimeline.hasAnyRoom = true;
            outTimeline.frames.push_back(fs);

            sampleCursor += frameSamples;
            frameIndex++;

            if ((frameIndex % 25) == 0 && loopTotalSamples > 0) {
                double pct = std::clamp(static_cast<double>(sampleCursor) / static_cast<double>(loopTotalSamples), 0.0, 1.0);
                wchar_t msg[128];
                std::swprintf(msg, 128,
                    isEs ? L"Sincronizando medidores y objetos 3D: %.0f%%..." : L"Syncing meters & 3D objects: %.0f%%...",
                    pct * 100.0);
                Report(0.65 + 0.34 * pct, msg);
            }
            if (hitEof && ojcTotalFrames == 0) break;
        }

        if (cancelFlag.load(std::memory_order_acquire)) {
            if (!tempWavPath.empty()) DeleteFileW(tempWavPath.c_str());
            return false;
        }
        if (outTimeline.frames.empty()) {
            outErr = isEs ? L"No se obtuvieron cuadros de audio para exportar." : L"No audio frames extracted to export.";
            if (!tempWavPath.empty()) DeleteFileW(tempWavPath.c_str());
            return false;
        }
        outTimeline.totalSamples = sampleCursor;
        Report(1.0, isEs ? L"Datos preparados." : L"Timeline ready.");
        return true;
    }

    // =========================================================================
    // RUTA B: ADM BWF, IAMF, WAV/FLAC, ORIGINAL COPY O BINAURAL INTERNO RAPIDO
    // =========================================================================
    struct PrecompChannelDsp {
        bool  isTop         = false;
        bool  runFront      = false;
        bool  runRear       = false;
        float delayL        = 0.0f;
        float delayR        = 0.0f;
        float torsoDelay    = 0.0f;
        float torsoGain     = 0.0f;
        float ildPanL       = 0.5f;
        float ildPanR       = 0.5f;
        float lowPanL       = 0.5f;
        float lowPanR       = 0.5f;
        float shCoeffL      = 1.0f;
        float shCoeffR      = 1.0f;
        float frontWeight   = 0.0f;
        float rearWeight    = 0.0f;
        float neutralWeight = 1.0f;
    } preDsp[MAX_LOGICAL_CHANNELS]{};

    const float maxITDSamples = 0.00069f * static_cast<float>(sr);
    const float lowSplitAlpha = std::clamp<float>(2.0f * PI * 340.0f / static_cast<float>(sr), 0.01f, 0.25f);
    for (int ch = 0; ch < MAX_LOGICAL_CHANNELS; ++ch) {
        if (ch == 3) continue;
        PrecompChannelDsp& pc = preDsp[ch];
        pc.isTop = IsCeilingChannel(ch);
        float spkDeg = GetSpeakerAngle(ch, layoutMode, effectiveProf);
        float relAngleRad = (spkDeg - targetYaw) * DEG2RAD;
        float sinTheta = std::sin(relAngleRad), cosTheta = std::cos(relAngleRad);
        float absSin = std::fabs(sinTheta);
        float elevScale = pc.isTop ? 0.643f : 1.0f;
        float woodworth = 0.5f * (absSin + std::asin(absSin)) * elevScale;

        pc.delayL     = (sinTheta > 0.0f) ? (woodworth * maxITDSamples) : 0.0f;
        pc.delayR     = (sinTheta < 0.0f) ? (woodworth * maxITDSamples) : 0.0f;
        pc.torsoDelay = (cosTheta >= 0.0f) ? (0.00025f * sr) : (0.00045f * sr);
        pc.torsoGain  = (cosTheta >= 0.0f ? 0.12f : -0.15f) * intensity;

        float ildDepth = pc.isTop ? (0.48f + 0.22f * intensity) : (0.64f + 0.30f * intensity);
        pc.ildPanL  = std::pow(std::clamp<float>(0.5f * (1.0f - sinTheta * ildDepth), 0.06f, 1.0f), 0.72f);
        pc.ildPanR  = std::pow(std::clamp<float>(0.5f * (1.0f + sinTheta * ildDepth), 0.06f, 1.0f), 0.72f);
        pc.lowPanL  = 0.5f * (1.0f - sinTheta * 0.22f * elevScale);
        pc.lowPanR  = 0.5f * (1.0f + sinTheta * 0.22f * elevScale);
        pc.shCoeffL = (sinTheta > 0.0f) ? (1.0f - sinTheta * 0.55f * intensity * elevScale) : 1.0f;
        pc.shCoeffR = (sinTheta < 0.0f) ? (1.0f + sinTheta * 0.55f * intensity * elevScale) : 1.0f;
        pc.frontWeight   = (!pc.isTop && cosTheta > 0.0f) ? (cosTheta * intensity) : 0.0f;
        pc.rearWeight    = (!pc.isTop && cosTheta < 0.0f) ? (-cosTheta * intensity) : 0.0f;
        pc.neutralWeight = 1.0f - pc.frontWeight - pc.rearWeight;
        pc.runFront      = (pc.frontWeight > 0.0005f);
        pc.runRear       = (pc.rearWeight > 0.0005f);
    }

    std::unique_ptr<ChannelDSP[]> offDsp;
    if (wavChannels == 2) {
        offDsp.reset(new ChannelDSP[MAX_LOGICAL_CHANNELS]());
        for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) offDsp[c].Reset(static_cast<float>(sr));
    }

    const bool hybridSplit = (useJocObj && useOpenJoc714Fallback);
    const bool simpleCopyMetersOnly = (wavChannels == 0);
    const double baseProgress = (useJocObj || useOpenJoc714Fallback) ? 0.65 : 0.06;
    const double spanProgress = 0.94 - baseProgress;

    constexpr size_t kMaxFloatRamFloats = 134217728ULL; // 512 MiB cap para normalizacion limpia sin tanh
    std::vector<float> ramOutPcm;
    if (wavChannels > 0 && estTotalSamples > 0) {
        size_t estFloats = static_cast<size_t>(estTotalSamples + 16384ULL) * wavChannels;
        if (estFloats <= kMaxFloatRamFloats) ramOutPcm.reserve(estFloats);
    }
    float   ramPeakAbs      = 0.0f;
    bool    streamFallback  = false;
    FILE*   streamWavFile   = nullptr;
    uint32_t streamDataBytes = 0;

    std::vector<float> rawBlock;
    std::vector<float> openJocBlock;
    std::vector<float> frameOutFloat;
    uint64_t sampleCursor = 0;
    uint64_t frameIndex   = 0;
    uint32_t emptyReads   = 0;

    auto SwitchToStreamingWav = [&]() -> bool {
        if (streamFallback) return (streamWavFile != nullptr);
        streamFallback = true;
        streamWavFile  = _wfopen(tempWavPath.c_str(), L"wb");
        if (!streamWavFile) return false;
        PatchWavHeaderFile(streamWavFile, sr, wavChannels, wavBits, 0);
        if (!ramOutPcm.empty()) {
            if (!WriteFloatSamplesToWavFile(streamWavFile, ramOutPcm.data(), ramOutPcm.size(),
                                            wavBits, 1.0f, true, streamDataBytes)) {
                return false;
            }
            std::vector<float>().swap(ramOutPcm);
        }
        return true;
    };

    while (!cancelFlag.load(std::memory_order_acquire)) {
        if (!WaitWhilePaused()) break;

        uint64_t nextEnd = static_cast<uint64_t>(std::llround((static_cast<double>(frameIndex + 1) * sr) / fps));
        uint32_t blockFrames = (nextEnd > sampleCursor) ? static_cast<uint32_t>(nextEnd - sampleCursor) : 1;
        rawBlock.assign(static_cast<size_t>(blockFrames) * MAX_LOGICAL_CHANNELS, 0.0f);

        bool hitEof = false;
        uint32_t got = 0;
        if (useAdm) {
            got = admLocal->ReadProjected12ChBlock(rawBlock.data(), blockFrames, hitEof);
        } else if (hybridSplit) {
            bool hitVisEof = false, hitAudEof = false, nbVis = false, nbAud = false;
            openJocBlock.assign(static_cast<size_t>(blockFrames) * MAX_LOGICAL_CHANNELS, 0.0f);
            uint32_t gotVis = g_jocObjEngine.ReadProjected12ChBlock(rawBlock.data(), blockFrames, hitVisEof, nbVis);
            uint32_t gotAud = g_joc714Engine.ReadFramesInterleaved(openJocBlock.data(), blockFrames, hitAudEof, nbAud);
            if ((nbVis || nbAud) && !hitVisEof && !hitAudEof) { Sleep(10); continue; }
            got = (gotAud > 0) ? gotAud : gotVis;
            hitEof = (gotAud == 0 && (hitAudEof || hitVisEof));
        } else if (useJocObj) {
            bool needsBuf = false;
            got = g_jocObjEngine.ReadProjected12ChBlock(rawBlock.data(), blockFrames, hitEof, needsBuf);
            if (needsBuf && !hitEof) { Sleep(10); continue; }
        } else if (useOpenJoc714Fallback) {
            bool needsBuf = false;
            got = g_joc714Engine.ReadFramesInterleaved(rawBlock.data(), blockFrames, hitEof, needsBuf);
        } else {
            uint32_t actualBus = busCh;
            got = decLocal->DecodeIntoScratchBlock(rawBlock.data(), blockFrames, hitEof, actualBus);
            busCh = std::clamp<uint32_t>(actualBus, 1, MAX_LOGICAL_CHANNELS);
        }

        if (got == 0) {
            if (hitEof || ++emptyReads > 8) break;
            continue;
        }
        emptyReads = 0;

        float blockPeakRaw[MAX_LOGICAL_CHANNELS] = { 0.0f };
        float blockPeakOutL = 0.0f, blockPeakOutR = 0.0f;
        if (wavChannels > 0) frameOutFloat.resize(static_cast<size_t>(got) * wavChannels);

        const int  maxLogical     = (busCh == 1) ? 3 : static_cast<int>(std::min<uint32_t>(busCh, MAX_LOGICAL_CHANNELS));
        const bool isStereoDirect = (!useAdm && !hybridSplit && !useJocObj && !useOpenJoc714Fallback && busCh <= 2);

        for (uint32_t i = 0; i < got; ++i) {
            float bedVis[MAX_LOGICAL_CHANNELS] = { 0.0f };
            if (busCh == 1) {
                bedVis[2] = rawBlock[i];
            } else {
                uint32_t lim = std::min<uint32_t>(busCh, MAX_LOGICAL_CHANNELS);
                const float* row = rawBlock.data() + static_cast<size_t>(i) * busCh;
                for (uint32_t ch = 0; ch < lim; ++ch) bedVis[ch] = row[ch];
            }
            if (nativeProf != effectiveProf) ApplyOutputDownmix12(bedVis, nativeProf, effectiveProf);

            float bedAud[MAX_LOGICAL_CHANNELS] = { 0.0f };
            if (hybridSplit) {
                const float* oRow = openJocBlock.data() + static_cast<size_t>(i) * MAX_LOGICAL_CHANNELS;
                for (int ch = 0; ch < MAX_LOGICAL_CHANNELS; ++ch) bedAud[ch] = oRow[ch];
                if (nativeProf != effectiveProf) ApplyOutputDownmix12(bedAud, nativeProf, effectiveProf);
            } else {
                for (int ch = 0; ch < MAX_LOGICAL_CHANNELS; ++ch) bedAud[ch] = bedVis[ch];
            }

            if (busCh == 1) {
                float a = std::fabs(bedVis[2]);
                if (a > blockPeakRaw[2]) blockPeakRaw[2] = a;
            } else {
                for (int ch = 0; ch < maxLogical; ++ch) {
                    float a = std::fabs(bedVis[ch]);
                    if (a > blockPeakRaw[ch]) blockPeakRaw[ch] = a;
                }
            }

            if (simpleCopyMetersOnly) {
                float estL = (busCh == 1) ? (bedAud[2] * 0.7071f)
                    : (bedAud[0] + 0.7071f * bedAud[2] + 0.7071f * (bedAud[4] + bedAud[6] + bedAud[8] + bedAud[10]));
                float estR = (busCh == 1) ? (bedAud[2] * 0.7071f)
                    : (bedAud[1] + 0.7071f * bedAud[2] + 0.7071f * (bedAud[5] + bedAud[7] + bedAud[9] + bedAud[11]));
                if (std::fabs(estL) > blockPeakOutL) blockPeakOutL = std::fabs(estL);
                if (std::fabs(estR) > blockPeakOutR) blockPeakOutR = std::fabs(estR);
                continue;
            }

            if (wavChannels == 2) {
                float outL = 0.0f, outR = 0.0f;
                if (isStereoDirect) {
                    if (busCh == 1) {
                        outL = outR = bedAud[2] * 0.70710678f;
                    } else {
                        outL = bedAud[0];
                        outR = bedAud[1];
                    }
                } else {
                    for (int ch = 0; ch < maxLogical; ++ch) {
                        float sample = bedAud[ch];
                        if (ch == 3) { outL += sample * 0.45f; outR += sample * 0.45f; continue; }
                        if (std::fabs(sample) < 1e-8f) {
                            // Avanzar cursor de linea de retardo aunque este en silencio
                            ChannelDSP& dsp = offDsp[ch];
                            dsp.delayLineL[dsp.writePos] = 0.0f;
                            dsp.delayLineR[dsp.writePos] = 0.0f;
                            dsp.writePos = (dsp.writePos + 1) & DELAY_MASK;
                            continue;
                        }

                        const PrecompChannelDsp& pc = preDsp[ch];
                        ChannelDSP& dsp = offDsp[ch];
                        dsp.delayLineL[dsp.writePos] = sample;
                        dsp.delayLineR[dsp.writePos] = sample;
                        float delL = ReadCubicFractionalDelay(dsp.delayLineL, dsp.writePos, pc.delayL);
                        float delR = ReadCubicFractionalDelay(dsp.delayLineR, dsp.writePos, pc.delayR);

                        if (!pc.isTop) {
                            float torsoEchoL = ReadCubicFractionalDelay(dsp.delayLineL, dsp.writePos, pc.delayL + pc.torsoDelay);
                            float torsoEchoR = ReadCubicFractionalDelay(dsp.delayLineR, dsp.writePos, pc.delayR + pc.torsoDelay);
                            delL += torsoEchoL * pc.torsoGain;
                            delR += torsoEchoR * pc.torsoGain;
                        }
                        dsp.writePos = (dsp.writePos + 1) & DELAY_MASK;

                        dsp.lowFreqSplitL += lowSplitAlpha * (delL - dsp.lowFreqSplitL);
                        dsp.lowFreqSplitR += lowSplitAlpha * (delR - dsp.lowFreqSplitR);
                        float highBandL = delL - dsp.lowFreqSplitL;
                        float highBandR = delR - dsp.lowFreqSplitR;

                        dsp.headShadowL += pc.shCoeffL * (highBandL - dsp.headShadowL);
                        dsp.headShadowR += pc.shCoeffR * (highBandR - dsp.headShadowR);

                        const float hiDirect = 1.0f - 0.50f * intensity;
                        const float hiShadow = 0.50f * intensity;
                        float earL = dsp.lowFreqSplitL * pc.lowPanL + (highBandL * hiDirect + dsp.headShadowL * hiShadow) * pc.ildPanL;
                        float earR = dsp.lowFreqSplitR * pc.lowPanR + (highBandR * hiDirect + dsp.headShadowR * hiShadow) * pc.ildPanR;

                        if (pc.isTop) {
                            float topL = dsp.elevZenithL.Process(dsp.elevNotchL.Process(earL));
                            float topR = dsp.elevZenithR.Process(dsp.elevNotchR.Process(earR));
                            outL += earL * (1.0f - intensity) + topL * intensity;
                            outR += earR * (1.0f - intensity) + topR * intensity;
                        } else {
                            float accL = earL * pc.neutralWeight;
                            float accR = earR * pc.neutralWeight;
                            if (pc.runFront) {
                                accL += dsp.frontNotchL.Process(dsp.frontConchaL.Process(earL)) * pc.frontWeight;
                                accR += dsp.frontNotchR.Process(dsp.frontConchaR.Process(earR)) * pc.frontWeight;
                            }
                            if (pc.runRear) {
                                accL += dsp.rearShelfL.Process(dsp.rearNotchL.Process(dsp.rearBlauertL.Process(earL))) * pc.rearWeight;
                                accR += dsp.rearShelfR.Process(dsp.rearNotchR.Process(dsp.rearBlauertR.Process(earR))) * pc.rearWeight;
                            }
                            outL += accL;
                            outR += accR;
                        }
                    }
                    // Ganancia de referencia fija sin tanh ni reverberacion artificial
                    outL *= 0.72f;
                    outR *= 0.72f;
                }
                (void)roomAmt;
                float aL = std::fabs(outL), aR = std::fabs(outR);
                if (aL > blockPeakOutL) blockPeakOutL = aL;
                if (aR > blockPeakOutR) blockPeakOutR = aR;
                if (aL > ramPeakAbs)    ramPeakAbs    = aL;
                if (aR > ramPeakAbs)    ramPeakAbs    = aR;
                frameOutFloat[i * 2 + 0] = outL;
                frameOutFloat[i * 2 + 1] = outR;
            } else if (wavChannels == 6) {
                float s51[6] = { 0.0f };
                Fold12ChToGeometric51(bedAud, nativeProf, busCh, s51);
                float estL = std::fabs(s51[0] + 0.7071f * s51[2] + 0.7071f * s51[4]);
                float estR = std::fabs(s51[1] + 0.7071f * s51[2] + 0.7071f * s51[5]);
                if (estL > blockPeakOutL) blockPeakOutL = estL;
                if (estR > blockPeakOutR) blockPeakOutR = estR;
                for (int c = 0; c < 6; ++c) {
                    float a = std::fabs(s51[c]);
                    if (a > ramPeakAbs) ramPeakAbs = a;
                    frameOutFloat[i * 6 + c] = s51[c];
                }
            }
        }

        if (wavChannels > 0 && !frameOutFloat.empty()) {
            if (streamFallback || (ramOutPcm.size() + frameOutFloat.size() > kMaxFloatRamFloats)) {
                if (!SwitchToStreamingWav() ||
                    !WriteFloatSamplesToWavFile(streamWavFile, frameOutFloat.data(), frameOutFloat.size(),
                                                wavBits, 1.0f, true, streamDataBytes)) {
                    if (streamWavFile) { fclose(streamWavFile); streamWavFile = nullptr; }
                    DeleteFileW(tempWavPath.c_str());
                    outErr = isEs ? L"No se pudo escribir el archivo temporal WAV." : L"Could not write temporary WAV audio file.";
                    return false;
                }
            } else {
                ramOutPcm.insert(ramOutPcm.end(), frameOutFloat.begin(), frameOutFloat.end());
            }
        }

        ExportFrameSample fs{};
        for (int c = 0; c < 14; ++c) {
            float rawVal = (c < 12) ? blockPeakRaw[c] : ((c == 12) ? blockPeakOutL : blockPeakOutR);
            curMeter[c] = (rawVal > curMeter[c]) ? rawVal : (curMeter[c] * 0.82f);
            if (curMeter[c] >= peakHold[c]) {
                peakHold[c] = curMeter[c];
                peakAge[c]  = 0.0;
            } else {
                peakAge[c] += dtFrame;
                if (peakAge[c] > 0.85) peakHold[c] = std::max(curMeter[c], peakHold[c] * 0.90f);
            }
            fs.vals[c]     = curMeter[c];
            fs.peakHold[c] = peakHold[c];
        }

        uint64_t midSample = sampleCursor + (got / 2);
        fs.objOffset = static_cast<uint32_t>(outTimeline.objects.size());
        if (useAdm) {
            AdmVisualObject objs[MAX_VISUAL_OBJECTS];
            int cnt = admLocal->SampleVisualObjects(midSample, objs, MAX_VISUAL_OBJECTS);
            fs.objCount = static_cast<uint16_t>(cnt);
            fs.hasRoom  = (admLocal->GetDynamicObjectCount() > 0) ? 1 : 0;
            for (int k = 0; k < cnt; ++k) {
                outTimeline.objects.push_back({ static_cast<int16_t>(objs[k].id), objs[k].x, objs[k].y, objs[k].z, objs[k].size, objs[k].level });
            }
        } else if (useJocObj) {
            AdmVisualObject objs[MAX_VISUAL_OBJECTS];
            int cnt = g_jocObjEngine.SampleVisualObjects(midSample, objs, MAX_VISUAL_OBJECTS);
            fs.objCount = static_cast<uint16_t>(cnt);
            fs.hasRoom  = (cnt > 0) ? 1 : 0;
            for (int k = 0; k < cnt; ++k) {
                outTimeline.objects.push_back({ static_cast<int16_t>(objs[k].id), objs[k].x, objs[k].y, objs[k].z, objs[k].size, objs[k].level });
            }
        } else if (useJocOamd && !fastOamd.empty()) {
            OamdFrameSnapshot snap{};
            if (SampleLocalOamdTimeline(fastOamd, static_cast<int64_t>(midSample), snap)) {
                int cnt = 0;
                for (int id = 1; id < 16 && cnt < MAX_VISUAL_OBJECTS; ++id) {
                    if (snap.slots[id].valid) {
                        outTimeline.objects.push_back({
                            static_cast<int16_t>(id), snap.slots[id].x, snap.slots[id].y, snap.slots[id].z, 0.0f, -1.0f
                        });
                        cnt++;
                    }
                }
                fs.objCount = static_cast<uint16_t>(cnt);
                fs.hasRoom  = (cnt > 0) ? 1 : 0;
            }
        }
        if (fs.hasRoom) outTimeline.hasAnyRoom = true;
        outTimeline.frames.push_back(fs);

        sampleCursor += got;
        frameIndex++;

        if ((frameIndex % 20) == 0 && estTotalSamples > 0) {
            double pct = std::clamp(static_cast<double>(sampleCursor) / static_cast<double>(estTotalSamples), 0.0, 1.0);
            wchar_t msg[128];
            std::swprintf(msg, 128,
                isEs ? L"Procesando audio y telemetr\u00EDa espacial: %.0f%%..." : L"Processing audio and spatial telemetry: %.0f%%...",
                pct * 100.0);
            Report(baseProgress + spanProgress * pct, msg);
        }
        if (hitEof) break;
    }

    if (streamWavFile) {
        PatchWavHeaderFile(streamWavFile, sr, wavChannels, wavBits, streamDataBytes);
        fclose(streamWavFile);
        streamWavFile = nullptr;
    }

    if (cancelFlag.load(std::memory_order_acquire)) {
        if (!tempWavPath.empty()) DeleteFileW(tempWavPath.c_str());
        return false;
    }
    if (outTimeline.frames.empty()) {
        outErr = isEs ? L"No se obtuvieron cuadros de audio para exportar." : L"No audio frames extracted to export.";
        if (!tempWavPath.empty()) DeleteFileW(tempWavPath.c_str());
        return false;
    }

    if (wavChannels > 0 && !streamFallback && !ramOutPcm.empty()) {
        Report(0.95, isEs ? L"Normalizando audio limpio a -0.5 dBFS (WAV 24 bits)..." : L"Normalizing clean audio to -0.5 dBFS (24-bit WAV)...");
        // No inflar estero nativo silencioso mas de +6 dB; multicanal/JOC hasta +12 dB
        const bool isNativeStereo = (!useAdm && !hybridSplit && !useJocObj && !useOpenJoc714Fallback && busCh <= 2);
        const float normGain = (ramPeakAbs > 1e-5f)
            ? (isNativeStereo ? ((ramPeakAbs > 0.94406f) ? (0.94406f / ramPeakAbs) : 1.0f)
                              : std::clamp(0.94406f / ramPeakAbs, 0.05f, 4.0f))
            : 1.0f;

        if (normGain != 1.0f) {
            for (auto& fs : outTimeline.frames) {
                fs.vals[12]     *= normGain;
                fs.vals[13]     *= normGain;
                fs.peakHold[12] *= normGain;
                fs.peakHold[13] *= normGain;
            }
        }

        FILE* wf = _wfopen(tempWavPath.c_str(), L"wb");
        if (!wf) {
            outErr = isEs ? L"No se pudo crear el archivo temporal de audio WAV." : L"Could not create temporary WAV audio file.";
            return false;
        }
        PatchWavHeaderFile(wf, sr, wavChannels, wavBits, 0);
        uint32_t dataBytes = 0;
        bool wrOk = WriteFloatSamplesToWavFile(
            wf, ramOutPcm.data(), ramOutPcm.size(),
            wavBits, normGain, false, dataBytes);
        PatchWavHeaderFile(wf, sr, wavChannels, wavBits, dataBytes);
        fclose(wf);
        if (!wrOk) {
            DeleteFileW(tempWavPath.c_str());
            outErr = isEs ? L"No se pudo escribir el archivo temporal de audio WAV." : L"Failed writing temporary WAV audio file.";
            return false;
        }
    }

    outTimeline.totalSamples = sampleCursor;
    Report(1.0, isEs ? L"Datos preparados." : L"Timeline ready.");
    return true;
}

static bool HasLowerExtension(const std::wstring& path, const wchar_t* extNoDot) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || !extNoDot) return false;
    std::wstring sub = path.substr(dot + 1);
    for (wchar_t& ch : sub) ch = static_cast<wchar_t>(towlower(ch));
    return (sub == extNoDot);
}

static void OnExportRunningChanged(HWND hMainWnd, bool running) {
    if (!hMainWnd || !IsWindow(hMainWnd)) return;
    if (running) {
        KillTimer(hMainWnd, 1);
        ShowWindow(hMainWnd, SW_HIDE);
    } else {
        ShowWindow(hMainWnd, SW_SHOW);
        SetTimer(hMainWnd, 1, 16, NULL);
        SetForegroundWindow(hMainWnd);
    }
}

void OpenExportVideoDialog(HWND hwnd) {
    bool isEs = (GetCurrentLang() == UiLang::ES);
    if (!g_fileLoaded.load(std::memory_order_acquire) ||
        g_currentPlaylistIndex < 0 ||
        g_currentPlaylistIndex >= static_cast<int>(g_playlist.size())) {
        MessageBoxW(
            hwnd,
            isEs ? L"Carga primero una pista en el reproductor antes de exportar el video."
                 : L"Load an audio track in the player first before exporting a video.",
            Tr(StrId::EXP_TITLE),
            MB_ICONINFORMATION);
        return;
    }

    const PlaylistItem& item = g_playlist[g_currentPlaylistIndex];
    std::wstring srcPath = item.isYouTubeUrl ? g_activeYtLocalFile : item.sourcePathOrUrl;
    if (srcPath.empty()) {
        MessageBoxW(
            hwnd,
            isEs ? L"La pista en curso a\u00FAn se est\u00E1 descargando o preparando."
                 : L"The current track is still downloading or initializing.",
            Tr(StrId::EXP_TITLE),
            MB_ICONINFORMATION);
        return;
    }

    bool wasPlaying     = g_isPlaying.load(std::memory_order_acquire);
    uint64_t savedFrame = g_currentFrame.load(std::memory_order_acquire);
    int savedJocMode    = g_jocMode.load(std::memory_order_acquire);
    bool wasJocObj      = g_jocObjEngine.IsActive();
    bool wasJoc714      = g_joc714Engine.IsActive();
    std::shared_ptr<Joc714TrackCache> prevJoc714Cache = item.joc714Cache;
    g_isPlaying.store(false, std::memory_order_release);
    Sleep(25);

    ExportHostContext host{};
    host.sourceFilePath = srcPath;
    host.trackTitle     = !g_currentTrackMeta.title.empty() ? g_currentTrackMeta.title : item.title;
    if (!g_currentTrackMeta.artist.empty() && !g_currentTrackMeta.album.empty()) {
        host.trackArtistAlbum = g_currentTrackMeta.artist + L" \u2014 " + g_currentTrackMeta.album;
    } else if (!g_currentTrackMeta.artist.empty()) {
        host.trackArtistAlbum = g_currentTrackMeta.artist;
    } else {
        host.trackArtistAlbum = g_currentTrackMeta.album;
    }

    const wchar_t* profName = GetProfileDisplayName(g_activeOutputProfile.load(std::memory_order_acquire));
    bool isJoc = (!g_admEngine.IsActive() &&
                  (g_jocObjEngine.IsActive() || g_joc714Engine.IsActive() ||
                   (g_decoder.hasEac3Codec && !g_decoder.isIamfMultiStream)));
    if (g_admEngine.IsActive()) {
        host.formatBadge = std::wstring(Tr(StrId::FMT_ADM_ATMOS)) + L" \u00B7 " + profName;
    } else if (isJoc) {
        host.formatBadge = std::wstring(Tr(StrId::FMT_JOC_ATMOS)) + L" \u00B7 " + profName;
    } else if (g_decoder.isIamfAmbisonics) {
        host.formatBadge = std::wstring(Tr(StrId::FMT_IAMF_AMBI)) + L" \u00B7 " + profName;
    } else if (g_decoder.isIamfMultiStream) {
        host.formatBadge = std::wstring(Tr(StrId::FMT_IAMF_CH)) + L" \u00B7 " + profName;
    } else {
        host.formatBadge = profName;
    }

    host.sampleRate       = (g_decoder.sampleRate > 0) ? g_decoder.sampleRate : 48000;
    host.activeProfile    = g_activeOutputProfile.load(std::memory_order_acquire);
    host.rawChannels      = g_loadedFileChannels.load(std::memory_order_acquire);
    host.layoutMode       = g_speakerLayoutMode.load(std::memory_order_acquire);
    host.headYawDeg       = g_targetYawDegrees.load(std::memory_order_acquire);
    g_d2dVisualizer.GetCameraState(host.camYawDeg, host.camPitchDeg, host.camZoom);
    host.showObjectIds    = g_showJocObjectIds.load(std::memory_order_acquire);
    host.bypassVirt       = g_bypassVirtualization.load(std::memory_order_acquire);
    host.useWinSpatial    = g_useWindowsSpatializer.load(std::memory_order_acquire);
    host.isAdmNative      = g_admEngine.IsActive();
    host.isEac3Joc        = isJoc;
    {
        std::wstring ojcTmp;
        host.hasOpenJoc   = g_joc714Engine.EnsureEngineReady(JOC_BACKEND_OPENJOC, ojcTmp);
    }
    host.hasLive3DObjects = (g_admEngine.IsActive() && g_admEngine.GetDynamicObjectCount() > 0) ||
                            (isJoc && g_hasLiveOamdObjects.load(std::memory_order_acquire));

    bool isIamf = g_decoder.isIamfMultiStream;
    host.canStreamCopyMp4 = !isIamf && !host.isAdmNative &&
        (HasLowerExtension(srcPath, L"m4a") || HasLowerExtension(srcPath, L"mp4") ||
         HasLowerExtension(srcPath, L"aac") || HasLowerExtension(srcPath, L"ec3") ||
         HasLowerExtension(srcPath, L"eac3") || HasLowerExtension(srcPath, L"ac3"));
    host.canStreamCopyMkv = !host.isAdmNative &&
        (host.canStreamCopyMp4 || HasLowerExtension(srcPath, L"mkv") || HasLowerExtension(srcPath, L"mka") ||
         HasLowerExtension(srcPath, L"flac") || HasLowerExtension(srcPath, L"wav") ||
         HasLowerExtension(srcPath, L"opus") || HasLowerExtension(srcPath, L"ogg"));

    for (int c = 0; c < MAX_LOGICAL_CHANNELS; ++c) {
        host.muteState[c] = g_channelMute[c].load(std::memory_order_acquire);
        host.soloState[c] = g_channelSolo[c].load(std::memory_order_acquire);
    }

    host.metadata        = g_currentTrackMeta;
    host.coverBytes      = g_currentTrackMeta.coverBytes;
    host.lyricsDoc       = g_lyricsDoc;
    host.lyricsOffsetSec = g_lyricsUserOffsetSec;
    host.visLabels       = BuildCurrentVisualizerLabels();
    host.extractTimelineFn        = &OfflineExtractTimelineAndAudio;
    host.onExportRunningChanged   = &OnExportRunningChanged;
    host.getSpeakerAngle          = &GetSpeakerAngle;
    host.isChannelActiveInProfile = &IsChannelActiveInProfile;
    host.getProfileDisplayName    = &GetProfileDisplayName;

    VideoExporter::ShowExportVideoDialog(hwnd, g_currentDpi, host);

    // Restaurar estado de reproduccion previo (incluyendo cache Cavern / OpenJOC original)
    if (savedJocMode == 3 && wasJocObj && item.jocObjCache) {
        g_jocObjEngine.AttachActiveCache(item.jocObjCache, savedFrame);
    } else if (!wasJocObj && g_jocObjEngine.IsActive()) {
        g_jocObjEngine.DetachActiveCache();
    }
    if (wasJoc714 && prevJoc714Cache) {
        g_joc714Engine.AttachActiveCache(prevJoc714Cache, savedFrame);
    } else if (!wasJoc714 && g_joc714Engine.IsActive()) {
        g_joc714Engine.DetachActiveCache();
    }
    RequestSeekFrame(savedFrame);
    if (wasPlaying) {
        g_isPlaying.store(true, std::memory_order_release);
    }
}

LRESULT CALLBACK ArtworkCanvasProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        g_artworkRenderer.Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rcClient{};
        GetClientRect(hwnd, &rcClient);
        if (!g_artworkRenderer.Render(hwnd, rcClient, static_cast<float>(g_currentDpi), Tr(StrId::ART_NO_COVER))) {
            HBRUSH bg = CreateSolidBrush(RGB(22, 25, 32));
            FillRect(hdc, &rcClient, bg);
            DeleteObject(bg);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(150, 165, 185));
            SelectObject(hdc, hFontRegular);
            DrawTextW(hdc, Tr(StrId::ART_NO_COVER), -1, &rcClient, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK LyricsCanvasProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        g_lyricsRenderer.Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && g_lyricsDoc.isSynced) {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        int cy = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        double tgtSec = g_lyricsRenderer.HitTestSyncedTime(cy, static_cast<float>(g_currentDpi));
        if (tgtSec >= 0.0 && g_fileLoaded.load(std::memory_order_acquire) && g_decoder.sampleRate > 0) {
            double adjSec = std::max<double>(0.0, tgtSec - g_lyricsDoc.lrcOffsetSec - g_lyricsUserOffsetSec);
            uint64_t tgtFrame = static_cast<uint64_t>(std::llround(adjSec * static_cast<double>(g_decoder.sampleRate)));
            RequestSeekFrame(tgtFrame);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = static_cast<int>(static_cast<short>(HIWORD(wParam)));
        g_lyricsRenderer.OnMouseWheel(delta);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rcClient{};
        GetClientRect(hwnd, &rcClient);
        double curSec = (g_fileLoaded.load(std::memory_order_acquire) && g_decoder.sampleRate > 0)
            ? (static_cast<double>(g_currentFrame.load(std::memory_order_acquire)) / static_cast<double>(g_decoder.sampleRate))
            : 0.0;
        if (!g_lyricsRenderer.Render(hwnd, rcClient, static_cast<float>(g_currentDpi),
                                     curSec, g_lyricsUserOffsetSec, Tr(StrId::LYR_EMPTY_HINT))) {
            HBRUSH bg = CreateSolidBrush(RGB(18, 21, 27));
            FillRect(hdc, &rcClient, bg);
            DeleteObject(bg);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void ShowRoom3DContextMenu(HWND hwndParent, int screenX, int screenY) {
    HMENU hPopup = CreatePopupMenu();
    if (!hPopup) return;
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_ISO,        Tr(StrId::CAM3D_ISO));
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_FRONT,      Tr(StrId::CAM3D_FRONT));
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_ELEVATED,   Tr(StrId::CAM3D_ELEVATED));
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_TOP,        Tr(StrId::CAM3D_TOP));
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_SIDE,       Tr(StrId::CAM3D_SIDE));
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_REAR,       Tr(StrId::CAM3D_REAR));
    AppendMenuW(hPopup, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hPopup, MF_STRING, IDM_CAM3D_RESET_ZOOM, Tr(StrId::CAM3D_RESET_ZOOM));
    AppendMenuW(hPopup, MF_SEPARATOR, 0, NULL);
    UINT objFlags = MF_STRING | (g_showJocObjectIds.load(std::memory_order_acquire) ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(hPopup, objFlags, IDM_VIEW_OBJECT_IDS,   Tr(StrId::MENU_VIEW_OBJ_IDS));
    TrackPopupMenu(hPopup, TPM_RIGHTBUTTON, screenX, screenY, 0, hwndParent, NULL);
    DestroyMenu(hPopup);
}

static bool HandleMeterControlClick(HWND hwnd, int mx, int my) {
    MeterHitResult hit = g_d2dVisualizer.HitTestMeterControl(mx, my);
    if (hit.kind == MeterControlKind::Solo && hit.channel >= 0 && hit.channel < MAX_LOGICAL_CHANNELS) {
        bool cur = g_channelSolo[hit.channel].load(std::memory_order_relaxed);
        g_channelSolo[hit.channel].store(!cur, std::memory_order_release);
        InvalidateRect(hwnd, NULL, FALSE);
        return true;
    }
    if (hit.kind == MeterControlKind::Mute && hit.channel >= 0 && hit.channel < MAX_LOGICAL_CHANNELS) {
        bool cur = g_channelMute[hit.channel].load(std::memory_order_relaxed);
        g_channelMute[hit.channel].store(!cur, std::memory_order_release);
        InvalidateRect(hwnd, NULL, FALSE);
        return true;
    }
    if (hit.kind == MeterControlKind::Reset) {
        ResetAllChannelsAndPeaks();
        InvalidateRect(hwnd, NULL, FALSE);
        return true;
    }
    return false;
}

LRESULT CALLBACK VisualizerCanvasProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    static bool s_draggingRoom  = false;
    static bool s_didDragRoom   = false;
    static bool s_trackingLeave = false;
    static int  s_dragStartX    = 0;
    static int  s_dragStartY    = 0;
    static int  s_dragLastX     = 0;
    static int  s_dragLastY     = 0;

    switch (uMsg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        g_d2dVisualizer.Resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (g_d2dVisualizer.HitTestRoom3D(pt.x, pt.y)) {
                SetCursor(LoadCursor(NULL, IDC_SIZEALL));
                return TRUE;
            }
            if (g_d2dVisualizer.HitTestMeterControl(pt.x, pt.y).kind != MeterControlKind::None) {
                SetCursor(LoadCursor(NULL, IDC_HAND));
                return TRUE;
            }
            if (g_hasLiveOamdObjects.load(std::memory_order_acquire)) {
                SetCursor(LoadCursor(NULL, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN: {
        int mx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        int my = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        if (HandleMeterControlClick(hwnd, mx, my)) {
            return 0;
        }
        if (g_d2dVisualizer.HitTestRoom3D(mx, my)) {
            s_draggingRoom = true;
            s_didDragRoom  = false;
            s_dragStartX = s_dragLastX = mx;
            s_dragStartY = s_dragLastY = my;
            SetCapture(hwnd);
            return 0;
        }
        if (g_hasLiveOamdObjects.load(std::memory_order_acquire)) {
            bool prev = g_showJocObjectIds.load(std::memory_order_relaxed);
            g_showJocObjectIds.store(!prev, std::memory_order_release);
            InvalidateRect(hwnd, NULL, FALSE);
            SyncMainMenuStates(GetParent(hwnd));
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        int mx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        int my = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        if (s_draggingRoom) {
            if (!s_didDragRoom && (std::abs(mx - s_dragStartX) >= 4 || std::abs(my - s_dragStartY) >= 4)) {
                s_didDragRoom = true;
            }
            if (s_didDragRoom) {
                float dYaw   = static_cast<float>(mx - s_dragLastX) * 0.45f;
                float dPitch = static_cast<float>(my - s_dragLastY) * 0.35f;
                g_d2dVisualizer.OrbitByDelta(dYaw, dPitch);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            s_dragLastX = mx;
            s_dragLastY = my;
            return 0;
        }
        if (!s_trackingLeave) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize    = sizeof(tme);
            tme.dwFlags   = TME_LEAVE;
            tme.hwndTrack = hwnd;
            if (TrackMouseEvent(&tme)) s_trackingLeave = true;
        }
        if (g_d2dVisualizer.SetHoveredMeterControl(g_d2dVisualizer.HitTestMeterControl(mx, my))) {
            InvalidateRect(hwnd, NULL, FALSE);
        }
        break;
    }
    case WM_MOUSELEAVE:
        s_trackingLeave = false;
        if (g_d2dVisualizer.SetHoveredMeterControl(MeterHitResult{})) {
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (s_draggingRoom) {
            bool wasDrag = s_didDragRoom;
            s_draggingRoom = false;
            s_didDragRoom  = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (!wasDrag && g_hasLiveOamdObjects.load(std::memory_order_acquire)) {
                bool prev = g_showJocObjectIds.load(std::memory_order_relaxed);
                g_showJocObjectIds.store(!prev, std::memory_order_release);
                InvalidateRect(hwnd, NULL, FALSE);
                SyncMainMenuStates(GetParent(hwnd));
            }
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        s_draggingRoom = false;
        s_didDragRoom  = false;
        return 0;
    case WM_LBUTTONDBLCLK: {
        int mx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        int my = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        if (HandleMeterControlClick(hwnd, mx, my)) {
            return 0;
        }
        if (g_d2dVisualizer.HitTestRoom3D(mx, my)) {
            g_d2dVisualizer.AnimateToCamera(-22.0f, 18.0f, 1.0f);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }
    case WM_RBUTTONUP: {
        int mx = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        int my = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        if (g_d2dVisualizer.HitTestRoom3D(mx, my)) {
            POINT pt{ mx, my };
            ClientToScreen(hwnd, &pt);
            ShowRoom3DContextMenu(GetParent(hwnd), pt.x, pt.y);
            return 0;
        }
        break;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{ static_cast<int>(static_cast<short>(LOWORD(lParam))),
                  static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        ScreenToClient(hwnd, &pt);
        if (g_d2dVisualizer.HitTestRoom3D(pt.x, pt.y)) {
            int delta = static_cast<int>(static_cast<short>(HIWORD(wParam)));
            g_d2dVisualizer.ZoomByWheel(delta);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rcClient;
        GetClientRect(hwnd, &rcClient);
        if (!RenderVisualizerDirect2D(hwnd, rcClient)) {
            DrawVisualizerAndMeters(hdc, rcClient);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

BOOL CALLBACK EnumChildFontProc(HWND hwndChild, LPARAM lParam) {
    SendMessageW(hwndChild, WM_SETFONT, (WPARAM)lParam, TRUE);
    return TRUE;
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_APP_YT_PROBE_DONE: {
        auto* text = reinterpret_cast<std::wstring*>(lParam);
        EnableWindow(hBtnYtProbe, TRUE);
        if (text) {
            g_showingYtProbeOutput.store(true, std::memory_order_release);
            SetWindowTextW(hEditMediaInfo, text->c_str());
            delete text;
        }
        return 0;
    }
    case WM_APP_YT_RESOLVE_LIST_DONE: {
        auto* res = reinterpret_cast<AsyncYtResolveResult*>(lParam);
        SetWindowTextW(hBtnYtAddPlay, Tr(StrId::BTN_YT_QUEUE_PLAY));
        EnableWindow(hBtnYtAddPlay, TRUE);
        SetYtLiveStatus(L"");
        if (res) {
            int firstAddedIndex = static_cast<int>(g_playlist.size());
            for (const auto& entry : res->entries) {
                if (!entry.videoId.empty()) {
                    CacheIndexUtils::RegisterYtTitle(entry.videoId, entry.title);
                }
                PlaylistItem item;
                item.title = entry.title;
                item.sourcePathOrUrl = entry.url;
                item.ytVideoId = entry.videoId;
                item.isYouTubeUrl = true;
                g_playlist.push_back(std::move(item));
            }
            RefreshPlaylistUI();
            RefreshCurrentMediaInfoUI();
            if (res->playIfIdle && !res->entries.empty() &&
                !g_fileLoaded.load(std::memory_order_acquire)) {
                g_currentPlaylistIndex = firstAddedIndex;
                PlayDirectSource(hwnd, firstAddedIndex, 0, true);
            }
            delete res;
        }
        return 0;
    }
    case WM_APP_YT_FETCH_DONE: {
        auto* res = reinterpret_cast<AsyncYouTubeDownloadResult*>(lParam);
        if (res) {
            if (res->targetPlaylistIndex >= 0 &&
                res->targetPlaylistIndex < static_cast<int>(g_playlist.size())) {
                PlaylistItem& target = g_playlist[res->targetPlaylistIndex];
                target.ytVideoId = res->videoId;
                YtFormatRegistry::Record record = YtFormatRegistry::Load(target.ytVideoId);
                if (record.valid) {
                    if (record.knownNo773) target.ytKnownNo773 = true;
                    if (record.knownNo328) target.ytKnownNo328 = true;
                }
                bool downloaded773 = YtDiskCacheUtils::FormatIdMatches(
                    res->downloadedFormatId, L"773");
                if (res->requestedCodecPref == 0 && res->success && !downloaded773) {
                    YtFormatRegistry::MarkMissingFormat(target.ytVideoId, 1);
                    record = YtFormatRegistry::Load(target.ytVideoId);
                    target.ytKnownNo773 = !record.valid || !record.hasFullList || record.knownNo773;
                }
                if (!res->success && !res->wasCancelled &&
                    res->targetPlaylistIndex == g_currentPlaylistIndex) {
                    SetYtLiveStatus(res->errorSummary.empty()
                        ? std::wstring(Tr(StrId::YT_ERR_DOWNLOAD))
                        : res->errorSummary);
                    RefreshCurrentMediaInfoUI();
                }
                RefreshPlaylistUI();

                if (res->success && res->startPlaybackOnReady && !g_ytCodecRestartPending &&
                    res->targetPlaylistIndex == g_currentPlaylistIndex) {
                    PlayDirectSource(hwnd, res->targetPlaylistIndex, res->resumeFrame, true);
                }
            }
            delete res;

            if (g_ytCodecRestartPending && !g_isFetchingYouTube.load(std::memory_order_acquire)) {
                int restartIndex = g_ytCodecRestartIndex;
                uint64_t restartFrame = g_ytCodecRestartFrame;
                bool restartPlaying = g_ytCodecRestartPlaying;
                g_ytCodecRestartPending = false;
                g_ytCodecRestartIndex = -1;
                if (restartIndex >= 0 && restartIndex < static_cast<int>(g_playlist.size()) &&
                    restartIndex == g_currentPlaylistIndex) {
                    PlayDirectSource(hwnd, restartIndex, restartFrame, restartPlaying);
                }
            }
        }
        return 0;
    }
    case WM_APP_JOC_PRELOAD_READY: {
        auto* res = reinterpret_cast<AsyncJocPreloadResult*>(lParam);
        if (res) {
            if (res->cache && g_jocMode.load() > 0 && res->cache->backend == GetSelectedJocBackend() &&
                res->targetPlaylistIndex >= 0 &&
                res->targetPlaylistIndex < static_cast<int>(g_playlist.size()) &&
                g_playlist[res->targetPlaylistIndex].sourcePathOrUrl == res->sourcePath) {
                auto& item = g_playlist[res->targetPlaylistIndex];
                if (!item.joc714Cache) {
                    item.joc714Cache = res->cache;
                    item.jocLastUsedSeq = g_jocLruClock.fetch_add(1, std::memory_order_relaxed);
                    EnforceJoc714CacheBudget(g_currentPlaylistIndex, res->targetPlaylistIndex);
                    if (res->targetPlaylistIndex != g_currentPlaylistIndex) {
                        g_joc714Engine.SetPreloadCache(item.joc714Cache);
                    }
                    RefreshPlaylistUI();
                }
            }
            delete res;
        }
        return 0;
    }
    case WM_ERASEBKGND: {
        // Borrar fondo limpio (sin rastros en BS_GROUPBOX) excluyendo lienzos Direct2D para cero parpadeo
        HDC hdc = reinterpret_cast<HDC>(wParam);
        auto ExcludeChildCanvas = [&](HWND hCanvas) {
            if (hCanvas && IsWindowVisible(hCanvas)) {
                RECT rcC{};
                GetWindowRect(hCanvas, &rcC);
                MapWindowPoints(HWND_DESKTOP, hwnd, reinterpret_cast<POINT*>(&rcC), 2);
                ExcludeClipRect(hdc, rcC.left, rcC.top, rcC.right, rcC.bottom);
            }
        };
        ExcludeChildCanvas(hCanvasVisualizer);
        ExcludeChildCanvas(hCanvasArtwork);
        ExcludeChildCanvas(hCanvasLyrics);
        RECT rcCl{};
        GetClientRect(hwnd, &rcCl);
        FillRect(hdc, &rcCl, reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1));
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HWND hCtrl = reinterpret_cast<HWND>(lParam);
        if (IsTabPageControl(hCtrl)) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkColor(hdc, GetSysColor(COLOR_WINDOW));
            SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        break;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{ static_cast<int>(static_cast<short>(LOWORD(lParam))),
                  static_cast<int>(static_cast<short>(HIWORD(lParam))) };
        if (g_panelVis.controlDeck && g_activeTab == TAB_LYRICS && hCanvasLyrics && IsWindowVisible(hCanvasLyrics)) {
            RECT rcLyr{};
            GetWindowRect(hCanvasLyrics, &rcLyr);
            if (PtInRect(&rcLyr, pt)) {
                int delta = static_cast<int>(static_cast<short>(HIWORD(wParam)));
                g_lyricsRenderer.OnMouseWheel(delta);
                InvalidateRect(hCanvasLyrics, NULL, FALSE);
                return 0;
            }
        }
        if (hCanvasVisualizer && IsWindowVisible(hCanvasVisualizer)) {
            RECT rcVis{};
            GetWindowRect(hCanvasVisualizer, &rcVis);
            if (PtInRect(&rcVis, pt)) {
                POINT ptVis = pt;
                ScreenToClient(hCanvasVisualizer, &ptVis);
                if (g_d2dVisualizer.HitTestRoom3D(ptVis.x, ptVis.y)) {
                    int delta = static_cast<int>(static_cast<short>(HIWORD(wParam)));
                    g_d2dVisualizer.ZoomByWheel(delta);
                    InvalidateRect(hCanvasVisualizer, NULL, FALSE);
                    return 0;
                }
            }
        }
        break;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT rcMin{ 0, 0, DpiScale(780), ComputeMinClientHeightPx() };
        DWORD style   = hwnd ? static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)) : WS_OVERLAPPEDWINDOW;
        DWORD exStyle = hwnd ? static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)) : 0;
        BOOL hasMenu  = (hwnd && GetMenu(hwnd) != NULL) ? TRUE : FALSE;
        AdjustWindowRectEx(&rcMin, style, hasMenu, exStyle);
        mmi->ptMinTrackSize.x = rcMin.right - rcMin.left;
        mmi->ptMinTrackSize.y = rcMin.bottom - rcMin.top;
        return 0;
    }
    case 0x02E0: { // WM_DPICHANGED
        UINT newDpi = HIWORD(wParam);
        if (newDpi >= 72 && newDpi <= 384) {
            RecreateUiFonts(hwnd, newDpi);
            const RECT* prc = reinterpret_cast<const RECT*>(lParam);
            if (prc) {
                SetWindowPos(hwnd, NULL, prc->left, prc->top,
                             prc->right - prc->left, prc->bottom - prc->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RECT rcCl; GetClientRect(hwnd, &rcCl);
            RelayoutWindow(hwnd, rcCl.right - rcCl.left, rcCl.bottom - rcCl.top);
        }
        return 0;
    }
    case WM_DROPFILES: {
        HandleDroppedFiles(hwnd, reinterpret_cast<HDROP>(wParam));
        return 0;
    }
    case WM_CREATE: {
        SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
        SetEnvironmentVariableW(L"PYTHONIOENCODING", L"utf-8");
        SetEnvironmentVariableW(L"PYTHONUNBUFFERED", L"1");
        INITCOMMONCONTROLSEX icc{};
        icc.dwSize = sizeof(icc);
        icc.dwICC  = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_WIN95_CLASSES;
        InitCommonControlsEx(&icc);
        DragAcceptFiles(hwnd, TRUE);
        avformat_network_init();
        g_decoder.InitLock();

        g_currentDpi = QueryWindowDpi(hwnd);
        g_appConfig = ConfigIni::Load();
        SetCurrentLang(g_appConfig.language);
        g_showTechnicalInfo = g_appConfig.showTechnicalInfo;

        SpatialAudioCaps spCaps = ProbeWindowsSpatialAudioCaps();
        g_spatialCapsAvailable.store(spCaps.available, std::memory_order_release);
        g_spatialNativeSampleRate.store(spCaps.nativeSampleRate, std::memory_order_release);

        hBtnAddFiles  = CreateWindowW(L"BUTTON", Tr(StrId::BTN_ADD_FILES),  WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_ADD_FILES, NULL, NULL);
        hBtnPrevTrack = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PREV_TRACK), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PREV_TRACK, NULL, NULL);
        hBtnRew5s     = CreateWindowW(L"BUTTON", Tr(StrId::BTN_REW_5S),     WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_REW_5S, NULL, NULL);
        hBtnPlay      = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PLAY_PAUSE), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PLAY, NULL, NULL);
        hBtnFwd5s     = CreateWindowW(L"BUTTON", Tr(StrId::BTN_FWD_5S),     WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_FWD_5S, NULL, NULL);
        hBtnNextTrack = CreateWindowW(L"BUTTON", Tr(StrId::BTN_NEXT_TRACK), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_NEXT_TRACK, NULL, NULL);
        hBtnShuffle   = CreateWindowW(L"BUTTON", Tr(StrId::BTN_SHUFFLE_OFF),WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_SHUFFLE, NULL, NULL);
        hBtnRepeat    = CreateWindowW(L"BUTTON", Tr(StrId::BTN_REPEAT_ALL), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_REPEAT, NULL, NULL);
        hBtnLayout    = CreateWindowW(L"BUTTON", Tr(StrId::BTN_LAYOUT_TRAP),WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_LAYOUT, NULL, NULL);
        hLabelTime    = CreateWindowW(L"STATIC", L"00:00.0 / 00:00.0",      WS_VISIBLE | WS_CHILD, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);

        hLblYtUrl      = CreateWindowW(L"STATIC", Tr(StrId::LBL_YT_URL), WS_VISIBLE | WS_CHILD, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hEditYtUrl     = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"https://www.youtube.com/watch?v=", WS_VISIBLE | WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_EDIT_YT_URL, NULL, NULL);
        hComboYtCodec  = CreateWindowW(L"COMBOBOX", L"", WS_VISIBLE | WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_COMBO_YT_CODEC, NULL, NULL);
        hBtnYtProbe    = CreateWindowW(L"BUTTON", Tr(StrId::BTN_YT_PROBE),      WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_YT_PROBE, NULL, NULL);
        hBtnYtAddPlay  = CreateWindowW(L"BUTTON", Tr(StrId::BTN_YT_QUEUE_PLAY), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_YT_ADD_PLAY, NULL, NULL);

        hLblSeek    = CreateWindowW(L"STATIC", Tr(StrId::LBL_SEEK), WS_VISIBLE | WS_CHILD, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hSliderSeek = CreateWindowW(TRACKBAR_CLASSW, L"", WS_VISIBLE | WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_SLIDER_SEEK, NULL, NULL);
        SendMessageW(hSliderSeek, TBM_SETRANGE, TRUE, MAKELONG(0, 1000));

        hGrpMediaInfo  = CreateWindowW(L"BUTTON", Tr(StrId::GRP_NOW_PLAYING), WS_VISIBLE | WS_CHILD | BS_GROUPBOX, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hCanvasArtwork = CreateWindowW(L"Monitor360ArtworkCanvas", L"", WS_VISIBLE | WS_CHILD, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hEditMediaInfo = CreateWindowW(L"EDIT", Tr(StrId::WELCOME_MSG),
            WS_VISIBLE | WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_EDIT_MEDIA_INFO, NULL, NULL);
        SendMessageW(hEditMediaInfo, EM_SETLIMITTEXT, 65536, 0);

        // TabControl creado antes que las paginas para mantener el orden Z limpio
        hTabMain = CreateWindowW(WC_TABCONTROLW, L"",
            WS_VISIBLE | WS_CHILD | WS_CLIPSIBLINGS | TCS_TABS | TCS_FOCUSNEVER,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_TAB_MAIN, NULL, NULL);
        {
            static constexpr StrId kInitTabIds[TAB_COUNT] = {
                StrId::TAB_PLAYLIST, StrId::TAB_LYRICS, StrId::TAB_HEAD360, StrId::TAB_AUDIO_DSP
            };
            for (int t = 0; t < TAB_COUNT; ++t) {
                TCITEMW tie{};
                tie.mask    = TCIF_TEXT;
                tie.pszText = const_cast<LPWSTR>(Tr(kInitTabIds[t]));
                SendMessageW(hTabMain, TCM_INSERTITEMW, static_cast<WPARAM>(t), reinterpret_cast<LPARAM>(&tie));
            }
        }

        hGrpPlaylist  = NULL;
        hListPlaylist = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_VISIBLE | WS_CHILD | LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LIST_PLAYLIST, NULL, NULL);

        hBtnPlAdd   = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PL_ADD),   WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PL_ADD, NULL, NULL);
        hBtnPlDel   = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PL_DEL),   WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PL_DEL, NULL, NULL);
        hBtnPlUp    = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PL_UP),    WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PL_UP, NULL, NULL);
        hBtnPlDown  = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PL_DOWN),  WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PL_DOWN, NULL, NULL);
        hBtnPlClear = CreateWindowW(L"BUTTON", Tr(StrId::BTN_PL_CLEAR), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PL_CLEAR, NULL, NULL);

        // Pestana 1: Letras
        hLblLyricsStatus = CreateWindowW(L"STATIC", Tr(StrId::LYR_SRC_NONE), WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LBL_LYRICS_STATUS, NULL, NULL);
        hBtnLyrOffDec    = CreateWindowW(L"BUTTON", L"-0.5s", WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_LYR_OFF_DEC, NULL, NULL);
        hBtnLyrOffRst    = CreateWindowW(L"BUTTON", L"0s",    WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_LYR_OFF_RST, NULL, NULL);
        hBtnLyrOffInc    = CreateWindowW(L"BUTTON", L"+0.5s", WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_LYR_OFF_INC, NULL, NULL);
        hBtnLyricsLoad   = CreateWindowW(L"BUTTON", Tr(StrId::LYR_BTN_LOAD), WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_LYRICS_LOAD, NULL, NULL);
        hCanvasLyrics    = CreateWindowW(L"Monitor360LyricsCanvas", L"", WS_CHILD, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);

        // Pestana 2: Giro de cabeza 360
        hGrpRot     = NULL;
        hLabelAngle = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hSliderYaw  = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | TBS_AUTOTICKS | TBS_HORZ, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_SLIDER_YAW, NULL, NULL);
        SendMessageW(hSliderYaw, TBM_SETRANGE, TRUE, MAKELONG(0, 360));
        SendMessageW(hSliderYaw, TBM_SETPOS, TRUE, 180);
        SendMessageW(hSliderYaw, TBM_SETTICFREQ, 30, 0);

        for (int b = 0; b < 5; ++b) {
            hBtnRotPreset[b] = CreateWindowW(L"BUTTON", L"", WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)(IDC_BTN_ROT_PRESET_BASE + b), NULL, NULL);
        }
        hBtnPlusAngles = CreateWindowW(L"BUTTON", Tr(StrId::BTN_MORE_ANGLES), WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PLUS_ANGLES, NULL, NULL);
        hLblHeadHint   = CreateWindowW(L"STATIC", Tr(StrId::HEAD360_HINT), WS_CHILD, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LBL_HEAD_HINT, NULL, NULL);

        // Pestana 3: Parametros de Audio y DSP
        hGrpParams        = NULL;
        hChkWinSpatial    = CreateWindowW(L"BUTTON", Tr(StrId::CHK_WIN_SPATIAL), WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_CHK_WIN_SPATIAL, NULL, NULL);
        hLblIamfProf      = CreateWindowW(L"STATIC", Tr(StrId::LBL_IAMF_PROF),   WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hComboIamfProfile = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_COMBO_IAMF_PROFILE, NULL, NULL);
        hBtnOpenMmsys     = NULL; // Absorbido en la barra de menu (Audio -> Abrir Panel de Sonido)

        hChkBypass   = CreateWindowW(L"BUTTON", Tr(StrId::CHK_BYPASS),      WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_CHK_BYPASS, NULL, NULL);
        hChkDrcScale = CreateWindowW(L"BUTTON", Tr(StrId::CHK_DRC_DISABLE), WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_CHK_DRC_SCALE, NULL, NULL);

        hLabelReverb  = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hSliderReverb = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_SLIDER_REVERB, NULL, NULL);
        SendMessageW(hSliderReverb, TBM_SETRANGE, TRUE, MAKELONG(0, 100));

        hLabelDepth  = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hSliderDepth = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_SLIDER_DEPTH, NULL, NULL);
        SendMessageW(hSliderDepth, TBM_SETRANGE, TRUE, MAKELONG(0, 100));

        hLabelGain  = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hSliderGain = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_SLIDER_GAIN, NULL, NULL);
        SendMessageW(hSliderGain, TBM_SETRANGE, TRUE, MAKELONG(10, 150));

        hChkLfeFilter = CreateWindowW(L"BUTTON", Tr(StrId::CHK_LFE_FILTER), WS_CHILD | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_CHK_LFE_FILTER, NULL, NULL);
        hLblJocMode     = CreateWindowW(L"STATIC", Tr(StrId::LBL_JOC_ENGINE), WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LBL_JOC_MODE, NULL, NULL);
        hComboJocMode = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
                              0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_COMBO_JOC_MODE, NULL, NULL);

        hLabelLfeHz  = CreateWindowW(L"STATIC", L"", WS_CHILD | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hSliderLfeHz = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD | TBS_HORZ | TBS_AUTOTICKS, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_SLIDER_LFE_HZ, NULL, NULL);
        SendMessageW(hSliderLfeHz, TBM_SETRANGE, TRUE, MAKELONG(60, 160));
        SendMessageW(hSliderLfeHz, TBM_SETTICFREQ, 20, 0);

        hGrpVisualizer    = CreateWindowW(L"BUTTON", Tr(StrId::GRP_VISUALIZER), WS_VISIBLE | WS_CHILD | BS_GROUPBOX, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);
        hCanvasVisualizer = CreateWindowW(L"Monitor360VisualizerCanvas", L"", WS_VISIBLE | WS_CHILD, 0, 0, 0, 0, hwnd, NULL, NULL, NULL);

        RecreateUiFonts(hwnd, g_currentDpi);
        ApplyConfigToStateAndControls(hwnd, g_appConfig);

        RECT rcClient; GetClientRect(hwnd, &rcClient);
        RelayoutWindow(hwnd, rcClient.right - rcClient.left, rcClient.bottom - rcClient.top);
        SetTimer(hwnd, 1, 16, NULL);
        break;
    }
    case WM_SIZE: {
        if (wParam != SIZE_MINIMIZED) {
            RelayoutWindow(hwnd, LOWORD(lParam), HIWORD(lParam));
        }
        break;
    }
    case WM_TIMER: {
        if (wParam == 1) {
            static int s_ytPreloadTick = 0;
            if (++s_ytPreloadTick >= 20) {
                s_ytPreloadTick = 0;
                bool fetchingYouTube = g_isFetchingYouTube.load(std::memory_order_acquire);
                bool resolvingYouTube = g_isResolvingYtPlaylist.load(std::memory_order_acquire);
                if (fetchingYouTube || resolvingYouTube) {
                    RefreshCurrentMediaInfoUI();
                    RefreshPlaylistUI();
                }
                if (!fetchingYouTube && !resolvingYouTube &&
                    g_currentPlaylistIndex >= 0 &&
                    g_currentPlaylistIndex < static_cast<int>(g_playlist.size()) &&
                    g_playlist.size() > 1) {
                    int nextIndex = (g_currentPlaylistIndex + 1) % static_cast<int>(g_playlist.size());
                    PlaylistItem& nextItem = g_playlist[nextIndex];
                    int codecPref = std::clamp(
                        g_ytCodecPreference.load(std::memory_order_acquire), 0, 3);
                    if (nextItem.isYouTubeUrl && !nextItem.ytPreloadAttempted[codecPref]) {
                        std::wstring videoId = nextItem.ytVideoId.empty()
                            ? YtDiskCacheUtils::ExtractVideoIdFromUrl(nextItem.sourcePathOrUrl)
                            : nextItem.ytVideoId;
                        std::wstring cachedFormatId;
                        std::wstring cachedPath = YtDiskCacheUtils::FindCachedFile(
                            videoId, codecPref, g_disableDolbyDrc.load(), cachedFormatId);
                        if (cachedPath.empty() &&
                            !g_isFetchingYouTube.exchange(true, std::memory_order_acq_rel)) {
                            g_cancelActiveYtDownload.store(false, std::memory_order_release);
                            nextItem.ytVideoId = videoId;
                            nextItem.ytPreloadAttempted[codecPref] = true;
                            std::thread(DownloadYouTubeTrackWorker, hwnd, nextIndex,
                                nextItem.sourcePathOrUrl, videoId, codecPref,
                                g_disableDolbyDrc.load(),
                                0ULL, false).detach();
                        }
                    }
                }
            }

            static int s_jocUiTick = 0;
            if (g_joc714Engine.IsActive() || g_jocObjEngine.IsActive()) {
                if (++s_jocUiTick >= 20) {
                    s_jocUiTick = 0;
                    InvalidateRect(hSliderSeek, NULL, FALSE);
                    RefreshCurrentMediaInfoUI();
                    RefreshPlaylistUI();
                    if (g_jocMode.load() > 0 && g_joc714Engine.IsActiveFullyDecoded() &&
                        !g_joc714Engine.IsPreloading() && !g_isPreparingJocPreload.load() &&
                        g_playlist.size() > 1 && g_currentPlaylistIndex >= 0) {
                        int nextIdx = (g_currentPlaylistIndex + 1) % static_cast<int>(g_playlist.size());
                        PlaylistItem& nextItem = g_playlist[nextIdx];
                        JocBackendType reqBackend = GetSelectedJocBackend();
                        if (!nextItem.isYouTubeUrl) {
                            if (nextItem.joc714Cache && nextItem.joc714Cache->backend != reqBackend) {
                                nextItem.joc714Cache.reset();
                                nextItem.jocPreloadAttempted = false;
                            }
                            if (nextItem.joc714Cache && !nextItem.joc714Cache->IsPreloadReady()) {
                                g_joc714Engine.SetPreloadCache(nextItem.joc714Cache);
                            } else if (!nextItem.joc714Cache && !nextItem.jocPreloadAttempted) {
                                nextItem.jocPreloadAttempted = true;
                                if (!g_isPreparingJocPreload.exchange(true, std::memory_order_acq_rel)) {
                                    std::thread(PrepareNextTrackJocPreloadWorker, hwnd, nextIdx,
                                                nextItem.sourcePathOrUrl, g_decoder.sampleRate, reqBackend).detach();
                                }
                            }
                        }
                    }
                }
            }
            if (g_wasapiDeviceInvalidated.exchange(false, std::memory_order_acq_rel) && g_fileLoaded.load()) {
                StartWasapiEngine(g_decoder.sampleRate);
            }

            if (g_trackFinishedTrigger.exchange(false)) {
                HandleTrackFinished(hwnd);
            }

            if (g_autoOrbit360 && !g_bypassVirtualization.load()) {
                float cur = g_targetYawDegrees.load() + 0.65f;
                if (cur > 180.0f) cur -= 360.0f;
                g_targetYawDegrees.store(cur);
                SendMessageW(hSliderYaw, TBM_SETPOS, TRUE, static_cast<int>(std::round(cur)) + 180);
                UpdateAngleLabel(cur);
            } else if (g_isAnimatingYaw) {
                float cur = g_targetYawDegrees.load();
                float diff = g_animGoalYawDegrees - cur;
                while (diff > 180.0f)  diff -= 360.0f;
                while (diff < -180.0f) diff += 360.0f;

                if (std::fabs(diff) < 0.6f) {
                    cur = g_animGoalYawDegrees;
                    g_isAnimatingYaw = false;
                } else {
                    cur += diff * (g_transitionSpeedFactor * 0.55f);
                    if (cur > 180.0f)  cur -= 360.0f;
                    if (cur < -180.0f) cur += 360.0f;
                }
                g_targetYawDegrees.store(cur);
                SendMessageW(hSliderYaw, TBM_SETPOS, TRUE, static_cast<int>(std::round(cur)) + 180);
                UpdateAngleLabel(cur);
            }

            if (!IsIconic(hwnd)) {
                if (g_fileLoaded.load() && !g_userDraggingSeek) {
                    uint64_t cur = g_currentFrame.load();
                    uint64_t tot = g_totalFrames.load();
                    uint32_t sr  = g_decoder.sampleRate;
                    if (tot > 0 && sr > 0) {
                        int sliderPos = static_cast<int>(std::min<uint64_t>(1000ULL, (cur * 1000ULL) / tot));
                        SendMessageW(hSliderSeek, TBM_SETPOS, TRUE, sliderPos);

                        double curSec = static_cast<double>(cur) / sr;
                        double totSec = static_cast<double>(tot) / sr;
                        int cMin = static_cast<int>(curSec) / 60;
                        int tMin = static_cast<int>(totSec) / 60;

                        static wchar_t s_lastTimeBuf[128] = L"";
                        wchar_t timeBuf[128];
                        std::swprintf(timeBuf, 128, L"%02d:%04.1f / %02d:%04.1f",
                            cMin, curSec - (cMin * 60), tMin, totSec - (tMin * 60));
                        if (std::wcscmp(timeBuf, s_lastTimeBuf) != 0) {
                            std::wcscpy(s_lastTimeBuf, timeBuf);
                            SetWindowTextW(hLabelTime, timeBuf);
                        }
                    }
                }
                if (g_panelVis.controlDeck && g_activeTab == TAB_LYRICS && hCanvasLyrics && IsWindowVisible(hCanvasLyrics)) {
                    double curSecLyr = (g_fileLoaded.load(std::memory_order_acquire) && g_decoder.sampleRate > 0)
                        ? (static_cast<double>(g_currentFrame.load(std::memory_order_acquire)) / static_cast<double>(g_decoder.sampleRate))
                        : 0.0;
                    if (g_lyricsRenderer.NeedsRepaint(curSecLyr, g_lyricsUserOffsetSec, g_isPlaying.load(std::memory_order_relaxed))) {
                        InvalidateRect(hCanvasLyrics, NULL, FALSE);
                    }
                }
                if (hCanvasVisualizer) {
                    InvalidateRect(hCanvasVisualizer, NULL, FALSE);
                }
            }
        }
        break;
    }
    case WM_HSCROLL: {
        HWND hCtrl = (HWND)lParam;
        int code = LOWORD(wParam);

        if (hCtrl == hSliderSeek && g_fileLoaded.load()) {
            if (code == TB_THUMBTRACK) {
                g_userDraggingSeek = true;
            } else if (code != TB_ENDTRACK || g_userDraggingSeek) {
                int pos = (int)SendMessageW(hSliderSeek, TBM_GETPOS, 0, 0);
                uint64_t targetFrame = (g_totalFrames.load() * static_cast<uint64_t>(pos)) / 1000ULL;
                RequestSeekFrame(targetFrame);
                g_userDraggingSeek = false;
            }
        }
        else if (hCtrl == hSliderYaw) {
            g_autoOrbit360 = false;
            g_isAnimatingYaw = false;
            int pos = (int)SendMessageW(hSliderYaw, TBM_GETPOS, 0, 0);
            float angle = static_cast<float>(pos - 180);
            g_targetYawDegrees.store(angle);
            UpdateAngleLabel(angle);
        }
        else if (hCtrl == hSliderReverb) {
            int val = (int)SendMessageW(hSliderReverb, TBM_GETPOS, 0, 0);
            g_roomReverbAmount.store(val / 100.0f);
            wchar_t buf[128]; std::swprintf(buf, 128, Tr(StrId::LBL_REVERB_FMT), val);
            SetWindowTextW(hLabelReverb, buf);
        }
        else if (hCtrl == hSliderDepth) {
            int val = (int)SendMessageW(hSliderDepth, TBM_GETPOS, 0, 0);
            g_spatialIntensity.store(val / 100.0f);
            wchar_t buf[128]; std::swprintf(buf, 128, Tr(StrId::LBL_DEPTH_FMT), val);
            SetWindowTextW(hLabelDepth, buf);
        }
        else if (hCtrl == hSliderGain) {
            int val = (int)SendMessageW(hSliderGain, TBM_GETPOS, 0, 0);
            g_masterGain.store(val / 100.0f);
            wchar_t buf[128]; std::swprintf(buf, 128, Tr(StrId::LBL_GAIN_FMT), val);
            SetWindowTextW(hLabelGain, buf);
        }
        else if (hCtrl == hSliderLfeHz) {
            int val = (int)SendMessageW(hSliderLfeHz, TBM_GETPOS, 0, 0);
            g_lfeCutoffHz.store(static_cast<float>(val));
            wchar_t buf[128]; std::swprintf(buf, 128, Tr(StrId::LBL_LFE_HZ_FMT), val);
            SetWindowTextW(hLabelLfeHz, buf);
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int notifyCode = HIWORD(wParam);
        int layout = g_speakerLayoutMode.load();
        int prof   = g_decoder.effectiveProfile;

        if (id == IDC_LIST_PLAYLIST && notifyCode == LBN_DBLCLK) {
            int sel = static_cast<int>(SendMessageW(hListPlaylist, LB_GETCURSEL, 0, 0));
            if (sel >= 0) PlayPlaylistIndex(hwnd, sel);
            return 0;
        }

        if (id == IDC_COMBO_YT_CODEC && notifyCode == CBN_SELCHANGE) {
            if (g_isRebuildingCombos) return 0;
            int newPref = static_cast<int>(SendMessageW(hComboYtCodec, CB_GETCURSEL, 0, 0));
            if (newPref < 0 || newPref > 3) return 0;
            int oldPref = g_ytCodecPreference.exchange(newPref, std::memory_order_acq_rel);
            if (newPref == oldPref) return 0;

            RefreshPlaylistUI();

            if (g_currentPlaylistIndex >= 0 &&
                g_currentPlaylistIndex < static_cast<int>(g_playlist.size()) &&
                g_playlist[g_currentPlaylistIndex].isYouTubeUrl &&
                g_fileLoaded.load(std::memory_order_acquire)) {
                const auto& curItem = g_playlist[g_currentPlaylistIndex];
                bool is773 = YtDiskCacheUtils::FormatIdMatches(g_activeYtFormatId, L"773");
                bool is328 = YtDiskCacheUtils::FormatIdMatches(g_activeYtFormatId, L"328") ||
                    YtDiskCacheUtils::FormatIdMatches(g_activeYtFormatId, L"380");
                bool is251 = YtDiskCacheUtils::FormatIdMatches(g_activeYtFormatId, L"251") ||
                    YtDiskCacheUtils::FormatIdMatches(g_activeYtFormatId, L"140");
                bool alreadyOptimal = (newPref == 1 && is773) ||
                    (newPref == 2 && is328) ||
                    (newPref == 3 && is251) ||
                    (newPref == 0 && (is773 ||
                        (curItem.ytKnownNo773 && is328) ||
                        (curItem.ytKnownNo773 && curItem.ytKnownNo328 && is251)));
                if (alreadyOptimal) return 0;
                PlayDirectSource(hwnd, g_currentPlaylistIndex, g_currentFrame.load(),
                             g_isPlaying.load());
            }
            return 0;
        }

        if (id == IDC_COMBO_IAMF_PROFILE && notifyCode == CBN_SELCHANGE) {
            if (g_isRebuildingCombos) return 0;
            int selProf = static_cast<int>(SendMessageW(hComboIamfProfile, CB_GETCURSEL, 0, 0));
            if (selProf < IAMF_PROF_AUTO || selProf > IAMF_PROF_714) return 0;
            g_userIamfProfile.store(selProf, std::memory_order_release);
            if (g_fileLoaded.load() && !g_admNativeSpatialActive.load()) {
                bool isAmbiguousChannelIamf = g_decoder.isIamfMultiStream &&
                    !g_decoder.isIamfAmbisonics && g_decoder.detectedObuLayoutCode < 2;
                bool isAmbiguousPlainMulti = !g_decoder.isIamfMultiStream && !g_decoder.hasExplicitChannelLayout &&
                    (g_decoder.totalRawChannels == 8 || g_decoder.totalRawChannels == 10);
                if (isAmbiguousChannelIamf || isAmbiguousPlainMulti) {
                    g_decoder.ApplyRoutingProfile(selProf);
                    g_sourceNativeProfile.store(g_decoder.effectiveProfile, std::memory_order_release);
                    int effectiveProf = ResolveDownmixProfile(g_decoder.effectiveProfile, selProf);
                    g_activeOutputProfile.store(effectiveProf, std::memory_order_release);
                    g_decoder.effectiveProfile = effectiveProf;
                } else {
                    int effectiveProf = ResolveDownmixProfile(
                        g_sourceNativeProfile.load(std::memory_order_acquire), selProf);
                    g_activeOutputProfile.store(effectiveProf, std::memory_order_release);
                    g_decoder.effectiveProfile = effectiveProf;
                }
                UpdateChannelLabelsForLayout();
                g_showingYtProbeOutput.store(false, std::memory_order_release);
                RefreshCurrentMediaInfoUI();
            }
            SyncAudioControlEnableStates();
            return 0;
        }
        if (id == IDC_COMBO_JOC_MODE && notifyCode == CBN_SELCHANGE) {
            if (g_isRebuildingCombos) return 0;
            int newMode = static_cast<int>(SendMessageW(hComboJocMode, CB_GETCURSEL, 0, 0));
            SetJocModeAndApply(hwnd, newMode);
            return 0;
        }
        if (id == IDC_BTN_ADD_FILES || id == IDM_FILE_OPEN) AddFilesToPlaylistDialog(hwnd, true);
        else if (id == IDC_BTN_PREV_TRACK || id == IDM_PLAY_PREV) StepPlaylistTrack(hwnd, -1);
        else if (id == IDC_BTN_REW_5S || id == IDM_PLAY_REW_5S) SeekRelativeSeconds(-5.0);
        else if ((id == IDC_BTN_PLAY || id == IDM_PLAY_TOGGLE) && g_fileLoaded.load()) g_isPlaying.store(!g_isPlaying.load());
        else if (id == IDC_BTN_FWD_5S || id == IDM_PLAY_FWD_5S) SeekRelativeSeconds(+5.0);
        else if (id == IDC_BTN_NEXT_TRACK || id == IDM_PLAY_NEXT) StepPlaylistTrack(hwnd, +1);
        else if (id == IDC_BTN_SHUFFLE || id == IDM_PLAY_SHUFFLE) {
            bool nextShuf = !g_shuffleEnabled.load(std::memory_order_acquire);
            g_shuffleEnabled.store(nextShuf, std::memory_order_release);
            UpdatePlaybackModeButtons();
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_BTN_REPEAT) {
            int nextRep = (g_repeatMode.load(std::memory_order_acquire) + 1) % 3;
            g_repeatMode.store(nextRep, std::memory_order_release);
            UpdatePlaybackModeButtons();
            SyncMainMenuStates(hwnd);
        }
        else if (id >= IDM_PLAY_REPEAT_OFF && id <= IDM_PLAY_REPEAT_ONE) {
            g_repeatMode.store(id - IDM_PLAY_REPEAT_OFF, std::memory_order_release);
            UpdatePlaybackModeButtons();
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_BTN_LAYOUT || id == IDM_AUDIO_LAYOUT_TOGGLE) {
            g_speakerLayoutMode.store((layout == 0) ? 1 : 0);
            UpdateChannelLabelsForLayout();
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDM_AUDIO_LAYOUT_TRAPEZOID) {
            g_speakerLayoutMode.store(0);
            UpdateChannelLabelsForLayout();
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDM_AUDIO_LAYOUT_SQUARE) {
            g_speakerLayoutMode.store(1);
            UpdateChannelLabelsForLayout();
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_BTN_YT_PROBE) ProbeYouTubeFormats(hwnd);
        else if (id == IDC_BTN_YT_ADD_PLAY) QueueYouTubeUrl(hwnd, true);
        else if (id == IDC_BTN_PL_ADD || id == IDM_FILE_ADD_QUEUE) AddFilesToPlaylistDialog(hwnd, false);
        else if (id == IDM_FILE_PASTE_YT) PasteYouTubeUrlFromClipboardAndQueue(hwnd);
        else if (id == IDM_FILE_RERENDER_JOC) ForceRerenderActiveJocTrack(hwnd);
        else if (id == IDM_FILE_CLEAR_CACHE) CleanTempCachesWithConfirmation(hwnd);
        else if (id == IDM_FILE_EXPORT_VIDEO) OpenExportVideoDialog(hwnd);
        else if (id == IDM_FILE_EXIT) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        else if (id == IDC_BTN_PL_DEL) RemoveSelectedPlaylistItem(hwnd);
        else if (id == IDC_BTN_PL_UP) MoveSelectedPlaylistItem(-1);
        else if (id == IDC_BTN_PL_DOWN) MoveSelectedPlaylistItem(+1);
        else if (id == IDC_BTN_PL_CLEAR || id == IDM_FILE_CLEAR_PLAYLIST) ClearPlaylistAndStop(hwnd);
        else if (id == IDC_BTN_ROT_PRESET_BASE + 0) StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(4, layout, prof)));
        else if (id == IDC_BTN_ROT_PRESET_BASE + 1) StartSmoothHeadTransition(-90);
        else if (id == IDC_BTN_ROT_PRESET_BASE + 2 || id == IDM_PLAY_HEAD_FRONT) StartSmoothHeadTransition(0);
        else if (id == IDC_BTN_ROT_PRESET_BASE + 3) StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(5, layout, prof)));
        else if (id == IDC_BTN_ROT_PRESET_BASE + 4) StartSmoothHeadTransition(180);
        else if (id == IDC_BTN_PLUS_ANGLES) ShowExtraAnglesMenu(hwnd);
        else if (id == IDM_PLAY_VOL_UP)   AdjustMasterGainByDelta(+5);
        else if (id == IDM_PLAY_VOL_DOWN) AdjustMasterGainByDelta(-5);
        else if (id == IDC_CHK_WIN_SPATIAL || id == IDM_AUDIO_WIN_SPATIAL) {
            bool nextVal = (id == IDM_AUDIO_WIN_SPATIAL)
                ? !g_useWindowsSpatializer.load()
                : (SendMessageW(hChkWinSpatial, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_useWindowsSpatializer.store(nextVal);
            SendMessageW(hChkWinSpatial, BM_SETCHECK, nextVal ? BST_CHECKED : BST_UNCHECKED, 0);
            HotSwapWasapiSession(hwnd);
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_BTN_OPEN_MMSYS || id == IDM_AUDIO_OPEN_MMSYS) {
            ShellExecuteW(hwnd, L"open", L"control.exe", L"mmsys.cpl sounds", NULL, SW_SHOWNORMAL);
        }
        else if (id == IDC_CHK_BYPASS || id == IDM_AUDIO_BYPASS) {
            bool nextVal = (id == IDM_AUDIO_BYPASS)
                ? !g_bypassVirtualization.load()
                : (SendMessageW(hChkBypass, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_bypassVirtualization.store(nextVal);
            SendMessageW(hChkBypass, BM_SETCHECK, nextVal ? BST_CHECKED : BST_UNCHECKED, 0);
            HotSwapWasapiSession(hwnd);
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_CHK_LFE_FILTER || id == IDM_AUDIO_LFE_FILTER) {
            bool checked = (id == IDM_AUDIO_LFE_FILTER)
                ? !g_lfeFilterEnabled.load()
                : (SendMessageW(hChkLfeFilter, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_lfeFilterEnabled.store(checked);
            SendMessageW(hChkLfeFilter, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
            EnableWindow(hSliderLfeHz, checked);
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_CHK_DRC_SCALE || id == IDM_AUDIO_DRC_DISABLE) {
            bool checked = (id == IDM_AUDIO_DRC_DISABLE)
                ? !g_disableDolbyDrc.load()
                : (SendMessageW(hChkDrcScale, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_disableDolbyDrc.store(checked);
            SendMessageW(hChkDrcScale, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
            SyncMainMenuStates(hwnd);
            if (g_fileLoaded.load() && g_currentPlaylistIndex >= 0 && g_currentPlaylistIndex < static_cast<int>(g_playlist.size())) {
                PlayDirectSource(hwnd, g_currentPlaylistIndex, g_currentFrame.load(), g_isPlaying.load());
            }
        }
        else if (id >= IDM_AUDIO_JOC_OFF && id <= IDM_AUDIO_JOC_CAVERN3D) {
            SetJocModeAndApply(hwnd, id - IDM_AUDIO_JOC_OFF);
        }
        else if (id == IDC_BTN_LYRICS_LOAD) {
            OpenCustomLyricsDialog(hwnd);
        }
        else if (id == IDC_BTN_LYR_OFF_DEC) {
            g_lyricsUserOffsetSec = std::clamp(g_lyricsUserOffsetSec - 0.5, -30.0, 30.0);
            UpdateLyricsStatusLabel();
            if (hCanvasLyrics) InvalidateRect(hCanvasLyrics, NULL, FALSE);
        }
        else if (id == IDC_BTN_LYR_OFF_RST) {
            g_lyricsUserOffsetSec = 0.0;
            UpdateLyricsStatusLabel();
            if (hCanvasLyrics) InvalidateRect(hCanvasLyrics, NULL, FALSE);
        }
        else if (id == IDC_BTN_LYR_OFF_INC) {
            g_lyricsUserOffsetSec = std::clamp(g_lyricsUserOffsetSec + 0.5, -30.0, 30.0);
            UpdateLyricsStatusLabel();
            if (hCanvasLyrics) InvalidateRect(hCanvasLyrics, NULL, FALSE);
        }
        else if (id == IDM_VIEW_YOUTUBE_BAR)  { g_panelVis.youtubeBar  = !g_panelVis.youtubeBar;  ApplyPanelVisibilityAndRelayout(hwnd); }
        else if (id == IDM_VIEW_CONTROL_DECK) { g_panelVis.controlDeck = !g_panelVis.controlDeck; ApplyPanelVisibilityAndRelayout(hwnd); }
        else if (id >= IDM_VIEW_TAB_PLAYLIST && id <= IDM_VIEW_TAB_AUDIO) {
            g_panelVis.controlDeck = true;
            SwitchActiveTab(hwnd, id - IDM_VIEW_TAB_BASE);
            ApplyPanelVisibilityAndRelayout(hwnd);
        }
        else if (id == IDM_VIEW_SHOW_ALL) {
            g_panelVis = { true, true };
            ApplyPanelVisibilityAndRelayout(hwnd);
        }
        else if (id == IDM_VIEW_MONITOR_ONLY) {
            g_panelVis = { false, false };
            ApplyPanelVisibilityAndRelayout(hwnd);
        }
        else if (id == IDM_VIEW_TECH_INFO) {
            g_showTechnicalInfo = !g_showTechnicalInfo;
            if (hEditMediaInfo) {
                SendMessageW(hEditMediaInfo, WM_SETFONT,
                             reinterpret_cast<WPARAM>(g_showTechnicalInfo ? hFontMono : hFontRegular), TRUE);
            }
            RefreshCurrentMediaInfoUI(true);
            SyncMainMenuStates(hwnd);
            RECT rcCl{};
            GetClientRect(hwnd, &rcCl);
            RelayoutWindow(hwnd, rcCl.right - rcCl.left, rcCl.bottom - rcCl.top);
        }
        else if (id == IDM_VIEW_OBJECT_IDS) {
            bool prev = g_showJocObjectIds.load(std::memory_order_relaxed);
            g_showJocObjectIds.store(!prev, std::memory_order_release);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDM_CAM3D_ISO) {
            g_d2dVisualizer.AnimateToCamera(-22.0f, 18.0f, 1.0f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id == IDM_CAM3D_FRONT) {
            g_d2dVisualizer.AnimateToCamera(0.0f, 6.0f, 1.0f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id == IDM_CAM3D_ELEVATED) {
            g_d2dVisualizer.AnimateToCamera(35.0f, 34.0f, 1.05f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id == IDM_CAM3D_TOP) {
            g_d2dVisualizer.AnimateToCamera(0.0f, 82.0f, 1.0f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id == IDM_CAM3D_SIDE) {
            g_d2dVisualizer.AnimateToCamera(88.0f, 12.0f, 1.0f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id == IDM_CAM3D_REAR) {
            g_d2dVisualizer.AnimateToCamera(162.0f, 20.0f, 1.0f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id == IDM_CAM3D_RESET_ZOOM) {
            float cy = -22.0f, cp = 18.0f, cz = 1.0f;
            g_d2dVisualizer.GetCameraState(cy, cp, cz);
            g_d2dVisualizer.AnimateToCamera(cy, cp, 1.0f);
            if (hCanvasVisualizer) InvalidateRect(hCanvasVisualizer, NULL, FALSE);
        }
        else if (id >= IDM_LANG_BASE && id < IDM_LANG_BASE + static_cast<int>(UiLang::COUNT)) {
            SetCurrentLang(static_cast<UiLang>(id - IDM_LANG_BASE));
            ApplyLanguageToUI(hwnd);
        }
        else if (id == IDM_HELP_SHORTCUTS) {
            UiDialogs::ShowHelpShortcutsDialog(hwnd, g_currentDpi);
        }
        else if (id == IDM_HELP_DIAGNOSTICS) {
            OpenDiagnosticsDialog(hwnd);
        }
        else if (id == IDM_HELP_ABOUT) {
            UiDialogs::ShowAboutDialog(hwnd, g_currentDpi);
        }
        else if (id == IDC_ANG_LOOK_L)  StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(0, layout, prof)));
        else if (id == IDC_ANG_LOOK_R)  StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(1, layout, prof)));
        else if (id == IDC_ANG_LOOK_LS) StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(4, layout, prof)));
        else if (id == IDC_ANG_LOOK_RS) StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(5, layout, prof)));
        else if (id == IDC_ANG_LOOK_LB) StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(6, layout, prof)));
        else if (id == IDC_ANG_LOOK_RB) StartSmoothHeadTransition(static_cast<int>(GetSpeakerAngle(7, layout, prof)));
        else if (id == IDC_ANG_DIAG_FL) StartSmoothHeadTransition(-45);
        else if (id == IDC_ANG_DIAG_FR) StartSmoothHeadTransition(45);
        else if (id == IDC_ANG_DIAG_BL) StartSmoothHeadTransition(-135);
        else if (id == IDC_ANG_DIAG_BR) StartSmoothHeadTransition(135);
        else if (id == IDC_ANG_AUTO_ORBIT || id == IDM_PLAY_TOGGLE_ORBIT) {
            g_autoOrbit360 = !g_autoOrbit360;
            g_isAnimatingYaw = false;
            UpdateAngleLabel(g_targetYawDegrees.load());
            SyncMainMenuStates(hwnd);
        }
        else if (id == IDC_ANG_SPEED_SLOW)    g_transitionSpeedFactor = 0.08f;
        else if (id == IDC_ANG_SPEED_NATURAL) g_transitionSpeedFactor = 0.16f;
        else if (id == IDC_ANG_SPEED_INSTANT) g_transitionSpeedFactor = 1.00f;
        else if (id == IDM_AUDIO_RESET_CHANNELS) {
            ResetAllChannelsAndPeaks();
        }
        break;
    }
    case WM_NOTIFY: {
        LPNMHDR pnm = reinterpret_cast<LPNMHDR>(lParam);
        if (pnm && pnm->hwndFrom == hTabMain && pnm->code == TCN_SELCHANGE) {
            int newTab = static_cast<int>(SendMessageW(hTabMain, TCM_GETCURSEL, 0, 0));
            SwitchActiveTab(hwnd, newTab);
            return 0;
        }
        if (pnm && pnm->hwndFrom == hSliderSeek && pnm->code == NM_CUSTOMDRAW) {
            LPNMCUSTOMDRAW pcd = reinterpret_cast<LPNMCUSTOMDRAW>(lParam);
            if (pcd->dwDrawStage == CDDS_PREPAINT) {
                return CDRF_NOTIFYITEMDRAW;
            }
            if (pcd->dwDrawStage == CDDS_ITEMPREPAINT && pcd->dwItemSpec == TBCD_CHANNEL) {
                if (g_joc714Engine.IsActive() || g_jocObjEngine.IsActive()) {
                    RECT rcCh = pcd->rc;
                    HBRUSH bgBr = CreateSolidBrush(RGB(42, 47, 56));
                    FillRect(pcd->hdc, &rcCh, bgBr);
                    DeleteObject(bgBr);

                    if (g_jocObjEngine.IsActive()) g_jocObjEngine.DrawBufferedSegments(pcd->hdc, rcCh);
                    else g_joc714Engine.DrawBufferedSegments(pcd->hdc, rcCh);
                    FrameRect(pcd->hdc, &rcCh, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
                    return CDRF_SKIPDEFAULT;
                }
            }
        }
        break;
    }
    case WM_CLOSE:
        SaveCurrentConfigToDisk(hwnd);
        g_configSavedOnClose = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (!g_configSavedOnClose) SaveCurrentConfigToDisk(hwnd);
        KillTimer(hwnd, 1);
        g_artworkRenderer.Shutdown();
        g_lyricsRenderer.Shutdown();
        g_d2dVisualizer.Shutdown();
        g_isPlaying.store(false);
        g_fileLoaded.store(false);
        g_joc714Engine.SetWorkersPaused(true);
        g_jocObjEngine.SetWorkersPaused(true);
        StopWasapiEngine();
        StopDecoderThread();
        g_admEngine.Close();
        g_jocObjEngine.DetachActiveCache();
        if (g_hStopWasapiEvent) { CloseHandle(g_hStopWasapiEvent); g_hStopWasapiEvent = NULL; }
        if (g_hStopDecoderEvent) { CloseHandle(g_hStopDecoderEvent); g_hStopDecoderEvent = NULL; }
        g_joc714Engine.ShutdownPool();
        g_jocObjEngine.ShutdownPool();
        g_decoder.DestroyLock();
        g_playlist.clear();
        avformat_network_deinit();
        if (hFontRegular) DeleteObject(hFontRegular);
        if (hFontBold)    DeleteObject(hFontBold);
        if (hFontMono)    DeleteObject(hFontMono);
        if (hFontSmall)   DeleteObject(hFontSmall);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    EnablePerMonitorDpiAwareness();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    WNDCLASSW wcCanvas = { 0 };
    wcCanvas.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wcCanvas.lpfnWndProc   = VisualizerCanvasProc;
    wcCanvas.hInstance     = hInstance;
    wcCanvas.lpszClassName = L"Monitor360VisualizerCanvas";
    wcCanvas.hCursor       = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wcCanvas);

    WNDCLASSW wcArt = { 0 };
    wcArt.style         = CS_HREDRAW | CS_VREDRAW;
    wcArt.lpfnWndProc   = ArtworkCanvasProc;
    wcArt.hInstance     = hInstance;
    wcArt.lpszClassName = L"Monitor360ArtworkCanvas";
    wcArt.hCursor       = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wcArt);

    WNDCLASSW wcLyrics = { 0 };
    wcLyrics.style         = CS_HREDRAW | CS_VREDRAW;
    wcLyrics.lpfnWndProc   = LyricsCanvasProc;
    wcLyrics.hInstance     = hInstance;
    wcLyrics.lpszClassName = L"Monitor360LyricsCanvas";
    wcLyrics.hCursor       = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wcLyrics);

    const wchar_t CLASS_NAME[] = L"Monitor51_71_Binaural360_V20_Class";
    WNDCLASSW wc = { 0 };
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WindowProc;
    wc.hInstance     = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon         = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                                     GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    RegisterClassW(&wc);

    g_currentDpi = QueryWindowDpi(NULL);
    HWND hwnd = CreateWindowExW(0, CLASS_NAME,
        Tr(StrId::APP_TITLE),
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, DpiScale(1120), DpiScale(820), NULL, NULL, hInstance, NULL);
    if (hwnd) {
        HANDLE hIcoSm = LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
        if (wc.hIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(wc.hIcon));
        if (hIcoSm)   SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcoSm));
    }

    ConfigIni::RestoreWindowPlacement(hwnd, g_appConfig, nCmdShow);
    UpdateWindow(hwnd);

    HACCEL hAccel = CreateMainAccelerators();

    MSG msg = { 0 };
    while (GetMessageW(&msg, NULL, 0, 0)) {
        if (HandleFocusSafeKeyMessage(hwnd, msg)) {
            continue;
        }
        if (hAccel && TranslateAcceleratorW(hwnd, hAccel, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (hAccel) DestroyAcceleratorTable(hAccel);
    CoUninitialize();
    return 0;
}