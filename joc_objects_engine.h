#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiosessiontypes.h>
#include <spatialaudioclient.h>
#include <propidl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "adm_bwf_engine.h"
#include "joc_714_engine.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

static constexpr uint32_t MAX_JOC_NATIVE_OBJECTS = 32;

struct JocObjDiskHeader {
    uint32_t magic = 0x4F303633u; // "360O"
    uint32_t version = 2;
    uint32_t sampleRate = 48000;
    uint32_t objectCount = 16;
    uint32_t updateRate = 256;
    uint32_t numChunks = 0;
    uint64_t totalSamples = 0;
    uint64_t lfeMask = 1ULL;
};

struct JocObjChunkBuf {
    std::vector<int16_t> pcm;   // [chunkSamples * objectCount]
    std::vector<float>   poses; // [chunkPoses * objectCount * 3] (ax, ay, az ADM normalizados)
};

struct JocObjTrackCache {
    static constexpr size_t CHUNK_AUS = 64;             // 2.048 s por bloque
    static constexpr size_t PREROLL_AUS = 3;            // 96 ms convergencia MDCT/QMF
    static constexpr size_t SAMPLES_PER_AU = 1536;
    static constexpr size_t CHUNK_MAX_SAMPLES = CHUNK_AUS * SAMPLES_PER_AU; // 98,304 (exactamente 384 * 256)
    static constexpr size_t MAX_SINGLE_TRACK_RAM_BYTES = 768ULL * 1024ULL * 1024ULL;
    static constexpr uint64_t MAX_OBJ_DISK_CACHE_BYTES = 15ULL * 1024ULL * 1024ULL * 1024ULL;

    struct RawPacket {
        std::vector<uint8_t> bytes;
        int64_t pts = 0;
    };

    struct WorkChunk {
        size_t startAu = 0;
        size_t endAu = 0;
        size_t prerollStart = 0;
    };

    std::wstring filepath;
    std::wstring diskCachePath;
    uint32_t sampleRate = 48000;
    uint32_t objectCount = 16;
    uint32_t updateRate = 256;
    uint64_t totalSamples = 0;
    uint64_t diskDataBaseOffset = 0;
    uint64_t chunkMaxPcmBytes = 0;
    uint64_t chunkMaxPoseBytes = 0;
    uint64_t chunkDiskStride = 0;
    bool     diskCacheEnabled = false;
    std::wstring statusNote;
    std::wstring lastErrorMsg;

    std::vector<RawPacket>      packets;
    std::vector<WorkChunk>      chunks;
    std::vector<JocObjChunkBuf> chunkBuffers;
    // 0 = pendiente, 1 = en proceso, 2 = listo en RAM, 3 = listo en %TEMP%
    std::unique_ptr<std::atomic<uint8_t>[]> chunkState;

    std::mutex schedMtx;
    std::mutex diskMtx;
    HANDLE     hDiskFile = INVALID_HANDLE_VALUE;

    std::atomic<uint64_t> lfeMask{ 1ULL };
    std::atomic<size_t>   allocatedRamBytes{ 0 };
    std::atomic<size_t>   packetsRamBytes{ 0 };
    std::atomic<size_t>   priorityChunk{ 0 };
    std::atomic<size_t>   completedRamChunks{ 0 };
    std::atomic<size_t>   decodedCpuSamples{ 0 };
    std::atomic<bool>     fullyInRam{ false };
    std::atomic<int>      failCount{ 0 };
    std::atomic<bool>     fatalDecodeError{ false };

    std::atomic<bool>     timingStarted{ false };
    std::chrono::steady_clock::time_point decodeStartTime;
    double                finalSpeedX = 0.0;

    ~JocObjTrackCache() {
        std::lock_guard<std::mutex> lk(diskMtx);
        if (hDiskFile != INVALID_HANDLE_VALUE) {
            CloseHandle(hDiskFile);
            hDiskFile = INVALID_HANDLE_VALUE;
        }
    }

    bool IsLfeObject(uint32_t o) const {
        if (o >= 64) return false;
        return ((lfeMask.load(std::memory_order_acquire) >> o) & 1ULL) != 0;
    }

    uint32_t GetDynamicObjectCount() const {
        uint32_t cnt = 0;
        for (uint32_t o = 0; o < objectCount; ++o) {
            if (!IsLfeObject(o)) cnt++;
        }
        return cnt;
    }

    size_t GetCurrentRamBytes() const {
        return allocatedRamBytes.load(std::memory_order_relaxed) +
               packetsRamBytes.load(std::memory_order_relaxed);
    }

    bool IsFullyInRam() const { return fullyInRam.load(std::memory_order_acquire); }
    bool HasFatalError() const { return fatalDecodeError.load(std::memory_order_acquire); }

    double GetDecodedPercent() const {
        if (chunks.empty()) return 0.0;
        size_t done = completedRamChunks.load(std::memory_order_relaxed);
        return std::min(100.0, (100.0 * static_cast<double>(done)) / static_cast<double>(chunks.size()));
    }

    double GetAverageSpeedX() const {
        if (IsFullyInRam() && finalSpeedX > 0.0) return finalSpeedX;
        if (!timingStarted.load(std::memory_order_acquire)) return 0.0;
        double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - decodeStartTime).count();
        if (elapsed < 0.15) return 0.0;
        double decSec = static_cast<double>(decodedCpuSamples.load(std::memory_order_relaxed)) / static_cast<double>(sampleRate);
        return decSec / elapsed;
    }

    bool HasWorkPending() const {
        if (fullyInRam.load(std::memory_order_acquire) || chunks.empty()) return false;
        bool fatal = fatalDecodeError.load(std::memory_order_acquire);
        for (size_t i = 0; i < chunks.size(); ++i) {
            uint8_t st = chunkState[i].load(std::memory_order_relaxed);
            if (st == 3) return true;
            if (st == 0 && !fatal) return true;
        }
        return false;
    }

    bool ClaimNextChunk(size_t& outIdx, bool& outFromDisk) {
        std::lock_guard<std::mutex> lk(schedMtx);
        if (fullyInRam.load(std::memory_order_acquire) || chunks.empty()) return false;

        size_t total = chunks.size();
        size_t start = priorityChunk.load(std::memory_order_acquire) % total;

        for (size_t off = 0; off < total; ++off) {
            size_t idx = (start + off) % total;
            if (chunkState[idx].load(std::memory_order_relaxed) == 3) {
                chunkState[idx].store(1, std::memory_order_release);
                outFromDisk = true;
                outIdx = idx;
                return true;
            }
        }

        if (fatalDecodeError.load(std::memory_order_acquire)) return false;

        for (size_t off = 0; off < total; ++off) {
            size_t idx = (start + off) % total;
            if (chunkState[idx].load(std::memory_order_relaxed) == 0) {
                chunkState[idx].store(1, std::memory_order_release);
                outFromDisk = false;
                if (!timingStarted.exchange(true, std::memory_order_acq_rel)) {
                    decodeStartTime = std::chrono::steady_clock::now();
                }
                outIdx = idx;
                return true;
            }
        }
        return false;
    }

    bool TryClaimSpecificChunk(size_t idx) {
        std::lock_guard<std::mutex> lk(schedMtx);
        if (idx >= chunks.size() || fullyInRam.load(std::memory_order_acquire)) return false;
        if (chunkState[idx].load(std::memory_order_relaxed) == 0) {
            chunkState[idx].store(1, std::memory_order_release);
            if (!timingStarted.exchange(true, std::memory_order_acq_rel)) {
                decodeStartTime = std::chrono::steady_clock::now();
            }
            return true;
        }
        return false;
    }

    void RevertChunk(size_t cIdx, bool wasFromDisk) {
        std::lock_guard<std::mutex> lk(schedMtx);
        if (cIdx < chunks.size() && chunkState[cIdx].load(std::memory_order_relaxed) == 1) {
            chunkState[cIdx].store(wasFromDisk ? 3 : 0, std::memory_order_release);
        }
    }

    void CommitChunkToRam(size_t cIdx, JocObjChunkBuf&& block, size_t writtenSamples, bool fromDisk) {
        size_t bytes = block.pcm.size() * sizeof(int16_t) + block.poses.size() * sizeof(float);
        chunkBuffers[cIdx] = std::move(block);
        allocatedRamBytes.fetch_add(bytes, std::memory_order_relaxed);
        if (!fromDisk) {
            decodedCpuSamples.fetch_add(writtenSamples, std::memory_order_relaxed);
        }
        chunkState[cIdx].store(2, std::memory_order_release);

        size_t doneNow = completedRamChunks.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (doneNow >= chunks.size()) {
            std::lock_guard<std::mutex> lk(schedMtx);
            if (!fullyInRam.load(std::memory_order_acquire)) {
                if (timingStarted.load(std::memory_order_relaxed)) {
                    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - decodeStartTime).count();
                    if (elapsed > 0.1) {
                        finalSpeedX = (static_cast<double>(decodedCpuSamples.load(std::memory_order_relaxed)) / static_cast<double>(sampleRate)) / elapsed;
                    }
                }
                fullyInRam.store(true, std::memory_order_release);
                packets.clear();
                packets.shrink_to_fit();
                packetsRamBytes.store(0, std::memory_order_relaxed);
            }
        }
    }

    void PersistLfeMaskToDisk(uint64_t mask) {
        lfeMask.store(mask, std::memory_order_release);
        std::lock_guard<std::mutex> lk(diskMtx);
        if (!diskCacheEnabled || hDiskFile == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(offsetof(JocObjDiskHeader, lfeMask));
        if (SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) {
            DWORD wr = 0;
            WriteFile(hDiskFile, &mask, sizeof(mask), &wr, nullptr);
        }
    }

    bool ReadChunkFromDisk(size_t cIdx, JocObjChunkBuf& outBuf) {
        std::lock_guard<std::mutex> lk(diskMtx);
        if (hDiskFile == INVALID_HANDLE_VALUE || cIdx >= chunks.size()) return false;

        size_t sampleCnt = (chunks[cIdx].endAu - chunks[cIdx].startAu) * SAMPLES_PER_AU;
        size_t poseCnt = (sampleCnt + updateRate - 1) / updateRate;
        size_t pcmBytes = sampleCnt * objectCount * sizeof(int16_t);
        size_t poseBytes = poseCnt * objectCount * 3ULL * sizeof(float);

        outBuf.pcm.resize(sampleCnt * objectCount);
        outBuf.poses.resize(poseCnt * objectCount * 3ULL);

        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(diskDataBaseOffset + cIdx * chunkDiskStride);
        if (!SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) return false;

        DWORD rd = 0;
        if (!ReadFile(hDiskFile, outBuf.pcm.data(), static_cast<DWORD>(pcmBytes), &rd, nullptr) || rd != pcmBytes) {
            return false;
        }

        pos.QuadPart = static_cast<LONGLONG>(diskDataBaseOffset + cIdx * chunkDiskStride + chunkMaxPcmBytes);
        if (!SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) return false;
        if (!ReadFile(hDiskFile, outBuf.poses.data(), static_cast<DWORD>(poseBytes), &rd, nullptr) || rd != poseBytes) {
            return false;
        }
        return true;
    }

    void WriteChunkToDisk(size_t cIdx) {
        std::lock_guard<std::mutex> lk(diskMtx);
        if (!diskCacheEnabled || hDiskFile == INVALID_HANDLE_VALUE || cIdx >= chunks.size()) return;
        const auto& cb = chunkBuffers[cIdx];
        if (cb.pcm.empty() || cb.poses.empty()) return;

        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(diskDataBaseOffset + cIdx * chunkDiskStride);
        if (!SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) return;

        DWORD wr = 0;
        DWORD pcmBytes = static_cast<DWORD>(cb.pcm.size() * sizeof(int16_t));
        if (!WriteFile(hDiskFile, cb.pcm.data(), pcmBytes, &wr, nullptr) || wr != pcmBytes) return;

        pos.QuadPart = static_cast<LONGLONG>(diskDataBaseOffset + cIdx * chunkDiskStride + chunkMaxPcmBytes);
        if (!SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) return;

        DWORD poseBytes = static_cast<DWORD>(cb.poses.size() * sizeof(float));
        if (!WriteFile(hDiskFile, cb.poses.data(), poseBytes, &wr, nullptr) || wr != poseBytes) return;

        LARGE_INTEGER bmPos{};
        bmPos.QuadPart = static_cast<LONGLONG>(sizeof(JocObjDiskHeader) + cIdx);
        if (SetFilePointerEx(hDiskFile, bmPos, nullptr, FILE_BEGIN)) {
            uint8_t flag = 1;
            WriteFile(hDiskFile, &flag, 1, &wr, nullptr);
        }
    }

    void DrawBufferedSegments(HDC hdc, const RECT& rcChannel) const {
        if (chunks.empty()) return;
        int w = static_cast<int>(rcChannel.right - rcChannel.left);
        if (w <= 2) return;

        HBRUSH brRam  = CreateSolidBrush(RGB(45, 185, 130));
        HBRUSH brDisk = CreateSolidBrush(RGB(55, 135, 185));
        HBRUSH brWork = CreateSolidBrush(RGB(215, 170, 55));

        size_t totalChunks = chunks.size();
        for (size_t i = 0; i < totalChunks; ++i) {
            uint8_t st = chunkState[i].load(std::memory_order_relaxed);
            if (st == 0) continue;
            int x0 = rcChannel.left + static_cast<int>((i * static_cast<size_t>(w)) / totalChunks);
            int x1 = rcChannel.left + static_cast<int>(((i + 1) * static_cast<size_t>(w)) / totalChunks);
            if (x1 <= x0) x1 = x0 + 1;
            RECT segRc = { x0, rcChannel.top + 1, std::min<LONG>(rcChannel.right, x1), rcChannel.bottom - 1 };
            HBRUSH br = (st == 2) ? brRam : ((st == 3) ? brDisk : brWork);
            FillRect(hdc, &segRc, br);
        }

        DeleteObject(brRam);
        DeleteObject(brDisk);
        DeleteObject(brWork);
    }

    static std::wstring BuildDiskPath(const std::wstring& sourceFile) {
        std::wstring dir = JocDiskCacheUtils::GetCacheDir();
        if (dir.empty()) return L"";
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(sourceFile.c_str(), GetFileExInfoStandard, &fad)) return L"";
        uint64_t h = JocDiskCacheUtils::HashFnv1a64(sourceFile.data(), sourceFile.size() * sizeof(wchar_t));
        h = JocDiskCacheUtils::HashFnv1a64(&fad.nFileSizeHigh, sizeof(fad.nFileSizeHigh), h);
        h = JocDiskCacheUtils::HashFnv1a64(&fad.nFileSizeLow, sizeof(fad.nFileSizeLow), h);
        h = JocDiskCacheUtils::HashFnv1a64(&fad.ftLastWriteTime, sizeof(fad.ftLastWriteTime), h);
        wchar_t name[64];
        std::swprintf(name, 64, L"\\joc_obj_%016llX.m360o", static_cast<unsigned long long>(h));
        return dir + name;
    }

    static void EnforceObjDiskBudget(const std::wstring& keepPath) {
        std::wstring dir = JocDiskCacheUtils::GetCacheDir();
        if (dir.empty()) return;
        struct Entry { std::wstring path; uint64_t phys; uint64_t wt; };
        std::vector<Entry> files;
        uint64_t totalBytes = 0;

        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\*.m360o").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring fp = dir + L"\\" + fd.cFileName;
            uint64_t logSz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            uint64_t phys = JocDiskCacheUtils::GetPhysicalFileSize(fp, logSz);
            uint64_t wt = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            files.push_back({ fp, phys, wt });
            totalBytes += phys;
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        if (totalBytes <= MAX_OBJ_DISK_CACHE_BYTES) return;
        std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.wt < b.wt; });
        for (const auto& f : files) {
            if (totalBytes <= MAX_OBJ_DISK_CACHE_BYTES) break;
            if (_wcsicmp(f.path.c_str(), keepPath.c_str()) == 0) continue;
            if (DeleteFileW(f.path.c_str())) {
                totalBytes = (totalBytes > f.phys) ? (totalBytes - f.phys) : 0;
            }
        }
    }
};

class JocObjectsEngine {
public:
    ~JocObjectsEngine() {
        ShutdownPool();
    }

    bool EnsureEngineReady(std::wstring& outErr) {
        outErr.clear();
        if (!m_cavernChecked || m_cavernCliPath.empty()) {
            m_cavernCliPath = Joc714RamEngine::FindCavernCliPath();
            m_cavernChecked = true;
        }
        if (m_cavernCliPath.empty()) {
            outErr = L"CavernCli.exe no encontrado (verifica CavernCli\\bin\\Release).";
            return false;
        }
        EnsurePoolStarted();
        return true;
    }

    static std::shared_ptr<JocObjTrackCache> BuildCacheFromFile(const std::wstring& filepath,
                                                                uint32_t expectedSampleRate,
                                                                std::wstring& outErrorNote) {
        outErrorNote.clear();
        auto cache = std::make_shared<JocObjTrackCache>();
        cache->filepath = filepath;
        cache->sampleRate = (expectedSampleRate > 0) ? expectedSampleRate : 48000;
        cache->updateRate = 256;
        cache->diskCachePath = JocObjTrackCache::BuildDiskPath(filepath);

        auto InitDiskStrides = [&](uint32_t objCnt, uint32_t updRate) {
            cache->objectCount = objCnt;
            cache->updateRate = updRate;
            size_t maxPoses = (JocObjTrackCache::CHUNK_MAX_SAMPLES + updRate - 1) / updRate;
            cache->chunkMaxPcmBytes  = static_cast<uint64_t>(JocObjTrackCache::CHUNK_MAX_SAMPLES) * objCnt * sizeof(int16_t);
            cache->chunkMaxPoseBytes = static_cast<uint64_t>(maxPoses) * objCnt * 3ULL * sizeof(float);
            cache->chunkDiskStride   = cache->chunkMaxPcmBytes + cache->chunkMaxPoseBytes;
        };

        size_t diskHitChunks = 0;
        bool needDemux = true;

        if (!cache->diskCachePath.empty()) {
            HANDLE hEx = CreateFileW(cache->diskCachePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hEx != INVALID_HANDLE_VALUE) {
                JocObjDiskHeader hdr{};
                DWORD rd = 0;
                if (ReadFile(hEx, &hdr, sizeof(hdr), &rd, nullptr) && rd == sizeof(hdr) &&
                    hdr.magic == 0x4F303633u && hdr.version == 2 &&
                    hdr.numChunks > 0 && hdr.totalSamples > 0 &&
                    hdr.objectCount >= 2 && hdr.objectCount <= MAX_JOC_NATIVE_OBJECTS &&
                    hdr.updateRate >= 64 && hdr.updateRate <= 4096) {
                    std::vector<uint8_t> bitmap(hdr.numChunks, 0);
                    if (ReadFile(hEx, bitmap.data(), hdr.numChunks, &rd, nullptr) && rd == hdr.numChunks) {
                        cache->sampleRate = hdr.sampleRate;
                        cache->totalSamples = hdr.totalSamples;
                        cache->lfeMask.store(hdr.lfeMask, std::memory_order_release);
                        InitDiskStrides(hdr.objectCount, hdr.updateRate);
                        cache->diskDataBaseOffset = sizeof(JocObjDiskHeader) + hdr.numChunks;
                        cache->hDiskFile = hEx;
                        cache->diskCacheEnabled = true;

                        size_t totalAus = static_cast<size_t>(hdr.totalSamples / JocObjTrackCache::SAMPLES_PER_AU);
                        cache->chunks.reserve(hdr.numChunks);
                        for (size_t s = 0; s < totalAus; s += JocObjTrackCache::CHUNK_AUS) {
                            JocObjTrackCache::WorkChunk wc{};
                            wc.startAu = s;
                            wc.endAu = std::min(totalAus, s + JocObjTrackCache::CHUNK_AUS);
                            wc.prerollStart = (s >= JocObjTrackCache::PREROLL_AUS) ? (s - JocObjTrackCache::PREROLL_AUS) : 0;
                            cache->chunks.push_back(wc);
                        }
                        cache->chunkBuffers.resize(cache->chunks.size());
                        cache->chunkState.reset(new std::atomic<uint8_t>[cache->chunks.size()]);
                        for (size_t i = 0; i < cache->chunks.size(); ++i) {
                            if (i < bitmap.size() && bitmap[i] == 1) {
                                cache->chunkState[i].store(3, std::memory_order_relaxed);
                                diskHitChunks++;
                            } else {
                                cache->chunkState[i].store(0, std::memory_order_relaxed);
                            }
                        }
                        if (diskHitChunks == cache->chunks.size()) needDemux = false;
                    } else {
                        CloseHandle(hEx);
                    }
                } else {
                    CloseHandle(hEx);
                }
            }
        }

        if (needDemux) {
            int utf8Len = WideCharToMultiByte(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), NULL, 0, NULL, NULL);
            std::string utf8Path(static_cast<size_t>(utf8Len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), &utf8Path[0], utf8Len, NULL, NULL);

            AVFormatContext* fmt = nullptr;
            if (avformat_open_input(&fmt, utf8Path.c_str(), nullptr, nullptr) < 0 ||
                avformat_find_stream_info(fmt, nullptr) < 0) {
                outErrorNote = L"No se pudo abrir contenedor para JOC Objetos 3D.";
                return nullptr;
            }
            int audioIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
            if (audioIdx < 0 || fmt->streams[audioIdx]->codecpar->codec_id != AV_CODEC_ID_EAC3) {
                avformat_close_input(&fmt);
                outErrorNote = L"La pista no es E-AC-3.";
                return nullptr;
            }

            AVPacket* pkt = av_packet_alloc();
            std::vector<uint8_t> oamdBuf;
            bool hasAnyOamd = false;
            uint32_t detectedObjCount = 16;
            uint64_t detectedLfeMask = 1ULL;
            size_t totalPktBytes = 0;

            while (av_read_frame(fmt, pkt) >= 0) {
                if (pkt->stream_index == audioIdx && pkt->data && pkt->size > 0) {
                    if (!hasAnyOamd) {
                        OamdFrameSnapshot snap{};
                        if (ExtractOamdPayloadFromEac3Packet(pkt->data, static_cast<size_t>(pkt->size), oamdBuf) &&
                            ParseOamdAbsoluteFrame(oamdBuf, snap)) {
                            hasAnyOamd = true;
                            if (snap.objectCount >= 2 && snap.objectCount <= static_cast<int>(MAX_JOC_NATIVE_OBJECTS)) {
                                detectedObjCount = static_cast<uint32_t>(snap.objectCount);
                            }
                            detectedLfeMask = snap.slots[0].valid ? 1ULL : 0ULL;
                        }
                    }
                    JocObjTrackCache::RawPacket rp{};
                    rp.bytes.assign(pkt->data, pkt->data + pkt->size);
                    rp.pts = pkt->pts;
                    totalPktBytes += rp.bytes.size();
                    cache->packets.push_back(std::move(rp));
                }
                av_packet_unref(pkt);
            }
            av_packet_free(&pkt);
            avformat_close_input(&fmt);

            if (cache->packets.empty() || !hasAnyOamd) {
                outErrorNote = L"E-AC-3 sin metadatos JOC/OAMD (usando cama est\u00E1ndar).";
                return nullptr;
            }

            cache->packetsRamBytes.store(totalPktBytes, std::memory_order_relaxed);

            if (cache->chunks.empty()) {
                InitDiskStrides(detectedObjCount, 256);
                cache->lfeMask.store(detectedLfeMask, std::memory_order_release);

                size_t pktCount = cache->packets.size();
                cache->totalSamples = static_cast<uint64_t>(pktCount) * JocObjTrackCache::SAMPLES_PER_AU;
                size_t estRam = static_cast<size_t>(cache->totalSamples) * detectedObjCount * sizeof(int16_t);
                if (estRam > JocObjTrackCache::MAX_SINGLE_TRACK_RAM_BYTES) {
                    double reqMiB = static_cast<double>(estRam) / (1024.0 * 1024.0);
                    wchar_t buf[200];
                    std::swprintf(buf, 200, L"Pista demasiado larga para Objetos 3D (%.0f MiB > 768 MiB). Usa Cavern 7.1.4.", reqMiB);
                    outErrorNote = buf;
                    return nullptr;
                }

                for (size_t s = 0; s < pktCount; s += JocObjTrackCache::CHUNK_AUS) {
                    JocObjTrackCache::WorkChunk wc{};
                    wc.startAu = s;
                    wc.endAu = std::min(pktCount, s + JocObjTrackCache::CHUNK_AUS);
                    wc.prerollStart = (s >= JocObjTrackCache::PREROLL_AUS) ? (s - JocObjTrackCache::PREROLL_AUS) : 0;
                    cache->chunks.push_back(wc);
                }
                cache->chunkBuffers.resize(cache->chunks.size());
                cache->chunkState.reset(new std::atomic<uint8_t>[cache->chunks.size()]);
                for (size_t i = 0; i < cache->chunks.size(); ++i) {
                    cache->chunkState[i].store(0, std::memory_order_relaxed);
                }

                if (!cache->diskCachePath.empty()) {
                    JocObjTrackCache::EnforceObjDiskBudget(cache->diskCachePath);
                    HANDLE hNew = CreateFileW(cache->diskCachePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS,
                                              FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (hNew != INVALID_HANDLE_VALUE) {
                        DWORD tmpOut = 0;
                        DeviceIoControl(hNew, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &tmpOut, nullptr);

                        JocObjDiskHeader hdr{};
                        hdr.sampleRate = cache->sampleRate;
                        hdr.objectCount = cache->objectCount;
                        hdr.updateRate = cache->updateRate;
                        hdr.numChunks = static_cast<uint32_t>(cache->chunks.size());
                        hdr.totalSamples = cache->totalSamples;
                        hdr.lfeMask = detectedLfeMask;

                        std::vector<uint8_t> emptyBitmap(hdr.numChunks, 0);
                        DWORD wr = 0;
                        if (WriteFile(hNew, &hdr, sizeof(hdr), &wr, nullptr) &&
                            WriteFile(hNew, emptyBitmap.data(), hdr.numChunks, &wr, nullptr)) {
                            cache->diskDataBaseOffset = sizeof(JocObjDiskHeader) + hdr.numChunks;
                            cache->hDiskFile = hNew;
                            cache->diskCacheEnabled = true;
                        } else {
                            CloseHandle(hNew);
                        }
                    }
                }
            }
        }

        wchar_t note[240];
        if (diskHitChunks == cache->chunks.size() && !cache->chunks.empty()) {
            std::swprintf(note, 240, L"JOC Objetos 3D (Cavern): %u pistas restauradas desde cach\u00E9 %%TEMP%% (0%% CPU).", cache->objectCount);
        } else if (diskHitChunks > 0) {
            std::swprintf(note, 240, L"JOC Objetos 3D (Cavern): %u pistas (%zu/%zu bloques en %%TEMP%%).",
                          cache->objectCount, diskHitChunks, cache->chunks.size());
        } else {
            std::swprintf(note, 240, L"JOC Objetos 3D (Cavern): %u pistas progresivas (LFE + Objetos Nativos).", cache->objectCount);
        }
        cache->statusNote = note;
        return cache;
    }

    void AttachActiveCache(const std::shared_ptr<JocObjTrackCache>& cache, uint64_t resumeSample) {
        if (cache) EnsurePoolStarted();
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            m_activeCache = cache;
            for (uint32_t i = 0; i < MAX_JOC_NATIVE_OBJECTS; ++i) {
                m_objActivity[i].store(0.0f, std::memory_order_relaxed);
            }
            if (cache) {
                uint64_t clamped = (resumeSample < cache->totalSamples) ? resumeSample : 0;
                m_readSampleCursor.store(clamped, std::memory_order_release);
                size_t startChunk = static_cast<size_t>((clamped / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
                if (startChunk < cache->chunks.size()) {
                    cache->priorityChunk.store(startChunk, std::memory_order_release);
                }
            }
            m_workGeneration.fetch_add(1, std::memory_order_acq_rel);
        }
        m_workersPaused.store(false, std::memory_order_release);
        m_cv.notify_all();
    }

    void DetachActiveCache() {
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            m_activeCache.reset();
            m_workGeneration.fetch_add(1, std::memory_order_acq_rel);
        }
        m_cv.notify_all();
        for (int i = 0; i < 300 && m_activeWorkerRuns.load(std::memory_order_acquire) > 0; ++i) {
            Sleep(5);
        }
    }

    void SetWorkersPaused(bool paused) {
        m_workersPaused.store(paused, std::memory_order_release);
        if (!paused) m_cv.notify_all();
    }

    void ShutdownPool() {
        m_stopPool.store(true, std::memory_order_release);
        m_workersPaused.store(false, std::memory_order_release);
        m_cv.notify_all();
        if (m_worker.joinable()) m_worker.join();
        std::lock_guard<std::mutex> lk(m_poolMtx);
        m_activeCache.reset();
        m_poolStarted = false;
    }

    bool IsActive() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache != nullptr;
    }

    bool IsActiveFullyDecoded() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache && m_activeCache->IsFullyInRam();
    }

    bool HasFatalError() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache && m_activeCache->HasFatalError();
    }

    double GetDecodedPercent() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache ? m_activeCache->GetDecodedPercent() : 0.0;
    }

    double GetAverageSpeedX() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache ? m_activeCache->GetAverageSpeedX() : 0.0;
    }

    uint32_t GetDynamicObjectCount() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache ? m_activeCache->GetDynamicObjectCount() : 0;
    }

    void SeekToSample(uint64_t samplePos) {
        std::shared_ptr<JocObjTrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (!cache) return;
        uint64_t clamped = (cache->totalSamples > 0) ? std::min<uint64_t>(samplePos, cache->totalSamples - 1) : 0;
        m_readSampleCursor.store(clamped, std::memory_order_release);
        size_t targetChunk = static_cast<size_t>((clamped / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
        if (targetChunk < cache->chunks.size()) {
            cache->priorityChunk.store(targetChunk, std::memory_order_release);
        }
        m_cv.notify_all();
    }

    void DrawBufferedSegments(HDC hdc, const RECT& rcChannel) const {
        std::shared_ptr<JocObjTrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (cache) cache->DrawBufferedSegments(hdc, rcChannel);
    }

    // Devuelve los objetos dinamicos con sus coordenadas ADM reales + nivel de audio en dB (estilo Cubase)
    int SampleVisualObjects(uint64_t samplePos, AdmVisualObject* outArr, int maxCount) const {
        std::shared_ptr<JocObjTrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (!cache || !outArr || maxCount <= 0 || cache->chunks.empty()) return 0;

        uint64_t clamped = (cache->totalSamples > 0) ? std::min<uint64_t>(samplePos, cache->totalSamples - 1) : 0;
        size_t cIdx = static_cast<size_t>((clamped / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
        if (cIdx >= cache->chunks.size() || cache->chunkState[cIdx].load(std::memory_order_acquire) != 2) {
            return 0;
        }

        const auto& cb = cache->chunkBuffers[cIdx];
        uint64_t chunkStart = cache->chunks[cIdx].startAu * JocObjTrackCache::SAMPLES_PER_AU;
        uint64_t offInChunk = (clamped >= chunkStart) ? (clamped - chunkStart) : 0;
        size_t totalPoses = cb.poses.size() / (static_cast<size_t>(cache->objectCount) * 3ULL);
        if (totalPoses == 0) return 0;

        double poseF = static_cast<double>(offInChunk) / static_cast<double>(cache->updateRate);
        size_t p0 = std::min<size_t>(static_cast<size_t>(poseF), totalPoses - 1);
        size_t p1 = std::min<size_t>(p0 + 1, totalPoses - 1);
        float alpha = std::clamp(static_cast<float>(poseF - static_cast<double>(p0)), 0.0f, 1.0f);

        int written = 0;
        int dispId = 0;
        for (uint32_t o = 0; o < cache->objectCount && written < maxCount; ++o) {
            if (cache->IsLfeObject(o)) continue;
            dispId++;

            size_t i0 = (p0 * cache->objectCount + o) * 3ULL;
            size_t i1 = (p1 * cache->objectCount + o) * 3ULL;
            float ax = cb.poses[i0 + 0] + (cb.poses[i1 + 0] - cb.poses[i0 + 0]) * alpha;
            float ay = cb.poses[i0 + 1] + (cb.poses[i1 + 1] - cb.poses[i0 + 1]) * alpha;
            float az = cb.poses[i0 + 2] + (cb.poses[i1 + 2] - cb.poses[i0 + 2]) * alpha;

            float rawAct = (o < MAX_JOC_NATIVE_OBJECTS) ? m_objActivity[o].load(std::memory_order_relaxed) : 0.0f;
            float db = (rawAct > 0.0001f) ? (20.0f * std::log10(rawAct)) : -60.0f;
            float normLvl = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);

            AdmVisualObject& vo = outArr[written++];
            vo.id    = dispId;
            vo.x     = std::clamp((ax + 1.0f) * 0.5f, 0.0f, 1.0f);
            vo.y     = std::clamp((1.0f - ay) * 0.5f, 0.0f, 1.0f);
            vo.z     = std::clamp(az, 0.0f, 1.0f);
            vo.size  = 0.0f;
            vo.level = normLvl;
            vo.valid = true;
        }
        return written;
    }

    // Proyeccion a 12 buses 7.1.4 (respaldo para Binaural Interno / Modo Crudo)
    uint32_t ReadProjected12ChBlock(float* outInterleaved12, uint32_t framesRequested,
                                    bool& outHitEof, bool& outNeedsBuffering) {
        outHitEof = false;
        outNeedsBuffering = false;
        std::fill(outInterleaved12, outInterleaved12 + static_cast<size_t>(framesRequested) * 12ULL, 0.0f);

        std::shared_ptr<JocObjTrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (!cache) return 0;

        uint64_t cur = m_readSampleCursor.load(std::memory_order_acquire);
        if (cur >= cache->totalSamples) {
            outHitEof = true;
            return 0;
        }

        size_t startChunk = static_cast<size_t>((cur / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
        if (startChunk < cache->chunks.size() && cache->chunkState[startChunk].load(std::memory_order_acquire) != 2) {
            cache->priorityChunk.store(startChunk, std::memory_order_release);
            m_cv.notify_all();
            outNeedsBuffering = true;
            return 0;
        }

        constexpr float kUnpack = CAVERN_UNPACK_SCALE / 32767.0f;
        uint32_t objCnt = cache->objectCount;
        float objPeak[MAX_JOC_NATIVE_OBJECTS] = { 0.0f };
        uint32_t copied = 0;

        while (copied < framesRequested && cur < cache->totalSamples) {
            size_t cIdx = static_cast<size_t>((cur / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
            if (cIdx >= cache->chunks.size()) break;
            if (cache->chunkState[cIdx].load(std::memory_order_acquire) != 2) {
                cache->priorityChunk.store(cIdx, std::memory_order_release);
                m_cv.notify_all();
                if (copied == 0) outNeedsBuffering = true;
                break;
            }

            uint64_t cStart = cache->chunks[cIdx].startAu * JocObjTrackCache::SAMPLES_PER_AU;
            uint64_t cEnd   = std::min<uint64_t>(cache->totalSamples, cache->chunks[cIdx].endAu * JocObjTrackCache::SAMPLES_PER_AU);
            uint64_t off    = cur - cStart;
            uint32_t step   = static_cast<uint32_t>(std::min<uint64_t>(framesRequested - copied, cEnd - cur));

            const auto& cb = cache->chunkBuffers[cIdx];
            size_t totalPoses = cb.poses.size() / (static_cast<size_t>(objCnt) * 3ULL);
            size_t poseIdx = (totalPoses > 0) ? std::min<size_t>(static_cast<size_t>((off + step / 2) / cache->updateRate), totalPoses - 1) : 0;

            float weights[MAX_JOC_NATIVE_OBJECTS][12]{};
            for (uint32_t o = 0; o < objCnt && o < MAX_JOC_NATIVE_OBJECTS; ++o) {
                if (!cache->IsLfeObject(o) && totalPoses > 0) {
                    size_t pi = (poseIdx * objCnt + o) * 3ULL;
                    ComputeObjectWeights714(cb.poses[pi + 0], cb.poses[pi + 1], cb.poses[pi + 2], weights[o]);
                }
            }

            for (uint32_t f = 0; f < step; ++f) {
                const int16_t* src = &cb.pcm[(off + f) * objCnt];
                float* dst = outInterleaved12 + (copied + f) * 12ULL;
                for (uint32_t o = 0; o < objCnt && o < MAX_JOC_NATIVE_OBJECTS; ++o) {
                    float smp = static_cast<float>(src[o]) * kUnpack;
                    float a = std::fabs(smp);
                    if (a > objPeak[o]) objPeak[o] = a;

                    if (cache->IsLfeObject(o)) {
                        dst[3] += smp;
                    } else {
                        for (int b = 0; b < 12; ++b) {
                            if (weights[o][b] > 0.0001f) dst[b] += smp * weights[o][b];
                        }
                    }
                }
            }

            cur += step;
            copied += step;
        }

        for (uint32_t o = 0; o < objCnt && o < MAX_JOC_NATIVE_OBJECTS; ++o) {
            float prev = m_objActivity[o].load(std::memory_order_relaxed);
            m_objActivity[o].store((objPeak[o] > prev) ? objPeak[o] : (prev * 0.88f), std::memory_order_relaxed);
        }

        m_readSampleCursor.store(cur, std::memory_order_release);
        if (cur >= cache->totalSamples && copied < framesRequested) outHitEof = true;
        return copied;
    }

    // Sesion nativa ISpatialAudioClient: envia los 15 objetos dinamicos + LFE directo a Dolby Access
    SpatialRunResult RunJocObjectsSpatialSession(const AdmHostBridge& host, int readyStateValue,
                                                 std::atomic<bool>* pBufferingFlag) {
        std::shared_ptr<JocObjTrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (!cache) return SPATIAL_RUN_UNAVAILABLE;

        IMMDeviceEnumerator* pEnum = nullptr;
        IMMDevice* pDev = nullptr;
        ISpatialAudioClient* pClient = nullptr;
        IAudioFormatEnumerator* pFmtEnum = nullptr;
        ISpatialAudioObjectRenderStream* pStream = nullptr;
        HANDLE hBufEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

        auto Cleanup = [&]() {
            if (hBufEvent) CloseHandle(hBufEvent);
            if (pStream)   pStream->Release();
            if (pFmtEnum)  pFmtEnum->Release();
            if (pClient)   pClient->Release();
            if (pDev)      pDev->Release();
            if (pEnum)     pEnum->Release();
            if (pBufferingFlag) pBufferingFlag->store(false, std::memory_order_release);
            host.pSpatialActive->store(false, std::memory_order_release);
            host.pSpatialDynamicMode->store(false, std::memory_order_release);
            if (host.pAdmNativeSpatialActive) host.pAdmNativeSpatialActive->store(false, std::memory_order_release);
        };

        HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator_Spatial, NULL, CLSCTX_ALL,
                                      IID_IMMDeviceEnumerator_Spatial, reinterpret_cast<void**>(&pEnum));
        if (SUCCEEDED(hr)) hr = pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDev);
        if (SUCCEEDED(hr)) hr = pDev->Activate(IID_ISpatialAudioClient_Local, CLSCTX_INPROC_SERVER, NULL, reinterpret_cast<void**>(&pClient));
        if (FAILED(hr) || !pClient || !hBufEvent) {
            Cleanup();
            return SPATIAL_RUN_UNAVAILABLE;
        }

        const uint32_t objCnt = cache->objectCount;
        bool hasLfe = (cache->lfeMask.load(std::memory_order_acquire) != 0);
        uint32_t dynNeeded = cache->GetDynamicObjectCount();

        UINT32 maxDynSupported = 0;
        pClient->GetMaxDynamicObjectCount(&maxDynSupported);
        if (maxDynSupported < dynNeeded || dynNeeded == 0) {
            Cleanup();
            return SPATIAL_RUN_UNAVAILABLE;
        }

        WAVEFORMATEX* pChosenWfx = nullptr;
        if (SUCCEEDED(pClient->GetSupportedAudioObjectFormatEnumerator(&pFmtEnum)) && pFmtEnum) {
            UINT32 cnt = 0;
            pFmtEnum->GetCount(&cnt);
            for (UINT32 i = 0; i < cnt; ++i) {
                WAVEFORMATEX* cand = nullptr;
                if (SUCCEEDED(pFmtEnum->GetFormat(i, &cand)) && cand) {
                    bool isMonoFlt32 = (cand->nChannels == 1 && cand->wBitsPerSample == 32 &&
                                        (cand->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || cand->wFormatTag == WAVE_FORMAT_EXTENSIBLE));
                    if (isMonoFlt32 && cand->nSamplesPerSec == cache->sampleRate) {
                        pChosenWfx = cand;
                        break;
                    }
                }
            }
        }
        if (!pChosenWfx) {
            Cleanup();
            return SPATIAL_RUN_UNAVAILABLE;
        }

        UINT32 maxFrameCount = 0;
        pClient->GetMaxFrameCount(pChosenWfx, &maxFrameCount);
        if (maxFrameCount < 512) maxFrameCount = 4096;

        SpatialAudioObjectRenderStreamActivationParams params{};
        params.ObjectFormat          = pChosenWfx;
        params.StaticObjectTypeMask  = hasLfe ? AudioObjectType_LowFrequency : AudioObjectType_None;
        params.MinDynamicObjectCount = 0;
        params.MaxDynamicObjectCount = dynNeeded;
        params.Category              = AudioCategory_Media;
        params.EventHandle           = hBufEvent;
        params.NotifyObject          = nullptr;

        PROPVARIANT pv{};
        pv.vt = VT_BLOB;
        pv.blob.cbSize = sizeof(params);
        pv.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

        hr = pClient->ActivateSpatialAudioStream(&pv, IID_ISpatialAudioObjectRenderStream_Local,
                                                 reinterpret_cast<void**>(&pStream));
        if (FAILED(hr) || !pStream || FAILED(pStream->Start())) {
            Cleanup();
            return SPATIAL_RUN_UNAVAILABLE;
        }

        host.pSpatialActive->store(true, std::memory_order_release);
        host.pSpatialDynamicMode->store(true, std::memory_order_release);
        if (host.pAdmNativeSpatialActive) host.pAdmNativeSpatialActive->store(true, std::memory_order_release);
        host.pActiveOutChannels->store(static_cast<int>(objCnt), std::memory_order_release);
        host.pWasapiState->store(readyStateValue, std::memory_order_release);

        std::vector<ISpatialAudioObject*> objs(objCnt, nullptr);
        std::vector<std::vector<float>> objMono(objCnt, std::vector<float>(maxFrameCount + 256, 0.0f));
        std::vector<float> posX(objCnt, 0.0f), posY(objCnt, 0.0f), posZ(objCnt, 0.0f);
        std::vector<float> lastAx(objCnt, 0.0f), lastAy(objCnt, 1.0f), lastAz(objCnt, 0.0f);

        HANDLE events[2] = { host.hStopEvent, hBufEvent };
        const float sampleRate = static_cast<float>(cache->sampleRate);
        constexpr float kUnpack = CAVERN_UNPACK_SCALE / 32767.0f;
        constexpr float kPi = 3.14159265358979323846f;

        while (!host.pStopFlag->load(std::memory_order_acquire)) {
            DWORD waitRes = WaitForMultipleObjects(2, events, FALSE, INFINITE);
            if (waitRes == WAIT_OBJECT_0 || host.pStopFlag->load(std::memory_order_acquire)) break;
            if (waitRes != WAIT_OBJECT_0 + 1) break;

            if (host.pFlushRingOnSeek->exchange(false, std::memory_order_acq_rel)) {
                int64_t sk = host.pPendingSeekFrame->exchange(-1, std::memory_order_acq_rel);
                if (sk >= 0) {
                    uint64_t clamped = (cache->totalSamples > 0) ? std::min<uint64_t>(static_cast<uint64_t>(sk), cache->totalSamples - 1) : 0;
                    m_readSampleCursor.store(clamped, std::memory_order_release);
                    host.pCurrentFrame->store(clamped, std::memory_order_release);
                    size_t targetCh = static_cast<size_t>((clamped / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
                    if (targetCh < cache->chunks.size()) {
                        cache->priorityChunk.store(targetCh, std::memory_order_release);
                    }
                    m_cv.notify_all();
                }
            }

            UINT32 availDyn = 0, frameCount = 0;
            HRESULT begHr = pStream->BeginUpdatingAudioObjects(&availDyn, &frameCount);
            if (begHr == AUDCLNT_E_DEVICE_INVALIDATED || begHr == SPTLAUDCLNT_E_DESTROYED || begHr == SPTLAUDCLNT_E_INTERNAL) {
                host.pDeviceInvalidated->store(true, std::memory_order_release);
                break;
            }
            if (FAILED(begHr)) break;

            if (frameCount > 0) {
                for (uint32_t o = 0; o < objCnt; ++o) {
                    if (objMono[o].size() < frameCount) objMono[o].resize(frameCount, 0.0f);
                    std::fill(objMono[o].begin(), objMono[o].begin() + frameCount, 0.0f);
                }

                // Suavizar giro de cabeza
                float targetYaw = host.pTargetYawDegrees->load(std::memory_order_relaxed);
                float curYaw = *host.pSmoothedYaw;
                float diffYaw = targetYaw - curYaw;
                while (diffYaw > 180.0f)  diffYaw -= 360.0f;
                while (diffYaw < -180.0f) diffYaw += 360.0f;
                float blockAlpha = std::clamp<float>(1.0f - std::exp(-static_cast<float>(frameCount) / (0.025f * sampleRate)), 0.05f, 1.0f);
                curYaw += diffYaw * blockAlpha;
                if (curYaw > 180.0f)  curYaw -= 360.0f;
                if (curYaw < -180.0f) curYaw += 360.0f;
                *host.pSmoothedYaw = curYaw;

                float yawRad = curYaw * (kPi / 180.0f);
                float cosY = std::cos(yawRad), sinY = std::sin(yawRad);

                float masterVol = host.pMasterGain->load(std::memory_order_relaxed);
                bool  useLfeLp  = host.pLfeFilterEnabled->load(std::memory_order_relaxed);
                float lfeHz     = host.pLfeCutoffHz->load(std::memory_order_relaxed);

                bool anySolo = false, muteSt[12], soloSt[12];
                for (int c = 0; c < 12; ++c) {
                    muteSt[c] = host.pChannelMute[c].load(std::memory_order_relaxed);
                    soloSt[c] = host.pChannelSolo[c].load(std::memory_order_relaxed);
                    if (soloSt[c]) anySolo = true;
                }

                uint32_t framesRead = 0;
                bool needsBuf = false;
                float blockPeakRaw[12] = { 0.0f };
                float blockPeakOutL = 0.0f, blockPeakOutR = 0.0f;
                float objPeak[MAX_JOC_NATIVE_OBJECTS] = { 0.0f };

                {
                    struct CallbackScope {
                        std::atomic<bool>* flag;
                        CallbackScope(std::atomic<bool>* f) : flag(f) { flag->store(true, std::memory_order_seq_cst); }
                        ~CallbackScope() { flag->store(false, std::memory_order_release); }
                    } cbScope(host.pInCallback);

                    bool playingNow = host.pIsPlaying->load(std::memory_order_acquire);
                    if (host.pFileLoaded->load(std::memory_order_acquire) && playingNow) {
                        uint64_t cur = m_readSampleCursor.load(std::memory_order_acquire);
                        if (cur >= cache->totalSamples) {
                            if (host.hasMultiplePlaylistTracks()) {
                                host.pTrackFinishedTrigger->store(true, std::memory_order_release);
                            } else {
                                m_readSampleCursor.store(0, std::memory_order_release);
                                host.pCurrentFrame->store(0, std::memory_order_release);
                            }
                        } else {
                            size_t firstCh = static_cast<size_t>((cur / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
                            if (firstCh < cache->chunks.size() && cache->chunkState[firstCh].load(std::memory_order_acquire) != 2) {
                                cache->priorityChunk.store(firstCh, std::memory_order_release);
                                m_cv.notify_all();
                                needsBuf = true;
                            } else {
                                while (framesRead < frameCount && cur < cache->totalSamples) {
                                    size_t cIdx = static_cast<size_t>((cur / JocObjTrackCache::SAMPLES_PER_AU) / JocObjTrackCache::CHUNK_AUS);
                                    if (cIdx >= cache->chunks.size()) break;
                                    if (cache->chunkState[cIdx].load(std::memory_order_acquire) != 2) {
                                        cache->priorityChunk.store(cIdx, std::memory_order_release);
                                        m_cv.notify_all();
                                        if (framesRead == 0) needsBuf = true;
                                        break;
                                    }

                                    uint64_t cStart = cache->chunks[cIdx].startAu * JocObjTrackCache::SAMPLES_PER_AU;
                                    uint64_t cEnd   = std::min<uint64_t>(cache->totalSamples, cache->chunks[cIdx].endAu * JocObjTrackCache::SAMPLES_PER_AU);
                                    uint64_t off    = cur - cStart;
                                    uint32_t step   = static_cast<uint32_t>(std::min<uint64_t>(frameCount - framesRead, cEnd - cur));

                                    const auto& cb = cache->chunkBuffers[cIdx];
                                    size_t totalPoses = cb.poses.size() / (static_cast<size_t>(objCnt) * 3ULL);
                                    size_t poseIdx = (totalPoses > 0) ? std::min<size_t>(static_cast<size_t>((off + step / 2) / cache->updateRate), totalPoses - 1) : 0;

                                    for (uint32_t o = 0; o < objCnt; ++o) {
                                        bool isLfe = cache->IsLfeObject(o);
                                        float objWeights[12] = { 0.0f };
                                        float gainMul = 1.0f;
                                        bool audible = true;

                                        if (isLfe) {
                                            objWeights[3] = 1.0f;
                                            if (muteSt[3] || (anySolo && !soloSt[3])) audible = false;
                                        } else {
                                            if (totalPoses > 0) {
                                                size_t pi = (poseIdx * objCnt + o) * 3ULL;
                                                lastAx[o] = cb.poses[pi + 0];
                                                lastAy[o] = cb.poses[pi + 1];
                                                lastAz[o] = std::max(0.0f, cb.poses[pi + 2]);
                                            }
                                            ComputeObjectWeights714(lastAx[o], lastAy[o], lastAz[o], objWeights);
                                            float totalW = 0.0f, activeW = 0.0f;
                                            for (int b = 0; b < 12; ++b) {
                                                if (objWeights[b] > 0.001f) {
                                                    totalW += objWeights[b];
                                                    if (!muteSt[b] && (!anySolo || soloSt[b])) activeW += objWeights[b];
                                                }
                                            }
                                            float gate = (totalW > 0.001f) ? (activeW / totalW) : 1.0f;
                                            if (gate < 0.001f) audible = false;
                                            else gainMul *= gate;
                                        }

                                        for (uint32_t f = 0; f < step; ++f) {
                                            float smp = static_cast<float>(cb.pcm[(off + f) * objCnt + o]) * kUnpack;
                                            if (isLfe && useLfeLp) smp = host.processLfeFilter(smp, lfeHz, sampleRate);
                                            float a = std::fabs(smp);
                                            if (o < MAX_JOC_NATIVE_OBJECTS && a > objPeak[o]) objPeak[o] = a;
                                            if (audible) {
                                                objMono[o][framesRead + f] = SoftLimitTransparent(smp * gainMul * masterVol * 0.85f);
                                            }
                                        }

                                        if (o < MAX_JOC_NATIVE_OBJECTS) {
                                            for (int b = 0; b < 12; ++b) {
                                                if (objWeights[b] > 0.01f) {
                                                    float contrib = objPeak[o] * objWeights[b];
                                                    if (contrib > blockPeakRaw[b]) blockPeakRaw[b] = contrib;
                                                }
                                            }
                                        }
                                    }

                                    cur += step;
                                    framesRead += step;
                                }

                                if (framesRead > 0) {
                                    m_readSampleCursor.store(cur, std::memory_order_release);
                                    host.pCurrentFrame->store(cur, std::memory_order_release);
                                }
                            }
                        }
                    }
                }

                if (pBufferingFlag) pBufferingFlag->store(needsBuf, std::memory_order_release);

                // Calcular posiciones 3D diestras (+X der, +Y arriba, -Z frente) en esfera 2.0 m con rotacion de cabeza
                for (uint32_t o = 0; o < objCnt; ++o) {
                    if (cache->IsLfeObject(o)) continue;
                    float rx0 =  lastAx[o];
                    float ry0 =  lastAz[o];
                    float rz0 = -lastAy[o];
                    float rLen = std::sqrt(rx0 * rx0 + ry0 * ry0 + rz0 * rz0);
                    float scale = (rLen > 1.0f) ? (2.0f / rLen) : 2.0f;
                    rx0 *= scale; ry0 *= scale; rz0 *= scale;

                    posX[o] =  rx0 * cosY + rz0 * sinY;
                    posY[o] =  ry0;
                    posZ[o] = -rx0 * sinY + rz0 * cosY;

                    if (framesRead > 0 && o < MAX_JOC_NATIVE_OBJECTS && objPeak[o] > 0.0f) {
                        float scaledPk = std::min<float>(1.0f, objPeak[o] * masterVol * 0.85f);
                        float panR = std::clamp((posX[o] / 2.0f + 1.0f) * 0.5f, 0.0f, 1.0f);
                        float panL = 1.0f - panR;
                        blockPeakOutL = std::min<float>(1.0f, std::max<float>(blockPeakOutL, scaledPk * (0.4f + 0.6f * panL)));
                        blockPeakOutR = std::min<float>(1.0f, std::max<float>(blockPeakOutR, scaledPk * (0.4f + 0.6f * panR)));
                    }
                }

                if (framesRead > 0) {
                    for (uint32_t o = 0; o < objCnt && o < MAX_JOC_NATIVE_OBJECTS; ++o) {
                        float prev = m_objActivity[o].load(std::memory_order_relaxed);
                        m_objActivity[o].store((objPeak[o] > prev) ? objPeak[o] : (prev * 0.88f), std::memory_order_relaxed);
                    }
                    for (int c = 0; c < 12; ++c) {
                        float prev = host.pMeterRaw[c].load(std::memory_order_relaxed);
                        host.pMeterRaw[c].store((blockPeakRaw[c] > prev) ? blockPeakRaw[c] : (prev * 0.88f), std::memory_order_relaxed);
                    }
                    float prevL = host.pMeterOutL->load(std::memory_order_relaxed);
                    float prevR = host.pMeterOutR->load(std::memory_order_relaxed);
                    host.pMeterOutL->store((blockPeakOutL > prevL) ? blockPeakOutL : (prevL * 0.88f), std::memory_order_relaxed);
                    host.pMeterOutR->store((blockPeakOutR > prevR) ? blockPeakOutR : (prevR * 0.88f), std::memory_order_relaxed);
                } else {
                    for (int c = 0; c < 12; ++c) {
                        host.pMeterRaw[c].store(host.pMeterRaw[c].load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
                    }
                    host.pMeterOutL->store(host.pMeterOutL->load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
                    host.pMeterOutR->store(host.pMeterOutR->load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
                }

                // Entregar cada objeto Cavern a su ISpatialAudioObject nativo
                for (uint32_t o = 0; o < objCnt; ++o) {
                    bool isLfe = cache->IsLfeObject(o);
                    BOOL isAct = FALSE;
                    if (objs[o] && (FAILED(objs[o]->IsActive(&isAct)) || !isAct)) {
                        objs[o]->Release();
                        objs[o] = nullptr;
                    }
                    if (!objs[o]) {
                        AudioObjectType reqType = isLfe ? AudioObjectType_LowFrequency : AudioObjectType_Dynamic;
                        if (reqType == AudioObjectType_Dynamic && availDyn == 0) continue;
                        if (SUCCEEDED(pStream->ActivateSpatialAudioObject(reqType, &objs[o])) &&
                            reqType == AudioObjectType_Dynamic && availDyn > 0) {
                            availDyn--;
                        }
                    }
                    if (!objs[o]) continue;

                    BYTE* pBuf = nullptr;
                    UINT32 bufBytes = 0;
                    if (SUCCEEDED(objs[o]->GetBuffer(&pBuf, &bufBytes)) && pBuf && bufBytes > 0) {
                        UINT32 dstFrames = bufBytes / sizeof(float);
                        UINT32 copyFrames = std::min(frameCount, dstFrames);
                        std::memcpy(pBuf, objMono[o].data(), copyFrames * sizeof(float));
                        if (copyFrames < dstFrames) {
                            std::memset(pBuf + copyFrames * sizeof(float), 0, (dstFrames - copyFrames) * sizeof(float));
                        }
                    }
                    if (!isLfe) {
                        objs[o]->SetPosition(posX[o], posY[o], posZ[o]);
                    }
                    objs[o]->SetVolume(1.0f);
                }
            }

            HRESULT endHr = pStream->EndUpdatingAudioObjects();
            if (endHr == AUDCLNT_E_DEVICE_INVALIDATED || endHr == SPTLAUDCLNT_E_DESTROYED) {
                host.pDeviceInvalidated->store(true, std::memory_order_release);
                break;
            }
        }

        for (auto*& o : objs) {
            if (o) { o->Release(); o = nullptr; }
        }
        pStream->Stop();
        pStream->Reset();
        Cleanup();
        return SPATIAL_RUN_STOPPED_NORMALLY;
    }

private:
    static void ComputeObjectWeights714(float ax, float ay, float az, float outW[12]) {
        std::fill(outW, outW + 12, 0.0f);
        float zClamped = std::clamp(az, 0.0f, 1.0f);
        float topW   = std::sin(zClamped * (3.14159265f * 0.5f));
        float floorW = std::cos(zClamped * (3.14159265f * 0.5f));

        float uX = std::clamp((ax + 1.0f) * 0.5f, 0.0f, 1.0f);
        float wR = std::sin(uX * (3.14159265f * 0.5f));
        float wL = std::cos(uX * (3.14159265f * 0.5f));

        float uTopY = std::clamp((ay + 1.0f) * 0.5f, 0.0f, 1.0f);
        float wTopF = std::sin(uTopY * (3.14159265f * 0.5f));
        float wTopB = std::cos(uTopY * (3.14159265f * 0.5f));
        outW[8]  = topW * wL * wTopF;
        outW[9]  = topW * wR * wTopF;
        outW[10] = topW * wL * wTopB;
        outW[11] = topW * wR * wTopB;

        if (ay >= 0.0f) {
            float tF = std::clamp(ay, 0.0f, 1.0f);
            float wFront = std::sin(tF * (3.14159265f * 0.5f));
            float wSide  = std::cos(tF * (3.14159265f * 0.5f));
            float wC  = std::max<float>(0.0f, 1.0f - std::fabs(ax));
            float wFL = (ax < 0.0f) ? std::min<float>(1.0f, -ax) : 0.0f;
            float wFR = (ax > 0.0f) ? std::min<float>(1.0f,  ax) : 0.0f;
            float fNorm = std::sqrt(wFL * wFL + wC * wC + wFR * wFR);
            if (fNorm > 0.001f) { wFL /= fNorm; wC /= fNorm; wFR /= fNorm; }
            outW[0] = floorW * wFront * wFL;
            outW[1] = floorW * wFront * wFR;
            outW[2] = floorW * wFront * wC;
            outW[4] = floorW * wSide  * wL;
            outW[5] = floorW * wSide  * wR;
        } else {
            float tB = std::clamp(-ay, 0.0f, 1.0f);
            float wBack = std::sin(tB * (3.14159265f * 0.5f));
            float wSide = std::cos(tB * (3.14159265f * 0.5f));
            outW[4] = floorW * wSide * wL;
            outW[5] = floorW * wSide * wR;
            outW[6] = floorW * wBack * wL;
            outW[7] = floorW * wBack * wR;
        }
    }

    template <typename AbortPred>
    static bool ReadExactPipe(HANDLE hPipe, HANDLE hProc, void* dst, size_t bytesWanted,
                              size_t& outRead, const AbortPred& shouldAbort, bool& outAborted) {
        outRead = 0;
        outAborted = false;
        uint8_t* ptr = static_cast<uint8_t*>(dst);
        while (outRead < bytesWanted) {
            if (shouldAbort()) { outAborted = true; return false; }
            DWORD avail = 0;
            if (!PeekNamedPipe(hPipe, nullptr, 0, nullptr, &avail, nullptr)) return true;
            if (avail == 0) {
                if (WaitForSingleObject(hProc, 0) == WAIT_OBJECT_0) {
                    if (!PeekNamedPipe(hPipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) return true;
                } else {
                    Sleep(3);
                    continue;
                }
            }
            DWORD toRead = static_cast<DWORD>(std::min<size_t>(bytesWanted - outRead, std::min<size_t>(avail, 65536ULL)));
            DWORD got = 0;
            if (!ReadFile(hPipe, ptr + outRead, toRead, &got, nullptr) || got == 0) return true;
            outRead += static_cast<size_t>(got);
        }
        return true;
    }

    void EnsurePoolStarted() {
        if (m_poolStarted) return;
        m_stopPool.store(false, std::memory_order_release);
        m_worker = std::thread([this]() { WorkerLoop(); });
        m_poolStarted = true;
    }

    void RunCavernObjPipeRun(const std::shared_ptr<JocObjTrackCache>& target, size_t startChunkIdx, uint64_t myGen) {
        size_t maxLimit = target->chunks.size();
        size_t runEnd = startChunkIdx + 1;
        while (runEnd < maxLimit && target->chunkState[runEnd].load(std::memory_order_acquire) == 0) {
            runEnd++;
        }

        size_t prerollAu = target->chunks[startChunkIdx].prerollStart;
        size_t startAu   = target->chunks[startChunkIdx].startAu;
        size_t endAu     = target->chunks[runEnd - 1].endAu;
        uint64_t skipSamples = static_cast<uint64_t>(startAu - prerollAu) * JocObjTrackCache::SAMPLES_PER_AU;
        uint64_t runSamples  = static_cast<uint64_t>(endAu - startAu) * JocObjTrackCache::SAMPLES_PER_AU;

        if (runSamples == 0 || m_cavernCliPath.empty() || target->packets.empty() || endAu > target->packets.size()) {
            target->RevertChunk(startChunkIdx, false);
            return;
        }

        std::wstring cacheDir = JocDiskCacheUtils::GetCacheDir();
        if (cacheDir.empty()) { target->RevertChunk(startChunkIdx, false); return; }

        uint64_t seq = m_sliceSeq.fetch_add(1, std::memory_order_relaxed);
        wchar_t sliceName[96];
        std::swprintf(sliceName, 96, L"\\cav_obj_%lu_%llu.ec3",
                      static_cast<unsigned long>(GetCurrentProcessId()),
                      static_cast<unsigned long long>(seq));
        std::wstring slicePath = cacheDir + sliceName;

        HANDLE hSlice = CreateFileW(slicePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (hSlice == INVALID_HANDLE_VALUE) { target->RevertChunk(startChunkIdx, false); Sleep(20); return; }

        bool sliceOk = true;
        for (size_t au = prerollAu; au < endAu; ++au) {
            const auto& pb = target->packets[au].bytes;
            if (!pb.empty()) {
                DWORD wr = 0;
                if (!WriteFile(hSlice, pb.data(), static_cast<DWORD>(pb.size()), &wr, nullptr) || wr != pb.size()) {
                    sliceOk = false; break;
                }
            }
        }
        CloseHandle(hSlice);
        if (!sliceOk) { DeleteFileW(slicePath.c_str()); target->RevertChunk(startChunkIdx, false); Sleep(20); return; }

        SECURITY_ATTRIBUTES sa{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
        HANDLE hReadPipe = NULL, hWritePipe = NULL;
        HANDLE hNullErr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 1024 * 1024)) {
            if (hNullErr != INVALID_HANDLE_VALUE) CloseHandle(hNullErr);
            DeleteFileW(slicePath.c_str()); target->RevertChunk(startChunkIdx, false); Sleep(20); return;
        }
        SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(STARTUPINFOW);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = hWritePipe;
        si.hStdError  = (hNullErr != INVALID_HANDLE_VALUE) ? hNullErr : NULL;
        si.wShowWindow = SW_HIDE;

        std::wstring cmd = L"\"" + m_cavernCliPath + L"\" \"" + slicePath +
                           L"\" --pipe-objects --skip-samples " + std::to_wstring(skipSamples) +
                           L" --max-samples " + std::to_wstring(runSamples);
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');

        PROCESS_INFORMATION pi{};
        BOOL started = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(hWritePipe);
        if (hNullErr != INVALID_HANDLE_VALUE) CloseHandle(hNullErr);

        if (!started) {
            CloseHandle(hReadPipe); DeleteFileW(slicePath.c_str());
            target->RevertChunk(startChunkIdx, false);
            if (target->failCount.fetch_add(1, std::memory_order_relaxed) + 1 >= 2)
                target->fatalDecodeError.store(true, std::memory_order_release);
            Sleep(20); return;
        }

        auto BaseAbort = [&]() -> bool {
            return m_stopPool.load(std::memory_order_acquire) ||
                   m_workersPaused.load(std::memory_order_acquire) ||
                   (m_workGeneration.load(std::memory_order_acquire) != myGen);
        };

        uint8_t hdr[24] = {};
        size_t hdrRead = 0;
        bool aborted = false;
        ReadExactPipe(hReadPipe, pi.hProcess, hdr, sizeof(hdr), hdrRead, BaseAbort, aborted);

        uint32_t magic = 0, hdrObjCnt = 0, hdrUpdRate = 256;
        if (hdrRead == sizeof(hdr)) {
            std::memcpy(&magic,      hdr + 0, 4);
            std::memcpy(&hdrObjCnt,  hdr + 8, 4);
            std::memcpy(&hdrUpdRate, hdr + 12, 4);
        }

        std::vector<uint8_t> lfeFlags;
        size_t lfeRead = 0;
        bool headerOk = (!aborted && hdrRead == sizeof(hdr) && magic == 0x4A424F43u &&
                         hdrObjCnt >= 2 && hdrObjCnt <= MAX_JOC_NATIVE_OBJECTS && hdrUpdRate >= 64);
        if (headerOk) {
            lfeFlags.resize(hdrObjCnt, 0);
            ReadExactPipe(hReadPipe, pi.hProcess, lfeFlags.data(), hdrObjCnt, lfeRead, BaseAbort, aborted);
            if (aborted || lfeRead != hdrObjCnt) headerOk = false;
        }

        if (aborted) {
            target->RevertChunk(startChunkIdx, false);
        } else if (!headerOk) {
            target->RevertChunk(startChunkIdx, false);
            if (target->failCount.fetch_add(1, std::memory_order_relaxed) + 1 >= 2)
                target->fatalDecodeError.store(true, std::memory_order_release);
        } else {
            uint64_t exactLfeMask = 0ULL;
            for (uint32_t o = 0; o < hdrObjCnt && o < target->objectCount; ++o) {
                if (lfeFlags[o] != 0) exactLfeMask |= (1ULL << o);
            }
            if (exactLfeMask != target->lfeMask.load(std::memory_order_acquire)) {
                target->PersistLfeMaskToDisk(exactLfeMask);
            }

            const uint32_t dstObj = target->objectCount;
            const uint32_t copyObj = std::min(hdrObjCnt, dstObj);
            std::vector<float> tmpPos(hdrObjCnt * 3ULL, 0.0f);
            std::vector<int16_t> tmpPcm;

            for (size_t curChunk = startChunkIdx; curChunk < runEnd; ++curChunk) {
                if (curChunk > startChunkIdx) {
                    if (BaseAbort()) break;
                    if (!target->TryClaimSpecificChunk(curChunk)) break;
                }

                size_t chunkSamples = (target->chunks[curChunk].endAu - target->chunks[curChunk].startAu) * JocObjTrackCache::SAMPLES_PER_AU;
                size_t chunkPoses = (chunkSamples + target->updateRate - 1) / target->updateRate;

                JocObjChunkBuf cb;
                cb.pcm.assign(chunkSamples * dstObj, 0);
                cb.poses.assign(chunkPoses * dstObj * 3ULL, 0.0f);

                auto ShouldAbortOrReposition = [&]() -> bool {
                    if (BaseAbort()) return true;
                    size_t prio = target->priorityChunk.load(std::memory_order_acquire);
                    if (prio < target->chunks.size() && prio != curChunk && prio != curChunk + 1 &&
                        target->chunkState[prio].load(std::memory_order_relaxed) == 0) {
                        return true;
                    }
                    return false;
                };

                size_t filledSamples = 0;
                size_t filledPoses = 0;
                bool chunkAborted = false;
                bool pipeEnded = false;

                while (filledSamples < chunkSamples) {
                    uint32_t take = 0;
                    size_t gotTake = 0;
                    ReadExactPipe(hReadPipe, pi.hProcess, &take, 4, gotTake, ShouldAbortOrReposition, chunkAborted);
                    if (chunkAborted) break;
                    if (gotTake != 4 || take == 0 || take > 8192) { pipeEnded = true; break; }

                    size_t gotPos = 0;
                    ReadExactPipe(hReadPipe, pi.hProcess, tmpPos.data(), tmpPos.size() * sizeof(float),
                                  gotPos, ShouldAbortOrReposition, chunkAborted);
                    if (chunkAborted) break;
                    if (gotPos != tmpPos.size() * sizeof(float)) { pipeEnded = true; break; }

                    size_t pcmVals = static_cast<size_t>(take) * hdrObjCnt;
                    if (tmpPcm.size() < pcmVals) tmpPcm.resize(pcmVals);
                    size_t gotPcm = 0;
                    ReadExactPipe(hReadPipe, pi.hProcess, tmpPcm.data(), pcmVals * sizeof(int16_t),
                                  gotPcm, ShouldAbortOrReposition, chunkAborted);
                    if (chunkAborted) break;
                    if (gotPcm != pcmVals * sizeof(int16_t)) { pipeEnded = true; break; }

                    if (filledPoses < chunkPoses) {
                        float* dstP = &cb.poses[filledPoses * dstObj * 3ULL];
                        std::memcpy(dstP, tmpPos.data(), copyObj * 3ULL * sizeof(float));
                        filledPoses++;
                    }

                    size_t copyFrames = std::min<size_t>(take, chunkSamples - filledSamples);
                    if (hdrObjCnt == dstObj) {
                        std::memcpy(&cb.pcm[filledSamples * dstObj], tmpPcm.data(), copyFrames * dstObj * sizeof(int16_t));
                    } else {
                        for (size_t f = 0; f < copyFrames; ++f) {
                            std::memcpy(&cb.pcm[(filledSamples + f) * dstObj], &tmpPcm[f * hdrObjCnt], copyObj * sizeof(int16_t));
                        }
                    }
                    filledSamples += copyFrames;
                }

                if (chunkAborted) {
                    target->RevertChunk(curChunk, false);
                    break;
                }
                bool isLastChunk = (curChunk + 1 == target->chunks.size());
                if (filledSamples == 0 || (!isLastChunk && filledSamples < chunkSamples)) {
                    target->RevertChunk(curChunk, false);
                    if (curChunk == startChunkIdx && filledSamples == 0) {
                        if (target->failCount.fetch_add(1, std::memory_order_relaxed) + 1 >= 2)
                            target->fatalDecodeError.store(true, std::memory_order_release);
                    }
                    break;
                }

                // Rellenar poses restantes si el ultimo bloque fue mas corto
                while (filledPoses < chunkPoses && filledPoses > 0) {
                    std::memcpy(&cb.poses[filledPoses * dstObj * 3ULL],
                                &cb.poses[(filledPoses - 1) * dstObj * 3ULL],
                                dstObj * 3ULL * sizeof(float));
                    filledPoses++;
                }

                target->CommitChunkToRam(curChunk, std::move(cb), filledSamples, false);
                target->WriteChunkToDisk(curChunk);
                if (pipeEnded) break;
            }
        }

        if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess, 0);
            WaitForSingleObject(pi.hProcess, 250);
        }
        CloseHandle(hReadPipe);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DeleteFileW(slicePath.c_str());
    }

    void WorkerLoop() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        while (!m_stopPool.load(std::memory_order_acquire)) {
            std::shared_ptr<JocObjTrackCache> target;
            size_t cIdx = 0;
            bool fromDisk = false;
            uint64_t myGen = 0;

            {
                std::unique_lock<std::mutex> lk(m_poolMtx);
                m_cv.wait(lk, [&]() {
                    if (m_stopPool.load(std::memory_order_acquire)) return true;
                    if (m_workersPaused.load(std::memory_order_acquire)) return false;
                    return (m_activeCache && m_activeCache->HasWorkPending());
                });
                if (m_stopPool.load(std::memory_order_acquire)) break;
                myGen = m_workGeneration.load(std::memory_order_acquire);
                if (m_activeCache && m_activeCache->ClaimNextChunk(cIdx, fromDisk)) {
                    target = m_activeCache;
                    m_activeWorkerRuns.fetch_add(1, std::memory_order_acq_rel);
                }
            }

            if (!target) { Sleep(10); continue; }

            if (fromDisk) {
                JocObjChunkBuf diskBuf;
                if (target->ReadChunkFromDisk(cIdx, diskBuf)) {
                    size_t smp = diskBuf.pcm.size() / target->objectCount;
                    target->CommitChunkToRam(cIdx, std::move(diskBuf), smp, true);
                } else {
                    target->RevertChunk(cIdx, false);
                }
            } else {
                RunCavernObjPipeRun(target, cIdx, myGen);
            }

            target.reset();
            m_activeWorkerRuns.fetch_sub(1, std::memory_order_release);
            m_cv.notify_all();
        }
    }

    std::wstring m_cavernCliPath;
    bool m_cavernChecked = false;
    bool m_poolStarted = false;

    mutable std::mutex m_poolMtx;
    std::condition_variable m_cv;
    std::shared_ptr<JocObjTrackCache> m_activeCache;
    std::thread m_worker;

    std::atomic<uint64_t> m_readSampleCursor{ 0 };
    std::atomic<uint64_t> m_workGeneration{ 0 };
    std::atomic<uint64_t> m_sliceSeq{ 1 };
    std::atomic<int>      m_activeWorkerRuns{ 0 };
    std::atomic<bool>     m_workersPaused{ false };
    std::atomic<bool>     m_stopPool{ false };
    std::atomic<float>    m_objActivity[MAX_JOC_NATIVE_OBJECTS]{};
};