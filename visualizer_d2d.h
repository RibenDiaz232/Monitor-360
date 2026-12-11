#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <vector>
#include "joc_oamd_reader.h"

#ifndef D2DERR_RECREATE_TARGET
#define D2DERR_RECREATE_TARGET ((HRESULT)0x8899000CL)
#endif

// GUIDs locales para evitar dependencias de __uuidof / -luuid en MinGW-w64
static const IID IID_ID2D1Factory_Local    = { 0x06152247, 0x6F50, 0x465A, { 0x92, 0x45, 0x11, 0x8B, 0xFD, 0x3B, 0x60, 0x07 } };
static const IID IID_IDWriteFactory_Local  = { 0xB859EE5A, 0xD838, 0x4B5B, { 0xA2, 0xE8, 0x1A, 0xDC, 0x7D, 0x93, 0xDB, 0x48 } };

static constexpr int MAX_VISUAL_OBJECTS = 64;

struct VisualObjectSlot {
    int   id = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float size = 0.0f; // [0..1] tamano de objeto (width/depth/height)
    bool  valid = false;
    float level = -1.0f;
};

enum class MeterControlKind : int {
    None  = 0,
    Solo  = 1,
    Mute  = 2,
    Reset = 3
};

struct MeterHitResult {
    MeterControlKind kind = MeterControlKind::None;
    int channel = -1; // 0..11 para Solo/Mute, -1 para Reset
    bool operator==(const MeterHitResult& o) const { return kind == o.kind && channel == o.channel; }
    bool operator!=(const MeterHitResult& o) const { return !(*this == o); }
};

struct MeterButtonRect {
    D2D1_RECT_F rc{};
    MeterControlKind kind = MeterControlKind::None;
    int channel = -1;
};

struct VisualizerLabels {
    const wchar_t* roomPrefix   = L"SALA 3D";
    const wchar_t* objShort     = L"OBJ";
    const wchar_t* idsOn        = L"IDs ON";
    const wchar_t* idsOff       = L"IDs OFF";
    const wchar_t* modeRaw      = L"MODO CRUDO (CUADRADO)";
    const wchar_t* modeSpatial  = L"SPATIAL 3D NATIVO";
    const wchar_t* modeWinMulti = L"MULTICANAL WINDOWS";
    const wchar_t* modeBinaural = L"BINAURAL 360\u00B0";
    const wchar_t* meterNames[14] = {
        L"1. L (Frontal Izq)", L"2. R (Frontal Der)", L"3. C (Central)", L"4. LFE (Subgraves)",
        L"5. Ls (Surround Izq)", L"6. Rs (Surround Der)", L"7. Lrs (Trasero Izq)", L"8. Rrs (Trasero Der)",
        L"9. Ltf (Techo Fr. Izq)", L"10. Rtf (Techo Fr. Der)", L"11. Ltr (Techo Tr. Izq)", L"12. Rtr (Techo Tr. Der)",
        L"OUT L (Aud\u00EDfonos)", L"OUT R (Aud\u00EDfonos)"
    };
};

struct VisualizerFrameInput {
    float vals[14] = { 0.0f };
    float peakHold[14] = { 0.0f };
    bool  muteState[12] = { false };
    bool  soloState[12] = { false };
    bool  anySolo = false;

    int   layoutMode = 0;
    int   activeProf = 1;
    int   rawCh = 6;
    float headYaw = 0.0f;
    float dpi = 96.0f;

    bool  bypassVirtualization = false;
    bool  spatialAudioActive = false;
    bool  useWindowsSpatializer = true;
    int   activeBusCh = 8;

    bool  isPlaying = false;
    bool  hasJocRoom = false;
    bool  showObjectIds = true;
    bool  isAdmNativeRoom = false;
    bool  showRoom3D = true;
    bool  showRadar = true;
    bool  showMeters = true;
    bool  broadcastMode = false;
    bool  portraitLayout = false;
    int   visObjectCount = 0;
    VisualObjectSlot visObjects[MAX_VISUAL_OBJECTS];

    const VisualizerLabels* labels = nullptr;

    float (*getSpeakerAngle)(int ch, int layoutMode, int activeProfile) = nullptr;
    bool  (*isChannelActiveInProfile)(int ch, int profile, int rawChannels) = nullptr;
    const wchar_t* (*getProfileDisplayName)(int profile) = nullptr;
};

class Direct2DVisualizer {
public:
    Direct2DVisualizer() {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        m_qpcFreq = (freq.QuadPart > 0) ? static_cast<double>(freq.QuadPart) : 10000000.0;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        m_lastFrameQpc = now.QuadPart;
        m_lastAudioAnchorQpc = now.QuadPart;
    }

    ~Direct2DVisualizer() {
        Shutdown();
    }

    void Shutdown() {
        ReleaseDeviceResources();
        if (m_pFmtCenter)     { m_pFmtCenter->Release();     m_pFmtCenter = nullptr; }
        if (m_pFmtFooter)     { m_pFmtFooter->Release();     m_pFmtFooter = nullptr; }
        if (m_pFmtLeft)       { m_pFmtLeft->Release();       m_pFmtLeft = nullptr; }
        if (m_pFmtRight)      { m_pFmtRight->Release();      m_pFmtRight = nullptr; }
        if (m_pFmtHud)        { m_pFmtHud->Release();        m_pFmtHud = nullptr; }
        if (m_pFmtMeterScale) { m_pFmtMeterScale->Release(); m_pFmtMeterScale = nullptr; }
        if (m_pFmtMeterLbl)   { m_pFmtMeterLbl->Release();   m_pFmtMeterLbl = nullptr; }
        if (m_pDotStroke)     { m_pDotStroke->Release();     m_pDotStroke = nullptr; }
        if (m_pRoundStroke)   { m_pRoundStroke->Release();   m_pRoundStroke = nullptr; }
        if (m_pDWriteFactory) { m_pDWriteFactory->Release(); m_pDWriteFactory = nullptr; }
        if (m_pD2dFactory)    { m_pD2dFactory->Release();    m_pD2dFactory = nullptr; }
    }

    static float NormalizeYawDeg(float deg) {
        while (deg > 180.0f)  deg -= 360.0f;
        while (deg <= -180.0f) deg += 360.0f;
        return deg;
    }

    void SetCameraImmediate(float yawDeg, float pitchDeg, float zoom) {
        m_camYawDeg      = NormalizeYawDeg(yawDeg);
        m_camPitchDeg    = std::clamp(pitchDeg, -80.0f, 85.0f);
        m_camZoom        = std::clamp(zoom, 0.55f, 2.20f);
        m_targetYawDeg   = m_camYawDeg;
        m_targetPitchDeg = m_camPitchDeg;
        m_targetZoom     = m_camZoom;
        m_camAnimating   = false;
    }

    void AnimateToCamera(float yawDeg, float pitchDeg, float zoom) {
        m_targetYawDeg   = NormalizeYawDeg(yawDeg);
        m_targetPitchDeg = std::clamp(pitchDeg, -80.0f, 85.0f);
        m_targetZoom     = std::clamp(zoom, 0.55f, 2.20f);
        m_camAnimating   = true;
    }

    void OrbitByDelta(float deltaYawDeg, float deltaPitchDeg) {
        m_camYawDeg      = NormalizeYawDeg(m_camYawDeg + deltaYawDeg);
        m_camPitchDeg    = std::clamp(m_camPitchDeg + deltaPitchDeg, -80.0f, 85.0f);
        m_targetYawDeg   = m_camYawDeg;
        m_targetPitchDeg = m_camPitchDeg;
        m_camAnimating   = false;
    }

    void ZoomByWheel(int wheelDelta) {
        if (wheelDelta == 0) return;
        float steps = static_cast<float>(wheelDelta) / 120.0f;
        float factor = std::pow(1.10f, steps);
        m_camZoom    = std::clamp(m_camZoom * factor, 0.55f, 2.20f);
        m_targetZoom = m_camZoom;
        m_camAnimating = false;
    }

    void GetCameraState(float& yawDeg, float& pitchDeg, float& zoom) const {
        yawDeg   = m_camYawDeg;
        pitchDeg = m_camPitchDeg;
        zoom     = m_camZoom;
    }

    bool HitTestRoom3D(int clientX, int clientY) const {
        if (!m_lastHasRoom3D) return false;
        float effDpi = std::clamp(m_dpi, 72.0f, 384.0f);
        float dipX = static_cast<float>(clientX) * (96.0f / effDpi);
        float dipY = static_cast<float>(clientY) * (96.0f / effDpi);
        return (dipX >= m_lastRoomRectDip.left && dipX <= m_lastRoomRectDip.right &&
                dipY >= m_lastRoomRectDip.top  && dipY <= m_lastRoomRectDip.bottom);
    }

    MeterHitResult HitTestMeterControl(int clientX, int clientY) const {
        float effDpi = std::clamp(m_dpi, 72.0f, 384.0f);
        float dipX = static_cast<float>(clientX) * (96.0f / effDpi);
        float dipY = static_cast<float>(clientY) * (96.0f / effDpi);
        for (const auto& b : m_meterButtons) {
            if (dipX >= b.rc.left && dipX <= b.rc.right &&
                dipY >= b.rc.top  && dipY <= b.rc.bottom) {
                return MeterHitResult{ b.kind, b.channel };
            }
        }
        return MeterHitResult{};
    }

    bool SetHoveredMeterControl(MeterHitResult hit) {
        if (m_hoverMeter == hit) return false;
        m_hoverMeter = hit;
        return true;
    }

    void ResetTrails() {
        for (int i = 0; i < MAX_VISUAL_OBJECTS; ++i) {
            m_objState[i].Reset();
        }
        m_hasAudioAnchor = false;
    }

    // Reloj visual sub-bloque: extrapola hasta 40 ms entre avances de g_currentFrame para 60 FPS sin escalones
    uint64_t ComputeVisualSample(uint64_t audioFrame, uint32_t sampleRate, bool isPlaying) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);

        if (!m_hasAudioAnchor) {
            m_lastAudioFrame = audioFrame;
            m_lastAudioAnchorQpc = now.QuadPart;
            m_hasAudioAnchor = true;
            return audioFrame;
        }

        if (audioFrame != m_lastAudioFrame) {
            bool jumpedBack = (audioFrame < m_lastAudioFrame);
            bool jumpedFar  = (!jumpedBack && sampleRate > 0 && (audioFrame - m_lastAudioFrame) > (sampleRate / 3));
            if (jumpedBack || jumpedFar) {
                for (int i = 0; i < MAX_VISUAL_OBJECTS; ++i) m_objState[i].Reset();
            }
            m_lastAudioFrame = audioFrame;
            m_lastAudioAnchorQpc = now.QuadPart;
        }

        if (!isPlaying || sampleRate == 0) return audioFrame;

        double elapsedSec = static_cast<double>(now.QuadPart - m_lastAudioAnchorQpc) / m_qpcFreq;
        elapsedSec = std::clamp(elapsedSec, 0.0, 0.040);
        return audioFrame + static_cast<uint64_t>(std::llround(elapsedSec * static_cast<double>(sampleRate)));
    }

    void Resize(int width, int height) {
        if (width <= 0 || height <= 0) return;
        m_rtW = width;
        m_rtH = height;
        if (m_pHwndRT) {
            D2D1_SIZE_U sz{ static_cast<UINT32>(width), static_cast<UINT32>(height) };
            if (FAILED(m_pHwndRT->Resize(&sz))) {
                ReleaseDeviceResources();
            }
        }
    }

    bool Render(HWND hwnd, const RECT& rcClient, const VisualizerFrameInput& in) {
        int width  = static_cast<int>(rcClient.right - rcClient.left);
        int height = static_cast<int>(rcClient.bottom - rcClient.top);
        if (width <= 80 || height <= 40) return true;

        float effDpi = std::clamp(in.dpi, 72.0f, 384.0f);

        if (!EnsureFactories()) return false;
        if (!EnsureDeviceResources(hwnd, width, height, effDpi)) return false;

        if (width != m_rtW || height != m_rtH) {
            Resize(width, height);
            if (!m_pHwndRT) {
                if (!EnsureDeviceResources(hwnd, width, height, effDpi)) return false;
            }
        }
        if (std::fabs(effDpi - m_dpi) > 0.5f) {
            m_dpi = effDpi;
            m_pHwndRT->SetDpi(m_dpi, m_dpi);
        }

        // Calcular dt real entre cuadros
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        double dt = static_cast<double>(now.QuadPart - m_lastFrameQpc) / m_qpcFreq;
        m_lastFrameQpc = now.QuadPart;
        dt = std::clamp(dt, 0.001, 0.100);

        if (m_camAnimating) {
            float dy = m_targetYawDeg - m_camYawDeg;
            while (dy > 180.0f)  dy -= 360.0f;
            while (dy <= -180.0f) dy += 360.0f;
            float dp = m_targetPitchDeg - m_camPitchDeg;
            float dz = m_targetZoom - m_camZoom;

            float camAlpha = 1.0f - std::exp(-static_cast<float>(dt) / 0.095f);
            m_camYawDeg   = NormalizeYawDeg(m_camYawDeg + dy * camAlpha);
            m_camPitchDeg += dp * camAlpha;
            m_camZoom     += dz * camAlpha;

            if (std::fabs(dy) < 0.15f && std::fabs(dp) < 0.15f && std::fabs(dz) < 0.005f) {
                m_camYawDeg    = m_targetYawDeg;
                m_camPitchDeg  = m_targetPitchDeg;
                m_camZoom      = m_targetZoom;
                m_camAnimating = false;
            }
        }

        UpdateObjectPhysics(in, dt);

        m_pRT = m_pHwndRT;
        m_pRT->BeginDraw();
        m_pRT->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_pRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);

        D2D1_COLOR_F bgCol = MakeColor(22, 25, 32, 1.0f);
        m_pRT->Clear(&bgCol);

        float dipW = static_cast<float>(width)  * (96.0f / m_dpi);
        float dipH = static_cast<float>(height) * (96.0f / m_dpi);
        DrawScene(D2D1_RECT_F{ 0.0f, 0.0f, dipW, dipH }, in);

        HRESULT hr = m_pRT->EndDraw();
        m_pRT = nullptr;
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseDeviceResources();
            return false;
        }
        return SUCCEEDED(hr);
    }

    bool RenderOfflineToTarget(ID2D1Factory* pExtFactory, ID2D1RenderTarget* pExtRT,
                               ID2D1SolidColorBrush* pExtBrush,
                               const D2D1_RECT_F& rcArea, const VisualizerFrameInput& in, double fixedDt) {
        if (!pExtFactory || !pExtRT || !pExtBrush) return false;
        if (!EnsureFactories(pExtFactory)) return false;

        ID2D1RenderTarget* prevRT = m_pRT;
        ID2D1SolidColorBrush* prevBrush = m_pBrush;
        m_pRT = pExtRT;
        m_pBrush = pExtBrush;

        UpdateObjectPhysics(in, std::clamp(fixedDt, 0.001, 0.100));
        DrawScene(rcArea, in);

        m_pRT = prevRT;
        m_pBrush = prevBrush;
        return true;
    }

private:
    static constexpr float kPi = 3.14159265358979323846f;
    static constexpr float kDeg2Rad = kPi / 180.0f;

    struct TrailPoint {
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    struct ObjectVisualState {
        static constexpr int MAX_TRAIL = 18;
        bool   initialized = false;
        bool   parked = true;
        int    displayId = 0;
        float  sx = 0.0f, sy = 0.0f, sz = 0.0f;
        float  sSize = 0.0f;
        float  sLevel = -1.0f;
        float  prevRawX = 0.0f, prevRawY = 0.0f, prevRawZ = 0.0f;
        float  motionActivity = 0.0f;
        double stationarySec = 0.0;
        double sampleAccum = 0.0;
        TrailPoint trail[MAX_TRAIL];
        int    trailHead = 0;
        int    trailCount = 0;

        void ClearTrail() {
            trailHead = 0;
            trailCount = 0;
            sampleAccum = 0.0;
        }

        void Reset() {
            initialized = false;
            parked = true;
            displayId = 0;
            sSize = 0.0f;
            sLevel = -1.0f;
            motionActivity = 0.0f;
            stationarySec = 0.0;
            ClearTrail();
        }

        void PushTrail(float x, float y, float z) {
            trail[trailHead] = { x, y, z };
            trailHead = (trailHead + 1) % MAX_TRAIL;
            if (trailCount < MAX_TRAIL) trailCount++;
        }

        const TrailPoint& GetTrail(int ageIdx) const {
            int start = (trailHead - trailCount + MAX_TRAIL) % MAX_TRAIL;
            return trail[(start + ageIdx) % MAX_TRAIL];
        }
    };

    static inline D2D1_COLOR_F MakeColor(int r, int g, int b, float a = 1.0f) {
        return D2D1_COLOR_F{
            static_cast<float>(r) / 255.0f,
            static_cast<float>(g) / 255.0f,
            static_cast<float>(b) / 255.0f,
            a
        };
    }

    // Gradiente continuo por altura z: piso verde esmeralda -> media altura cian -> techo ambar dorado
    static inline D2D1_COLOR_F HeightColor(float z, float alpha) {
        z = std::clamp(z, 0.0f, 1.0f);
        float r, g, b;
        if (z < 0.5f) {
            float t = z * 2.0f;
            r = 0.180f + (0.220f - 0.180f) * t;
            g = 0.855f + (0.800f - 0.855f) * t;
            b = 0.470f + (0.880f - 0.470f) * t;
        } else {
            float t = (z - 0.5f) * 2.0f;
            r = 0.220f + (0.960f - 0.220f) * t;
            g = 0.800f + (0.745f - 0.800f) * t;
            b = 0.880f + (0.215f - 0.880f) * t;
        }
        return D2D1_COLOR_F{ r, g, b, alpha };
    }

    static constexpr float kRoomHalfH = 0.62f; // Proporcion rectangular DAW (ancho = profundidad = 1.0, altura = 0.62)

    struct RoomCam3D {
        float cx = 0.0f, cy = 0.0f;
        float focal = 100.0f, camDist = 4.4f;
        float cosY = 1.0f, sinY = 0.0f;
        float cosP = 1.0f, sinP = 0.0f;
    };

    static inline void TransformToCam(const RoomCam3D& cam, float wx, float wy, float wz,
                                      float& rx, float& ry, float& rz) {
        rx        =  wx * cam.cosY - wz * cam.sinY;
        float rz1 =  wx * cam.sinY + wz * cam.cosY;
        ry        =  wy * cam.cosP + rz1 * cam.sinP;
        rz        = -wy * cam.sinP + rz1 * cam.cosP;
    }

    static inline void ProjectRoom3D(const RoomCam3D& cam, float x, float y, float z,
                                     float& outX, float& outY, float& outDepth, float& outScale) {
        float wx = (std::clamp(x, 0.0f, 1.0f) - 0.5f) * 2.0f;               // -1 Izq, +1 Der
        float wy = (std::clamp(z, 0.0f, 1.0f) - 0.5f) * (2.0f * kRoomHalfH);// -0.62 Piso, +0.62 Techo
        float wz = (0.5f - std::clamp(y, 0.0f, 1.0f)) * 2.0f;               // +1 Pantalla frontal (y=0), -1 Trasera (y=1)

        float rx = 0.0f, ry = 0.0f, rz = 0.0f;
        TransformToCam(cam, wx, wy, wz, rx, ry, rz);

        float depth = cam.camDist + rz;
        float persp = cam.focal / std::max<float>(0.6f, depth);
        outX     = cam.cx + rx * persp;
        outY     = cam.cy - ry * persp;
        outDepth = depth;
        outScale = cam.camDist / std::max<float>(0.6f, depth);
    }

    void FillPoly2D(const D2D1_POINT_2F* pts, int count, const D2D1_COLOR_F& fillCol,
                    const D2D1_COLOR_F* strokeCol = nullptr, float strokeW = 1.0f) {
        if (!m_pD2dFactory || !m_pRT || !m_pBrush || !pts || count < 3) return;
        ID2D1PathGeometry* pGeo = nullptr;
        if (FAILED(m_pD2dFactory->CreatePathGeometry(&pGeo)) || !pGeo) return;
        ID2D1GeometrySink* pSink = nullptr;
        if (SUCCEEDED(pGeo->Open(&pSink)) && pSink) {
            pSink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
            for (int i = 1; i < count; ++i) pSink->AddLine(pts[i]);
            pSink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(pSink->Close())) {
                SetBrushColor(fillCol);
                m_pRT->FillGeometry(pGeo, m_pBrush, nullptr);
                if (strokeCol) {
                    SetBrushColor(*strokeCol);
                    m_pRT->DrawGeometry(pGeo, m_pBrush, strokeW, m_pRoundStroke);
                }
            }
            pSink->Release();
        }
        pGeo->Release();
    }

    void FillQuad3D(D2D1_POINT_2F p0, D2D1_POINT_2F p1, D2D1_POINT_2F p2, D2D1_POINT_2F p3,
                    const D2D1_COLOR_F& fillCol) {
        D2D1_POINT_2F pts[4] = { p0, p1, p2, p3 };
        FillPoly2D(pts, 4, fillCol);
    }

    void DrawListenerFloorGaze(const RoomCam3D& cam, float headYawDeg) {
        float hyRad = headYawDeg * kDeg2Rad;
        float fx = std::sin(hyRad);
        float fy = -std::cos(hyRad);
        float rx = std::cos(hyRad);
        float ry = std::sin(hyRad);

        auto LP = [&](float lr, float lf, float lz) -> D2D1_POINT_2F {
            float ox = 0.0f, oy = 0.0f, od = 0.0f, os = 1.0f;
            ProjectRoom3D(cam, 0.5f + lr * rx + lf * fx, 0.5f + lr * ry + lf * fy, lz, ox, oy, od, os);
            return D2D1_POINT_2F{ ox, oy };
        };

        // Cono de escucha en el piso (+-32 grados alrededor de headYaw)
        constexpr int kSectorPts = 8;
        D2D1_POINT_2F fan[kSectorPts + 2];
        fan[0] = LP(0.0f, 0.0f, 0.008f);
        for (int i = 0; i <= kSectorPts; ++i) {
            float aDeg = -32.0f + (64.0f * static_cast<float>(i)) / static_cast<float>(kSectorPts);
            float aRad = aDeg * kDeg2Rad;
            fan[i + 1] = LP(std::sin(aRad) * 0.25f, std::cos(aRad) * 0.25f, 0.008f);
        }
        FillPoly2D(fan, kSectorPts + 2, MakeColor(245, 200, 72, 0.13f));

        SetBrushColor(MakeColor(245, 200, 72, 0.34f));
        m_pRT->DrawLine(fan[0], fan[1], m_pBrush, 1.0f, m_pDotStroke);
        m_pRT->DrawLine(fan[0], fan[kSectorPts + 1], m_pBrush, 1.0f, m_pDotStroke);

        // Eje central de mirada y punta de flecha en el piso
        D2D1_POINT_2F tip = LP(0.0f, 0.26f, 0.008f);
        SetBrushColor(MakeColor(245, 204, 82, 0.62f));
        m_pRT->DrawLine(fan[0], tip, m_pBrush, 1.4f, m_pRoundStroke);
        D2D1_POINT_2F arrow[3] = {
            LP( 0.0f,   0.285f, 0.008f),
            LP(-0.022f, 0.235f, 0.008f),
            LP( 0.022f, 0.235f, 0.008f)
        };
        FillPoly2D(arrow, 3, MakeColor(245, 208, 86, 0.85f));
    }

    void DrawListener3D(const RoomCam3D& cam, float headYawDeg) {
        float hyRad = headYawDeg * kDeg2Rad;
        float fx = std::sin(hyRad);
        float fy = -std::cos(hyRad);
        float rx = std::cos(hyRad);
        float ry = std::sin(hyRad);

        auto LProj = [&](float lr, float lf, float lz, float& od) -> D2D1_POINT_2F {
            float ox = 0.0f, oy = 0.0f, os = 1.0f;
            ProjectRoom3D(cam, 0.5f + lr * rx + lf * fx, 0.5f + lr * ry + lf * fy, lz, ox, oy, od, os);
            return D2D1_POINT_2F{ ox, oy };
        };

        // 1. Cuerpo: semielipsoide 3D en el piso (media esfera ovalada vista desde cualquier angulo)
        std::vector<D2D1_POINT_2F> domePts;
        domePts.reserve(49);
        constexpr float kPhiDeg[3] = { 0.0f, 28.0f, 56.0f };
        constexpr float kHalfLR = 0.095f;
        constexpr float kHalfFB = 0.058f;
        constexpr float kDomeH  = 0.190f;
        for (int r = 0; r < 3; ++r) {
            float phi  = kPhiDeg[r] * kDeg2Rad;
            float cosP = std::cos(phi);
            float sinP = std::sin(phi);
            for (int s = 0; s < 16; ++s) {
                float th = static_cast<float>(s) * (22.5f * kDeg2Rad);
                float od = 0.0f;
                domePts.push_back(LProj(kHalfLR * cosP * std::cos(th),
                                        kHalfFB * cosP * std::sin(th),
                                        kDomeH * sinP, od));
            }
        }
        {
            float od = 0.0f;
            domePts.push_back(LProj(0.0f, 0.0f, kDomeH, od));
        }

        // Envolvente convexa 2D (Andrew's Monotone Chain) -> silueta ovalada limpia sin aristas planas
        std::sort(domePts.begin(), domePts.end(), [](const D2D1_POINT_2F& a, const D2D1_POINT_2F& b) {
            return (a.x < b.x) || (a.x == b.x && a.y < b.y);
        });
        std::vector<D2D1_POINT_2F> uniquePts;
        uniquePts.reserve(domePts.size());
        for (const auto& pt : domePts) {
            if (uniquePts.empty() || std::fabs(pt.x - uniquePts.back().x) > 0.05f || std::fabs(pt.y - uniquePts.back().y) > 0.05f) {
                uniquePts.push_back(pt);
            }
        }
        std::vector<D2D1_POINT_2F> hull;
        if (uniquePts.size() >= 3) {
            auto Cross = [](const D2D1_POINT_2F& o, const D2D1_POINT_2F& a, const D2D1_POINT_2F& b) -> float {
                return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
            };
            hull.reserve(uniquePts.size() * 2);
            for (const auto& pt : uniquePts) {
                while (hull.size() >= 2 && Cross(hull[hull.size() - 2], hull.back(), pt) <= 0.0f) {
                    hull.pop_back();
                }
                hull.push_back(pt);
            }
            size_t lowerSz = hull.size();
            for (int k = static_cast<int>(uniquePts.size()) - 2; k >= 0; --k) {
                while (hull.size() > lowerSz && Cross(hull[hull.size() - 2], hull.back(), uniquePts[k]) <= 0.0f) {
                    hull.pop_back();
                }
                hull.push_back(uniquePts[k]);
            }
            if (hull.size() > 1) hull.pop_back();
        }

        float domeDepth = cam.camDist;
        LProj(0.0f, 0.0f, 0.09f, domeDepth);

        float headDepth = cam.camDist;
        D2D1_POINT_2F headC = LProj(0.0f, 0.0f, 0.285f, headDepth);
        float headR = std::max<float>(4.5f, 0.115f * (cam.focal / std::max<float>(0.6f, headDepth)));

        auto DrawDome = [&]() {
            if (hull.size() >= 3) {
                D2D1_COLOR_F domeRim = MakeColor(218, 228, 242, 0.72f);
                FillPoly2D(hull.data(), static_cast<int>(hull.size()), MakeColor(160, 170, 186, 0.62f), &domeRim, 1.15f);
            }
        };
        auto DrawHead = [&]() {
            D2D1_ELLIPSE headEl{ headC, headR, headR };
            SetBrushColor(MakeColor(178, 188, 204, 0.84f));
            m_pRT->FillEllipse(&headEl, m_pBrush);
            SetBrushColor(MakeColor(228, 236, 248, 0.86f));
            m_pRT->DrawEllipse(&headEl, m_pBrush, 1.15f, nullptr);
        };

        if (headDepth <= domeDepth) {
            DrawDome();
            DrawHead();
        } else {
            DrawHead();
            DrawDome();
        }
    }

    void DrawSoloMuteButton(const D2D1_RECT_F& rc, MeterControlKind kind, int ch, bool active) {
        m_meterButtons.push_back({ rc, kind, ch });
        bool isSolo = (kind == MeterControlKind::Solo);
        bool hov    = (m_hoverMeter.kind == kind && m_hoverMeter.channel == ch);
        D2D1_ROUNDED_RECT rr{ rc, 3.0f, 3.0f };
        D2D1_COLOR_F fillCol = active
            ? (isSolo ? MakeColor(238, 188, 38, 0.96f) : MakeColor(218, 66, 60, 0.96f))
            : (hov    ? MakeColor(56, 64, 78, 0.95f)  : MakeColor(22, 26, 33, 0.88f));
        D2D1_COLOR_F rimCol = active
            ? (isSolo ? MakeColor(255, 224, 108, 0.95f) : MakeColor(255, 138, 132, 0.95f))
            : (hov    ? MakeColor(168, 182, 204, 0.88f) : MakeColor(102, 114, 132, 0.68f));
        D2D1_COLOR_F txtCol = active
            ? (isSolo ? MakeColor(18, 22, 28, 1.0f) : MakeColor(255, 250, 250, 1.0f))
            : MakeColor(220, 228, 240, 0.92f);

        SetBrushColor(fillCol);
        m_pRT->FillRoundedRectangle(&rr, m_pBrush);
        SetBrushColor(rimCol);
        m_pRT->DrawRoundedRectangle(&rr, m_pBrush, active ? 1.2f : 0.95f, nullptr);
        SetBrushColor(txtCol);
        m_pRT->DrawText(isSolo ? L"S" : L"M", 1, m_pFmtMeterLbl, &rc, m_pBrush,
                        D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
    }

    void DrawResetButton(const D2D1_RECT_F& rc, bool anyOverride) {
        m_meterButtons.push_back({ rc, MeterControlKind::Reset, -1 });
        bool rstHov = (m_hoverMeter.kind == MeterControlKind::Reset);
        D2D1_ROUNDED_RECT rrRst{ rc, 5.0f, 5.0f };
        SetBrushColor(rstHov ? MakeColor(54, 62, 76, 0.95f) : MakeColor(22, 26, 33, 0.85f));
        m_pRT->FillRoundedRectangle(&rrRst, m_pBrush);
        SetBrushColor(anyOverride ? MakeColor(240, 185, 62, 0.88f)
                                  : (rstHov ? MakeColor(168, 182, 204, 0.85f) : MakeColor(96, 108, 126, 0.65f)));
        m_pRT->DrawRoundedRectangle(&rrRst, m_pBrush, anyOverride ? 1.25f : 0.95f, nullptr);

        float rstCx = (rc.left + rc.right) * 0.5f;
        float rstCy = (rc.top + rc.bottom) * 0.5f;
        float rstW  = rc.right - rc.left;
        float rstH  = rc.bottom - rc.top;
        float ar    = std::min<float>(rstW, rstH) * 0.28f;
        constexpr int kArcSteps = 14;
        float aStartDeg = -55.0f;
        float aEndDeg   = 225.0f;
        D2D1_POINT_2F prevPt{ rstCx + ar * std::cos(aStartDeg * kDeg2Rad),
                              rstCy + ar * std::sin(aStartDeg * kDeg2Rad) };
        D2D1_COLOR_F iconCol = anyOverride ? MakeColor(248, 212, 92, 0.98f) : MakeColor(210, 220, 234, 0.90f);
        SetBrushColor(iconCol);
        for (int s = 1; s <= kArcSteps; ++s) {
            float deg = aStartDeg + ((aEndDeg - aStartDeg) * static_cast<float>(s)) / static_cast<float>(kArcSteps);
            float rad = deg * kDeg2Rad;
            D2D1_POINT_2F curPt{ rstCx + ar * std::cos(rad), rstCy + ar * std::sin(rad) };
            m_pRT->DrawLine(prevPt, curPt, m_pBrush, 1.7f, m_pRoundStroke);
            prevPt = curPt;
        }
        float tipAng = aEndDeg * kDeg2Rad;
        float tipX   = rstCx + ar * std::cos(tipAng);
        float tipY   = rstCy + ar * std::sin(tipAng);
        float tanX   = -std::sin(tipAng);
        float tanY   =  std::cos(tipAng);
        float radX   =  std::cos(tipAng);
        float radY   =  std::sin(tipAng);
        D2D1_POINT_2F headTri[3] = {
            { tipX + tanX * 3.6f, tipY + tanY * 3.6f },
            { tipX - tanX * 1.4f + radX * 3.4f, tipY - tanY * 1.4f + radY * 3.4f },
            { tipX - tanX * 1.4f - radX * 3.4f, tipY - tanY * 1.4f - radY * 3.4f }
        };
        FillPoly2D(headTri, 3, iconCol);
    }

    static inline void ProjectAngleToSquareF(float relRad, float cx, float cy, float halfSide,
                                             float& outX, float& outY) {
        float s = std::sin(relRad);
        float c = std::cos(relRad);
        float m = std::max<float>(std::fabs(s), std::fabs(c));
        if (m < 0.0001f) m = 1.0f;
        outX = cx + (s / m) * halfSide;
        outY = cy - (c / m) * halfSide;
    }

    void SetBrushColor(const D2D1_COLOR_F& col) {
        m_pBrush->SetColor(&col);
    }

    bool EnsureFactories(ID2D1Factory* pExternalFactory = nullptr) {
        if (m_initFailed) return false;
        if (!m_pD2dFactory && pExternalFactory) {
            m_pD2dFactory = pExternalFactory;
            m_pD2dFactory->AddRef();
        }
        if (m_pD2dFactory && m_pDWriteFactory) return true;

        if (!m_pD2dFactory) {
            HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory_Local,
                                           nullptr, reinterpret_cast<void**>(&m_pD2dFactory));
            if (FAILED(hr) || !m_pD2dFactory) { m_initFailed = true; return false; }
        }

        if (!m_pDWriteFactory) {
            HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, IID_IDWriteFactory_Local,
                                             reinterpret_cast<IUnknown**>(&m_pDWriteFactory));
            if (FAILED(hr) || !m_pDWriteFactory) { m_initFailed = true; return false; }
        }

        D2D1_STROKE_STYLE_PROPERTIES dotProps{};
        dotProps.startCap   = D2D1_CAP_STYLE_ROUND;
        dotProps.endCap     = D2D1_CAP_STYLE_ROUND;
        dotProps.dashCap    = D2D1_CAP_STYLE_ROUND;
        dotProps.lineJoin   = D2D1_LINE_JOIN_ROUND;
        dotProps.miterLimit = 10.0f;
        dotProps.dashStyle  = D2D1_DASH_STYLE_CUSTOM;
        dotProps.dashOffset = 0.0f;
        const float dashes[2] = { 1.5f, 3.5f };
        m_pD2dFactory->CreateStrokeStyle(&dotProps, dashes, 2, &m_pDotStroke);

        D2D1_STROKE_STYLE_PROPERTIES roundProps{};
        roundProps.startCap   = D2D1_CAP_STYLE_ROUND;
        roundProps.endCap     = D2D1_CAP_STYLE_ROUND;
        roundProps.dashCap    = D2D1_CAP_STYLE_ROUND;
        roundProps.lineJoin   = D2D1_LINE_JOIN_ROUND;
        roundProps.miterLimit = 10.0f;
        roundProps.dashStyle  = D2D1_DASH_STYLE_SOLID;
        m_pD2dFactory->CreateStrokeStyle(&roundProps, nullptr, 0, &m_pRoundStroke);

        auto MakeFmt = [&](const wchar_t* family, DWRITE_FONT_WEIGHT weight, float sz,
                           DWRITE_TEXT_ALIGNMENT align, IDWriteTextFormat** outFmt) {
            if (SUCCEEDED(m_pDWriteFactory->CreateTextFormat(family, nullptr, weight,
                                                             DWRITE_FONT_STYLE_NORMAL,
                                                             DWRITE_FONT_STRETCH_NORMAL,
                                                             sz, L"", outFmt)) && *outFmt) {
                (*outFmt)->SetTextAlignment(align);
                (*outFmt)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                (*outFmt)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        };

        MakeFmt(L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD,      10.5f, DWRITE_TEXT_ALIGNMENT_CENTER,   &m_pFmtCenter);
        MakeFmt(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.0f, DWRITE_TEXT_ALIGNMENT_CENTER,   &m_pFmtFooter);
        MakeFmt(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.0f, DWRITE_TEXT_ALIGNMENT_LEADING,  &m_pFmtLeft);
        MakeFmt(L"Consolas", DWRITE_FONT_WEIGHT_NORMAL,    10.8f, DWRITE_TEXT_ALIGNMENT_TRAILING, &m_pFmtRight);
        MakeFmt(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD,  9.5f, DWRITE_TEXT_ALIGNMENT_LEADING,  &m_pFmtHud);
        MakeFmt(L"Consolas", DWRITE_FONT_WEIGHT_NORMAL,     9.2f, DWRITE_TEXT_ALIGNMENT_TRAILING, &m_pFmtMeterScale);
        MakeFmt(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD,  9.5f, DWRITE_TEXT_ALIGNMENT_CENTER,   &m_pFmtMeterLbl);

        return (m_pFmtCenter && m_pFmtFooter && m_pFmtLeft && m_pFmtRight && m_pFmtHud &&
                m_pFmtMeterScale && m_pFmtMeterLbl);
    }

    bool EnsureDeviceResources(HWND hwnd, int width, int height, float dpi) {
        if (m_pHwndRT && m_pBrush) return true;
        ReleaseDeviceResources();

        D2D1_RENDER_TARGET_PROPERTIES rtProps{};
        rtProps.type                  = D2D1_RENDER_TARGET_TYPE_DEFAULT;
        rtProps.pixelFormat.format    = DXGI_FORMAT_UNKNOWN;
        rtProps.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        rtProps.dpiX                  = dpi;
        rtProps.dpiY                  = dpi;
        rtProps.usage                 = D2D1_RENDER_TARGET_USAGE_NONE;
        rtProps.minLevel              = D2D1_FEATURE_LEVEL_DEFAULT;

        D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps{};
        hwndProps.hwnd           = hwnd;
        hwndProps.pixelSize      = D2D1_SIZE_U{ static_cast<UINT32>(width), static_cast<UINT32>(height) };
        hwndProps.presentOptions = D2D1_PRESENT_OPTIONS_NONE;

        HRESULT hr = m_pD2dFactory->CreateHwndRenderTarget(&rtProps, &hwndProps, &m_pHwndRT);
        if (FAILED(hr) || !m_pHwndRT) return false;

        m_pRT = m_pHwndRT;
        m_dpi = dpi;
        m_pHwndRT->SetDpi(m_dpi, m_dpi);
        m_rtW = width;
        m_rtH = height;

        D2D1_COLOR_F initCol = MakeColor(255, 255, 255, 1.0f);
        hr = m_pHwndRT->CreateSolidColorBrush(&initCol, nullptr, &m_pBrush);
        if (FAILED(hr) || !m_pBrush) {
            ReleaseDeviceResources();
            return false;
        }
        return true;
    }

    void ReleaseDeviceResources() {
        m_pRT = nullptr;
        if (m_pBrush)  { m_pBrush->Release();  m_pBrush = nullptr; }
        if (m_pHwndRT) { m_pHwndRT->Release(); m_pHwndRT = nullptr; }
        m_rtW = 0;
        m_rtH = 0;
    }

    void UpdateObjectPhysics(const VisualizerFrameInput& in, double dt) {
        if (!in.hasJocRoom || in.visObjectCount <= 0) {
            for (int i = 0; i < MAX_VISUAL_OBJECTS; ++i) m_objState[i].Reset();
            return;
        }
        if (!in.isPlaying) return;

        const float smoothAlpha = 1.0f - std::exp(-static_cast<float>(dt) / 0.022f);
        int count = std::min(in.visObjectCount, MAX_VISUAL_OBJECTS);

        for (int i = count; i < MAX_VISUAL_OBJECTS; ++i) m_objState[i].Reset();

        for (int i = 0; i < count; ++i) {
            const VisualObjectSlot& o = in.visObjects[i];
            ObjectVisualState& st = m_objState[i];

            if (!o.valid) {
                st.Reset();
                continue;
            }
            st.displayId = o.id;

            bool isParkedOrigin = (o.level < 0.0f && !in.isAdmNativeRoom && o.x < 0.005f && o.y < 0.005f && o.z < 0.005f);
            st.parked = isParkedOrigin;

            if (isParkedOrigin) {
                st.sx = o.x; st.sy = o.y; st.sz = o.z;
                st.sSize = 0.0f;
                st.prevRawX = o.x; st.prevRawY = o.y; st.prevRawZ = o.z;
                st.initialized = true;
                st.motionActivity = 0.0f;
                st.stationarySec = 2.0;
                st.ClearTrail();
                continue;
            }

            if (!st.initialized) {
                st.sx = o.x; st.sy = o.y; st.sz = o.z;
                st.sSize = o.size;
                st.sLevel = o.level;
                st.prevRawX = o.x; st.prevRawY = o.y; st.prevRawZ = o.z;
                st.initialized = true;
                st.motionActivity = 0.0f;
                st.stationarySec = 1.0;
                st.ClearTrail();
                continue;
            }

            float jx = o.x - st.prevRawX;
            float jy = o.y - st.prevRawY;
            float jz = o.z - st.prevRawZ;
            float rawJump = std::sqrt(jx * jx + jy * jy + jz * jz);
            st.prevRawX = o.x; st.prevRawY = o.y; st.prevRawZ = o.z;

            if (rawJump > 0.38f) {
                st.sx = o.x; st.sy = o.y; st.sz = o.z;
                st.sSize = o.size;
                st.ClearTrail();
                st.PushTrail(st.sx, st.sy, st.sz);
                st.stationarySec = 0.0;
                st.motionActivity = 1.0f;
                continue;
            }

            float oldX = st.sx, oldY = st.sy, oldZ = st.sz;
            st.sx += (o.x - st.sx) * smoothAlpha;
            st.sy += (o.y - st.sy) * smoothAlpha;
            st.sz += (o.z - st.sz) * smoothAlpha;
            st.sSize += (o.size - st.sSize) * smoothAlpha;
            if (o.level >= 0.0f) {
                st.sLevel = (st.sLevel < 0.0f)
                    ? o.level : (st.sLevel + (o.level - st.sLevel) * smoothAlpha);
            } else {
                st.sLevel = -1.0f;
            }

            float dx = st.sx - oldX;
            float dy = st.sy - oldY;
            float dz = st.sz - oldZ;
            float speed = std::sqrt(dx * dx + dy * dy + dz * dz) / std::max<float>(static_cast<float>(dt), 0.004f);

            if (speed > 0.035f) {
                st.stationarySec = 0.0;
                st.motionActivity = std::min<float>(1.0f, st.motionActivity + static_cast<float>(dt) * 8.0f);
            } else {
                st.stationarySec += dt;
                st.motionActivity = std::max<float>(0.0f, st.motionActivity - static_cast<float>(dt) * 2.2f);
            }

            st.sampleAccum += dt;
            if (st.sampleAccum >= 0.024) {
                st.sampleAccum = 0.0;
                if (st.stationarySec < 0.55) {
                    st.PushTrail(st.sx, st.sy, st.sz);
                } else if (st.trailCount > 0) {
                    st.ClearTrail();
                }
            }
        }
    }

    void DrawObjectNode(float cx, float cy, float rad, float z, int id,
                        bool parkedOrigin, float motionActivity, bool showIds,
                        float objSize, float maxSizeRingPx, float audioLevel) {
        if (parkedOrigin) {
            SetBrushColor(MakeColor(65, 86, 78, 0.45f));
            D2D1_ELLIPSE dot{ { cx, cy }, 2.6f, 2.6f };
            m_pRT->FillEllipse(&dot, m_pBrush);
            return;
        }

        const bool hasAudioMeter = (audioLevel >= 0.0f);
        const float energy = hasAudioMeter ? std::clamp(audioLevel, 0.0f, 1.0f) : motionActivity;

        // Anillo de tamano de objeto (<width>/<depth>/<height>) estilo Cubase OBJECT VIEW
        if (objSize > 0.015f && maxSizeRingPx > rad) {
            float sizeR = rad + objSize * (maxSizeRingPx - rad);
            D2D1_ELLIPSE szRing{ { cx, cy }, sizeR, sizeR };
            SetBrushColor(HeightColor(z, (hasAudioMeter ? 0.02f : 0.07f) + 0.09f * energy));
            m_pRT->FillEllipse(&szRing, m_pBrush);
            SetBrushColor(HeightColor(z, (hasAudioMeter ? 0.14f : 0.30f) + 0.40f * energy));
            m_pRT->DrawEllipse(&szRing, m_pBrush, 1.1f, nullptr);
        }

        float presence  = hasAudioMeter ? (0.24f + 0.76f * energy) : (0.52f + 0.48f * motionActivity);
        float haloAlpha = hasAudioMeter ? (0.02f + 0.36f * energy) : (0.14f + 0.24f * motionActivity);

        if (haloAlpha > 0.03f) {
            SetBrushColor(HeightColor(z, haloAlpha));
            D2D1_ELLIPSE halo{ { cx, cy }, rad * (1.35f + 0.45f * energy), rad * (1.35f + 0.45f * energy) };
            m_pRT->FillEllipse(&halo, m_pBrush);
        }

        if (showIds) {
            SetBrushColor(MakeColor(14, 18, 25,
                hasAudioMeter ? (0.45f + 0.48f * energy) : (0.86f * presence + 0.14f)));
            D2D1_ELLIPSE core{ { cx, cy }, rad, rad };
            m_pRT->FillEllipse(&core, m_pBrush);

            SetBrushColor(hasAudioMeter && energy < 0.05f
                ? MakeColor(115, 130, 148, 0.45f) : HeightColor(z, presence));
            m_pRT->DrawEllipse(&core, m_pBrush, 1.25f + 0.85f * energy, nullptr);

            wchar_t lbl[8];
            std::swprintf(lbl, 8, L"%d", id);
            SetBrushColor(MakeColor(238, 245, 252,
                hasAudioMeter ? (0.35f + 0.65f * energy) : (0.72f + 0.28f * motionActivity)));
            D2D1_RECT_F tr{ cx - rad - 3.0f, cy - rad - 1.0f, cx + rad + 3.0f, cy + rad + 1.0f };
            m_pRT->DrawText(lbl, static_cast<UINT32>(std::wcslen(lbl)), m_pFmtCenter, &tr, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
        } else {
            float compactR = std::max<float>(3.4f, rad * 0.62f);
            SetBrushColor(hasAudioMeter && energy < 0.05f
                ? MakeColor(110, 125, 140, 0.35f) : HeightColor(z, 0.35f + 0.65f * presence));
            D2D1_ELLIPSE core{ { cx, cy }, compactR, compactR };
            m_pRT->FillEllipse(&core, m_pBrush);

            if (!hasAudioMeter || energy >= 0.08f) {
                SetBrushColor(MakeColor(245, 252, 255, 0.40f + 0.45f * energy));
                D2D1_ELLIPSE pip{ { cx, cy }, compactR * 0.40f, compactR * 0.40f };
                m_pRT->FillEllipse(&pip, m_pBrush);
            }
        }
    }

    void DrawScene(const D2D1_RECT_F& rcArea, const VisualizerFrameInput& in) {
        static const VisualizerLabels kDefaultLabels{};
        const VisualizerLabels& lbl = in.labels ? *in.labels : kDefaultLabels;

        m_meterButtons.clear();

        float baseX  = rcArea.left;
        float baseY  = rcArea.top;
        float width  = std::max<float>(100.0f, rcArea.right - rcArea.left);
        float height = std::max<float>(80.0f, rcArea.bottom - rcArea.top);

        bool effRoom   = in.hasJocRoom && in.showRoom3D;
        bool effRadar  = in.showRadar;
        bool effMeters = in.showMeters;
        if (!effRoom && !effRadar && !effMeters) effMeters = true;

        // Calcular canales activos primero para adaptar dinamicamente las zonas (5.1..7.1.4)
        std::vector<int> visibleMeters;
        visibleMeters.reserve(14);
        for (int c = 0; c < 12; ++c) {
            if (in.isChannelActiveInProfile(c, in.activeProf, in.rawCh)) {
                visibleMeters.push_back(c);
            }
        }
        visibleMeters.push_back(12);
        visibleMeters.push_back(13);

        int countM = static_cast<int>(visibleMeters.size());
        bool hasHeightMeters = false;
        for (int c : visibleMeters) {
            if (c >= 8 && c <= 11) { hasHeightMeters = true; break; }
        }
        float dbScaleW  = 28.0f;
        float extraGaps = (hasHeightMeters ? 7.0f : 0.0f) + 9.0f;

        D2D1_RECT_F rcRoom3D{ 0, 0, 0, 0 };
        D2D1_RECT_F rcRadar{ 0, 0, 0, 0 };
        D2D1_RECT_F rcMeters{ 0, 0, 0, 0 };

        if (in.portraitLayout) {
            // Disposicion vertical 9:16 apilando las 1, 2 o 3 vistas activas
            float availH = std::max<float>(80.0f, height - 12.0f);
            float padX   = 10.0f;
            float curY   = baseY + 6.0f;
            float sepGap = 10.0f;
            int visCount = (effRoom ? 1 : 0) + (effRadar ? 1 : 0) + (effMeters ? 1 : 0);
            float bodyH  = std::max<float>(60.0f, availH - sepGap * static_cast<float>(std::max<int>(0, visCount - 1)));

            float roomFrac = 0.0f, radarFrac = 0.0f, meterFrac = 0.0f;
            if (effRoom && effRadar && effMeters)       { roomFrac = 0.45f; radarFrac = 0.28f; meterFrac = 0.27f; }
            else if (effRoom && effRadar)               { roomFrac = 0.58f; radarFrac = 0.42f; }
            else if (effRoom && effMeters)              { roomFrac = 0.68f; meterFrac = 0.32f; }
            else if (effRadar && effMeters)             { radarFrac = 0.54f; meterFrac = 0.46f; }
            else if (effRoom)                           { roomFrac = 1.0f; }
            else if (effRadar)                          { radarFrac = 1.0f; }
            else                                        { meterFrac = 1.0f; }

            if (effRoom) {
                float h = bodyH * roomFrac;
                rcRoom3D = { baseX + padX, curY, baseX + width - padX, curY + h };
                curY += h + sepGap;
            }
            if (effRadar) {
                float h = bodyH * radarFrac;
                rcRadar = { baseX + padX, curY, baseX + width - padX, curY + h };
                curY += h + sepGap;
            }
            if (effMeters) {
                float h = bodyH * meterFrac;
                rcMeters = { baseX + padX, curY, baseX + width - padX, curY + h };
            }
        } else {
            // Disposicion horizontal 16:9 / ventana principal adaptable a 1, 2 o 3 vistas
            float topY = baseY + 6.0f;
            float botY = baseY + height - 6.0f;
            float curX = baseX + 8.0f;
            float availW = std::max<float>(80.0f, width - 16.0f);

            if (effRoom && effRadar && effMeters) {
                float desiredPitch  = std::clamp<float>((width >= 1200.0f) ? 28.0f : (width * 0.023f), 19.0f, 29.0f);
                float meterZoneW    = std::clamp<float>(dbScaleW + countM * desiredPitch + extraGaps + 10.0f, 215.0f, width * 0.36f);
                float availSpatialW = std::max<float>(320.0f, width - meterZoneW - 36.0f);
                float radarAvailH   = std::max<float>(80.0f, height - 38.0f);
                float radarW        = std::clamp<float>(radarAvailH + 18.0f, 185.0f, availSpatialW * 0.39f);
                float roomW         = std::max<float>(200.0f, availSpatialW - radarW);
                rcRoom3D = { curX, topY, curX + roomW, botY };
                rcRadar  = { rcRoom3D.right + 12.0f, topY, rcRoom3D.right + 12.0f + radarW, botY };
                rcMeters = { rcRadar.right + 14.0f, topY, baseX + width - 8.0f, botY };
            } else if (effRoom && effRadar) {
                float radarAvailH = std::max<float>(80.0f, height - 38.0f);
                float radarW = std::clamp<float>(radarAvailH + 22.0f, 185.0f, availW * 0.42f);
                float roomW  = std::max<float>(200.0f, availW - radarW - 12.0f);
                rcRoom3D = { curX, topY, curX + roomW, botY };
                rcRadar  = { rcRoom3D.right + 12.0f, topY, baseX + width - 8.0f, botY };
            } else if (effRoom && effMeters) {
                float desiredPitch = std::clamp<float>((width >= 1200.0f) ? 29.0f : (width * 0.024f), 20.0f, 32.0f);
                float meterZoneW   = std::clamp<float>(dbScaleW + countM * desiredPitch + extraGaps + 12.0f, 215.0f, width * 0.36f);
                float roomW        = std::max<float>(220.0f, availW - meterZoneW - 14.0f);
                rcRoom3D = { curX, topY, curX + roomW, botY };
                rcMeters = { rcRoom3D.right + 14.0f, topY, baseX + width - 8.0f, botY };
            } else if (effRadar && effMeters) {
                float radarAvailH = std::max<float>(80.0f, height - 38.0f);
                float radarW      = std::clamp<float>(radarAvailH + 22.0f, 195.0f, width * 0.45f);
                float minMeterW   = std::max<float>(235.0f, dbScaleW + countM * 22.0f + extraGaps + 12.0f);
                if (radarW + minMeterW + 28.0f > width) {
                    radarW = std::max<float>(170.0f, width - minMeterW - 28.0f);
                }
                rcRadar  = { curX, topY, curX + radarW, botY };
                rcMeters = { rcRadar.right + 14.0f, topY, baseX + width - 8.0f, botY };
            } else if (effRoom) {
                rcRoom3D = { curX, topY, baseX + width - 8.0f, botY };
            } else if (effRadar) {
                rcRadar  = { curX, topY, baseX + width - 8.0f, botY };
            } else {
                rcMeters = { curX, topY, baseX + width - 8.0f, botY };
            }
        }

        m_lastHasRoom3D   = effRoom;
        m_lastRoomRectDip = rcRoom3D;

        std::vector<int> roomOrder;
        std::vector<int> radarOrder;
        if (in.hasJocRoom) {
            for (int i = 0; i < MAX_VISUAL_OBJECTS; ++i) {
                if (m_objState[i].initialized) {
                    roomOrder.push_back(i);
                    radarOrder.push_back(i);
                }
            }
            // Radar 2D: objetos en movimiento siempre arriba de los estacionados
            std::sort(radarOrder.begin(), radarOrder.end(), [&](int a, int b) {
                return m_objState[a].motionActivity < m_objState[b].motionActivity;
            });
        }

        // =================================================================
        // ZONA 1: SALA 3D RECTANGULAR INTERACTIVA + OYENTE 3D DIRECCIONAL
        // =================================================================
        if (effRoom) {
            float pad    = 10.0f;
            float availW = std::max<float>(80.0f, (rcRoom3D.right - rcRoom3D.left) - pad * 2.0f);
            float availH = std::max<float>(80.0f, (rcRoom3D.bottom - rcRoom3D.top) - 30.0f);
            float roomFit = std::min<float>(availW * 0.80f, availH * 1.06f);

            RoomCam3D cam{};
            cam.cx      = (rcRoom3D.left + rcRoom3D.right) * 0.5f;
            cam.cy      = (rcRoom3D.top + (rcRoom3D.bottom - 18.0f)) * 0.5f;
            cam.camDist = 4.4f;
            cam.focal   = roomFit * 0.35f * cam.camDist * m_camZoom;
            float yawR  = m_camYawDeg * kDeg2Rad;
            float pitR  = m_camPitchDeg * kDeg2Rad;
            cam.cosY    = std::cos(yawR);
            cam.sinY    = std::sin(yawR);
            cam.cosP    = std::cos(pitR);
            cam.sinP    = std::sin(pitR);

            // Z-sort real por profundidad hacia la camara orbital activa
            std::sort(roomOrder.begin(), roomOrder.end(), [&](int a, int b) {
                float ax = 0.0f, ay = 0.0f, aDepth = 0.0f, aSc = 1.0f;
                float bx = 0.0f, by = 0.0f, bDepth = 0.0f, bSc = 1.0f;
                ProjectRoom3D(cam, m_objState[a].sx, m_objState[a].sy, m_objState[a].sz, ax, ay, aDepth, aSc);
                ProjectRoom3D(cam, m_objState[b].sx, m_objState[b].sy, m_objState[b].sz, bx, by, bDepth, bSc);
                return aDepth > bDepth;
            });

            auto P3D = [&](float x, float y, float z, float& ox, float& oy, float& od, float& os) {
                ProjectRoom3D(cam, x, y, z, ox, oy, od, os);
            };
            auto Pt3D = [&](float x, float y, float z) -> D2D1_POINT_2F {
                float ox = 0.0f, oy = 0.0f, od = 0.0f, os = 1.0f;
                ProjectRoom3D(cam, x, y, z, ox, oy, od, os);
                return D2D1_POINT_2F{ ox, oy };
            };

            // Recorte estricto para que zoom y anillos grandes ADM no invadan paneles vecinos
            D2D1_RECT_F roomClip{ rcRoom3D.left, rcRoom3D.top, rcRoom3D.right, std::max<float>(rcRoom3D.top + 10.0f, rcRoom3D.bottom - 18.0f) };
            m_pRT->PushAxisAlignedClip(&roomClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

            // Caras interiores de la sala rectangular (1 : 0.62 : 1) con culling inteligente:
            // solo se rellenan las paredes al fondo respecto a la camara para dar volumen gris sin tapar objetos
            struct RoomFaceDef {
                float cx, cy, cz;
                float nx, ny, nz;
                float vx[4], vy[4], vz[4];
                int r, g, b;
                float a;
            };
            static const RoomFaceDef kFaces[6] = {
                {  0.0f, -kRoomHalfH,  0.0f,  0.0f,  1.0f,  0.0f, { 0,1,1,0 }, { 0,0,1,1 }, { 0,0,0,0 }, 72, 78, 88, 0.36f }, // 0: Piso
                {  0.0f,  kRoomHalfH,  0.0f,  0.0f, -1.0f,  0.0f, { 0,1,1,0 }, { 0,0,1,1 }, { 1,1,1,1 }, 46, 50, 60, 0.24f }, // 1: Techo
                {  0.0f,  0.0f,        1.0f,  0.0f,  0.0f, -1.0f, { 0,1,1,0 }, { 0,0,0,0 }, { 0,0,1,1 }, 56, 62, 72, 0.34f }, // 2: Frente (y=0)
                {  0.0f,  0.0f,       -1.0f,  0.0f,  0.0f,  1.0f, { 0,1,1,0 }, { 1,1,1,1 }, { 0,0,1,1 }, 48, 53, 62, 0.30f }, // 3: Trasera (y=1)
                { -1.0f,  0.0f,        0.0f,  1.0f,  0.0f,  0.0f, { 0,0,0,0 }, { 0,1,1,0 }, { 0,0,1,1 }, 64, 70, 80, 0.31f }, // 4: Izq (x=0)
                {  1.0f,  0.0f,        0.0f, -1.0f,  0.0f,  0.0f, { 1,1,1,1 }, { 0,1,1,0 }, { 0,0,1,1 }, 52, 57, 66, 0.31f }  // 5: Der (x=1)
            };
            bool faceVisible[6] = { false, false, false, false, false, false };
            struct VisFace { int idx; float zCam; float shade; };
            VisFace visFaces[6];
            int visFaceCount = 0;

            for (int f = 0; f < 6; ++f) {
                float crx = 0.0f, cry = 0.0f, crz = 0.0f;
                float nrx = 0.0f, nry = 0.0f, nrz = 0.0f;
                TransformToCam(cam, kFaces[f].cx, kFaces[f].cy, kFaces[f].cz, crx, cry, crz);
                TransformToCam(cam, kFaces[f].nx, kFaces[f].ny, kFaces[f].nz, nrx, nry, nrz);
                float vx = -crx;
                float vy = -cry;
                float vz = -cam.camDist - crz;
                float dotVal = nrx * vx + nry * vy + nrz * vz;
                if (dotVal > 0.0f) {
                    faceVisible[f] = true;
                    float vLen = std::sqrt(vx * vx + vy * vy + vz * vz);
                    float nDot = (vLen > 0.001f) ? std::clamp(dotVal / vLen, 0.0f, 1.0f) : 0.5f;
                    visFaces[visFaceCount++] = { f, crz, 0.80f + 0.25f * nDot };
                }
            }
            for (int a = 1; a < visFaceCount; ++a) {
                VisFace key = visFaces[a];
                int b = a - 1;
                while (b >= 0 && visFaces[b].zCam < key.zCam) {
                    visFaces[b + 1] = visFaces[b];
                    --b;
                }
                visFaces[b + 1] = key;
            }
            for (int k = 0; k < visFaceCount; ++k) {
                const RoomFaceDef& fd = kFaces[visFaces[k].idx];
                float sh = visFaces[k].shade;
                D2D1_COLOR_F fCol = MakeColor(
                    std::clamp(static_cast<int>(fd.r * sh), 0, 255),
                    std::clamp(static_cast<int>(fd.g * sh), 0, 255),
                    std::clamp(static_cast<int>(fd.b * sh), 0, 255),
                    fd.a);
                FillQuad3D(
                    Pt3D(fd.vx[0], fd.vy[0], fd.vz[0]),
                    Pt3D(fd.vx[1], fd.vy[1], fd.vz[1]),
                    Pt3D(fd.vx[2], fd.vy[2], fd.vz[2]),
                    Pt3D(fd.vx[3], fd.vy[3], fd.vz[3]),
                    fCol);
            }

            // Cuadricula 4x4 en piso y linea media sutil en paredes laterales visibles
            SetBrushColor(MakeColor(115, 128, 148, faceVisible[0] ? 0.34f : 0.18f));
            for (int i = 1; i <= 3; ++i) {
                float f = static_cast<float>(i) * 0.25f;
                m_pRT->DrawLine(Pt3D(f, 0.0f, 0.0f), Pt3D(f, 1.0f, 0.0f), m_pBrush, 0.9f, nullptr);
                m_pRT->DrawLine(Pt3D(0.0f, f, 0.0f), Pt3D(1.0f, f, 0.0f), m_pBrush, 0.9f, nullptr);
            }
            if (faceVisible[4]) {
                SetBrushColor(MakeColor(110, 122, 140, 0.22f));
                m_pRT->DrawLine(Pt3D(0.0f, 0.0f, 0.5f), Pt3D(0.0f, 1.0f, 0.5f), m_pBrush, 0.8f, nullptr);
            }
            if (faceVisible[5]) {
                SetBrushColor(MakeColor(110, 122, 140, 0.22f));
                m_pRT->DrawLine(Pt3D(1.0f, 0.0f, 0.5f), Pt3D(1.0f, 1.0f, 0.5f), m_pBrush, 0.8f, nullptr);
            }

            // Pantalla frontal 3D en pared y = 0 (solida cuando se ve desde dentro, marco sutil desde atras)
            D2D1_POINT_2F s0 = Pt3D(0.18f, 0.0f, 0.82f);
            D2D1_POINT_2F s1 = Pt3D(0.82f, 0.0f, 0.82f);
            D2D1_POINT_2F s2 = Pt3D(0.82f, 0.0f, 0.20f);
            D2D1_POINT_2F s3 = Pt3D(0.18f, 0.0f, 0.20f);
            if (faceVisible[2]) {
                FillQuad3D(s0, s1, s2, s3, MakeColor(36, 44, 56, 0.72f));
                SetBrushColor(MakeColor(96, 114, 140, 0.62f));
                m_pRT->DrawLine(s0, s1, m_pBrush, 1.0f, nullptr);
                m_pRT->DrawLine(s1, s2, m_pBrush, 1.0f, nullptr);
                m_pRT->DrawLine(s2, s3, m_pBrush, 1.0f, nullptr);
                m_pRT->DrawLine(s3, s0, m_pBrush, 1.0f, nullptr);
                SetBrushColor(MakeColor(72, 195, 225, 0.50f));
                m_pRT->DrawLine(s0, s1, m_pBrush, 1.6f, nullptr);
            } else {
                SetBrushColor(MakeColor(95, 115, 140, 0.24f));
                m_pRT->DrawLine(s0, s1, m_pBrush, 0.9f, m_pDotStroke);
                m_pRT->DrawLine(s1, s2, m_pBrush, 0.9f, m_pDotStroke);
                m_pRT->DrawLine(s2, s3, m_pBrush, 0.9f, m_pDotStroke);
                m_pRT->DrawLine(s3, s0, m_pBrush, 0.9f, m_pDotStroke);
            }

            // 12 aristas de la sala rectangular con enfasis en caras interiores visibles
            struct Edge3 { float x1, y1, z1, x2, y2, z2; int kind; int fA, fB; };
            static const Edge3 kCubeEdges[12] = {
                { 0,0,0, 1,0,0, 0, 0, 2 }, { 1,0,0, 1,1,0, 0, 0, 5 }, { 1,1,0, 0,1,0, 0, 0, 3 }, { 0,1,0, 0,0,0, 0, 0, 4 },
                { 0,0,0, 0,0,1, 1, 2, 4 }, { 1,0,0, 1,0,1, 1, 2, 5 }, { 1,1,0, 1,1,1, 1, 3, 5 }, { 0,1,0, 0,1,1, 1, 3, 4 },
                { 0,0,1, 1,0,1, 2, 1, 2 }, { 1,0,1, 1,1,1, 2, 1, 5 }, { 1,1,1, 0,1,1, 2, 1, 3 }, { 0,1,1, 0,0,1, 2, 1, 4 }
            };
            for (const auto& e : kCubeEdges) {
                float xA = 0.0f, yA = 0.0f, dA = 0.0f, sA = 1.0f;
                float xB = 0.0f, yB = 0.0f, dB = 0.0f, sB = 1.0f;
                P3D(e.x1, e.y1, e.z1, xA, yA, dA, sA);
                P3D(e.x2, e.y2, e.z2, xB, yB, dB, sB);
                bool anyFaceVis = faceVisible[e.fA] || faceVisible[e.fB];
                float edgeMul = anyFaceVis ? 1.0f : 0.42f;
                float midD = (dA + dB) * 0.5f;
                float depthFade = std::clamp(1.12f - (midD - (cam.camDist - 1.5f)) * 0.14f, 0.48f, 1.0f) * edgeMul;
                if (e.kind == 2)      SetBrushColor(MakeColor(215, 172, 72, 0.48f * depthFade));
                else if (e.kind == 0) SetBrushColor(MakeColor(126, 144, 168, 0.72f * depthFade));
                else                  SetBrushColor(MakeColor(112, 126, 148, 0.62f * depthFade));
                m_pRT->DrawLine({ xA, yA }, { xB, yB }, m_pBrush, (e.kind == 0) ? 1.15f : 1.0f, nullptr);
            }

            // Etiquetas discretas en esquinas del piso segun perfil activo + cono de mirada en piso
            bool hasBackRoom = (in.activeProf == 4 || in.activeProf == 5 || in.activeProf == 6);
            struct FloorTag { const wchar_t* name; float x, y; };
            const FloorTag floorTags[5] = {
                { L"L", 0.05f, 0.05f }, { L"C", 0.50f, 0.05f }, { L"R", 0.95f, 0.05f },
                { hasBackRoom ? L"Lrs" : L"Ls", 0.06f, hasBackRoom ? 0.94f : 0.78f },
                { hasBackRoom ? L"Rrs" : L"Rs", 0.94f, hasBackRoom ? 0.94f : 0.78f }
            };
            for (const auto& ft : floorTags) {
                D2D1_POINT_2F p = Pt3D(ft.x, ft.y, 0.0f);
                SetBrushColor(MakeColor(168, 182, 202, 0.72f));
                D2D1_RECT_F tr{ p.x - 16.0f, p.y - 8.0f, p.x + 16.0f, p.y + 8.0f };
                m_pRT->DrawText(ft.name, static_cast<UINT32>(std::wcslen(ft.name)), m_pFmtCenter, &tr, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }

            DrawListenerFloorGaze(cam, in.headYaw);

            // Rastros de movimiento en la Sala 3D (antes de los nodos para no tapar etiquetas)
            for (int id : roomOrder) {
                const ObjectVisualState& st = m_objState[id];
                if (st.parked || st.trailCount < 1) continue;

                float prevX = 0.0f, prevY = 0.0f;
                for (int k = 0; k <= st.trailCount; ++k) {
                    float tx = (k < st.trailCount) ? st.GetTrail(k).x : st.sx;
                    float ty = (k < st.trailCount) ? st.GetTrail(k).y : st.sy;
                    float tz = (k < st.trailCount) ? st.GetTrail(k).z : st.sz;
                    float curX = 0.0f, curY = 0.0f, curD = 0.0f, curSc = 1.0f;
                    P3D(tx, ty, tz, curX, curY, curD, curSc);

                    if (k > 0) {
                        float t = static_cast<float>(k) / static_cast<float>(st.trailCount);
                        float alpha = t * t * 0.62f;
                        float strokeW = (0.9f + 2.3f * t) * curSc;
                        SetBrushColor(HeightColor(tz, alpha));
                        m_pRT->DrawLine({ prevX, prevY }, { curX, curY }, m_pBrush, strokeW, m_pRoundStroke);
                    }
                    prevX = curX; prevY = curY;
                }
            }

            // Profundidad del oyente 3D para ordenarlo en Z correctamente frente y detras de los objetos
            float listX = 0.0f, listY = 0.0f, listDepth = cam.camDist, listSc = 1.0f;
            P3D(0.5f, 0.5f, 0.24f, listX, listY, listDepth, listSc);
            bool listenerDrawn = false;

            // Nodos, anclajes al suelo y silueta del oyente en Z-order real
            for (int id : roomOrder) {
                const ObjectVisualState& st = m_objState[id];
                float px = 0.0f, py = 0.0f, pd = 0.0f, sc = 1.0f;
                float fx = 0.0f, fy = 0.0f, fd = 0.0f, fsc = 1.0f;
                P3D(st.sx, st.sy, st.sz, px, py, pd, sc);
                P3D(st.sx, st.sy, 0.0f,  fx, fy, fd, fsc);

                if (!listenerDrawn && pd < listDepth) {
                    DrawListener3D(cam, in.headYaw);
                    listenerDrawn = true;
                }

                if (!st.parked && st.sz > 0.025f) {
                    float dropAlpha = 0.22f + 0.25f * st.motionActivity;
                    SetBrushColor(HeightColor(st.sz, dropAlpha));
                    m_pRT->DrawLine({ px, py }, { fx, fy }, m_pBrush, 1.0f, m_pDotStroke);

                    float flatY = std::max<float>(0.35f, std::fabs(cam.sinP));
                    D2D1_ELLIPSE anchor{ { fx, fy }, 4.2f * fsc, 4.2f * fsc * flatY };
                    m_pRT->DrawEllipse(&anchor, m_pBrush, 1.0f, nullptr);
                }

                float baseRad = (in.showObjectIds ? 8.6f : 6.8f) * sc * std::clamp(0.85f + 0.15f * m_camZoom, 0.75f, 1.15f);
                float rad = std::max<float>(4.8f, baseRad * (0.82f + 0.18f * st.motionActivity));
                DrawObjectNode(px, py, rad, st.sz, st.displayId, st.parked, st.motionActivity, in.showObjectIds,
                               st.sSize, (roomFit * 0.25f) * sc * m_camZoom, st.sLevel);
            }
            if (!listenerDrawn) {
                DrawListener3D(cam, in.headYaw);
            }

            // HUD discreto de angulos de camara y zoom en esquina superior izquierda
            if (!in.broadcastMode) {
                wchar_t hudTxt[48];
                std::swprintf(hudTxt, 48, L"3D  %+.0f\u00B0 / %+.0f\u00B0  %.2fx",
                              m_camYawDeg, m_camPitchDeg, m_camZoom);
                SetBrushColor(MakeColor(168, 186, 210, 0.78f));
                D2D1_RECT_F hudRc{ rcRoom3D.left + 8.0f, rcRoom3D.top + 4.0f, rcRoom3D.right - 8.0f, rcRoom3D.top + 20.0f };
                m_pRT->DrawText(hudTxt, static_cast<UINT32>(std::wcslen(hudTxt)), m_pFmtHud, &hudRc, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }

            m_pRT->PopAxisAlignedClip();

            D2D1_RECT_F lblRoom{ rcRoom3D.left, rcRoom3D.bottom - 18.0f, rcRoom3D.right, rcRoom3D.bottom };
            wchar_t roomTxt[96];
            std::swprintf(roomTxt, 96, L"%ls %ls (%d %ls \u2022 %ls)",
                          lbl.roomPrefix,
                          in.isAdmNativeRoom ? L"ADM" : L"JOC",
                          static_cast<int>(roomOrder.size()),
                          lbl.objShort,
                          in.showObjectIds ? lbl.idsOn : lbl.idsOff);
            SetBrushColor(MakeColor(90, 235, 145, 0.95f));
            m_pRT->DrawText(roomTxt, static_cast<UINT32>(std::wcslen(roomTxt)), m_pFmtFooter, &lblRoom, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

            if (effRadar || effMeters) {
                SetBrushColor(MakeColor(75, 86, 105, 0.85f));
                if (in.portraitLayout) {
                    m_pRT->DrawLine({ rcRoom3D.left + 8.0f, rcRoom3D.bottom + 5.0f },
                                    { rcRoom3D.right - 8.0f, rcRoom3D.bottom + 5.0f }, m_pBrush, 1.0f, nullptr);
                } else {
                    m_pRT->DrawLine({ rcRoom3D.right + 6.0f, baseY + 8.0f },
                                    { rcRoom3D.right + 6.0f, baseY + height - 8.0f }, m_pBrush, 1.0f, nullptr);
                }
            }
        }

        // =================================================================
        // ZONA 2: RADAR 360 CUADRADO (Nomenclatura Atmos + Oyente)
        // =================================================================
        if (effRadar) {
            float cx = (rcRadar.left + rcRadar.right) * 0.5f;
            float cy = (rcRadar.top + rcRadar.bottom) * 0.5f - 8.0f;
            float radarW = rcRadar.right - rcRadar.left;
            float radarH = (rcRadar.bottom - rcRadar.top) - 26.0f;
            float halfSide = std::max<float>(30.0f, std::min<float>(radarW, radarH) * 0.5f - 18.0f);

            D2D1_RECT_F radarClip{ rcRadar.left, rcRadar.top, rcRadar.right, std::max<float>(rcRadar.top + 10.0f, rcRadar.bottom - 18.0f) };
            m_pRT->PushAxisAlignedClip(&radarClip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

            D2D1_RECT_F sqOuter{ cx - halfSide, cy - halfSide, cx + halfSide, cy + halfSide };
            SetBrushColor(MakeColor(16, 18, 24, 1.0f));
            m_pRT->FillRectangle(&sqOuter, m_pBrush);

            // Cuadricula interna
            SetBrushColor(MakeColor(48, 56, 70, 0.65f));
            for (int i = 1; i <= 3; ++i) {
                float t = static_cast<float>(i) * 0.25f;
                float gx = (cx - halfSide) + (halfSide * 2.0f) * t;
                float gy = (cy - halfSide) + (halfSide * 2.0f) * t;
                m_pRT->DrawLine({ gx, cy - halfSide }, { gx, cy + halfSide }, m_pBrush, 1.0f, nullptr);
                m_pRT->DrawLine({ cx - halfSide, gy }, { cx + halfSide, gy }, m_pBrush, 1.0f, nullptr);
            }

            // Marco exterior (cama) y cuadrado interior (techo)
            SetBrushColor(MakeColor(78, 90, 110, 0.90f));
            m_pRT->DrawRectangle(&sqOuter, m_pBrush, 1.0f, nullptr);

            float roofHalf = halfSide * 0.58f;
            D2D1_RECT_F sqRoof{ cx - roofHalf, cy - roofHalf, cx + roofHalf, cy + roofHalf };
            SetBrushColor(MakeColor(62, 74, 92, 0.70f));
            m_pRT->DrawRectangle(&sqRoof, m_pBrush, 1.0f, nullptr);

            // Poligono de altavoces
            bool hasBackBed = (in.activeProf == 4 || in.activeProf == 5 || in.activeProf == 6);
            static const int polyOrder51[5] = { 2, 1, 5, 4, 0 };
            static const int polyOrder71[7] = { 2, 1, 5, 7, 6, 4, 0 };
            const int* orderPtr = hasBackBed ? polyOrder71 : polyOrder51;
            int orderCount = hasBackBed ? 7 : 5;

            SetBrushColor(in.layoutMode == 1 ? MakeColor(70, 155, 235, 0.65f) : MakeColor(80, 165, 130, 0.65f));
            for (int p = 0; p < orderCount; ++p) {
                int chA = orderPtr[p], chB = orderPtr[(p + 1) % orderCount];
                float rA = (in.getSpeakerAngle(chA, in.layoutMode, in.activeProf) - in.headYaw) * kDeg2Rad;
                float rB = (in.getSpeakerAngle(chB, in.layoutMode, in.activeProf) - in.headYaw) * kDeg2Rad;
                float xA, yA, xB, yB;
                ProjectAngleToSquareF(rA, cx, cy, halfSide, xA, yA);
                ProjectAngleToSquareF(rB, cx, cy, halfSide, xB, yB);
                m_pRT->DrawLine({ xA, yA }, { xB, yB }, m_pBrush, 1.1f, m_pDotStroke);
            }

            // Altavoces de cama y techo (nomenclatura Atmos Ltf/Rtf/Ltr/Rtr/Lrs/Rrs)
            static const wchar_t* spkNames[12] = {
                L"L", L"R", L"C", L"LFE", L"Ls", L"Rs", L"Lrs", L"Rrs", L"Ltf", L"Rtf", L"Ltr", L"Rtr"
            };
            for (int c = 0; c < 12; ++c) {
                bool isCeil = (c >= 8 && c <= 11);
                bool chPresent = in.isChannelActiveInProfile(c, in.activeProf, in.rawCh);
                if (!chPresent && isCeil) continue;

                bool chActive = chPresent && !in.muteState[c] && (!in.anySolo || in.soloState[c]);
                float level = chActive ? in.vals[c] : 0.0f;

                float relDeg = (c == 3) ? 0.0f : (in.getSpeakerAngle(c, in.layoutMode, in.activeProf) - in.headYaw);
                float relRad = relDeg * kDeg2Rad;

                float sx = cx, sy = cy;
                if (c == 3) {
                    sx = cx;
                    sy = cy - halfSide * 0.28f;
                } else {
                    ProjectAngleToSquareF(relRad, cx, cy, isCeil ? roofHalf : halfSide, sx, sy);
                }

                if (level > 0.015f) {
                    float beamAlpha = std::clamp(0.28f + level * 0.65f, 0.25f, 0.90f);
                    D2D1_COLOR_F bCol = (c == 3) ? MakeColor(175, 105, 215, beamAlpha)
                                      : (isCeil ? MakeColor(240, 180, 52, beamAlpha)
                                                : MakeColor(48, 195, 130, beamAlpha));
                    SetBrushColor(bCol);
                    m_pRT->DrawLine({ cx, cy }, { sx, sy }, m_pBrush, 1.15f + level * 1.1f, m_pRoundStroke);
                }

                float dotR = 3.8f + std::clamp(level * 4.5f, 0.0f, 4.2f);
                D2D1_COLOR_F dotCol = MakeColor(55, 62, 76, 1.0f);
                if (!chPresent) dotCol = MakeColor(38, 42, 50, 0.9f);
                else if (!chActive) dotCol = MakeColor(135, 48, 48, 0.95f);
                else if (level > 0.015f) {
                    if (c == 3) dotCol = MakeColor(185, 115, 225, 1.0f);
                    else if (isCeil) dotCol = MakeColor(245, 190, 55, 1.0f);
                    else if (c >= 6) dotCol = MakeColor(55, 190, 245, 1.0f);
                    else dotCol = MakeColor(46, 215, 120, 1.0f);
                }

                D2D1_ELLIPSE spkDot{ { sx, sy }, dotR, dotR };
                SetBrushColor(dotCol);
                m_pRT->FillEllipse(&spkDot, m_pBrush);
                SetBrushColor(MakeColor(100, 114, 136, 0.7f));
                m_pRT->DrawEllipse(&spkDot, m_pBrush, 0.9f, nullptr);

                float tx = sx, ty = sy;
                if (c == 3) {
                    tx = sx; ty = sy - 12.0f;
                } else {
                    float lblHalf = isCeil ? (roofHalf - 13.0f) : (halfSide + 12.0f);
                    ProjectAngleToSquareF(relRad, cx, cy, lblHalf, tx, ty);
                }
                SetBrushColor(chActive ? (isCeil ? MakeColor(250, 210, 100, 0.92f) : MakeColor(205, 215, 230, 0.92f))
                                       : MakeColor(100, 108, 120, 0.80f));
                D2D1_RECT_F tr{ tx - 18.0f, ty - 7.0f, tx + 18.0f, ty + 7.0f };
                m_pRT->DrawText(spkNames[c], static_cast<UINT32>(std::wcslen(spkNames[c])), m_pFmtCenter, &tr, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
            }

            // Rastros y nodos OAMD superpuestos en el radar cuadrado (rotados con headYaw)
            if (in.hasJocRoom) {
                float yawRad = -in.headYaw * kDeg2Rad;
                float cosY = std::cos(yawRad);
                float sinY = std::sin(yawRad);

                auto ProjectObjRadar = [&](float ox, float oy, float& rxOut, float& ryOut) {
                    float dx = (ox - 0.5f) * 2.0f;
                    float dy = (oy - 0.5f) * 2.0f;
                    float rx = std::clamp(dx * cosY - dy * sinY, -1.0f, 1.0f);
                    float ry = std::clamp(dx * sinY + dy * cosY, -1.0f, 1.0f);
                    rxOut = cx + rx * halfSide;
                    ryOut = cy + ry * halfSide;
                };

                // Rastros en radar
                for (int id : radarOrder) {
                    const ObjectVisualState& st = m_objState[id];
                    if (st.parked || st.trailCount < 1) continue;

                    float prevX = 0.0f, prevY = 0.0f;
                    for (int k = 0; k <= st.trailCount; ++k) {
                        float tx = (k < st.trailCount) ? st.GetTrail(k).x : st.sx;
                        float ty = (k < st.trailCount) ? st.GetTrail(k).y : st.sy;
                        float tz = (k < st.trailCount) ? st.GetTrail(k).z : st.sz;
                        float curX = 0.0f, curY = 0.0f;
                        ProjectObjRadar(tx, ty, curX, curY);

                        if (k > 0) {
                            float t = static_cast<float>(k) / static_cast<float>(st.trailCount);
                            SetBrushColor(HeightColor(tz, t * t * 0.55f));
                            m_pRT->DrawLine({ prevX, prevY }, { curX, curY }, m_pBrush, 0.9f + 1.9f * t, m_pRoundStroke);
                        }
                        prevX = curX; prevY = curY;
                    }
                }

                // Nodos en radar
                for (int id : radarOrder) {
                    const ObjectVisualState& st = m_objState[id];
                    float ox = 0.0f, oy = 0.0f;
                    ProjectObjRadar(st.sx, st.sy, ox, oy);
                    float rad = in.showObjectIds ? (5.4f + 1.4f * st.motionActivity) : (4.8f + 1.2f * st.motionActivity);
                    DrawObjectNode(ox, oy, rad, st.sz, st.displayId, st.parked, st.motionActivity, in.showObjectIds,
                                   st.sSize, halfSide * 0.48f, st.sLevel);
                }
            }

            // Oyente en el centro del radar con flecha frontal inequivoca
            D2D1_ELLIPSE headHalo{ { cx, cy }, 8.5f, 8.5f };
            SetBrushColor(MakeColor(241, 196, 15, 0.20f));
            m_pRT->FillEllipse(&headHalo, m_pBrush);
            D2D1_POINT_2F radarNose[3] = { { cx, cy - 11.0f }, { cx - 4.2f, cy - 3.5f }, { cx + 4.2f, cy - 3.5f } };
            FillPoly2D(radarNose, 3, MakeColor(245, 206, 65, 0.92f));
            D2D1_ELLIPSE headCore{ { cx, cy }, 4.6f, 4.6f };
            SetBrushColor(MakeColor(241, 196, 15, 1.0f));
            m_pRT->FillEllipse(&headCore, m_pBrush);

            m_pRT->PopAxisAlignedClip();

            // Etiqueta inferior del radar
            D2D1_RECT_F lblRadar{ rcRadar.left, rcRadar.bottom - 18.0f, rcRadar.right, rcRadar.bottom };
            wchar_t fTxt[80] = L"";
            if (in.bypassVirtualization) {
                SetBrushColor(MakeColor(245, 185, 65, 1.0f));
                std::swprintf(fTxt, 80, L"%ls", lbl.modeRaw);
            } else if (in.spatialAudioActive) {
                SetBrushColor(MakeColor(80, 235, 150, 1.0f));
                std::swprintf(fTxt, 80, L"%ls (%ls)", lbl.modeSpatial, in.getProfileDisplayName(in.activeProf));
            } else if (in.useWindowsSpatializer && in.activeBusCh == 8) {
                SetBrushColor(MakeColor(80, 235, 150, 1.0f));
                std::swprintf(fTxt, 80, L"%ls (%ls)", lbl.modeWinMulti, in.getProfileDisplayName(in.activeProf));
            } else {
                SetBrushColor(MakeColor(115, 195, 255, 1.0f));
                std::swprintf(fTxt, 80, L"%ls (%ls)", lbl.modeBinaural, in.getProfileDisplayName(in.activeProf));
            }
            m_pRT->DrawText(fTxt, static_cast<UINT32>(std::wcslen(fTxt)), m_pFmtFooter, &lblRadar, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

            if (effMeters) {
                SetBrushColor(MakeColor(75, 86, 105, 0.85f));
                if (in.portraitLayout) {
                    m_pRT->DrawLine({ rcRadar.left + 8.0f, rcRadar.bottom + 5.0f },
                                    { rcRadar.right - 8.0f, rcRadar.bottom + 5.0f }, m_pBrush, 1.0f, nullptr);
                } else {
                    m_pRT->DrawLine({ rcRadar.right + 6.0f, baseY + 8.0f },
                                    { rcRadar.right + 6.0f, baseY + height - 8.0f }, m_pBrush, 1.0f, nullptr);
                }
            }
        }

        // =================================================================
        // ZONA 3: MEDIDORES DE NIVEL ADAPTATIVOS (VERTICAL EN ATMOS / HORIZONTAL EN EXPANSION)
        // =================================================================
        if (effMeters) {
            static const wchar_t* kShortMeterNames[14] = {
                L"L", L"R", L"C", L"LFE", L"Ls", L"Rs",
                L"Lrs", L"Rrs", L"Ltf", L"Rtf", L"Ltr", L"Rtr",
                L"OutL", L"OutR"
            };
            struct LevelBand { float lo, hi; int r, g, b; };
            static const LevelBand kBands[4] = {
                { 0.000f, 0.700f, 118, 224,  78 }, // -60 .. -18 dB (Verde)
                { 0.700f, 0.900f, 248, 232,  72 }, // -18 ..  -6 dB (Amarillo)
                { 0.900f, 0.983f, 235, 148,  56 }, //  -6 ..  -1 dB (Naranja)
                { 0.983f, 1.000f, 232,  68,  56 }  //  -1 ..   0 dB (Rojo clip)
            };

            bool anyOverride = in.anySolo;
            if (!anyOverride) {
                for (int c = 0; c < 12; ++c) {
                    if (in.muteState[c]) { anyOverride = true; break; }
                }
            }

            float meterZoneLeft  = rcMeters.left;
            float meterZoneRight = std::max<float>(meterZoneLeft + 140.0f, rcMeters.right);
            float meterZoneTop   = rcMeters.top;
            float meterZoneBot   = std::max<float>(meterZoneTop + 60.0f, rcMeters.bottom);
            float meterAreaW     = meterZoneRight - meterZoneLeft;
            float meterAreaH     = meterZoneBot - meterZoneTop;
            bool useVerticalMeters = in.portraitLayout
                ? (effRoom || effRadar || meterAreaW < 500.0f)
                : (effRoom || (meterAreaW < 440.0f) || (meterAreaW < meterAreaH * 1.25f));

            if (useVerticalMeters) {
                float maxPitch   = in.portraitLayout ? 64.0f : 38.0f;
                float colsAvailW = std::max<float>(80.0f, meterAreaW - dbScaleW - extraGaps);
                float colPitch   = std::clamp<float>(colsAvailW / static_cast<float>(std::max<int>(1, countM)), 18.0f, maxPitch);
                float barW       = std::clamp<float>(colPitch * 0.54f, 8.0f, in.portraitLayout ? 26.0f : 18.0f);
                float btnW       = std::clamp<float>(colPitch - 3.0f, 15.0f, 26.0f);

                float topPkH    = (meterAreaH >= 150.0f) ? 14.0f : 0.0f;
                float btnH      = in.broadcastMode ? 0.0f : std::clamp<float>(meterAreaH * 0.070f, 15.0f, 21.0f);
                float btnGap    = in.broadcastMode ? 0.0f : 3.5f;
                float lblH      = 15.0f;

                float mTop      = meterZoneBot - btnH;
                float sTop      = mTop - btnGap - btnH;
                float lblTop    = (in.broadcastMode ? meterZoneBot : (sTop - 3.0f)) - lblH;
                float barTop    = meterZoneTop + topPkH + 2.0f;
                float barBottom = std::max<float>(barTop + 28.0f, lblTop - 4.0f);
                float barH      = barBottom - barTop;

                float totalColsW = countM * colPitch + extraGaps;
                float colsStartX = meterZoneLeft + dbScaleW;
                if (in.portraitLayout && totalColsW + dbScaleW < meterAreaW) {
                    colsStartX = meterZoneLeft + (meterAreaW - totalColsW + dbScaleW) * 0.5f;
                }
                float scaleLeft = colsStartX - dbScaleW;

                // Escala dB a la izquierda + lineas horizontales sutiles
                static const int kFullTicks[10]  = { 0, -5, -10, -15, -20, -25, -30, -40, -50, -60 };
                static const int kShortTicks[7]  = { 0, -10, -20, -30, -40, -50, -60 };
                const int* tickPtr   = (barH >= 145.0f) ? kFullTicks : kShortTicks;
                int        tickCount = (barH >= 145.0f) ? 10 : 7;

                for (int t = 0; t < tickCount; ++t) {
                    int tDb = tickPtr[t];
                    float yTick = barBottom - (static_cast<float>(tDb + 60) / 60.0f) * barH;
                    wchar_t tStr[8];
                    std::swprintf(tStr, 8, L"%d", tDb);
                    SetBrushColor(MakeColor(148, 158, 174, 0.90f));
                    D2D1_RECT_F sRc{ scaleLeft - 2.0f, yTick - 7.0f, colsStartX - 4.0f, yTick + 7.0f };
                    m_pRT->DrawText(tStr, static_cast<UINT32>(std::wcslen(tStr)), m_pFmtMeterScale, &sRc, m_pBrush,
                                    D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                    SetBrushColor(MakeColor(255, 255, 255, 0.06f));
                    m_pRT->DrawLine({ colsStartX, yTick }, { colsStartX + totalColsW - 2.0f, yTick }, m_pBrush, 0.7f, nullptr);
                }

                float curX = colsStartX;
                bool drewHeightSep = false;
                bool drewOutSep    = false;
                float outPairLeft  = 0.0f;
                float outPairRight = 0.0f;
                float sepBotY = in.broadcastMode ? (lblTop + lblH) : (mTop + btnH);

                for (int idx = 0; idx < countM; ++idx) {
                    int i = visibleMeters[idx];
                    if (!drewHeightSep && i >= 8 && i <= 11) {
                        SetBrushColor(MakeColor(90, 102, 122, 0.55f));
                        m_pRT->DrawLine({ curX + 2.5f, barTop }, { curX + 2.5f, sepBotY }, m_pBrush, 1.0f, nullptr);
                        curX += 7.0f;
                        drewHeightSep = true;
                    }
                    if (!drewOutSep && i >= 12) {
                        SetBrushColor(MakeColor(90, 102, 122, 0.65f));
                        m_pRT->DrawLine({ curX + 3.5f, barTop }, { curX + 3.5f, sepBotY }, m_pBrush, 1.0f, nullptr);
                        curX += 9.0f;
                        drewOutSep = true;
                    }

                    if (i == 12) outPairLeft  = curX;
                    if (i == 13) outPairRight = curX + colPitch;

                    float colCenter = curX + colPitch * 0.5f;
                    float barLeft   = colCenter - barW * 0.5f;
                    float barRight  = colCenter + barW * 0.5f;
                    bool isMuted    = (i < 12) && !(!in.muteState[i] && (!in.anySolo || in.soloState[i]));

                    float lin  = in.vals[i];
                    float pk   = in.peakHold[i];
                    float db   = (lin > 0.0001f) ? (20.0f * std::log10(lin)) : -60.0f;
                    float pkDb = (pk  > 0.0001f) ? (20.0f * std::log10(pk))  : -60.0f;

                    float norm   = std::clamp<float>((db + 60.0f) / 60.0f, 0.0f, 1.0f);
                    float pkNorm = std::clamp<float>((pkDb + 60.0f) / 60.0f, 0.0f, 1.0f);

                    if (topPkH > 0.0f) {
                        wchar_t pkStr[12];
                        if (pkDb <= -59.5f) {
                            std::swprintf(pkStr, 12, L"-");
                            SetBrushColor(MakeColor(100, 110, 126, 0.70f));
                        } else {
                            int pkInt = static_cast<int>(std::lround(std::clamp(pkDb, -60.0f, 0.0f)));
                            std::swprintf(pkStr, 12, L"%d", pkInt);
                            if (pkDb > -1.0f)      SetBrushColor(MakeColor(255, 92, 82, 0.98f));
                            else if (pkDb > -6.0f) SetBrushColor(MakeColor(248, 212, 78, 0.95f));
                            else                   SetBrushColor(MakeColor(168, 178, 194, 0.85f));
                        }
                        D2D1_RECT_F pkRc{ curX - 2.0f, meterZoneTop, curX + colPitch + 2.0f, meterZoneTop + topPkH };
                        m_pRT->DrawText(pkStr, static_cast<UINT32>(std::wcslen(pkStr)), m_pFmtMeterLbl, &pkRc, m_pBrush,
                                        D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                    }

                    D2D1_ROUNDED_RECT trackRr{ { barLeft, barTop, barRight, barBottom }, 2.0f, 2.0f };
                    SetBrushColor(MakeColor(32, 36, 44, 0.95f));
                    m_pRT->FillRoundedRectangle(&trackRr, m_pBrush);

                    if (norm > 0.005f) {
                        if (isMuted) {
                            float fillTop = barBottom - norm * barH;
                            D2D1_RECT_F mRect{ barLeft + 0.5f, fillTop, barRight - 0.5f, barBottom };
                            SetBrushColor(MakeColor(82, 88, 100, 0.55f));
                            m_pRT->FillRectangle(&mRect, m_pBrush);
                        } else {
                            for (const auto& bd : kBands) {
                                if (norm <= bd.lo) break;
                                float topN = std::min<float>(norm, bd.hi);
                                float yLo  = barBottom - bd.lo * barH;
                                float yHi  = barBottom - topN * barH;
                                if (yLo - yHi >= 0.5f) {
                                    D2D1_RECT_F segRc{ barLeft + 0.5f, yHi, barRight - 0.5f, yLo };
                                    SetBrushColor(MakeColor(bd.r, bd.g, bd.b, 0.98f));
                                    m_pRT->FillRectangle(&segRc, m_pBrush);
                                }
                            }
                        }
                    }

                    float pkY = barBottom - pkNorm * barH;
                    if (pkNorm > 0.015f) {
                        SetBrushColor((pkDb > -1.0f) ? MakeColor(255, 84, 78, 1.0f) : MakeColor(236, 242, 250, 0.92f));
                        m_pRT->DrawLine({ barLeft, pkY }, { barRight, pkY }, m_pBrush, 1.8f, nullptr);
                    }

                    if (i >= 12)       SetBrushColor(MakeColor(105, 210, 255, 0.98f));
                    else if (isMuted)  SetBrushColor(MakeColor(100, 108, 120, 0.85f));
                    else if (i >= 8)   SetBrushColor(MakeColor(246, 202, 88, 0.98f));
                    else               SetBrushColor(MakeColor(218, 226, 238, 0.96f));

                    D2D1_RECT_F lblRc{ curX - 2.0f, lblTop, curX + colPitch + 2.0f, lblTop + lblH };
                    m_pRT->DrawText(kShortMeterNames[i], static_cast<UINT32>(std::wcslen(kShortMeterNames[i])),
                                    m_pFmtMeterLbl, &lblRc, m_pBrush,
                                    D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

                    if (!in.broadcastMode && i < 12) {
                        D2D1_RECT_F rcS{ colCenter - btnW * 0.5f, sTop, colCenter + btnW * 0.5f, sTop + btnH };
                        D2D1_RECT_F rcM{ colCenter - btnW * 0.5f, mTop, colCenter + btnW * 0.5f, mTop + btnH };
                        DrawSoloMuteButton(rcS, MeterControlKind::Solo, i, in.soloState[i]);
                        DrawSoloMuteButton(rcM, MeterControlKind::Mute, i, in.muteState[i]);
                    }

                    curX += colPitch;
                }

                if (!in.broadcastMode && outPairRight > outPairLeft) {
                    float rstCx = (outPairLeft + outPairRight) * 0.5f;
                    float rstCy = (sTop + (mTop + btnH)) * 0.5f;
                    float rstW  = std::min<float>(38.0f, std::max<float>(24.0f, (outPairRight - outPairLeft) - 6.0f));
                    float rstH  = std::min<float>(34.0f, (mTop + btnH) - sTop);
                    D2D1_RECT_F rcRst{ rstCx - rstW * 0.5f, rstCy - rstH * 0.5f, rstCx + rstW * 0.5f, rstCy + rstH * 0.5f };
                    DrawResetButton(rcRst, anyOverride);
                }
            } else {
                // Modo horizontal expandido (sin Atmos o vista dedicada de medidores)
                float rulerH  = (meterAreaH >= 180.0f) ? 14.0f : 0.0f;
                float availH  = std::max<float>(60.0f, meterAreaH - rulerH - 4.0f);
                float rowH    = std::clamp<float>(availH / static_cast<float>(std::max<int>(1, countM)), 16.0f, 30.0f);
                float startY  = meterZoneTop + rulerH + std::max<float>(0.0f, (availH - rowH * countM) * 0.5f);

                bool useShortLbls = (meterAreaW < 520.0f);
                float lblColW = useShortLbls
                    ? std::clamp<float>(meterAreaW * 0.11f, 44.0f, 64.0f)
                    : std::clamp<float>(meterAreaW * 0.18f, 122.0f, 168.0f);
                float smBtnH  = std::clamp<float>(rowH - 3.0f, 13.0f, 20.0f);
                float smBtnW  = std::clamp<float>(smBtnH + 3.0f, 17.0f, 23.0f);
                float smGap   = 3.0f;
                float smAreaX = meterZoneLeft + lblColW + 4.0f;
                float smAreaW = in.broadcastMode ? 0.0f : (smBtnW * 2.0f + smGap);
                float barX    = smAreaX + smAreaW + (in.broadcastMode ? 4.0f : 8.0f);
                float dbColW  = std::clamp<float>(meterAreaW * 0.17f, 114.0f, 136.0f);
                float barMaxW = std::max<float>(80.0f, meterZoneRight - barX - dbColW);
                float endY    = startY + rowH * countM;

                // Regla superior de escala dB y lineas verticales tenues
                static const int kHRulerFull[9]  = { -60, -50, -40, -30, -20, -15, -10, -5, 0 };
                static const int kHRulerShort[7] = { -60, -50, -40, -30, -20, -10, 0 };
                const int* rTicks = (barMaxW >= 340.0f) ? kHRulerFull : kHRulerShort;
                int        rCount = (barMaxW >= 340.0f) ? 9 : 7;
                for (int t = 0; t < rCount; ++t) {
                    int tDb = rTicks[t];
                    float gx = barX + (static_cast<float>(tDb + 60) / 60.0f) * barMaxW;
                    SetBrushColor(MakeColor(255, 255, 255, 0.06f));
                    m_pRT->DrawLine({ gx, startY }, { gx, endY }, m_pBrush, 0.7f, nullptr);
                    if (rulerH > 0.0f) {
                        wchar_t rStr[8];
                        std::swprintf(rStr, 8, L"%d", tDb);
                        SetBrushColor(MakeColor(148, 158, 174, 0.88f));
                        D2D1_RECT_F rRc{ gx - 14.0f, meterZoneTop, gx + 14.0f, meterZoneTop + rulerH };
                        m_pRT->DrawText(rStr, static_cast<UINT32>(std::wcslen(rStr)), m_pFmtMeterLbl, &rRc, m_pBrush,
                                        D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                    }
                }

                bool drewHeightSepH = false;
                bool drewOutSepH    = false;
                float outLY = 0.0f, outRY = 0.0f;
                int outLIdx = -1, outRIdx = -1;

                for (int idx = 0; idx < countM; ++idx) {
                    int i   = visibleMeters[idx];
                    float y = startY + idx * rowH;

                    if (!drewHeightSepH && i >= 8 && i <= 11) {
                        SetBrushColor(MakeColor(90, 102, 122, 0.50f));
                        m_pRT->DrawLine({ meterZoneLeft, y }, { meterZoneRight, y }, m_pBrush, 0.9f, nullptr);
                        drewHeightSepH = true;
                    }
                    if (!drewOutSepH && i >= 12) {
                        SetBrushColor(MakeColor(90, 102, 122, 0.65f));
                        m_pRT->DrawLine({ meterZoneLeft, y }, { meterZoneRight, y }, m_pBrush, 1.0f, nullptr);
                        drewOutSepH = true;
                    }
                    if (i == 12) { outLIdx = idx; outLY = y; }
                    if (i == 13) { outRIdx = idx; outRY = y; }

                    bool isMuted = (i < 12) && !(!in.muteState[i] && (!in.anySolo || in.soloState[i]));
                    if (i >= 12)       SetBrushColor(MakeColor(105, 210, 255, 0.98f));
                    else if (isMuted)  SetBrushColor(MakeColor(100, 108, 120, 0.85f));
                    else if (i >= 8)   SetBrushColor(MakeColor(246, 202, 88, 0.98f));
                    else               SetBrushColor(MakeColor(218, 226, 238, 0.96f));

                    const wchar_t* rowLabel = useShortLbls ? kShortMeterNames[i] : lbl.meterNames[i];
                    D2D1_RECT_F txtRc{ meterZoneLeft, y, meterZoneLeft + lblColW, y + rowH };
                    m_pRT->DrawText(rowLabel, static_cast<UINT32>(std::wcslen(rowLabel)), m_pFmtLeft, &txtRc, m_pBrush,
                                    D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

                    if (!in.broadcastMode && i < 12) {
                        float btnTop = y + (rowH - smBtnH) * 0.5f;
                        D2D1_RECT_F rcS{ smAreaX, btnTop, smAreaX + smBtnW, btnTop + smBtnH };
                        D2D1_RECT_F rcM{ smAreaX + smBtnW + smGap, btnTop, smAreaX + smBtnW * 2.0f + smGap, btnTop + smBtnH };
                        DrawSoloMuteButton(rcS, MeterControlKind::Solo, i, in.soloState[i]);
                        DrawSoloMuteButton(rcM, MeterControlKind::Mute, i, in.muteState[i]);
                    }

                    float lin  = in.vals[i];
                    float pk   = in.peakHold[i];
                    float db   = (lin > 0.0001f) ? (20.0f * std::log10(lin)) : -60.0f;
                    float pkDb = (pk  > 0.0001f) ? (20.0f * std::log10(pk))  : -60.0f;

                    float norm   = std::clamp<float>((db + 60.0f) / 60.0f, 0.0f, 1.0f);
                    float pkNorm = std::clamp<float>((pkDb + 60.0f) / 60.0f, 0.0f, 1.0f);

                    float vPad = (rowH >= 18.0f) ? 3.0f : 2.0f;
                    D2D1_ROUNDED_RECT trackRr{ { barX, y + vPad, barX + barMaxW, y + rowH - vPad }, 2.5f, 2.5f };
                    SetBrushColor(MakeColor(32, 36, 44, 0.95f));
                    m_pRT->FillRoundedRectangle(&trackRr, m_pBrush);

                    if (norm > 0.005f) {
                        if (isMuted) {
                            D2D1_RECT_F mRect{ barX, y + vPad + 0.5f, barX + norm * barMaxW, y + rowH - vPad - 0.5f };
                            SetBrushColor(MakeColor(82, 88, 100, 0.55f));
                            m_pRT->FillRectangle(&mRect, m_pBrush);
                        } else {
                            for (const auto& bd : kBands) {
                                if (norm <= bd.lo) break;
                                float hiN = std::min<float>(norm, bd.hi);
                                float xLo = barX + bd.lo * barMaxW;
                                float xHi = barX + hiN * barMaxW;
                                if (xHi - xLo >= 0.5f) {
                                    D2D1_RECT_F segRc{ xLo, y + vPad + 0.5f, xHi, y + rowH - vPad - 0.5f };
                                    SetBrushColor(MakeColor(bd.r, bd.g, bd.b, 0.98f));
                                    m_pRT->FillRectangle(&segRc, m_pBrush);
                                }
                            }
                        }
                    }

                    float pkX = barX + pkNorm * barMaxW;
                    if (pkNorm > 0.015f) {
                        SetBrushColor((pkDb > -1.0f) ? MakeColor(255, 84, 78, 1.0f) : MakeColor(236, 242, 250, 0.92f));
                        m_pRT->DrawLine({ pkX, y + 1.5f }, { pkX, y + rowH - 1.5f }, m_pBrush, 1.8f, nullptr);
                    }

                    wchar_t dbText[64];
                    if (db <= -59.5f && pkDb <= -59.5f) std::swprintf(dbText, 64, L"-inf dB");
                    else std::swprintf(dbText, 64, L"%+5.1f dB (Pk %+4.1f)", std::max<float>(-60.0f, db), std::max<float>(-60.0f, pkDb));

                    D2D1_RECT_F dbRc{ barX + barMaxW + 6.0f, y, meterZoneRight, y + rowH };
                    SetBrushColor(MakeColor(175, 185, 198, 0.95f));
                    m_pRT->DrawText(dbText, static_cast<UINT32>(std::wcslen(dbText)), m_pFmtRight, &dbRc, m_pBrush,
                                    D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                }

                if (!in.broadcastMode && outLIdx >= 0 && outRIdx >= 0) {
                    float spanTop = outLY + 2.0f;
                    float spanBot = outRY + rowH - 2.0f;
                    float rstW    = std::min<float>(smAreaW, 42.0f);
                    float rstH    = std::min<float>(32.0f, std::max<float>(16.0f, spanBot - spanTop));
                    float rstCx   = smAreaX + smAreaW * 0.5f;
                    float rstCy   = (spanTop + spanBot) * 0.5f;
                    D2D1_RECT_F rcRst{ rstCx - rstW * 0.5f, rstCy - rstH * 0.5f, rstCx + rstW * 0.5f, rstCy + rstH * 0.5f };
                    DrawResetButton(rcRst, anyOverride);
                }
            }
        }
    }

    ID2D1Factory*           m_pD2dFactory = nullptr;
    IDWriteFactory*         m_pDWriteFactory = nullptr;
    ID2D1HwndRenderTarget*  m_pHwndRT = nullptr;
    ID2D1RenderTarget*      m_pRT = nullptr;
    ID2D1SolidColorBrush*   m_pBrush = nullptr;
    ID2D1StrokeStyle*       m_pDotStroke = nullptr;
    ID2D1StrokeStyle*       m_pRoundStroke = nullptr;
    IDWriteTextFormat*      m_pFmtCenter = nullptr;
    IDWriteTextFormat*      m_pFmtFooter = nullptr;
    IDWriteTextFormat*      m_pFmtLeft = nullptr;
    IDWriteTextFormat*      m_pFmtRight = nullptr;
    IDWriteTextFormat*      m_pFmtHud = nullptr;
    IDWriteTextFormat*      m_pFmtMeterScale = nullptr;
    IDWriteTextFormat*      m_pFmtMeterLbl = nullptr;

    std::vector<MeterButtonRect> m_meterButtons;
    MeterHitResult               m_hoverMeter{};

    float    m_camYawDeg     = -22.0f;
    float    m_camPitchDeg   =  18.0f;
    float    m_camZoom       =  1.0f;
    float    m_targetYawDeg  = -22.0f;
    float    m_targetPitchDeg=  18.0f;
    float    m_targetZoom    =  1.0f;
    bool     m_camAnimating  = false;
    bool     m_lastHasRoom3D = false;
    D2D1_RECT_F m_lastRoomRectDip{ 0.0f, 0.0f, 0.0f, 0.0f };

    bool     m_initFailed = false;
    int      m_rtW = 0;
    int      m_rtH = 0;
    float    m_dpi = 96.0f;

    double   m_qpcFreq = 10000000.0;
    int64_t  m_lastFrameQpc = 0;
    int64_t  m_lastAudioAnchorQpc = 0;
    uint64_t m_lastAudioFrame = 0;
    bool     m_hasAudioAnchor = false;

    ObjectVisualState m_objState[MAX_VISUAL_OBJECTS];
};