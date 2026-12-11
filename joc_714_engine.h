#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#include "openjoc.h"
#include "joc_oamd_reader.h"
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

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

enum JocBackendType : uint32_t {
    JOC_BACKEND_CAVERN  = 1,
    JOC_BACKEND_OPENJOC = 2
};

inline const wchar_t* GetJocBackendShortTag(JocBackendType b) {
    return (b == JOC_BACKEND_OPENJOC) ? L"OJC" : L"Cav";
}

inline const wchar_t* GetJocBackendDisplayName(JocBackendType b) {
    return (b == JOC_BACKEND_OPENJOC) ? L"OpenJOC" : L"Cavern 2.1";
}

// Compensacion de ganancia para OpenJOC (+5.0 dB por defecto; ajustar si openjoc.h no desactiva dialnorm)
static constexpr float OPENJOC_MAKEUP_GAIN = 1.7782794f;
// Escala de desempaquetado para Cavern C715 (margen -6 dB en int16 -> restaura 2.0x sin hard-clipping)
static constexpr float CAVERN_UNPACK_SCALE = 2.0f;

// =========================================================================
// CACHE BINARIO DISPERSO EN %TEMP%\Monitor360_JocCache (LIMITE 15 GiB LRU)
// =========================================================================
struct JocDiskCacheHeader {
    uint32_t magic = 0x43303633u; // "360C"
    uint32_t version = 5;         // v5: Cavern con margen -6 dB (C715) y archivos aislados por motor
    uint32_t sampleRate = 48000;
    uint32_t numChunks = 0;
    uint64_t totalSamples = 0;
    uint32_t oamdCount = 0;
    uint32_t backendId = JOC_BACKEND_CAVERN;
};

struct JocDiskCacheUtils {
    static constexpr uint64_t MAX_DISK_CACHE_BYTES = 15ULL * 1024ULL * 1024ULL * 1024ULL; // 15 GiB

    static std::wstring GetCacheDir() {
        wchar_t tmp[MAX_PATH] = L"";
        DWORD len = GetTempPathW(MAX_PATH, tmp);
        if (len == 0 || len >= MAX_PATH) return L"";
        std::wstring dir = std::wstring(tmp) + L"Monitor360_JocCache";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    static uint64_t HashFnv1a64(const void* data, size_t len, uint64_t seed = 14695981039346656037ULL) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        uint64_t h = seed;
        for (size_t i = 0; i < len; ++i) {
            h ^= static_cast<uint64_t>(p[i]);
            h *= 1099511628211ULL;
        }
        return h;
    }

    static std::wstring BuildCacheFilePath(const std::wstring& sourceFile, JocBackendType backend) {
        std::wstring dir = GetCacheDir();
        if (dir.empty()) return L"";

        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(sourceFile.c_str(), GetFileExInfoStandard, &fad)) return L"";

        uint64_t h = HashFnv1a64(sourceFile.data(), sourceFile.size() * sizeof(wchar_t));
        h = HashFnv1a64(&fad.nFileSizeHigh, sizeof(fad.nFileSizeHigh), h);
        h = HashFnv1a64(&fad.nFileSizeLow, sizeof(fad.nFileSizeLow), h);
        h = HashFnv1a64(&fad.ftLastWriteTime, sizeof(fad.ftLastWriteTime), h);

        const wchar_t* tag = (backend == JOC_BACKEND_OPENJOC) ? L"ojc" : L"cav";
        wchar_t name[64];
        std::swprintf(name, 64, L"\\joc_%ls_%016llX.m360c", tag, static_cast<unsigned long long>(h));
        return dir + name;
    }

    static uint64_t GetPhysicalFileSize(const std::wstring& path, uint64_t logicalFallback) {
        DWORD hi = 0;
        DWORD lo = GetCompressedFileSizeW(path.c_str(), &hi);
        if (lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) return logicalFallback;
        return (static_cast<uint64_t>(hi) << 32) | static_cast<uint64_t>(lo);
    }

    static void EnforceDiskBudget(const std::wstring& keepFilePath) {
        std::wstring dir = GetCacheDir();
        if (dir.empty()) return;

        struct Entry {
            std::wstring fullPath;
            uint64_t physBytes = 0;
            uint64_t writeTime = 0;
        };

        std::vector<Entry> files;
        uint64_t totalBytes = 0;

        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\*.m360c").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            std::wstring fp = dir + L"\\" + fd.cFileName;
            uint64_t logicalSz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            uint64_t physSz = GetPhysicalFileSize(fp, logicalSz);
            uint64_t wt = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            files.push_back({ fp, physSz, wt });
            totalBytes += physSz;
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);

        if (totalBytes <= MAX_DISK_CACHE_BYTES) return;

        std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) {
            return a.writeTime < b.writeTime;
        });

        for (const auto& f : files) {
            if (totalBytes <= MAX_DISK_CACHE_BYTES) break;
            if (_wcsicmp(f.fullPath.c_str(), keepFilePath.c_str()) == 0) continue;
            if (DeleteFileW(f.fullPath.c_str())) {
                totalBytes = (totalBytes > f.physBytes) ? (totalBytes - f.physBytes) : 0;
            }
        }
    }
};

// =========================================================================
// CACHE POR PISTA CON BLOQUES BAJO DEMANDA EN RAM + RESPALDO EN %TEMP%
// =========================================================================
struct Joc714TrackCache {
    static constexpr size_t CHUNK_AUS = 64;                           // 2.048 s por bloque
    static constexpr size_t PREROLL_AUS = 3;                          // 96 ms convergencia MDCT/QMF
    static constexpr size_t SAMPLES_PER_AU = 1536;
    static constexpr size_t CHUNK_MAX_SAMPLES = CHUNK_AUS * SAMPLES_PER_AU;
    static constexpr size_t CHUNK_MAX_BYTES = CHUNK_MAX_SAMPLES * 12ULL * sizeof(int16_t); // 2.25 MiB
    static constexpr size_t PRELOAD_CHUNK_LIMIT = 10;                 // ~20.48 s (~22.5 MiB) de precarga parcial
    static constexpr size_t MAX_SINGLE_TRACK_RAM_BYTES = 512ULL * 1024ULL * 1024ULL;

    struct RawPacket {
        std::vector<uint8_t> bytes;
        int64_t pts = 0;
    };

    struct WorkChunk {
        size_t startAu = 0;
        size_t endAu = 0;
        size_t prerollStart = 0;
    };

    std::wstring   filepath;
    std::wstring   diskCachePath;
    JocBackendType backend = JOC_BACKEND_CAVERN;
    uint32_t sampleRate = 48000;
    uint64_t totalSamples = 0;
    uint64_t diskPcmBaseOffset = 0;
    bool     hasOamdTimeline = false;
    bool     diskCacheEnabled = false;
    std::wstring statusNote;
    std::wstring lastErrorMsg;

    std::vector<RawPacket>              packets;      // Tramas E-AC-3 crudas para Cavern (.ec3 slice) y OpenJOC
    std::vector<WorkChunk>              chunks;
    std::vector<std::vector<int16_t>>   chunkBuffers; // Asignacion bajo demanda: 2.25 MiB por bloque
    std::vector<OamdFrameSnapshot>      oamdTimeline;
    // Estados de bloque: 0=pendiente, 1=en proceso, 2=listo en RAM, 3=listo en disco (%TEMP%)
    std::unique_ptr<std::atomic<uint8_t>[]> chunkState;

    std::mutex            schedMtx;
    std::mutex            diskMtx;
    HANDLE                hDiskFile = INVALID_HANDLE_VALUE;

    std::atomic<size_t>   allocatedPcmRamBytes{ 0 };
    std::atomic<size_t>   packetsRamBytes{ 0 };
    std::atomic<size_t>   priorityChunk{ 0 };
    std::atomic<size_t>   completedRamChunks{ 0 };
    std::atomic<size_t>   pendingDiskChunks{ 0 };
    std::atomic<size_t>   decodedCpuSamples{ 0 };
    std::atomic<bool>     fullyInRam{ false };
    std::atomic<int>      failCount{ 0 };
    std::atomic<bool>     fatalDecodeError{ false };

    std::atomic<bool>     timingStarted{ false };
    std::chrono::steady_clock::time_point decodeStartTime;
    double                finalSpeedX = 0.0;

    ~Joc714TrackCache() {
        std::lock_guard<std::mutex> lk(diskMtx);
        if (hDiskFile != INVALID_HANDLE_VALUE) {
            CloseHandle(hDiskFile);
            hDiskFile = INVALID_HANDLE_VALUE;
        }
    }

    size_t GetCurrentRamBytes() const {
        return allocatedPcmRamBytes.load(std::memory_order_relaxed) +
               packetsRamBytes.load(std::memory_order_relaxed);
    }

    bool IsFullyInRam() const {
        return fullyInRam.load(std::memory_order_acquire);
    }

    bool HasFatalError() const {
        return fatalDecodeError.load(std::memory_order_acquire);
    }

    bool HasWorkPending(bool preloadOnly, bool cavernBusy) const {
        if (fullyInRam.load(std::memory_order_acquire) || chunks.empty()) return false;
        size_t limit = preloadOnly ? std::min(chunks.size(), PRELOAD_CHUNK_LIMIT) : chunks.size();
        bool hasDisk = false;
        bool hasCpu = false;
        for (size_t i = 0; i < limit; ++i) {
            uint8_t st = chunkState[i].load(std::memory_order_relaxed);
            if (st == 3) { hasDisk = true; break; }
            if (st == 0) hasCpu = true;
        }
        if (hasDisk) return true;
        if (!hasCpu || fatalDecodeError.load(std::memory_order_acquire)) return false;
        return !(backend == JOC_BACKEND_CAVERN && cavernBusy);
    }

    bool IsPreloadReady() const {
        if (chunks.empty()) return true;
        size_t limit = std::min(chunks.size(), PRELOAD_CHUNK_LIMIT);
        bool fatal = fatalDecodeError.load(std::memory_order_acquire);
        for (size_t i = 0; i < limit; ++i) {
            uint8_t st = chunkState[i].load(std::memory_order_acquire);
            if (st == 3) return false;
            if (!fatal && st != 2) return false;
        }
        return true;
    }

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

    // Prioriza SIEMPRE bloques ya existentes en %TEMP% (st == 3) antes de lanzar CPU (st == 0)
    bool ClaimNextChunk(size_t& outIdx, bool& outFromDisk, bool preloadOnly, bool allowCpu) {
        std::lock_guard<std::mutex> lk(schedMtx);
        if (fullyInRam.load(std::memory_order_acquire) || chunks.empty()) {
            return false;
        }

        size_t total = preloadOnly ? std::min(chunks.size(), PRELOAD_CHUNK_LIMIT) : chunks.size();
        size_t start = preloadOnly ? 0 : (priorityChunk.load(std::memory_order_acquire) % total);

        for (size_t off = 0; off < total; ++off) {
            size_t idx = (start + off) % total;
            if (chunkState[idx].load(std::memory_order_relaxed) == 3) {
                chunkState[idx].store(1, std::memory_order_release);
                if (pendingDiskChunks.load(std::memory_order_relaxed) > 0) {
                    pendingDiskChunks.fetch_sub(1, std::memory_order_relaxed);
                }
                outFromDisk = true;
                outIdx = idx;
                return true;
            }
        }

        if (!allowCpu || fatalDecodeError.load(std::memory_order_acquire)) {
            return false;
        }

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
            if (wasFromDisk) {
                pendingDiskChunks.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void CommitChunkToRam(size_t cIdx, std::vector<int16_t>&& pcmBlock, size_t writtenSamples, bool fromDisk) {
        size_t blockBytes = pcmBlock.size() * sizeof(int16_t);
        chunkBuffers[cIdx] = std::move(pcmBlock);
        allocatedPcmRamBytes.fetch_add(blockBytes, std::memory_order_relaxed);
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

    bool ReadChunkFromDisk(size_t cIdx, std::vector<int16_t>& outBuf) {
        std::lock_guard<std::mutex> lk(diskMtx);
        if (hDiskFile == INVALID_HANDLE_VALUE || cIdx >= chunks.size()) return false;

        size_t sampleCnt = (chunks[cIdx].endAu - chunks[cIdx].startAu) * SAMPLES_PER_AU;
        size_t byteCnt = sampleCnt * 12ULL * sizeof(int16_t);
        outBuf.resize(sampleCnt * 12ULL);

        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(diskPcmBaseOffset + cIdx * CHUNK_MAX_BYTES);
        if (!SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) return false;

        DWORD rd = 0;
        if (!ReadFile(hDiskFile, outBuf.data(), static_cast<DWORD>(byteCnt), &rd, nullptr) || rd != byteCnt) {
            return false;
        }
        return true;
    }

    void WriteChunkToDisk(size_t cIdx) {
        std::lock_guard<std::mutex> lk(diskMtx);
        if (!diskCacheEnabled || hDiskFile == INVALID_HANDLE_VALUE || cIdx >= chunks.size()) return;
        if (chunkBuffers[cIdx].empty()) return;

        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(diskPcmBaseOffset + cIdx * CHUNK_MAX_BYTES);
        if (!SetFilePointerEx(hDiskFile, pos, nullptr, FILE_BEGIN)) return;

        DWORD wr = 0;
        DWORD byteCnt = static_cast<DWORD>(chunkBuffers[cIdx].size() * sizeof(int16_t));
        if (!WriteFile(hDiskFile, chunkBuffers[cIdx].data(), byteCnt, &wr, nullptr) || wr != byteCnt) return;

        LARGE_INTEGER bmPos{};
        bmPos.QuadPart = static_cast<LONGLONG>(sizeof(JocDiskCacheHeader) + cIdx);
        if (SetFilePointerEx(hDiskFile, bmPos, nullptr, FILE_BEGIN)) {
            uint8_t flag = 1;
            WriteFile(hDiskFile, &flag, 1, &wr, nullptr);
        }
    }

    bool SampleOamdInterpolated(uint64_t playSample, OamdFrameSnapshot& outSnap) const {
        if (!hasOamdTimeline || oamdTimeline.empty()) return false;
        double auFloat = static_cast<double>(playSample) / static_cast<double>(SAMPLES_PER_AU);
        size_t maxIdx = oamdTimeline.size() - 1;
        auFloat = std::clamp(auFloat, 0.0, static_cast<double>(maxIdx));
        size_t idx0 = static_cast<size_t>(auFloat);
        size_t idx1 = std::min(idx0 + 1, maxIdx);
        float alpha = static_cast<float>(auFloat - static_cast<double>(idx0));

        outSnap.objectCount = oamdTimeline[idx0].objectCount;
        for (int i = 0; i < 16; ++i) {
            const OamdObjPos3& a = oamdTimeline[idx0].slots[i];
            const OamdObjPos3& b = oamdTimeline[idx1].slots[i];
            outSnap.slots[i].x = a.x + (b.x - a.x) * alpha;
            outSnap.slots[i].y = a.y + (b.y - a.y) * alpha;
            outSnap.slots[i].z = a.z + (b.z - a.z) * alpha;
            outSnap.slots[i].valid = a.valid || b.valid;
        }
        return true;
    }

    void DrawBufferedSegments(HDC hdc, const RECT& rcChannel) const {
        if (chunks.empty()) return;
        int w = static_cast<int>(rcChannel.right - rcChannel.left);
        if (w <= 2) return;

        HBRUSH brRam  = CreateSolidBrush(RGB(45, 185, 130));  // Verde azulado: listo en RAM
        HBRUSH brDisk = CreateSolidBrush(RGB(55, 135, 185));  // Azul acero: guardado en %TEMP%
        HBRUSH brWork = CreateSolidBrush(RGB(215, 170, 55));  // Ambar: decodificando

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
};

// =========================================================================
// MOTOR DUAL PERSISTENTE v18.3: CAVERN 2.1 (EC3 SLICE) + OPENJOC CON CACHE AISLADO
// =========================================================================
class Joc714RamEngine {
public:
    ~Joc714RamEngine() {
        ShutdownPool();
        if (m_hDll) {
            FreeLibrary(m_hDll);
            m_hDll = nullptr;
        }
    }

    static std::wstring GetExecutableDirectory() {
        wchar_t buf[MAX_PATH] = L"";
        DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return L"";
        std::wstring path(buf, n);
        size_t slash = path.find_last_of(L"\\/");
        return (slash != std::wstring::npos) ? path.substr(0, slash) : L"";
    }

    static std::wstring FindCavernCliPath() {
        std::wstring exeDir = GetExecutableDirectory();
        std::vector<std::wstring> candidates;
        if (!exeDir.empty()) {
            candidates.push_back(exeDir + L"\\CavernCli.exe");
            candidates.push_back(exeDir + L"\\CavernCli\\CavernCli.exe");
            candidates.push_back(exeDir + L"\\CavernCli\\bin\\Release\\CavernCli.exe");
        }
        candidates.push_back(L"CavernCli.exe");
        candidates.push_back(L"CavernCli\\CavernCli.exe");
        candidates.push_back(L"CavernCli\\bin\\Release\\CavernCli.exe");

        for (const auto& p : candidates) {
            DWORD attr = GetFileAttributesW(p.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                return p;
            }
        }
        return L"";
    }

    static std::shared_ptr<Joc714TrackCache> BuildCacheFromFile(const std::wstring& filepath,
                                                                uint32_t expectedSampleRate,
                                                                JocBackendType backend,
                                                                std::wstring& outErrorNote) {
        outErrorNote.clear();
        auto cache = std::make_shared<Joc714TrackCache>();
        cache->filepath = filepath;
        cache->backend = backend;
        cache->sampleRate = (expectedSampleRate > 0) ? expectedSampleRate : 48000;
        cache->diskCachePath = JocDiskCacheUtils::BuildCacheFilePath(filepath, backend);

        // 1. Intentar abrir cache persistente v5 especifico de este motor en %TEMP%\Monitor360_JocCache
        size_t diskHitChunks = 0;
        bool needDemuxPackets = true;

        if (!cache->diskCachePath.empty()) {
            HANDLE hExisting = CreateFileW(cache->diskCachePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                           FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hExisting != INVALID_HANDLE_VALUE) {
                JocDiskCacheHeader hdr{};
                DWORD rd = 0;
                if (ReadFile(hExisting, &hdr, sizeof(hdr), &rd, nullptr) && rd == sizeof(hdr) &&
                    hdr.magic == 0x43303633u && hdr.version == 5 &&
                    hdr.backendId == static_cast<uint32_t>(backend) &&
                    hdr.numChunks > 0 && hdr.totalSamples > 0) {
                    std::vector<uint8_t> bitmap(hdr.numChunks, 0);
                    if (ReadFile(hExisting, bitmap.data(), hdr.numChunks, &rd, nullptr) && rd == hdr.numChunks) {
                        std::vector<OamdFrameSnapshot> oamd(hdr.oamdCount);
                        DWORD oamdBytes = hdr.oamdCount * static_cast<DWORD>(sizeof(OamdFrameSnapshot));
                        bool oamdOk = (oamdBytes == 0) ||
                                      (ReadFile(hExisting, oamd.data(), oamdBytes, &rd, nullptr) && rd == oamdBytes);
                        if (oamdOk) {
                            cache->sampleRate = hdr.sampleRate;
                            cache->totalSamples = hdr.totalSamples;
                            cache->oamdTimeline = std::move(oamd);
                            cache->hasOamdTimeline = !cache->oamdTimeline.empty();
                            cache->diskPcmBaseOffset = sizeof(JocDiskCacheHeader) + hdr.numChunks + oamdBytes;
                            cache->hDiskFile = hExisting;
                            cache->diskCacheEnabled = true;

                            size_t totalAus = static_cast<size_t>(hdr.totalSamples / Joc714TrackCache::SAMPLES_PER_AU);
                            cache->chunks.reserve(hdr.numChunks);
                            for (size_t s = 0; s < totalAus; s += Joc714TrackCache::CHUNK_AUS) {
                                Joc714TrackCache::WorkChunk wc{};
                                wc.startAu = s;
                                wc.endAu = std::min(totalAus, s + Joc714TrackCache::CHUNK_AUS);
                                wc.prerollStart = (s >= Joc714TrackCache::PREROLL_AUS) ? (s - Joc714TrackCache::PREROLL_AUS) : 0;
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
                            cache->pendingDiskChunks.store(diskHitChunks, std::memory_order_relaxed);

                            // Solo omitimos el demux si el 100% de los bloques ya estan en %TEMP%
                            if (diskHitChunks == cache->chunks.size()) {
                                needDemuxPackets = false;
                            }
                        } else {
                            CloseHandle(hExisting);
                        }
                    } else {
                        CloseHandle(hExisting);
                    }
                } else {
                    CloseHandle(hExisting);
                }
            }
        }

        // 2. Extraer linea de tiempo OAMD (Sala 3D) y tramas E-AC-3 crudas (para cortes .ec3 en Cavern y para OpenJOC)
        if (needDemuxPackets) {
            int utf8Len = WideCharToMultiByte(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), NULL, 0, NULL, NULL);
            std::string utf8Path(static_cast<size_t>(utf8Len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, filepath.c_str(), static_cast<int>(filepath.size()), &utf8Path[0], utf8Len, NULL, NULL);

            AVFormatContext* fmt = nullptr;
            if (avformat_open_input(&fmt, utf8Path.c_str(), nullptr, nullptr) < 0 ||
                avformat_find_stream_info(fmt, nullptr) < 0) {
                outErrorNote = L"No se pudo abrir contenedor para JOC 7.1.4.";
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
            OamdFrameSnapshot lastGoodOamd{};
            bool hasAnyOamd = cache->hasOamdTimeline;
            bool needBuildOamd = cache->oamdTimeline.empty();
            size_t totalPktBytes = 0;

            while (av_read_frame(fmt, pkt) >= 0) {
                if (pkt->stream_index == audioIdx && pkt->data && pkt->size > 0) {
                    if (needBuildOamd) {
                        OamdFrameSnapshot snap{};
                        if (ExtractOamdPayloadFromEac3Packet(pkt->data, static_cast<size_t>(pkt->size), oamdBuf) &&
                            ParseOamdAbsoluteFrame(oamdBuf, snap)) {
                            lastGoodOamd = snap;
                            hasAnyOamd = true;
                            cache->oamdTimeline.push_back(snap);
                        } else {
                            cache->oamdTimeline.push_back(hasAnyOamd ? lastGoodOamd : snap);
                        }
                    }
                    Joc714TrackCache::RawPacket rp{};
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
                outErrorNote = L"E-AC-3 sin carga JOC/OAMD (usando cama est\u00E1ndar).";
                return nullptr;
            }

            cache->packetsRamBytes.store(totalPktBytes, std::memory_order_relaxed);
            cache->hasOamdTimeline = hasAnyOamd;

            if (cache->chunks.empty()) {
                size_t packetCount = cache->packets.size();
                cache->totalSamples = static_cast<uint64_t>(packetCount) * Joc714TrackCache::SAMPLES_PER_AU;
                size_t maxPcmBytes = static_cast<size_t>(cache->totalSamples) * 12ULL * sizeof(int16_t);
                if (maxPcmBytes > Joc714TrackCache::MAX_SINGLE_TRACK_RAM_BYTES) {
                    double reqMiB = static_cast<double>(maxPcmBytes) / (1024.0 * 1024.0);
                    wchar_t buf[200];
                    std::swprintf(buf, 200, L"Pista demasiado larga para 7.1.4 (%.0f MiB > 512 MiB). Usando Modo H\u00EDbrido 5.1.", reqMiB);
                    outErrorNote = buf;
                    return nullptr;
                }

                for (size_t s = 0; s < packetCount; s += Joc714TrackCache::CHUNK_AUS) {
                    Joc714TrackCache::WorkChunk wc{};
                    wc.startAu = s;
                    wc.endAu = std::min(packetCount, s + Joc714TrackCache::CHUNK_AUS);
                    wc.prerollStart = (s >= Joc714TrackCache::PREROLL_AUS) ? (s - Joc714TrackCache::PREROLL_AUS) : 0;
                    cache->chunks.push_back(wc);
                }

                cache->chunkBuffers.resize(cache->chunks.size());
                cache->chunkState.reset(new std::atomic<uint8_t>[cache->chunks.size()]);
                for (size_t i = 0; i < cache->chunks.size(); ++i) {
                    cache->chunkState[i].store(0, std::memory_order_relaxed);
                }

                if (!cache->diskCachePath.empty()) {
                    JocDiskCacheUtils::EnforceDiskBudget(cache->diskCachePath);
                    HANDLE hNew = CreateFileW(cache->diskCachePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS,
                                              FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (hNew != INVALID_HANDLE_VALUE) {
                        DWORD tmpOut = 0;
                        DeviceIoControl(hNew, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &tmpOut, nullptr);

                        JocDiskCacheHeader hdr{};
                        hdr.sampleRate = cache->sampleRate;
                        hdr.numChunks = static_cast<uint32_t>(cache->chunks.size());
                        hdr.totalSamples = cache->totalSamples;
                        hdr.oamdCount = static_cast<uint32_t>(cache->oamdTimeline.size());
                        hdr.backendId = static_cast<uint32_t>(backend);

                        std::vector<uint8_t> emptyBitmap(hdr.numChunks, 0);
                        DWORD wr = 0;
                        DWORD oamdBytes = hdr.oamdCount * static_cast<DWORD>(sizeof(OamdFrameSnapshot));
                        bool ok = WriteFile(hNew, &hdr, sizeof(hdr), &wr, nullptr) &&
                                  WriteFile(hNew, emptyBitmap.data(), hdr.numChunks, &wr, nullptr) &&
                                  (oamdBytes == 0 || WriteFile(hNew, cache->oamdTimeline.data(), oamdBytes, &wr, nullptr));
                        if (ok) {
                            cache->diskPcmBaseOffset = sizeof(JocDiskCacheHeader) + hdr.numChunks + oamdBytes;
                            cache->hDiskFile = hNew;
                            cache->diskCacheEnabled = true;
                        } else {
                            CloseHandle(hNew);
                        }
                    }
                }
            }
        }

        const wchar_t* engineTag = GetJocBackendDisplayName(backend);
        wchar_t okBuf[240];
        if (diskHitChunks == cache->chunks.size() && !cache->chunks.empty()) {
            std::swprintf(okBuf, 240, L"JOC 7.1.4 (%ls) restaurado desde cach\u00E9 %%TEMP%% v5 (100%% listo en disco | 0%% CPU).", engineTag);
        } else if (diskHitChunks > 0) {
            std::swprintf(okBuf, 240, L"JOC 7.1.4 activo (%ls | %zu/%zu bloques recuperados de %%TEMP%%).",
                          engineTag, diskHitChunks, cache->chunks.size());
        } else {
            std::swprintf(okBuf, 240, L"JOC 7.1.4 activo (%ls).", engineTag);
        }
        cache->statusNote = okBuf;
        return cache;
    }

    bool EnsureEngineReady(JocBackendType requestedBackend, std::wstring& outErr) {
        outErr.clear();
        if (requestedBackend == JOC_BACKEND_CAVERN) {
            if (!m_cavernChecked || m_cavernCliPath.empty()) {
                m_cavernCliPath = FindCavernCliPath();
                m_cavernChecked = true;
            }
            if (m_cavernCliPath.empty()) {
                outErr = L"CavernCli.exe no encontrado (verifica CavernCli\\bin\\Release o selecciona OpenJOC).";
                return false;
            }
        } else {
            if (!EnsureDllLoaded()) {
                outErr = L"openjoc_capi.dll no encontrada junto al ejecutable (selecciona Cavern 2.1 o copia la DLL).";
                return false;
            }
        }
        EnsurePoolStarted();
        return true;
    }

    void AttachActiveCache(const std::shared_ptr<Joc714TrackCache>& cache, uint64_t resumeSample) {
        if (cache) EnsurePoolStarted();
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            m_activeCache = cache;
            if (m_preloadCache == cache) {
                m_preloadCache.reset();
            }
            if (cache) {
                uint64_t clamped = (resumeSample < cache->totalSamples) ? resumeSample : 0;
                m_readSampleCursor.store(clamped, std::memory_order_release);
                size_t startChunk = static_cast<size_t>((clamped / Joc714TrackCache::SAMPLES_PER_AU) / Joc714TrackCache::CHUNK_AUS);
                if (startChunk < cache->chunks.size()) {
                    cache->priorityChunk.store(startChunk, std::memory_order_release);
                }
            }
            m_workGeneration.fetch_add(1, std::memory_order_acq_rel);
        }
        m_workersPaused.store(false, std::memory_order_release);
        m_cv.notify_all();
    }

    // Desacopla caches y espera a que los hilos liberen sus shared_ptr/hDiskFile antes de reabrir archivos en %TEMP%
    void DetachActiveCache() {
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            m_activeCache.reset();
            m_preloadCache.reset();
            m_workGeneration.fetch_add(1, std::memory_order_acq_rel);
        }
        m_cv.notify_all();
        for (int i = 0; i < 300 && m_activeWorkerRuns.load(std::memory_order_acquire) > 0; ++i) {
            Sleep(5);
        }
    }

    void SetPreloadCache(const std::shared_ptr<Joc714TrackCache>& cache) {
        if (cache) EnsurePoolStarted();
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            if (cache != m_activeCache) {
                m_preloadCache = cache;
            }
        }
        m_cv.notify_all();
    }

    void ClearPreloadCache() {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        m_preloadCache.reset();
    }

    void SetWorkersPaused(bool paused) {
        m_workersPaused.store(paused, std::memory_order_release);
        if (!paused) {
            m_cv.notify_all();
        }
    }

    void ShutdownPool() {
        m_stopPool.store(true, std::memory_order_release);
        m_workersPaused.store(false, std::memory_order_release);
        m_cv.notify_all();
        for (auto& w : m_workers) {
            if (w.joinable()) w.join();
        }
        m_workers.clear();
        std::lock_guard<std::mutex> lk(m_poolMtx);
        m_activeCache.reset();
        m_preloadCache.reset();
        m_cavernWorkerBusy = false;
        m_poolStarted = false;
    }

    bool IsActive() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return (m_activeCache != nullptr);
    }

    JocBackendType GetActiveBackend() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache ? m_activeCache->backend : JOC_BACKEND_CAVERN;
    }

    bool IsActiveFullyDecoded() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache && m_activeCache->IsFullyInRam();
    }

    bool HasFatalError() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache && m_activeCache->HasFatalError();
    }

    bool IsPreloading() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_preloadCache && !m_preloadCache->IsPreloadReady();
    }

    double GetDecodedPercent() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache ? m_activeCache->GetDecodedPercent() : 0.0;
    }

    double GetPreloadPercent() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        if (!m_preloadCache || m_preloadCache->chunks.empty()) return 0.0;
        size_t limit = std::min(m_preloadCache->chunks.size(), Joc714TrackCache::PRELOAD_CHUNK_LIMIT);
        size_t ready = 0;
        for (size_t i = 0; i < limit; ++i) {
            if (m_preloadCache->chunkState[i].load(std::memory_order_relaxed) == 2) ready++;
        }
        return (100.0 * static_cast<double>(ready)) / static_cast<double>(limit);
    }

    double GetAverageSpeedX() const {
        std::lock_guard<std::mutex> lk(m_poolMtx);
        return m_activeCache ? m_activeCache->GetAverageSpeedX() : 0.0;
    }

    void SeekToSample(uint64_t samplePos) {
        std::shared_ptr<Joc714TrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (!cache) return;
        uint64_t clamped = (cache->totalSamples > 0) ? std::min<uint64_t>(samplePos, cache->totalSamples - 1) : 0;
        m_readSampleCursor.store(clamped, std::memory_order_release);
        size_t targetChunk = static_cast<size_t>((clamped / Joc714TrackCache::SAMPLES_PER_AU) / Joc714TrackCache::CHUNK_AUS);
        if (targetChunk < cache->chunks.size()) {
            cache->priorityChunk.store(targetChunk, std::memory_order_release);
        }
        m_cv.notify_all();
    }

    uint32_t ReadFramesInterleaved(float* outInterleaved12, uint32_t framesRequested,
                                   bool& outHitEof, bool& outNeedsBuffering) {
        outHitEof = false;
        outNeedsBuffering = false;

        std::shared_ptr<Joc714TrackCache> cache;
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

        size_t startChunk = static_cast<size_t>((cur / Joc714TrackCache::SAMPLES_PER_AU) / Joc714TrackCache::CHUNK_AUS);
        if (startChunk < cache->chunks.size() && cache->chunkState[startChunk].load(std::memory_order_acquire) != 2) {
            cache->priorityChunk.store(startChunk, std::memory_order_release);
            m_cv.notify_all();
            outNeedsBuffering = true;
            return 0;
        }

        uint32_t copied = 0;
        const float sampleGain = (cache->backend == JOC_BACKEND_OPENJOC)
            ? (OPENJOC_MAKEUP_GAIN / 32767.0f)
            : (CAVERN_UNPACK_SCALE / 32767.0f);

        while (copied < framesRequested && cur < cache->totalSamples) {
            size_t cIdx = static_cast<size_t>((cur / Joc714TrackCache::SAMPLES_PER_AU) / Joc714TrackCache::CHUNK_AUS);
            if (cIdx >= cache->chunks.size()) break;
            if (cache->chunkState[cIdx].load(std::memory_order_acquire) != 2) {
                cache->priorityChunk.store(cIdx, std::memory_order_release);
                m_cv.notify_all();
                if (copied == 0) outNeedsBuffering = true;
                break;
            }

            uint64_t chunkStartSample = cache->chunks[cIdx].startAu * Joc714TrackCache::SAMPLES_PER_AU;
            uint64_t chunkEndSample = std::min<uint64_t>(cache->totalSamples, cache->chunks[cIdx].endAu * Joc714TrackCache::SAMPLES_PER_AU);
            uint64_t offsetInChunk = cur - chunkStartSample;
            uint64_t availInChunk = chunkEndSample - cur;
            uint32_t step = static_cast<uint32_t>(std::min<uint64_t>(framesRequested - copied, availInChunk));

            const auto& blk = cache->chunkBuffers[cIdx];
            if ((offsetInChunk + step) * 12ULL > blk.size()) break;

            const int16_t* src = &blk[static_cast<size_t>(offsetInChunk) * 12ULL];
            float* dst = outInterleaved12 + copied * 12ULL;
            size_t totalVals = static_cast<size_t>(step) * 12ULL;
            for (size_t i = 0; i < totalVals; ++i) {
                dst[i] = static_cast<float>(src[i]) * sampleGain;
            }

            cur += step;
            copied += step;
        }

        m_readSampleCursor.store(cur, std::memory_order_release);
        if (cur >= cache->totalSamples && copied < framesRequested) {
            outHitEof = true;
        }
        return copied;
    }

    bool SampleOamdInterpolated(uint64_t playSample, OamdFrameSnapshot& outSnap) const {
        std::shared_ptr<Joc714TrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        return cache ? cache->SampleOamdInterpolated(playSample, outSnap) : false;
    }

    void DrawBufferedSegments(HDC hdc, const RECT& rcChannel) const {
        std::shared_ptr<Joc714TrackCache> cache;
        {
            std::lock_guard<std::mutex> lk(m_poolMtx);
            cache = m_activeCache;
        }
        if (cache) cache->DrawBufferedSegments(hdc, rcChannel);
    }

private:
    using PfnConfigInitV1_7        = openjoc_status (*)(openjoc_decoder_config*);
    using PfnStreamCreate          = openjoc_status (*)(const openjoc_decoder_config*, openjoc_stream_decoder**);
    using PfnStreamSendChunk       = openjoc_status (*)(openjoc_stream_decoder*, const uint8_t*, size_t, int64_t, uint32_t);
    using PfnStreamRecvFrame       = openjoc_status (*)(openjoc_stream_decoder*, openjoc_pcm_frame*);
    using PfnStreamDrain           = openjoc_status (*)(openjoc_stream_decoder*);
    using PfnStreamDestroy         = void (*)(openjoc_stream_decoder*);
    using PfnStreamGetChannelLabel = const char* (*)(const openjoc_stream_decoder*, size_t);
    using PfnPcmFrameInit          = openjoc_status (*)(openjoc_pcm_frame*);

    template <typename FuncPtr>
    static FuncPtr LoadSym(HMODULE hDll, const char* name) {
        FARPROC p = GetProcAddress(hDll, name);
        FuncPtr fn = nullptr;
        if (p) std::memcpy(&fn, &p, sizeof(fn));
        return fn;
    }

    static int MapLabelToBus(const char* lbl) {
        if (!lbl) return -1;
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

    bool EnsureDllLoaded() {
        if (m_dllReady) return true;
        std::wstring exeDir = GetExecutableDirectory();
        std::vector<std::wstring> candidates;
        if (!exeDir.empty()) {
            candidates.push_back(exeDir + L"\\openjoc_capi.dll");
            candidates.push_back(exeDir + L"\\lib\\openjoc_capi.dll");
        }
        candidates.push_back(L"openjoc_capi.dll");
        candidates.push_back(L"lib\\openjoc_capi.dll");
        candidates.push_back(L"..\\lib\\openjoc_capi.dll");

        for (const auto& path : candidates) {
            m_hDll = LoadLibraryW(path.c_str());
            if (m_hDll) break;
        }
        if (!m_hDll) return false;

        m_fnCfgInit   = LoadSym<PfnConfigInitV1_7>(m_hDll, "openjoc_decoder_config_init_v1_7");
        m_fnCreate    = LoadSym<PfnStreamCreate>(m_hDll, "openjoc_stream_decoder_create");
        m_fnSendChunk = LoadSym<PfnStreamSendChunk>(m_hDll, "openjoc_stream_decoder_send_chunk");
        m_fnRecvFrame = LoadSym<PfnStreamRecvFrame>(m_hDll, "openjoc_stream_decoder_receive_frame");
        m_fnDrain     = LoadSym<PfnStreamDrain>(m_hDll, "openjoc_stream_decoder_drain");
        m_fnDestroy   = LoadSym<PfnStreamDestroy>(m_hDll, "openjoc_stream_decoder_destroy");
        m_fnGetLabel  = LoadSym<PfnStreamGetChannelLabel>(m_hDll, "openjoc_stream_decoder_get_channel_label");
        m_fnPcmInit   = LoadSym<PfnPcmFrameInit>(m_hDll, "openjoc_pcm_frame_init");

        m_dllReady = (m_fnCfgInit && m_fnCreate && m_fnSendChunk && m_fnRecvFrame &&
                      m_fnDrain && m_fnDestroy && m_fnGetLabel && m_fnPcmInit);
        return m_dllReady;
    }

    void EnsurePoolStarted() {
        if (m_poolStarted) return;
        m_stopPool.store(false, std::memory_order_release);

        unsigned int hw = std::thread::hardware_concurrency();
        int workerCount = (hw <= 2) ? 2 : std::min<int>(3, static_cast<int>(hw) - 1);

        m_workers.reserve(static_cast<size_t>(workerCount));
        for (int t = 0; t < workerCount; ++t) {
            m_workers.emplace_back([this]() { WorkerLoop(); });
        }
        m_poolStarted = true;
    }

    template <typename AbortPred>
    static bool ReadPipeWithAbort(HANDLE hPipe, HANDLE hProc, void* dst, size_t bytesWanted,
                                  size_t& outRead, const AbortPred& shouldAbort, bool& outAborted) {
        outRead = 0;
        outAborted = false;
        uint8_t* outPtr = static_cast<uint8_t*>(dst);

        while (outRead < bytesWanted) {
            if (shouldAbort()) {
                outAborted = true;
                return false;
            }

            DWORD avail = 0;
            if (!PeekNamedPipe(hPipe, nullptr, 0, nullptr, &avail, nullptr)) {
                return true;
            }

            if (avail == 0) {
                if (WaitForSingleObject(hProc, 0) == WAIT_OBJECT_0) {
                    if (!PeekNamedPipe(hPipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) {
                        return true;
                    }
                } else {
                    Sleep(3);
                    continue;
                }
            }

            DWORD toRead = static_cast<DWORD>(std::min<size_t>(bytesWanted - outRead, std::min<size_t>(avail, 65536ULL)));
            DWORD got = 0;
            if (!ReadFile(hPipe, outPtr + outRead, toRead, &got, nullptr) || got == 0) {
                return true;
            }
            outRead += static_cast<size_t>(got);
        }
        return true;
    }

    // Genera un recorte temporal .ec3 crudo desde prerollStart hasta endAu para evitar cualquier bug de Seek en MP4/M4A
    void RunCavernPipeRun(const std::shared_ptr<Joc714TrackCache>& target, size_t startChunkIdx,
                          bool isPreload, uint64_t myGen) {
        size_t maxLimit = isPreload
            ? std::min(target->chunks.size(), Joc714TrackCache::PRELOAD_CHUNK_LIMIT)
            : target->chunks.size();

        size_t runEnd = startChunkIdx + 1;
        while (runEnd < maxLimit && target->chunkState[runEnd].load(std::memory_order_acquire) == 0) {
            runEnd++;
        }

        size_t prerollAu = target->chunks[startChunkIdx].prerollStart;
        size_t startAu   = target->chunks[startChunkIdx].startAu;
        size_t endAu     = target->chunks[runEnd - 1].endAu;
        uint64_t skipSamples = static_cast<uint64_t>(startAu - prerollAu) * Joc714TrackCache::SAMPLES_PER_AU;
        uint64_t runSamples  = static_cast<uint64_t>(endAu - startAu) * Joc714TrackCache::SAMPLES_PER_AU;

        if (runSamples == 0 || m_cavernCliPath.empty() || target->packets.empty() || endAu > target->packets.size()) {
            target->RevertChunk(startChunkIdx, false);
            return;
        }

        std::wstring cacheDir = JocDiskCacheUtils::GetCacheDir();
        if (cacheDir.empty()) {
            target->RevertChunk(startChunkIdx, false);
            return;
        }

        uint64_t sliceSeq = m_sliceSeq.fetch_add(1, std::memory_order_relaxed);
        wchar_t sliceName[96];
        std::swprintf(sliceName, 96, L"\\cav_slice_%lu_%llu.ec3",
                      static_cast<unsigned long>(GetCurrentProcessId()),
                      static_cast<unsigned long long>(sliceSeq));
        std::wstring slicePath = cacheDir + sliceName;

        HANDLE hSlice = CreateFileW(slicePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (hSlice == INVALID_HANDLE_VALUE) {
            target->RevertChunk(startChunkIdx, false);
            Sleep(20);
            return;
        }

        bool sliceOk = true;
        for (size_t au = prerollAu; au < endAu; ++au) {
            const auto& pktBytes = target->packets[au].bytes;
            if (!pktBytes.empty()) {
                DWORD wr = 0;
                if (!WriteFile(hSlice, pktBytes.data(), static_cast<DWORD>(pktBytes.size()), &wr, nullptr) ||
                    wr != static_cast<DWORD>(pktBytes.size())) {
                    sliceOk = false;
                    break;
                }
            }
        }
        CloseHandle(hSlice);

        if (!sliceOk) {
            DeleteFileW(slicePath.c_str());
            target->RevertChunk(startChunkIdx, false);
            Sleep(20);
            return;
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.bInheritHandle = TRUE;

        HANDLE hReadPipe = NULL, hWritePipe = NULL;
        HANDLE hReadErr = NULL, hWriteErr = NULL;
        if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 1024 * 1024)) {
            DeleteFileW(slicePath.c_str());
            target->RevertChunk(startChunkIdx, false);
            Sleep(20);
            return;
        }
        SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

        bool hasErrPipe = CreatePipe(&hReadErr, &hWriteErr, &sa, 65536) != 0;
        if (hasErrPipe) SetHandleInformation(hReadErr, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(STARTUPINFOW);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = hWritePipe;
        si.hStdError  = hasErrPipe ? hWriteErr : NULL;
        si.wShowWindow = SW_HIDE;

        std::wstring cmd = L"\"" + m_cavernCliPath + L"\" \"" + slicePath +
                           L"\" --pipe --skip-samples " + std::to_wstring(skipSamples) +
                           L" --max-samples " + std::to_wstring(runSamples);
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');

        PROCESS_INFORMATION pi{};
        BOOL started = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW,
                                      nullptr, nullptr, &si, &pi);

        CloseHandle(hWritePipe);
        if (hasErrPipe) CloseHandle(hWriteErr);

        if (!started) {
            CloseHandle(hReadPipe);
            if (hasErrPipe) CloseHandle(hReadErr);
            DeleteFileW(slicePath.c_str());
            target->RevertChunk(startChunkIdx, false);
            if (target->failCount.fetch_add(1, std::memory_order_relaxed) + 1 >= 2) {
                target->fatalDecodeError.store(true, std::memory_order_release);
            }
            Sleep(20);
            return;
        }

        auto BaseAbort = [&]() -> bool {
            return m_stopPool.load(std::memory_order_acquire) ||
                   m_workersPaused.load(std::memory_order_acquire) ||
                   (m_workGeneration.load(std::memory_order_acquire) != myGen);
        };

        uint8_t hdr[20] = {};
        size_t hdrRead = 0;
        bool aborted = false;
        ReadPipeWithAbort(hReadPipe, pi.hProcess, hdr, sizeof(hdr), hdrRead, BaseAbort, aborted);

        uint32_t magic = 0, chCount = 0;
        if (hdrRead == sizeof(hdr)) {
            std::memcpy(&magic, hdr + 0, 4);
            std::memcpy(&chCount, hdr + 8, 4);
        }

        const bool validMagic = (magic == 0x35313743u || magic == 0x34313743u);
        const bool legacyFullScale = (magic == 0x34313743u); // Compatibilidad si el usuario no recompilo CavernCli aun

        if (aborted) {
            target->RevertChunk(startChunkIdx, false);
        } else if (hdrRead != sizeof(hdr) || !validMagic || chCount != 12) {
            target->RevertChunk(startChunkIdx, false);
            if (target->failCount.fetch_add(1, std::memory_order_relaxed) + 1 >= 2) {
                target->fatalDecodeError.store(true, std::memory_order_release);
            }
        } else {
            for (size_t curChunk = startChunkIdx; curChunk < runEnd; ++curChunk) {
                if (curChunk > startChunkIdx) {
                    if (BaseAbort()) break;
                    if (!target->TryClaimSpecificChunk(curChunk)) break;
                }

                size_t chunkSamples = (target->chunks[curChunk].endAu - target->chunks[curChunk].startAu) * Joc714TrackCache::SAMPLES_PER_AU;
                std::vector<int16_t> localBuf(chunkSamples * 12ULL, 0);
                size_t bytesWanted = localBuf.size() * sizeof(int16_t);

                auto ShouldAbortOrReposition = [&]() -> bool {
                    if (BaseAbort()) return true;
                    if (!isPreload) {
                        size_t prio = target->priorityChunk.load(std::memory_order_acquire);
                        if (prio < target->chunks.size() && prio != curChunk && prio != curChunk + 1 &&
                            target->chunkState[prio].load(std::memory_order_relaxed) == 0) {
                            return true;
                        }
                    }
                    return false;
                };

                size_t gotBytes = 0;
                bool chunkAborted = false;
                ReadPipeWithAbort(hReadPipe, pi.hProcess, localBuf.data(), bytesWanted, gotBytes,
                                  ShouldAbortOrReposition, chunkAborted);

                if (chunkAborted) {
                    target->RevertChunk(curChunk, false);
                    break;
                }

                if (gotBytes == 0) {
                    if (curChunk == startChunkIdx) {
                        target->RevertChunk(curChunk, false);
                        if (target->failCount.fetch_add(1, std::memory_order_relaxed) + 1 >= 2) {
                            target->fatalDecodeError.store(true, std::memory_order_release);
                        }
                    } else if (curChunk + 1 == target->chunks.size()) {
                        target->CommitChunkToRam(curChunk, std::move(localBuf), chunkSamples, false);
                        target->WriteChunkToDisk(curChunk);
                    } else {
                        target->RevertChunk(curChunk, false);
                    }
                    break;
                }

                if (gotBytes < bytesWanted && curChunk + 1 < target->chunks.size()) {
                    target->RevertChunk(curChunk, false);
                    break;
                }

                // Normalizar a escala C715 (-6 dB) si el ejecutable antiguo emitio C714 a escala completa
                if (legacyFullScale) {
                    for (int16_t& s : localBuf) s = static_cast<int16_t>(s / 2);
                }

                target->CommitChunkToRam(curChunk, std::move(localBuf), chunkSamples, false);
                target->WriteChunkToDisk(curChunk);

                if (gotBytes < bytesWanted) {
                    break;
                }
            }
        }

        if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess, 0);
            WaitForSingleObject(pi.hProcess, 250);
        }

        if (hasErrPipe) {
            DWORD errAvail = 0;
            if (target->HasFatalError() && PeekNamedPipe(hReadErr, nullptr, 0, nullptr, &errAvail, nullptr) && errAvail > 0) {
                std::string errUtf8(std::min<DWORD>(errAvail, 512), '\0');
                DWORD rdErr = 0;
                if (ReadFile(hReadErr, &errUtf8[0], static_cast<DWORD>(errUtf8.size()), &rdErr, nullptr) && rdErr > 0) {
                    errUtf8.resize(rdErr);
                    int wLen = MultiByteToWideChar(CP_UTF8, 0, errUtf8.c_str(), static_cast<int>(errUtf8.size()), nullptr, 0);
                    if (wLen > 0) {
                        std::wstring wErr(static_cast<size_t>(wLen), L'\0');
                        MultiByteToWideChar(CP_UTF8, 0, errUtf8.c_str(), static_cast<int>(errUtf8.size()), &wErr[0], wLen);
                        target->lastErrorMsg = wErr;
                    }
                }
            }
            CloseHandle(hReadErr);
        }

        CloseHandle(hReadPipe);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        DeleteFileW(slicePath.c_str());
    }

    void RunOpenJocChunk(const std::shared_ptr<Joc714TrackCache>& target, size_t cIdx, uint64_t myGen) {
        if (!m_dllReady || target->packets.empty()) {
            target->RevertChunk(cIdx, false);
            target->fatalDecodeError.store(true, std::memory_order_release);
            return;
        }

        openjoc_decoder_config cfg{};
        m_fnCfgInit(&cfg);
        cfg.render_mode = OPENJOC_RENDER_SPEAKER;
        cfg.speaker_layout = "7.1.4";
        cfg.validation_profile = OPENJOC_VALIDATION_OBSERVED_VENDOR_COMPAT;
        cfg.drc = OPENJOC_DRC_DISABLED;

        const auto& wc = target->chunks[cIdx];
        openjoc_stream_decoder* dec = nullptr;
        if (m_fnCreate(&cfg, &dec) != OPENJOC_STATUS_OK || !dec) {
            target->RevertChunk(cIdx, false);
            Sleep(20);
            return;
        }

        openjoc_pcm_frame frame{};
        m_fnPcmInit(&frame);

        int route[12];
        std::fill(route, route + 12, -1);
        bool routeReady = false;

        size_t toDiscard = (wc.startAu - wc.prerollStart) * Joc714TrackCache::SAMPLES_PER_AU;
        size_t targetSamples = (wc.endAu - wc.startAu) * Joc714TrackCache::SAMPLES_PER_AU;
        size_t writtenSamples = 0;
        std::vector<int16_t> localBuf(targetSamples * 12ULL, 0);
        bool aborted = false;

        auto ShouldAbort = [&]() -> bool {
            return m_stopPool.load(std::memory_order_acquire) ||
                   m_workersPaused.load(std::memory_order_acquire) ||
                   (m_workGeneration.load(std::memory_order_acquire) != myGen);
        };

        auto Consume = [&]() {
            while (!ShouldAbort()) {
                openjoc_status rSt = m_fnRecvFrame(dec, &frame);
                if (rSt != OPENJOC_STATUS_FRAME_AVAILABLE && rSt != OPENJOC_STATUS_OK) break;
                if (frame.sample_count == 0 || !frame.data) continue;

                if (!routeReady && frame.channel_count > 0) {
                    for (uint32_t c = 0; c < frame.channel_count && c < 12; ++c) {
                        route[c] = MapLabelToBus(m_fnGetLabel(dec, c));
                    }
                    routeReady = true;
                }

                size_t offset = 0;
                if (toDiscard > 0) {
                    size_t skip = std::min(toDiscard, frame.sample_count);
                    toDiscard -= skip;
                    offset = skip;
                }

                size_t rem = frame.sample_count - offset;
                if (rem > 0 && writtenSamples < targetSamples) {
                    size_t take = std::min(rem, targetSamples - writtenSamples);
                    uint32_t inCh = frame.channel_count;
                    for (size_t s = 0; s < take; ++s) {
                        const float* src = frame.data + (offset + s) * inCh;
                        int16_t* dst = &localBuf[(writtenSamples + s) * 12ULL];
                        for (uint32_t c = 0; c < inCh && c < 12; ++c) {
                            int bus = route[c];
                            if (bus >= 0 && bus < 12) {
                                float clamped = std::clamp(src[c], -1.0f, 1.0f);
                                dst[bus] = static_cast<int16_t>(clamped * 32767.0f);
                            }
                        }
                    }
                    writtenSamples += take;
                }
            }
        };

        for (size_t au = wc.prerollStart; au < wc.endAu; ++au) {
            if (ShouldAbort()) { aborted = true; break; }
            m_fnSendChunk(dec, target->packets[au].bytes.data(), target->packets[au].bytes.size(), target->packets[au].pts, 0);
            Consume();
        }

        if (!aborted && !ShouldAbort()) {
            m_fnDrain(dec);
            Consume();
        } else {
            aborted = true;
        }
        m_fnDestroy(dec);

        if (aborted) {
            target->RevertChunk(cIdx, false);
        } else {
            target->CommitChunkToRam(cIdx, std::move(localBuf), writtenSamples, false);
            target->WriteChunkToDisk(cIdx);
        }
    }

    void WorkerLoop() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

        while (!m_stopPool.load(std::memory_order_acquire)) {
            std::shared_ptr<Joc714TrackCache> target;
            size_t cIdx = 0;
            bool fromDisk = false;
            bool isPreload = false;
            bool claimedCavernSlot = false;
            bool activeRegistered = false;
            uint64_t myGen = 0;

            {
                std::unique_lock<std::mutex> lk(m_poolMtx);
                m_cv.wait(lk, [&]() {
                    if (m_stopPool.load(std::memory_order_acquire)) return true;
                    if (m_workersPaused.load(std::memory_order_acquire)) return false;
                    if (m_activeCache && m_activeCache->HasWorkPending(false, m_cavernWorkerBusy)) return true;
                    if (m_preloadCache && m_preloadCache->HasWorkPending(true, m_cavernWorkerBusy)) return true;
                    return false;
                });
                if (m_stopPool.load(std::memory_order_acquire)) break;

                myGen = m_workGeneration.load(std::memory_order_acquire);

                if (m_activeCache && m_activeCache->HasWorkPending(false, m_cavernWorkerBusy)) {
                    bool allowCpu = !(m_activeCache->backend == JOC_BACKEND_CAVERN && m_cavernWorkerBusy);
                    if (m_activeCache->ClaimNextChunk(cIdx, fromDisk, false, allowCpu)) {
                        target = m_activeCache;
                        isPreload = false;
                        if (!fromDisk && target->backend == JOC_BACKEND_CAVERN) {
                            m_cavernWorkerBusy = true;
                            claimedCavernSlot = true;
                        }
                        m_activeWorkerRuns.fetch_add(1, std::memory_order_acq_rel);
                        activeRegistered = true;
                    }
                } else if (m_preloadCache && m_preloadCache->HasWorkPending(true, m_cavernWorkerBusy)) {
                    bool allowCpu = !(m_preloadCache->backend == JOC_BACKEND_CAVERN && m_cavernWorkerBusy);
                    if (m_preloadCache->ClaimNextChunk(cIdx, fromDisk, true, allowCpu)) {
                        target = m_preloadCache;
                        isPreload = true;
                        if (!fromDisk && target->backend == JOC_BACKEND_CAVERN) {
                            m_cavernWorkerBusy = true;
                            claimedCavernSlot = true;
                        }
                        m_activeWorkerRuns.fetch_add(1, std::memory_order_acq_rel);
                        activeRegistered = true;
                    }
                }
            }

            if (!target) {
                Sleep(10);
                continue;
            }

            if (fromDisk) {
                std::vector<int16_t> diskBuf;
                if (target->ReadChunkFromDisk(cIdx, diskBuf)) {
                    size_t smpCnt = diskBuf.size() / 12ULL;
                    target->CommitChunkToRam(cIdx, std::move(diskBuf), smpCnt, true);
                } else {
                    target->RevertChunk(cIdx, false);
                }
            } else if (target->backend == JOC_BACKEND_CAVERN) {
                RunCavernPipeRun(target, cIdx, isPreload, myGen);
            } else {
                RunOpenJocChunk(target, cIdx, myGen);
            }

            // Liberar shared_ptr (y posible hDiskFile) ANTES de avisar que el hilo quedo libre
            target.reset();
            if (claimedCavernSlot) {
                std::lock_guard<std::mutex> lk(m_poolMtx);
                m_cavernWorkerBusy = false;
            }
            if (activeRegistered) {
                m_activeWorkerRuns.fetch_sub(1, std::memory_order_release);
            }
            m_cv.notify_all();
        }
    }

    std::wstring m_cavernCliPath;
    bool m_cavernChecked = false;

    HMODULE m_hDll = nullptr;
    bool m_dllReady = false;
    bool m_poolStarted = false;
    bool m_cavernWorkerBusy = false;
    PfnConfigInitV1_7        m_fnCfgInit   = nullptr;
    PfnStreamCreate          m_fnCreate    = nullptr;
    PfnStreamSendChunk       m_fnSendChunk = nullptr;
    PfnStreamRecvFrame       m_fnRecvFrame = nullptr;
    PfnStreamDrain           m_fnDrain     = nullptr;
    PfnStreamDestroy         m_fnDestroy   = nullptr;
    PfnStreamGetChannelLabel m_fnGetLabel  = nullptr;
    PfnPcmFrameInit          m_fnPcmInit   = nullptr;

    mutable std::mutex m_poolMtx;
    std::condition_variable m_cv;
    std::shared_ptr<Joc714TrackCache> m_activeCache;
    std::shared_ptr<Joc714TrackCache> m_preloadCache;
    std::vector<std::thread> m_workers;

    std::atomic<uint64_t> m_readSampleCursor{ 0 };
    std::atomic<uint64_t> m_workGeneration{ 0 };
    std::atomic<uint64_t> m_sliceSeq{ 1 };
    std::atomic<int>      m_activeWorkerRuns{ 0 };
    std::atomic<bool>     m_workersPaused{ false };
    std::atomic<bool>     m_stopPool{ false };
};