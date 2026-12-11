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
#include <cstring>
#include <vector>

static const CLSID CLSID_MMDeviceEnumerator_Spatial = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const IID   IID_IMMDeviceEnumerator_Spatial  = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const IID   IID_ISpatialAudioClient_Local    = { 0xBBF8E066, 0xAAAA, 0x49BE, { 0x9A, 0x4D, 0xFD, 0x2A, 0x85, 0x8E, 0xA2, 0x7F } };
static const IID   IID_ISpatialAudioObjectRenderStream_Local = { 0xBAB5F473, 0xB423, 0x477B, { 0x85, 0xF5, 0xB5, 0xA3, 0x32, 0xA0, 0x41, 0x53 } };

static constexpr int SPATIAL_MAX_CH = 12;

static const AudioObjectType SPATIAL_STATIC_TYPES_714[SPATIAL_MAX_CH] = {
    AudioObjectType_FrontLeft,
    AudioObjectType_FrontRight,
    AudioObjectType_FrontCenter,
    AudioObjectType_LowFrequency,
    AudioObjectType_SideLeft,
    AudioObjectType_SideRight,
    AudioObjectType_BackLeft,
    AudioObjectType_BackRight,
    AudioObjectType_TopFrontLeft,
    AudioObjectType_TopFrontRight,
    AudioObjectType_TopBackLeft,
    AudioObjectType_TopBackRight
};

static const AudioObjectType SPATIAL_STATIC_MASK_714 = static_cast<AudioObjectType>(
    AudioObjectType_FrontLeft | AudioObjectType_FrontRight | AudioObjectType_FrontCenter | AudioObjectType_LowFrequency |
    AudioObjectType_SideLeft  | AudioObjectType_SideRight  | AudioObjectType_BackLeft    | AudioObjectType_BackRight    |
    AudioObjectType_TopFrontLeft | AudioObjectType_TopFrontRight | AudioObjectType_TopBackLeft | AudioObjectType_TopBackRight
);

enum SpatialRunResult {
    SPATIAL_RUN_UNAVAILABLE      = 0, // Sin soporte espacial o frecuencia incompatible -> degradar a IAudioClient
    SPATIAL_RUN_STOPPED_NORMALLY = 1, // Detenido limpiamente por parada solicitada o cambio de dispositivo
    SPATIAL_RUN_FAILED           = 2
};

struct SpatialAudioCaps {
    bool     available = false;
    bool     supportsDynamic11 = false;
    bool     supportsStatic714 = false;
    uint32_t maxDynamicObjects = 0;
    uint32_t nativeSampleRate  = 48000;
};

struct SpatialAudioHostBridge {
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
    std::atomic<bool>*     pFileLoaded = nullptr;
    std::atomic<bool>*     pIsPlaying = nullptr;
    std::atomic<uint64_t>* pCurrentFrame = nullptr;
    std::atomic<int64_t>*  pPendingSeekFrame = nullptr;
    std::atomic<bool>*     pFlushRingOnSeek = nullptr;
    std::atomic<bool>*     pTrackFinishedTrigger = nullptr;
    std::atomic<bool>*     pJocBuffering = nullptr;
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
    int    (*getNativeProfile)() = nullptr;
    float  (*getSpeakerAngle)(int ch, int layoutMode, int activeProfile) = nullptr;
    bool   (*hasMultiplePlaylistTracks)() = nullptr;
    float  (*processLfeFilter)(float sample, float cutoffHz, float sampleRate) = nullptr;
    size_t (*readRingFrames)(float* dst, size_t framesReq, bool& outEofEmpty, bool playingNow,
                             bool isBuffering714, uint32_t& outBusCh) = nullptr;
    size_t (*getRingAvailRead)() = nullptr;
};

// Sondea capacidades de ISpatialAudioClient en el dispositivo de salida predeterminado
inline SpatialAudioCaps ProbeWindowsSpatialAudioCaps() {
    SpatialAudioCaps caps{};
    HRESULT coHr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool shouldUninit = SUCCEEDED(coHr);

    IMMDeviceEnumerator* pEnum = nullptr;
    IMMDevice* pDev = nullptr;
    ISpatialAudioClient* pClient = nullptr;
    IAudioFormatEnumerator* pFmtEnum = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator_Spatial, NULL, CLSCTX_ALL,
                                  IID_IMMDeviceEnumerator_Spatial, reinterpret_cast<void**>(&pEnum));
    if (SUCCEEDED(hr)) hr = pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDev);
    if (SUCCEEDED(hr)) hr = pDev->Activate(IID_ISpatialAudioClient_Local, CLSCTX_INPROC_SERVER, NULL, reinterpret_cast<void**>(&pClient));

    if (SUCCEEDED(hr) && pClient) {
        UINT32 maxDyn = 0;
        AudioObjectType mask = AudioObjectType_None;
        pClient->GetMaxDynamicObjectCount(&maxDyn);
        pClient->GetNativeStaticObjectTypeMask(&mask);

        caps.maxDynamicObjects = maxDyn;
        caps.supportsDynamic11 = (maxDyn >= 11);
        caps.supportsStatic714 = ((mask & SPATIAL_STATIC_MASK_714) == SPATIAL_STATIC_MASK_714);

        if (SUCCEEDED(pClient->GetSupportedAudioObjectFormatEnumerator(&pFmtEnum)) && pFmtEnum) {
            UINT32 cnt = 0;
            pFmtEnum->GetCount(&cnt);
            for (UINT32 i = 0; i < cnt; ++i) {
                WAVEFORMATEX* cand = nullptr;
                if (SUCCEEDED(pFmtEnum->GetFormat(i, &cand)) && cand) {
                    bool isMonoFlt32 = (cand->nChannels == 1 && cand->wBitsPerSample == 32 &&
                                        (cand->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || cand->wFormatTag == WAVE_FORMAT_EXTENSIBLE));
                    if (isMonoFlt32 && cand->nSamplesPerSec == 48000) {
                        caps.nativeSampleRate = 48000;
                        break;
                    }
                    if (isMonoFlt32 && caps.nativeSampleRate == 0) {
                        caps.nativeSampleRate = cand->nSamplesPerSec;
                    }
                }
            }
        }
        if (caps.nativeSampleRate == 0) caps.nativeSampleRate = 48000;
        caps.available = (caps.supportsDynamic11 || caps.supportsStatic714);
    }

    if (pFmtEnum) pFmtEnum->Release();
    if (pClient)  pClient->Release();
    if (pDev)     pDev->Release();
    if (pEnum)    pEnum->Release();
    if (shouldUninit) CoUninitialize();
    return caps;
}

// Convierte angulos de Monitor 360 (Trapecio / Cuadrado) + giro de cabeza a coordenadas 3D diestras (+X der, +Y arriba, -Z frente)
// Radio uniforme R = 2.0 m para evitar desbalances de atenuacion por distancia entre frontales y techo
inline void ComputeSpatialSpeakerPos3D(int ch, int layoutMode, int activeProfile, float yawDeg,
                                       float (*getSpeakerAngle)(int, int, int),
                                       float& outX, float& outY, float& outZ) {
    if (ch == 3) {
        outX = 0.0f; outY = 0.0f; outZ = 0.0f;
        return;
    }
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kDeg2Rad = kPi / 180.0f;
    constexpr float kRadiusMeters = 2.0f;

    float azDeg = getSpeakerAngle(ch, layoutMode, activeProfile) - yawDeg;
    float elDeg = (ch >= 8 && ch <= 11) ? 45.0f : 0.0f;

    float az = azDeg * kDeg2Rad;
    float el = elDeg * kDeg2Rad;
    float cosEl = std::cos(el);

    outX =  kRadiusMeters * cosEl * std::sin(az);
    outY =  kRadiusMeters * std::sin(el);
    outZ = -kRadiusMeters * cosEl * std::cos(az);
}

inline float SoftLimitTransparent(float x) {
    constexpr float kKnee = 0.85f;
    constexpr float kHead = 1.0f - kKnee;
    float ax = std::fabs(x);
    if (ax <= kKnee) return x;
    float excess = (ax - kKnee) / kHead;
    float limited = kKnee + kHead * std::tanh(excess);
    return (x >= 0.0f) ? limited : -limited;
}

static constexpr int SPATIAL_PROF_AUTO = 0;
static constexpr int SPATIAL_PROF_51   = 1;
static constexpr int SPATIAL_PROF_512  = 2;
static constexpr int SPATIAL_PROF_514  = 3;
static constexpr int SPATIAL_PROF_71   = 4;
static constexpr int SPATIAL_PROF_712  = 5;
static constexpr int SPATIAL_PROF_714  = 6;

inline int ResolveDownmixProfile(int nativeProf, int userSel) {
    if (userSel == SPATIAL_PROF_AUTO) return nativeProf;
    bool srcHasBacks = (nativeProf == SPATIAL_PROF_71 || nativeProf == SPATIAL_PROF_712 || nativeProf == SPATIAL_PROF_714);
    int  srcTops     = (nativeProf == SPATIAL_PROF_514 || nativeProf == SPATIAL_PROF_714) ? 4
                     : ((nativeProf == SPATIAL_PROF_512 || nativeProf == SPATIAL_PROF_712) ? 2 : 0);

    bool wantBacks = (userSel == SPATIAL_PROF_71 || userSel == SPATIAL_PROF_712 || userSel == SPATIAL_PROF_714);
    int  wantTops  = (userSel == SPATIAL_PROF_514 || userSel == SPATIAL_PROF_714) ? 4
                   : ((userSel == SPATIAL_PROF_512 || userSel == SPATIAL_PROF_712) ? 2 : 0);

    bool outBacks = srcHasBacks && wantBacks;
    int  outTops  = std::min(srcTops, wantTops);

    if (outBacks) {
        if (outTops == 4) return SPATIAL_PROF_714;
        if (outTops == 2) return SPATIAL_PROF_712;
        return SPATIAL_PROF_71;
    }
    if (outTops == 4) return SPATIAL_PROF_514;
    if (outTops == 2) return SPATIAL_PROF_512;
    return SPATIAL_PROF_51;
}

// Downmix en tiempo real conforme a ITU-R BS.2051 / Dolby (-3 dB potencia constante)
inline void ApplyOutputDownmix12(float bus[12], int nativeProf, int targetProf) {
    if (targetProf == SPATIAL_PROF_AUTO || targetProf == nativeProf) return;
    constexpr float kM3 = 0.70710678f;

    bool srcHasBacks = (nativeProf == SPATIAL_PROF_71 || nativeProf == SPATIAL_PROF_712 || nativeProf == SPATIAL_PROF_714);
    int  srcTops     = (nativeProf == SPATIAL_PROF_514 || nativeProf == SPATIAL_PROF_714) ? 4
                     : ((nativeProf == SPATIAL_PROF_512 || nativeProf == SPATIAL_PROF_712) ? 2 : 0);

    bool dstHasBacks = (targetProf == SPATIAL_PROF_71 || targetProf == SPATIAL_PROF_712 || targetProf == SPATIAL_PROF_714);
    int  dstTops     = (targetProf == SPATIAL_PROF_514 || targetProf == SPATIAL_PROF_714) ? 4
                     : ((targetProf == SPATIAL_PROF_512 || targetProf == SPATIAL_PROF_712) ? 2 : 0);

    // 1. Plegado de canales de techo
    if (srcTops == 4 && dstTops == 2) {
        bus[8]  = (bus[8] + bus[10]) * kM3;
        bus[9]  = (bus[9] + bus[11]) * kM3;
        bus[10] = 0.0f;
        bus[11] = 0.0f;
    } else if (srcTops > 0 && dstTops == 0) {
        bus[0] += bus[8] * kM3;
        bus[1] += bus[9] * kM3;
        if (srcTops == 4) {
            if (dstHasBacks) {
                bus[6] += bus[10] * kM3;
                bus[7] += bus[11] * kM3;
            } else {
                bus[4] += bus[10] * kM3;
                bus[5] += bus[11] * kM3;
            }
        }
        bus[8] = bus[9] = bus[10] = bus[11] = 0.0f;
    }

    // 2. Plegado de cama 7.x -> 5.x (Lb/Rb hacia Ls/Rs; nunca hacia L/R frontales)
    if (srcHasBacks && !dstHasBacks) {
        bus[4] += bus[6] * kM3;
        bus[5] += bus[7] * kM3;
        bus[6] = 0.0f;
        bus[7] = 0.0f;
    }
}
// Ejecuta una sesion completa de ISpatialAudioObjectRenderStream dentro del hilo de renderizado WASAPI.
// Nota: Asume que COM ya fue inicializado en el hilo llamador (WasapiRenderThreadProc).
inline SpatialRunResult RunSpatialAudioSession(const SpatialAudioHostBridge& host, int readyStateValue) {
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
    };

    HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator_Spatial, NULL, CLSCTX_ALL,
                                  IID_IMMDeviceEnumerator_Spatial, reinterpret_cast<void**>(&pEnum));
    if (SUCCEEDED(hr)) hr = pEnum->GetDefaultAudioEndpoint(eRender, eConsole, &pDev);
    if (SUCCEEDED(hr)) hr = pDev->Activate(IID_ISpatialAudioClient_Local, CLSCTX_INPROC_SERVER, NULL, reinterpret_cast<void**>(&pClient));

    if (FAILED(hr) || !pClient || !hBufEvent) {
        Cleanup();
        return SPATIAL_RUN_UNAVAILABLE;
    }

    UINT32 maxDyn = 0;
    AudioObjectType nativeMask = AudioObjectType_None;
    pClient->GetMaxDynamicObjectCount(&maxDyn);
    pClient->GetNativeStaticObjectTypeMask(&nativeMask);

    bool canDynamic11 = (maxDyn >= 11);
    bool canStatic714 = ((nativeMask & SPATIAL_STATIC_MASK_714) == SPATIAL_STATIC_MASK_714);
    if (!canDynamic11 && !canStatic714) {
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
                if (isMonoFlt32 && cand->nSamplesPerSec == host.expectedSampleRate) {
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

    bool useDynamic = canDynamic11;
    SpatialAudioObjectRenderStreamActivationParams params{};
    params.ObjectFormat          = pChosenWfx;
    params.StaticObjectTypeMask  = useDynamic ? AudioObjectType_LowFrequency : SPATIAL_STATIC_MASK_714;
    params.MinDynamicObjectCount = 0;
    params.MaxDynamicObjectCount = useDynamic ? 11 : 0;
    params.Category              = AudioCategory_Media;
    params.EventHandle           = hBufEvent;
    params.NotifyObject          = nullptr;

    PROPVARIANT pv{};
    pv.vt = VT_BLOB;
    pv.blob.cbSize = sizeof(params);
    pv.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    hr = pClient->ActivateSpatialAudioStream(&pv, IID_ISpatialAudioObjectRenderStream_Local,
                                             reinterpret_cast<void**>(&pStream));
    if (FAILED(hr) || !pStream) {
        Cleanup();
        return SPATIAL_RUN_UNAVAILABLE;
    }

    if (FAILED(pStream->Start())) {
        Cleanup();
        return SPATIAL_RUN_UNAVAILABLE;
    }

    host.pSpatialActive->store(true, std::memory_order_release);
    host.pSpatialDynamicMode->store(useDynamic, std::memory_order_release);
    host.pActiveOutChannels->store(SPATIAL_MAX_CH, std::memory_order_release);
    host.pWasapiState->store(readyStateValue, std::memory_order_release);

    std::vector<float> ringScratch(static_cast<size_t>(maxFrameCount + 256) * SPATIAL_MAX_CH, 0.0f);
    std::vector<float> chScratch[SPATIAL_MAX_CH];
    for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
        chScratch[c].assign(maxFrameCount + 256, 0.0f);
    }

    ISpatialAudioObject* objs[SPATIAL_MAX_CH] = { nullptr };
    HANDLE events[2] = { host.hStopEvent, hBufEvent };
    const float sampleRate = static_cast<float>(pChosenWfx->nSamplesPerSec);

    while (!host.pStopFlag->load(std::memory_order_acquire)) {
        DWORD waitRes = WaitForMultipleObjects(2, events, FALSE, INFINITE);
        if (waitRes == WAIT_OBJECT_0 || host.pStopFlag->load(std::memory_order_acquire)) {
            break;
        }
        if (waitRes != WAIT_OBJECT_0 + 1) {
            break;
        }

        UINT32 availDyn = 0;
        UINT32 frameCount = 0;
        HRESULT begHr = pStream->BeginUpdatingAudioObjects(&availDyn, &frameCount);
        if (begHr == AUDCLNT_E_DEVICE_INVALIDATED || begHr == SPTLAUDCLNT_E_DESTROYED ||
            begHr == SPTLAUDCLNT_E_INTERNAL) {
            host.pDeviceInvalidated->store(true, std::memory_order_release);
            break;
        }
        if (FAILED(begHr)) break;

        if (frameCount > 0) {
            if (static_cast<size_t>(frameCount) * SPATIAL_MAX_CH > ringScratch.size()) {
                ringScratch.resize(static_cast<size_t>(frameCount) * SPATIAL_MAX_CH, 0.0f);
            }
            for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
                if (chScratch[c].size() < frameCount) chScratch[c].resize(frameCount, 0.0f);
                std::fill(chScratch[c].begin(), chScratch[c].begin() + frameCount, 0.0f);
            }

            size_t framesRead = 0;
            uint32_t busCh = SPATIAL_MAX_CH;
            bool playingNow = false;

            {
                struct CallbackScope {
                    std::atomic<bool>* flag;
                    CallbackScope(std::atomic<bool>* f) : flag(f) { flag->store(true, std::memory_order_seq_cst); }
                    ~CallbackScope() { flag->store(false, std::memory_order_release); }
                } cbScope(host.pInCallback);

                playingNow = host.pIsPlaying->load(std::memory_order_acquire);
                if (host.pFileLoaded->load(std::memory_order_acquire) && playingNow) {
                    bool hitEofEmpty = false;
                    bool isBuf714 = host.pJocBuffering->load(std::memory_order_acquire) &&
                                    (host.getRingAvailRead() < frameCount);
                    framesRead = host.readRingFrames(ringScratch.data(), frameCount, hitEofEmpty,
                                                     playingNow, isBuf714, busCh);
                    if (framesRead > 0) {
                        host.pCurrentFrame->fetch_add(framesRead, std::memory_order_release);
                    } else if (hitEofEmpty) {
                        if (host.hasMultiplePlaylistTracks()) {
                            host.pTrackFinishedTrigger->store(true, std::memory_order_release);
                        } else {
                            host.pPendingSeekFrame->store(0, std::memory_order_release);
                            host.pFlushRingOnSeek->store(true, std::memory_order_release);
                            host.pCurrentFrame->store(0, std::memory_order_release);
                        }
                    }
                }
            }

            float blockPeakRaw[SPATIAL_MAX_CH] = { 0.0f };
            float blockPeakOutL = 0.0f, blockPeakOutR = 0.0f;

            if (framesRead > 0) {
                float masterVol = host.pMasterGain->load(std::memory_order_relaxed);
                bool  useLfeLp  = host.pLfeFilterEnabled->load(std::memory_order_relaxed);
                float lfeHz     = host.pLfeCutoffHz->load(std::memory_order_relaxed);

                bool anySolo = false, muteSt[SPATIAL_MAX_CH], soloSt[SPATIAL_MAX_CH];
                for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
                    muteSt[c] = host.pChannelMute[c].load(std::memory_order_relaxed);
                    soloSt[c] = host.pChannelSolo[c].load(std::memory_order_relaxed);
                    if (soloSt[c]) anySolo = true;
                }

                uint32_t limitCh = (busCh == 1) ? 1u : std::min<uint32_t>(busCh, SPATIAL_MAX_CH);

                for (size_t f = 0; f < framesRead; ++f) {
                    float busSample[SPATIAL_MAX_CH] = { 0.0f };
                    if (busCh == 1) {
                        busSample[2] = ringScratch[f];
                    } else {
                        for (uint32_t c = 0; c < limitCh; ++c) {
                            busSample[c] = ringScratch[f * busCh + c];
                        }
                    }

                    float estL = 0.0f, estR = 0.0f;
                    int nativeProf = host.getNativeProfile ? host.getNativeProfile() : host.getActiveProfile();
                    int activeProfNow = host.getActiveProfile();
                    ApplyOutputDownmix12(busSample, nativeProf, activeProfNow);
                    for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
                        float smp = busSample[c];
                        if (c == 3 && useLfeLp) {
                            smp = host.processLfeFilter(smp, lfeHz, sampleRate);
                        }
                        float absRaw = std::fabs(smp);
                        if (absRaw > blockPeakRaw[c]) blockPeakRaw[c] = absRaw;

                        if (muteSt[c] || (anySolo && !soloSt[c])) continue;

                        float outSmp = SoftLimitTransparent(smp * masterVol * 0.85f);
                        chScratch[c][f] = outSmp;

                        // Estimacion visual para medidores OUT L / OUT R
                        if (c == 0 || c == 4 || c == 6 || c == 8 || c == 10) estL += outSmp * 0.72f;
                        else if (c == 1 || c == 5 || c == 7 || c == 9 || c == 11) estR += outSmp * 0.72f;
                        else if (c == 2) { estL += outSmp * 0.707f; estR += outSmp * 0.707f; }
                        else if (c == 3) { estL += outSmp * 0.35f;  estR += outSmp * 0.35f;  }
                    }
                    float aL = std::min<float>(1.0f, std::fabs(estL));
                    float aR = std::min<float>(1.0f, std::fabs(estR));
                    if (aL > blockPeakOutL) blockPeakOutL = aL;
                    if (aR > blockPeakOutR) blockPeakOutR = aR;
                }

                for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
                    float prev = host.pMeterRaw[c].load(std::memory_order_relaxed);
                    host.pMeterRaw[c].store((blockPeakRaw[c] > prev) ? blockPeakRaw[c] : (prev * 0.88f), std::memory_order_relaxed);
                }
                float prevL = host.pMeterOutL->load(std::memory_order_relaxed);
                float prevR = host.pMeterOutR->load(std::memory_order_relaxed);
                host.pMeterOutL->store((blockPeakOutL > prevL) ? blockPeakOutL : (prevL * 0.88f), std::memory_order_relaxed);
                host.pMeterOutR->store((blockPeakOutR > prevR) ? blockPeakOutR : (prevR * 0.88f), std::memory_order_relaxed);
            } else {
                for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
                    host.pMeterRaw[c].store(host.pMeterRaw[c].load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
                }
                host.pMeterOutL->store(host.pMeterOutL->load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
                host.pMeterOutR->store(host.pMeterOutR->load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
            }

            // Suavizar giro de cabeza proporcional a la duracion del bloque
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

            int layoutMode = host.pSpeakerLayoutMode->load(std::memory_order_relaxed);
            int activeProf = host.getActiveProfile();

            // Alimentar todos los ISpatialAudioObject (11 dinamicos + LFE o 12 estaticos)
            for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
                BOOL isActive = FALSE;
                if (objs[c] && (FAILED(objs[c]->IsActive(&isActive)) || !isActive)) {
                    objs[c]->Release();
                    objs[c] = nullptr;
                }
                if (!objs[c]) {
                    AudioObjectType reqType = (useDynamic && c != 3) ? AudioObjectType_Dynamic : SPATIAL_STATIC_TYPES_714[c];
                    if (reqType == AudioObjectType_Dynamic && availDyn == 0) continue;
                    if (SUCCEEDED(pStream->ActivateSpatialAudioObject(reqType, &objs[c])) &&
                        reqType == AudioObjectType_Dynamic && availDyn > 0) {
                        availDyn--;
                    }
                }
                if (!objs[c]) continue;

                BYTE* pBuf = nullptr;
                UINT32 bufBytes = 0;
                if (SUCCEEDED(objs[c]->GetBuffer(&pBuf, &bufBytes)) && pBuf && bufBytes > 0) {
                    UINT32 dstFrames = bufBytes / sizeof(float);
                    UINT32 copyFrames = std::min(frameCount, dstFrames);
                    std::memcpy(pBuf, chScratch[c].data(), copyFrames * sizeof(float));
                    if (copyFrames < dstFrames) {
                        std::memset(pBuf + copyFrames * sizeof(float), 0, (dstFrames - copyFrames) * sizeof(float));
                    }
                }

                if (useDynamic && c != 3) {
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    ComputeSpatialSpeakerPos3D(c, layoutMode, activeProf, curYaw, host.getSpeakerAngle, px, py, pz);
                    objs[c]->SetPosition(px, py, pz);
                }
                objs[c]->SetVolume(1.0f);
            }
        }

        HRESULT endHr = pStream->EndUpdatingAudioObjects();
        if (endHr == AUDCLNT_E_DEVICE_INVALIDATED || endHr == SPTLAUDCLNT_E_DESTROYED) {
            host.pDeviceInvalidated->store(true, std::memory_order_release);
            break;
        }
    }

    for (int c = 0; c < SPATIAL_MAX_CH; ++c) {
        if (objs[c]) {
            objs[c]->Release();
            objs[c] = nullptr;
        }
    }
    pStream->Stop();
    pStream->Reset();
    Cleanup();
    return SPATIAL_RUN_STOPPED_NORMALLY;
}