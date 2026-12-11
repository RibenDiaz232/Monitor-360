#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiosessiontypes.h>
#include <spatialaudioclient.h>
#include <propidl.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "spatial_audio_engine.h"

struct AdmBlockKey {
    uint64_t rtimeSamples = 0;
    uint64_t durationSamples = 0;
    uint64_t interpSamples = 0;
    bool     jumpPosition = false;
    float    x = 0.0f;    // ADM Cartesiano: -1 (Izq) .. +1 (Der)
    float    y = 1.0f;    // ADM Cartesiano: -1 (Atras) .. +1 (Frente)
    float    z = 0.0f;    // ADM Cartesiano:  0 (Piso) .. +1 (Techo)
    float    size = 0.0f; // Promedio de width/depth/height en [0..1]
    float    gain = 1.0f;
};

struct AdmTrackDesc {
    int  pcmChannelIndex = -1; // 0-based dentro del WAV entrelazado
    bool isDynamicObject = false;
    int  bedLogicalBus = -1;   // 0..11 si es DirectSpeakers (cama)
    int  displayObjectId = 0;  // 1..N para la Sala 3D Direct2D
    std::string channelFormatId;
    std::string name;
    std::vector<AdmBlockKey> blocks;
};

struct AdmVisualObject {
    int   id = 0;
    float x = 0.5f;   // Espacio Monitor 360: 0=Izq, 1=Der
    float y = 0.5f;   // Espacio Monitor 360: 0=Frente, 1=Atras
    float z = 0.0f;   // Espacio Monitor 360: 0=Piso, 1=Techo
    float size = 0.0f;
    bool  valid = false;
    float level = 0.0f;
};

struct AdmHostBridge {
    HANDLE hStopEvent = NULL;
    uint32_t expectedSampleRate = 48000;
    float* pSmoothedYaw = nullptr;

    std::atomic<bool>*     pStopFlag = nullptr;
    std::atomic<bool>*     pInCallback = nullptr;
    std::atomic<bool>*     pDeviceInvalidated = nullptr;
    std::atomic<int>*      pWasapiState = nullptr;
    std::atomic<int>*      pActiveOutChannels = nullptr;
    std::atomic<bool>*     pSpatialActive = nullptr;
    std::atomic<bool>*     pSpatialDynamicMode = nullptr;
    std::atomic<bool>*     pAdmNativeSpatialActive = nullptr;
    std::atomic<bool>*     pFileLoaded = nullptr;
    std::atomic<bool>*     pIsPlaying = nullptr;
    std::atomic<uint64_t>* pCurrentFrame = nullptr;
    std::atomic<int64_t>*  pPendingSeekFrame = nullptr;
    std::atomic<bool>*     pFlushRingOnSeek = nullptr;
    std::atomic<bool>*     pTrackFinishedTrigger = nullptr;
    std::atomic<float>*    pTargetYawDegrees = nullptr;
    std::atomic<int>*      pSpeakerLayoutMode = nullptr;
    std::atomic<float>*    pMasterGain = nullptr;
    std::atomic<bool>*     pLfeFilterEnabled = nullptr;
    std::atomic<float>*    pLfeCutoffHz = nullptr;
    std::atomic<bool>*     pChannelMute = nullptr;
    std::atomic<bool>*     pChannelSolo = nullptr;
    std::atomic<float>*    pMeterRaw = nullptr;
    std::atomic<float>*    pMeterOutL = nullptr;
    std::atomic<float>*    pMeterOutR = nullptr;

    int    (*getActiveProfile)() = nullptr;
    float  (*getSpeakerAngle)(int ch, int layoutMode, int activeProfile) = nullptr;
    bool   (*hasMultiplePlaylistTracks)() = nullptr;
    float  (*processLfeFilter)(float sample, float cutoffHz, float sampleRate) = nullptr;
};

class AdmBwfEngine {
public:
    ~AdmBwfEngine() {
        Close();
    }

    void Close() {
        std::lock_guard<std::mutex> lk(m_ioMtx);
        if (m_hFile != INVALID_HANDLE_VALUE) {
            CloseHandle(m_hFile);
            m_hFile = INVALID_HANDLE_VALUE;
        }
        m_tracks.clear();
        m_rawReadBuf.clear();
        m_active.store(false, std::memory_order_release);
        m_totalSamples = 0;
        m_sampleRate = 48000;
        m_pcmChannels = 0;
        m_bitsPerSample = 24;
        m_isFloat = false;
        m_dataOffset = 0;
        m_dataSize = 0;
        m_bedCount = 0;
        m_dynamicObjCount = 0;
        m_readSampleCursor.store(0, std::memory_order_release);
        for (int i = 0; i < 128; ++i) {
            m_trackActivity[i].store(0.0f, std::memory_order_relaxed);
        }
        m_statusReport.clear();
    }

    bool IsActive() const { return m_active.load(std::memory_order_acquire); }
    uint32_t GetSampleRate() const { return m_sampleRate; }
    uint64_t GetTotalSamples() const { return m_totalSamples; }
    int GetPcmChannels() const { return m_pcmChannels; }
    int GetBedCount() const { return m_bedCount; }
    int GetDynamicObjectCount() const { return m_dynamicObjCount; }
    std::wstring GetStatusReport() const { return m_statusReport; }

    // Detecta y abre un WAV ADM BWF con objetos dinamicos reales (>0 objetos dinamicos)
    // Si es un WAV normal o ADM de cama 5.1 pura (como Track 1.wav), devuelve false para usar el flujo estandar
    bool TryOpenAdmBwf(const std::wstring& filepath) {
        Close();

        HANDLE hFile = CreateFileW(filepath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return false;

        auto ReadExactAt = [&](uint64_t offset, void* dst, size_t len) -> bool {
            LARGE_INTEGER li{};
            li.QuadPart = static_cast<LONGLONG>(offset);
            if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
            uint8_t* ptr = static_cast<uint8_t*>(dst);
            size_t total = 0;
            while (total < len) {
                DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - total, 16ULL * 1024ULL * 1024ULL));
                DWORD got = 0;
                if (!ReadFile(hFile, ptr + total, chunk, &got, nullptr) || got == 0) return false;
                total += got;
            }
            return true;
        };

        LARGE_INTEGER fileSizeLi{};
        if (!GetFileSizeEx(hFile, &fileSizeLi) || fileSizeLi.QuadPart < 44) {
            CloseHandle(hFile);
            return false;
        }
        uint64_t fileSize = static_cast<uint64_t>(fileSizeLi.QuadPart);

        uint8_t head[12] = {};
        if (!ReadExactAt(0, head, 12)) { CloseHandle(hFile); return false; }

        bool isRiff = (std::memcmp(head, "RIFF", 4) == 0);
        bool isRf64 = (std::memcmp(head, "RF64", 4) == 0);
        if ((!isRiff && !isRf64) || std::memcmp(head + 8, "WAVE", 4) != 0) {
            CloseHandle(hFile);
            return false;
        }

        uint64_t ds64DataSize = 0;
        std::unordered_map<uint32_t, uint64_t> ds64Table;

        bool hasFmt = false, isFloat = false;
        uint16_t pcmCh = 0, bps = 0;
        uint32_t sr = 48000;
        uint64_t dataOff = 0, dataSz = 0;
        uint64_t chnaOff = 0, chnaSz = 0;
        uint64_t axmlOff = 0, axmlSz = 0;

        uint64_t pos = 12;
        while (pos + 8 <= fileSize) {
            uint8_t ckHdr[8] = {};
            if (!ReadExactAt(pos, ckHdr, 8)) break;
            uint32_t ckId = 0, ckSz32 = 0;
            std::memcpy(&ckId, ckHdr, 4);
            std::memcpy(&ckSz32, ckHdr + 4, 4);

            uint64_t ckSz = ckSz32;
            if (isRf64 && ckSz32 == 0xFFFFFFFFu) {
                if (std::memcmp(ckHdr, "data", 4) == 0 && ds64DataSize > 0) {
                    ckSz = ds64DataSize;
                } else {
                    auto it = ds64Table.find(ckId);
                    if (it != ds64Table.end()) ckSz = it->second;
                }
            }

            uint64_t payloadOff = pos + 8;
            if (payloadOff + ckSz > fileSize) {
                ckSz = fileSize - payloadOff;
            }

            if (std::memcmp(ckHdr, "ds64", 4) == 0 && ckSz >= 28) {
                std::vector<uint8_t> buf(static_cast<size_t>(std::min<uint64_t>(ckSz, 4096)));
                if (ReadExactAt(payloadOff, buf.data(), buf.size())) {
                    std::memcpy(&ds64DataSize, buf.data() + 8, 8);
                    uint32_t tblLen = 0;
                    std::memcpy(&tblLen, buf.data() + 24, 4);
                    size_t off = 28;
                    for (uint32_t i = 0; i < tblLen && off + 12 <= buf.size(); ++i, off += 12) {
                        uint32_t tid = 0; uint64_t tsz = 0;
                        std::memcpy(&tid, buf.data() + off, 4);
                        std::memcpy(&tsz, buf.data() + off + 4, 8);
                        ds64Table[tid] = tsz;
                    }
                }
            } else if (std::memcmp(ckHdr, "fmt ", 4) == 0 && ckSz >= 16) {
                std::vector<uint8_t> buf(static_cast<size_t>(std::min<uint64_t>(ckSz, 64)));
                if (ReadExactAt(payloadOff, buf.data(), buf.size())) {
                    uint16_t tag = 0;
                    std::memcpy(&tag, buf.data() + 0, 2);
                    std::memcpy(&pcmCh, buf.data() + 2, 2);
                    std::memcpy(&sr, buf.data() + 4, 4);
                    std::memcpy(&bps, buf.data() + 14, 2);
                    if (tag == WAVE_FORMAT_PCM) { isFloat = false; hasFmt = true; }
                    else if (tag == WAVE_FORMAT_IEEE_FLOAT) { isFloat = true; hasFmt = true; }
                    else if (tag == WAVE_FORMAT_EXTENSIBLE && buf.size() >= 40) {
                        uint16_t subTag = 0;
                        std::memcpy(&subTag, buf.data() + 24, 2);
                        isFloat = (subTag == 3);
                        hasFmt = (subTag == 1 || subTag == 3);
                    }
                }
            } else if (std::memcmp(ckHdr, "data", 4) == 0) {
                dataOff = payloadOff;
                dataSz = ckSz;
            } else if (std::memcmp(ckHdr, "chna", 4) == 0) {
                chnaOff = payloadOff;
                chnaSz = ckSz;
            } else if (std::memcmp(ckHdr, "axml", 4) == 0) {
                axmlOff = payloadOff;
                axmlSz = ckSz;
            }

            uint64_t nextPos = payloadOff + ckSz + (ckSz & 1ULL);
            if (nextPos <= pos) break;
            pos = nextPos;
        }

        if (!hasFmt || dataOff == 0 || dataSz == 0 || chnaOff == 0 || axmlOff == 0 ||
            pcmCh == 0 || pcmCh > 128 || sr == 0 || (bps != 16 && bps != 24 && bps != 32) ||
            axmlSz > 256ULL * 1024ULL * 1024ULL) {
            CloseHandle(hFile);
            return false;
        }

        std::vector<uint8_t> chnaBuf(static_cast<size_t>(chnaSz));
        std::string axmlText(static_cast<size_t>(axmlSz), '\0');
        if (!ReadExactAt(chnaOff, chnaBuf.data(), chnaBuf.size()) ||
            !ReadExactAt(axmlOff, &axmlText[0], axmlText.size())) {
            CloseHandle(hFile);
            return false;
        }

        std::vector<AdmTrackDesc> parsedTracks;
        int bedCnt = 0, dynCnt = 0;
        if (!ParseChnaAndAxml(chnaBuf, axmlText, pcmCh, sr, parsedTracks, bedCnt, dynCnt)) {
            CloseHandle(hFile);
            return false;
        }

        // Si no hay objetos dinamicos (ej. Track 1.wav cama 5.1 pura), dejar que el decodificador estandar lo maneje
        if (dynCnt == 0 && pcmCh <= 8) {
            CloseHandle(hFile);
            return false;
        }

        size_t frameBytes = static_cast<size_t>(pcmCh) * static_cast<size_t>(bps / 8);
        uint64_t totalSmp = (frameBytes > 0) ? (dataSz / frameBytes) : 0;
        if (totalSmp == 0) {
            CloseHandle(hFile);
            return false;
        }

        std::lock_guard<std::mutex> lk(m_ioMtx);
        m_hFile = hFile;
        m_sampleRate = sr;
        m_pcmChannels = pcmCh;
        m_bitsPerSample = bps;
        m_isFloat = isFloat;
        m_dataOffset = dataOff;
        m_dataSize = dataSz;
        m_totalSamples = totalSmp;
        m_tracks = std::move(parsedTracks);
        m_bedCount = bedCnt;
        m_dynamicObjCount = dynCnt;
        m_readSampleCursor.store(0, std::memory_order_release);
        for (int i = 0; i < 128; ++i) {
            m_trackActivity[i].store(0.0f, std::memory_order_relaxed);
        }

        wchar_t rep[320];
        std::swprintf(rep, 320,
            L"ADM BWF Nativo (%d-bit/%u Hz sin compresi\u00F3n): %d ch (Cama: %d + Objetos 3D: %d) | Streaming directo (0 MB cach\u00E9).",
            bps, sr, pcmCh, bedCnt, dynCnt);
        m_statusReport = rep;

        m_active.store(true, std::memory_order_release);
        return true;
    }

    void SeekToSample(uint64_t samplePos) {
        if (!m_active.load(std::memory_order_acquire)) return;
        uint64_t clamped = (m_totalSamples > 0) ? std::min<uint64_t>(samplePos, m_totalSamples - 1) : 0;
        m_readSampleCursor.store(clamped, std::memory_order_release);
    }

    // Lee un bloque de audio entrelazado PCM float desde el WAV ADM BWF abierto, en el cursor actual
    // Devuelve la cantidad de frames leidos (0 si se alcanza EOF)
    int SampleVisualObjects(uint64_t samplePos, AdmVisualObject* outArr, int maxCount) const {
        if (!m_active.load(std::memory_order_acquire) || !outArr || maxCount <= 0) return 0;
        int written = 0;
        for (size_t t = 0; t < m_tracks.size(); ++t) {
            const auto& tr = m_tracks[t];
            if (!tr.isDynamicObject) continue;
            if (written >= maxCount) break;

            float rawAct = (t < 128) ? m_trackActivity[t].load(std::memory_order_relaxed) : 0.0f;
            float db = (rawAct > 0.0001f) ? (20.0f * std::log10(rawAct)) : -60.0f;
            float normLevel = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);

            float ax = 0.0f, ay = 1.0f, az = 0.0f, asz = 0.0f, ag = 1.0f;
            EvaluateTrackAtSample(tr, samplePos, ax, ay, az, asz, ag);

            AdmVisualObject& vo = outArr[written++];
            vo.id    = tr.displayObjectId;
            vo.x     = std::clamp((ax + 1.0f) * 0.5f, 0.0f, 1.0f);
            vo.y     = std::clamp((1.0f - ay) * 0.5f, 0.0f, 1.0f);
            vo.z     = std::clamp(az, 0.0f, 1.0f);
            vo.size  = std::clamp(asz, 0.0f, 1.0f);
            vo.level = normLevel;
            vo.valid = true;
        }
        return written;
    }

    // Proyeccion en tiempo real a 12 buses logicos 7.1.4 (para modo Binaural Interno / Crudo sin escribir en disco)
    uint32_t ReadProjected12ChBlock(float* outInterleaved12, uint32_t framesRequested, bool& outHitEof) {
        outHitEof = false;
        std::fill(outInterleaved12, outInterleaved12 + static_cast<size_t>(framesRequested) * 12ULL, 0.0f);
        if (!m_active.load(std::memory_order_acquire)) return 0;

        uint64_t cur = m_readSampleCursor.load(std::memory_order_acquire);
        if (cur >= m_totalSamples) {
            outHitEof = true;
            return 0;
        }

        uint32_t toRead = static_cast<uint32_t>(std::min<uint64_t>(framesRequested, m_totalSamples - cur));
        std::vector<float> rawFloat(static_cast<size_t>(toRead) * static_cast<size_t>(m_pcmChannels), 0.0f);
        uint32_t got = ReadPcmInterleavedFloat(cur, toRead, rawFloat.data());
        if (got == 0) {
            outHitEof = true;
            return 0;
        }

        uint64_t midSample = cur + (got / 2);
        for (size_t t = 0; t < m_tracks.size(); ++t) {
            const auto& tr = m_tracks[t];
            if (tr.pcmChannelIndex < 0 || tr.pcmChannelIndex >= m_pcmChannels) continue;

            if (!tr.isDynamicObject) {
                int bus = tr.bedLogicalBus;
                if (bus == 12 || bus == 13) {
                    int busF = (bus == 12) ? 8 : 9;
                    int busB = (bus == 12) ? 10 : 11;
                    constexpr float kM3 = 0.70710678f;
                    for (uint32_t f = 0; f < got; ++f) {
                        float s = rawFloat[f * static_cast<size_t>(m_pcmChannels) + tr.pcmChannelIndex] * kM3;
                        outInterleaved12[f * 12ULL + busF] += s;
                        outInterleaved12[f * 12ULL + busB] += s;
                    }
                } else if (bus >= 0 && bus < 12) {
                    for (uint32_t f = 0; f < got; ++f) {
                        outInterleaved12[f * 12ULL + bus] += rawFloat[f * static_cast<size_t>(m_pcmChannels) + tr.pcmChannelIndex];
                    }
                }
            } else {
                float ax = 0.0f, ay = 1.0f, az = 0.0f, asz = 0.0f, ag = 1.0f;
                EvaluateTrackAtSample(tr, midSample, ax, ay, az, asz, ag);
                float w[12] = { 0.0f };
                ComputeObjectBusWeights(ax, ay, az, w);

                float trPeak = 0.0f;
                for (uint32_t f = 0; f < got; ++f) {
                    float sourceSample = rawFloat[f * static_cast<size_t>(m_pcmChannels) + tr.pcmChannelIndex];
                    float absSample = std::fabs(sourceSample);
                    if (absSample > trPeak) trPeak = absSample;
                    float smp = sourceSample * ag;
                    float* dst = outInterleaved12 + f * 12ULL;
                    for (int b = 0; b < 12; ++b) {
                        if (w[b] > 0.0001f) dst[b] += smp * w[b];
                    }
                }
                if (t < 128) {
                    float prevAct = m_trackActivity[t].load(std::memory_order_relaxed);
                    float nextAct = (trPeak > prevAct) ? trPeak : (prevAct * 0.88f);
                    m_trackActivity[t].store(nextAct, std::memory_order_relaxed);
                }
            }
        }

        cur += got;
        m_readSampleCursor.store(cur, std::memory_order_release);
        if (cur >= m_totalSamples && got < framesRequested) {
            outHitEof = true;
        }
        return got;
    }

    // Sesion nativa ISpatialAudioClient: cada pista de objeto ADM va directo a su propio ISpatialAudioObject en Dolby Access
    SpatialRunResult RunAdmSpatialSession(const AdmHostBridge& host, int readyStateValue) {
        if (!m_active.load(std::memory_order_acquire)) return SPATIAL_RUN_UNAVAILABLE;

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

        UINT32 maxDynSupported = 0;
        pClient->GetMaxDynamicObjectCount(&maxDynSupported);

        bool hasLfeBed = false;
        uint32_t nonLfeCount = 0;
        for (const auto& tr : m_tracks) {
            if (!tr.isDynamicObject && tr.bedLogicalBus == 3) hasLfeBed = true;
            else nonLfeCount++;
        }

        if (maxDynSupported < nonLfeCount || nonLfeCount == 0) {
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
                    if (isMonoFlt32 && cand->nSamplesPerSec == m_sampleRate) {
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
        params.StaticObjectTypeMask  = hasLfeBed ? AudioObjectType_LowFrequency : AudioObjectType_None;
        params.MinDynamicObjectCount = 0;
        params.MaxDynamicObjectCount = nonLfeCount;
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

        const size_t numTracks = m_tracks.size();
        host.pSpatialActive->store(true, std::memory_order_release);
        host.pSpatialDynamicMode->store(true, std::memory_order_release);
        if (host.pAdmNativeSpatialActive) host.pAdmNativeSpatialActive->store(true, std::memory_order_release);
        host.pActiveOutChannels->store(static_cast<int>(numTracks), std::memory_order_release);
        host.pWasapiState->store(readyStateValue, std::memory_order_release);

        std::vector<ISpatialAudioObject*> objs(numTracks, nullptr);
        std::vector<float> rawInterleaved(static_cast<size_t>(maxFrameCount + 256) * static_cast<size_t>(m_pcmChannels), 0.0f);
        std::vector<std::vector<float>> trackMono(numTracks, std::vector<float>(maxFrameCount + 256, 0.0f));
        std::vector<float> posX(numTracks, 0.0f), posY(numTracks, 0.0f), posZ(numTracks, 0.0f);
        HANDLE events[2] = { host.hStopEvent, hBufEvent };
        const float sampleRate = static_cast<float>(m_sampleRate);

        while (!host.pStopFlag->load(std::memory_order_acquire)) {
            DWORD waitRes = WaitForMultipleObjects(2, events, FALSE, INFINITE);
            if (waitRes == WAIT_OBJECT_0 || host.pStopFlag->load(std::memory_order_acquire)) break;
            if (waitRes != WAIT_OBJECT_0 + 1) break;

            // Atender seek directo sin pasar por g_ringBuffer
            if (host.pFlushRingOnSeek->exchange(false, std::memory_order_acq_rel)) {
                int64_t sk = host.pPendingSeekFrame->exchange(-1, std::memory_order_acq_rel);
                if (sk >= 0) {
                    uint64_t clamped = (m_totalSamples > 0) ? std::min<uint64_t>(static_cast<uint64_t>(sk), m_totalSamples - 1) : 0;
                    m_readSampleCursor.store(clamped, std::memory_order_release);
                    host.pCurrentFrame->store(clamped, std::memory_order_release);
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
                if (rawInterleaved.size() < static_cast<size_t>(frameCount) * static_cast<size_t>(m_pcmChannels)) {
                    rawInterleaved.resize(static_cast<size_t>(frameCount) * static_cast<size_t>(m_pcmChannels), 0.0f);
                }
                for (size_t t = 0; t < numTracks; ++t) {
                    if (trackMono[t].size() < frameCount) trackMono[t].resize(frameCount, 0.0f);
                    std::fill(trackMono[t].begin(), trackMono[t].begin() + frameCount, 0.0f);
                }

                uint32_t framesRead = 0;
                uint64_t blockStartSample = m_readSampleCursor.load(std::memory_order_acquire);
                bool playingNow = false;

                {
                    struct CallbackScope {
                        std::atomic<bool>* flag;
                        CallbackScope(std::atomic<bool>* f) : flag(f) { flag->store(true, std::memory_order_seq_cst); }
                        ~CallbackScope() { flag->store(false, std::memory_order_release); }
                    } cbScope(host.pInCallback);

                    playingNow = host.pIsPlaying->load(std::memory_order_acquire);
                    if (host.pFileLoaded->load(std::memory_order_acquire) && playingNow) {
                        if (blockStartSample < m_totalSamples) {
                            uint32_t req = static_cast<uint32_t>(std::min<uint64_t>(frameCount, m_totalSamples - blockStartSample));
                            framesRead = ReadPcmInterleavedFloat(blockStartSample, req, rawInterleaved.data());
                            if (framesRead > 0) {
                                uint64_t nextPos = blockStartSample + framesRead;
                                m_readSampleCursor.store(nextPos, std::memory_order_release);
                                host.pCurrentFrame->store(nextPos, std::memory_order_release);
                            }
                        }
                        if (framesRead == 0 && blockStartSample >= m_totalSamples) {
                            if (host.hasMultiplePlaylistTracks()) {
                                host.pTrackFinishedTrigger->store(true, std::memory_order_release);
                            } else {
                                m_readSampleCursor.store(0, std::memory_order_release);
                                host.pCurrentFrame->store(0, std::memory_order_release);
                            }
                        }
                    }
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

                float masterVol = host.pMasterGain->load(std::memory_order_relaxed);
                bool  useLfeLp  = host.pLfeFilterEnabled->load(std::memory_order_relaxed);
                float lfeHz     = host.pLfeCutoffHz->load(std::memory_order_relaxed);
                int   layoutMode = host.pSpeakerLayoutMode->load(std::memory_order_relaxed);
                int   activeProf = host.getActiveProfile();

                bool anySolo = false, muteSt[12], soloSt[12];
                for (int c = 0; c < 12; ++c) {
                    muteSt[c] = host.pChannelMute[c].load(std::memory_order_relaxed);
                    soloSt[c] = host.pChannelSolo[c].load(std::memory_order_relaxed);
                    if (soloSt[c]) anySolo = true;
                }

                float blockPeakRaw[12] = { 0.0f };
                float blockPeakOutL = 0.0f, blockPeakOutR = 0.0f;
                uint64_t midSample = blockStartSample + (framesRead / 2);

                constexpr float kPi = 3.14159265358979323846f;
                float yawRad = curYaw * (kPi / 180.0f);
                float cosY = std::cos(yawRad), sinY = std::sin(yawRad);

                std::fill(posX.begin(), posX.end(), 0.0f);
                std::fill(posY.begin(), posY.end(), 0.0f);
                std::fill(posZ.begin(), posZ.end(), 0.0f);

                for (size_t t = 0; t < numTracks; ++t) {
                    const AdmTrackDesc& tr = m_tracks[t];
                    if (tr.pcmChannelIndex < 0 || tr.pcmChannelIndex >= m_pcmChannels) continue;

                    float objWeights[12] = { 0.0f };
                    float gainMul = 1.0f;
                    bool audible = true;

                    if (!tr.isDynamicObject) {
                        int bus = tr.bedLogicalBus;
                        if (bus == 12 || bus == 13) {
                            int busF = (bus == 12) ? 8 : 9;
                            int busB = (bus == 12) ? 10 : 11;
                            constexpr float kM3 = 0.70710678f;
                            objWeights[busF] = kM3;
                            objWeights[busB] = kM3;
                            bool activeF = !muteSt[busF] && (!anySolo || soloSt[busF]);
                            bool activeB = !muteSt[busB] && (!anySolo || soloSt[busB]);
                            if (!activeF && !activeB) audible = false;
                            else if (!activeF || !activeB) gainMul *= kM3;
                            float rx0 = (bus == 12) ? -1.41421356f : 1.41421356f;
                            float ry0 =  1.41421356f;
                            float rz0 =  0.0f;
                            posX[t] =  rx0 * cosY + rz0 * sinY;
                            posY[t] =  ry0;
                            posZ[t] = -rx0 * sinY + rz0 * cosY;
                        } else if (bus >= 0 && bus < 12) {
                            objWeights[bus] = 1.0f;
                            if (muteSt[bus] || (anySolo && !soloSt[bus])) audible = false;
                            if (bus != 3) {
                                ComputeSpatialSpeakerPos3D(bus, layoutMode, activeProf, curYaw,
                                                           host.getSpeakerAngle, posX[t], posY[t], posZ[t]);
                            }
                        } else {
                            audible = false;
                        }
                    } else {
                        float ax = 0.0f, ay = 1.0f, az = 0.0f, asz = 0.0f;
                        EvaluateTrackAtSample(tr, midSample, ax, ay, az, asz, gainMul);
                        ComputeObjectBusWeights(ax, ay, az, objWeights);

                        // Evaluar Mute/Solo espacial sobre los buses de la zona donde se ubica el objeto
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

                        // Coordenadas diestras (+X der, +Y arriba, -Z frente) con radio maximo uniforme 2.0 m
                        float rx0 =  ax;
                        float ry0 =  az;
                        float rz0 = -ay;
                        float rLen = std::sqrt(rx0 * rx0 + ry0 * ry0 + rz0 * rz0);
                        float scale = (rLen > 1.0f) ? (2.0f / rLen) : 2.0f;
                        rx0 *= scale; ry0 *= scale; rz0 *= scale;

                        // Rotacion de cabeza alrededor de +Y
                        posX[t] =  rx0 * cosY + rz0 * sinY;
                        posY[t] =  ry0;
                        posZ[t] = -rx0 * sinY + rz0 * cosY;
                    }

                    if (framesRead > 0) {
                        float trPeak = 0.0f;
                        for (uint32_t f = 0; f < framesRead; ++f) {
                            float smp = rawInterleaved[f * static_cast<size_t>(m_pcmChannels) + tr.pcmChannelIndex];
                            if (!tr.isDynamicObject && tr.bedLogicalBus == 3 && useLfeLp) {
                                smp = host.processLfeFilter(smp, lfeHz, sampleRate);
                            }
                            float aSmp = std::fabs(smp);
                            if (aSmp > trPeak) trPeak = aSmp;

                            if (audible) {
                                float outSmp = SoftLimitTransparent(smp * gainMul * masterVol * 0.85f);
                                trackMono[t][f] = outSmp;
                            }
                        }
                        if (t < 128) {
                            float prevAct = m_trackActivity[t].load(std::memory_order_relaxed);
                            float nextAct = (trPeak > prevAct) ? trPeak : (prevAct * 0.88f);
                            m_trackActivity[t].store(nextAct, std::memory_order_relaxed);
                        }

                        // Actualizar medidores de los 12 buses y estimacion OUT L/R
                        for (int b = 0; b < 12; ++b) {
                            if (objWeights[b] > 0.01f) {
                                float contrib = trPeak * objWeights[b];
                                if (contrib > blockPeakRaw[b]) blockPeakRaw[b] = contrib;
                            }
                        }
                        if (audible && trPeak > 0.0f) {
                            float scaledPk = std::min<float>(1.0f, trPeak * gainMul * masterVol * 0.85f);
                            float panR = std::clamp((posX[t] / 2.0f + 1.0f) * 0.5f, 0.0f, 1.0f);
                            float panL = 1.0f - panR;
                            blockPeakOutL = std::min<float>(1.0f, std::max<float>(blockPeakOutL, scaledPk * (0.4f + 0.6f * panL)));
                            blockPeakOutR = std::min<float>(1.0f, std::max<float>(blockPeakOutR, scaledPk * (0.4f + 0.6f * panR)));
                        }
                    }
                }

                if (framesRead > 0) {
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

                // Entregar cada pista ADM a su ISpatialAudioObject nativo
                for (size_t t = 0; t < numTracks; ++t) {
                    bool isLfe = (!m_tracks[t].isDynamicObject && m_tracks[t].bedLogicalBus == 3);
                    BOOL isAct = FALSE;
                    if (objs[t] && (FAILED(objs[t]->IsActive(&isAct)) || !isAct)) {
                        objs[t]->Release();
                        objs[t] = nullptr;
                    }
                    if (!objs[t]) {
                        AudioObjectType reqType = isLfe ? AudioObjectType_LowFrequency : AudioObjectType_Dynamic;
                        if (reqType == AudioObjectType_Dynamic && availDyn == 0) continue;
                        if (SUCCEEDED(pStream->ActivateSpatialAudioObject(reqType, &objs[t])) &&
                            reqType == AudioObjectType_Dynamic && availDyn > 0) {
                            availDyn--;
                        }
                    }
                    if (!objs[t]) continue;

                    BYTE* pBuf = nullptr;
                    UINT32 bufBytes = 0;
                    if (SUCCEEDED(objs[t]->GetBuffer(&pBuf, &bufBytes)) && pBuf && bufBytes > 0) {
                        UINT32 dstFrames = bufBytes / sizeof(float);
                        UINT32 copyFrames = std::min(frameCount, dstFrames);
                        std::memcpy(pBuf, trackMono[t].data(), copyFrames * sizeof(float));
                        if (copyFrames < dstFrames) {
                            std::memset(pBuf + copyFrames * sizeof(float), 0, (dstFrames - copyFrames) * sizeof(float));
                        }
                    }

                    if (!isLfe) {
                        objs[t]->SetPosition(posX[t], posY[t], posZ[t]);
                    }
                    objs[t]->SetVolume(1.0f);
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
    static std::string TrimStr(const std::string& s) {
        size_t a = s.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) return "";
        size_t b = s.find_last_not_of(" \t\r\n");
        return s.substr(a, b - a + 1);
    }

    static std::string ExtractAttr(const std::string& tagHeader, const char* attrName) {
        std::string key = std::string(attrName) + "=";
        size_t p = tagHeader.find(key);
        if (p == std::string::npos) return "";
        p += key.size();
        if (p >= tagHeader.size()) return "";
        char quote = tagHeader[p];
        if (quote != '"' && quote != '\'') return "";
        p++;
        size_t end = tagHeader.find(quote, p);
        if (end == std::string::npos) return "";
        return tagHeader.substr(p, end - p);
    }

    static std::string ExtractSubTagText(const std::string& body, const char* tagName, size_t searchFrom = 0) {
        std::string openPrefix = std::string("<") + tagName;
        size_t p = body.find(openPrefix, searchFrom);
        while (p != std::string::npos) {
            size_t after = p + openPrefix.size();
            if (after < body.size() && (body[after] == '>' || body[after] == ' ' || body[after] == '\t')) {
                size_t gt = body.find('>', after);
                if (gt == std::string::npos) return "";
                if (gt > 0 && body[gt - 1] == '/') return "";
                std::string closeTag = std::string("</") + tagName + ">";
                size_t cl = body.find(closeTag, gt + 1);
                if (cl == std::string::npos) return "";
                return TrimStr(body.substr(gt + 1, cl - (gt + 1)));
            }
            p = body.find(openPrefix, after);
        }
        return "";
    }

    // Soporta "HH:MM:SS.fffff", "HH:MM:SS.numSden" (Cubase) e ISO 8601 "PT...S" (OpenJOC)
    static uint64_t ParseAdmTimeToSamples(const std::string& tc, uint32_t sampleRate) {
        if (tc.empty()) return 0;

        // 1. Formato ISO 8601: "PT0S", "PT0.032000000000S", "PT1M2.5S", "PT1H2M3.5S"
        if (tc.size() >= 3 && (tc[0] == 'P' || tc[0] == 'p') && (tc[1] == 'T' || tc[1] == 't')) {
            double totalSec = 0.0;
            size_t pos = 2;
            while (pos < tc.size()) {
                char* endPtr = nullptr;
                double val = std::strtod(tc.c_str() + pos, &endPtr);
                if (endPtr == tc.c_str() + pos || !endPtr || *endPtr == '\0') break;
                char unit = *endPtr;
                if (unit == 'H' || unit == 'h')      totalSec += val * 3600.0;
                else if (unit == 'M' || unit == 'm') totalSec += val * 60.0;
                else if (unit == 'S' || unit == 's') totalSec += val;
                pos = static_cast<size_t>((endPtr - tc.c_str()) + 1);
            }
            if (totalSec <= 0.0) return 0;
            return static_cast<uint64_t>(std::llround(totalSec * static_cast<double>(sampleRate)));
        }

        // 2. Formato clasico "HH:MM:SS.fffff" o fraccional BS.2076-2 "HH:MM:SS.numSden"
        int hh = 0, mm = 0, ss = 0;
        if (std::sscanf(tc.c_str(), "%d:%d:%d", &hh, &mm, &ss) < 3) {
            // Respaldo: entero puro en muestras (ej. interpolationLength="250" en OpenJOC)
            char* endPtr = nullptr;
            unsigned long long rawSmp = std::strtoull(tc.c_str(), &endPtr, 10);
            if (endPtr && endPtr != tc.c_str() && *endPtr == '\0') {
                return static_cast<uint64_t>(rawSmp);
            }
            return 0;
        }

        uint64_t baseSamples = (static_cast<uint64_t>(std::max(0, hh)) * 3600ULL +
                                static_cast<uint64_t>(std::max(0, mm)) * 60ULL +
                                static_cast<uint64_t>(std::max(0, ss))) * static_cast<uint64_t>(sampleRate);

        size_t dot = tc.find('.');
        if (dot == std::string::npos) return baseSamples;
        std::string fracPart = tc.substr(dot + 1);
        size_t sPos = fracPart.find('S');
        if (sPos != std::string::npos) {
            uint64_t num = std::strtoull(fracPart.substr(0, sPos).c_str(), nullptr, 10);
            uint64_t den = std::strtoull(fracPart.substr(sPos + 1).c_str(), nullptr, 10);
            if (den > 0) {
                double extra = (static_cast<double>(num) * static_cast<double>(sampleRate)) / static_cast<double>(den);
                return baseSamples + static_cast<uint64_t>(std::llround(extra));
            }
            return baseSamples;
        }
        double fracSec = std::strtod(("0." + fracPart).c_str(), nullptr);
        return baseSamples + static_cast<uint64_t>(std::llround(fracSec * static_cast<double>(sampleRate)));
    }

    static int MapAdmSpeakerLabelToBus(const std::string& lbl) {
        if (lbl == "RC_L"   || lbl == "M+030" || lbl == "L"   || lbl == "FL")  return 0;
        if (lbl == "RC_R"   || lbl == "M-030" || lbl == "R"   || lbl == "FR")  return 1;
        if (lbl == "RC_C"   || lbl == "M+000" || lbl == "C"   || lbl == "FC")  return 2;
        if (lbl == "RC_LFE" || lbl == "LFE"   || lbl == "LFE1")                return 3;
        if (lbl == "RC_Lss" || lbl == "M+090" || lbl == "M+110" || lbl == "Ls" || lbl == "SL") return 4;
        if (lbl == "RC_Rss" || lbl == "M-090" || lbl == "M-110" || lbl == "Rs" || lbl == "SR") return 5;
        if (lbl == "RC_Lrs" || lbl == "M+135" || lbl == "M+150" || lbl == "Lb" || lbl == "BL") return 6;
        if (lbl == "RC_Rrs" || lbl == "M-135" || lbl == "M-150" || lbl == "Rb" || lbl == "BR") return 7;
        if (lbl == "RC_Ltf" || lbl == "U+030" || lbl == "U+045" || lbl == "Ltf" || lbl == "TFL") return 8;
        if (lbl == "RC_Rtf" || lbl == "U-030" || lbl == "U-045" || lbl == "Rtf" || lbl == "TFR") return 9;
        if (lbl == "RC_Ltr" || lbl == "U+135" || lbl == "U+110" || lbl == "Ltr" || lbl == "TBL") return 10;
        if (lbl == "RC_Rtr" || lbl == "U-135" || lbl == "U-110" || lbl == "Rtr" || lbl == "TBR") return 11;
        if (lbl == "RC_Ltm" || lbl == "RC_Lts" || lbl == "RC_Lt" || lbl == "U+090" ||
            lbl == "Ltm"    || lbl == "Lts"    || lbl == "TSL"   || lbl == "TopSideLeft" ||
            lbl == "LeftTopMiddle") return 12;
        if (lbl == "RC_Rtm" || lbl == "RC_Rts" || lbl == "RC_Rt" || lbl == "U-090" ||
            lbl == "Rtm"    || lbl == "Rts"    || lbl == "TSR"   || lbl == "TopSideRight" ||
            lbl == "RightTopMiddle") return 13;
        return -1;
    }

    static int InferBedBusFromPosition(float x, float y, float z) {
        if (z > 0.35f) {
            if (std::fabs(y) < 0.25f) return (x <= 0.0f) ? 12 : 13;
            if (y > 0.0f) return (x <= 0.0f) ? 8 : 9;
            return (x <= 0.0f) ? 10 : 11;
        }
        if (y > 0.4f) {
            if (std::fabs(x) < 0.25f) return 2;
            return (x < 0.0f) ? 0 : 1;
        }
        if (y < -0.55f) return (x < 0.0f) ? 6 : 7;
        return (x < 0.0f) ? 4 : 5;
    }

    static bool ParseChnaAndAxml(const std::vector<uint8_t>& chna, const std::string& axml,
                                 uint16_t pcmCh, uint32_t sr,
                                 std::vector<AdmTrackDesc>& outTracks, int& outBedCnt, int& outDynCnt) {
        if (chna.size() < 4) return false;
        uint16_t numUids = 0;
        std::memcpy(&numUids, chna.data() + 2, 2);

        // 1. Leer tabla chna: pista PCM 1-based -> trackFormatRef ("AT_...")
        std::unordered_map<int, std::string> pcmIdxToTrackRef;
        size_t off = 4;
        for (uint16_t i = 0; i < numUids && off + 40 <= chna.size(); ++i, off += 40) {
            uint16_t trackIdx1 = 0;
            std::memcpy(&trackIdx1, chna.data() + off, 2);
            if (trackIdx1 == 0 || trackIdx1 > pcmCh) continue;
            char trBuf[15] = {};
            std::memcpy(trBuf, chna.data() + off + 14, 14);
            std::string trRef = TrimStr(std::string(trBuf));
            if (!trRef.empty() && pcmIdxToTrackRef.find(trackIdx1 - 1) == pcmIdxToTrackRef.end()) {
                pcmIdxToTrackRef[trackIdx1 - 1] = trRef;
            }
        }
        if (pcmIdxToTrackRef.empty()) return false;

        // 2. Mapear audioTrackFormat -> audioStreamFormat -> audioChannelFormat
        std::unordered_map<std::string, std::string> atToAs;
        std::unordered_map<std::string, std::string> asToAc;

        for (size_t p = 0; (p = axml.find("<audioTrackFormat", p)) != std::string::npos; ) {
            size_t gt = axml.find('>', p);
            size_t cl = axml.find("</audioTrackFormat>", p);
            if (gt == std::string::npos || cl == std::string::npos) break;
            std::string hdr = axml.substr(p, gt - p + 1);
            std::string body = axml.substr(gt + 1, cl - (gt + 1));
            std::string atId = ExtractAttr(hdr, "audioTrackFormatID");
            std::string asRef = ExtractSubTagText(body, "audioStreamFormatIDRef");
            if (!atId.empty() && !asRef.empty()) atToAs[atId] = asRef;
            p = cl + 19;
        }

        for (size_t p = 0; (p = axml.find("<audioStreamFormat", p)) != std::string::npos; ) {
            size_t gt = axml.find('>', p);
            size_t cl = axml.find("</audioStreamFormat>", p);
            if (gt == std::string::npos || cl == std::string::npos) break;
            std::string hdr = axml.substr(p, gt - p + 1);
            std::string body = axml.substr(gt + 1, cl - (gt + 1));
            std::string asId = ExtractAttr(hdr, "audioStreamFormatID");
            std::string acRef = ExtractSubTagText(body, "audioChannelFormatIDRef");
            if (!asId.empty() && !acRef.empty()) asToAc[asId] = acRef;
            p = cl + 20;
        }

        // 3. Parsear cada audioChannelFormat y sus audioBlockFormat
        struct ParsedChFmt {
            bool isObjects = false;
            int  bedBus = -1;
            std::string name;
            std::vector<AdmBlockKey> blocks;
        };
        std::unordered_map<std::string, ParsedChFmt> acMap;

        for (size_t p = 0; (p = axml.find("<audioChannelFormat", p)) != std::string::npos; ) {
            if (p + 19 < axml.size() && axml[p + 19] != ' ' && axml[p + 19] != '>') {
                p += 19;
                continue; // Ignorar <audioChannelFormatIDRef>
            }
            size_t gt = axml.find('>', p);
            size_t cl = axml.find("</audioChannelFormat>", p);
            if (gt == std::string::npos || cl == std::string::npos) break;

            std::string hdr = axml.substr(p, gt - p + 1);
            std::string body = axml.substr(gt + 1, cl - (gt + 1));
            std::string acId = ExtractAttr(hdr, "audioChannelFormatID");
            std::string typeLabel = ExtractAttr(hdr, "typeLabel");
            std::string typeDef = ExtractAttr(hdr, "typeDefinition");

            ParsedChFmt cf{};
            cf.name = ExtractAttr(hdr, "audioChannelFormatName");
            cf.isObjects = (typeLabel == "0003" || typeDef == "Objects");

            for (size_t bp = 0; (bp = body.find("<audioBlockFormat", bp)) != std::string::npos; ) {
                size_t bgt = body.find('>', bp);
                size_t bcl = body.find("</audioBlockFormat>", bp);
                if (bgt == std::string::npos || bcl == std::string::npos) break;

                std::string bhdr = body.substr(bp, bgt - bp + 1);
                std::string bbody = body.substr(bgt + 1, bcl - (bgt + 1));

                AdmBlockKey blk{};
                blk.rtimeSamples    = ParseAdmTimeToSamples(ExtractAttr(bhdr, "rtime"), sr);
                blk.durationSamples = ParseAdmTimeToSamples(ExtractAttr(bhdr, "duration"), sr);

                std::string spkLbl = ExtractSubTagText(bbody, "speakerLabel");
                if (!spkLbl.empty() && cf.bedBus < 0) {
                    cf.bedBus = MapAdmSpeakerLabelToBus(spkLbl);
                }

                std::string cartStr = ExtractSubTagText(bbody, "cartesian");
                bool isPolar = (cartStr == "0");
                bool hasPolarCoord = false;
                float pAz = 0.0f, pEl = 0.0f, pDist = 1.0f;

                for (size_t pp = 0; (pp = bbody.find("<position", pp)) != std::string::npos; ) {
                    size_t pgt = bbody.find('>', pp);
                    size_t pcl = bbody.find("</position>", pp);
                    if (pgt == std::string::npos || pcl == std::string::npos) break;
                    std::string phdr = bbody.substr(pp, pgt - pp + 1);
                    std::string coord = ExtractAttr(phdr, "coordinate");
                    float val = std::strtof(TrimStr(bbody.substr(pgt + 1, pcl - (pgt + 1))).c_str(), nullptr);

                    if (coord == "X") blk.x = std::clamp(val, -1.0f, 1.0f);
                    else if (coord == "Y") blk.y = std::clamp(val, -1.0f, 1.0f);
                    else if (coord == "Z") blk.z = std::clamp(val, -1.0f, 1.0f);
                    else if (coord == "azimuth")   { pAz = val; hasPolarCoord = true; }
                    else if (coord == "elevation") { pEl = val; hasPolarCoord = true; }
                    else if (coord == "distance")  { pDist = val; hasPolarCoord = true; }
                    pp = pcl + 11;
                }

                if (isPolar || hasPolarCoord) {
                    constexpr float kDeg = 3.14159265358979323846f / 180.0f;
                    float azR = pAz * kDeg;
                    float elR = pEl * kDeg;
                    blk.x = std::clamp(-pDist * std::cos(elR) * std::sin(azR), -1.0f, 1.0f);
                    blk.y = std::clamp( pDist * std::cos(elR) * std::cos(azR), -1.0f, 1.0f);
                    blk.z = std::clamp( pDist * std::sin(elR), -1.0f, 1.0f);
                }

                // Tamano de objeto: <width>, <depth>, <height> (Dolby Atmos Master ADM Profile)
                float szSum = 0.0f;
                int szCnt = 0;
                for (const char* szTag : { "width", "depth", "height" }) {
                    std::string sv = ExtractSubTagText(bbody, szTag);
                    if (!sv.empty()) {
                        szSum += std::clamp(std::strtof(sv.c_str(), nullptr), 0.0f, 1.0f);
                        szCnt++;
                    }
                }
                if (szCnt > 0) blk.size = szSum / static_cast<float>(szCnt);

                // Ganancia opcional <gain>
                size_t gp = bbody.find("<gain");
                if (gp != std::string::npos) {
                    size_t ggt = bbody.find('>', gp);
                    size_t gcl = bbody.find("</gain>", gp);
                    if (ggt != std::string::npos && gcl != std::string::npos) {
                        std::string ghdr = bbody.substr(gp, ggt - gp + 1);
                        float gv = std::strtof(TrimStr(bbody.substr(ggt + 1, gcl - (ggt + 1))).c_str(), nullptr);
                        if (ExtractAttr(ghdr, "gainUnit") == "dB") {
                            blk.gain = std::pow(10.0f, gv / 20.0f);
                        } else {
                            blk.gain = std::clamp(gv, 0.0f, 4.0f);
                        }
                    }
                }

                // jumpPosition e interpolationLength
                size_t jp = bbody.find("<jumpPosition");
                if (jp != std::string::npos) {
                    size_t jgt = bbody.find('>', jp);
                    size_t jcl = bbody.find("</jumpPosition>", jp);
                    if (jgt != std::string::npos && jcl != std::string::npos) {
                        std::string jhdr = bbody.substr(jp, jgt - jp + 1);
                        std::string jval = TrimStr(bbody.substr(jgt + 1, jcl - (jgt + 1)));
                        if (jval == "1" || jval == "true") {
                            blk.jumpPosition = true;
                            std::string iLen = ExtractAttr(jhdr, "interpolationLength");
                            if (!iLen.empty()) blk.interpSamples = ParseAdmTimeToSamples(iLen, sr);
                        }
                    }
                }

                cf.blocks.push_back(blk);
                bp = bcl + 19;
            }

            if (!cf.isObjects && cf.bedBus < 0) {
                if (cf.name.find("LFE") != std::string::npos) cf.bedBus = 3;
                else if (!cf.blocks.empty()) cf.bedBus = InferBedBusFromPosition(cf.blocks[0].x, cf.blocks[0].y, cf.blocks[0].z);
            } else if (!cf.isObjects && (cf.bedBus == 8 || cf.bedBus == 9) &&
                       !cf.blocks.empty() && cf.blocks[0].z > 0.35f &&
                       std::fabs(cf.blocks[0].y) < 0.20f) {
                cf.bedBus = (cf.bedBus == 8) ? 12 : 13;
            }

            if (!acId.empty()) acMap[acId] = std::move(cf);
            p = cl + 21;
        }

        // 4. Ensamblar pistas ordenadas por indice PCM
        outTracks.clear();
        outBedCnt = 0;
        outDynCnt = 0;

        for (int ch = 0; ch < static_cast<int>(pcmCh); ++ch) {
            auto itTr = pcmIdxToTrackRef.find(ch);
            if (itTr == pcmIdxToTrackRef.end()) continue;

            std::string acId;
            auto itAs = atToAs.find(itTr->second);
            if (itAs != atToAs.end()) {
                auto itAc = asToAc.find(itAs->second);
                if (itAc != asToAc.end()) acId = itAc->second;
            }
            // Respaldo estandar BS.2076: "AT_xxxxxxxx_01" -> "AC_xxxxxxxx"
            if (acId.empty() && itTr->second.size() >= 11 && itTr->second.compare(0, 3, "AT_") == 0) {
                acId = "AC_" + itTr->second.substr(3, 8);
            }

            auto itCf = acMap.find(acId);
            if (itCf == acMap.end()) continue;

            AdmTrackDesc td{};
            td.pcmChannelIndex = ch;
            td.channelFormatId = acId;
            td.name = itCf->second.name;
            td.isDynamicObject = itCf->second.isObjects;
            td.bedLogicalBus = itCf->second.bedBus;
            td.blocks = itCf->second.blocks;

            if (td.isDynamicObject) {
                outDynCnt++;
                td.displayObjectId = outDynCnt;
            } else {
                outBedCnt++;
            }
            outTracks.push_back(std::move(td));
        }

        return !outTracks.empty();
    }

    static void EvaluateTrackAtSample(const AdmTrackDesc& tr, uint64_t samplePos,
                                      float& outX, float& outY, float& outZ, float& outSize, float& outGain) {
        if (tr.blocks.empty()) {
            outX = 0.0f; outY = 1.0f; outZ = 0.0f; outSize = 0.0f; outGain = 1.0f;
            return;
        }

        auto it = std::upper_bound(tr.blocks.begin(), tr.blocks.end(), samplePos,
            [](uint64_t s, const AdmBlockKey& b) { return s < b.rtimeSamples; });

        size_t idx = (it == tr.blocks.begin()) ? 0 : static_cast<size_t>((it - tr.blocks.begin()) - 1);
        const AdmBlockKey& cur = tr.blocks[idx];

        if (idx == 0) {
            outX = cur.x; outY = cur.y; outZ = cur.z; outSize = cur.size; outGain = cur.gain;
            return;
        }

        const AdmBlockKey& prev = tr.blocks[idx - 1];
        uint64_t rampLen = cur.jumpPosition ? cur.interpSamples : cur.durationSamples;

        if (rampLen == 0 || samplePos >= cur.rtimeSamples + rampLen) {
            outX = cur.x; outY = cur.y; outZ = cur.z; outSize = cur.size; outGain = cur.gain;
            return;
        }

        float alpha = std::clamp(
            static_cast<float>(samplePos - cur.rtimeSamples) / static_cast<float>(rampLen),
            0.0f, 1.0f);
        outX    = prev.x    + (cur.x    - prev.x)    * alpha;
        outY    = prev.y    + (cur.y    - prev.y)    * alpha;
        outZ    = prev.z    + (cur.z    - prev.z)    * alpha;
        outSize = prev.size + (cur.size - prev.size) * alpha;
        outGain = prev.gain + (cur.gain - prev.gain) * alpha;
    }

    // Proyeccion bilineal rapida de un objeto ADM (ax, ay, az) sobre los 11 altavoces 7.1.4 (para medidores y respaldo binaural)
    static void ComputeObjectBusWeights(float ax, float ay, float az, float outW[12]) {
        std::fill(outW, outW + 12, 0.0f);
        float zClamped = std::clamp(az, 0.0f, 1.0f);
        float topW   = std::sin(zClamped * (3.14159265f * 0.5f));
        float floorW = std::cos(zClamped * (3.14159265f * 0.5f));

        // Eje izquierda/derecha [-1..+1] -> [0..1]
        float uX = std::clamp((ax + 1.0f) * 0.5f, 0.0f, 1.0f);
        float wR = std::sin(uX * (3.14159265f * 0.5f));
        float wL = std::cos(uX * (3.14159265f * 0.5f));

        // Techo (TopL=8, TopR=9, Ltb=10, Rtb=11)
        float uTopY = std::clamp((ay + 1.0f) * 0.5f, 0.0f, 1.0f);
        float wTopF = std::sin(uTopY * (3.14159265f * 0.5f));
        float wTopB = std::cos(uTopY * (3.14159265f * 0.5f));
        outW[8]  = topW * wL * wTopF;
        outW[9]  = topW * wR * wTopF;
        outW[10] = topW * wL * wTopB;
        outW[11] = topW * wR * wTopB;

        // Piso (Frente: L=0, R=1, C=2; Lateral: Ls=4, Rs=5; Trasero: Lb=6, Rb=7)
        if (ay >= 0.0f) {
            float tF = std::clamp(ay, 0.0f, 1.0f);
            float wFront = std::sin(tF * (3.14159265f * 0.5f));
            float wSide  = std::cos(tF * (3.14159265f * 0.5f));

            // Reparto frontal L / C / R
            float wC = std::max<float>(0.0f, 1.0f - std::fabs(ax));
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

    uint32_t ReadPcmInterleavedFloat(uint64_t startSample, uint32_t framesToRead, float* outFloat) {
        std::lock_guard<std::mutex> lk(m_ioMtx);
        if (m_hFile == INVALID_HANDLE_VALUE || m_pcmChannels <= 0 || framesToRead == 0) return 0;

        size_t bytesPerSample = static_cast<size_t>(m_bitsPerSample / 8);
        size_t frameBytes = static_cast<size_t>(m_pcmChannels) * bytesPerSample;
        size_t bytesWanted = static_cast<size_t>(framesToRead) * frameBytes;

        if (m_rawReadBuf.size() < bytesWanted) m_rawReadBuf.resize(bytesWanted);

        LARGE_INTEGER li{};
        li.QuadPart = static_cast<LONGLONG>(m_dataOffset + startSample * frameBytes);
        if (!SetFilePointerEx(m_hFile, li, nullptr, FILE_BEGIN)) return 0;

        DWORD gotBytes = 0;
        if (!ReadFile(m_hFile, m_rawReadBuf.data(), static_cast<DWORD>(bytesWanted), &gotBytes, nullptr) || gotBytes < frameBytes) {
            return 0;
        }

        uint32_t gotFrames = static_cast<uint32_t>(gotBytes / frameBytes);
        size_t totalVals = static_cast<size_t>(gotFrames) * static_cast<size_t>(m_pcmChannels);
        const uint8_t* src = m_rawReadBuf.data();

        if (m_isFloat && m_bitsPerSample == 32) {
            std::memcpy(outFloat, src, totalVals * sizeof(float));
        } else if (m_bitsPerSample == 24) {
            constexpr float kInv24 = 1.0f / 8388608.0f;
            for (size_t i = 0; i < totalVals; ++i) {
                const uint8_t* p = src + i * 3ULL;
                int32_t v = (static_cast<int32_t>(p[0]) << 8) |
                            (static_cast<int32_t>(p[1]) << 16) |
                            (static_cast<int32_t>(p[2]) << 24);
                outFloat[i] = static_cast<float>(v >> 8) * kInv24;
            }
        } else if (m_bitsPerSample == 16) {
            constexpr float kInv16 = 1.0f / 32768.0f;
            for (size_t i = 0; i < totalVals; ++i) {
                int16_t v = 0;
                std::memcpy(&v, src + i * 2ULL, 2);
                outFloat[i] = static_cast<float>(v) * kInv16;
            }
        } else if (!m_isFloat && m_bitsPerSample == 32) {
            constexpr double kInv32 = 1.0 / 2147483648.0;
            for (size_t i = 0; i < totalVals; ++i) {
                int32_t v = 0;
                std::memcpy(&v, src + i * 4ULL, 4);
                outFloat[i] = static_cast<float>(static_cast<double>(v) * kInv32);
            }
        }
        return gotFrames;
    }

    mutable std::mutex m_ioMtx;
    HANDLE m_hFile = INVALID_HANDLE_VALUE;
    std::atomic<bool> m_active{ false };
    std::atomic<uint64_t> m_readSampleCursor{ 0 };
    std::atomic<float> m_trackActivity[128]{};

    uint32_t m_sampleRate = 48000;
    int      m_pcmChannels = 0;
    int      m_bitsPerSample = 24;
    bool     m_isFloat = false;
    uint64_t m_dataOffset = 0;
    uint64_t m_dataSize = 0;
    uint64_t m_totalSamples = 0;
    int      m_bedCount = 0;
    int      m_dynamicObjCount = 0;
    std::wstring m_statusReport;

    std::vector<AdmTrackDesc> m_tracks;
    std::vector<uint8_t>      m_rawReadBuf;
};