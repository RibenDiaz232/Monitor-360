#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include "i18n.h"

// ============================================================================
// config_ini.h - Persistencia ligera en Monitor360.ini junto al ejecutable
// Usa perfiles privados nativos de Windows (sin escribir en el Registro)
// ============================================================================

struct AppConfig {
    // [General]
    UiLang language          = UiLang::ES;
    bool   showTechnicalInfo = false;

    // [Window]
    bool   hasWindowRect     = false;
    int    winLeft           = 0;
    int    winTop            = 0;
    int    winRight          = 1060;
    int    winBottom         = 920;
    bool   winMaximized      = false;

    // [View]
    bool   showYouTubeBar    = true;
    bool   showControlDeck   = true;
    int    activeTab         = 0;
    bool   showInfoPlaylist  = true;
    bool   showHeadTrack     = true;
    bool   showAudioParams   = true;
    bool   showChannelMatrix = true;
    bool   showJocObjectIds  = true;
    int    cam3DYawDeg       = -22; // -180..180
    int    cam3DPitchDeg     = 18;  // -80..85
    int    cam3DZoomPct      = 100; // 55..220

    // [Audio]
    int    speakerLayoutMode   = 0;     // 0 = Trapecio (ITU), 1 = Cuadrado
    bool   useWindowsSpatial   = true;
    bool   bypassVirtualization= false;
    bool   disableDolbyDrc     = true;
    int    iamfProfile         = 0;     // 0 = Auto..6 = 7.1.4
    int    jocMode             = 0;     // 0 = Off, 1 = Cavern 7.1.4, 2 = OpenJOC, 3 = Cavern 3D Obj
    int    masterGainPct       = 85;    // 10..150
    int    roomReverbPct       = 20;    // 0..100
    int    spatialDepthPct     = 85;    // 0..100
    bool   lfeFilterEnabled    = true;
    int    lfeCutoffHz         = 100;   // 60..160
    int    transitionSpeedMode = 1;     // 0 = Suave (0.08), 1 = Natural (0.16), 2 = Instantanea (1.0)
    int    repeatMode          = 1;     // 0 = Off, 1 = Repeat All, 2 = Repeat One
    bool   shuffleEnabled      = false;

    // [YouTube]
    int    ytCodecPreference   = 0;     // 0 = Auto, 1 = 773, 2 = 328, 3 = 251
};

namespace ConfigIni {

inline std::wstring GetIniPath() {
    wchar_t exePath[MAX_PATH * 2] = L"";
    DWORD len = GetModuleFileNameW(NULL, exePath, static_cast<DWORD>(sizeof(exePath) / sizeof(exePath[0])));
    if (len == 0 || len >= sizeof(exePath) / sizeof(exePath[0])) {
        return L"Monitor360.ini";
    }
    std::wstring path(exePath, len);
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        return path.substr(0, slash + 1) + L"Monitor360.ini";
    }
    return L"Monitor360.ini";
}

// Garantiza archivo UTF-16 LE con BOM al crearlo por primera vez para soporte Unicode completo (CJK, acentos)
inline void EnsureUnicodeIniFile(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) return;

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        const unsigned char bom[2] = { 0xFF, 0xFE };
        DWORD written = 0;
        WriteFile(hFile, bom, sizeof(bom), &written, NULL);
        CloseHandle(hFile);
    }
}

inline void WriteInt(const std::wstring& path, const wchar_t* section, const wchar_t* key, int value) {
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%d", value);
    WritePrivateProfileStringW(section, key, buf, path.c_str());
}

inline void WriteBool(const std::wstring& path, const wchar_t* section, const wchar_t* key, bool value) {
    WritePrivateProfileStringW(section, key, value ? L"1" : L"0", path.c_str());
}

inline bool ReadBool(const std::wstring& path, const wchar_t* section, const wchar_t* key, bool defVal) {
    return GetPrivateProfileIntW(section, key, defVal ? 1 : 0, path.c_str()) != 0;
}

inline int ReadIntClamped(const std::wstring& path, const wchar_t* section, const wchar_t* key,
                          int defVal, int minVal, int maxVal) {
    int v = static_cast<int>(GetPrivateProfileIntW(section, key, defVal, path.c_str()));
    return std::clamp(v, minVal, maxVal);
}

inline AppConfig Load() {
    AppConfig cfg{};
    std::wstring path = GetIniPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return cfg;
    }

    // [General]
    wchar_t langBuf[32] = L"es";
    GetPrivateProfileStringW(L"General", L"Language", L"es", langBuf, 32, path.c_str());
    cfg.language          = ParseLangCode(langBuf);
    cfg.showTechnicalInfo = ReadBool(path, L"General", L"ShowTechnicalInfo", false);

    // [Window]
    cfg.hasWindowRect = ReadBool(path, L"Window", L"HasPlacement", false);
    if (cfg.hasWindowRect) {
        cfg.winLeft      = static_cast<int>(GetPrivateProfileIntW(L"Window", L"Left",   100,  path.c_str()));
        cfg.winTop       = static_cast<int>(GetPrivateProfileIntW(L"Window", L"Top",    60,   path.c_str()));
        cfg.winRight     = static_cast<int>(GetPrivateProfileIntW(L"Window", L"Right",  1160, path.c_str()));
        cfg.winBottom    = static_cast<int>(GetPrivateProfileIntW(L"Window", L"Bottom", 980,  path.c_str()));
        cfg.winMaximized = ReadBool(path, L"Window", L"Maximized", false);
        if ((cfg.winRight - cfg.winLeft) < 600 || (cfg.winBottom - cfg.winTop) < 320) {
            cfg.hasWindowRect = false;
        }
    }

    // [View]
    cfg.showYouTubeBar    = ReadBool(path, L"View", L"ShowYouTubeBar",    true);
    cfg.showInfoPlaylist  = ReadBool(path, L"View", L"ShowInfoPlaylist",  true);
    cfg.showControlDeck   = ReadBool(path, L"View", L"ShowControlDeck",   cfg.showInfoPlaylist);
    cfg.activeTab         = ReadIntClamped(path, L"View", L"ActiveTab",   0, 0, 3);
    cfg.showHeadTrack     = ReadBool(path, L"View", L"ShowHeadTrack",     true);
    cfg.showAudioParams   = ReadBool(path, L"View", L"ShowAudioParams",   true);
    cfg.showChannelMatrix = ReadBool(path, L"View", L"ShowChannelMatrix", true);
    cfg.showJocObjectIds  = ReadBool(path, L"View", L"ShowJocObjectIds",  true);
    cfg.cam3DYawDeg       = ReadIntClamped(path, L"View", L"Cam3DYaw",   -22, -180, 180);
    cfg.cam3DPitchDeg     = ReadIntClamped(path, L"View", L"Cam3DPitch",  18,  -80,  85);
    cfg.cam3DZoomPct      = ReadIntClamped(path, L"View", L"Cam3DZoomPct",100,  55, 220);

    // [Audio]
    cfg.speakerLayoutMode    = ReadIntClamped(path, L"Audio", L"SpeakerLayout",        0, 0, 1);
    cfg.useWindowsSpatial    = ReadBool(path,       L"Audio", L"UseWindowsSpatial",    true);
    cfg.bypassVirtualization = ReadBool(path,       L"Audio", L"BypassVirtualization", false);
    cfg.disableDolbyDrc      = ReadBool(path,       L"Audio", L"DisableDolbyDrc",      true);
    cfg.iamfProfile          = ReadIntClamped(path, L"Audio", L"IamfProfile",          0, 0, 6);
    cfg.jocMode              = ReadIntClamped(path, L"Audio", L"JocMode",              0, 0, 3);
    cfg.masterGainPct        = ReadIntClamped(path, L"Audio", L"MasterGainPct",        85, 10, 150);
    cfg.roomReverbPct        = ReadIntClamped(path, L"Audio", L"RoomReverbPct",        20, 0, 100);
    cfg.spatialDepthPct      = ReadIntClamped(path, L"Audio", L"SpatialDepthPct",      85, 0, 100);
    cfg.lfeFilterEnabled     = ReadBool(path,       L"Audio", L"LfeFilterEnabled",     true);
    cfg.lfeCutoffHz          = ReadIntClamped(path, L"Audio", L"LfeCutoffHz",          100, 60, 160);
    cfg.transitionSpeedMode  = ReadIntClamped(path, L"Audio", L"TransitionSpeedMode",  1, 0, 2);
    cfg.repeatMode           = ReadIntClamped(path, L"Audio", L"RepeatMode",           1, 0, 2);
    cfg.shuffleEnabled       = ReadBool(path,       L"Audio", L"ShuffleEnabled",       false);

    // [YouTube]
    cfg.ytCodecPreference    = ReadIntClamped(path, L"YouTube", L"CodecPreference",    0, 0, 3);

    return cfg;
}

inline void Save(const AppConfig& cfg) {
    std::wstring path = GetIniPath();
    EnsureUnicodeIniFile(path);

    // [General]
    WritePrivateProfileStringW(L"General", L"Language", GetLangCode(cfg.language), path.c_str());
    WriteBool(path, L"General", L"ShowTechnicalInfo", cfg.showTechnicalInfo);

    // [Window]
    WriteBool(path, L"Window", L"HasPlacement", cfg.hasWindowRect);
    if (cfg.hasWindowRect) {
        WriteInt(path,  L"Window", L"Left",      cfg.winLeft);
        WriteInt(path,  L"Window", L"Top",       cfg.winTop);
        WriteInt(path,  L"Window", L"Right",     cfg.winRight);
        WriteInt(path,  L"Window", L"Bottom",    cfg.winBottom);
        WriteBool(path, L"Window", L"Maximized", cfg.winMaximized);
    }

    // [View]
    WriteBool(path, L"View", L"ShowYouTubeBar",    cfg.showYouTubeBar);
    WriteBool(path, L"View", L"ShowControlDeck",   cfg.showControlDeck);
    WriteInt(path,  L"View", L"ActiveTab",         cfg.activeTab);
    WriteBool(path, L"View", L"ShowJocObjectIds",  cfg.showJocObjectIds);
    WriteInt(path,  L"View", L"Cam3DYaw",          cfg.cam3DYawDeg);
    WriteInt(path,  L"View", L"Cam3DPitch",        cfg.cam3DPitchDeg);
    WriteInt(path,  L"View", L"Cam3DZoomPct",      cfg.cam3DZoomPct);

    // [Audio]
    WriteInt(path,  L"Audio", L"SpeakerLayout",        cfg.speakerLayoutMode);
    WriteBool(path, L"Audio", L"UseWindowsSpatial",    cfg.useWindowsSpatial);
    WriteBool(path, L"Audio", L"BypassVirtualization", cfg.bypassVirtualization);
    WriteBool(path, L"Audio", L"DisableDolbyDrc",      cfg.disableDolbyDrc);
    WriteInt(path,  L"Audio", L"IamfProfile",          cfg.iamfProfile);
    WriteInt(path,  L"Audio", L"JocMode",              cfg.jocMode);
    WriteInt(path,  L"Audio", L"MasterGainPct",        cfg.masterGainPct);
    WriteInt(path,  L"Audio", L"RoomReverbPct",        cfg.roomReverbPct);
    WriteInt(path,  L"Audio", L"SpatialDepthPct",      cfg.spatialDepthPct);
    WriteBool(path, L"Audio", L"LfeFilterEnabled",     cfg.lfeFilterEnabled);
    WriteInt(path,  L"Audio", L"LfeCutoffHz",          cfg.lfeCutoffHz);
    WriteInt(path,  L"Audio", L"TransitionSpeedMode",  cfg.transitionSpeedMode);
    WriteInt(path,  L"Audio", L"RepeatMode",           cfg.repeatMode);
    WriteBool(path, L"Audio", L"ShuffleEnabled",       cfg.shuffleEnabled);

    // [YouTube]
    WriteInt(path,  L"YouTube", L"CodecPreference",    cfg.ytCodecPreference);
}

inline void CaptureWindowPlacement(HWND hwnd, AppConfig& cfg) {
    if (!hwnd || !IsWindow(hwnd)) return;
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (GetWindowPlacement(hwnd, &wp)) {
        cfg.hasWindowRect = true;
        cfg.winLeft       = wp.rcNormalPosition.left;
        cfg.winTop        = wp.rcNormalPosition.top;
        cfg.winRight      = wp.rcNormalPosition.right;
        cfg.winBottom     = wp.rcNormalPosition.bottom;
        cfg.winMaximized  = (wp.showCmd == SW_SHOWMAXIMIZED);
    }
}

// Restaura posicion validando que siga dentro de un monitor conectado
inline void RestoreWindowPlacement(HWND hwnd, const AppConfig& cfg, int nCmdShow) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (cfg.hasWindowRect) {
        RECT rc{ cfg.winLeft, cfg.winTop, cfg.winRight, cfg.winBottom };
        HMONITOR hMon = MonitorFromRect(&rc, MONITOR_DEFAULTTONULL);
        if (hMon != NULL) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            wp.showCmd = (cfg.winMaximized && nCmdShow != SW_SHOWMINIMIZED) ? SW_SHOWMAXIMIZED : nCmdShow;
            wp.rcNormalPosition = rc;
            SetWindowPlacement(hwnd, &wp);
            return;
        }
    }
    ShowWindow(hwnd, nCmdShow);
}

} // namespace ConfigIni
