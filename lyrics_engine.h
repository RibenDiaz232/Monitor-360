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
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#ifndef D2DERR_RECREATE_TARGET
#define D2DERR_RECREATE_TARGET ((HRESULT)0x8899000CL)
#endif

// ============================================================================
// lyrics_engine.h - Lector .lrc / tags embebidos / texto plano + DirectWrite
// Soporte completo UTF-8 / UTF-16 / CJK (coreano, japones, espanol, ingles)
// ============================================================================

static const IID IID_ID2D1Factory_Lyr   = { 0x06152247, 0x6F50, 0x465A, { 0x92, 0x45, 0x11, 0x8B, 0xFD, 0x3B, 0x60, 0x07 } };
static const IID IID_IDWriteFactory_Lyr = { 0xB859EE5A, 0xD838, 0x4B5B, { 0xA2, 0xE8, 0x1A, 0xDC, 0x7D, 0x93, 0xDB, 0x48 } };

enum class LyricsSourceKind : int {
    None = 0,
    SidecarLrc = 1,
    Embedded = 2,
    PlainText = 3,
    CustomLrc = 4
};

struct LyricsLine {
    double       timeSec = -1.0;
    std::wstring text;
    bool         isEmptySpacer = false;
};

namespace LyricsInternal {

inline std::wstring TrimWide(const std::wstring& s) {
    size_t first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    size_t last = s.find_last_not_of(L" \t\r\n");
    return s.substr(first, last - first + 1);
}

inline std::wstring StripInlineEnhancedTags(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == L'<') {
            size_t close = s.find(L'>', i + 1);
            if (close != std::wstring::npos && (close - i) <= 16) {
                bool looksLikeTime = true;
                bool hasColon = false;
                for (size_t k = i + 1; k < close; ++k) {
                    wchar_t ch = s[k];
                    if (ch == L':') hasColon = true;
                    else if (!((ch >= L'0' && ch <= L'9') || ch == L'.')) {
                        looksLikeTime = false;
                        break;
                    }
                }
                if (looksLikeTime && hasColon) {
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(s[i]);
        ++i;
    }
    return TrimWide(out);
}

inline bool TryParseTimestampToken(const std::wstring& tok, double& outSeconds) {
    // Formatos aceptados: mm:ss | mm:ss.xx | mm:ss.xxx | mm:ss:xx
    if (tok.size() < 4) return false;
    size_t colon1 = tok.find(L':');
    if (colon1 == std::wstring::npos || colon1 == 0 || colon1 > 4) return false;

    for (size_t i = 0; i < colon1; ++i) {
        if (tok[i] < L'0' || tok[i] > L'9') return false;
    }
    long mins = std::wcstol(tok.substr(0, colon1).c_str(), nullptr, 10);

    std::wstring secPart = tok.substr(colon1 + 1);
    if (secPart.size() < 2) return false;
    if (secPart[0] < L'0' || secPart[0] > L'9' || secPart[1] < L'0' || secPart[1] > L'9') return false;

    long secs = (secPart[0] - L'0') * 10 + (secPart[1] - L'0');
    double frac = 0.0;
    if (secPart.size() > 2) {
        if (secPart[2] != L'.' && secPart[2] != L':') return false;
        std::wstring sub = secPart.substr(3);
        if (sub.empty() || sub.size() > 4) return false;
        for (wchar_t ch : sub) {
            if (ch < L'0' || ch > L'9') return false;
        }
        double denom = 1.0;
        for (size_t i = 0; i < sub.size(); ++i) denom *= 10.0;
        frac = static_cast<double>(std::wcstol(sub.c_str(), nullptr, 10)) / denom;
    }

    outSeconds = static_cast<double>(mins) * 60.0 + static_cast<double>(secs) + frac;
    return true;
}

inline bool IsMetadataTagToken(const std::wstring& tok, double& inOutOffsetSec) {
    size_t colon = tok.find(L':');
    if (colon == std::wstring::npos || colon == 0) return false;
    std::wstring key = tok.substr(0, colon);
    for (auto& ch : key) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    if (key == L"offset") {
        std::wstring val = TrimWide(tok.substr(colon + 1));
        if (!val.empty()) {
            long ms = std::wcstol(val.c_str(), nullptr, 10);
            inOutOffsetSec = static_cast<double>(ms) / 1000.0;
        }
        return true;
    }
    return (key == L"ti" || key == L"ar" || key == L"al" || key == L"au" ||
            key == L"by" || key == L"length" || key == L"re" || key == L"ve" ||
            key == L"la" || key == L"tool");
}

inline bool ReadTextFileBytes(const std::wstring& path, std::vector<uint8_t>& outBytes, size_t maxBytes) {
    outBytes.clear();
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;

    FILE* fp = _wfopen(path.c_str(), L"rb");
    if (!fp) return false;
    _fseeki64(fp, 0, SEEK_END);
    int64_t sz = _ftelli64(fp);
    _fseeki64(fp, 0, SEEK_SET);
    if (sz <= 0 || static_cast<size_t>(sz) > maxBytes) {
        std::fclose(fp);
        return false;
    }
    outBytes.resize(static_cast<size_t>(sz));
    size_t rd = std::fread(outBytes.data(), 1, outBytes.size(), fp);
    std::fclose(fp);
    if (rd != outBytes.size()) {
        outBytes.clear();
        return false;
    }
    return true;
}

} // namespace LyricsInternal

class LyricsDocument {
public:
    std::vector<LyricsLine> lines;
    bool             isSynced = false;
    LyricsSourceKind source = LyricsSourceKind::None;
    double           lrcOffsetSec = 0.0;
    uint64_t         version = 1;

    void Clear() {
        lines.clear();
        isSynced = false;
        source = LyricsSourceKind::None;
        lrcOffsetSec = 0.0;
        version++;
    }

    static std::wstring DecodeBytesToWide(const uint8_t* data, size_t len) {
        if (!data || len == 0) return L"";

        // UTF-16 LE BOM
        if (len >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
            size_t count = (len - 2) / 2;
            std::wstring out(count, L'\0');
            if (count > 0) std::memcpy(&out[0], data + 2, count * 2);
            return out;
        }
        // UTF-16 BE BOM
        if (len >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
            size_t count = (len - 2) / 2;
            std::wstring out(count, L'\0');
            for (size_t i = 0; i < count; ++i) {
                wchar_t ch = static_cast<wchar_t>((static_cast<uint16_t>(data[2 + i * 2]) << 8) |
                                                   static_cast<uint16_t>(data[3 + i * 2]));
                out[i] = ch;
            }
            return out;
        }
        // UTF-8 BOM
        size_t offset = 0;
        bool hadUtf8Bom = false;
        if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
            offset = 3;
            hadUtf8Bom = true;
        }

        const char* ptr = reinterpret_cast<const char*>(data + offset);
        int byteLen = static_cast<int>(len - offset);
        if (byteLen <= 0) return L"";

        DWORD flags = hadUtf8Bom ? 0 : MB_ERR_INVALID_CHARS;
        int req = MultiByteToWideChar(CP_UTF8, flags, ptr, byteLen, nullptr, 0);
        if (req > 0) {
            std::wstring out(static_cast<size_t>(req), L'\0');
            MultiByteToWideChar(CP_UTF8, flags, ptr, byteLen, &out[0], req);
            return out;
        }

        req = MultiByteToWideChar(CP_ACP, 0, ptr, byteLen, nullptr, 0);
        if (req > 0) {
            std::wstring out(static_cast<size_t>(req), L'\0');
            MultiByteToWideChar(CP_ACP, 0, ptr, byteLen, &out[0], req);
            return out;
        }
        return L"";
    }

    void ParseText(const std::wstring& raw, LyricsSourceKind src) {
        lines.clear();
        isSynced = false;
        source = src;
        lrcOffsetSec = 0.0;

        if (raw.empty()) {
            source = LyricsSourceKind::None;
            version++;
            return;
        }

        std::vector<LyricsLine> syncedLines;
        std::vector<LyricsLine> plainLines;

        size_t pos = 0;
        while (pos <= raw.size()) {
            size_t eol = raw.find_first_of(L"\r\n", pos);
            std::wstring line = (eol == std::wstring::npos) ? raw.substr(pos) : raw.substr(pos, eol - pos);

            // Avanzar salto de linea (\r\n o simple)
            if (eol == std::wstring::npos) {
                pos = raw.size() + 1;
            } else if (raw[eol] == L'\r' && eol + 1 < raw.size() && raw[eol + 1] == L'\n') {
                pos = eol + 2;
            } else {
                pos = eol + 1;
            }

            std::vector<double> lineTimes;
            bool hadMetaTagOnly = false;
            std::wstring cleanRemainder;
            cleanRemainder.reserve(line.size());

            size_t i = 0;
            while (i < line.size()) {
                if (line[i] == L'[') {
                    size_t close = line.find(L']', i + 1);
                    if (close != std::wstring::npos && (close - i) <= 36) {
                        std::wstring tok = line.substr(i + 1, close - i - 1);
                        double ts = 0.0;
                        if (LyricsInternal::TryParseTimestampToken(tok, ts)) {
                            lineTimes.push_back(ts);
                            i = close + 1;
                            continue;
                        }
                        if (LyricsInternal::IsMetadataTagToken(tok, lrcOffsetSec)) {
                            hadMetaTagOnly = true;
                            i = close + 1;
                            continue;
                        }
                    }
                }
                cleanRemainder.push_back(line[i]);
                ++i;
            }

            std::wstring finalText = LyricsInternal::StripInlineEnhancedTags(cleanRemainder);
            if (!lineTimes.empty()) {
                for (double t : lineTimes) {
                    LyricsLine item;
                    item.timeSec = t;
                    item.isEmptySpacer = finalText.empty();
                    item.text = finalText.empty() ? L"\u266A" : finalText;
                    syncedLines.push_back(std::move(item));
                }
            } else if (!hadMetaTagOnly) {
                LyricsLine item;
                item.timeSec = -1.0;
                item.isEmptySpacer = finalText.empty();
                item.text = finalText;
                plainLines.push_back(std::move(item));
            }
        }

        if (!syncedLines.empty()) {
            // stable_sort preserva el orden exacto de lineas duales con el mismo timestamp
            std::stable_sort(syncedLines.begin(), syncedLines.end(),
                [](const LyricsLine& a, const LyricsLine& b) { return a.timeSec < b.timeSec; });
            lines = std::move(syncedLines);
            isSynced = true;
        } else {
            // Recortar lineas vacias de inicio/fin en texto plano
            while (!plainLines.empty() && plainLines.front().isEmptySpacer) plainLines.erase(plainLines.begin());
            while (!plainLines.empty() && plainLines.back().isEmptySpacer)  plainLines.pop_back();
            lines = std::move(plainLines);
            isSynced = false;
            if (lines.empty()) source = LyricsSourceKind::None;
        }
        version++;
    }

    bool LoadForTrack(const std::wstring& localAudioPath, const std::wstring& embeddedLyrics) {
        if (!localAudioPath.empty() && std::wcsncmp(localAudioPath.c_str(), L"http", 4) != 0) {
            size_t slash = localAudioPath.find_last_of(L"\\/");
            size_t dot   = localAudioPath.find_last_of(L'.');
            std::wstring basePath = (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash))
                ? localAudioPath.substr(0, dot) : localAudioPath;

            std::vector<uint8_t> bytes;
            if (LyricsInternal::ReadTextFileBytes(basePath + L".lrc", bytes, 4 * 1024 * 1024)) {
                ParseText(DecodeBytesToWide(bytes.data(), bytes.size()), LyricsSourceKind::SidecarLrc);
                if (!lines.empty()) return true;
            }
        }

        if (!embeddedLyrics.empty()) {
            ParseText(embeddedLyrics, LyricsSourceKind::Embedded);
            if (!lines.empty()) return true;
        }

        if (!localAudioPath.empty() && std::wcsncmp(localAudioPath.c_str(), L"http", 4) != 0) {
            size_t slash = localAudioPath.find_last_of(L"\\/");
            size_t dot   = localAudioPath.find_last_of(L'.');
            std::wstring basePath = (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash))
                ? localAudioPath.substr(0, dot) : localAudioPath;

            std::vector<uint8_t> bytes;
            if (LyricsInternal::ReadTextFileBytes(basePath + L".txt", bytes, 2 * 1024 * 1024)) {
                ParseText(DecodeBytesToWide(bytes.data(), bytes.size()), LyricsSourceKind::PlainText);
                if (!lines.empty()) return true;
            }
        }

        Clear();
        return false;
    }

    bool LoadCustomFile(const std::wstring& lrcPath) {
        std::vector<uint8_t> bytes;
        if (!LyricsInternal::ReadTextFileBytes(lrcPath, bytes, 4 * 1024 * 1024)) return false;
        ParseText(DecodeBytesToWide(bytes.data(), bytes.size()), LyricsSourceKind::CustomLrc);
        return !lines.empty();
    }

    void GetActiveLineRange(double curSec, double userOffsetSec, int& outFirstIdx, int& outLastIdx) const {
        outFirstIdx = -1;
        outLastIdx  = -1;
        if (!isSynced || lines.empty()) return;

        double effSec = curSec + lrcOffsetSec + userOffsetSec;
        int best = -1;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].timeSec <= effSec + 0.02) {
                best = static_cast<int>(i);
            } else {
                break;
            }
        }
        if (best < 0) return;

        double targetT = lines[best].timeSec;
        outFirstIdx = best;
        outLastIdx  = best;
        while (outFirstIdx > 0 && std::fabs(lines[outFirstIdx - 1].timeSec - targetT) <= 0.05) {
            outFirstIdx--;
        }
        while (outLastIdx + 1 < static_cast<int>(lines.size()) &&
               std::fabs(lines[outLastIdx + 1].timeSec - targetT) <= 0.05) {
            outLastIdx++;
        }
    }
};

class LyricsViewRenderer {
public:
    LyricsViewRenderer() {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        m_qpcFreq = (freq.QuadPart > 0) ? static_cast<double>(freq.QuadPart) : 10000000.0;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        m_lastRenderQpc = now.QuadPart;
    }

    ~LyricsViewRenderer() { Shutdown(); }

    void Shutdown() {
        ClearLayoutCache();
        ReleaseDeviceResources();
        if (m_pFmtNormal)     { m_pFmtNormal->Release();     m_pFmtNormal = nullptr; }
        if (m_pFmtActive)     { m_pFmtActive->Release();     m_pFmtActive = nullptr; }
        if (m_pFmtPlain)      { m_pFmtPlain->Release();      m_pFmtPlain = nullptr; }
        if (m_pFmtHint)       { m_pFmtHint->Release();       m_pFmtHint = nullptr; }
        if (m_pDWriteFactory) { m_pDWriteFactory->Release(); m_pDWriteFactory = nullptr; }
        if (m_pD2dFactory)    { m_pD2dFactory->Release();    m_pD2dFactory = nullptr; }
    }

    void SetDocument(const LyricsDocument* doc) {
        m_doc = doc;
        m_cachedDocVer = 0;
        m_scrollY = 0.0f;
        m_targetScrollY = 0.0f;
        m_manualScrollUntilQpc = 0;
        m_lastActiveFirst = -2;
        ClearLayoutCache();
    }

    void OnMouseWheel(int wheelDelta) {
        float step = -(static_cast<float>(wheelDelta) / 120.0f) * 44.0f;
        float maxScroll = std::max<float>(0.0f, m_totalContentH - m_lastDipH + 24.0f);
        m_scrollY = std::clamp(m_scrollY + step, 0.0f, maxScroll);
        m_targetScrollY = m_scrollY;

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        m_manualScrollUntilQpc = now.QuadPart + static_cast<int64_t>(m_qpcFreq * 3.5);
    }

    double HitTestSyncedTime(int clientY, float dpi) const {
        if (!m_doc || !m_doc->isSynced || m_layoutCache.empty()) return -1.0;
        float effDpi = std::clamp(dpi, 72.0f, 384.0f);
        float dipY = static_cast<float>(clientY) * (96.0f / effDpi) + m_scrollY;
        for (const auto& item : m_layoutCache) {
            if (dipY >= item.yTop - 3.0f && dipY <= item.yTop + item.height + 3.0f) {
                return item.timeSec;
            }
        }
        return -1.0;
    }

    bool NeedsRepaint(double curSec, double userOffsetSec, bool /*isPlaying*/) const {
        if (!m_doc || m_doc->lines.empty()) return false;
        if (m_cachedDocVer != m_doc->version) return true;
        int first = -1, last = -1;
        m_doc->GetActiveLineRange(curSec, userOffsetSec, first, last);
        if (first != m_lastActiveFirst || last != m_lastActiveLast) return true;
        if (std::fabs(m_targetScrollY - m_scrollY) > 0.5f) return true;
        return false;
    }

    void Resize(int width, int height) {
        if (width <= 0 || height <= 0) return;
        m_rtW = width;
        m_rtH = height;
        if (m_pRT) {
            D2D1_SIZE_U sz{ static_cast<UINT32>(width), static_cast<UINT32>(height) };
            if (FAILED(m_pRT->Resize(&sz))) {
                ReleaseDeviceResources();
            }
        }
    }

    bool Render(HWND hwnd, const RECT& rcClient, float dpi,
                double curSec, double userOffsetSec, const wchar_t* emptyHint) {
        int width  = static_cast<int>(rcClient.right - rcClient.left);
        int height = static_cast<int>(rcClient.bottom - rcClient.top);
        if (width <= 24 || height <= 24) return true;

        float effDpi = std::clamp(dpi, 72.0f, 384.0f);
        if (!EnsureFactories()) return false;
        if (!EnsureDeviceResources(hwnd, width, height, effDpi)) return false;

        if (width != m_rtW || height != m_rtH) {
            Resize(width, height);
            if (!m_pRT && !EnsureDeviceResources(hwnd, width, height, effDpi)) return false;
        }
        if (std::fabs(effDpi - m_dpi) > 0.5f) {
            m_dpi = effDpi;
            m_pRT->SetDpi(m_dpi, m_dpi);
        }

        float dipW = static_cast<float>(width)  * (96.0f / m_dpi);
        float dipH = static_cast<float>(height) * (96.0f / m_dpi);
        m_lastDipH = dipH;

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        double dt = static_cast<double>(now.QuadPart - m_lastRenderQpc) / m_qpcFreq;
        m_lastRenderQpc = now.QuadPart;
        dt = std::clamp(dt, 0.001, 0.100);

        EnsureLayoutCache(dipW, dipH);

        int activeFirst = -1, activeLast = -1;
        if (m_doc && m_doc->isSynced) {
            m_doc->GetActiveLineRange(curSec, userOffsetSec, activeFirst, activeLast);
        }
        m_lastActiveFirst = activeFirst;
        m_lastActiveLast  = activeLast;

        if (m_doc && m_doc->isSynced && !m_layoutCache.empty() &&
            now.QuadPart >= m_manualScrollUntilQpc) {
            float maxScroll = std::max<float>(0.0f, m_totalContentH - dipH + 24.0f);
            if (activeFirst >= 0 && activeLast < static_cast<int>(m_layoutCache.size())) {
                float topA = m_layoutCache[activeFirst].yTop;
                float botB = m_layoutCache[activeLast].yTop + m_layoutCache[activeLast].height;
                float center = (topA + botB) * 0.5f;
                m_targetScrollY = std::clamp(center - dipH * 0.44f, 0.0f, maxScroll);
            } else {
                m_targetScrollY = 0.0f;
            }
            float alpha = 1.0f - std::exp(-static_cast<float>(dt) / 0.14f);
            m_scrollY += (m_targetScrollY - m_scrollY) * alpha;
            if (std::fabs(m_targetScrollY - m_scrollY) < 0.35f) m_scrollY = m_targetScrollY;
        }

        m_pRT->BeginDraw();
        m_pRT->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_pRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);

        D2D1_COLOR_F bgCol = MakeColor(18, 21, 27, 1.0f);
        m_pRT->Clear(&bgCol);

        D2D1_RECT_F clipRc{ 2.0f, 2.0f, dipW - 2.0f, dipH - 2.0f };
        m_pRT->PushAxisAlignedClip(&clipRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        if (!m_doc || m_doc->lines.empty() || m_layoutCache.empty()) {
            const wchar_t* msg = (emptyHint && *emptyHint) ? emptyHint : L"";
            SetBrushColor(MakeColor(145, 160, 180, 0.90f));
            D2D1_RECT_F hintRc{ 18.0f, 12.0f, dipW - 18.0f, dipH - 12.0f };
            m_pRT->DrawText(msg, static_cast<UINT32>(std::wcslen(msg)), m_pFmtHint, &hintRc, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
        } else {
            const bool synced = m_doc->isSynced;
            const float padX = synced ? 18.0f : 16.0f;
            int idx = 0;

            // Si hay lineas duales activas contiguas, agrupar fondo de pildora
            if (synced && activeFirst >= 0 && activeLast >= activeFirst &&
                activeLast < static_cast<int>(m_layoutCache.size())) {
                float pTop = m_layoutCache[activeFirst].yTop - m_scrollY - 4.0f;
                float pBot = (m_layoutCache[activeLast].yTop + m_layoutCache[activeLast].height) - m_scrollY + 4.0f;
                if (pBot >= -20.0f && pTop <= dipH + 20.0f) {
                    D2D1_ROUNDED_RECT pill{ { 8.0f, pTop, dipW - 12.0f, pBot }, 6.0f, 6.0f };
                    SetBrushColor(MakeColor(46, 204, 113, 0.14f));
                    m_pRT->FillRoundedRectangle(&pill, m_pBrush);

                    D2D1_RECT_F accent{ 8.0f, pTop + 3.0f, 11.5f, pBot - 3.0f };
                    SetBrushColor(MakeColor(46, 204, 113, 0.90f));
                    m_pRT->FillRectangle(&accent, m_pBrush);
                }
            }

            for (const auto& item : m_layoutCache) {
                float drawY = item.yTop - m_scrollY;
                if (drawY + item.height >= -10.0f && drawY <= dipH + 10.0f) {
                    if (item.pLayout) {
                        bool isAct = synced && (idx >= activeFirst && idx <= activeLast);
                        bool isPast = synced && (activeFirst >= 0) && (idx < activeFirst);
                        if (!synced) {
                            SetBrushColor(MakeColor(220, 228, 238, 0.94f));
                        } else if (isAct) {
                            SetBrushColor(MakeColor(246, 251, 255, 1.0f));
                        } else if (isPast) {
                            SetBrushColor(MakeColor(135, 148, 168, 0.56f));
                        } else {
                            SetBrushColor(MakeColor(195, 206, 222, 0.82f));
                        }
                        m_pRT->DrawTextLayout({ padX, drawY }, item.pLayout, m_pBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
                    }
                }
                idx++;
            }

            // Barra de desplazamiento discreta
            if (m_totalContentH > dipH) {
                float maxScroll = std::max<float>(1.0f, m_totalContentH - dipH + 24.0f);
                float trackH = std::max<float>(20.0f, dipH - 12.0f);
                float thumbH = std::clamp<float>(trackH * (dipH / m_totalContentH), 22.0f, trackH);
                float ratio  = std::clamp<float>(m_scrollY / maxScroll, 0.0f, 1.0f);
                float thumbY = 6.0f + ratio * (trackH - thumbH);
                D2D1_ROUNDED_RECT sb{ { dipW - 6.0f, thumbY, dipW - 2.5f, thumbY + thumbH }, 2.0f, 2.0f };
                SetBrushColor(MakeColor(120, 138, 162, 0.55f));
                m_pRT->FillRoundedRectangle(&sb, m_pBrush);
            }
        }

        m_pRT->PopAxisAlignedClip();

        D2D1_ROUNDED_RECT borderRr{ { 0.8f, 0.8f, dipW - 0.8f, dipH - 0.8f }, 4.0f, 4.0f };
        SetBrushColor(MakeColor(60, 72, 92, 0.85f));
        m_pRT->DrawRoundedRectangle(&borderRr, m_pBrush, 1.0f, nullptr);

        HRESULT hr = m_pRT->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseDeviceResources();
            return false;
        }
        return SUCCEEDED(hr);
    }

private:
    struct LineLayoutCache {
        IDWriteTextLayout* pLayout = nullptr;
        float              yTop = 0.0f;
        float              height = 0.0f;
        double             timeSec = -1.0;
    };

    static inline D2D1_COLOR_F MakeColor(int r, int g, int b, float a = 1.0f) {
        return D2D1_COLOR_F{
            static_cast<float>(r) / 255.0f,
            static_cast<float>(g) / 255.0f,
            static_cast<float>(b) / 255.0f,
            a
        };
    }

    void SetBrushColor(const D2D1_COLOR_F& col) {
        if (m_pBrush) m_pBrush->SetColor(&col);
    }

    void ClearLayoutCache() {
        for (auto& item : m_layoutCache) {
            if (item.pLayout) { item.pLayout->Release(); item.pLayout = nullptr; }
        }
        m_layoutCache.clear();
        m_totalContentH = 0.0f;
    }

    void EnsureLayoutCache(float dipW, float dipH) {
        if (!m_doc || m_doc->lines.empty() || !m_pDWriteFactory) {
            if (!m_layoutCache.empty()) ClearLayoutCache();
            return;
        }
        if (m_cachedDocVer == m_doc->version &&
            std::fabs(m_cachedDipW - dipW) <= 2.0f &&
            std::fabs(m_cachedDpi - m_dpi) <= 0.5f &&
            !m_layoutCache.empty()) {
            return;
        }

        ClearLayoutCache();
        m_cachedDocVer = m_doc->version;
        m_cachedDipW   = dipW;
        m_cachedDpi    = m_dpi;

        const bool synced = m_doc->isSynced;
        const float padX = synced ? 18.0f : 16.0f;
        const float textW = std::max<float>(80.0f, dipW - padX * 2.0f - 8.0f);
        IDWriteTextFormat* fmt = synced ? m_pFmtActive : m_pFmtPlain;

        float yCursor = synced ? std::max<float>(14.0f, dipH * 0.14f) : 12.0f;
        m_layoutCache.reserve(m_doc->lines.size());

        for (size_t i = 0; i < m_doc->lines.size(); ++i) {
            const auto& ln = m_doc->lines[i];
            LineLayoutCache cache{};
            cache.timeSec = ln.timeSec;
            cache.yTop    = yCursor;

            if (ln.isEmptySpacer && !synced) {
                cache.height = 10.0f;
                yCursor += cache.height;
            } else {
                const wchar_t* txt = ln.text.c_str();
                UINT32 len = static_cast<UINT32>(ln.text.size());
                if (SUCCEEDED(m_pDWriteFactory->CreateTextLayout(txt, len, fmt, textW, 2000.0f, &cache.pLayout)) &&
                    cache.pLayout) {
                    DWRITE_TEXT_METRICS tm{};
                    if (SUCCEEDED(cache.pLayout->GetMetrics(&tm))) {
                        cache.height = std::max<float>(16.0f, tm.height);
                    } else {
                        cache.height = 20.0f;
                    }
                } else {
                    cache.height = 20.0f;
                }
                yCursor += cache.height + (synced ? 8.0f : 4.0f);
            }
            m_layoutCache.push_back(cache);
        }
        m_totalContentH = yCursor + (synced ? std::max<float>(20.0f, dipH * 0.25f) : 12.0f);
    }

    bool EnsureFactories() {
        if (m_initFailed) return false;
        if (m_pD2dFactory && m_pDWriteFactory) return true;

        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory_Lyr,
                                       nullptr, reinterpret_cast<void**>(&m_pD2dFactory));
        if (FAILED(hr) || !m_pD2dFactory) { m_initFailed = true; return false; }

        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, IID_IDWriteFactory_Lyr,
                                 reinterpret_cast<IUnknown**>(&m_pDWriteFactory));
        if (FAILED(hr) || !m_pDWriteFactory) { m_initFailed = true; return false; }

        auto MakeFmt = [&](DWRITE_FONT_WEIGHT w, float sz, DWRITE_TEXT_ALIGNMENT align,
                           DWRITE_PARAGRAPH_ALIGNMENT pAlign, IDWriteTextFormat** out) {
            if (SUCCEEDED(m_pDWriteFactory->CreateTextFormat(L"Segoe UI", nullptr, w,
                                                             DWRITE_FONT_STYLE_NORMAL,
                                                             DWRITE_FONT_STRETCH_NORMAL,
                                                             sz, L"", out)) && *out) {
                (*out)->SetTextAlignment(align);
                (*out)->SetParagraphAlignment(pAlign);
                (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            }
        };

        MakeFmt(DWRITE_FONT_WEIGHT_NORMAL,    12.5f, DWRITE_TEXT_ALIGNMENT_CENTER,  DWRITE_PARAGRAPH_ALIGNMENT_NEAR,   &m_pFmtNormal);
        MakeFmt(DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f, DWRITE_TEXT_ALIGNMENT_CENTER,  DWRITE_PARAGRAPH_ALIGNMENT_NEAR,   &m_pFmtActive);
        MakeFmt(DWRITE_FONT_WEIGHT_NORMAL,    12.5f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR,   &m_pFmtPlain);
        MakeFmt(DWRITE_FONT_WEIGHT_NORMAL,    12.0f, DWRITE_TEXT_ALIGNMENT_CENTER,  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, &m_pFmtHint);

        return (m_pFmtNormal && m_pFmtActive && m_pFmtPlain && m_pFmtHint);
    }

    bool EnsureDeviceResources(HWND hwnd, int width, int height, float dpi) {
        if (m_pRT && m_pBrush) return true;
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

        HRESULT hr = m_pD2dFactory->CreateHwndRenderTarget(&rtProps, &hwndProps, &m_pRT);
        if (FAILED(hr) || !m_pRT) return false;

        m_dpi = dpi;
        m_pRT->SetDpi(m_dpi, m_dpi);
        m_rtW = width;
        m_rtH = height;

        D2D1_COLOR_F initCol = MakeColor(255, 255, 255, 1.0f);
        hr = m_pRT->CreateSolidColorBrush(&initCol, nullptr, &m_pBrush);
        if (FAILED(hr) || !m_pBrush) {
            ReleaseDeviceResources();
            return false;
        }
        return true;
    }

    void ReleaseDeviceResources() {
        if (m_pBrush) { m_pBrush->Release(); m_pBrush = nullptr; }
        if (m_pRT)    { m_pRT->Release();    m_pRT = nullptr; }
        m_rtW = 0;
        m_rtH = 0;
    }

    const LyricsDocument*       m_doc = nullptr;
    std::vector<LineLayoutCache> m_layoutCache;
    uint64_t                    m_cachedDocVer = 0;
    float                       m_cachedDipW = 0.0f;
    float                       m_cachedDpi = 96.0f;
    float                       m_totalContentH = 0.0f;
    float                       m_lastDipH = 160.0f;

    float                       m_scrollY = 0.0f;
    float                       m_targetScrollY = 0.0f;
    int64_t                     m_manualScrollUntilQpc = 0;
    int                         m_lastActiveFirst = -2;
    int                         m_lastActiveLast = -2;

    double                      m_qpcFreq = 10000000.0;
    int64_t                     m_lastRenderQpc = 0;

    ID2D1Factory*               m_pD2dFactory = nullptr;
    IDWriteFactory*             m_pDWriteFactory = nullptr;
    ID2D1HwndRenderTarget*      m_pRT = nullptr;
    ID2D1SolidColorBrush*       m_pBrush = nullptr;
    IDWriteTextFormat*          m_pFmtNormal = nullptr;
    IDWriteTextFormat*          m_pFmtActive = nullptr;
    IDWriteTextFormat*          m_pFmtPlain = nullptr;
    IDWriteTextFormat*          m_pFmtHint = nullptr;

    bool                        m_initFailed = false;
    int                         m_rtW = 0;
    int                         m_rtH = 0;
    float                       m_dpi = 96.0f;
};
