#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>
#include "i18n.h"
#include "resource.h"
#include "ui_dialogs.h"
#include "media_artwork.h"
#include "lyrics_engine.h"
#include "visualizer_d2d.h"

// ============================================================================
// video_exporter.h - Exportador de Video Offline Direct2D (FFmpeg + WMF)
// Renderiza Sala 3D, Radar 360 y Medidores en 16:9 / 9:16 con autoria y progreso
// ============================================================================

enum class ExportAspect : int {
    Landscape16x9 = 0,
    Portrait9x16  = 1
};

enum class ExportResolution : int {
    Res480p  = 0,
    Res720p  = 1,
    Res1080p = 2,
    Res1440p = 3,
    Res2160p = 4
};

enum class ExportQuality : int {
    High     = 0,
    Balanced = 1,
    Fast     = 2
};

enum class ExportCameraPreset : int {
    Current   = 0,
    Isometric = 1,
    Front     = 2,
    Elevated  = 3,
    SlowOrbit = 4
};

enum class ExportAudioMode : int {
    Binaural360  = 0,
    OriginalCopy = 1,
    Surround51   = 2
};

enum class ExportBinauralEngine : int {
    OpenJocKu100 = 0,
    OpenJocKemar = 1,
    InternalM360 = 2
};

enum class ExportEngineKind : int {
    FfmpegMp4 = 0,
    FfmpegMkv = 1,
    WmfMp4    = 2
};

struct VideoExportConfig {
    ExportAspect       aspect       = ExportAspect::Landscape16x9;
    ExportResolution   resolution   = ExportResolution::Res1080p;
    int                fps          = 60; // 30 o 60
    ExportQuality      quality      = ExportQuality::High;

    bool               showRoom3D   = true;
    bool               showRadar    = true;
    bool               showMeters   = true;
    bool               showBranding = true;
    bool               showLyrics   = true;
    bool               useGpuAccel  = true;

    int                  jocObjectMode  = 0; // 0 = Objetos Nativos por volumen (Cavern), 1 = Rapido OAMD
    ExportCameraPreset   cameraPreset   = ExportCameraPreset::Current;
    ExportAudioMode      audioMode      = ExportAudioMode::Binaural360;
    ExportBinauralEngine binauralEngine = ExportBinauralEngine::OpenJocKu100;
    ExportEngineKind     engine         = ExportEngineKind::FfmpegMp4;

    std::wstring       outputPath;
};

struct ExportObjSlot {
    int16_t id    = 0;
    float   x     = 0.0f;
    float   y     = 0.0f;
    float   z     = 0.0f;
    float   size  = 0.0f;
    float   level = -1.0f;
};

struct ExportFrameSample {
    float    vals[14]     = { 0.0f };
    float    peakHold[14] = { 0.0f };
    uint32_t objOffset    = 0;
    uint16_t objCount     = 0;
    uint8_t  hasRoom      = 0;
};

struct ExportTimelineData {
    uint32_t sampleRate      = 48000;
    uint64_t totalSamples    = 0;
    uint32_t wavSampleRate   = 48000;
    uint32_t wavChannels     = 2;
    int      resolvedProfile = 1;
    bool     hasAnyRoom      = false;
    bool     isAdmNative     = false;
    std::vector<ExportFrameSample> frames;
    std::vector<ExportObjSlot>     objects;
};

using ExportProgressFn = void (*)(void* userPtr, double frac01, const wchar_t* statusText);
using ExportExtractFn  = bool (*)(const struct ExportHostContext& host,
                                  const VideoExportConfig& cfg,
                                  const std::wstring& tempWavPath,
                                  ExportTimelineData& outTimeline,
                                  std::wstring& outErr,
                                  std::atomic<bool>& cancelFlag,
                                  std::atomic<bool>& pauseFlag,
                                  ExportProgressFn progFn,
                                  void* progUser);

struct ExportHostContext {
    std::wstring     sourceFilePath;
    std::wstring     trackTitle;
    std::wstring     trackArtistAlbum;
    std::wstring     formatBadge;
    uint32_t         sampleRate         = 48000;
    int              activeProfile      = 1;
    int              rawChannels        = 6;
    int              layoutMode         = 0;
    float            headYawDeg         = 0.0f;
    float            camYawDeg          = -22.0f;
    float            camPitchDeg        = 18.0f;
    float            camZoom            = 1.0f;
    bool             showObjectIds      = true;
    bool             bypassVirt         = false;
    bool             useWinSpatial      = true;
    bool             isAdmNative        = false;
    bool             isEac3Joc          = false;
    bool             hasOpenJoc         = false;
    bool             hasLive3DObjects   = false;
    bool             canStreamCopyMp4   = false;
    bool             canStreamCopyMkv   = false;
    bool             muteState[12]      = { false };
    bool             soloState[12]      = { false };

    TrackMetadata        metadata;
    std::vector<uint8_t> coverBytes;
    LyricsDocument       lyricsDoc;
    double               lyricsOffsetSec = 0.0;
    VisualizerLabels     visLabels{};

    ExportExtractFn      extractTimelineFn = nullptr;
    void  (*onExportRunningChanged)(HWND hMainWnd, bool running) = nullptr;
    float (*getSpeakerAngle)(int ch, int layoutMode, int activeProfile) = nullptr;
    bool  (*isChannelActiveInProfile)(int ch, int profile, int rawChannels) = nullptr;
    const wchar_t* (*getProfileDisplayName)(int profile) = nullptr;
};

namespace VideoExportInternal {

// GUIDs locales de Media Foundation y WIC para evitar depender de -lmfuuid / -lmfplat / -lmfreadwrite
static const GUID kMFMediaType_Audio_M360  = { 0x73647561, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kMFMediaType_Video_M360  = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kMFVideoFormat_H264_M360 = { 0x34363248, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kMFVideoFormat_NV12_M360 = { 0x3231564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kMFAudioFormat_PCM_M360  = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID kMFAudioFormat_AAC_M360  = { 0x00001610, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

static const GUID kMF_MT_MAJOR_TYPE_M360              = { 0x48eba18e, 0xf8c9, 0x4687, { 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f } };
static const GUID kMF_MT_SUBTYPE_M360                 = { 0xf7e34c9a, 0x42e8, 0x4714, { 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 } };
static const GUID kMF_MT_ALL_SAMPLES_INDEP_M360       = { 0xc9173739, 0x5e56, 0x461c, { 0xb7, 0x13, 0x46, 0xfb, 0x99, 0x5c, 0xb9, 0x5f } };
static const GUID kMF_MT_AUDIO_NUM_CHANNELS_M360      = { 0x37e48bf5, 0x645e, 0x4c5b, { 0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a } };
static const GUID kMF_MT_AUDIO_SAMPLES_PER_SEC_M360   = { 0x5faeeae7, 0x0290, 0x4c31, { 0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba } };
static const GUID kMF_MT_AUDIO_AVG_BYTES_PER_SEC_M360 = { 0x1aab75c8, 0xcfef, 0x451c, { 0xab, 0x95, 0xac, 0x03, 0x4b, 0x8e, 0x17, 0x31 } };
static const GUID kMF_MT_AUDIO_BLOCK_ALIGN_M360       = { 0x322de230, 0x9eeb, 0x43bd, { 0xab, 0x7a, 0xff, 0x41, 0x22, 0x51, 0x54, 0x1d } };
static const GUID kMF_MT_AUDIO_BITS_PER_SAMPLE_M360   = { 0xf2deb57f, 0x40fa, 0x4764, { 0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69 } };
static const GUID kMF_MT_FRAME_SIZE_M360              = { 0x1652c33d, 0xd6b2, 0x4012, { 0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d } };
static const GUID kMF_MT_FRAME_RATE_M360              = { 0xc459a2e8, 0x3d2c, 0x4e44, { 0xb1, 0x32, 0xfe, 0xe5, 0x15, 0x6c, 0x7b, 0xb0 } };
static const GUID kMF_MT_PIXEL_ASPECT_RATIO_M360      = { 0xc6376a1e, 0x8d0a, 0x4027, { 0xbe, 0x45, 0x6d, 0x9a, 0x0a, 0xd3, 0x9b, 0xb6 } };
static const GUID kMF_MT_INTERLACE_MODE_M360          = { 0xe2724bb8, 0xe676, 0x4806, { 0xb4, 0xb2, 0xa8, 0xd6, 0xef, 0xb4, 0x4c, 0xcd } };
static const GUID kMF_MT_AVG_BITRATE_M360             = { 0x20332624, 0xfb0d, 0x4d9e, { 0xbd, 0x0d, 0xcb, 0xf6, 0x78, 0x6c, 0x10, 0x2e } };
static const GUID kMF_MT_DEFAULT_STRIDE_M360          = { 0x644b4e48, 0x1e02, 0x4516, { 0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6 } };
static const GUID kMF_READWRITE_ENABLE_HW_M360        = { 0xa634a91c, 0x822b, 0x41b9, { 0xa4, 0x94, 0x4d, 0xe4, 0x64, 0x36, 0x12, 0xb0 } };
static const GUID kMF_TRANSCODE_CONTAINERTYPE_M360    = { 0x150ff23f, 0x4abc, 0x478b, { 0xac, 0x4f, 0xe1, 0x91, 0x6f, 0xba, 0x1c, 0xca } };
static const GUID kMFTranscodeContainer_MPEG4_M360    = { 0xdc6cd05d, 0xb9d0, 0x40ef, { 0xbd, 0x35, 0xfa, 0x62, 0x2c, 0x1a, 0xb2, 0x8a } };

static const IID kIID_ID2D1Factory_Exp   = { 0x06152247, 0x6F50, 0x465A, { 0x92, 0x45, 0x11, 0x8B, 0xFD, 0x3B, 0x60, 0x07 } };
static const IID kIID_ID2D1Factory1_Exp  = { 0xbb12d362, 0xdaee, 0x4b9a, { 0xaa, 0x1d, 0x14, 0xba, 0x40, 0x1c, 0xfa, 0x1f } };
static const IID kIID_IDWriteFactory_Exp = { 0xB859EE5A, 0xD838, 0x4B5B, { 0xA2, 0xE8, 0x1A, 0xDC, 0x7D, 0x93, 0xDB, 0x48 } };
static const IID kIID_IDXGIDevice_Exp    = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
static const IID kIID_IDXGISurface_Exp   = { 0xcafcb56c, 0x6ac3, 0x4889, { 0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec } };

enum class FfmpegHwKind : int {
    CpuX264 = 0,
    Nvenc   = 1,
    Amf     = 2,
    Qsv     = 3,
    MediaFoundation = 4
};

inline void SetExportHighPerformanceMode(bool enable) {
    struct PowerThrottlingStateLocal {
        ULONG Version;
        ULONG ControlMask;
        ULONG StateMask;
    };
    using FnSetProcInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
    if (!hK32) return;
    auto fnSet = reinterpret_cast<FnSetProcInfo>(reinterpret_cast<void*>(GetProcAddress(hK32, "SetProcessInformation")));
    if (!fnSet) return;
    PowerThrottlingStateLocal pts{};
    pts.Version     = 1;
    pts.ControlMask = enable ? 1u : 0u;
    pts.StateMask   = 0u;
    fnSet(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &pts, sizeof(pts));
}

inline FfmpegHwKind DetectFfmpegHwEncoder(const std::wstring& ffmpegExe) {
    static std::mutex s_mtx;
    static bool s_probed = false;
    static std::wstring s_probedExe;
    static FfmpegHwKind s_cached = FfmpegHwKind::CpuX264;

    std::lock_guard<std::mutex> lk(s_mtx);
    if (ffmpegExe.empty()) return FfmpegHwKind::CpuX264;
    if (s_probed && s_probedExe == ffmpegExe) return s_cached;

    s_probed = true;
    s_probedExe = ffmpegExe;
    s_cached = FfmpegHwKind::CpuX264;

    struct Cand { FfmpegHwKind kind; const wchar_t* name; };
    static constexpr Cand kCands[] = {
        { FfmpegHwKind::Nvenc,           L"h264_nvenc" },
        { FfmpegHwKind::Amf,             L"h264_amf" },
        { FfmpegHwKind::Qsv,             L"h264_qsv" },
        { FfmpegHwKind::MediaFoundation, L"h264_mf" }
    };
    for (const auto& c : kCands) {
        wchar_t cmd[1024];
        std::swprintf(cmd, 1024,
            L"\"%ls\" -hide_banner -loglevel error -f lavfi -i color=c=black:s=640x360:r=30:d=0.07 "
            L"-frames:v 2 -pix_fmt yuv420p -c:v %ls -f null -",
            ffmpegExe.c_str(), c.name);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            continue;
        }
        DWORD waitRes = WaitForSingleObject(pi.hProcess, 3500);
        DWORD exitCode = 1;
        if (waitRes == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi.hProcess, &exitCode);
        } else {
            TerminateProcess(pi.hProcess, 1);
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        if (waitRes == WAIT_OBJECT_0 && exitCode == 0) {
            s_cached = c.kind;
            break;
        }
    }
    return s_cached;
}

inline const wchar_t* GetFfmpegHwDisplayName(FfmpegHwKind k) {
    switch (k) {
    case FfmpegHwKind::Nvenc:           return L"NVIDIA NVENC";
    case FfmpegHwKind::Amf:             return L"AMD AMF";
    case FfmpegHwKind::Qsv:             return L"Intel QuickSync";
    case FfmpegHwKind::MediaFoundation: return L"GPU H.264";
    default:                            return L"CPU x264";
    }
}

static inline UINT64 Pack2U32(UINT32 hi, UINT32 lo) {
    return (static_cast<UINT64>(hi) << 32) | static_cast<UINT64>(lo);
}

static inline void ComputeExportDimensions(const VideoExportConfig& cfg, int& outW, int& outH) {
    int shortSide = 1080;
    int longSide  = 1920;
    switch (cfg.resolution) {
        case ExportResolution::Res480p:  shortSide = 480;  longSide = 854;  break;
        case ExportResolution::Res720p:  shortSide = 720;  longSide = 1280; break;
        case ExportResolution::Res1440p: shortSide = 1440; longSide = 2560; break;
        case ExportResolution::Res2160p: shortSide = 2160; longSide = 3840; break;
        case ExportResolution::Res1080p:
        default:                         shortSide = 1080; longSide = 1920; break;
    }
    if (cfg.aspect == ExportAspect::Portrait9x16) {
        outW = shortSide;
        outH = longSide;
    } else {
        outW = longSide;
        outH = shortSide;
    }
}

static inline std::wstring FindFfmpegBinary() {
    std::wstring p = UiDialogs::FindBinaryInExeDirOrPath(L"ffmpeg.exe");
    if (!p.empty()) return p;
    static const wchar_t* kFallbacks[2] = {
        L"C:\\ffmpeg\\bin\\ffmpeg.exe",
        L"C:\\msys64\\ucrt64\\bin\\ffmpeg.exe"
    };
    for (const wchar_t* cand : kFallbacks) {
        DWORD attrs = GetFileAttributesW(cand);
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            return std::wstring(cand);
        }
    }
    return L"";
}

static inline bool IsFfmpegAvailable() {
    return !FindFfmpegBinary().empty();
}

static inline std::wstring GenerateTempWavPath() {
    wchar_t tmpDir[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmpDir);
    wchar_t buf[MAX_PATH * 2] = L"";
    std::swprintf(buf, MAX_PATH * 2, L"%lsMonitor360_exp_%lu_%llu.wav",
                  tmpDir, GetCurrentProcessId(), static_cast<unsigned long long>(GetTickCount64()));
    return std::wstring(buf);
}

static inline void SafeDeleteFileQuiet(const std::wstring& path) {
    if (!path.empty()) {
        DeleteFileW(path.c_str());
    }
}

static inline void FormatMmSs(double sec, wchar_t* outBuf, size_t cap) {
    if (sec < 0.0) sec = 0.0;
    uint64_t totalS = static_cast<uint64_t>(std::floor(sec + 0.001));
    uint64_t m = totalS / 60ULL;
    uint64_t s = totalS % 60ULL;
    std::swprintf(outBuf, cap, L"%02llu:%02llu", static_cast<unsigned long long>(m), static_cast<unsigned long long>(s));
}

// ----------------------------------------------------------------------------
// Escritor nativo de video Windows Media Foundation (carga dinamica de DLLs)
// Convierte top-down BGRA32 -> NV12 BT.709 para codificacion H.264 + AAC MP4
// ----------------------------------------------------------------------------
class WmfVideoWriter {
public:
    ~WmfVideoWriter() { Close(); }

    bool Open(const std::wstring& outPath, int width, int height, int fps, ExportQuality qual,
              uint32_t audioSr, uint32_t audioCh, std::wstring& outErr) {
        Close();
        m_width  = width;
        m_height = height;
        m_fps    = std::max(1, fps);
        m_audioSr = (audioSr > 0) ? audioSr : 48000;
        m_audioCh = std::clamp<uint32_t>(audioCh, 1, 6);

        m_hMfPlat = LoadLibraryW(L"mfplat.dll");
        m_hMfRw   = LoadLibraryW(L"mfreadwrite.dll");
        if (!m_hMfPlat || !m_hMfRw) {
            outErr = (GetCurrentLang() == UiLang::EN)
                ? L"Media Foundation DLLs (mfplat.dll / mfreadwrite.dll) could not be loaded."
                : L"No se pudieron cargar las bibliotecas de Media Foundation (mfplat.dll / mfreadwrite.dll).";
            Close();
            return false;
        }

        using FnMFStartup            = HRESULT(WINAPI*)(ULONG, DWORD);
        using FnMFShutdown           = HRESULT(WINAPI*)();
        using FnMFCreateMediaType    = HRESULT(WINAPI*)(IMFMediaType**);
        using FnMFCreateSample       = HRESULT(WINAPI*)(IMFSample**);
        using FnMFCreateMemoryBuffer = HRESULT(WINAPI*)(DWORD, IMFMediaBuffer**);
        using FnMFCreateAttributes   = HRESULT(WINAPI*)(IMFAttributes**, UINT32);
        using FnMFCreateSinkWriter   = HRESULT(WINAPI*)(LPCWSTR, IMFByteStream*, IMFAttributes*, IMFSinkWriter**);

        auto fnStartup     = reinterpret_cast<FnMFStartup>(reinterpret_cast<void*>(GetProcAddress(m_hMfPlat, "MFStartup")));
        m_fnShutdown       = reinterpret_cast<FnMFShutdown>(reinterpret_cast<void*>(GetProcAddress(m_hMfPlat, "MFShutdown")));
        m_fnCreateType     = reinterpret_cast<FnMFCreateMediaType>(reinterpret_cast<void*>(GetProcAddress(m_hMfPlat, "MFCreateMediaType")));
        m_fnCreateSample   = reinterpret_cast<FnMFCreateSample>(reinterpret_cast<void*>(GetProcAddress(m_hMfPlat, "MFCreateSample")));
        m_fnCreateBuffer   = reinterpret_cast<FnMFCreateMemoryBuffer>(reinterpret_cast<void*>(GetProcAddress(m_hMfPlat, "MFCreateMemoryBuffer")));
        m_fnCreateAttribs  = reinterpret_cast<FnMFCreateAttributes>(reinterpret_cast<void*>(GetProcAddress(m_hMfPlat, "MFCreateAttributes")));
        auto fnCreateSink  = reinterpret_cast<FnMFCreateSinkWriter>(reinterpret_cast<void*>(GetProcAddress(m_hMfRw, "MFCreateSinkWriterFromURL")));

        if (!fnStartup || !m_fnShutdown || !m_fnCreateType || !m_fnCreateSample ||
            !m_fnCreateBuffer || !m_fnCreateAttribs || !fnCreateSink) {
            outErr = (GetCurrentLang() == UiLang::EN)
                ? L"Missing required Media Foundation entry points."
                : L"Faltan funciones requeridas de Windows Media Foundation.";
            Close();
            return false;
        }

        // MF_VERSION = 0x00020070 en Win7+
        HRESULT hr = fnStartup(0x00020070u, 0);
        if (FAILED(hr)) hr = fnStartup(0x00010070u, 0);
        if (FAILED(hr)) {
            outErr = L"MFStartup failed.";
            Close();
            return false;
        }
        m_mfStarted = true;

        // Intentar primero con hardware transforms habilitados; si falla en 5.1 a 256k, reintentar 192k y luego solo software
        UINT32 initAudAvg = (m_audioCh > 2) ? 32000u : 24000u;
        bool initOk = TryInitSinkWriter(outPath, qual, fnCreateSink, true, initAudAvg, outErr);
        if (!initOk && initAudAvg > 24000u) {
            ReleaseSinkOnly();
            std::wstring errDummy;
            initOk = TryInitSinkWriter(outPath, qual, fnCreateSink, true, 24000u, errDummy);
        }
        if (!initOk) {
            ReleaseSinkOnly();
            std::wstring errSw;
            initOk = TryInitSinkWriter(outPath, qual, fnCreateSink, false, 24000u, errSw);
            if (!initOk) {
                if (outErr.empty()) outErr = errSw;
                Close();
                return false;
            }
            outErr.clear();
        }

        m_nv12Scratch.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height) * 3ULL / 2ULL, 128);
        m_audioSamplesWritten = 0;
        m_videoFrameIdx = 0;
        m_lastHr = S_OK;
        StartNv12Workers();
        return true;
    }

    bool WriteVideoFrameBgra(const uint8_t* bgra, int strideBytes) {
        if (!m_pWriter || !bgra) return false;
        const int W = m_width;
        const int H = m_height;
        uint8_t* yPlane  = m_nv12Scratch.data();
        uint8_t* uvPlane = yPlane + static_cast<size_t>(W) * static_cast<size_t>(H);

        // Conversion paralela top-down BGRA32 -> NV12 (BT.709 limitada 16..235 / 16..240)
        int numSlices = static_cast<int>(m_nv12Workers.size()) + 1;
        if (numSlices <= 1 || H < 256) {
            ConvertBgraToNv12Slice(bgra, strideBytes, W, H, 0, H, yPlane, uvPlane);
        } else {
            int evenStep = ((H / numSlices) + 1) & ~1;
            evenStep = std::max(2, evenStep);
            {
                std::lock_guard<std::mutex> lk(m_nv12Mtx);
                m_curBgra = bgra;
                m_curStride = strideBytes;
                m_curYPlane = yPlane;
                m_curUvPlane = uvPlane;
                m_nv12JobsPending = static_cast<int>(m_nv12Workers.size());
                for (int t = 0; t < static_cast<int>(m_nv12Workers.size()); ++t) {
                    int y0 = std::min(H, (t + 1) * evenStep);
                    int y1 = (t + 1 == static_cast<int>(m_nv12Workers.size())) ? H : std::min(H, (t + 2) * evenStep);
                    m_nv12WorkerY0[t] = y0;
                    m_nv12WorkerY1[t] = y1;
                }
                m_nv12JobGen++;
            }
            m_nv12CvWork.notify_all();
            ConvertBgraToNv12Slice(bgra, strideBytes, W, H, 0, std::min(H, evenStep), yPlane, uvPlane);
            {
                std::unique_lock<std::mutex> lk(m_nv12Mtx);
                m_nv12CvDone.wait(lk, [&]() { return m_nv12JobsPending <= 0; });
            }
        }

        DWORD bufSize = static_cast<DWORD>(m_nv12Scratch.size());
        IMFMediaBuffer* pBuf = nullptr;
        IMFSample* pSample   = nullptr;
        HRESULT hr = m_fnCreateBuffer(bufSize, &pBuf);
        if (SUCCEEDED(hr) && pBuf) {
            BYTE* pDst = nullptr;
            hr = pBuf->Lock(&pDst, nullptr, nullptr);
            if (SUCCEEDED(hr) && pDst) {
                std::memcpy(pDst, m_nv12Scratch.data(), bufSize);
                pBuf->Unlock();
                pBuf->SetCurrentLength(bufSize);
            }
        }
        if (SUCCEEDED(hr)) hr = m_fnCreateSample(&pSample);
        if (SUCCEEDED(hr) && pSample) {
            int64_t pts     = (static_cast<int64_t>(m_videoFrameIdx) * 10000000LL) / static_cast<int64_t>(m_fps);
            int64_t nextPts = (static_cast<int64_t>(m_videoFrameIdx + 1ULL) * 10000000LL) / static_cast<int64_t>(m_fps);
            int64_t dur     = std::max<int64_t>(1, nextPts - pts);
            pSample->AddBuffer(pBuf);
            pSample->SetSampleTime(pts);
            pSample->SetSampleDuration(dur);
            hr = m_pWriter->WriteSample(m_vidStreamIdx, pSample);
        }
        if (pSample) pSample->Release();
        if (pBuf)    pBuf->Release();
        m_lastHr = hr;
        if (FAILED(hr)) return false;

        m_videoFrameIdx++;
        return true;
    }

    bool WriteAudioPcm16(const int16_t* pcm, uint32_t frameCount) {
        if (!m_pWriter || !pcm || frameCount == 0) return true;
        DWORD byteCount = frameCount * m_audioCh * sizeof(int16_t);
        IMFMediaBuffer* pBuf = nullptr;
        IMFSample* pSample   = nullptr;
        HRESULT hr = m_fnCreateBuffer(byteCount, &pBuf);
        if (SUCCEEDED(hr) && pBuf) {
            BYTE* pDst = nullptr;
            hr = pBuf->Lock(&pDst, nullptr, nullptr);
            if (SUCCEEDED(hr) && pDst) {
                std::memcpy(pDst, pcm, byteCount);
                pBuf->Unlock();
                pBuf->SetCurrentLength(byteCount);
            }
        }
        if (SUCCEEDED(hr)) hr = m_fnCreateSample(&pSample);
        if (SUCCEEDED(hr) && pSample) {
            int64_t pts     = (static_cast<int64_t>(m_audioSamplesWritten) * 10000000LL) / static_cast<int64_t>(m_audioSr);
            int64_t nextPts = (static_cast<int64_t>(m_audioSamplesWritten + frameCount) * 10000000LL) / static_cast<int64_t>(m_audioSr);
            int64_t dur100Ns = std::max<int64_t>(1, nextPts - pts);
            pSample->AddBuffer(pBuf);
            pSample->SetSampleTime(pts);
            pSample->SetSampleDuration(dur100Ns);
            hr = m_pWriter->WriteSample(m_audStreamIdx, pSample);
            m_audioSamplesWritten += frameCount;
        }
        if (pSample) pSample->Release();
        if (pBuf)    pBuf->Release();
        m_lastHr = hr;
        return SUCCEEDED(hr);
    }

    bool Finalize() {
        if (!m_pWriter) return false;
        HRESULT hr = m_pWriter->Finalize();
        ReleaseSinkOnly();
        return SUCCEEDED(hr);
    }

    void Close() {
        StopNv12Workers();
        ReleaseSinkOnly();
        if (m_mfStarted && m_fnShutdown) {
            m_fnShutdown();
            m_mfStarted = false;
        }
        if (m_hMfRw)   { FreeLibrary(m_hMfRw);   m_hMfRw = NULL; }
        if (m_hMfPlat) { FreeLibrary(m_hMfPlat); m_hMfPlat = NULL; }
        m_nv12Scratch.clear();
    }

    uint32_t GetAudioChannels() const { return m_audioCh; }
    HRESULT  GetLastHr() const        { return m_lastHr; }

private:
    static void ConvertBgraToNv12Slice(const uint8_t* bgra, int strideBytes, int W, int H,
                                       int yStart, int yEnd, uint8_t* yPlane, uint8_t* uvPlane) {
        for (int y = yStart; y < yEnd; ++y) {
            const uint8_t* srcRow = bgra + static_cast<size_t>(y) * static_cast<size_t>(strideBytes);
            uint8_t* dstY = yPlane + static_cast<size_t>(y) * static_cast<size_t>(W);
            for (int x = 0; x < W; ++x) {
                int B = srcRow[x * 4 + 0];
                int G = srcRow[x * 4 + 1];
                int R = srcRow[x * 4 + 2];
                int Y = ((47 * R + 157 * G + 16 * B + 128) >> 8) + 16;
                dstY[x] = static_cast<uint8_t>(std::clamp(Y, 16, 235));
            }
            if ((y & 1) == 0 && (y + 1) < H) {
                const uint8_t* srcNext = bgra + static_cast<size_t>(y + 1) * static_cast<size_t>(strideBytes);
                uint8_t* dstUV = uvPlane + static_cast<size_t>(y >> 1) * static_cast<size_t>(W);
                for (int x = 0; x + 1 < W; x += 2) {
                    int B = (srcRow[x * 4 + 0] + srcRow[(x + 1) * 4 + 0] + srcNext[x * 4 + 0] + srcNext[(x + 1) * 4 + 0]) >> 2;
                    int G = (srcRow[x * 4 + 1] + srcRow[(x + 1) * 4 + 1] + srcNext[x * 4 + 1] + srcNext[(x + 1) * 4 + 1]) >> 2;
                    int R = (srcRow[x * 4 + 2] + srcRow[(x + 1) * 4 + 2] + srcNext[x * 4 + 2] + srcNext[(x + 1) * 4 + 2]) >> 2;
                    int U = ((-26 * R - 86 * G + 112 * B + 128) >> 8) + 128;
                    int V = ((112 * R - 102 * G - 10 * B + 128) >> 8) + 128;
                    dstUV[x + 0] = static_cast<uint8_t>(std::clamp(U, 16, 240));
                    dstUV[x + 1] = static_cast<uint8_t>(std::clamp(V, 16, 240));
                }
            }
        }
    }

    void StartNv12Workers() {
        StopNv12Workers();
        unsigned hw = std::thread::hardware_concurrency();
        int helpers = std::clamp<int>(static_cast<int>(hw) - 1, 0, 3);
        if (helpers <= 0) return;
        m_nv12Stop = false;
        m_nv12JobGen = 0;
        m_nv12WorkerY0.assign(static_cast<size_t>(helpers), 0);
        m_nv12WorkerY1.assign(static_cast<size_t>(helpers), 0);
        for (int idx = 0; idx < helpers; ++idx) {
            m_nv12Workers.emplace_back([this, idx]() {
                uint64_t seenGen = 0;
                while (true) {
                    int y0 = 0, y1 = 0, W = 0, H = 0, stride = 0;
                    const uint8_t* src = nullptr;
                    uint8_t* yp = nullptr;
                    uint8_t* uvp = nullptr;
                    {
                        std::unique_lock<std::mutex> lk(m_nv12Mtx);
                        m_nv12CvWork.wait(lk, [&]() { return m_nv12Stop || m_nv12JobGen > seenGen; });
                        if (m_nv12Stop) break;
                        seenGen = m_nv12JobGen;
                        y0     = m_nv12WorkerY0[idx];
                        y1     = m_nv12WorkerY1[idx];
                        W      = m_width;
                        H      = m_height;
                        src    = m_curBgra;
                        stride = m_curStride;
                        yp     = m_curYPlane;
                        uvp    = m_curUvPlane;
                    }
                    if (y1 > y0 && src && yp && uvp) {
                        ConvertBgraToNv12Slice(src, stride, W, H, y0, y1, yp, uvp);
                    }
                    {
                        std::lock_guard<std::mutex> lk(m_nv12Mtx);
                        if (--m_nv12JobsPending <= 0) m_nv12CvDone.notify_one();
                    }
                }
            });
        }
    }

    void StopNv12Workers() {
        if (!m_nv12Workers.empty()) {
            {
                std::lock_guard<std::mutex> lk(m_nv12Mtx);
                m_nv12Stop = true;
            }
            m_nv12CvWork.notify_all();
            for (auto& t : m_nv12Workers) {
                if (t.joinable()) t.join();
            }
            m_nv12Workers.clear();
        }
    }

    void ReleaseSinkOnly() {
        if (m_pWriter) { m_pWriter->Release(); m_pWriter = nullptr; }
    }

    bool TryInitSinkWriter(const std::wstring& outPath, ExportQuality qual,
                           HRESULT(WINAPI* fnCreateSink)(LPCWSTR, IMFByteStream*, IMFAttributes*, IMFSinkWriter**),
                           bool enableHw, UINT32 targetAvgBytes, std::wstring& outErr) {
        IMFAttributes* pAttrs = nullptr;
        HRESULT hr = m_fnCreateAttribs(&pAttrs, 2);
        if (SUCCEEDED(hr) && pAttrs) {
            pAttrs->SetGUID(kMF_TRANSCODE_CONTAINERTYPE_M360, kMFTranscodeContainer_MPEG4_M360);
            if (enableHw) pAttrs->SetUINT32(kMF_READWRITE_ENABLE_HW_M360, 1);
        }
        hr = fnCreateSink(outPath.c_str(), nullptr, pAttrs, &m_pWriter);
        if (pAttrs) pAttrs->Release();
        if (FAILED(hr) || !m_pWriter) {
            outErr = L"MFCreateSinkWriterFromURL failed.";
            return false;
        }

        // 1. Stream de video H.264
        UINT32 vidBitrate = 10000000u;
        if (m_height >= 2100 || m_width >= 3800)      vidBitrate = (qual == ExportQuality::High) ? 40000000u : ((qual == ExportQuality::Balanced) ? 28000000u : 18000000u);
        else if (m_height >= 1400 || m_width >= 2500) vidBitrate = (qual == ExportQuality::High) ? 22000000u : ((qual == ExportQuality::Balanced) ? 16000000u : 11000000u);
        else if (m_height >= 1000 || m_width >= 1900) vidBitrate = (qual == ExportQuality::High) ? 14000000u : ((qual == ExportQuality::Balanced) ? 9500000u  : 6500000u);
        else if (m_height >= 700 || m_width >= 1200)  vidBitrate = (qual == ExportQuality::High) ? 7500000u  : ((qual == ExportQuality::Balanced) ? 5000000u  : 3500000u);
        else                                          vidBitrate = (qual == ExportQuality::High) ? 3500000u  : ((qual == ExportQuality::Balanced) ? 2400000u  : 1600000u);
        if (m_fps >= 60) vidBitrate = static_cast<UINT32>(static_cast<double>(vidBitrate) * 1.25);

        IMFMediaType* pOutVid = nullptr;
        IMFMediaType* pInVid  = nullptr;
        hr = m_fnCreateType(&pOutVid);
        if (SUCCEEDED(hr)) {
            pOutVid->SetGUID(kMF_MT_MAJOR_TYPE_M360, kMFMediaType_Video_M360);
            pOutVid->SetGUID(kMF_MT_SUBTYPE_M360, kMFVideoFormat_H264_M360);
            pOutVid->SetUINT32(kMF_MT_AVG_BITRATE_M360, vidBitrate);
            pOutVid->SetUINT32(kMF_MT_INTERLACE_MODE_M360, 2); // Progressive
            pOutVid->SetUINT64(kMF_MT_FRAME_SIZE_M360, Pack2U32(static_cast<UINT32>(m_width), static_cast<UINT32>(m_height)));
            pOutVid->SetUINT64(kMF_MT_FRAME_RATE_M360, Pack2U32(static_cast<UINT32>(m_fps), 1));
            pOutVid->SetUINT64(kMF_MT_PIXEL_ASPECT_RATIO_M360, Pack2U32(1, 1));
            hr = m_pWriter->AddStream(pOutVid, &m_vidStreamIdx);
        }
        if (SUCCEEDED(hr)) {
            hr = m_fnCreateType(&pInVid);
            if (SUCCEEDED(hr)) {
                pInVid->SetGUID(kMF_MT_MAJOR_TYPE_M360, kMFMediaType_Video_M360);
                pInVid->SetGUID(kMF_MT_SUBTYPE_M360, kMFVideoFormat_NV12_M360);
                pInVid->SetUINT32(kMF_MT_INTERLACE_MODE_M360, 2);
                pInVid->SetUINT32(kMF_MT_ALL_SAMPLES_INDEP_M360, 1);
                pInVid->SetUINT32(kMF_MT_DEFAULT_STRIDE_M360, static_cast<UINT32>(m_width));
                pInVid->SetUINT64(kMF_MT_FRAME_SIZE_M360, Pack2U32(static_cast<UINT32>(m_width), static_cast<UINT32>(m_height)));
                pInVid->SetUINT64(kMF_MT_FRAME_RATE_M360, Pack2U32(static_cast<UINT32>(m_fps), 1));
                pInVid->SetUINT64(kMF_MT_PIXEL_ASPECT_RATIO_M360, Pack2U32(1, 1));
                hr = m_pWriter->SetInputMediaType(m_vidStreamIdx, pInVid, nullptr);
            }
        }
        if (pOutVid) pOutVid->Release();
        if (pInVid)  pInVid->Release();
        if (FAILED(hr)) {
            outErr = L"WMF H.264 video stream negotiation failed.";
            return false;
        }

        // 2. Stream de audio AAC (192 kbps max oficial Windows MFT en estereo; hasta 256/192 kbps en 5.1)
        IMFMediaType* pOutAud = nullptr;
        IMFMediaType* pInAud  = nullptr;
        hr = m_fnCreateType(&pOutAud);
        if (SUCCEEDED(hr)) {
            pOutAud->SetGUID(kMF_MT_MAJOR_TYPE_M360, kMFMediaType_Audio_M360);
            pOutAud->SetGUID(kMF_MT_SUBTYPE_M360, kMFAudioFormat_AAC_M360);
            pOutAud->SetUINT32(kMF_MT_AUDIO_BITS_PER_SAMPLE_M360, 16);
            pOutAud->SetUINT32(kMF_MT_AUDIO_SAMPLES_PER_SEC_M360, m_audioSr);
            pOutAud->SetUINT32(kMF_MT_AUDIO_NUM_CHANNELS_M360, m_audioCh);
            pOutAud->SetUINT32(kMF_MT_AUDIO_AVG_BYTES_PER_SEC_M360, targetAvgBytes);
            hr = m_pWriter->AddStream(pOutAud, &m_audStreamIdx);
        }
        if (SUCCEEDED(hr)) {
            hr = m_fnCreateType(&pInAud);
            if (SUCCEEDED(hr)) {
                UINT32 blockAlign = m_audioCh * 2u;
                pInAud->SetGUID(kMF_MT_MAJOR_TYPE_M360, kMFMediaType_Audio_M360);
                pInAud->SetGUID(kMF_MT_SUBTYPE_M360, kMFAudioFormat_PCM_M360);
                pInAud->SetUINT32(kMF_MT_AUDIO_BITS_PER_SAMPLE_M360, 16);
                pInAud->SetUINT32(kMF_MT_AUDIO_SAMPLES_PER_SEC_M360, m_audioSr);
                pInAud->SetUINT32(kMF_MT_AUDIO_NUM_CHANNELS_M360, m_audioCh);
                pInAud->SetUINT32(kMF_MT_AUDIO_BLOCK_ALIGN_M360, blockAlign);
                pInAud->SetUINT32(kMF_MT_AUDIO_AVG_BYTES_PER_SEC_M360, m_audioSr * blockAlign);
                hr = m_pWriter->SetInputMediaType(m_audStreamIdx, pInAud, nullptr);
            }
        }
        if (pOutAud) pOutAud->Release();
        if (pInAud)  pInAud->Release();
        if (FAILED(hr)) {
            outErr = L"WMF AAC audio stream negotiation failed.";
            return false;
        }

        hr = m_pWriter->BeginWriting();
        if (FAILED(hr)) {
            outErr = L"WMF BeginWriting failed.";
            return false;
        }
        return true;
    }

    HMODULE        m_hMfPlat   = NULL;
    HMODULE        m_hMfRw     = NULL;
    bool           m_mfStarted = false;
    IMFSinkWriter* m_pWriter   = nullptr;
    DWORD          m_vidStreamIdx = 0;
    DWORD          m_audStreamIdx = 1;
    int            m_width     = 0;
    int            m_height    = 0;
    int            m_fps       = 60;
    uint32_t       m_audioSr   = 48000;
    uint32_t       m_audioCh   = 2;
    uint64_t       m_audioSamplesWritten = 0;
    uint64_t       m_videoFrameIdx = 0;
    HRESULT        m_lastHr = S_OK;
    std::vector<uint8_t> m_nv12Scratch;
    std::vector<std::thread> m_nv12Workers;
    std::vector<int>   m_nv12WorkerY0;
    std::vector<int>   m_nv12WorkerY1;
    std::mutex         m_nv12Mtx;
    std::condition_variable m_nv12CvWork;
    std::condition_variable m_nv12CvDone;
    bool               m_nv12Stop = false;
    uint64_t           m_nv12JobGen = 0;
    int                m_nv12JobsPending = 0;
    const uint8_t*     m_curBgra = nullptr;
    int                m_curStride = 0;
    uint8_t*           m_curYPlane = nullptr;
    uint8_t*           m_curUvPlane = nullptr;

    HRESULT(WINAPI* m_fnShutdown)() = nullptr;
    HRESULT(WINAPI* m_fnCreateType)(IMFMediaType**) = nullptr;
    HRESULT(WINAPI* m_fnCreateSample)(IMFSample**) = nullptr;
    HRESULT(WINAPI* m_fnCreateBuffer)(DWORD, IMFMediaBuffer**) = nullptr;
    HRESULT(WINAPI* m_fnCreateAttribs)(IMFAttributes**, UINT32) = nullptr;
};

// ----------------------------------------------------------------------------
// Escritor de video por pipe hacia ffmpeg.exe (H.264 alta calidad + AAC/FLAC/Copy)
// ----------------------------------------------------------------------------
class FfmpegVideoWriter {
public:
    ~FfmpegVideoWriter() { Close(false); }

    bool Open(const std::wstring& ffmpegExe, const VideoExportConfig& cfg,
              FfmpegHwKind hwKind, int width, int height, const std::wstring& audioInputPath, std::wstring& outErr) {
        Close(false);
        if (ffmpegExe.empty()) {
            outErr = (GetCurrentLang() == UiLang::EN) ? L"ffmpeg.exe was not found." : L"No se encontr\u00F3 ffmpeg.exe.";
            return false;
        }

        FfmpegHwKind effHw = cfg.useGpuAccel ? hwKind : FfmpegHwKind::CpuX264;
        std::wstring videoArgs;
        if (effHw == FfmpegHwKind::Nvenc) {
            const wchar_t* nvPre = (cfg.quality == ExportQuality::High) ? L"p5" : ((cfg.quality == ExportQuality::Balanced) ? L"p4" : L"p2");
            const wchar_t* nvCq  = (cfg.quality == ExportQuality::High) ? L"17" : ((cfg.quality == ExportQuality::Balanced) ? L"20" : L"24");
            videoArgs = std::wstring(L"-c:v h264_nvenc -preset ") + nvPre + L" -rc vbr -cq " + nvCq + L" -b:v 0 -pix_fmt yuv420p";
        } else if (effHw == FfmpegHwKind::Amf) {
            const wchar_t* amfQ  = (cfg.quality == ExportQuality::High) ? L"quality" : ((cfg.quality == ExportQuality::Balanced) ? L"balanced" : L"speed");
            const wchar_t* amfQp = (cfg.quality == ExportQuality::High) ? L"18" : ((cfg.quality == ExportQuality::Balanced) ? L"21" : L"24");
            videoArgs = std::wstring(L"-c:v h264_amf -quality ") + amfQ + L" -rc cqp -qp_i " + amfQp + L" -qp_p " + amfQp + L" -pix_fmt yuv420p";
        } else if (effHw == FfmpegHwKind::Qsv) {
            const wchar_t* qPre  = (cfg.quality == ExportQuality::High) ? L"medium" : ((cfg.quality == ExportQuality::Balanced) ? L"fast" : L"veryfast");
            const wchar_t* qQual = (cfg.quality == ExportQuality::High) ? L"18" : ((cfg.quality == ExportQuality::Balanced) ? L"21" : L"24");
            videoArgs = std::wstring(L"-c:v h264_qsv -preset ") + qPre + L" -global_quality " + qQual + L" -pix_fmt nv12";
        } else if (effHw == FfmpegHwKind::MediaFoundation) {
            const wchar_t* mfQual = (cfg.quality == ExportQuality::High) ? L"88" : ((cfg.quality == ExportQuality::Balanced) ? L"76" : L"65");
            videoArgs = std::wstring(L"-c:v h264_mf -rate_control quality -quality ") + mfQual + L" -pix_fmt nv12";
        } else {
            const wchar_t* xPre = (cfg.quality == ExportQuality::High) ? L"fast" : ((cfg.quality == ExportQuality::Balanced) ? L"veryfast" : L"superfast");
            const wchar_t* xCrf = (cfg.quality == ExportQuality::High) ? L"17" : ((cfg.quality == ExportQuality::Balanced) ? L"19" : L"22");
            videoArgs = std::wstring(L"-c:v libx264 -preset ") + xPre + L" -crf " + xCrf + L" -threads 0 -pix_fmt yuv420p";
        }

        bool isMkv = (cfg.engine == ExportEngineKind::FfmpegMkv);
        std::wstring audioArgs;
        if (cfg.audioMode == ExportAudioMode::OriginalCopy) {
            audioArgs = L"-map 0:v:0 -map 1:a:0 -c:a copy";
        } else if (isMkv) {
            audioArgs = (cfg.audioMode == ExportAudioMode::Surround51)
                ? L"-map 0:v:0 -map 1:a:0 -af \"aformat=channel_layouts=5.1\" -c:a flac -compression_level 5"
                : L"-map 0:v:0 -map 1:a:0 -c:a flac -compression_level 5";
        } else if (cfg.audioMode == ExportAudioMode::Surround51) {
            audioArgs = L"-map 0:v:0 -map 1:a:0 -af \"aformat=channel_layouts=5.1\" -c:a aac -aac_coder twoloop -aac_is 0 -aac_pns 0 -b:a 512k -cutoff 20000";
        } else {
            audioArgs = L"-map 0:v:0 -map 1:a:0 -c:a aac -aac_coder twoloop -aac_is 0 -aac_pns 0 -b:a 320k -cutoff 20000";
        }

        std::wstring extraMux = isMkv ? L"" : L" -movflags +faststart";

        wchar_t cmd[4096];
        std::swprintf(cmd, 4096,
            L"\"%ls\" -y -hide_banner -loglevel error "
            L"-f rawvideo -pix_fmt bgra -s %dx%d -r %d -i - "
            L"-i \"%ls\" "
            L"%ls "
            L"%ls -shortest%ls "
            L"\"%ls\"",
            ffmpegExe.c_str(),
            width, height, std::max(1, cfg.fps),
            audioInputPath.c_str(),
            audioArgs.c_str(),
            videoArgs.c_str(), extraMux.c_str(),
            cfg.outputPath.c_str());

        SECURITY_ATTRIBUTES sa{};
        sa.nLength        = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE hInRead = NULL, hInWrite = NULL;
        HANDLE hErrRead = NULL, hErrWrite = NULL;
        if (!CreatePipe(&hInRead, &hInWrite, &sa, 16 * 1024 * 1024) ||
            !CreatePipe(&hErrRead, &hErrWrite, &sa, 64 * 1024)) {
            if (hInRead)  CloseHandle(hInRead);
            if (hInWrite) CloseHandle(hInWrite);
            if (hErrRead) CloseHandle(hErrRead);
            if (hErrWrite)CloseHandle(hErrWrite);
            outErr = L"Could not create pipes for FFmpeg.";
            return false;
        }
        SetHandleInformation(hInWrite, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(hErrRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb          = sizeof(si);
        si.dwFlags     = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdInput   = hInRead;
        si.hStdOutput  = hErrWrite;
        si.hStdError   = hErrWrite;

        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
        CloseHandle(hInRead);
        CloseHandle(hErrWrite);

        if (!ok) {
            CloseHandle(hInWrite);
            CloseHandle(hErrRead);
            outErr = (GetCurrentLang() == UiLang::EN) ? L"Failed to start ffmpeg.exe." : L"No se pudo iniciar ffmpeg.exe.";
            return false;
        }

        m_hProcess  = pi.hProcess;
        CloseHandle(pi.hThread);
        m_hInWrite  = hInWrite;
        m_hErrRead  = hErrRead;
        m_width     = width;
        m_height    = height;
        m_stderrTail.clear();

        m_errThread = std::thread([this]() {
            char buf[512];
            DWORD rd = 0;
            while (ReadFile(m_hErrRead, buf, sizeof(buf), &rd, NULL) && rd > 0) {
                std::lock_guard<std::mutex> lk(m_errMtx);
                m_stderrTail.append(buf, buf + rd);
                if (m_stderrTail.size() > 2048) {
                    m_stderrTail.erase(0, m_stderrTail.size() - 2048);
                }
            }
        });

        return true;
    }

    bool WriteFrameBgra(const uint8_t* bgra, int strideBytes) {
        if (!m_hInWrite || !bgra) return false;
        const size_t rowBytes = static_cast<size_t>(m_width) * 4ULL;
        auto WriteBytes = [&](const uint8_t* ptr, size_t len) -> bool {
            size_t sent = 0;
            while (sent < len) {
                DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - sent, 1024 * 1024));
                DWORD wr = 0;
                if (!WriteFile(m_hInWrite, ptr + sent, chunk, &wr, NULL) || wr == 0) return false;
                sent += wr;
            }
            return true;
        };

        if (static_cast<size_t>(strideBytes) == rowBytes) {
            return WriteBytes(bgra, rowBytes * static_cast<size_t>(m_height));
        }
        for (int y = 0; y < m_height; ++y) {
            if (!WriteBytes(bgra + static_cast<size_t>(y) * static_cast<size_t>(strideBytes), rowBytes)) {
                return false;
            }
        }
        return true;
    }

    bool Finalize(std::wstring& outErr) {
        if (m_hInWrite) { CloseHandle(m_hInWrite); m_hInWrite = NULL; }
        DWORD exitCode = 1;
        if (m_hProcess) {
            WaitForSingleObject(m_hProcess, INFINITE);
            GetExitCodeProcess(m_hProcess, &exitCode);
            CloseHandle(m_hProcess);
            m_hProcess = NULL;
        }
        if (m_errThread.joinable()) m_errThread.join();
        if (m_hErrRead) { CloseHandle(m_hErrRead); m_hErrRead = NULL; }

        if (exitCode != 0) {
            std::string tail;
            {
                std::lock_guard<std::mutex> lk(m_errMtx);
                tail = m_stderrTail;
            }
            outErr = tail.empty()
                ? L"FFmpeg returned a non-zero exit code."
                : MediaArtInternal::Utf8ToWideLocal(tail.c_str());
            return false;
        }
        return true;
    }

    std::wstring DrainAndGetStderr() {
        if (m_hInWrite) { CloseHandle(m_hInWrite); m_hInWrite = NULL; }
        if (m_hProcess) {
            WaitForSingleObject(m_hProcess, 2000);
            CloseHandle(m_hProcess);
            m_hProcess = NULL;
        }
        if (m_errThread.joinable()) m_errThread.join();
        if (m_hErrRead) { CloseHandle(m_hErrRead); m_hErrRead = NULL; }
        std::string tail;
        {
            std::lock_guard<std::mutex> lk(m_errMtx);
            tail = m_stderrTail;
        }
        return MediaArtInternal::Utf8ToWideLocal(tail.c_str());
    }

    void Close(bool terminateIfRunning) {
        if (m_hInWrite) { CloseHandle(m_hInWrite); m_hInWrite = NULL; }
        if (m_hProcess) {
            if (terminateIfRunning) TerminateProcess(m_hProcess, 1);
            WaitForSingleObject(m_hProcess, terminateIfRunning ? 3000 : INFINITE);
            CloseHandle(m_hProcess);
            m_hProcess = NULL;
        }
        if (m_errThread.joinable()) m_errThread.join();
        if (m_hErrRead) { CloseHandle(m_hErrRead); m_hErrRead = NULL; }
    }

private:
    HANDLE       m_hProcess = NULL;
    HANDLE       m_hInWrite = NULL;
    HANDLE       m_hErrRead = NULL;
    std::thread  m_errThread;
    std::mutex   m_errMtx;
    std::string  m_stderrTail;
    int          m_width  = 0;
    int          m_height = 0;
};

// ----------------------------------------------------------------------------
// Compositor Direct2D Broadcast Offline (GPU Direct3D 11 + respaldo WIC CPU)
// ----------------------------------------------------------------------------
class OffscreenBroadcastRenderer {
public:
    ~OffscreenBroadcastRenderer() { Shutdown(); }

    bool IsGpuAccelerated() const { return m_gpuMode; }

    bool Init(int width, int height, const ExportHostContext& host, const VideoExportConfig& cfg, std::wstring& outErr) {
        Shutdown();
        m_width  = width;
        m_height = height;

        // Auto-escala DPI para mantener el mismo nivel de nitidez en 480p, 720p, 1080p, 1440p y 4K 2160p
        float shortSide = static_cast<float>(std::min(width, height));
        m_dpi = 96.0f * std::clamp(shortSide / 620.0f, 0.75f, 3.60f);
        m_dipW = static_cast<float>(width)  * (96.0f / m_dpi);
        m_dipH = static_cast<float>(height) * (96.0f / m_dpi);

        if (cfg.useGpuAccel && TryInitGpuD3D11(width, height)) {
            m_gpuMode = true;
        } else {
            ReleaseGpuOnly();
            m_gpuMode = false;

            HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory_M360, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_IWICImagingFactory_M360, reinterpret_cast<void**>(&m_pWicFactory));
            if (FAILED(hr) || !m_pWicFactory) {
                outErr = L"Could not create WIC Imaging Factory.";
                return false;
            }

            hr = m_pWicFactory->CreateBitmap(static_cast<UINT>(width), static_cast<UINT>(height),
                                             GUID_WICPixelFormat32bppPBGRA_M360, WICBitmapCacheOnDemand, &m_pBitmap);
            if (FAILED(hr) || !m_pBitmap) {
                outErr = L"Could not create offscreen WIC bitmap.";
                return false;
            }

            hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_ID2D1Factory_Exp,
                                   nullptr, reinterpret_cast<void**>(&m_pD2dFactory));
            if (FAILED(hr) || !m_pD2dFactory) {
                outErr = L"Could not initialize Direct2D factory.";
                return false;
            }

            D2D1_RENDER_TARGET_PROPERTIES rtProps{};
            rtProps.type                  = D2D1_RENDER_TARGET_TYPE_DEFAULT;
            rtProps.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
            rtProps.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            rtProps.dpiX                  = m_dpi;
            rtProps.dpiY                  = m_dpi;
            rtProps.usage                 = D2D1_RENDER_TARGET_USAGE_NONE;
            rtProps.minLevel              = D2D1_FEATURE_LEVEL_DEFAULT;

            hr = m_pD2dFactory->CreateWicBitmapRenderTarget(m_pBitmap, &rtProps, &m_pRT);
            if (FAILED(hr) || !m_pRT) {
                outErr = L"Could not create WIC Direct2D render target.";
                return false;
            }
            m_pRT->SetDpi(m_dpi, m_dpi);
        }

        D2D1_COLOR_F white{ 1.0f, 1.0f, 1.0f, 1.0f };
        HRESULT hr = m_pRT->CreateSolidColorBrush(&white, nullptr, &m_pBrush);
        if (FAILED(hr) || !m_pBrush) {
            outErr = L"Could not create Direct2D brush.";
            return false;
        }

        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory_Exp,
                                 reinterpret_cast<IUnknown**>(&m_pDWriteFactory));
        if (FAILED(hr) || !m_pDWriteFactory) {
            outErr = L"Could not create DirectWrite factory.";
            return false;
        }

        auto MkFmt = [&](DWRITE_FONT_WEIGHT w, float sz, DWRITE_TEXT_ALIGNMENT al, IDWriteTextFormat** outF) {
            if (SUCCEEDED(m_pDWriteFactory->CreateTextFormat(L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                                             DWRITE_FONT_STRETCH_NORMAL, sz, L"", outF)) && *outF) {
                (*outF)->SetTextAlignment(al);
                (*outF)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                (*outF)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                IDWriteInlineObject* ell = nullptr;
                if (SUCCEEDED(m_pDWriteFactory->CreateEllipsisTrimmingSign(*outF, &ell)) && ell) {
                    (*outF)->SetTrimming(&trim, ell);
                    ell->Release();
                }
            }
        };
        MkFmt(DWRITE_FONT_WEIGHT_BOLD,      15.5f, DWRITE_TEXT_ALIGNMENT_LEADING,  &m_pFmtTitle);
        MkFmt(DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.5f, DWRITE_TEXT_ALIGNMENT_LEADING,  &m_pFmtSub);
        MkFmt(DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f, DWRITE_TEXT_ALIGNMENT_TRAILING, &m_pFmtBrand);
        MkFmt(DWRITE_FONT_WEIGHT_BOLD,      10.5f, DWRITE_TEXT_ALIGNMENT_CENTER,   &m_pFmtCenter);
        MkFmt(DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f, DWRITE_TEXT_ALIGNMENT_CENTER,   &m_pFmtLyrics);

        if (!m_pFmtTitle || !m_pFmtSub || !m_pFmtBrand || !m_pFmtCenter || !m_pFmtLyrics) {
            outErr = L"Could not create export typography formats.";
            return false;
        }

        // Decodificar caratula una sola vez en un ID2D1Bitmap
        if (!host.coverBytes.empty()) {
            DecodedArtworkPbgra art{};
            if (DecodeImageBytesWic(host.coverBytes.data(), host.coverBytes.size(), art, 512) &&
                art.width > 0 && art.height > 0 && !art.pixels.empty()) {
                D2D1_BITMAP_PROPERTIES bp{};
                bp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
                bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
                bp.dpiX = 96.0f;
                bp.dpiY = 96.0f;
                m_pRT->CreateBitmap(D2D1_SIZE_U{ art.width, art.height },
                                    art.pixels.data(), art.width * 4u, &bp, &m_pCoverBmp);
            }
        }

        // Configurar camara inicial del visualizador offline
        float initYaw = host.camYawDeg, initPitch = host.camPitchDeg, initZoom = host.camZoom;
        if (cfg.cameraPreset == ExportCameraPreset::Isometric)      { initYaw = -22.0f; initPitch = 18.0f; initZoom = 1.0f; }
        else if (cfg.cameraPreset == ExportCameraPreset::Front)     { initYaw = 0.0f;   initPitch = 6.0f;  initZoom = 1.0f; }
        else if (cfg.cameraPreset == ExportCameraPreset::Elevated)  { initYaw = 35.0f;  initPitch = 34.0f; initZoom = 1.05f; }
        else if (cfg.cameraPreset == ExportCameraPreset::SlowOrbit) { initYaw = -22.0f; initPitch = 20.0f; initZoom = 1.0f; }
        m_baseCamYaw   = initYaw;
        m_baseCamPitch = initPitch;
        m_baseCamZoom  = initZoom;
        m_vis.SetCameraImmediate(initYaw, initPitch, initZoom);
        m_vis.ResetTrails();

        return true;
    }

    bool RenderAndCopyFrame(const ExportHostContext& host, const ExportTimelineData& tl,
                            const VideoExportConfig& cfg, uint64_t frameIdx, uint64_t totalFrames,
                            std::vector<uint8_t>& dstBgraBuf, bool& outHasFrame, std::wstring& outErr) {
        outHasFrame = false;
        if (!m_pRT || !m_pBrush || (!m_gpuMode && !m_pBitmap)) {
            outErr = L"Offscreen renderer is not initialized.";
            return false;
        }
        const ExportFrameSample& fs = tl.frames[static_cast<size_t>(frameIdx)];

        double curSec   = static_cast<double>(frameIdx) / static_cast<double>(std::max(1, cfg.fps));
        double totalSec = (tl.totalSamples > 0 && tl.sampleRate > 0)
            ? (static_cast<double>(tl.totalSamples) / static_cast<double>(tl.sampleRate))
            : (static_cast<double>(totalFrames) / static_cast<double>(std::max(1, cfg.fps)));
        double prog01   = (totalFrames > 1)
            ? std::clamp<double>(static_cast<double>(frameIdx) / static_cast<double>(totalFrames - 1), 0.0, 1.0)
            : 0.0;

        if (cfg.cameraPreset == ExportCameraPreset::SlowOrbit) {
            float orbitYaw = Direct2DVisualizer::NormalizeYawDeg(m_baseCamYaw + static_cast<float>(curSec * 10.0));
            m_vis.SetCameraImmediate(orbitYaw, m_baseCamPitch, m_baseCamZoom);
        }

        VisualizerFrameInput vin{};
        for (int i = 0; i < 14; ++i) {
            vin.vals[i]     = fs.vals[i];
            vin.peakHold[i] = fs.peakHold[i];
        }
        for (int c = 0; c < 12; ++c) {
            vin.muteState[c] = host.muteState[c];
            vin.soloState[c] = host.soloState[c];
            if (vin.soloState[c]) vin.anySolo = true;
        }
        vin.layoutMode            = host.layoutMode;
        vin.activeProf            = tl.resolvedProfile;
        vin.rawCh                 = host.rawChannels;
        vin.headYaw               = host.bypassVirt ? 0.0f : host.headYawDeg;
        vin.dpi                   = m_dpi;
        vin.bypassVirtualization  = host.bypassVirt;
        vin.spatialAudioActive    = false;
        vin.useWindowsSpatializer = false;
        vin.activeBusCh           = 2;
        vin.isPlaying             = true;
        vin.hasJocRoom            = (fs.hasRoom != 0);
        vin.showObjectIds         = host.showObjectIds;
        vin.isAdmNativeRoom       = tl.isAdmNative;
        vin.showRoom3D            = cfg.showRoom3D;
        vin.showRadar             = cfg.showRadar;
        vin.showMeters            = cfg.showMeters;
        vin.broadcastMode         = true;
        vin.portraitLayout        = (cfg.aspect == ExportAspect::Portrait9x16);
        vin.labels                = &host.visLabels;
        vin.getSpeakerAngle       = host.getSpeakerAngle;
        vin.isChannelActiveInProfile = host.isChannelActiveInProfile;
        vin.getProfileDisplayName = host.getProfileDisplayName;

        int objCount = std::min<int>(static_cast<int>(fs.objCount), MAX_VISUAL_OBJECTS);
        vin.visObjectCount = objCount;
        for (int o = 0; o < objCount; ++o) {
            const ExportObjSlot& s = tl.objects[static_cast<size_t>(fs.objOffset) + static_cast<size_t>(o)];
            vin.visObjects[o] = VisualObjectSlot{ s.id, s.x, s.y, s.z, s.size, true, s.level };
        }

        // Buscar linea activa de letra sincronizada .lrc si aplica
        std::wstring activeLyric;
        if (cfg.showLyrics && host.lyricsDoc.isSynced && !host.lyricsDoc.lines.empty()) {
            double adjSec = curSec - host.lyricsOffsetSec;
            int foundIdx = -1;
            for (int i = 0; i < static_cast<int>(host.lyricsDoc.lines.size()); ++i) {
                const auto& ln = host.lyricsDoc.lines[i];
                if (ln.timeSec >= 0.0 && ln.timeSec <= adjSec) foundIdx = i;
                else if (ln.timeSec > adjSec) break;
            }
            if (foundIdx >= 0 && !host.lyricsDoc.lines[foundIdx].isEmptySpacer) {
                activeLyric = host.lyricsDoc.lines[foundIdx].text;
            }
        }

        auto MkCol = [](int r, int g, int b, float a = 1.0f) -> D2D1_COLOR_F {
            return D2D1_COLOR_F{ r / 255.0f, g / 255.0f, b / 255.0f, a };
        };
        auto SetCol = [&](const D2D1_COLOR_F& c) { m_pBrush->SetColor(&c); };

        m_pRT->BeginDraw();
        m_pRT->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_pRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);

        D2D1_COLOR_F bg = MkCol(15, 18, 24, 1.0f);
        m_pRT->Clear(&bg);

        float pad = 14.0f;
        float topAreaY = pad * 0.5f;
        float botAreaH = pad * 0.5f;
        bool isPort = (cfg.aspect == ExportAspect::Portrait9x16);
        const wchar_t* brandTop = L"Monitor 360 v1.0.0 \u00B7 Rib\u00E9nD\u00EDaz232";
        const wchar_t* brandUrl = L"github.com/RibenDiaz232";

        // 1. Encabezado broadcast completo O barra compacta con firma siempre visible
        if (cfg.showBranding) {
            float hdrH = isPort ? 72.0f : 56.0f;
            D2D1_ROUNDED_RECT hdrBox{ { pad, pad * 0.6f, m_dipW - pad, pad * 0.6f + hdrH }, 8.0f, 8.0f };
            SetCol(MkCol(22, 26, 34, 0.94f));
            m_pRT->FillRoundedRectangle(&hdrBox, m_pBrush);
            SetCol(MkCol(62, 74, 94, 0.70f));
            m_pRT->DrawRoundedRectangle(&hdrBox, m_pBrush, 1.0f, nullptr);

            float textLeft = pad + 14.0f;
            if (m_pCoverBmp) {
                float artSide = hdrH - 10.0f;
                float artX = pad + 6.0f;
                float artY = pad * 0.6f + 5.0f;
                D2D1_ROUNDED_RECT artRr{ { artX, artY, artX + artSide, artY + artSide }, 6.0f, 6.0f };
                D2D1_RECT_F artDst{ artX, artY, artX + artSide, artY + artSide };
                m_pRT->DrawBitmap(m_pCoverBmp, &artDst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
                SetCol(MkCol(72, 86, 108, 0.75f));
                m_pRT->DrawRoundedRectangle(&artRr, m_pBrush, 0.9f, nullptr);
                textLeft = artX + artSide + 12.0f;
            }
            float textTop = pad * 0.6f + 5.0f;
            float brandColW = isPort ? 0.0f : 230.0f;
            float textRight = m_dipW - pad - 12.0f - brandColW;

            std::wstring titleLine = host.trackTitle.empty() ? L"Monitor 360" : host.trackTitle;
            SetCol(MkCol(238, 244, 252, 0.98f));
            D2D1_RECT_F tRc{ textLeft, textTop + 1.0f, textRight, textTop + (isPort ? 22.0f : 24.0f) };
            m_pRT->DrawText(titleLine.c_str(), static_cast<UINT32>(titleLine.size()), m_pFmtTitle, &tRc, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

            std::wstring subLine;
            if (!host.trackArtistAlbum.empty() && !host.formatBadge.empty()) {
                subLine = host.trackArtistAlbum + L"  \u00B7  " + host.formatBadge;
            } else if (!host.trackArtistAlbum.empty()) {
                subLine = host.trackArtistAlbum;
            } else {
                subLine = host.formatBadge;
            }
            SetCol(MkCol(145, 212, 240, 0.92f));
            D2D1_RECT_F sRc{ textLeft, textTop + (isPort ? 22.0f : 25.0f), textRight, textTop + (isPort ? 41.0f : 44.0f) };
            m_pRT->DrawText(subLine.c_str(), static_cast<UINT32>(subLine.size()), m_pFmtSub, &sRc, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

            if (isPort) {
                std::wstring pBrand = std::wstring(brandTop) + L"  \u00B7  " + brandUrl;
                SetCol(MkCol(160, 174, 196, 0.88f));
                D2D1_RECT_F bRc{ textLeft, textTop + 42.0f, textRight, textTop + 60.0f };
                m_pRT->DrawText(pBrand.c_str(), static_cast<UINT32>(pBrand.size()), m_pFmtSub, &bRc, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            } else {
                SetCol(MkCol(200, 212, 228, 0.92f));
                D2D1_RECT_F bRc1{ textRight + 8.0f, textTop + 4.0f, m_dipW - pad - 10.0f, textTop + 24.0f };
                m_pRT->DrawText(brandTop, static_cast<UINT32>(std::wcslen(brandTop)), m_pFmtBrand, &bRc1, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                SetCol(MkCol(115, 195, 255, 0.86f));
                D2D1_RECT_F bRc2{ textRight + 8.0f, textTop + 25.0f, m_dipW - pad - 10.0f, textTop + 44.0f };
                m_pRT->DrawText(brandUrl, static_cast<UINT32>(std::wcslen(brandUrl)), m_pFmtBrand, &bRc2, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }

            topAreaY = pad * 0.6f + hdrH + 6.0f;

            // 2. Pie con barra de progreso del audio en curso
            float footH = 30.0f;
            float footTop = m_dipH - pad * 0.6f - footH;
            D2D1_ROUNDED_RECT footBox{ { pad, footTop, m_dipW - pad, footTop + footH }, 6.0f, 6.0f };
            SetCol(MkCol(22, 26, 34, 0.94f));
            m_pRT->FillRoundedRectangle(&footBox, m_pBrush);

            wchar_t tCur[16], tTot[16], tCombined[40];
            FormatMmSs(curSec, tCur, 16);
            FormatMmSs(totalSec, tTot, 16);
            std::swprintf(tCombined, 40, L"%ls / %ls", tCur, tTot);

            float barL = pad + 14.0f;
            float timeW = 104.0f;
            float barR = m_dipW - pad - timeW - 14.0f;
            float barMidY = footTop + footH * 0.5f;

            D2D1_ROUNDED_RECT trkRr{ { barL, barMidY - 3.0f, barR, barMidY + 3.0f }, 3.0f, 3.0f };
            SetCol(MkCol(44, 52, 66, 0.95f));
            m_pRT->FillRoundedRectangle(&trkRr, m_pBrush);

            float fillR = barL + static_cast<float>(prog01) * std::max<float>(4.0f, barR - barL);
            D2D1_ROUNDED_RECT filRr{ { barL, barMidY - 3.0f, fillR, barMidY + 3.0f }, 3.0f, 3.0f };
            SetCol(MkCol(58, 210, 148, 0.96f));
            m_pRT->FillRoundedRectangle(&filRr, m_pBrush);

            SetCol(MkCol(235, 248, 255, 0.98f));
            D2D1_ELLIPSE knob{ { fillR, barMidY }, 5.0f, 5.0f };
            m_pRT->FillEllipse(&knob, m_pBrush);

            SetCol(MkCol(215, 224, 236, 0.95f));
            D2D1_RECT_F tmRc{ barR + 8.0f, footTop, m_dipW - pad - 10.0f, footTop + footH };
            m_pRT->DrawText(tCombined, static_cast<UINT32>(std::wcslen(tCombined)), m_pFmtBrand, &tmRc, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

            botAreaH = footH + pad * 0.6f + 6.0f;
        } else {
            // Firma de version y autoria siempre visible aunque se oculte la caratula y barra de progreso
            float sigH = 26.0f;
            float sigTop = pad * 0.5f;
            D2D1_ROUNDED_RECT sigBox{ { pad, sigTop, m_dipW - pad, sigTop + sigH }, 6.0f, 6.0f };
            SetCol(MkCol(22, 26, 34, 0.92f));
            m_pRT->FillRoundedRectangle(&sigBox, m_pBrush);
            SetCol(MkCol(62, 74, 94, 0.65f));
            m_pRT->DrawRoundedRectangle(&sigBox, m_pBrush, 0.9f, nullptr);

            if (isPort) {
                std::wstring pBrand = std::wstring(brandTop) + L"  \u00B7  " + brandUrl;
                SetCol(MkCol(200, 214, 232, 0.92f));
                D2D1_RECT_F sRc{ pad + 10.0f, sigTop, m_dipW - pad - 10.0f, sigTop + sigH };
                m_pRT->DrawText(pBrand.c_str(), static_cast<UINT32>(pBrand.size()), m_pFmtCenter, &sRc, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            } else {
                SetCol(MkCol(205, 218, 236, 0.94f));
                D2D1_RECT_F sLeft{ pad + 12.0f, sigTop, m_dipW - pad - 210.0f, sigTop + sigH };
                m_pRT->DrawText(brandTop, static_cast<UINT32>(std::wcslen(brandTop)), m_pFmtSub, &sLeft, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                SetCol(MkCol(115, 195, 255, 0.88f));
                D2D1_RECT_F sRight{ m_dipW - pad - 205.0f, sigTop, m_dipW - pad - 12.0f, sigTop + sigH };
                m_pRT->DrawText(brandUrl, static_cast<UINT32>(std::wcslen(brandUrl)), m_pFmtBrand, &sRight, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }
            topAreaY = sigTop + sigH + 5.0f;
        }

        // 3. Franja opcional de letra sincronizada (.lrc) arriba del pie (altura fija para evitar saltos)
        bool showLyricsStrip = cfg.showLyrics && host.lyricsDoc.isSynced && !host.lyricsDoc.lines.empty();
        if (showLyricsStrip) {
            float lyrH = 26.0f;
            float lyrBot = m_dipH - botAreaH;
            float lyrTop = lyrBot - lyrH;
            D2D1_ROUNDED_RECT lyrBox{ { pad, lyrTop, m_dipW - pad, lyrBot }, 6.0f, 6.0f };
            SetCol(MkCol(20, 26, 36, 0.92f));
            m_pRT->FillRoundedRectangle(&lyrBox, m_pBrush);
            D2D1_RECT_F lyrRc{ pad + 12.0f, lyrTop, m_dipW - pad - 12.0f, lyrBot };
            if (!activeLyric.empty()) {
                SetCol(MkCol(125, 230, 195, 0.98f));
                m_pRT->DrawText(activeLyric.c_str(), static_cast<UINT32>(activeLyric.size()), m_pFmtLyrics, &lyrRc, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            } else {
                SetCol(MkCol(115, 130, 152, 0.55f));
                m_pRT->DrawText(L"\u266A", 1, m_pFmtLyrics, &lyrRc, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }
            botAreaH += lyrH + 5.0f;
        }

        // 4. Panel central del visualizador Direct2D (Sala 3D / Radar / Medidores)
        D2D1_RECT_F rcVisBox{ pad * 0.5f, topAreaY, m_dipW - pad * 0.5f, std::max<float>(topAreaY + 80.0f, m_dipH - botAreaH) };
        D2D1_ROUNDED_RECT visFrame{ rcVisBox, 8.0f, 8.0f };
        SetCol(MkCol(22, 25, 32, 1.0f));
        m_pRT->FillRoundedRectangle(&visFrame, m_pBrush);
        SetCol(MkCol(54, 64, 80, 0.65f));
        m_pRT->DrawRoundedRectangle(&visFrame, m_pBrush, 1.0f, nullptr);

        double fixedDt = 1.0 / static_cast<double>(std::max(1, cfg.fps));
        m_vis.RenderOfflineToTarget(m_pD2dFactory, m_pRT, m_pBrush, rcVisBox, vin, fixedDt);

        HRESULT hr = m_pRT->EndDraw();
        if (FAILED(hr)) {
            wchar_t ebuf[96];
            std::swprintf(ebuf, 96, L"Direct2D EndDraw failed (0x%08lX).", static_cast<unsigned long>(hr));
            outErr = ebuf;
            return false;
        }

        if (m_gpuMode) {
            m_pD3dContext->CopyResource(m_pStaging[m_gpuWriteSlot], m_pGpuTex);
            if (m_hasPendingGpuFrame) {
                if (!ReadStagingSlot(1 - m_gpuWriteSlot, dstBgraBuf, outErr)) return false;
                outHasFrame = true;
            }
            m_gpuWriteSlot ^= 1;
            m_hasPendingGpuFrame = true;
            return true;
        }

        WICRect lockRc{ 0, 0, m_width, m_height };
        IWICBitmapLock* pLock = nullptr;
        hr = m_pBitmap->Lock(&lockRc, WICBitmapLockRead, &pLock);
        if (FAILED(hr) || !pLock) {
            wchar_t ebuf[96];
            std::swprintf(ebuf, 96, L"WIC Lock failed (0x%08lX).", static_cast<unsigned long>(hr));
            outErr = ebuf;
            return false;
        }

        UINT bufSz = 0, stride = 0;
        BYTE* pData = nullptr;
        bool copied = false;
        if (SUCCEEDED(pLock->GetStride(&stride)) && SUCCEEDED(pLock->GetDataPointer(&bufSz, &pData)) && pData) {
            CopyBgraRows(pData, stride, dstBgraBuf);
            copied = true;
            outHasFrame = true;
        }
        pLock->Release();
        return copied;
    }

    bool FlushPendingGpuFrame(std::vector<uint8_t>& dstBgraBuf, bool& outHasFrame, std::wstring& outErr) {
        outHasFrame = false;
        if (!m_gpuMode || !m_hasPendingGpuFrame) return true;
        if (!ReadStagingSlot(1 - m_gpuWriteSlot, dstBgraBuf, outErr)) return false;
        m_hasPendingGpuFrame = false;
        outHasFrame = true;
        return true;
    }

    void Shutdown() {
        m_vis.Shutdown();
        if (m_pCoverBmp)      { m_pCoverBmp->Release();      m_pCoverBmp = nullptr; }
        if (m_pFmtTitle)      { m_pFmtTitle->Release();      m_pFmtTitle = nullptr; }
        if (m_pFmtSub)        { m_pFmtSub->Release();        m_pFmtSub = nullptr; }
        if (m_pFmtBrand)      { m_pFmtBrand->Release();      m_pFmtBrand = nullptr; }
        if (m_pFmtCenter)     { m_pFmtCenter->Release();     m_pFmtCenter = nullptr; }
        if (m_pFmtLyrics)     { m_pFmtLyrics->Release();     m_pFmtLyrics = nullptr; }
        if (m_pDWriteFactory) { m_pDWriteFactory->Release(); m_pDWriteFactory = nullptr; }
        if (m_pBrush)         { m_pBrush->Release();         m_pBrush = nullptr; }
        if (m_pRT)            { m_pRT->Release();            m_pRT = nullptr; }
        if (m_pD2dFactory)    { m_pD2dFactory->Release();    m_pD2dFactory = nullptr; }
        ReleaseGpuOnly();
        if (m_pBitmap)        { m_pBitmap->Release();        m_pBitmap = nullptr; }
        if (m_pWicFactory)    { m_pWicFactory->Release();    m_pWicFactory = nullptr; }
        if (m_hD3D11)         { FreeLibrary(m_hD3D11);       m_hD3D11 = NULL; }
    }

private:
    void CopyBgraRows(const uint8_t* src, UINT stride, std::vector<uint8_t>& dst) const {
        const size_t rowBytes = static_cast<size_t>(m_width) * 4ULL;
        const size_t totalBytes = rowBytes * static_cast<size_t>(m_height);
        if (dst.size() < totalBytes) dst.resize(totalBytes);
        if (stride == rowBytes) {
            std::memcpy(dst.data(), src, totalBytes);
        } else {
            for (int y = 0; y < m_height; ++y) {
                std::memcpy(dst.data() + static_cast<size_t>(y) * rowBytes,
                            src + static_cast<size_t>(y) * stride,
                            rowBytes);
            }
        }
    }

    bool ReadStagingSlot(int slot, std::vector<uint8_t>& dst, std::wstring& outErr) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HRESULT hr = m_pD3dContext->Map(m_pStaging[slot], 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr) || !mapped.pData) {
            wchar_t ebuf[96];
            std::swprintf(ebuf, 96, L"D3D11 Map staging failed (0x%08lX).", static_cast<unsigned long>(hr));
            outErr = ebuf;
            return false;
        }
        CopyBgraRows(static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, dst);
        m_pD3dContext->Unmap(m_pStaging[slot], 0);
        return true;
    }

    void ReleaseGpuOnly() {
        m_hasPendingGpuFrame = false;
        m_gpuWriteSlot = 0;
        if (m_pTargetBmp)   { m_pTargetBmp->Release();   m_pTargetBmp = nullptr; }
        if (m_pD2dCtx)      { m_pD2dCtx->Release();      m_pD2dCtx = nullptr; }
        if (m_pD2dDevice)   { m_pD2dDevice->Release();   m_pD2dDevice = nullptr; }
        if (m_pD2dFactory1) { m_pD2dFactory1->Release(); m_pD2dFactory1 = nullptr; }
        if (m_pStaging[0])  { m_pStaging[0]->Release();  m_pStaging[0] = nullptr; }
        if (m_pStaging[1])  { m_pStaging[1]->Release();  m_pStaging[1] = nullptr; }
        if (m_pGpuTex)      { m_pGpuTex->Release();      m_pGpuTex = nullptr; }
        if (m_pD3dContext)  { m_pD3dContext->Release();  m_pD3dContext = nullptr; }
        if (m_pD3dDevice)   { m_pD3dDevice->Release();   m_pD3dDevice = nullptr; }
    }

    bool TryInitGpuD3D11(int width, int height) {
        if (!m_hD3D11) m_hD3D11 = LoadLibraryW(L"d3d11.dll");
        if (!m_hD3D11) return false;
        using FnD3D11Create = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
            const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
        auto fnCreate = reinterpret_cast<FnD3D11Create>(reinterpret_cast<void*>(GetProcAddress(m_hD3D11, "D3D11CreateDevice")));
        if (!fnCreate) return false;

        const D3D_FEATURE_LEVEL levels[] = {
            D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
        };
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = fnCreate(nullptr, D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
                              levels, 4, D3D11_SDK_VERSION, &m_pD3dDevice, nullptr, &m_pD3dContext);
        if (hr == E_INVALIDARG) {
            hr = fnCreate(nullptr, D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
                          &levels[1], 3, D3D11_SDK_VERSION, &m_pD3dDevice, nullptr, &m_pD3dContext);
        }
        if (FAILED(hr) || !m_pD3dDevice || !m_pD3dContext) return false;

        hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_ID2D1Factory1_Exp,
                               nullptr, reinterpret_cast<void**>(&m_pD2dFactory1));
        if (FAILED(hr) || !m_pD2dFactory1) return false;

        IDXGIDevice* pDxgiDev = nullptr;
        hr = m_pD3dDevice->QueryInterface(kIID_IDXGIDevice_Exp, reinterpret_cast<void**>(&pDxgiDev));
        if (FAILED(hr) || !pDxgiDev) return false;

        hr = m_pD2dFactory1->CreateDevice(pDxgiDev, &m_pD2dDevice);
        pDxgiDev->Release();
        if (FAILED(hr) || !m_pD2dDevice) return false;

        hr = m_pD2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_ENABLE_MULTITHREADED_OPTIMIZATIONS, &m_pD2dCtx);
        if (FAILED(hr) || !m_pD2dCtx) return false;

        D3D11_TEXTURE2D_DESC td{};
        td.Width            = static_cast<UINT>(width);
        td.Height           = static_cast<UINT>(height);
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.SampleDesc.Quality = 0;
        td.Usage            = D3D11_USAGE_DEFAULT;
        td.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = m_pD3dDevice->CreateTexture2D(&td, nullptr, &m_pGpuTex);
        if (FAILED(hr) || !m_pGpuTex) return false;

        D3D11_TEXTURE2D_DESC sd = td;
        sd.Usage          = D3D11_USAGE_STAGING;
        sd.BindFlags      = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m_pD3dDevice->CreateTexture2D(&sd, nullptr, &m_pStaging[0])) ||
            FAILED(m_pD3dDevice->CreateTexture2D(&sd, nullptr, &m_pStaging[1]))) {
            return false;
        }

        IDXGISurface* pSurf = nullptr;
        hr = m_pGpuTex->QueryInterface(kIID_IDXGISurface_Exp, reinterpret_cast<void**>(&pSurf));
        if (FAILED(hr) || !pSurf) return false;

        D2D1_BITMAP_PROPERTIES1 bp1{};
        bp1.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
        bp1.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        bp1.dpiX                  = m_dpi;
        bp1.dpiY                  = m_dpi;
        bp1.bitmapOptions         = static_cast<D2D1_BITMAP_OPTIONS>(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
        bp1.colorContext          = nullptr;
        hr = m_pD2dCtx->CreateBitmapFromDxgiSurface(pSurf, &bp1, &m_pTargetBmp);
        pSurf->Release();
        if (FAILED(hr) || !m_pTargetBmp) return false;

        m_pD2dCtx->SetTarget(m_pTargetBmp);
        m_pD2dFactory = m_pD2dFactory1;
        m_pD2dFactory->AddRef();
        m_pRT = m_pD2dCtx;
        m_pRT->AddRef();
        m_pRT->SetDpi(m_dpi, m_dpi);
        return true;
    }

    int                    m_width  = 0;
    int                    m_height = 0;
    float                  m_dpi    = 96.0f;
    float                  m_dipW   = 1280.0f;
    float                  m_dipH   = 720.0f;
    float                  m_baseCamYaw   = -22.0f;
    float                  m_baseCamPitch = 18.0f;
    float                  m_baseCamZoom  = 1.0f;
    bool                   m_gpuMode      = false;
    int                    m_gpuWriteSlot = 0;
    bool                   m_hasPendingGpuFrame = false;
    HMODULE                m_hD3D11       = NULL;
    ID3D11Device*          m_pD3dDevice   = nullptr;
    ID3D11DeviceContext*   m_pD3dContext  = nullptr;
    ID3D11Texture2D*       m_pGpuTex      = nullptr;
    ID3D11Texture2D*       m_pStaging[2]  = { nullptr, nullptr };
    ID2D1Factory1*         m_pD2dFactory1 = nullptr;
    ID2D1Device*           m_pD2dDevice   = nullptr;
    ID2D1DeviceContext*    m_pD2dCtx      = nullptr;
    ID2D1Bitmap1*          m_pTargetBmp   = nullptr;
    IWICImagingFactory*    m_pWicFactory    = nullptr;
    IWICBitmap*            m_pBitmap        = nullptr;
    ID2D1Factory*          m_pD2dFactory    = nullptr;
    ID2D1RenderTarget*     m_pRT            = nullptr;
    ID2D1SolidColorBrush*  m_pBrush         = nullptr;
    IDWriteFactory*        m_pDWriteFactory = nullptr;
    IDWriteTextFormat*     m_pFmtTitle      = nullptr;
    IDWriteTextFormat*     m_pFmtSub        = nullptr;
    IDWriteTextFormat*     m_pFmtBrand      = nullptr;
    IDWriteTextFormat*     m_pFmtCenter     = nullptr;
    IDWriteTextFormat*     m_pFmtLyrics     = nullptr;
    ID2D1Bitmap*           m_pCoverBmp      = nullptr;
    Direct2DVisualizer     m_vis;
};

// ----------------------------------------------------------------------------
// Ejecutor completo del exportador (Extraccion offline + Compresor Video/Audio)
// ----------------------------------------------------------------------------
static constexpr UINT WM_APP_EXP_PROGRESS = WM_APP + 50;
static constexpr UINT WM_APP_EXP_DONE     = WM_APP + 51;

struct ExportProgressPayload {
    double       percent = 0.0;
    std::wstring status;
    bool         success = false;
    std::wstring errorMsg;
};

struct ExportModalState {
    HWND              hwndDlg     = NULL;
    HWND              hOwnerMain  = NULL;
    UINT              dpi         = 96;
    ExportHostContext host{};
    VideoExportConfig cfg{};
    bool              hasFfmpeg   = false;
    FfmpegHwKind      hwKind      = FfmpegHwKind::CpuX264;
    std::wstring      ffmpegPath;
    std::wstring      baseTrackDir;
    std::wstring      baseTrackStem;
    bool              pathEditedByUser = false;
    bool              mainWindowHidden = false;

    std::atomic<bool> isRunning{ false };
    std::atomic<bool> cancelFlag{ false };
    std::atomic<bool> pauseFlag{ false };
    std::mutex        pauseMtx;
    std::condition_variable pauseCv;
    bool              finishedSuccess = false;
    std::thread       worker;

    HFONT hFontReg  = NULL;
    HFONT hFontBold = NULL;
    HFONT hFontSmall= NULL;

    HWND hComboAspect = NULL, hComboRes = NULL, hComboFps = NULL, hComboQual = NULL;
    HWND hChkRoom3D = NULL, hChkRadar = NULL, hChkMeters = NULL, hChkBrand = NULL, hChkLyrics = NULL, hChkGpu = NULL;
    HWND hComboObjMode = NULL, hComboCamera = NULL, hComboAudio = NULL, hComboBinEngine = NULL, hComboEngine = NULL;
    HWND hEditOut = NULL, hBtnBrowse = NULL, hLblSummary = NULL;
    HWND hProgress = NULL, hLblStatus = NULL;
    HWND hBtnStart = NULL, hBtnPause = NULL, hBtnOpenFolder = NULL, hBtnCancel = NULL;
};

inline int ExpScale(int v, UINT dpi) {
    return MulDiv(v, static_cast<int>(dpi), 96);
}

inline void BuildDefaultOutputPath(ExportModalState* st) {
    if (!st) return;
    std::wstring dir = st->baseTrackDir;
    if (dir.empty()) {
        wchar_t docs[MAX_PATH] = L"";
        if (GetCurrentDirectoryW(MAX_PATH, docs) > 0) dir = std::wstring(docs) + L"\\";
    }
    std::wstring stem = st->baseTrackStem.empty() ? L"Monitor360_Video" : st->baseTrackStem;
    const wchar_t* aspTag = (st->cfg.aspect == ExportAspect::Portrait9x16) ? L"_9x16" : L"_16x9";
    const wchar_t* ext    = (st->cfg.engine == ExportEngineKind::FfmpegMkv) ? L".mkv" : L".mp4";
    st->cfg.outputPath = dir + stem + L"_Monitor360" + aspTag + ext;
}

inline void UpdateExportExtensionOnly(ExportModalState* st) {
    if (!st || st->cfg.outputPath.empty()) return;
    const wchar_t* wantExt = (st->cfg.engine == ExportEngineKind::FfmpegMkv) ? L".mkv" : L".mp4";
    size_t dot = st->cfg.outputPath.find_last_of(L'.');
    size_t slash = st->cfg.outputPath.find_last_of(L"\\/");
    if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)) {
        st->cfg.outputPath = st->cfg.outputPath.substr(0, dot) + wantExt;
    } else {
        st->cfg.outputPath += wantExt;
    }
}

inline void ReadConfigFromExportControls(ExportModalState* st) {
    if (!st) return;
    st->cfg.aspect        = (SendMessageW(st->hComboAspect,  CB_GETCURSEL, 0, 0) == 1) ? ExportAspect::Portrait9x16 : ExportAspect::Landscape16x9;
    int resSel            = static_cast<int>(SendMessageW(st->hComboRes,     CB_GETCURSEL, 0, 0));
    st->cfg.resolution    = static_cast<ExportResolution>(std::clamp(resSel, 0, 4));
    st->cfg.fps           = (SendMessageW(st->hComboFps,     CB_GETCURSEL, 0, 0) == 0) ? 30 : 60;
    int qSel              = static_cast<int>(SendMessageW(st->hComboQual,    CB_GETCURSEL, 0, 0));
    st->cfg.quality       = (qSel == 1) ? ExportQuality::Balanced : ((qSel == 2) ? ExportQuality::Fast : ExportQuality::High);

    st->cfg.showRoom3D    = (SendMessageW(st->hChkRoom3D,    BM_GETCHECK, 0, 0) == BST_CHECKED);
    st->cfg.showRadar     = (SendMessageW(st->hChkRadar,     BM_GETCHECK, 0, 0) == BST_CHECKED);
    st->cfg.showMeters    = (SendMessageW(st->hChkMeters,    BM_GETCHECK, 0, 0) == BST_CHECKED);
    st->cfg.showBranding  = (SendMessageW(st->hChkBrand,     BM_GETCHECK, 0, 0) == BST_CHECKED);
    st->cfg.showLyrics    = (SendMessageW(st->hChkLyrics,    BM_GETCHECK, 0, 0) == BST_CHECKED);
    st->cfg.useGpuAccel   = (SendMessageW(st->hChkGpu,       BM_GETCHECK, 0, 0) == BST_CHECKED);

    st->cfg.jocObjectMode = (SendMessageW(st->hComboObjMode, CB_GETCURSEL, 0, 0) == 1) ? 1 : 0;
    int camSel            = static_cast<int>(SendMessageW(st->hComboCamera,  CB_GETCURSEL, 0, 0));
    st->cfg.cameraPreset  = static_cast<ExportCameraPreset>(std::clamp(camSel, 0, 4));
    int audSel            = static_cast<int>(SendMessageW(st->hComboAudio,     CB_GETCURSEL, 0, 0));
    st->cfg.audioMode     = static_cast<ExportAudioMode>(std::clamp(audSel, 0, 2));
    int binSel            = static_cast<int>(SendMessageW(st->hComboBinEngine, CB_GETCURSEL, 0, 0));
    st->cfg.binauralEngine = static_cast<ExportBinauralEngine>(std::clamp(binSel, 0, 2));

    int engIdx = static_cast<int>(SendMessageW(st->hComboEngine, CB_GETCURSEL, 0, 0));
    LRESULT engData = (engIdx >= 0) ? SendMessageW(st->hComboEngine, CB_GETITEMDATA, static_cast<WPARAM>(engIdx), 0)
                                    : static_cast<LRESULT>(ExportEngineKind::WmfMp4);
    st->cfg.engine = static_cast<ExportEngineKind>(std::clamp<int>(static_cast<int>(engData), 0, 2));

    wchar_t pathBuf[MAX_PATH * 2] = L"";
    GetWindowTextW(st->hEditOut, pathBuf, MAX_PATH * 2);
    if (pathBuf[0]) st->cfg.outputPath = pathBuf;
}

inline void RefreshExportSummaryAndStates(ExportModalState* st) {
    if (!st) return;
    ReadConfigFromExportControls(st);

    bool running = st->isRunning.load(std::memory_order_acquire);
    bool has3D   = st->host.hasLive3DObjects;
    bool hasLyr  = st->host.lyricsDoc.isSynced && !st->host.lyricsDoc.lines.empty();
    bool isMkv   = (st->cfg.engine == ExportEngineKind::FfmpegMkv);
    bool isWmf   = (st->cfg.engine == ExportEngineKind::WmfMp4);
    bool canCopy = !isWmf && (isMkv ? st->host.canStreamCopyMkv : st->host.canStreamCopyMp4);

    if (!canCopy && st->cfg.audioMode == ExportAudioMode::OriginalCopy) {
        SendMessageW(st->hComboAudio, CB_SETCURSEL, 0, 0);
        st->cfg.audioMode = ExportAudioMode::Binaural360;
    }

    bool useOpenJocBin = (st->host.isEac3Joc && st->host.hasOpenJoc && st->cfg.audioMode == ExportAudioMode::Binaural360);
    if (!useOpenJocBin && SendMessageW(st->hComboBinEngine, CB_GETCURSEL, 0, 0) != 2 &&
        (!st->host.isEac3Joc || !st->host.hasOpenJoc)) {
        SendMessageW(st->hComboBinEngine, CB_SETCURSEL, 2, 0);
        st->cfg.binauralEngine = ExportBinauralEngine::InternalM360;
    }

    EnableWindow(st->hComboAspect,    !running);
    EnableWindow(st->hComboRes,       !running);
    EnableWindow(st->hComboFps,       !running);
    EnableWindow(st->hComboQual,      !running);
    EnableWindow(st->hChkRoom3D,      !running && has3D);
    EnableWindow(st->hChkRadar,       !running);
    EnableWindow(st->hChkMeters,      !running);
    EnableWindow(st->hChkBrand,       !running);
    EnableWindow(st->hChkLyrics,      !running && hasLyr);
    EnableWindow(st->hChkGpu,         !running);
    EnableWindow(st->hComboObjMode,   !running && has3D && st->host.isEac3Joc && st->cfg.showRoom3D);
    EnableWindow(st->hComboCamera,    !running && has3D && st->cfg.showRoom3D);
    EnableWindow(st->hComboAudio,     !running);
    EnableWindow(st->hComboBinEngine, !running && useOpenJocBin);
    EnableWindow(st->hComboEngine,    !running);
    EnableWindow(st->hEditOut,        !running);
    EnableWindow(st->hBtnBrowse,      !running);
    EnableWindow(st->hBtnStart,       !running);
    EnableWindow(st->hBtnPause,       running && !st->cancelFlag.load(std::memory_order_acquire));
    SetWindowTextW(st->hBtnPause,     st->pauseFlag.load(std::memory_order_acquire) ? Tr(StrId::EXP_BTN_RESUME) : Tr(StrId::EXP_BTN_PAUSE));
    EnableWindow(st->hBtnOpenFolder,  !running && st->finishedSuccess);

    int w = 1920, h = 1080;
    ComputeExportDimensions(st->cfg, w, h);

    bool en = (GetCurrentLang() == UiLang::EN);
    const wchar_t* vidAccelStr = nullptr;
    if (isWmf) {
        vidAccelStr = st->cfg.useGpuAccel
            ? (en ? L"D3D11 GPU + Windows WMF" : L"GPU D3D11 + Windows WMF")
            : (en ? L"CPU WIC + Windows WMF"   : L"CPU WIC + Windows WMF");
    } else if (!st->cfg.useGpuAccel) {
        vidAccelStr = en ? L"CPU WIC + x264" : L"CPU WIC + x264";
    } else {
        static wchar_t s_gpuBuf[64];
        std::swprintf(s_gpuBuf, 64, L"GPU D3D11 + %ls", GetFfmpegHwDisplayName(st->hwKind));
        vidAccelStr = s_gpuBuf;
    }

    const wchar_t* audEngineStr = L"";
    const wchar_t* audQualityStr = L"";
    bool directOpenJocActive = (st->host.isEac3Joc && st->host.hasOpenJoc &&
                                st->cfg.audioMode != ExportAudioMode::OriginalCopy &&
                                (st->cfg.audioMode == ExportAudioMode::Surround51 ||
                                 st->cfg.binauralEngine != ExportBinauralEngine::InternalM360));
    if (st->cfg.audioMode == ExportAudioMode::OriginalCopy) {
        audEngineStr  = en ? L"Direct Stream Copy (no re-encode)" : L"Copia directa del archivo (sin recomprimir)";
        audQualityStr = en ? L"Original lossless/Atmos" : L"Original intacto";
    } else {
        if (st->host.isAdmNative) {
            audEngineStr = en ? L"ADM BWF Direct (24-bit)" : L"ADM BWF Directo (24 bits)";
        } else if (st->host.isEac3Joc) {
            if (!st->host.hasOpenJoc) {
                audEngineStr = L"Cavern 2.1";
            } else if (st->cfg.audioMode == ExportAudioMode::Surround51) {
                audEngineStr = en ? L"OpenJOC 7.1.4 \u2192 Geometric 5.1" : L"OpenJOC 7.1.4 \u2192 5.1 Geom\u00E9trico";
            } else if (st->cfg.binauralEngine == ExportBinauralEngine::OpenJocKu100) {
                audEngineStr = L"OpenJOC HRTF (KU 100)";
            } else if (st->cfg.binauralEngine == ExportBinauralEngine::OpenJocKemar) {
                audEngineStr = L"OpenJOC HRTF (KEMAR)";
            } else {
                audEngineStr = L"OpenJOC 7.1.4 \u2192 Monitor 360";
            }
        } else {
            audEngineStr = L"Monitor 360 Engine";
        }

        if (isWmf) {
            audQualityStr = (st->cfg.audioMode == ExportAudioMode::Surround51)
                ? (en ? L"Surround 5.1 AAC (up to 256k)" : L"Surround 5.1 AAC (hasta 256k)")
                : (en ? L"Binaural 360\u00B0 AAC 192k (WMF max)" : L"Binaural 360\u00B0 AAC 192k (Tope WMF)");
        } else if (isMkv) {
            audQualityStr = (st->cfg.audioMode == ExportAudioMode::Surround51)
                ? (en ? L"Surround 5.1 FLAC 24-bit lossless" : L"Surround 5.1 FLAC 24 bits sin p\u00E9rdida")
                : (en ? L"Binaural 360\u00B0 FLAC 24-bit lossless" : L"Binaural 360\u00B0 FLAC 24 bits sin p\u00E9rdida");
        } else {
            audQualityStr = (st->cfg.audioMode == ExportAudioMode::Surround51)
                ? L"Surround 5.1 AAC 512 kbps Hi-Fi"
                : L"Binaural 360\u00B0 AAC 320 kbps Hi-Fi";
        }
    }

    std::wstring line1, line2, line3;
    wchar_t buf[256];
    std::swprintf(buf, 256,
        en ? L"Video: %dx%d px at %d FPS (%ls) \u00B7 Render: %ls"
           : L"Video: %dx%d px a %d FPS (%ls) \u00B7 Render: %ls",
        w, h, st->cfg.fps, isMkv ? L"MKV" : L"MP4", vidAccelStr);
    line1 = buf;

    std::swprintf(buf, 256,
        en ? L"Audio: %ls \u2192 %ls" : L"Audio: %ls \u2192 %ls",
        audEngineStr, audQualityStr);
    line2 = buf;

    if (st->host.isEac3Joc) {
        const wchar_t* visEng = (st->cfg.jocObjectMode == 0)
            ? (en ? L"Cavern 3D (volume brightness)" : L"Cavern 3D (brillo por volumen)")
            : (en ? L"Fast OAMD (no wait)" : L"OAMD r\u00E1pido (sin espera)");
        const wchar_t* outMeterTag = L"Monitor 360";
        if (st->cfg.audioMode == ExportAudioMode::OriginalCopy) {
            outMeterTag = st->host.hasOpenJoc ? L"OpenJOC" : L"Monitor 360";
        } else if (directOpenJocActive) {
            outMeterTag = (st->cfg.audioMode == ExportAudioMode::Surround51) ? L"OpenJOC 7.1.4\u21925.1" : L"OpenJOC HRTF";
        } else if (st->host.hasOpenJoc) {
            outMeterTag = L"OpenJOC 7.1.4";
        }
        std::swprintf(buf, 256,
            en ? L"3D Scene & Bed Meters: %ls \u00B7 OutL/OutR: %ls"
               : L"Escena 3D y Medidores: %ls \u00B7 OutL/OutR: %ls",
            visEng, outMeterTag);
        line3 = buf;
    } else if (st->host.isAdmNative) {
        line3 = en
            ? L"ADM BWF Master: rendered directly at 24-bit cleanly for players and social platforms."
            : L"Maestro ADM BWF: renderizado directo a 24 bits limpio compatible con reproductores y redes.";
    } else if (!canCopy && st->hasFfmpeg) {
        line3 = en
            ? L"Note: Source format requires Binaural 360\u00B0 or Surround 5.1 encoding in this container."
            : L"Nota: Este formato requiere exportarse en Binaural 360\u00B0 o Surround 5.1 en este contenedor.";
    } else {
        line3 = en
            ? L"Tip: OpenJOC renders Binaural/FLAC crisp highs; Original keeps Atmos stream untouched."
            : L"Consejo: Binaural/FLAC 24-bit preserva nitidez para redes; Original conserva Atmos intacto.";
    }

    std::wstring summary = line1 + L"\r\n" + line2 + L"\r\n" + line3;
    SetWindowTextW(st->hLblSummary, summary.c_str());
}

struct ExportFrameQueue {
    std::mutex mtx;
    std::condition_variable cvNotEmpty;
    std::condition_variable cvNotFull;
    std::vector<std::vector<uint8_t>> freePool;
    std::queue<std::vector<uint8_t>>  readyQueue;
    bool eof = false;
    bool aborted = false;

    void Init(size_t numSlots, size_t bytesPerFrame) {
        std::lock_guard<std::mutex> lk(mtx);
        freePool.clear();
        while (!readyQueue.empty()) readyQueue.pop();
        eof = false;
        aborted = false;
        freePool.resize(numSlots);
        for (size_t i = 0; i < numSlots; ++i) {
            freePool[i].resize(bytesPerFrame);
        }
    }

    bool AcquireFree(std::vector<uint8_t>& outBuf, const std::atomic<bool>& cancelFlag) {
        std::unique_lock<std::mutex> lk(mtx);
        cvNotFull.wait(lk, [&]() {
            return !freePool.empty() || aborted || cancelFlag.load(std::memory_order_acquire);
        });
        if (aborted || cancelFlag.load(std::memory_order_acquire) || freePool.empty()) return false;
        outBuf = std::move(freePool.back());
        freePool.pop_back();
        return true;
    }

    void PushReady(std::vector<uint8_t>&& buf) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (!aborted) readyQueue.push(std::move(buf));
        }
        cvNotEmpty.notify_one();
    }

    bool PopReady(std::vector<uint8_t>& outBuf) {
        std::unique_lock<std::mutex> lk(mtx);
        cvNotEmpty.wait(lk, [&]() {
            return !readyQueue.empty() || eof || aborted;
        });
        if (aborted || readyQueue.empty()) return false;
        outBuf = std::move(readyQueue.front());
        readyQueue.pop();
        return true;
    }

    void RecycleFree(std::vector<uint8_t>&& buf) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            freePool.push_back(std::move(buf));
        }
        cvNotFull.notify_one();
    }

    void FinishEof() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            eof = true;
        }
        cvNotEmpty.notify_all();
    }

    void Abort() {
        {
            std::lock_guard<std::mutex> lk(mtx);
            aborted = true;
        }
        cvNotEmpty.notify_all();
        cvNotFull.notify_all();
    }
};

inline void RunExportWorkerThread(ExportModalState* st) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SetExportHighPerformanceMode(true);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    DWORD tStart = GetTickCount();
    std::atomic<uint64_t> pausedTotalMs{ 0 };
    std::atomic<double>   lastPostedPct{ 0.0 };

    auto PostProg = [&](double pct, const std::wstring& msg) {
        lastPostedPct.store(std::clamp(pct, 0.0, 100.0), std::memory_order_relaxed);
        if (!st->hwndDlg || !IsWindow(st->hwndDlg)) return;
        auto* p = new ExportProgressPayload{ std::clamp(pct, 0.0, 100.0), msg, false, L"" };
        PostMessageW(st->hwndDlg, WM_APP_EXP_PROGRESS, 0, reinterpret_cast<LPARAM>(p));
    };

    auto FinishWith = [&](bool ok, const std::wstring& errMsg) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        SetExportHighPerformanceMode(false);
        if (!st->hwndDlg || !IsWindow(st->hwndDlg)) return;
        auto* p = new ExportProgressPayload{ ok ? 100.0 : 0.0, L"", ok, errMsg };
        PostMessageW(st->hwndDlg, WM_APP_EXP_DONE, 0, reinterpret_cast<LPARAM>(p));
    };

    const VideoExportConfig cfg = st->cfg;
    const ExportHostContext& host = st->host;
    std::wstring tempWavPath = (cfg.audioMode != ExportAudioMode::OriginalCopy) ? GenerateTempWavPath() : L"";
    std::wstring errMsg;
    bool ok = true;

    ExportTimelineData timeline{};
    if (!host.extractTimelineFn) {
        ok = false;
        errMsg = L"Missing offline audio extraction callback.";
    }

    // Fase 1 (0% -> 30%): Extraccion offline de PCM WAV (OpenJOC) + trayectorias 3D (Cavern/OAMD)
    if (ok) {
        struct ExtractProgBridge {
            ExportModalState* st;
            std::atomic<double>* pLastPct;
            DWORD lastPostTick;
        } bridge{ st, &lastPostedPct, 0 };

        auto OnExtractProg = [](void* userPtr, double frac01, const wchar_t* text) {
            auto* b = reinterpret_cast<ExtractProgBridge*>(userPtr);
            if (b->st->pauseFlag.load(std::memory_order_acquire)) return;
            DWORD now = GetTickCount();
            if (frac01 < 0.99 && (now - b->lastPostTick) < 90) return;
            b->lastPostTick = now;
            double scaled = std::clamp(frac01 * 30.0, 0.0, 30.0);
            b->pLastPct->store(scaled, std::memory_order_relaxed);
            if (text && *text) {
                auto* p = new ExportProgressPayload{ scaled, text, false, L"" };
                PostMessageW(b->st->hwndDlg, WM_APP_EXP_PROGRESS, 0, reinterpret_cast<LPARAM>(p));
            } else {
                wchar_t msg[128];
                std::swprintf(msg, 128, Tr(StrId::EXP_ST_PREP), std::clamp(frac01 * 100.0, 0.0, 100.0));
                auto* p = new ExportProgressPayload{ scaled, msg, false, L"" };
                PostMessageW(b->st->hwndDlg, WM_APP_EXP_PROGRESS, 0, reinterpret_cast<LPARAM>(p));
            }
        };

        ok = host.extractTimelineFn(host, cfg, tempWavPath, timeline, errMsg, st->cancelFlag, st->pauseFlag, OnExtractProg, &bridge);
    }

    if (st->cancelFlag.load(std::memory_order_acquire)) {
        SafeDeleteFileQuiet(tempWavPath);
        SafeDeleteFileQuiet(cfg.outputPath);
        FinishWith(false, Tr(StrId::EXP_ST_CANCELED));
        CoUninitialize();
        return;
    }

    if (!ok || timeline.frames.empty()) {
        SafeDeleteFileQuiet(tempWavPath);
        if (errMsg.empty()) errMsg = L"Failed to extract audio timeline.";
        FinishWith(false, errMsg);
        CoUninitialize();
        return;
    }

    int outW = 1920, outH = 1080;
    ComputeExportDimensions(cfg, outW, outH);

    OffscreenBroadcastRenderer renderer;
    if (!renderer.Init(outW, outH, host, cfg, errMsg)) {
        SafeDeleteFileQuiet(tempWavPath);
        FinishWith(false, errMsg);
        CoUninitialize();
        return;
    }

    bool useFfmpeg = (cfg.engine != ExportEngineKind::WmfMp4);
    FfmpegVideoWriter ffWriter;
    WmfVideoWriter    wmfWriter;
    FILE*             wavFp = nullptr;

    if (useFfmpeg) {
        std::wstring audioSrc = (cfg.audioMode == ExportAudioMode::OriginalCopy) ? host.sourceFilePath : tempWavPath;
        ok = ffWriter.Open(st->ffmpegPath, cfg, st->hwKind, outW, outH, audioSrc, errMsg);
    } else {
        ok = wmfWriter.Open(cfg.outputPath, outW, outH, cfg.fps, cfg.quality,
                            timeline.wavSampleRate, timeline.wavChannels, errMsg);
        if (ok) {
            wavFp = _wfopen(tempWavPath.c_str(), L"rb");
            if (!wavFp) {
                ok = false;
                errMsg = L"Could not reopen temporary WAV audio.";
            } else {
                _fseeki64(wavFp, 44, SEEK_SET);
            }
        }
    }

    if (!ok) {
        if (wavFp) std::fclose(wavFp);
        wmfWriter.Close();
        ffWriter.Close(true);
        renderer.Shutdown();
        SafeDeleteFileQuiet(tempWavPath);
        SafeDeleteFileQuiet(cfg.outputPath);
        FinishWith(false, errMsg);
        CoUninitialize();
        return;
    }

    // Fase 2 (30% -> 98%): Pipeline paralelo 2 hilos (Productor GPU D3D11 / WIC -> Consumidor FFmpeg / WMF)
    const uint64_t totalFrames = static_cast<uint64_t>(timeline.frames.size());
    const uint32_t wmfAudCh    = wmfWriter.GetAudioChannels();
    const uint32_t audSmpPerFrame = (timeline.wavSampleRate > 0 && cfg.fps > 0)
        ? std::max<uint32_t>(1, timeline.wavSampleRate / static_cast<uint32_t>(cfg.fps))
        : 800;
    const size_t bgraBytes = static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4ULL;
    const int bgraStride   = outW * 4;

    ExportFrameQueue frameQueue;
    frameQueue.Init(4, bgraBytes);

    std::atomic<bool> encOk{ true };
    std::mutex        encErrMtx;
    std::wstring      encErr;
    DWORD             encStartTick = GetTickCount();

    std::thread encThread([&]() {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        std::vector<int16_t> wmfAudBuf;
        if (!useFfmpeg) wmfAudBuf.resize(static_cast<size_t>(audSmpPerFrame) * 4ULL * wmfAudCh);

        DWORD lastUiTick = GetTickCount();
        std::vector<uint8_t> curBuf;
        uint64_t encIdx = 0;

        while (frameQueue.PopReady(curBuf)) {
            if (st->cancelFlag.load(std::memory_order_acquire)) {
                frameQueue.RecycleFree(std::move(curBuf));
                encOk.store(false, std::memory_order_release);
                break;
            }

            bool writeOk = true;
            if (!useFfmpeg && wavFp) {
                uint64_t targetAudSamples = ((encIdx + 1ULL) * static_cast<uint64_t>(timeline.wavSampleRate)) / static_cast<uint64_t>(cfg.fps);
                uint64_t prevAudSamples   = (encIdx * static_cast<uint64_t>(timeline.wavSampleRate)) / static_cast<uint64_t>(cfg.fps);
                uint32_t needSamples = (targetAudSamples > prevAudSamples)
                    ? static_cast<uint32_t>(targetAudSamples - prevAudSamples) : 0;
                if (needSamples > 0) {
                    size_t wantElems = static_cast<size_t>(needSamples) * wmfAudCh;
                    if (wmfAudBuf.size() < wantElems) wmfAudBuf.resize(wantElems);
                    size_t gotElems = std::fread(wmfAudBuf.data(), sizeof(int16_t), wantElems, wavFp);
                    if (gotElems > 0) {
                        if (!wmfWriter.WriteAudioPcm16(wmfAudBuf.data(), static_cast<uint32_t>(gotElems / wmfAudCh))) {
                            std::lock_guard<std::mutex> lk(encErrMtx);
                            encErr = L"WMF failed writing AAC audio sample.";
                            writeOk = false;
                        }
                    }
                }
            }

            if (writeOk) {
                bool vOk = useFfmpeg
                    ? ffWriter.WriteFrameBgra(curBuf.data(), bgraStride)
                    : wmfWriter.WriteVideoFrameBgra(curBuf.data(), bgraStride);
                if (!vOk) {
                    std::lock_guard<std::mutex> lk(encErrMtx);
                    if (useFfmpeg) {
                        std::wstring ffErr = ffWriter.DrainAndGetStderr();
                        encErr = !ffErr.empty() ? ffErr : L"FFmpeg pipe closed unexpectedly while writing video.";
                    } else {
                        wchar_t wbuf[128];
                        std::swprintf(wbuf, 128, L"WMF failed writing video frame (0x%08lX).",
                                      static_cast<unsigned long>(wmfWriter.GetLastHr()));
                        encErr = wbuf;
                    }
                    writeOk = false;
                }
            }

            frameQueue.RecycleFree(std::move(curBuf));
            if (!writeOk) {
                encOk.store(false, std::memory_order_release);
                frameQueue.Abort();
                break;
            }

            encIdx++;
            DWORD now = GetTickCount();
            if (!st->pauseFlag.load(std::memory_order_acquire) &&
                ((now - lastUiTick) >= 120 || encIdx == totalFrames)) {
                lastUiTick = now;
                double vidFrac = static_cast<double>(encIdx) / static_cast<double>(std::max<uint64_t>(1, totalFrames));
                uint64_t rawElapsed = (now >= encStartTick) ? static_cast<uint64_t>(now - encStartTick) : 0ULL;
                uint64_t pMs = pausedTotalMs.load(std::memory_order_relaxed);
                double elapsedWall = std::max(0.1, static_cast<double>((rawElapsed > pMs) ? (rawElapsed - pMs) : 100ULL) / 1000.0);
                double mediaSec    = static_cast<double>(encIdx) / static_cast<double>(std::max(1, cfg.fps));
                double speedX      = mediaSec / elapsedWall;
                wchar_t msg[160];
                std::swprintf(msg, 160, Tr(StrId::EXP_ST_RENDER_FMT),
                              static_cast<unsigned long long>(encIdx),
                              static_cast<unsigned long long>(totalFrames),
                              vidFrac * 100.0, speedX);
                PostProg(30.0 + vidFrac * 68.0, msg);
            }
        }

        if (encOk.load(std::memory_order_acquire) && !useFfmpeg && wavFp) {
            while (true) {
                size_t gotElems = std::fread(wmfAudBuf.data(), sizeof(int16_t), static_cast<size_t>(audSmpPerFrame) * wmfAudCh, wavFp);
                if (gotElems < wmfAudCh) break;
                wmfWriter.WriteAudioPcm16(wmfAudBuf.data(), static_cast<uint32_t>(gotElems / wmfAudCh));
            }
        }
        CoUninitialize();
    });

    auto WaitIfPaused = [&]() -> bool {
        if (!st->pauseFlag.load(std::memory_order_acquire)) return true;
        DWORD pStart = GetTickCount();
        PostProg(lastPostedPct.load(std::memory_order_relaxed), Tr(StrId::EXP_ST_PAUSED));
        {
            std::unique_lock<std::mutex> lk(st->pauseMtx);
            while (st->pauseFlag.load(std::memory_order_acquire) &&
                   !st->cancelFlag.load(std::memory_order_acquire) &&
                   encOk.load(std::memory_order_acquire)) {
                st->pauseCv.wait_for(lk, std::chrono::milliseconds(80));
            }
        }
        pausedTotalMs.fetch_add(GetTickCount() - pStart, std::memory_order_relaxed);
        return !st->cancelFlag.load(std::memory_order_acquire) && encOk.load(std::memory_order_acquire);
    };

    std::vector<uint8_t> workBuf;
    for (uint64_t fIdx = 0; fIdx < totalFrames; ++fIdx) {
        if (!WaitIfPaused() || st->cancelFlag.load(std::memory_order_acquire) || !encOk.load(std::memory_order_acquire)) {
            ok = false;
            if (st->cancelFlag.load(std::memory_order_acquire)) errMsg = Tr(StrId::EXP_ST_CANCELED);
            break;
        }

        if (!frameQueue.AcquireFree(workBuf, st->cancelFlag)) {
            ok = false;
            if (st->cancelFlag.load(std::memory_order_acquire)) errMsg = Tr(StrId::EXP_ST_CANCELED);
            break;
        }

        bool hasFrame = false;
        if (!renderer.RenderAndCopyFrame(host, timeline, cfg, fIdx, totalFrames, workBuf, hasFrame, errMsg)) {
            frameQueue.RecycleFree(std::move(workBuf));
            ok = false;
            break;
        }
        if (hasFrame) {
            frameQueue.PushReady(std::move(workBuf));
        } else {
            frameQueue.RecycleFree(std::move(workBuf));
        }
    }

    if (ok && encOk.load(std::memory_order_acquire) && !st->cancelFlag.load(std::memory_order_acquire)) {
        if (frameQueue.AcquireFree(workBuf, st->cancelFlag)) {
            bool hasFinal = false;
            if (!renderer.FlushPendingGpuFrame(workBuf, hasFinal, errMsg)) {
                frameQueue.RecycleFree(std::move(workBuf));
                ok = false;
            } else if (hasFinal) {
                frameQueue.PushReady(std::move(workBuf));
            } else {
                frameQueue.RecycleFree(std::move(workBuf));
            }
        }
    }

    if (ok && encOk.load(std::memory_order_acquire) && !st->cancelFlag.load(std::memory_order_acquire)) {
        frameQueue.FinishEof();
    } else {
        frameQueue.Abort();
    }

    if (encThread.joinable()) encThread.join();

    if (!encOk.load(std::memory_order_acquire)) {
        ok = false;
        std::lock_guard<std::mutex> lk(encErrMtx);
        if (!encErr.empty()) errMsg = encErr;
    }

    if (wavFp) { std::fclose(wavFp); wavFp = nullptr; }

    if (ok) {
        PostProg(99.0, Tr(StrId::EXP_ST_FINALIZING));
        if (useFfmpeg) ok = ffWriter.Finalize(errMsg);
        else {
            ok = wmfWriter.Finalize();
            if (!ok) errMsg = L"Windows Media Foundation failed to finalize MP4 file.";
        }
    } else {
        if (useFfmpeg) ffWriter.Close(true);
        else wmfWriter.Close();
    }

    if (!useFfmpeg) wmfWriter.Close();
    renderer.Shutdown();
    SafeDeleteFileQuiet(tempWavPath);

    if (!ok) {
        SafeDeleteFileQuiet(cfg.outputPath);
        FinishWith(false, errMsg);
        CoUninitialize();
        return;
    }

    // Leer tamano final en disco (excluyendo tiempo en pausa para reflejar velocidad real)
    uint64_t wallRaw = (GetTickCount() >= tStart) ? static_cast<uint64_t>(GetTickCount() - tStart) : 0ULL;
    uint64_t pTotal  = pausedTotalMs.load(std::memory_order_relaxed);
    double totalWallSec = std::max(0.1, static_cast<double>((wallRaw > pTotal) ? (wallRaw - pTotal) : 100ULL) / 1000.0);
    double outMiB = 0.0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(cfg.outputPath.c_str(), GetFileExInfoStandard, &fad)) {
        uint64_t bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        outMiB = static_cast<double>(bytes) / (1024.0 * 1024.0);
    }
    wchar_t doneMsg[160];
    std::swprintf(doneMsg, 160, Tr(StrId::EXP_ST_DONE_FMT), totalWallSec, outMiB);
    FinishWith(true, doneMsg);
    CoUninitialize();
}

inline LRESULT CALLBACK ExportModalProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ExportModalState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (uMsg) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<ExportModalState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        st->hwndDlg = hwnd;
        {
            HINSTANCE hInst = GetModuleHandleW(NULL);
            HANDLE hIcoBig = LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
            HANDLE hIcoSm  = LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
            if (hIcoBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcoBig));
            if (hIcoSm)  SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcoSm));
        }

        UINT d = st->dpi;
        st->hFontReg   = CreateFontW(-ExpScale(13, d), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        st->hFontBold  = CreateFontW(-ExpScale(13, d), 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        st->hFontSmall = CreateFontW(-ExpScale(12, d), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        auto MakeLbl = [&](const wchar_t* txt, int x, int y, int w, int h, HFONT f) -> HWND {
            HWND hw = CreateWindowW(L"STATIC", txt, WS_VISIBLE | WS_CHILD | SS_ENDELLIPSIS,
                                    ExpScale(x, d), ExpScale(y, d), ExpScale(w, d), ExpScale(h, d), hwnd, NULL, NULL, NULL);
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
            return hw;
        };
        auto MakeGrp = [&](const wchar_t* txt, int x, int y, int w, int h) -> HWND {
            HWND hw = CreateWindowW(L"BUTTON", txt, WS_VISIBLE | WS_CHILD | BS_GROUPBOX,
                                    ExpScale(x, d), ExpScale(y, d), ExpScale(w, d), ExpScale(h, d), hwnd, NULL, NULL, NULL);
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBold), TRUE);
            return hw;
        };
        auto MakeCombo = [&](int id, int x, int y, int w) -> HWND {
            HWND hw = CreateWindowW(L"COMBOBOX", L"", WS_VISIBLE | WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                    ExpScale(x, d), ExpScale(y, d), ExpScale(w, d), ExpScale(180, d),
                                    hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), NULL, NULL);
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);
            return hw;
        };
        auto MakeChk = [&](int id, const wchar_t* txt, int x, int y, int w, bool checked) -> HWND {
            HWND hw = CreateWindowW(L"BUTTON", txt, WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    ExpScale(x, d), ExpScale(y, d), ExpScale(w, d), ExpScale(20, d),
                                    hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), NULL, NULL);
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);
            SendMessageW(hw, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
            return hw;
        };

        // Grupo 1: Formato y Nitidez Visual (y = 10..108)
        MakeGrp(Tr(StrId::EXP_GRP_FORMAT), 12, 10, 658, 98);
        MakeLbl(Tr(StrId::EXP_LBL_ASPECT),  24, 34,  86, 18, st->hFontReg);
        st->hComboAspect = MakeCombo(IDC_EXP_COMBO_ASPECT, 114, 31, 224);
        SendMessageW(st->hComboAspect, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_ASP_16_9)));
        SendMessageW(st->hComboAspect, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_ASP_9_16)));
        SendMessageW(st->hComboAspect, CB_SETCURSEL, 0, 0);

        MakeLbl(Tr(StrId::EXP_LBL_RES),    354, 34, 112, 18, st->hFontReg);
        st->hComboRes = MakeCombo(IDC_EXP_COMBO_RES, 470, 31, 188);
        SendMessageW(st->hComboRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_RES_480)));
        SendMessageW(st->hComboRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_RES_720)));
        SendMessageW(st->hComboRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_RES_1080)));
        SendMessageW(st->hComboRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_RES_1440)));
        SendMessageW(st->hComboRes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_RES_2160)));
        SendMessageW(st->hComboRes, CB_SETCURSEL, 2, 0);

        MakeLbl(Tr(StrId::EXP_LBL_FPS),     24, 68,  86, 18, st->hFontReg);
        st->hComboFps = MakeCombo(IDC_EXP_COMBO_FPS, 114, 65, 224);
        SendMessageW(st->hComboFps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_FPS_30)));
        SendMessageW(st->hComboFps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_FPS_60)));
        SendMessageW(st->hComboFps, CB_SETCURSEL, 1, 0);

        MakeLbl(Tr(StrId::EXP_LBL_QUALITY), 354, 68, 112, 18, st->hFontReg);
        st->hComboQual = MakeCombo(IDC_EXP_COMBO_QUALITY, 470, 65, 188);
        SendMessageW(st->hComboQual, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_QUAL_HIGH)));
        SendMessageW(st->hComboQual, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_QUAL_BAL)));
        SendMessageW(st->hComboQual, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_QUAL_FAST)));
        SendMessageW(st->hComboQual, CB_SETCURSEL, 0, 0);

        // Grupo 2: Que mostrar en el video (y = 114..218)
        MakeGrp(Tr(StrId::EXP_GRP_CONTENT), 12, 114, 658, 104);
        st->hChkRoom3D = MakeChk(IDC_EXP_CHK_ROOM3D,   Tr(StrId::EXP_CHK_ROOM),   24, 138, 195, st->host.hasLive3DObjects);
        st->hChkRadar  = MakeChk(IDC_EXP_CHK_RADAR,    Tr(StrId::EXP_CHK_RADAR),  235, 138, 170, true);
        st->hChkMeters = MakeChk(IDC_EXP_CHK_METERS,   Tr(StrId::EXP_CHK_METERS), 425, 138, 220, true);
        st->hChkBrand  = MakeChk(IDC_EXP_CHK_BRANDING, Tr(StrId::EXP_CHK_BRAND),  24, 164, 630, true);
        bool hasSyncedLyr = st->host.lyricsDoc.isSynced && !st->host.lyricsDoc.lines.empty();
        st->hChkLyrics = MakeChk(IDC_EXP_CHK_LYRICS,   Tr(StrId::EXP_CHK_LYRICS), 24, 189, 630, hasSyncedLyr);

        // Grupo 3: Audio, Motor y Camara (y = 224..425)
        MakeGrp(Tr(StrId::EXP_GRP_AUDIO), 12, 224, 658, 201);
        MakeLbl(Tr(StrId::EXP_LBL_OBJMODE), 24, 248, 108, 18, st->hFontReg);
        st->hComboObjMode = MakeCombo(IDC_EXP_COMBO_OBJMODE, 136, 245, 522);
        SendMessageW(st->hComboObjMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_OBJ_NATIVE)));
        SendMessageW(st->hComboObjMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_OBJ_FAST)));
        SendMessageW(st->hComboObjMode, CB_SETCURSEL, 0, 0);

        MakeLbl(Tr(StrId::EXP_LBL_CAMERA),  24, 279, 108, 18, st->hFontReg);
        st->hComboCamera = MakeCombo(IDC_EXP_COMBO_CAMERA, 136, 276, 522);
        SendMessageW(st->hComboCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_CAM_CURRENT)));
        SendMessageW(st->hComboCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_CAM_ISO)));
        SendMessageW(st->hComboCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_CAM_FRONT)));
        SendMessageW(st->hComboCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_CAM_ELEV)));
        SendMessageW(st->hComboCamera, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_CAM_ORBIT)));
        SendMessageW(st->hComboCamera, CB_SETCURSEL, 0, 0);

        MakeLbl(Tr(StrId::EXP_LBL_AUDIO),   24, 310, 108, 18, st->hFontReg);
        st->hComboAudio = MakeCombo(IDC_EXP_COMBO_AUDIO, 136, 307, 522);
        SendMessageW(st->hComboAudio, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_AUD_BINAURAL)));
        SendMessageW(st->hComboAudio, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_AUD_ORIGINAL)));
        SendMessageW(st->hComboAudio, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_AUD_51)));
        SendMessageW(st->hComboAudio, CB_SETCURSEL, 0, 0);

        MakeLbl(Tr(StrId::EXP_LBL_BIN_ENGINE), 24, 341, 108, 18, st->hFontReg);
        st->hComboBinEngine = MakeCombo(IDC_EXP_COMBO_BIN_ENGINE, 136, 338, 522);
        SendMessageW(st->hComboBinEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_BIN_OPENJOC_KU100)));
        SendMessageW(st->hComboBinEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_BIN_OPENJOC_KEMAR)));
        SendMessageW(st->hComboBinEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_BIN_INTERNAL)));
        SendMessageW(st->hComboBinEngine, CB_SETCURSEL, (st->host.isEac3Joc && st->host.hasOpenJoc) ? 0 : 2, 0);

        MakeLbl(Tr(StrId::EXP_LBL_ENGINE),  24, 372, 108, 18, st->hFontReg);
        st->hComboEngine = MakeCombo(IDC_EXP_COMBO_ENGINE, 136, 369, 522);
        if (st->hasFfmpeg) {
            int i0 = static_cast<int>(SendMessageW(st->hComboEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_ENG_FF_MP4))));
            SendMessageW(st->hComboEngine, CB_SETITEMDATA, static_cast<WPARAM>(i0), static_cast<LPARAM>(ExportEngineKind::FfmpegMp4));
            int i1 = static_cast<int>(SendMessageW(st->hComboEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_ENG_FF_MKV))));
            SendMessageW(st->hComboEngine, CB_SETITEMDATA, static_cast<WPARAM>(i1), static_cast<LPARAM>(ExportEngineKind::FfmpegMkv));
            int i2 = static_cast<int>(SendMessageW(st->hComboEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_ENG_WMF_MP4))));
            SendMessageW(st->hComboEngine, CB_SETITEMDATA, static_cast<WPARAM>(i2), static_cast<LPARAM>(ExportEngineKind::WmfMp4));
            SendMessageW(st->hComboEngine, CB_SETCURSEL, 0, 0);
        } else {
            int i0 = static_cast<int>(SendMessageW(st->hComboEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(StrId::EXP_ENG_WMF_MP4))));
            SendMessageW(st->hComboEngine, CB_SETITEMDATA, static_cast<WPARAM>(i0), static_cast<LPARAM>(ExportEngineKind::WmfMp4));
            SendMessageW(st->hComboEngine, CB_SETCURSEL, 0, 0);
        }
        st->hChkGpu = MakeChk(IDC_EXP_CHK_GPU, Tr(StrId::EXP_CHK_GPU), 24, 400, 632, true);

        // Grupo 4: Archivo de destino, resumen claro y Progreso (y = 431..607)
        MakeGrp(Tr(StrId::EXP_GRP_OUTPUT), 12, 431, 658, 176);
        MakeLbl(Tr(StrId::EXP_LBL_FILE), 24, 455, 82, 18, st->hFontReg);
        st->hEditOut = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_VISIBLE | WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                       ExpScale(110, d), ExpScale(452, d), ExpScale(444, d), ExpScale(23, d),
                                       hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_EDIT_OUTPUT)), NULL, NULL);
        SendMessageW(st->hEditOut, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);

        st->hBtnBrowse = CreateWindowW(L"BUTTON", Tr(StrId::EXP_BTN_BROWSE), WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                       ExpScale(562, d), ExpScale(451, d), ExpScale(96, d), ExpScale(25, d),
                                       hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_BTN_BROWSE)), NULL, NULL);
        SendMessageW(st->hBtnBrowse, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);

        st->hLblSummary = CreateWindowW(L"STATIC", L"", WS_VISIBLE | WS_CHILD | SS_NOPREFIX,
                                        ExpScale(24, d), ExpScale(482, d), ExpScale(634, d), ExpScale(54, d),
                                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_LBL_SUMMARY)), NULL, NULL);
        SendMessageW(st->hLblSummary, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontSmall), TRUE);

        st->hProgress = CreateWindowW(PROGRESS_CLASSW, L"", WS_VISIBLE | WS_CHILD | PBS_SMOOTH,
                                      ExpScale(24, d), ExpScale(542, d), ExpScale(634, d), ExpScale(18, d),
                                      hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_PROGRESS)), NULL, NULL);
        SendMessageW(st->hProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 1000));
        SendMessageW(st->hProgress, PBM_SETPOS, 0, 0);

        st->hLblStatus = CreateWindowW(L"STATIC", Tr(StrId::EXP_ST_READY), WS_VISIBLE | WS_CHILD | SS_NOPREFIX,
                                       ExpScale(24, d), ExpScale(566, d), ExpScale(634, d), ExpScale(32, d),
                                       hwnd, NULL, NULL, NULL);
        SendMessageW(st->hLblStatus, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBold), TRUE);

        // Botones inferiores (y = 617)
        st->hBtnOpenFolder = CreateWindowW(L"BUTTON", Tr(StrId::EXP_BTN_OPEN_DIR), WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                           ExpScale(12, d), ExpScale(617, d), ExpScale(138, d), ExpScale(28, d),
                                           hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_BTN_OPEN_FOLDER)), NULL, NULL);
        SendMessageW(st->hBtnOpenFolder, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);

        st->hBtnPause = CreateWindowW(L"BUTTON", Tr(StrId::EXP_BTN_PAUSE), WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                      ExpScale(320, d), ExpScale(617, d), ExpScale(106, d), ExpScale(28, d),
                                      hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_BTN_PAUSE)), NULL, NULL);
        SendMessageW(st->hBtnPause, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);

        st->hBtnCancel = CreateWindowW(L"BUTTON", Tr(StrId::EXP_BTN_CANCEL), WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                       ExpScale(434, d), ExpScale(617, d), ExpScale(110, d), ExpScale(28, d),
                                       hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_BTN_CANCEL)), NULL, NULL);
        SendMessageW(st->hBtnCancel, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontReg), TRUE);

        st->hBtnStart = CreateWindowW(L"BUTTON", Tr(StrId::EXP_BTN_START), WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                      ExpScale(552, d), ExpScale(617, d), ExpScale(118, d), ExpScale(28, d),
                                      hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EXP_BTN_START)), NULL, NULL);
        SendMessageW(st->hBtnStart, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFontBold), TRUE);

        BuildDefaultOutputPath(st);
        SetWindowTextW(st->hEditOut, st->cfg.outputPath.c_str());
        RefreshExportSummaryAndStates(st);
        SetFocus(st->hBtnStart);
        return 0;
    }
    case WM_APP_EXP_PROGRESS: {
        auto* p = reinterpret_cast<ExportProgressPayload*>(lParam);
        if (p && st) {
            SendMessageW(st->hProgress, PBM_SETPOS, static_cast<WPARAM>(std::lround(p->percent * 10.0)), 0);
            if (!p->status.empty()) SetWindowTextW(st->hLblStatus, p->status.c_str());
        }
        delete p;
        return 0;
    }
    case WM_APP_EXP_DONE: {
        auto* p = reinterpret_cast<ExportProgressPayload*>(lParam);
        if (st) {
            if (st->worker.joinable()) st->worker.join();
            st->pauseFlag.store(false, std::memory_order_release);
            st->isRunning.store(false, std::memory_order_release);
            st->finishedSuccess = (p && p->success);
            if (st->mainWindowHidden) {
                st->mainWindowHidden = false;
                if (st->host.onExportRunningChanged && st->hOwnerMain && IsWindow(st->hOwnerMain)) {
                    st->host.onExportRunningChanged(st->hOwnerMain, false);
                }
            }
            if (p && p->success) {
                SendMessageW(st->hProgress, PBM_SETPOS, 1000, 0);
                SetWindowTextW(st->hLblStatus, p->errorMsg.c_str());
                SetWindowTextW(st->hBtnCancel, Tr(StrId::DLG_BTN_CLOSE));
            } else {
                SendMessageW(st->hProgress, PBM_SETPOS, 0, 0);
                if (st->cancelFlag.load(std::memory_order_acquire)) {
                    SetWindowTextW(st->hLblStatus, Tr(StrId::EXP_ST_CANCELED));
                } else {
                    wchar_t errBuf[512];
                    std::swprintf(errBuf, 512, Tr(StrId::EXP_ST_ERR_PREFIX),
                                  (p && !p->errorMsg.empty()) ? p->errorMsg.c_str() : L"Error");
                    SetWindowTextW(st->hLblStatus, errBuf);
                }
            }
            RefreshExportSummaryAndStates(st);
            SetForegroundWindow(hwnd);
        }
        delete p;
        return 0;
    }
    case WM_COMMAND: {
        if (!st) break;
        int id   = LOWORD(wParam);
        int code = HIWORD(wParam);

        if ((code == CBN_SELCHANGE && (id == IDC_EXP_COMBO_ASPECT || id == IDC_EXP_COMBO_ENGINE ||
             id == IDC_EXP_COMBO_AUDIO || id == IDC_EXP_COMBO_BIN_ENGINE || id == IDC_EXP_COMBO_RES ||
             id == IDC_EXP_COMBO_FPS || id == IDC_EXP_COMBO_QUALITY || id == IDC_EXP_COMBO_OBJMODE ||
             id == IDC_EXP_COMBO_CAMERA))) {
            ReadConfigFromExportControls(st);
            if (!st->pathEditedByUser) {
                BuildDefaultOutputPath(st);
                SetWindowTextW(st->hEditOut, st->cfg.outputPath.c_str());
            } else if (id == IDC_EXP_COMBO_ENGINE) {
                UpdateExportExtensionOnly(st);
                SetWindowTextW(st->hEditOut, st->cfg.outputPath.c_str());
            }
            RefreshExportSummaryAndStates(st);
            return 0;
        }
        if (id == IDC_EXP_CHK_ROOM3D || id == IDC_EXP_CHK_RADAR || id == IDC_EXP_CHK_METERS ||
            id == IDC_EXP_CHK_BRANDING || id == IDC_EXP_CHK_LYRICS || id == IDC_EXP_CHK_GPU) {
            // Garantizar que al menos 1 visualizador permanezca marcado
            bool r3d = (SendMessageW(st->hChkRoom3D, BM_GETCHECK, 0, 0) == BST_CHECKED) && st->host.hasLive3DObjects;
            bool rad = (SendMessageW(st->hChkRadar,  BM_GETCHECK, 0, 0) == BST_CHECKED);
            bool mtr = (SendMessageW(st->hChkMeters, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (!r3d && !rad && !mtr) {
                HWND hClicked = GetDlgItem(hwnd, id);
                if (hClicked) SendMessageW(hClicked, BM_SETCHECK, BST_CHECKED, 0);
            }
            RefreshExportSummaryAndStates(st);
            return 0;
        }
        if (id == IDC_EXP_EDIT_OUTPUT && code == EN_CHANGE && GetFocus() == st->hEditOut) {
            st->pathEditedByUser = true;
            return 0;
        }
        if (id == IDC_EXP_BTN_BROWSE) {
            ReadConfigFromExportControls(st);
            bool isMkv = (st->cfg.engine == ExportEngineKind::FfmpegMkv);
            wchar_t fileBuf[MAX_PATH * 2] = L"";
            wcsncpy(fileBuf, st->cfg.outputPath.c_str(), MAX_PATH * 2 - 1);

            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner   = hwnd;
            ofn.lpstrFilter = isMkv
                ? L"Matroska Video (*.mkv)\0*.mkv\0MP4 Video (*.mp4)\0*.mp4\0All Files (*.*)\0*.*\0"
                : L"MP4 Video (*.mp4)\0*.mp4\0Matroska Video (*.mkv)\0*.mkv\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile   = fileBuf;
            ofn.nMaxFile    = MAX_PATH * 2;
            ofn.lpstrDefExt = isMkv ? L"mkv" : L"mp4";
            ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
            if (GetSaveFileNameW(&ofn)) {
                st->pathEditedByUser = true;
                st->cfg.outputPath = fileBuf;
                SetWindowTextW(st->hEditOut, fileBuf);
            }
            return 0;
        }
        if (id == IDC_EXP_BTN_OPEN_FOLDER && st->finishedSuccess && !st->cfg.outputPath.empty()) {
            std::wstring param = L"/select,\"" + st->cfg.outputPath + L"\"";
            ShellExecuteW(hwnd, L"open", L"explorer.exe", param.c_str(), NULL, SW_SHOWNORMAL);
            return 0;
        }
        if (id == IDC_EXP_BTN_PAUSE && st->isRunning.load(std::memory_order_acquire) &&
            !st->cancelFlag.load(std::memory_order_acquire)) {
            bool nextPause = !st->pauseFlag.load(std::memory_order_acquire);
            {
                std::lock_guard<std::mutex> lk(st->pauseMtx);
                st->pauseFlag.store(nextPause, std::memory_order_release);
            }
            st->pauseCv.notify_all();
            if (nextPause) {
                SetWindowTextW(st->hLblStatus, Tr(StrId::EXP_ST_PAUSED));
            }
            RefreshExportSummaryAndStates(st);
            return 0;
        }
        if (id == IDC_EXP_BTN_START && !st->isRunning.load(std::memory_order_acquire)) {
            ReadConfigFromExportControls(st);
            if (st->cfg.outputPath.empty()) {
                BuildDefaultOutputPath(st);
                SetWindowTextW(st->hEditOut, st->cfg.outputPath.c_str());
            }
            st->finishedSuccess = false;
            st->cancelFlag.store(false, std::memory_order_release);
            st->pauseFlag.store(false, std::memory_order_release);
            st->isRunning.store(true, std::memory_order_release);
            if (st->host.onExportRunningChanged && st->hOwnerMain && IsWindow(st->hOwnerMain)) {
                st->mainWindowHidden = true;
                st->host.onExportRunningChanged(st->hOwnerMain, true);
            }
            SetWindowTextW(st->hBtnCancel, Tr(StrId::EXP_BTN_CANCEL));
            SendMessageW(st->hProgress, PBM_SETPOS, 5, 0);
            RefreshExportSummaryAndStates(st);
            if (st->worker.joinable()) st->worker.join();
            st->worker = std::thread(&RunExportWorkerThread, st);
            return 0;
        }
        if (id == IDC_EXP_BTN_CANCEL || id == IDCANCEL) {
            if (st->isRunning.load(std::memory_order_acquire)) {
                bool wasUserPaused = st->pauseFlag.load(std::memory_order_acquire);
                {
                    std::lock_guard<std::mutex> lk(st->pauseMtx);
                    st->pauseFlag.store(true, std::memory_order_release);
                }
                int ans = MessageBoxW(hwnd, Tr(StrId::EXP_CONF_CANCEL_B), Tr(StrId::EXP_CONF_CANCEL_T),
                                      MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
                if (ans == IDYES) {
                    {
                        std::lock_guard<std::mutex> lk(st->pauseMtx);
                        st->cancelFlag.store(true, std::memory_order_release);
                        st->pauseFlag.store(false, std::memory_order_release);
                    }
                    st->pauseCv.notify_all();
                    SetWindowTextW(st->hLblStatus, Tr(StrId::EXP_ST_CANCELING));
                    EnableWindow(st->hBtnCancel, FALSE);
                    EnableWindow(st->hBtnPause, FALSE);
                } else {
                    {
                        std::lock_guard<std::mutex> lk(st->pauseMtx);
                        st->pauseFlag.store(wasUserPaused, std::memory_order_release);
                    }
                    st->pauseCv.notify_all();
                    RefreshExportSummaryAndStates(st);
                }
            } else {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (st && st->isRunning.load(std::memory_order_acquire)) {
            SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_EXP_BTN_CANCEL, BN_CLICKED), 0);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st) {
            if (st->worker.joinable()) {
                {
                    std::lock_guard<std::mutex> lk(st->pauseMtx);
                    st->cancelFlag.store(true, std::memory_order_release);
                    st->pauseFlag.store(false, std::memory_order_release);
                }
                st->pauseCv.notify_all();
                st->worker.join();
            }
            if (st->mainWindowHidden) {
                st->mainWindowHidden = false;
                if (st->host.onExportRunningChanged && st->hOwnerMain && IsWindow(st->hOwnerMain)) {
                    st->host.onExportRunningChanged(st->hOwnerMain, false);
                }
            }
            if (st->hFontReg)   { DeleteObject(st->hFontReg);   st->hFontReg = NULL; }
            if (st->hFontBold)  { DeleteObject(st->hFontBold);  st->hFontBold = NULL; }
            if (st->hFontSmall) { DeleteObject(st->hFontSmall); st->hFontSmall = NULL; }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

inline void ShowExportVideoDialog(HWND hParent, UINT dpi, const ExportHostContext& hostCtx) {
    static bool s_registered = false;
    const wchar_t* kCls = L"Monitor360ExportModalClass";
    HINSTANCE hInst = GetModuleHandleW(NULL);
    if (!s_registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc   = ExportModalProc;
        wc.hInstance     = hInst;
        wc.lpszClassName = kCls;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        s_registered = true;
    }

    ExportModalState st{};
    st.dpi        = dpi;
    st.hOwnerMain = hParent;
    st.host       = hostCtx;
    st.ffmpegPath = FindFfmpegBinary();
    st.hasFfmpeg  = !st.ffmpegPath.empty();
    st.hwKind     = st.hasFfmpeg ? DetectFfmpegHwEncoder(st.ffmpegPath) : FfmpegHwKind::CpuX264;
    st.cfg.engine = st.hasFfmpeg ? ExportEngineKind::FfmpegMp4 : ExportEngineKind::WmfMp4;
    st.cfg.binauralEngine = (hostCtx.isEac3Joc && hostCtx.hasOpenJoc)
        ? ExportBinauralEngine::OpenJocKu100
        : ExportBinauralEngine::InternalM360;
    st.cfg.showRoom3D = hostCtx.hasLive3DObjects;

    if (!hostCtx.sourceFilePath.empty() && hostCtx.sourceFilePath.rfind(L"http", 0) != 0) {
        size_t sl = hostCtx.sourceFilePath.find_last_of(L"\\/");
        std::wstring fname = (sl != std::wstring::npos) ? hostCtx.sourceFilePath.substr(sl + 1) : hostCtx.sourceFilePath;
        if (sl != std::wstring::npos) st.baseTrackDir = hostCtx.sourceFilePath.substr(0, sl + 1);
        size_t dot = fname.find_last_of(L'.');
        st.baseTrackStem = (dot != std::wstring::npos) ? fname.substr(0, dot) : fname;
    } else if (!hostCtx.trackTitle.empty()) {
        st.baseTrackStem = hostCtx.trackTitle;
        for (wchar_t& ch : st.baseTrackStem) {
            if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' ||
                ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') ch = L'_';
        }
    }

    int w = ExpScale(690, dpi);
    int h = ExpScale(695, dpi);
    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, Tr(StrId::EXP_TITLE),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        0, 0, w, h, NULL, NULL, hInst, &st);
    if (!hDlg) return;

    UiDialogs::PositionCenteredOnParent(hDlg, hParent, w, h);

    if (hParent) EnableWindow(hParent, FALSE);
    ShowWindow(hDlg, SW_SHOW);
    UpdateWindow(hDlg);

    MSG msg{};
    while (IsWindow(hDlg) && GetMessageW(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(hDlg, WM_CLOSE, 0, 0);
            continue;
        }
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (hParent && IsWindow(hParent)) {
        EnableWindow(hParent, TRUE);
        SetForegroundWindow(hParent);
    }
}

} // namespace VideoExportInternal

namespace VideoExporter {
using VideoExportInternal::ShowExportVideoDialog;
using VideoExportInternal::IsFfmpegAvailable;
}
