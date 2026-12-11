#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
}

#ifndef D2DERR_RECREATE_TARGET
#define D2DERR_RECREATE_TARGET ((HRESULT)0x8899000CL)
#endif

// ============================================================================
// media_artwork.h - Metadatos, extraccion de caratulas y visor WIC/Direct2D
// ============================================================================

static const CLSID CLSID_WICImagingFactory_M360     = { 0xCACAF262, 0x9370, 0x4615, { 0xA1, 0x3B, 0x9F, 0x55, 0x39, 0xDA, 0x4C, 0x0A } };
static const IID   IID_IWICImagingFactory_M360      = { 0xEC5EC8A9, 0xC395, 0x4314, { 0x9C, 0x77, 0x54, 0xD7, 0xA9, 0x35, 0xFF, 0x70 } };
static const GUID  GUID_WICPixelFormat32bppPBGRA_M360 = { 0x6FDDC324, 0x4E03, 0x4BFE, { 0xB1, 0x85, 0x3D, 0x77, 0x76, 0x8D, 0xC9, 0x10 } };
static const IID   IID_ID2D1Factory_Art             = { 0x06152247, 0x6F50, 0x465A, { 0x92, 0x45, 0x11, 0x8B, 0xFD, 0x3B, 0x60, 0x07 } };
static const IID   IID_IDWriteFactory_Art           = { 0xB859EE5A, 0xD838, 0x4B5B, { 0xA2, 0xE8, 0x1A, 0xDC, 0x7D, 0x93, 0xDB, 0x48 } };

struct TrackMetadata {
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring date;
    std::wstring embeddedLyrics;
    std::wstring coverSource;
    std::vector<uint8_t> coverBytes;
    bool hasAnyTag = false;
};

struct DecodedArtworkPbgra {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels;
};

namespace MediaArtInternal {

inline std::wstring Utf8ToWideLocal(const char* src) {
    if (!src || !*src) return L"";
    int req = MultiByteToWideChar(CP_UTF8, 0, src, -1, nullptr, 0);
    if (req <= 1) {
        req = MultiByteToWideChar(CP_ACP, 0, src, -1, nullptr, 0);
        if (req <= 1) return L"";
        std::wstring out(static_cast<size_t>(req - 1), L'\0');
        MultiByteToWideChar(CP_ACP, 0, src, -1, &out[0], req);
        return out;
    }
    std::wstring out(static_cast<size_t>(req - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, src, -1, &out[0], req);
    return out;
}

inline std::string WideToUtf8Local(const std::wstring& src) {
    if (src.empty()) return "";
    int req = WideCharToMultiByte(CP_UTF8, 0, src.c_str(), static_cast<int>(src.size()),
                                  nullptr, 0, nullptr, nullptr);
    if (req <= 0) return "";
    std::string out(static_cast<size_t>(req), '\0');
    WideCharToMultiByte(CP_UTF8, 0, src.c_str(), static_cast<int>(src.size()),
                        &out[0], req, nullptr, nullptr);
    return out;
}

inline std::string AsciiLowerLocal(const char* s) {
    std::string out;
    if (!s) return out;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p >= 'A' && *p <= 'Z') out.push_back(static_cast<char>(*p - 'A' + 'a'));
        else out.push_back(static_cast<char>(*p));
    }
    return out;
}

inline std::wstring TrimWideLocal(const std::wstring& s) {
    size_t first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    size_t last = s.find_last_not_of(L" \t\r\n");
    return s.substr(first, last - first + 1);
}

inline void ScanDictForTags(AVDictionary* dict, TrackMetadata& meta) {
    if (!dict) return;
    const AVDictionaryEntry* tag = nullptr;
    std::wstring fallbackArtist;
    while ((tag = av_dict_iterate(dict, tag)) != nullptr) {
        if (!tag->key || !tag->value || !*tag->value) continue;
        std::string key = AsciiLowerLocal(tag->key);
        std::wstring val = TrimWideLocal(Utf8ToWideLocal(tag->value));
        if (val.empty()) continue;

        if (key == "title") {
            if (meta.title.empty()) meta.title = val;
            meta.hasAnyTag = true;
        } else if (key == "artist") {
            if (meta.artist.empty()) meta.artist = val;
            meta.hasAnyTag = true;
        } else if (key == "album_artist" || key == "albumartist" || key == "composer") {
            if (fallbackArtist.empty()) fallbackArtist = val;
        } else if (key == "album") {
            if (meta.album.empty()) meta.album = val;
            meta.hasAnyTag = true;
        } else if (key == "date" || key == "year") {
            if (meta.date.empty()) meta.date = val;
        } else if (key == "lyrics" || key.rfind("lyrics-", 0) == 0 || key.rfind("lyrics:", 0) == 0 ||
                   key == "unsyncedlyrics" || key == "uslt" || key == "sylt" ||
                   key == "\xC2\xA9lyr" || key == "\xA9lyr") {
            if (meta.embeddedLyrics.empty()) {
                meta.embeddedLyrics = Utf8ToWideLocal(tag->value);
            }
        }
    }
    if (meta.artist.empty() && !fallbackArtist.empty()) {
        meta.artist = fallbackArtist;
        meta.hasAnyTag = true;
    }
}

inline bool ReadSmallFileBytes(const std::wstring& path, std::vector<uint8_t>& outBytes, size_t maxBytes) {
    outBytes.clear();
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;

    FILE* fp = _wfopen(path.c_str(), L"rb");
    if (!fp) return false;
    _fseeki64(fp, 0, SEEK_END);
    int64_t sz = _ftelli64(fp);
    _fseeki64(fp, 0, SEEK_SET);
    if (sz <= 16 || static_cast<size_t>(sz) > maxBytes) {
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

} // namespace MediaArtInternal

inline TrackMetadata ExtractTrackMetadata(const std::wstring& localAudioPath,
                                          AVFormatContext* existingFmtCtx,
                                          const std::wstring& fallbackDisplayTitle,
                                          bool isYouTube) {
    TrackMetadata meta{};
    AVFormatContext* ctx = existingFmtCtx;
    AVFormatContext* ownedCtx = nullptr;

    if (!ctx && !localAudioPath.empty() && std::wcsncmp(localAudioPath.c_str(), L"http", 4) != 0) {
        std::string u8 = MediaArtInternal::WideToUtf8Local(localAudioPath);
        if (!u8.empty() && avformat_open_input(&ownedCtx, u8.c_str(), nullptr, nullptr) >= 0) {
            avformat_find_stream_info(ownedCtx, nullptr);
            ctx = ownedCtx;
        }
    }

    if (ctx) {
        MediaArtInternal::ScanDictForTags(ctx->metadata, meta);
        for (unsigned int i = 0; i < ctx->nb_streams; ++i) {
            AVStream* st = ctx->streams[i];
            if (!st) continue;
            MediaArtInternal::ScanDictForTags(st->metadata, meta);
            if (meta.coverBytes.empty() &&
                (st->disposition & AV_DISPOSITION_ATTACHED_PIC) &&
                st->attached_pic.data && st->attached_pic.size > 16 &&
                st->attached_pic.size <= 24 * 1024 * 1024) {
                meta.coverBytes.assign(st->attached_pic.data,
                                       st->attached_pic.data + st->attached_pic.size);
                meta.coverSource = L"embedded";
            }
        }
    }

    if (ownedCtx) {
        avformat_close_input(&ownedCtx);
    }

    // Parseo limpio para YouTube "[YT] Canal -- Titulo" cuando no hay etiquetas embebidas
    if (isYouTube && meta.title.empty() && !fallbackDisplayTitle.empty()) {
        std::wstring clean = fallbackDisplayTitle;
        if (clean.rfind(L"[YT] ", 0) == 0) clean = clean.substr(5);
        else if (clean.rfind(L"[YouTube] ", 0) == 0) clean = clean.substr(10);

        size_t dashPos = clean.find(L" \u2014 ");
        if (dashPos != std::wstring::npos) {
            if (meta.artist.empty()) meta.artist = MediaArtInternal::TrimWideLocal(clean.substr(0, dashPos));
            meta.title = MediaArtInternal::TrimWideLocal(clean.substr(dashPos + 3));
        } else {
            meta.title = MediaArtInternal::TrimWideLocal(clean);
        }
    }

    return meta;
}

inline bool DecodeImageBytesWic(const uint8_t* data, size_t size, DecodedArtworkPbgra& out, uint32_t maxDim = 512) {
    out.width = 0;
    out.height = 0;
    out.pixels.clear();
    if (!data || size < 16 || size > 32 * 1024 * 1024) return false;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hMem) return false;
    void* pLock = GlobalLock(hMem);
    if (!pLock) {
        GlobalFree(hMem);
        return false;
    }
    std::memcpy(pLock, data, size);
    GlobalUnlock(hMem);

    IStream* pStream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &pStream)) || !pStream) {
        GlobalFree(hMem);
        return false;
    }

    IWICImagingFactory* pFactory = nullptr;
    IWICBitmapDecoder* pDecoder = nullptr;
    IWICBitmapFrameDecode* pFrame = nullptr;
    IWICBitmapScaler* pScaler = nullptr;
    IWICFormatConverter* pConv = nullptr;
    bool ok = false;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory_M360, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWICImagingFactory_M360, reinterpret_cast<void**>(&pFactory));
    if (SUCCEEDED(hr) && pFactory) {
        hr = pFactory->CreateDecoderFromStream(pStream, nullptr, WICDecodeMetadataCacheOnLoad, &pDecoder);
    }
    if (SUCCEEDED(hr) && pDecoder) {
        hr = pDecoder->GetFrame(0, &pFrame);
    }
    UINT srcW = 0, srcH = 0;
    if (SUCCEEDED(hr) && pFrame) {
        hr = pFrame->GetSize(&srcW, &srcH);
    }
    if (SUCCEEDED(hr) && srcW > 0 && srcH > 0) {
        IWICBitmapSource* pSrcForConv = pFrame;
        UINT dstW = srcW, dstH = srcH;
        if (maxDim > 0 && (srcW > maxDim || srcH > maxDim)) {
            double scale = static_cast<double>(maxDim) / static_cast<double>(std::max(srcW, srcH));
            dstW = std::max<UINT>(1, static_cast<UINT>(std::lround(srcW * scale)));
            dstH = std::max<UINT>(1, static_cast<UINT>(std::lround(srcH * scale)));
            if (SUCCEEDED(pFactory->CreateBitmapScaler(&pScaler)) && pScaler) {
                if (SUCCEEDED(pScaler->Initialize(pFrame, dstW, dstH, WICBitmapInterpolationModeFant))) {
                    pSrcForConv = pScaler;
                } else {
                    dstW = srcW;
                    dstH = srcH;
                }
            }
        }
        hr = pFactory->CreateFormatConverter(&pConv);
        if (SUCCEEDED(hr) && pConv) {
            hr = pConv->Initialize(pSrcForConv, GUID_WICPixelFormat32bppPBGRA_M360,
                                   WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut);
        }
        if (SUCCEEDED(hr) && pConv) {
            UINT stride = dstW * 4;
            size_t totalBytes = static_cast<size_t>(stride) * static_cast<size_t>(dstH);
            out.pixels.resize(totalBytes);
            hr = pConv->CopyPixels(nullptr, stride, static_cast<UINT>(totalBytes), out.pixels.data());
            if (SUCCEEDED(hr)) {
                out.width  = static_cast<uint32_t>(dstW);
                out.height = static_cast<uint32_t>(dstH);
                ok = true;
            } else {
                out.pixels.clear();
            }
        }
    }

    if (pConv)    pConv->Release();
    if (pScaler)  pScaler->Release();
    if (pFrame)   pFrame->Release();
    if (pDecoder) pDecoder->Release();
    if (pFactory) pFactory->Release();
    pStream->Release();
    return ok;
}

class ArtworkCardRenderer {
public:
    ArtworkCardRenderer() = default;
    ~ArtworkCardRenderer() { Shutdown(); }

    void Shutdown() {
        ReleaseDeviceResources();
        if (m_pFmtCenter)     { m_pFmtCenter->Release();     m_pFmtCenter = nullptr; }
        if (m_pFmtSub)        { m_pFmtSub->Release();        m_pFmtSub = nullptr; }
        if (m_pDWriteFactory) { m_pDWriteFactory->Release(); m_pDWriteFactory = nullptr; }
        if (m_pD2dFactory)    { m_pD2dFactory->Release();    m_pD2dFactory = nullptr; }
    }

    bool SetArtworkFromMemory(const uint8_t* data, size_t size) {
        DecodedArtworkPbgra decoded{};
        if (!DecodeImageBytesWic(data, size, decoded, 512)) {
            ClearArtwork();
            return false;
        }
        m_imgW = decoded.width;
        m_imgH = decoded.height;
        m_pixels = std::move(decoded.pixels);
        if (m_pBitmap) { m_pBitmap->Release(); m_pBitmap = nullptr; }
        m_bitmapDirty = true;
        return true;
    }

    void ClearArtwork() {
        m_imgW = 0;
        m_imgH = 0;
        m_pixels.clear();
        m_bitmapDirty = false;
        if (m_pBitmap) { m_pBitmap->Release(); m_pBitmap = nullptr; }
    }

    bool HasArtwork() const {
        return (m_imgW > 0 && m_imgH > 0 && !m_pixels.empty());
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

    bool Render(HWND hwnd, const RECT& rcClient, float dpi, const wchar_t* noCoverText) {
        int width  = static_cast<int>(rcClient.right - rcClient.left);
        int height = static_cast<int>(rcClient.bottom - rcClient.top);
        if (width <= 16 || height <= 16) return true;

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

        if (HasArtwork() && (m_bitmapDirty || !m_pBitmap)) {
            if (m_pBitmap) { m_pBitmap->Release(); m_pBitmap = nullptr; }
            D2D1_BITMAP_PROPERTIES bp{};
            bp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
            bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            bp.dpiX = 96.0f;
            bp.dpiY = 96.0f;
            D2D1_SIZE_U bsz{ m_imgW, m_imgH };
            if (SUCCEEDED(m_pRT->CreateBitmap(bsz, m_pixels.data(), m_imgW * 4, &bp, &m_pBitmap))) {
                m_bitmapDirty = false;
            }
        }

        m_pRT->BeginDraw();
        m_pRT->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_pRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);

        D2D1_COLOR_F bgCol = MakeColor(22, 25, 32, 1.0f);
        m_pRT->Clear(&bgCol);

        float dipW = static_cast<float>(width)  * (96.0f / m_dpi);
        float dipH = static_cast<float>(height) * (96.0f / m_dpi);

        D2D1_ROUNDED_RECT frameRr{ { 1.5f, 1.5f, dipW - 1.5f, dipH - 1.5f }, 6.0f, 6.0f };
        SetBrushColor(MakeColor(18, 21, 27, 1.0f));
        m_pRT->FillRoundedRectangle(&frameRr, m_pBrush);

        if (m_pBitmap && HasArtwork()) {
            float pad = 4.0f;
            float availW = std::max<float>(8.0f, dipW - pad * 2.0f);
            float availH = std::max<float>(8.0f, dipH - pad * 2.0f);
            float scale = std::min<float>(availW / static_cast<float>(m_imgW),
                                           availH / static_cast<float>(m_imgH));
            float drawW = static_cast<float>(m_imgW) * scale;
            float drawH = static_cast<float>(m_imgH) * scale;
            float x0 = (dipW - drawW) * 0.5f;
            float y0 = (dipH - drawH) * 0.5f;
            D2D1_RECT_F dstRc{ x0, y0, x0 + drawW, y0 + drawH };
            m_pRT->DrawBitmap(m_pBitmap, &dstRc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
        } else {
            // Icono vectorial minimalista de estudio 360 cuando no hay caratula
            float cx = dipW * 0.5f;
            float cy = dipH * 0.46f;
            float rOuter = std::max<float>(16.0f, std::min<float>(dipW, dipH) * 0.28f);

            SetBrushColor(MakeColor(46, 204, 113, 0.14f));
            D2D1_ELLIPSE outerDisk{ { cx, cy }, rOuter, rOuter };
            m_pRT->FillEllipse(&outerDisk, m_pBrush);

            SetBrushColor(MakeColor(56, 189, 248, 0.35f));
            m_pRT->DrawEllipse(&outerDisk, m_pBrush, 1.3f, nullptr);

            D2D1_ELLIPSE midRing{ { cx, cy }, rOuter * 0.68f, rOuter * 0.68f };
            SetBrushColor(MakeColor(46, 204, 113, 0.45f));
            m_pRT->DrawEllipse(&midRing, m_pBrush, 1.1f, nullptr);

            SetBrushColor(MakeColor(235, 244, 252, 0.88f));
            D2D1_RECT_F badgeRc{ 4.0f, cy - 12.0f, dipW - 4.0f, cy + 12.0f };
            m_pRT->DrawText(L"360\u00B0", 4, m_pFmtCenter, &badgeRc, m_pBrush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);

            if (noCoverText && *noCoverText && dipH >= 72.0f) {
                SetBrushColor(MakeColor(145, 160, 180, 0.85f));
                D2D1_RECT_F subRc{ 6.0f, dipH - 22.0f, dipW - 6.0f, dipH - 5.0f };
                m_pRT->DrawText(noCoverText, static_cast<UINT32>(std::wcslen(noCoverText)),
                                m_pFmtSub, &subRc, m_pBrush,
                                D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }
        }

        SetBrushColor(MakeColor(66, 78, 98, 0.85f));
        m_pRT->DrawRoundedRectangle(&frameRr, m_pBrush, 1.0f, nullptr);

        HRESULT hr = m_pRT->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseDeviceResources();
            return false;
        }
        return SUCCEEDED(hr);
    }

private:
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

    bool EnsureFactories() {
        if (m_initFailed) return false;
        if (m_pD2dFactory && m_pDWriteFactory) return true;

        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory_Art,
                                       nullptr, reinterpret_cast<void**>(&m_pD2dFactory));
        if (FAILED(hr) || !m_pD2dFactory) { m_initFailed = true; return false; }

        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, IID_IDWriteFactory_Art,
                                 reinterpret_cast<IUnknown**>(&m_pDWriteFactory));
        if (FAILED(hr) || !m_pDWriteFactory) { m_initFailed = true; return false; }

        if (SUCCEEDED(m_pDWriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                         13.0f, L"", &m_pFmtCenter)) && m_pFmtCenter) {
            m_pFmtCenter->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_pFmtCenter->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_pFmtCenter->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        if (SUCCEEDED(m_pDWriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                         10.5f, L"", &m_pFmtSub)) && m_pFmtSub) {
            m_pFmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_pFmtSub->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_pFmtSub->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return (m_pFmtCenter && m_pFmtSub);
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
        m_bitmapDirty = HasArtwork();
        return true;
    }

    void ReleaseDeviceResources() {
        if (m_pBitmap) { m_pBitmap->Release(); m_pBitmap = nullptr; }
        if (m_pBrush)  { m_pBrush->Release();  m_pBrush = nullptr; }
        if (m_pRT)     { m_pRT->Release();     m_pRT = nullptr; }
        m_rtW = 0;
        m_rtH = 0;
    }

    ID2D1Factory*          m_pD2dFactory = nullptr;
    IDWriteFactory*        m_pDWriteFactory = nullptr;
    ID2D1HwndRenderTarget* m_pRT = nullptr;
    ID2D1SolidColorBrush*  m_pBrush = nullptr;
    ID2D1Bitmap*           m_pBitmap = nullptr;
    IDWriteTextFormat*     m_pFmtCenter = nullptr;
    IDWriteTextFormat*     m_pFmtSub = nullptr;

    uint32_t m_imgW = 0;
    uint32_t m_imgH = 0;
    std::vector<uint8_t> m_pixels;
    bool     m_bitmapDirty = false;
    bool     m_initFailed = false;
    int      m_rtW = 0;
    int      m_rtH = 0;
    float    m_dpi = 96.0f;
};
