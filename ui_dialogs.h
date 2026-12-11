#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>
#include "resource.h"
#include "i18n.h"
#include "spatial_audio_engine.h"
#include "joc_714_engine.h"
#include "joc_objects_engine.h"

// ============================================================================
// ui_dialogs.h - Dialogos nativos Win32 (Ayuda, Diagnostico, Cache y Acerca de)
// ============================================================================

namespace CacheIndexUtils {

inline std::wstring ExtractFileName(const std::wstring& fullPath) {
    size_t slash = fullPath.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath;
}

inline std::wstring GetIndexIniPath() {
    std::wstring dir = JocDiskCacheUtils::GetCacheDir();
    if (dir.empty()) return L"";
    return dir + L"\\cache_index.ini";
}

inline void EnsureUnicodeIndexFile(const std::wstring& path) {
    if (path.empty()) return;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        const unsigned char bom[2] = { 0xFF, 0xFE };
        DWORD wr = 0;
        WriteFile(hFile, bom, sizeof(bom), &wr, NULL);
        CloseHandle(hFile);
    }
}

inline void RegisterCacheEntry(const std::wstring& cacheFullPath, const std::wstring& sourceTitleOrPath) {
    if (cacheFullPath.empty() || sourceTitleOrPath.empty()) return;
    std::wstring idxPath = GetIndexIniPath();
    if (idxPath.empty()) return;
    EnsureUnicodeIndexFile(idxPath);
    std::wstring key = ExtractFileName(cacheFullPath);
    std::wstring val = ExtractFileName(sourceTitleOrPath);
    WritePrivateProfileStringW(L"Names", key.c_str(), val.c_str(), idxPath.c_str());
}

inline std::wstring LookupCacheEntry(const std::wstring& cacheFileName) {
    std::wstring idxPath = GetIndexIniPath();
    if (idxPath.empty() || cacheFileName.empty()) return L"";
    wchar_t buf[512] = L"";
    DWORD n = GetPrivateProfileStringW(L"Names", cacheFileName.c_str(), L"", buf, 512, idxPath.c_str());
    return (n > 0) ? std::wstring(buf, n) : L"";
}

inline void RemoveCacheEntry(const std::wstring& cacheFileName) {
    std::wstring idxPath = GetIndexIniPath();
    if (idxPath.empty() || cacheFileName.empty()) return;
    WritePrivateProfileStringW(L"Names", cacheFileName.c_str(), NULL, idxPath.c_str());
}

inline void RegisterYtTitle(const std::wstring& videoId, const std::wstring& title) {
    if (videoId.empty() || title.empty()) return;
    std::wstring idxPath = GetIndexIniPath();
    if (idxPath.empty()) return;
    EnsureUnicodeIndexFile(idxPath);
    WritePrivateProfileStringW(L"YtTitles", videoId.c_str(), title.c_str(), idxPath.c_str());
}

inline std::wstring LookupYtTitle(const std::wstring& videoId) {
    std::wstring idxPath = GetIndexIniPath();
    if (idxPath.empty() || videoId.empty()) return L"";
    wchar_t buf[512] = L"";
    DWORD n = GetPrivateProfileStringW(L"YtTitles", videoId.c_str(), L"", buf, 512, idxPath.c_str());
    return (n > 0) ? std::wstring(buf, n) : L"";
}

inline void RemoveYtTitle(const std::wstring& videoId) {
    std::wstring idxPath = GetIndexIniPath();
    if (idxPath.empty() || videoId.empty()) return;
    WritePrivateProfileStringW(L"YtTitles", videoId.c_str(), NULL, idxPath.c_str());
}

} // namespace CacheIndexUtils

struct DiagnosticsContext {
    SpatialAudioCaps (*probeSpatialFn)() = nullptr;
    std::wstring ffmpegVersionSummary;
    std::wstring iniFilePath;
    bool         d2dActive = true;
    int          activeOutChannels = 0;
    bool         spatialActive = false;
    bool         spatialDynamic = false;
    UINT         windowDpi = 96;
};

struct PlaylistCacheHint {
    std::wstring title;
    std::wstring sourcePathOrUrl;
    std::wstring ytVideoId;
    bool         isYouTubeUrl = false;
};

struct CacheManagerCallbacks {
    void (*collectPlaylistHints)(std::vector<PlaylistCacheHint>& outHints) = nullptr;
    void (*releaseInactiveHandles)(const std::vector<std::wstring>& targetPaths) = nullptr;
    bool (*isCachePathInUse)(const std::wstring& fullCachePath) = nullptr;
    void (*onCacheModified)() = nullptr;
};

namespace UiDialogs {

inline int ScalePx(int px, UINT dpi) {
    return MulDiv(px, static_cast<int>(std::clamp<UINT>(dpi, 72, 384)), 96);
}

inline std::wstring GetExeDirectory() {
    wchar_t buf[MAX_PATH * 2] = L"";
    DWORD len = GetModuleFileNameW(NULL, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (len == 0 || len >= sizeof(buf) / sizeof(buf[0])) return L"";
    std::wstring s(buf, len);
    size_t slash = s.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? s.substr(0, slash) : L"";
}

inline std::wstring FindBinaryInExeDirOrPath(const wchar_t* fileName) {
    std::wstring exeDir = GetExeDirectory();
    if (!exeDir.empty()) {
        std::wstring localPath = exeDir + L"\\" + fileName;
        DWORD attrs = GetFileAttributesW(localPath.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            return localPath;
        }
    }
    wchar_t found[MAX_PATH * 2] = L"";
    DWORD len = SearchPathW(NULL, fileName, NULL, static_cast<DWORD>(sizeof(found) / sizeof(found[0])), found, NULL);
    if (len > 0 && len < sizeof(found) / sizeof(found[0])) {
        return std::wstring(found, len);
    }
    return L"";
}

inline void CopyStringToClipboard(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* p = GlobalLock(hMem);
        if (p) {
            std::memcpy(p, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

inline void PositionCenteredOnParent(HWND hDlg, HWND hParent, int w, int h) {
    RECT rcParent{};
    if (hParent && GetWindowRect(hParent, &rcParent)) {
        int x = rcParent.left + ((rcParent.right - rcParent.left) - w) / 2;
        int y = rcParent.top  + ((rcParent.bottom - rcParent.top) - h) / 2;
        HMONITOR hMon = MonitorFromWindow(hParent, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hMon, &mi)) {
            x = std::clamp<int>(x, mi.rcWork.left, std::max<int>(mi.rcWork.left, mi.rcWork.right - w));
            y = std::clamp<int>(y, mi.rcWork.top,  std::max<int>(mi.rcWork.top,  mi.rcWork.bottom - h));
        }
        SetWindowPos(hDlg, NULL, x, y, w, h, SWP_NOZORDER);
    } else {
        SetWindowPos(hDlg, NULL, 120, 120, w, h, SWP_NOZORDER);
    }
}

inline void RunModalLoop(HWND hParent, HWND hDlg) {
    if (hParent) EnableWindow(hParent, FALSE);
    ShowWindow(hDlg, SW_SHOW);
    UpdateWindow(hDlg);

    MSG msg{};
    while (IsWindow(hDlg) && GetMessageW(&msg, NULL, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            DestroyWindow(hDlg);
            break;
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

// ============================================================================
// 1. Dialogo generico de texto desplazable (Ayuda, Diagnostico, Acerca de)
// ============================================================================
struct TextModalState {
    HWND        hEdit = NULL;
    HWND        hBtnRefresh = NULL;
    HWND        hBtnCopy = NULL;
    HWND        hBtnClose = NULL;
    HFONT       hFont = NULL;
    UINT        dpi = 96;
    bool        useMonoFont = false;
    bool        showRefresh = false;
    std::wstring (*buildTextFn)(void* userCtx) = nullptr;
    void*       userCtx = nullptr;
    const wchar_t* linkLabel = nullptr;
    const wchar_t* linkUrl   = nullptr;
    const wchar_t* link2Label = nullptr;
    const wchar_t* link2Url   = nullptr;
    const wchar_t* link3Label = nullptr;
    const wchar_t* link3Url   = nullptr;
    std::wstring currentText;
};

inline void LayoutTextModal(HWND hwnd, TextModalState* st) {
    if (!st) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int m = ScalePx(12, st->dpi);
    int btnH = ScalePx(28, st->dpi);
    int btnW = ScalePx(98, st->dpi);
    int gap  = ScalePx(8, st->dpi);
    int btnY = h - m - btnH;

    if (st->hEdit) {
        MoveWindow(st->hEdit, m, m, std::max<int>(100, w - m * 2), std::max<int>(80, btnY - m - gap), TRUE);
    }
    int curX = w - m - btnW;
    if (st->hBtnClose) { MoveWindow(st->hBtnClose, curX, btnY, btnW, btnH, TRUE); curX -= btnW + gap; }
    if (st->hBtnCopy)  { MoveWindow(st->hBtnCopy,  curX, btnY, btnW, btnH, TRUE); curX -= btnW + gap; }
    if (st->hBtnRefresh && st->showRefresh) {
        MoveWindow(st->hBtnRefresh, m, btnY, ScalePx(110, st->dpi), btnH, TRUE);
    } else if (st->linkLabel && st->linkUrl) {
        int lx = m;
        int w1 = ScalePx((st->link2Label && st->link2Url) ? 124 : 150, st->dpi);
        HWND hBtnLink = GetDlgItem(hwnd, IDC_DLG_BTN_LINK);
        if (hBtnLink) { MoveWindow(hBtnLink, lx, btnY, w1, btnH, TRUE); lx += w1 + ScalePx(6, st->dpi); }
        if (st->link2Label && st->link2Url) {
            int w2 = ScalePx(88, st->dpi);
            HWND hBtnLink2 = GetDlgItem(hwnd, IDC_DLG_BTN_LINK2);
            if (hBtnLink2) { MoveWindow(hBtnLink2, lx, btnY, w2, btnH, TRUE); lx += w2 + ScalePx(6, st->dpi); }
        }
        if (st->link3Label && st->link3Url) {
            int w3 = ScalePx(88, st->dpi);
            HWND hBtnLink3 = GetDlgItem(hwnd, IDC_DLG_BTN_LINK3);
            if (hBtnLink3) MoveWindow(hBtnLink3, lx, btnY, w3, btnH, TRUE);
        }
    }
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

inline LRESULT CALLBACK TextModalProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<TextModalState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (uMsg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<TextModalState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        {
            HINSTANCE hInst = GetModuleHandleW(NULL);
            HANDLE hIcoBig = LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
            HANDLE hIcoSm  = LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
            if (hIcoBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hIcoBig));
            if (hIcoSm)  SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hIcoSm));
        }

        st->hFont = CreateFontW(
            -ScalePx(st->useMonoFont ? 13 : 14, st->dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            st->useMonoFont ? (FIXED_PITCH | FF_MODERN) : (DEFAULT_PITCH | FF_SWISS),
            st->useMonoFont ? L"Consolas" : L"Segoe UI");
        HFONT hBtnFont = CreateFontW(
            -ScalePx(13, st->dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        st->hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_VISIBLE | WS_CHILD | WS_TABSTOP | ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_TEXT_CONTENT)), NULL, NULL);
        SendMessageW(st->hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
        SendMessageW(st->hEdit, EM_SETLIMITTEXT, 65536, 0);

        if (st->showRefresh) {
            st->hBtnRefresh = CreateWindowW(L"BUTTON", Tr(StrId::DLG_BTN_REFRESH),
                WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                0, 0, 100, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_BTN_REFRESH)), NULL, NULL);
            SendMessageW(st->hBtnRefresh, WM_SETFONT, reinterpret_cast<WPARAM>(hBtnFont), TRUE);
        } else if (st->linkLabel && st->linkUrl) {
            HWND hBtnLink = CreateWindowW(L"BUTTON", st->linkLabel,
                WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                0, 0, 140, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_BTN_LINK)), NULL, NULL);
            SendMessageW(hBtnLink, WM_SETFONT, reinterpret_cast<WPARAM>(hBtnFont), TRUE);
            if (st->link2Label && st->link2Url) {
                HWND hBtnLink2 = CreateWindowW(L"BUTTON", st->link2Label,
                    WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                    0, 0, 90, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_BTN_LINK2)), NULL, NULL);
                SendMessageW(hBtnLink2, WM_SETFONT, reinterpret_cast<WPARAM>(hBtnFont), TRUE);
            }
            if (st->link3Label && st->link3Url) {
                HWND hBtnLink3 = CreateWindowW(L"BUTTON", st->link3Label,
                    WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                    0, 0, 90, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_BTN_LINK3)), NULL, NULL);
                SendMessageW(hBtnLink3, WM_SETFONT, reinterpret_cast<WPARAM>(hBtnFont), TRUE);
            }
        }

        st->hBtnCopy = CreateWindowW(L"BUTTON", Tr(StrId::DLG_BTN_COPY),
            WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 100, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_BTN_COPY)), NULL, NULL);
        SendMessageW(st->hBtnCopy, WM_SETFONT, reinterpret_cast<WPARAM>(hBtnFont), TRUE);

        st->hBtnClose = CreateWindowW(L"BUTTON", Tr(StrId::DLG_BTN_CLOSE),
            WS_VISIBLE | WS_CHILD | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 100, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_BTN_CLOSE)), NULL, NULL);
        SendMessageW(st->hBtnClose, WM_SETFONT, reinterpret_cast<WPARAM>(hBtnFont), TRUE);
        // Guardar fuente de botones en propiedad para liberarla en WM_DESTROY
        SetPropW(hwnd, L"M360BtnFont", hBtnFont);

        if (st->buildTextFn) st->currentText = st->buildTextFn(st->userCtx);
        SetWindowTextW(st->hEdit, st->currentText.c_str());
        LayoutTextModal(hwnd, st);
        SetFocus(st->hBtnClose);
        return 0;
    }
    case WM_SIZE:
        LayoutTextModal(hwnd, st);
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_DLG_BTN_CLOSE || id == IDCANCEL || id == IDOK) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_DLG_BTN_COPY && st) {
            CopyStringToClipboard(hwnd, st->currentText);
            MessageBoxW(hwnd, Tr(StrId::DLG_COPIED_OK), Tr(StrId::DLG_BTN_COPY), MB_ICONINFORMATION);
            return 0;
        }
        if (id == IDC_DLG_BTN_REFRESH && st && st->buildTextFn) {
            st->currentText = st->buildTextFn(st->userCtx);
            SetWindowTextW(st->hEdit, st->currentText.c_str());
            return 0;
        }
        if (id == IDC_DLG_BTN_LINK && st && st->linkUrl) {
            ShellExecuteW(hwnd, L"open", st->linkUrl, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        }
        if (id == IDC_DLG_BTN_LINK2 && st && st->link2Url) {
            ShellExecuteW(hwnd, L"open", st->link2Url, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        }
        if (id == IDC_DLG_BTN_LINK3 && st && st->link3Url) {
            ShellExecuteW(hwnd, L"open", st->link3Url, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: {
        HFONT hBtnFont = reinterpret_cast<HFONT>(RemovePropW(hwnd, L"M360BtnFont"));
        if (hBtnFont) DeleteObject(hBtnFont);
        if (st && st->hFont) { DeleteObject(st->hFont); st->hFont = NULL; }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

inline void ShowTextModalDialog(HWND hParent, UINT dpi, const wchar_t* title,
                                int baseW, int baseH, bool useMono, bool showRefresh,
                                std::wstring (*buildTextFn)(void*), void* userCtx,
                                const wchar_t* linkLabel = nullptr, const wchar_t* linkUrl = nullptr,
                                const wchar_t* link2Label = nullptr, const wchar_t* link2Url = nullptr,
                                const wchar_t* link3Label = nullptr, const wchar_t* link3Url = nullptr) {
    static bool s_registered = false;
    const wchar_t* kCls = L"Monitor360TextModalClass";
    HINSTANCE hInst = GetModuleHandleW(NULL);
    if (!s_registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc   = TextModalProc;
        wc.hInstance     = hInst;
        wc.lpszClassName = kCls;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        s_registered = true;
    }

    TextModalState st{};
    st.dpi         = dpi;
    st.useMonoFont = useMono;
    st.showRefresh = showRefresh;
    st.buildTextFn = buildTextFn;
    st.userCtx     = userCtx;
    st.linkLabel   = linkLabel;
    st.linkUrl     = linkUrl;
    st.link2Label  = link2Label;
    st.link2Url    = link2Url;
    st.link3Label  = link3Label;
    st.link3Url    = link3Url;

    int w = ScalePx(baseW, dpi);
    int h = ScalePx(baseH, dpi);
    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, title,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
        0, 0, w, h, hParent, NULL, hInst, &st);
    if (!hDlg) return;
    PositionCenteredOnParent(hDlg, hParent, w, h);
    RunModalLoop(hParent, hDlg);
}

// ============================================================================
// Constructores de texto para Ayuda, Diagnostico y Acerca de
// ============================================================================
inline std::wstring BuildHelpText(void*) {
    if (GetCurrentLang() == UiLang::EN) {
        return
            L"=== MONITOR 360 v1.0.0 \u2014 KEYBOARD SHORTCUTS & QUICK GUIDE ===\r\n\r\n"
            L"[Global Accelerators]\r\n"
            L"  Ctrl + O           Open audio files (local / multichannel / Atmos / IAMF)\r\n"
            L"  Ctrl + V           Paste YouTube URL from clipboard and play (outside text fields)\r\n"
            L"  Ctrl + R           Confirm and re-render active E-AC-3 JOC track from scratch\r\n"
            L"  Ctrl + E           Export video of the 3D Room, Radar and Level Meters\r\n"
            L"  Ctrl + Left/Right  Previous / Next track in playlist\r\n"
            L"  F1                 Open this Help & Shortcuts window\r\n\r\n"
            L"[Focus-Safe Playback & Spatial Controls]\r\n"
            L"  Space              Play / Pause (safe outside text/combo controls)\r\n"
            L"  Left / Right       Seek -5 s / +5 s\r\n"
            L"  Up / Down          Master Volume +5% / -5%\r\n"
            L"  G                  Toggle Room Geometry (ITU Trapezoid / Square)\r\n"
            L"  I                  Toggle 3D Object IDs overlay\r\n"
            L"  0                  Smoothly return Head Orientation to Front (0\u00B0)\r\n"
            L"  Enter / Delete     Play or remove selected item when Playlist is focused\r\n\r\n"
            L"[Interactive Tips]\r\n"
            L"  \u2022 Drag & drop local audio files directly onto the window.\r\n"
            L"  \u2022 Drag on the 3D Room to orbit 360\u00B0, scroll wheel to zoom, double-click to reset view.\r\n"
            L"  \u2022 Right-click the 3D Room for camera presets, or single-click to toggle Object IDs.\r\n"
            L"  \u2022 Click S (Solo), M (Mute) or \u21BB (Reset) under the vertical meters (auto-adapts to 5.1\u20137.1.4).\r\n"
            L"  \u2022 Click a synced lyric line in the Lyrics tab to seek directly to that timestamp.\r\n"
            L"  \u2022 Use View -> Monitor Mode to maximize the 3D Room, Radar and Level Meters.\r\n"
            L"  \u2022 Use View -> Show Technical Details in Track Info to inspect underruns, buffer and cache telemetry.\r\n"
            L"  \u2022 Use File -> Manage %TEMP% Caches to inspect and selectively delete rendered JOC/YouTube caches.";
    }
    return
        L"=== MONITOR 360 v1.0.0 \u2014 ATAJOS DE TECLADO Y GU\u00CDA R\u00C1PIDA ===\r\n\r\n"
        L"[Aceleradores Globales]\r\n"
        L"  Ctrl + O           Abrir archivos de audio (WAV/FLAC hasta 7.1.4, Atmos ADM/JOC, IAMF)\r\n"
        L"  Ctrl + V           Pegar enlace de YouTube y reproducir (fuera de campos de texto)\r\n"
        L"  Ctrl + R           Confirmar y re-renderizar pista E-AC-3 JOC activa desde cero\r\n"
        L"  Ctrl + E           Exportar video de la Sala 3D, Radar y Medidores\r\n"
        L"  Ctrl + Izq / Der   Pista anterior / siguiente en la lista\r\n"
        L"  F1                 Abrir esta ventana de Ayuda y Atajos\r\n\r\n"
        L"[Atajos R\u00E1pidos Seguros por Foco]\r\n"
        L"  Espacio            Pausar / Reanudar (sin interferir al escribir)\r\n"
        L"  Izq / Der          Retroceder / Avanzar 5 segundos\r\n"
        L"  Arriba / Abajo     Subir / Bajar Volumen Master (+5% / -5%)\r\n"
        L"  G                  Cambiar geometr\u00EDa de sala (Trapecio ITU / Cuadrado)\r\n"
        L"  I                  Mostrar / Ocultar IDs num\u00E9ricos de objetos 3D\r\n"
        L"  0                  Centrar orientaci\u00F3n de cabeza al Frente (0\u00B0)\r\n"
        L"  Enter / Supr       Reproducir o eliminar pista al navegar la Lista de Reproducci\u00F3n\r\n\r\n"
        L"[Consejos de Uso]\r\n"
        L"  \u2022 Arrastra y suelta archivos de audio directamente sobre la ventana.\r\n"
        L"  \u2022 Arrastra sobre la Sala 3D para orbitar 360\u00B0, usa la rueda para zoom y doble clic para restablecer.\r\n"
        L"  \u2022 Haz clic derecho en la Sala 3D para elegir vistas de c\u00E1mara, o clic simple para alternar IDs.\r\n"
        L"  \u2022 Usa los botones S (Solo), M (Mute) y \u21BB (Reiniciar) bajo los medidores verticales (adaptables de 5.1 a 7.1.4).\r\n"
        L"  \u2022 Haz clic en cualquier l\u00EDnea de la pesta\u00F1a Letras (.lrc) para saltar a ese instante.\r\n"
        L"  \u2022 Usa Ver -> Modo Monitor para dedicar casi toda la ventana a la Sala 3D y medidores.\r\n"
        L"  \u2022 Usa Ver -> Mostrar detalles t\u00E9cnicos para auditar underruns, b\u00FAfer y telemetr\u00EDa de cach\u00E9.\r\n"
        L"  \u2022 Usa Archivo -> Gestionar cach\u00E9s en %TEMP% para ver y eliminar renders por pista.";
}

inline std::wstring BuildAboutText(void*) {
    if (GetCurrentLang() == UiLang::EN) {
        return
            L"Monitor 360 \u2014 Version 1.0.0\r\n"
            L"Native Windows C++17 / Direct2D Spatial Audio Monitoring Workstation\r\n"
            L"Created by: Rib\u00E9nD\u00EDaz232\r\n"
            L"GitHub: https://github.com/RibenDiaz232\r\n\r\n"
            L"Supported Sources:\r\n"
            L"  \u2022 Multichannel PCM / Lossless up to 7.1.4 (12 discrete channels: WAV, FLAC, etc.)\r\n"
            L"  \u2022 Dolby Atmos ADM BWF masters (RIFF / RF64 zero-cache disk streaming)\r\n"
            L"  \u2022 Dolby Digital Plus E-AC-3 JOC (.m4a / .eac3 via Cavern 2.1 3D/7.1.4 & OpenJOC)\r\n"
            L"  \u2022 Eclipsa Audio IAMF (Channel-based & Ambisonics 1OA / 2OA / 3OA)\r\n"
            L"  \u2022 YouTube multichannel audio (773 IAMF, 328 E-AC-3, 251 Opus via yt-dlp)\r\n\r\n"
            L"Licensing & Architecture:\r\n"
            L"  \u2022 Monitor 360 C++17 core: MIT License\r\n"
            L"  \u2022 CavernCli (.NET 8 bridge): Isolated separate process governed by\r\n"
            L"    Cavern Non-Commercial License (Bence Sg\u00E1netz / VoidXH)\r\n"
            L"  \u2022 Third-party binaries are NOT redistributed; users place them locally\r\n\r\n"
            L"Credits & Third-Party Resources:\r\n"
            L"  \u2022 OpenJOC (Clean-room E-AC-3 JOC decoder, Apache-2.0)\r\n"
            L"    https://github.com/chyinan/OpenJOC/\r\n"
            L"  \u2022 SADIE II HRTF Database (University of York \u2014 via OpenJOC binaural presets)\r\n"
            L"  \u2022 Cavern / Cavernize (VoidX \u2014 Object & 3D spatial engine, Non-Commercial)\r\n"
            L"    https://github.com/VoidXH/Cavern\r\n"
            L"  \u2022 FFmpeg (libavformat, libavcodec, libswresample, libavutil & video export)\r\n"
            L"  \u2022 yt-dlp (YouTube stream & format resolver, Unlicense)\r\n"
            L"  \u2022 Microsoft WASAPI, ISpatialAudioClient, Direct2D, DirectWrite & WMF\r\n\r\n"
            L"Disclaimer:\r\n"
            L"  Monitor 360 is an independent monitoring and acoustic inspection tool.\r\n"
            L"  It is not affiliated with, endorsed by, or certified by Dolby Laboratories,\r\n"
            L"  Google LLC, or the Alliance for Open Media.\r\n\r\n"
            L"Configuration is stored portably in Monitor360.ini next to the executable.";
    }
    return
        L"Monitor 360 \u2014 Versi\u00F3n 1.0.0\r\n"
        L"Estaci\u00F3n nativa de monitoreo y auditor\u00EDa de audio espacial para Windows (C++17 / Direct2D)\r\n"
        L"Creado por: Rib\u00E9nD\u00EDaz232\r\n"
        L"GitHub: https://github.com/RibenDiaz232\r\n\r\n"
        L"Fuentes Soportadas:\r\n"
        L"  \u2022 Audio multicanal PCM / sin p\u00E9rdida hasta 7.1.4 (12 canales discretos: WAV, FLAC, etc.)\r\n"
        L"  \u2022 Maestros Dolby Atmos ADM BWF (RIFF / RF64 en streaming directo sin cach\u00E9)\r\n"
        L"  \u2022 Dolby Digital Plus E-AC-3 JOC (.m4a / .eac3 mediante Cavern 2.1 3D/7.1.4 y OpenJOC)\r\n"
        L"  \u2022 Eclipsa Audio IAMF (Basado en canales y Ambisonics 1OA / 2OA / 3OA)\r\n"
        L"  \u2022 Audio multicanal de YouTube (773 IAMF, 328 E-AC-3, 251 Opus mediante yt-dlp)\r\n\r\n"
        L"Licenciamiento y Arquitectura:\r\n"
        L"  \u2022 N\u00FAcleo C++17 de Monitor 360: Licencia MIT\r\n"
        L"  \u2022 CavernCli (puente .NET 8): Proceso aislado regido por la licencia\r\n"
        L"    no comercial de Cavern (Bence Sg\u00E1netz / VoidXH)\r\n"
        L"  \u2022 No se redistribuyen binarios de terceros; el usuario los instala aparte\r\n\r\n"
        L"Cr\u00E9ditos y Recursos de Terceros:\r\n"
        L"  \u2022 OpenJOC (Decodificador E-AC-3 JOC clean-room, Apache-2.0)\r\n"
        L"    https://github.com/chyinan/OpenJOC/\r\n"
        L"  \u2022 Base HRTF SADIE II (Universidad de York \u2014 v\u00EDa perfiles binaurales OpenJOC)\r\n"
        L"  \u2022 Cavern / Cavernize (VoidX \u2014 Motor espacial y objetos 3D, No Comercial)\r\n"
        L"    https://github.com/VoidXH/Cavern\r\n"
        L"  \u2022 FFmpeg (libavformat, libavcodec, libswresample, libavutil y exportaci\u00F3n)\r\n"
        L"  \u2022 yt-dlp (Resoluci\u00F3n de flujos y formatos de YouTube, Unlicense)\r\n"
        L"  \u2022 Microsoft WASAPI, ISpatialAudioClient, Direct2D, DirectWrite y WMF\r\n\r\n"
        L"Descargo de Responsabilidad:\r\n"
        L"  Monitor 360 es una herramienta independiente de monitoreo e inspecci\u00F3n ac\u00FAstica.\r\n"
        L"  No est\u00E1 afiliada, avalada ni certificada por Dolby Laboratories, Google LLC ni\r\n"
        L"  Alliance for Open Media.\r\n\r\n"
        L"La configuraci\u00F3n se guarda de forma portable en Monitor360.ini junto al ejecutable.";
}

inline std::wstring BuildDiagnosticsReport(void* userCtx) {
    const auto* ctx = reinterpret_cast<const DiagnosticsContext*>(userCtx);
    bool en = (GetCurrentLang() == UiLang::EN);

    std::wstring exeDir    = GetExeDirectory();
    std::wstring cavernExe = Joc714RamEngine::FindCavernCliPath();
    if (cavernExe.empty() && !exeDir.empty()) {
        const wchar_t* extraCavern[2] = {
            L"\\tools\\CavernCli.exe",
            L"\\CavernCli\\bin\\Release\\net8.0\\CavernCli.exe"
        };
        for (const wchar_t* rel : extraCavern) {
            std::wstring cand = exeDir + rel;
            DWORD a = GetFileAttributesW(cand.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) {
                cavernExe = cand;
                break;
            }
        }
    }
    if (cavernExe.empty()) cavernExe = FindBinaryInExeDirOrPath(L"CavernCli.exe");

    std::wstring openJoc   = FindBinaryInExeDirOrPath(L"openjoc_capi.dll");
    std::wstring ytDlp     = FindBinaryInExeDirOrPath(L"yt-dlp.exe");
    std::wstring ffmpegExe = FindBinaryInExeDirOrPath(L"ffmpeg.exe");

    bool openJocLoadable = false;
    if (!openJoc.empty()) {
        HMODULE hTest = LoadLibraryW(openJoc.c_str());
        if (hTest) {
            openJocLoadable = true;
            FreeLibrary(hTest);
        }
    }

    SpatialAudioCaps spCaps{};
    if (ctx && ctx->probeSpatialFn) {
        spCaps = ctx->probeSpatialFn();
    }

    // Medir uso real de disco de los caches en %TEMP%
    auto SumDirPhysical = [](const std::wstring& dir, int& outCount) -> uint64_t {
        outCount = 0;
        uint64_t total = 0;
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\*.*").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return 0;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (_wcsicmp(fd.cFileName, L"cache_index.ini") == 0) continue;
            std::wstring fp = dir + L"\\" + fd.cFileName;
            uint64_t logSz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            total += JocDiskCacheUtils::GetPhysicalFileSize(fp, logSz);
            outCount++;
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
        return total;
    };

    std::wstring jocDir = JocDiskCacheUtils::GetCacheDir();
    wchar_t tmp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    std::wstring ytDir = std::wstring(tmp) + L"Monitor360_YtCache";

    int jocFiles = 0, ytFiles = 0;
    uint64_t jocBytes = SumDirPhysical(jocDir, jocFiles);
    uint64_t ytBytes  = SumDirPhysical(ytDir,  ytFiles);

    const wchar_t* okTag   = L"[OK]";
    const wchar_t* missTag = en ? L"[MISSING]" : L"[NO ENCONTRADO]";
    const wchar_t* optTag  = en ? L"[Optional / Not found]" : L"[Opcional / No encontrado]";
    const wchar_t* yesStr  = en ? L"Yes" : L"S\u00ED";
    const wchar_t* noStr   = L"No";

    wchar_t buf[4096];
    std::swprintf(buf, 4096,
        L"=== %ls ===\r\n\r\n"
        L"[%ls]\r\n"
        L"  CavernCli.exe    : %ls %ls\r\n"
        L"  openjoc_capi.dll : %ls %ls%ls\r\n"
        L"  yt-dlp.exe       : %ls %ls\r\n"
        L"  ffmpeg.exe       : %ls %ls\r\n"
        L"  FFmpeg (Libs)    : %ls\r\n\r\n"
        L"[Windows Spatial Audio (ISpatialAudioClient)]\r\n"
        L"  %ls : %ls\r\n"
        L"  %ls : %u\r\n"
        L"  %ls : %ls\r\n"
        L"  %ls : %ls\r\n"
        L"  %ls : %u Hz\r\n"
        L"  %ls : %d ch (%ls)\r\n\r\n"
        L"[%ls]\r\n"
        L"  Direct2D / DWrite: %ls\r\n"
        L"  DPI              : %u DPI (%u%%)\r\n"
        L"  %ls : %ls\r\n"
        L"  Monitor360.ini   : %ls\r\n\r\n"
        L"[%%TEMP%% %ls]\r\n"
        L"  JOC Cache        : %d %ls (%.1f MiB) -> %ls\r\n"
        L"  YouTube Cache    : %d %ls (%.1f MiB) -> %ls",
        en ? L"MONITOR 360 v1.0.0 \u2014 LIVE ENGINE DIAGNOSTICS" : L"MONITOR 360 v1.0.0 \u2014 DIAGN\u00D3STICO EN VIVO DE MOTORES",
        en ? L"External Engines & Tools" : L"Motores y Utilitarios Externos",
        cavernExe.empty() ? missTag : okTag, cavernExe.c_str(),
        openJoc.empty() ? missTag : okTag, openJoc.c_str(),
        (!openJoc.empty() && !openJocLoadable) ? (en ? L" (LoadLibrary failed)" : L" (fall\u00F3 LoadLibrary)") : L"",
        ytDlp.empty() ? missTag : okTag, ytDlp.c_str(),
        ffmpegExe.empty() ? optTag : okTag, ffmpegExe.c_str(),
        (ctx && !ctx->ffmpegVersionSummary.empty()) ? ctx->ffmpegVersionSummary.c_str() : L"Linked",
        en ? L"Spatial Audio Enabled" : L"Sonido Espacial Disponible", spCaps.available ? yesStr : noStr,
        en ? L"Max Dynamic 3D Objects" : L"M\u00E1x. Objetos Din\u00E1micos 3D", spCaps.maxDynamicObjects,
        en ? L"Dynamic 11 Obj + LFE  " : L"Modo Din\u00E1mico 11 Obj + LFE", spCaps.supportsDynamic11 ? yesStr : noStr,
        en ? L"Static 7.1.4 Bed      " : L"Cama Est\u00E1tica 7.1.4       ", spCaps.supportsStatic714 ? yesStr : noStr,
        en ? L"Native Sample Rate    " : L"Muestreo Nativo           ", spCaps.nativeSampleRate,
        en ? L"Active Output Session " : L"Sesi\u00F3n de Salida Activa   ",
        ctx ? ctx->activeOutChannels : 0,
        (ctx && ctx->spatialActive) ? (ctx->spatialDynamic ? L"Spatial 3D Dynamic" : L"Spatial 7.1.4 Bed")
                                    : (en ? L"Standard WASAPI" : L"WASAPI Est\u00E1ndar"),
        en ? L"Graphics & Environment" : L"Gr\u00E1ficos y Entorno",
        (ctx && ctx->d2dActive) ? okTag : L"GDI Fallback",
        ctx ? ctx->windowDpi : 96u, ctx ? static_cast<unsigned>(MulDiv(static_cast<int>(ctx->windowDpi), 100, 96)) : 100u,
        en ? L"Executable Dir  " : L"Carpeta del .exe", exeDir.c_str(),
        (ctx && !ctx->iniFilePath.empty()) ? ctx->iniFilePath.c_str() : L"Monitor360.ini",
        en ? L"Temporary Caches" : L"Cach\u00E9s Temporales",
        jocFiles, en ? L"files" : L"archivos", static_cast<double>(jocBytes) / (1024.0 * 1024.0), jocDir.c_str(),
        ytFiles,  en ? L"files" : L"archivos", static_cast<double>(ytBytes)  / (1024.0 * 1024.0), ytDir.c_str());

    return std::wstring(buf);
}

inline void ShowHelpShortcutsDialog(HWND hParent, UINT dpi) {
    ShowTextModalDialog(hParent, dpi, Tr(StrId::MSG_HELP_QUICK_T), 620, 440, true, false, &BuildHelpText, nullptr);
}

inline void ShowAboutDialog(HWND hParent, UINT dpi) {
    ShowTextModalDialog(hParent, dpi, Tr(StrId::MSG_ABOUT_TITLE), 690, 490, false, false, &BuildAboutText, nullptr,
                        Tr(StrId::DLG_BTN_GITHUB),  L"https://github.com/RibenDiaz232",
                        Tr(StrId::DLG_BTN_OPENJOC), L"https://github.com/chyinan/OpenJOC/",
                        Tr(StrId::DLG_BTN_CAVERN),  L"https://github.com/VoidXH/Cavern");
}

inline void ShowEngineDiagnosticsDialog(HWND hParent, UINT dpi, DiagnosticsContext ctx) {
    ctx.windowDpi = dpi;
    ShowTextModalDialog(hParent, dpi, Tr(StrId::DLG_DIAG_TITLE), 690, 460, true, true, &BuildDiagnosticsReport, &ctx);
}

// ============================================================================
// 2. Dialogo Gestor Agrupado Maestro-Detalle de Cache en %TEMP%
// ============================================================================
struct CacheFileEntry {
    std::wstring fullPath;
    std::wstring fileName;
    std::wstring engineLabel;
    std::wstring shortTag;
    uint64_t     physBytes = 0;
    bool         isJoc = false;
    bool         inUse = false;
};

struct CacheTrackGroup {
    std::wstring groupKey;
    std::wstring trackDisplay;
    std::wstring summaryEngines;
    std::wstring ytVideoId;
    uint64_t     totalBytes = 0;
    bool         isJoc = false;
    bool         anyInUse = false;
    std::vector<CacheFileEntry> files;
};

struct CacheManagerState {
    HWND hLblSummary  = NULL;
    HWND hListMaster  = NULL;
    HWND hLblDetail   = NULL;
    HWND hListDetail  = NULL;
    HWND hBtnSelInact = NULL;
    HWND hBtnDelSel   = NULL;
    HWND hBtnDelDet   = NULL;
    HWND hBtnClrAll   = NULL;
    HWND hBtnRefresh  = NULL;
    HWND hBtnClose    = NULL;
    HFONT hFont       = NULL;
    UINT  dpi         = 96;
    CacheManagerCallbacks cb{};
    std::vector<CacheTrackGroup> groups;
    int   selectedGroupIdx = -1;
};

inline bool LvGetCheck(HWND hLv, int row) {
    UINT st = static_cast<UINT>(SendMessageW(hLv, LVM_GETITEMSTATE, static_cast<WPARAM>(row), LVIS_STATEIMAGEMASK));
    return ((st >> 12) > 1);
}

inline void LvSetCheck(HWND hLv, int row, bool checked) {
    LVITEMW lvi{};
    lvi.stateMask = LVIS_STATEIMAGEMASK;
    lvi.state     = INDEXTOSTATEIMAGEMASK(checked ? 2 : 1);
    SendMessageW(hLv, LVM_SETITEMSTATE, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&lvi));
}

inline void LvSelectRow(HWND hLv, int row) {
    LVITEMW lvi{};
    lvi.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    lvi.state     = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(hLv, LVM_SETITEMSTATE, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&lvi));
    SendMessageW(hLv, LVM_ENSUREVISIBLE, static_cast<WPARAM>(row), FALSE);
}

inline std::wstring FormatDiskSize(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes >= 1024ULL * 1024ULL) {
        std::swprintf(buf, 64, L"%.1f MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::swprintf(buf, 64, L"%.0f KiB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

inline void PopulateCacheDetailList(CacheManagerState* st, int groupIdx) {
    if (!st || !st->hListDetail) return;
    st->selectedGroupIdx = groupIdx;

    SendMessageW(st->hListDetail, WM_SETREDRAW, FALSE, 0);
    SendMessageW(st->hListDetail, LVM_DELETEALLITEMS, 0, 0);

    if (groupIdx >= 0 && groupIdx < static_cast<int>(st->groups.size())) {
        const auto& grp = st->groups[groupIdx];
        auto SetSubW = [&](int rowIdx, int colIdx, const wchar_t* text) {
            LVITEMW sub{};
            sub.iSubItem = colIdx;
            sub.pszText  = const_cast<LPWSTR>(text);
            SendMessageW(st->hListDetail, LVM_SETITEMTEXTW, static_cast<WPARAM>(rowIdx), reinterpret_cast<LPARAM>(&sub));
        };
        for (int i = 0; i < static_cast<int>(grp.files.size()); ++i) {
            const auto& f = grp.files[i];
            LVITEMW lvi{};
            lvi.mask    = LVIF_TEXT;
            lvi.iItem   = i;
            lvi.pszText = const_cast<LPWSTR>(f.engineLabel.c_str());
            SendMessageW(st->hListDetail, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&lvi));

            std::wstring szTxt = FormatDiskSize(f.physBytes);
            const wchar_t* stTxt = f.inUse ? Tr(StrId::DLG_CACHE_ST_ACTIVE) : Tr(StrId::DLG_CACHE_ST_IDLE);
            SetSubW(i, 1, szTxt.c_str());
            SetSubW(i, 2, stTxt);
            SetSubW(i, 3, f.fileName.c_str());
        }
    }

    SendMessageW(st->hListDetail, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(st->hListDetail, NULL, TRUE);
}

inline void PopulateCacheManagerList(CacheManagerState* st) {
    if (!st || !st->hListMaster) return;
    st->groups.clear();
    st->selectedGroupIdx = -1;

    std::vector<PlaylistCacheHint> hints;
    if (st->cb.collectPlaylistHints) {
        st->cb.collectPlaylistHints(hints);
    }

    // Precalcular rutas de cache esperadas para las pistas actualmente cargadas en playlist
    std::vector<std::pair<std::wstring, std::wstring>> knownMap;
    for (const auto& h : hints) {
        if (!h.isYouTubeUrl && !h.sourcePathOrUrl.empty()) {
            std::wstring pObj = JocObjTrackCache::BuildDiskPath(h.sourcePathOrUrl);
            if (!pObj.empty()) knownMap.emplace_back(CacheIndexUtils::ExtractFileName(pObj), h.title);
            std::wstring pCav = JocDiskCacheUtils::BuildCacheFilePath(h.sourcePathOrUrl, JOC_BACKEND_CAVERN);
            if (!pCav.empty()) knownMap.emplace_back(CacheIndexUtils::ExtractFileName(pCav), h.title);
            std::wstring pOjc = JocDiskCacheUtils::BuildCacheFilePath(h.sourcePathOrUrl, JOC_BACKEND_OPENJOC);
            if (!pOjc.empty()) knownMap.emplace_back(CacheIndexUtils::ExtractFileName(pOjc), h.title);
        }
    }

    auto FindOrCreateGroup = [&](const std::wstring& key, bool isJoc, const std::wstring& ytId) -> CacheTrackGroup& {
        for (auto& g : st->groups) {
            if (_wcsicmp(g.groupKey.c_str(), key.c_str()) == 0) return g;
        }
        CacheTrackGroup g{};
        g.groupKey  = key;
        g.isJoc     = isJoc;
        g.ytVideoId = ytId;
        st->groups.push_back(std::move(g));
        return st->groups.back();
    };

    uint64_t jocTotalBytes = 0, ytTotalBytes = 0;
    int totalFileCount = 0;

    auto ScanDirectory = [&](const std::wstring& dir, bool isJocDir) {
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\*.*").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring fn = fd.cFileName;
            if (_wcsicmp(fn.c_str(), L"cache_index.ini") == 0) continue;

            std::wstring fp = dir + L"\\" + fn;
            uint64_t logSz  = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            uint64_t physSz = JocDiskCacheUtils::GetPhysicalFileSize(fp, logSz);
            bool inUse      = (st->cb.isCachePathInUse && st->cb.isCachePathInUse(fp));
            totalFileCount++;

            CacheFileEntry entry{};
            entry.fullPath  = fp;
            entry.fileName  = fn;
            entry.physBytes = physSz;
            entry.isJoc     = isJocDir;
            entry.inUse     = inUse;

            if (isJocDir) {
                jocTotalBytes += physSz;
                if (_wcsnicmp(fn.c_str(), L"joc_obj_", 8) == 0) {
                    entry.engineLabel = Tr(StrId::DLG_CACHE_ENG_OBJ);
                    entry.shortTag    = L"Cav 3D";
                } else if (_wcsnicmp(fn.c_str(), L"joc_ojc_", 8) == 0) {
                    entry.engineLabel = Tr(StrId::DLG_CACHE_ENG_OJC);
                    entry.shortTag    = L"OpenJOC";
                } else {
                    entry.engineLabel = Tr(StrId::DLG_CACHE_ENG_CAV);
                    entry.shortTag    = L"Cav 7.1.4";
                }

                // Extraer hash entre segundo '_' y '.' (ej: joc_obj_<HASH>.m360o)
                std::wstring hashPart;
                if (_wcsnicmp(fn.c_str(), L"joc_", 4) == 0) {
                    size_t u2  = fn.find(L'_', 4);
                    size_t dot = fn.find_last_of(L'.');
                    if (u2 != std::wstring::npos && dot != std::wstring::npos && dot > u2 + 1) {
                        hashPart = fn.substr(u2 + 1, dot - (u2 + 1));
                    }
                }
                std::wstring gKey = hashPart.empty() ? (L"JOCF:" + fn) : (L"JOC:" + hashPart);
                CacheTrackGroup& grp = FindOrCreateGroup(gKey, true, L"");
                grp.totalBytes += physSz;
                if (inUse) grp.anyInUse = true;

                if (grp.trackDisplay.empty()) {
                    for (const auto& kv : knownMap) {
                        if (_wcsicmp(kv.first.c_str(), fn.c_str()) == 0) {
                            grp.trackDisplay = kv.second;
                            break;
                        }
                    }
                    if (grp.trackDisplay.empty()) {
                        std::wstring idxTitle = CacheIndexUtils::LookupCacheEntry(fn);
                        if (!idxTitle.empty()) grp.trackDisplay = idxTitle;
                    }
                }
                grp.files.push_back(std::move(entry));
            } else {
                ytTotalBytes += physSz;
                bool isMeta = (fn.size() >= 5 && _wcsicmp(fn.c_str() + fn.size() - 5, L".meta") == 0);
                std::wstring vidId;
                std::wstring fmtTag;
                if (_wcsnicmp(fn.c_str(), L"yt_", 3) == 0) {
                    size_t dot = fn.find_last_of(L'.');
                    if (isMeta) {
                        vidId = fn.substr(3, dot - 3);
                        fmtTag = L".meta";
                    } else {
                        size_t sep = (dot != std::wstring::npos) ? fn.rfind(L'_', dot) : std::wstring::npos;
                        if (sep != std::wstring::npos && sep > 3) {
                            vidId  = fn.substr(3, sep - 3);
                            fmtTag = fn.substr(sep + 1, dot - (sep + 1));
                        } else if (dot != std::wstring::npos && dot > 3) {
                            vidId  = fn.substr(3, dot - 3);
                            fmtTag = L"YT";
                        }
                    }
                }

                if (isMeta) {
                    entry.engineLabel = Tr(StrId::DLG_CACHE_ENG_META);
                    entry.shortTag    = L".meta";
                } else {
                    entry.engineLabel = fmtTag.empty()
                        ? std::wstring(Tr(StrId::DLG_CACHE_ENG_YT))
                        : (std::wstring(Tr(StrId::DLG_CACHE_ENG_YT)) + L" [" + fmtTag + L"]");
                    entry.shortTag    = fmtTag.empty() ? L"YT" : fmtTag;
                }

                std::wstring gKey = vidId.empty() ? (L"YTF:" + fn) : (L"YT:" + vidId);
                CacheTrackGroup& grp = FindOrCreateGroup(gKey, false, vidId);
                grp.totalBytes += physSz;
                if (inUse) grp.anyInUse = true;

                if (grp.trackDisplay.empty() && !vidId.empty()) {
                    for (const auto& h : hints) {
                        if (h.isYouTubeUrl && !h.ytVideoId.empty() && _wcsicmp(h.ytVideoId.c_str(), vidId.c_str()) == 0) {
                            grp.trackDisplay = h.title;
                            break;
                        }
                    }
                    if (grp.trackDisplay.empty()) {
                        std::wstring idxTitle = CacheIndexUtils::LookupYtTitle(vidId);
                        if (!idxTitle.empty()) grp.trackDisplay = idxTitle;
                    }
                }
                grp.files.push_back(std::move(entry));
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    };

    ScanDirectory(JocDiskCacheUtils::GetCacheDir(), true);
    wchar_t tmp[MAX_PATH] = L"";
    if (GetTempPathW(MAX_PATH, tmp) > 0) {
        ScanDirectory(std::wstring(tmp) + L"Monitor360_YtCache", false);
    }

    // Completar titulos fallback y resumen de motores por grupo
    for (auto& g : st->groups) {
        if (g.trackDisplay.empty()) {
            if (g.isJoc) {
                std::wstring hashHint = (g.groupKey.rfind(L"JOC:", 0) == 0 && g.groupKey.size() > 4)
                    ? (L" (" + g.groupKey.substr(4, std::min<size_t>(8, g.groupKey.size() - 4)) + L")")
                    : L"";
                g.trackDisplay = std::wstring(Tr(StrId::DLG_CACHE_UNINDEXED)) + hashHint;
            } else if (!g.ytVideoId.empty()) {
                g.trackDisplay = L"YouTube (" + g.ytVideoId + L")";
            } else {
                g.trackDisplay = g.files.empty() ? g.groupKey : g.files[0].fileName;
            }
        }
        std::sort(g.files.begin(), g.files.end(), [](const CacheFileEntry& a, const CacheFileEntry& b) {
            if (a.inUse != b.inUse) return a.inUse > b.inUse;
            return a.physBytes > b.physBytes;
        });
        for (size_t i = 0; i < g.files.size(); ++i) {
            if (i > 0) g.summaryEngines += L" + ";
            g.summaryEngines += g.files[i].shortTag;
        }
    }

    // Ordenar grupos: activos primero, luego por mayor tamano total en disco
    std::sort(st->groups.begin(), st->groups.end(), [](const CacheTrackGroup& a, const CacheTrackGroup& b) {
        if (a.anyInUse != b.anyInUse) return a.anyInUse > b.anyInUse;
        return a.totalBytes > b.totalBytes;
    });

    SendMessageW(st->hListMaster, WM_SETREDRAW, FALSE, 0);
    SendMessageW(st->hListMaster, LVM_DELETEALLITEMS, 0, 0);
    auto SetSubW = [&](int rowIdx, int colIdx, const wchar_t* text) {
        LVITEMW sub{};
        sub.iSubItem = colIdx;
        sub.pszText  = const_cast<LPWSTR>(text);
        SendMessageW(st->hListMaster, LVM_SETITEMTEXTW, static_cast<WPARAM>(rowIdx), reinterpret_cast<LPARAM>(&sub));
    };
    for (int i = 0; i < static_cast<int>(st->groups.size()); ++i) {
        const auto& g = st->groups[i];
        LVITEMW lvi{};
        lvi.mask    = LVIF_TEXT;
        lvi.iItem   = i;
        lvi.pszText = const_cast<LPWSTR>(g.trackDisplay.c_str());
        SendMessageW(st->hListMaster, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&lvi));

        std::wstring szTxt = FormatDiskSize(g.totalBytes);
        const wchar_t* stTxt = g.anyInUse ? Tr(StrId::DLG_CACHE_ST_ACTIVE) : Tr(StrId::DLG_CACHE_ST_IDLE);
        SetSubW(i, 1, g.summaryEngines.c_str());
        SetSubW(i, 2, szTxt.c_str());
        SetSubW(i, 3, stTxt);
    }
    SendMessageW(st->hListMaster, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(st->hListMaster, NULL, TRUE);

    if (!st->groups.empty()) {
        LvSelectRow(st->hListMaster, 0);
        PopulateCacheDetailList(st, 0);
    } else {
        PopulateCacheDetailList(st, -1);
    }

    wchar_t sumBuf[256];
    double totMiB = static_cast<double>(jocTotalBytes + ytTotalBytes) / (1024.0 * 1024.0);
    double jocMiB = static_cast<double>(jocTotalBytes) / (1024.0 * 1024.0);
    double ytMiB  = static_cast<double>(ytTotalBytes)  / (1024.0 * 1024.0);
    std::swprintf(sumBuf, 256, Tr(StrId::DLG_CACHE_SUM_FMT),
                  static_cast<int>(st->groups.size()), totalFileCount, totMiB, jocMiB, ytMiB);
    if (st->hLblSummary) SetWindowTextW(st->hLblSummary, sumBuf);
}

inline void LayoutCacheManager(HWND hwnd, CacheManagerState* st) {
    if (!st) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int m = ScalePx(12, st->dpi);
    int gap = ScalePx(7, st->dpi);
    int lblH = ScalePx(20, st->dpi);
    int btnH = ScalePx(28, st->dpi);
    int btnY = h - m - btnH;

    if (st->hLblSummary) MoveWindow(st->hLblSummary, m, m, std::max<int>(100, w - m * 2), lblH, TRUE);

    int topListY = m + lblH + ScalePx(6, st->dpi);
    int contentH = std::max<int>(180, btnY - topListY - gap);
    int detLblH  = ScalePx(19, st->dpi);
    int masterH  = std::max<int>(90, static_cast<int>((contentH - detLblH - gap * 2) * 0.58f));
    int detailY  = topListY + masterH + gap + detLblH + ScalePx(4, st->dpi);
    int detailH  = std::max<int>(70, btnY - detailY - gap);

    if (st->hListMaster) MoveWindow(st->hListMaster, m, topListY, std::max<int>(100, w - m * 2), masterH, TRUE);
    if (st->hLblDetail)  MoveWindow(st->hLblDetail,  m, topListY + masterH + gap, std::max<int>(100, w - m * 2), detLblH, TRUE);
    if (st->hListDetail) MoveWindow(st->hListDetail, m, detailY, std::max<int>(100, w - m * 2), detailH, TRUE);

    int xL = m;
    int wSelIn = ScalePx(116, st->dpi);
    int wDelGr = ScalePx(162, st->dpi);
    int wDelDt = ScalePx(168, st->dpi);
    int wClr   = ScalePx(100, st->dpi);
    if (st->hBtnSelInact) { MoveWindow(st->hBtnSelInact, xL, btnY, wSelIn, btnH, TRUE); xL += wSelIn + gap; }
    if (st->hBtnDelSel)   { MoveWindow(st->hBtnDelSel,   xL, btnY, wDelGr, btnH, TRUE); xL += wDelGr + gap; }
    if (st->hBtnDelDet)   { MoveWindow(st->hBtnDelDet,   xL, btnY, wDelDt, btnH, TRUE); xL += wDelDt + gap; }
    if (st->hBtnClrAll)   { MoveWindow(st->hBtnClrAll,   xL, btnY, wClr,   btnH, TRUE); }

    int wClose = ScalePx(82, st->dpi);
    int wRef   = ScalePx(90, st->dpi);
    if (st->hBtnClose)   MoveWindow(st->hBtnClose,   w - m - wClose, btnY, wClose, btnH, TRUE);
    if (st->hBtnRefresh) MoveWindow(st->hBtnRefresh, w - m - wClose - gap - wRef, btnY, wRef, btnH, TRUE);

    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

enum class CacheDeleteScope {
    CheckedGroups,
    CheckedDetailFiles,
    AllInactive
};

inline void ExecuteCacheDeletion(HWND hwnd, CacheManagerState* st, CacheDeleteScope scope) {
    if (!st) return;
    struct PendingDelete {
        const CacheFileEntry* file = nullptr;
        std::wstring ytVideoId;
    };
    std::vector<PendingDelete> targets;
    uint64_t targetBytes = 0;

    if (scope == CacheDeleteScope::AllInactive) {
        for (const auto& g : st->groups) {
            for (const auto& f : g.files) {
                targets.push_back({ &f, g.ytVideoId });
                targetBytes += f.physBytes;
            }
        }
    } else if (scope == CacheDeleteScope::CheckedGroups) {
        for (size_t gi = 0; gi < st->groups.size(); ++gi) {
            if (LvGetCheck(st->hListMaster, static_cast<int>(gi))) {
                const auto& g = st->groups[gi];
                for (const auto& f : g.files) {
                    targets.push_back({ &f, g.ytVideoId });
                    targetBytes += f.physBytes;
                }
            }
        }
    } else if (scope == CacheDeleteScope::CheckedDetailFiles) {
        if (st->selectedGroupIdx >= 0 && st->selectedGroupIdx < static_cast<int>(st->groups.size())) {
            const auto& g = st->groups[st->selectedGroupIdx];
            for (size_t fi = 0; fi < g.files.size(); ++fi) {
                if (LvGetCheck(st->hListDetail, static_cast<int>(fi))) {
                    targets.push_back({ &g.files[fi], g.ytVideoId });
                    targetBytes += g.files[fi].physBytes;
                }
            }
        }
    }

    if (targets.empty()) {
        MessageBoxW(hwnd, (scope == CacheDeleteScope::AllInactive) ? Tr(StrId::MSG_CACHE_EMPTY) : Tr(StrId::DLG_CACHE_NO_SEL),
                    Tr(StrId::MSG_CACHE_TITLE), MB_ICONINFORMATION);
        return;
    }

    double mib = static_cast<double>(targetBytes) / (1024.0 * 1024.0);
    wchar_t confBuf[384];
    std::swprintf(confBuf, 384,
                  (scope == CacheDeleteScope::AllInactive) ? Tr(StrId::DLG_CACHE_CONF_ALL) : Tr(StrId::DLG_CACHE_CONF_SEL),
                  static_cast<int>(targets.size()), mib);
    UINT iconFlag = (scope == CacheDeleteScope::AllInactive) ? MB_ICONWARNING : MB_ICONQUESTION;
    if (MessageBoxW(hwnd, confBuf, Tr(StrId::MSG_CACHE_TITLE), MB_YESNO | iconFlag) != IDYES) {
        return;
    }

    std::vector<std::wstring> targetPaths;
    targetPaths.reserve(targets.size());
    for (const auto& t : targets) targetPaths.push_back(t.file->fullPath);
    if (st->cb.releaseInactiveHandles) {
        st->cb.releaseInactiveHandles(targetPaths);
    }

    uint64_t freedBytes = 0;
    int removed = 0, skipped = 0;
    std::vector<std::wstring> ytIdsTouched;
    for (const auto& t : targets) {
        if (DeleteFileW(t.file->fullPath.c_str())) {
            freedBytes += t.file->physBytes;
            removed++;
            if (t.file->isJoc) CacheIndexUtils::RemoveCacheEntry(t.file->fileName);
            else if (!t.ytVideoId.empty()) ytIdsTouched.push_back(t.ytVideoId);
        } else {
            skipped++;
        }
    }

    PopulateCacheManagerList(st);
    for (const auto& vid : ytIdsTouched) {
        bool stillExists = false;
        for (const auto& g : st->groups) {
            if (!g.isJoc && _wcsicmp(g.ytVideoId.c_str(), vid.c_str()) == 0) {
                stillExists = true;
                break;
            }
        }
        if (!stillExists) CacheIndexUtils::RemoveYtTitle(vid);
    }

    if (st->cb.onCacheModified) st->cb.onCacheModified();

    wchar_t doneBuf[320];
    double freedMiB = static_cast<double>(freedBytes) / (1024.0 * 1024.0);
    if (skipped > 0) {
        std::swprintf(doneBuf, 320, Tr(StrId::MSG_CACHE_SKIP_FMT), freedMiB, removed, skipped);
    } else {
        std::swprintf(doneBuf, 320, Tr(StrId::MSG_CACHE_DONE_FMT), freedMiB, removed);
    }
    MessageBoxW(hwnd, doneBuf, Tr(StrId::MSG_CACHE_TITLE), MB_ICONINFORMATION);
}

inline LRESULT CALLBACK CacheManagerProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<CacheManagerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (uMsg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        st = reinterpret_cast<CacheManagerState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

        st->hFont = CreateFontW(
            -ScalePx(13, st->dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        st->hLblSummary = CreateWindowW(L"STATIC", L"", WS_VISIBLE | WS_CHILD,
            0, 0, 100, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_LBL_CACHE_SUMMARY)), NULL, NULL);
        SendMessageW(st->hLblSummary, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);

        st->hListMaster = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_VISIBLE | WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_LIST_CACHE)), NULL, NULL);
        SendMessageW(st->hListMaster, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
        SendMessageW(st->hListMaster, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                     LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);

        auto AddCol = [&](HWND hLv, int idx, StrId labelId, int widthPx, int fmt = LVCFMT_LEFT) {
            LVCOLUMNW col{};
            col.mask    = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            col.fmt     = fmt;
            col.cx      = ScalePx(widthPx, st->dpi);
            col.pszText = const_cast<LPWSTR>(Tr(labelId));
            SendMessageW(hLv, LVM_INSERTCOLUMNW, static_cast<WPARAM>(idx), reinterpret_cast<LPARAM>(&col));
        };
        AddCol(st->hListMaster, 0, StrId::DLG_CACHE_COL_TRACK, 325);
        AddCol(st->hListMaster, 1, StrId::DLG_CACHE_COL_ENG,   220);
        AddCol(st->hListMaster, 2, StrId::DLG_CACHE_COL_SIZE,  110, LVCFMT_RIGHT);
        AddCol(st->hListMaster, 3, StrId::DLG_CACHE_COL_STATE,  90);

        st->hLblDetail = CreateWindowW(L"STATIC", Tr(StrId::DLG_CACHE_DETAIL_LBL), WS_VISIBLE | WS_CHILD,
            0, 0, 100, 20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_LBL_CACHE_DETAIL)), NULL, NULL);
        SendMessageW(st->hLblDetail, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);

        st->hListDetail = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
            WS_VISIBLE | WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS,
            0, 0, 100, 100, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_LIST_CACHE_DETAIL)), NULL, NULL);
        SendMessageW(st->hListDetail, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
        SendMessageW(st->hListDetail, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                     LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);

        AddCol(st->hListDetail, 0, StrId::DLG_CACHE_COL_ENG,   205);
        AddCol(st->hListDetail, 1, StrId::DLG_CACHE_COL_SIZE,  105, LVCFMT_RIGHT);
        AddCol(st->hListDetail, 2, StrId::DLG_CACHE_COL_STATE,  85);
        AddCol(st->hListDetail, 3, StrId::DLG_CACHE_COL_FILE,  350);

        auto MakeBtn = [&](StrId labelId, int id, DWORD extraStyle = BS_PUSHBUTTON) -> HWND {
            HWND h = CreateWindowW(L"BUTTON", Tr(labelId), WS_VISIBLE | WS_CHILD | WS_TABSTOP | extraStyle,
                                   0, 0, 100, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), NULL, NULL);
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(st->hFont), TRUE);
            return h;
        };
        st->hBtnSelInact = MakeBtn(StrId::DLG_CACHE_BTN_SELIN,  IDC_DLG_BTN_SELECT_INACTIVE);
        st->hBtnDelSel   = MakeBtn(StrId::DLG_CACHE_BTN_DELSEL, IDC_DLG_BTN_DELETE_SEL);
        st->hBtnDelDet   = MakeBtn(StrId::DLG_CACHE_BTN_DELDET, IDC_DLG_BTN_DELETE_DETAIL);
        st->hBtnClrAll   = MakeBtn(StrId::DLG_CACHE_BTN_CLRALL, IDC_DLG_BTN_CLEAR_ALL);
        st->hBtnRefresh  = MakeBtn(StrId::DLG_BTN_REFRESH,      IDC_DLG_BTN_REFRESH);
        st->hBtnClose    = MakeBtn(StrId::DLG_BTN_CLOSE,        IDC_DLG_BTN_CLOSE, BS_DEFPUSHBUTTON);

        PopulateCacheManagerList(st);
        LayoutCacheManager(hwnd, st);
        SetFocus(st->hListMaster);
        return 0;
    }
    case WM_SIZE:
        LayoutCacheManager(hwnd, st);
        return 0;
    case WM_NOTIFY: {
        LPNMHDR pnm = reinterpret_cast<LPNMHDR>(lParam);
        if (st && pnm && pnm->hwndFrom == st->hListMaster && pnm->code == LVN_ITEMCHANGED) {
            auto* pnmv = reinterpret_cast<LPNMLISTVIEW>(lParam);
            if ((pnmv->uChanged & LVIF_STATE) && (pnmv->uNewState & LVIS_SELECTED)) {
                PopulateCacheDetailList(st, pnmv->iItem);
            }
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_DLG_BTN_CLOSE || id == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDC_DLG_BTN_REFRESH && st) {
            PopulateCacheManagerList(st);
            return 0;
        }
        if (id == IDC_DLG_BTN_SELECT_INACTIVE && st) {
            for (int i = 0; i < static_cast<int>(st->groups.size()); ++i) {
                LvSetCheck(st->hListMaster, i, !st->groups[i].anyInUse);
            }
            return 0;
        }
        if (id == IDC_DLG_BTN_DELETE_SEL && st) {
            ExecuteCacheDeletion(hwnd, st, CacheDeleteScope::CheckedGroups);
            return 0;
        }
        if (id == IDC_DLG_BTN_DELETE_DETAIL && st) {
            ExecuteCacheDeletion(hwnd, st, CacheDeleteScope::CheckedDetailFiles);
            return 0;
        }
        if (id == IDC_DLG_BTN_CLEAR_ALL && st) {
            ExecuteCacheDeletion(hwnd, st, CacheDeleteScope::AllInactive);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (st && st->hFont) { DeleteObject(st->hFont); st->hFont = NULL; }
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

inline void ShowCacheManagerDialog(HWND hParent, UINT dpi, const CacheManagerCallbacks& cb) {
    static bool s_registered = false;
    const wchar_t* kCls = L"Monitor360CacheManagerClass";
    HINSTANCE hInst = GetModuleHandleW(NULL);
    if (!s_registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc   = CacheManagerProc;
        wc.hInstance     = hInst;
        wc.lpszClassName = kCls;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
        RegisterClassW(&wc);
        s_registered = true;
    }

    CacheManagerState st{};
    st.dpi = dpi;
    st.cb  = cb;

    int w = ScalePx(840, dpi);
    int h = ScalePx(540, dpi);
    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kCls, Tr(StrId::DLG_CACHE_TITLE),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
        0, 0, w, h, hParent, NULL, hInst, &st);
    if (!hDlg) return;
    PositionCenteredOnParent(hDlg, hParent, w, h);
    RunModalLoop(hParent, hDlg);
}

} // namespace UiDialogs
