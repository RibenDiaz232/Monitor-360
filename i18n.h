#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cwchar>

// ============================================================================
// i18n.h - Internacionalizacion en caliente (ES / EN) extensible a mas idiomas
// ============================================================================

enum class UiLang : int {
    ES = 0,
    EN = 1,
    COUNT = 2
};

struct UiLangMeta {
    UiLang         id;
    const wchar_t* code;       // Codigo ISO guardado en Monitor360.ini ("es", "en", ...)
    const wchar_t* nativeName; // Nombre nativo mostrado en el menu Idioma
};

inline constexpr UiLangMeta kSupportedLanguages[static_cast<int>(UiLang::COUNT)] = {
    { UiLang::ES, L"es", L"Espa\u00F1ol" },
    { UiLang::EN, L"en", L"English" }
};

inline std::atomic<int> g_uiLang{ static_cast<int>(UiLang::ES) };

inline UiLang GetCurrentLang() {
    int v = g_uiLang.load(std::memory_order_acquire);
    if (v < 0 || v >= static_cast<int>(UiLang::COUNT)) return UiLang::ES;
    return static_cast<UiLang>(v);
}

inline void SetCurrentLang(UiLang lang) {
    int v = static_cast<int>(lang);
    if (v < 0 || v >= static_cast<int>(UiLang::COUNT)) v = 0;
    g_uiLang.store(v, std::memory_order_release);
}

inline const wchar_t* GetLangCode(UiLang lang) {
    int idx = static_cast<int>(lang);
    if (idx < 0 || idx >= static_cast<int>(UiLang::COUNT)) idx = 0;
    return kSupportedLanguages[idx].code;
}

inline UiLang ParseLangCode(const wchar_t* code) {
    if (!code || !*code) return UiLang::ES;
    for (int i = 0; i < static_cast<int>(UiLang::COUNT); ++i) {
        if (_wcsicmp(code, kSupportedLanguages[i].code) == 0) {
            return kSupportedLanguages[i].id;
        }
    }
    return UiLang::ES;
}

// ----------------------------------------------------------------------------
// Diccionario unificado (X-macro: garantiza sincronizacion exacta ES <-> EN)
// ----------------------------------------------------------------------------
#define M360_I18N_TABLE(X) \
    /* Ventana y bienvenida */ \
    X(APP_TITLE, \
      L"Monitor 360 v1.0.0 \u2014 Binaural 5.1/7.1/7.1.4", \
      L"Monitor 360 v1.0.0 \u2014 Binaural 5.1/7.1/7.1.4") \
    X(WELCOME_MSG, \
      L"Monitor 360 v1.0.0\r\nArrastra archivos de audio espacial (5.1, 7.1, 7.1.4, Dolby Atmos ADM/JOC, Eclipsa IAMF) o pega un enlace de YouTube para comenzar.", \
      L"Monitor 360 v1.0.0\r\nDrag & drop spatial audio files (5.1, 7.1, 7.1.4, Dolby Atmos ADM/JOC, Eclipsa IAMF) or paste a YouTube link to begin.") \
    X(PLAYLIST_EMPTY, \
      L"Lista de reproducci\u00F3n vac\u00EDa.", \
      L"Playlist is empty.") \
    \
    /* Barra de transporte */ \
    X(BTN_ADD_FILES,       L"+ Agregar Archivos",         L"+ Add Files") \
    X(BTN_PREV_TRACK,      L"|<< Anterior",               L"|<< Previous") \
    X(BTN_REW_5S,          L"<< -5s",                     L"<< -5s") \
    X(BTN_PLAY_PAUSE,      L"Pausar / Reanudar",          L"Play / Pause") \
    X(BTN_FWD_5S,          L"+5s >>",                     L"+5s >>") \
    X(BTN_NEXT_TRACK,      L"Siguiente >>|",              L"Next >>|") \
    X(BTN_LAYOUT_TRAP,     L"Geometr\u00EDa: Trapecio",   L"Layout: Trapezoid") \
    X(BTN_LAYOUT_SQUARE,   L"Geometr\u00EDa: Cuadrado",   L"Layout: Square") \
    X(BTN_SHUFFLE_OFF,     L"\u21C4 Aleat: Off",          L"\u21C4 Shuf: Off") \
    X(BTN_SHUFFLE_ON,      L"\u21C4 Aleat: ON",           L"\u21C4 Shuf: ON") \
    X(BTN_REPEAT_OFF,      L"\u21BB Rep: Off",            L"\u21BB Rep: Off") \
    X(BTN_REPEAT_ALL,      L"\u21BB Rep: Lista",          L"\u21BB Rep: All") \
    X(BTN_REPEAT_ONE,      L"\u21BB Rep: 1",              L"\u21BB Rep: 1") \
    \
    /* Barra de YouTube */ \
    X(LBL_YT_URL,          L"YouTube URL:",               L"YouTube URL:") \
    X(YT_CODEC_AUTO,       L"YT: Auto (773>328>251)",     L"YT: Auto (773>328>251)") \
    X(YT_CODEC_773,        L"YT: 773 (IAMF)",             L"YT: 773 (IAMF)") \
    X(YT_CODEC_328,        L"YT: 328 (E-AC-3)",           L"YT: 328 (E-AC-3)") \
    X(YT_CODEC_251,        L"YT: 251 (Opus 2.0)",         L"YT: 251 (Opus 2.0)") \
    X(BTN_YT_PROBE,        L"Consultar Formatos",         L"Check Formats") \
    X(BTN_YT_QUEUE_PLAY,   L"+ Encolar / Reproducir URL", L"+ Queue / Play URL") \
    X(BTN_YT_RESOLVING,    L"Resolviendo...",             L"Resolving...") \
    \
    /* Progreso */ \
    X(LBL_SEEK,            L"Progreso:",                  L"Progress:") \
    \
    /* Encabezados de paneles (GroupBox) */ \
    X(GRP_MEDIA_INFO,      L"Informaci\u00F3n de la Pista",                L"Track Information") \
    X(GRP_PLAYLIST,        L"Lista de Reproducci\u00F3n",                  L"Playlist") \
    X(GRP_HEAD_ROT,        L"Simulaci\u00F3n de Giro de Cabeza 360\u00B0", L"360\u00B0 Head Rotation Simulation") \
    X(GRP_AUDIO_PARAMS,    L"Par\u00E1metros de Audio y Virtualizaci\u00F3n", L"Audio && Virtualization Settings") \
    X(GRP_CHANNEL_CTRL,    L"Control de Canales (Cama + Techo)",           L"Channel Control (Bed + Height)") \
    X(GRP_VISUALIZER,      L"Monitor Espacial y Medidores de Nivel",       L"Spatial Monitor && Level Meters") \
    \
    /* Botones de lista de reproduccion */ \
    X(BTN_PL_ADD,          L"+ A\u00F1adir",              L"+ Add") \
    X(BTN_PL_DEL,          L"- Eliminar",                 L"- Remove") \
    X(BTN_PL_UP,           L"\u25B2 Subir",               L"\u25B2 Up") \
    X(BTN_PL_DOWN,         L"\u25BC Bajar",               L"\u25BC Down") \
    X(BTN_PL_CLEAR,        L"Limpiar",                    L"Clear") \
    \
    /* Giro de cabeza 360 */ \
    X(ROT_PRESET_LS,       L"Surround Izq (Ls)",          L"Left Surround (Ls)") \
    X(ROT_PRESET_LEFT,     L"Izquierda (-90\u00B0)",      L"Left (-90\u00B0)") \
    X(ROT_PRESET_FRONT,    L"Frente (0\u00B0)",           L"Front (0\u00B0)") \
    X(ROT_PRESET_RS,       L"Surround Der (Rs)",          L"Right Surround (Rs)") \
    X(ROT_PRESET_BACK,     L"Atr\u00E1s (180\u00B0)",     L"Back (180\u00B0)") \
    X(BTN_MORE_ANGLES,     L"[+] M\u00E1s Giros / \u00D3rbita", L"[+] More Angles / Orbit") \
    X(ANGLE_FMT,           L"Orientaci\u00F3n de Cabeza: %+.0f\u00B0 \u2014 %ls%ls", L"Head Orientation: %+.0f\u00B0 \u2014 %ls%ls") \
    X(ANGLE_ORBIT_TAG,     L" [\u00D3rbita 360\u00B0 Activa]", L" [360\u00B0 Orbit Active]") \
    X(ANGLE_DESC_FRONT,    L"Mirando al Frente (Canal Central C enfrente)", L"Facing Front (Center Channel C ahead)") \
    X(ANGLE_DESC_FL,       L"Frente al Altavoz Frontal Izquierdo (L)", L"Facing Front Left Speaker (L)") \
    X(ANGLE_DESC_FR,       L"Frente al Altavoz Frontal Derecho (R)", L"Facing Front Right Speaker (R)") \
    X(ANGLE_DESC_RS,       L"Giro Derecha (Escuchando Surround Der. Rs enfrente)", L"Turned Right (Right Surround Rs ahead)") \
    X(ANGLE_DESC_LS,       L"Giro Izquierda (Escuchando Surround Izq. Ls enfrente)", L"Turned Left (Left Surround Ls ahead)") \
    X(ANGLE_DESC_BR,       L"Diagonal Trasera Derecha (Esquina Rs / Rb enfrente)", L"Rear-Right Diagonal (Rs / Rb corner ahead)") \
    X(ANGLE_DESC_BL,       L"Diagonal Trasera Izquierda (Esquina Ls / Lb enfrente)", L"Rear-Left Diagonal (Ls / Lb corner ahead)") \
    X(ANGLE_DESC_BACK,     L"Mirando hacia Atr\u00E1s (Canales traseros invertidos al frente)", L"Facing Back (Rear channels swapped to front)") \
    \
    /* Menu emergente de angulos extra */ \
    X(ANG_LOOK_L_FMT,      L"Mirar a Frontal Izquierdo L (%+.0f\u00B0)",     L"Face Front Left L (%+.0f\u00B0)") \
    X(ANG_LOOK_R_FMT,      L"Mirar a Frontal Derecho R (%+.0f\u00B0)",       L"Face Front Right R (%+.0f\u00B0)") \
    X(ANG_LOOK_LS_FMT,     L"Mirar a Surround Izquierdo Ls (%+.0f\u00B0)",   L"Face Left Surround Ls (%+.0f\u00B0)") \
    X(ANG_LOOK_RS_FMT,     L"Mirar a Surround Derecho Rs (%+.0f\u00B0)",     L"Face Right Surround Rs (%+.0f\u00B0)") \
    X(ANG_LOOK_LB_FMT,     L"Mirar a Trasero Izquierdo Lb (%+.0f\u00B0)",    L"Face Rear Left Lb (%+.0f\u00B0)") \
    X(ANG_LOOK_RB_FMT,     L"Mirar a Trasero Derecho Rb (%+.0f\u00B0)",      L"Face Rear Right Rb (%+.0f\u00B0)") \
    X(ANG_DIAG_FL,         L"Diagonal Frontal Izquierda (-45\u00B0)",        L"Front-Left Diagonal (-45\u00B0)") \
    X(ANG_DIAG_FR,         L"Diagonal Frontal Derecha (+45\u00B0)",          L"Front-Right Diagonal (+45\u00B0)") \
    X(ANG_DIAG_BL,         L"Diagonal Trasera Izquierda (-135\u00B0)",       L"Rear-Left Diagonal (-135\u00B0)") \
    X(ANG_DIAG_BR,         L"Diagonal Trasera Derecha (+135\u00B0)",         L"Rear-Right Diagonal (+135\u00B0)") \
    X(ANG_AUTO_ORBIT,      L"\u00D3rbita Autom\u00E1tica 360\u00B0 Continua", L"Continuous 360\u00B0 Auto-Orbit") \
    X(ANG_SPEED_SLOW,      L"Transici\u00F3n de Giro: Suave y Lenta",        L"Turn Transition: Smooth & Slow") \
    X(ANG_SPEED_NATURAL,   L"Transici\u00F3n de Giro: Natural",              L"Turn Transition: Natural") \
    X(ANG_SPEED_INSTANT,   L"Transici\u00F3n de Giro: Instant\u00E1nea",     L"Turn Transition: Instant") \
    \
    /* Parametros de audio y virtualizacion */ \
    X(CHK_WIN_SPATIAL,     L"Usar Sonido Espacial de Windows",               L"Use Windows Spatial Sound") \
    X(LBL_IAMF_PROF,       L"Perfil Salida:",                                L"Output Profile:") \
    X(PROF_AUTO,           L"Auto (Detectar IAMF)",                          L"Auto (Detect IAMF)") \
    X(PROF_51,             L"5.1 (Cama Est\u00E1ndar)",                      L"5.1 (Standard Bed)") \
    X(PROF_512,            L"5.1.2 (5.1 + 2 Techo Centrado)",                L"5.1.2 (5.1 + 2 Centered Height)") \
    X(PROF_514,            L"5.1.4 (5.1 + 4 Techo)",                         L"5.1.4 (5.1 + 4 Height)") \
    X(PROF_71,             L"7.1 (Cama Extendida)",                          L"7.1 (Extended Bed)") \
    X(PROF_712,            L"7.1.2 (7.1 + 2 Techo Centrado)",                L"7.1.2 (7.1 + 2 Centered Height)") \
    X(PROF_714,            L"7.1.4 (7.1 + 4 Techo)",                         L"7.1.4 (7.1 + 4 Height)") \
    X(BTN_OPEN_MMSYS,      L"Abrir Panel de Sonido",                         L"Open Sound Panel") \
    X(CHK_BYPASS,          L"Modo Crudo / Sin Virtualizaci\u00F3n",          L"Raw Mode / No Virtualization") \
    X(CHK_DRC_DISABLE,     L"Desactivar Compresi\u00F3n Din\u00E1mica Dolby", L"Disable Dolby Dynamic Compression") \
    X(LBL_REVERB_FMT,      L"Sala Virtual / Reverberaci\u00F3n: %d%%",       L"Virtual Room / Reverb: %d%%") \
    X(LBL_DEPTH_FMT,       L"Profundidad 3D (Frente/Atr\u00E1s): %d%%",      L"3D Depth (Front/Back): %d%%") \
    X(LBL_GAIN_FMT,        L"Volumen Master: %d%%",                          L"Master Volume: %d%%") \
    X(CHK_LFE_FILTER,      L"Filtro de Graves LFE",                          L"LFE Bass Filter") \
    X(JOC_MODE_OFF,        L"JOC 7.1.4: Desactivado (Cama 5.1)",             L"JOC 7.1.4: Off (5.1 Bed)") \
    X(JOC_MODE_CAVERN714,  L"JOC 7.1.4: Cavern 2.1 (Separaci\u00F3n)",       L"JOC 7.1.4: Cavern 2.1 (Separation)") \
    X(JOC_MODE_OPENJOC,    L"JOC 7.1.4: OpenJOC (Agudos SPX)",               L"JOC 7.1.4: OpenJOC (SPX Highs)") \
    X(JOC_MODE_CAVERN3D,   L"JOC 3D: Cavern Objetos Nativos (Progresivo)",   L"JOC 3D: Cavern Native Objects (Progressive)") \
    X(LBL_LFE_HZ_FMT,      L"Corte de Graves LFE: %d Hz",                    L"LFE Low-Pass Cutoff: %d Hz") \
    \
    /* Control de canales */ \
    X(CH_LFE_SHORT,        L"4. LFE (Sub)",                                  L"4. LFE (Sub)") \
    X(CHK_MUTE,            L"Mute",                                          L"Mute") \
    X(CHK_SOLO,            L"Solo",                                          L"Solo") \
    X(BTN_RESET_CHANNELS,  L"Restablecer Canales y Reiniciar Picos",         L"Reset Channels && Clear Peaks") \
    \
    /* Panel de Informacion (Modo legible + Modo tecnico) */ \
    X(INFO_TRACK,          L"Pista",                                         L"Track") \
    X(INFO_DURATION,       L"Duraci\u00F3n",                                 L"Duration") \
    X(INFO_FORMAT,         L"Formato",                                       L"Format") \
    X(INFO_LISTENING,      L"Escucha",                                       L"Listening") \
    X(INFO_STATUS,         L"Estado",                                        L"Status") \
    X(INFO_CHANNELS,       L"Canales",                                       L"Channels") \
    X(INFO_SAMPLERATE,     L"Muestreo",                                      L"Sample Rate") \
    X(INFO_OUTPUT,         L"Salida",                                        L"Output") \
    X(INFO_BUFFER,         L"B\u00FAfer",                                    L"Buffer") \
    X(INFO_UNDERRUNS,      L"Underruns",                                     L"Underruns") \
    X(INFO_CACHE,          L"Cach\u00E9",                                    L"Cache") \
    X(INFO_PRELOAD,        L"Precarga +1",                                   L"Preload +1") \
    X(INFO_DISTRIBUTION,   L"Distribuci\u00F3n",                             L"Layout") \
    X(INFO_SUBSTREAMS,     L"sub-flujos",                                    L"sub-streams") \
    X(INFO_CH_UNIT,        L"canales",                                       L"channels") \
    X(INFO_OBJ_UNIT,       L"objetos 3D",                                    L"3D objects") \
    X(INFO_PREP_SPATIAL,   L"Preparando audio espacial",                     L"Preparing spatial audio") \
    X(INFO_READY,          L"Listo",                                         L"Ready") \
    X(INFO_LOADING_BLK,    L"Cargando bloque...",                            L"Loading block...") \
    X(INFO_ENGINE_ERR,     L"Error en motor",                                L"Engine error") \
    X(INFO_COMPLETE,       L"100% Completo",                                 L"100% Complete") \
    X(INFO_DECODING,       L"Decodificando",                                 L"Decoding") \
    \
    /* Formatos legibles */ \
    X(FMT_ADM_ATMOS,       L"Dolby Atmos Master (ADM BWF)",                  L"Dolby Atmos Master (ADM BWF)") \
    X(FMT_JOC_ATMOS,       L"Dolby Atmos (E-AC-3 JOC)",                      L"Dolby Atmos (E-AC-3 JOC)") \
    X(FMT_IAMF_AMBI,       L"Eclipsa Audio / IAMF (Ambisonics)",             L"Eclipsa Audio / IAMF (Ambisonics)") \
    X(FMT_IAMF_CH,         L"Eclipsa Audio / IAMF",                          L"Eclipsa Audio / IAMF") \
    X(FMT_EAC3,            L"Dolby Digital Plus (E-AC-3)",                   L"Dolby Digital Plus (E-AC-3)") \
    X(FMT_MONO,            L"1.0 Mono",                                      L"1.0 Mono") \
    X(FMT_STEREO,          L"2.0 Est\u00E9reo",                              L"2.0 Stereo") \
    X(FMT_SURR_51,         L"5.1 Surround",                                  L"5.1 Surround") \
    X(FMT_SURR_71,         L"7.1 Surround",                                  L"7.1 Surround") \
    X(FMT_IAMF_STEREO_WARN,L"Aviso IAMF: Este archivo conserva solo 1 sub-flujo est\u00E9reo.", L"IAMF Notice: This file contains only 1 stereo sub-stream.") \
    X(FMT_JOC_BED_NOTE,    L"E-AC-3 JOC detectado (Cama 5.1 + Objetos 3D OAMD).", L"E-AC-3 JOC detected (5.1 Bed + 3D OAMD Objects).") \
    X(FMT_EAC3_BED_NOTE,   L"E-AC-3 multicanal (Cama fija).",                L"Multichannel E-AC-3 (Fixed bed).") \
    \
    /* Modos de escucha legibles y tecnicos */ \
    X(MODE_READ_WIN_OBJ,   L"Sonido Espacial de Windows (Objetos 3D nativos)", L"Windows Spatial Sound (Native 3D Objects)") \
    X(MODE_READ_WIN_714,   L"Sonido Espacial de Windows (Sala 3D 7.1.4)",      L"Windows Spatial Sound (7.1.4 3D Room)") \
    X(MODE_READ_WIN_71,    L"Audio Multicanal de Windows (7.1)",               L"Windows Multichannel Audio (7.1)") \
    X(MODE_READ_BINAURAL,  L"Binaural 360\u00B0 Interno (Aud\u00EDfonos)",     L"Internal 360\u00B0 Binaural (Headphones)") \
    X(MODE_READ_RAW,       L"Audio Directo sin Virtualizaci\u00F3n",           L"Raw Direct Audio (No Virtualization)") \
    X(MODE_TECH_INTERNAL,  L"Virtualizaci\u00F3n Interna Activa",              L"Internal Virtualization Active") \
    X(MODE_TECH_ADM_NAT,   L"ISpatialAudioClient (Objetos ADM Nativos 3D)",    L"ISpatialAudioClient (Native 3D ADM Objects)") \
    X(MODE_TECH_JOC_NAT,   L"ISpatialAudioClient (Objetos JOC 3D Nativos)",    L"ISpatialAudioClient (Native 3D JOC Objects)") \
    X(MODE_TECH_RAW,       L"Modo Crudo (Sin Virtualizaci\u00F3n)",            L"Raw Mode (No Virtualization)") \
    X(MODE_TECH_ADM_PROJ,  L"ADM (Respaldo Proyectado)",                       L"ADM (Projected Fallback)") \
    X(MODE_TECH_JOC_PROJ,  L"JOC 3D (Respaldo Proyectado)",                    L"JOC 3D (Projected Fallback)") \
    X(MODE_TECH_SPAT_DYN,  L"ISpatialAudioClient (11 Objetos 3D + LFE)",       L"ISpatialAudioClient (11 3D Objects + LFE)") \
    X(MODE_TECH_SPAT_BED,  L"ISpatialAudioClient (Cama Est\u00E1tica 7.1.4)",  L"ISpatialAudioClient (Static 7.1.4 Bed)") \
    X(MODE_TECH_WIN_8CH,   L"Salida Multicanal Windows (Respaldo 8 ch)",       L"Windows Multichannel Output (8 ch Fallback)") \
    \
    /* Etiquetas de lista y YouTube */ \
    X(PL_TAG_YT_CONN,      L" [Conectando yt-dlp...]",       L" [Connecting yt-dlp...]") \
    X(PL_TAG_YT_DL_FMT,    L" [Descargando %ls: %d%%]",      L" [Downloading %ls: %d%%]") \
    X(PL_TAG_YT_CACHE_FMT, L" [Cach\u00E9: %ls]",            L" [Cached: %ls]") \
    X(PL_TAG_NO_773,       L" [Sin 773]",                    L" [No 773]") \
    X(PL_TAG_NO_328,       L" [Sin 328]",                    L" [No 328]") \
    X(YT_NEGOTIATING_FMT,  L"[YouTube] Negociando formato (%ls) con yt-dlp...", L"[YouTube] Negotiating format (%ls) with yt-dlp...") \
    X(YT_READY_DL_FMT,     L"[YouTube %ls] Formato listo, iniciando descarga...", L"[YouTube %ls] Format ready, starting download...") \
    X(YT_DOWNLOADING_WORD, L"Descargando",                   L"Downloading") \
    X(YT_RESOLVING_STATUS, L"[YouTube] Resolviendo enlace / lista de reproducci\u00F3n con yt-dlp...", L"[YouTube] Resolving link / playlist with yt-dlp...") \
    X(YT_PROBE_RUNNING,    L"Consultando formatos de audio en segundo plano (sin congelar la ventana)...", L"Checking audio formats in the background...") \
    X(YT_PROBE_NO_YTDLP,   L"Error: No se encontr\u00F3 yt-dlp.exe.", L"Error: yt-dlp.exe was not found.") \
    X(YT_PROBE_HDR_773,    L"[ECLIPSA AUDIO IAMF (773) + AUDIO ENVOLVENTE DISPONIBLE]\r\n", L"[ECLIPSA AUDIO IAMF (773) + SURROUND AUDIO AVAILABLE]\r\n") \
    X(YT_PROBE_HDR_51,     L"[AUDIO ENVOLVENTE 5.1 DISPONIBLE]\r\n", L"[5.1 SURROUND AUDIO AVAILABLE]\r\n") \
    X(YT_PROBE_HDR_20,     L"[SOLO AUDIO EST\u00C9REO DISPONIBLE]\r\n", L"[STEREO AUDIO ONLY AVAILABLE]\r\n") \
    X(YT_PROBE_TITLE,      L"=== FORMATOS DE AUDIO DISPONIBLES ===\r\n", L"=== AVAILABLE AUDIO FORMATS ===\r\n") \
    X(YT_REG_NO_773,       L"[YouTube] Registro local: este video no dispone de Eclipsa Audio (773).", L"[YouTube] Local registry: this video has no Eclipsa Audio (773).") \
    X(YT_REG_NO_328,       L"[YouTube] Registro local: este video no dispone de Dolby Digital Plus (328).", L"[YouTube] Local registry: this video has no Dolby Digital Plus (328).") \
    X(YT_ERR_EXEC,         L"No se pudo ejecutar yt-dlp.exe.", L"Could not execute yt-dlp.exe.") \
    X(YT_ERR_PIPE,         L"No se pudo crear la tuber\u00EDa de salida de yt-dlp.", L"Could not create output pipe for yt-dlp.") \
    X(YT_ERR_FMT_UNAVAIL,  L"El formato solicitado no est\u00E1 disponible para este video.", L"The requested format is not available for this video.") \
    X(YT_ERR_DOWNLOAD,     L"No se pudo descargar el audio de YouTube.", L"Could not download YouTube audio.") \
    \
    /* Mensajes y cuadros de dialogo */ \
    X(MSG_BUSY_TITLE,      L"Sesi\u00F3n Ocupada",           L"Session Busy") \
    X(MSG_BUSY_SPATIAL,    L"No se pudo detener la sesi\u00F3n WASAPI espacial anterior de forma segura.", L"Could not safely stop the previous spatial WASAPI session.") \
    X(MSG_BUSY_DECODER,    L"El hilo decodificador anterior sigue cerr\u00E1ndose; intenta de nuevo en un instante.", L"The previous decoder thread is still closing; please try again in a moment.") \
    X(MSG_ERR_TITLE,       L"Error",                         L"Error") \
    X(MSG_ERR_OPEN_FILE,   L"No se pudo abrir o decodificar el archivo de audio seleccionado.", L"Could not open or decode the selected audio file.") \
    X(MSG_ERR_WASAPI_TITLE,L"Error Audio",                   L"Audio Error") \
    X(MSG_ERR_WASAPI_INIT, L"No se pudo inicializar el dispositivo WASAPI.", L"Could not initialize the WASAPI audio device.") \
    X(MSG_ERR_THREAD_TITLE,L"Error Hilo",                    L"Thread Error") \
    X(MSG_ERR_THREAD_INIT, L"No se pudo iniciar el hilo decodificador de forma segura.", L"Could not safely start the decoder thread.") \
    X(MSG_WASAPI_SWAP_TIT, L"Estado WASAPI",                 L"WASAPI Status") \
    X(MSG_WASAPI_SWAP_ERR, L"No se pudo reabrir la sesi\u00F3n de audio con la configuraci\u00F3n solicitada.", L"Could not reopen the audio session with the requested settings.") \
    X(MSG_URL_REQ_TITLE,   L"URL Requerida",                 L"URL Required") \
    X(MSG_URL_REQ_BODY,    L"Pega un enlace v\u00E1lido de YouTube.", L"Please paste a valid YouTube link.") \
    X(MSG_RERENDER_TITLE,  L"Re-renderizar JOC",             L"Re-render JOC") \
    X(MSG_RERENDER_NONE,   L"No hay ninguna pista E-AC-3 JOC activa para re-renderizar.", L"There is no active E-AC-3 JOC track to re-render.") \
    X(MSG_RERENDER_CONF_T, L"Confirmar re-renderizado JOC",  L"Confirm JOC Re-render") \
    X(MSG_RERENDER_CONF_B, L"\u00BFDeseas eliminar el cach\u00E9 temporal en %TEMP% y volver a renderizar esta pista JOC desde cero?", L"Delete the temporary cache in %TEMP% and re-render this JOC track from scratch?") \
    X(MSG_CACHE_TITLE,     L"Limpiar cach\u00E9s en %TEMP%", L"Clean %TEMP% Caches") \
    X(MSG_CACHE_EMPTY,     L"No hay archivos de cach\u00E9 temporal (JOC ni YouTube) en %TEMP%.", L"There are no temporary cache files (JOC or YouTube) in %TEMP%.") \
    X(MSG_CACHE_CONF_FMT,  L"Se encontraron %d archivos de cach\u00E9 ocupando %.1f MiB en %%TEMP%% (JOC: %.1f MiB, YouTube: %.1f MiB).\r\n\r\n\u00BFDeseas eliminar los archivos inactivos?", \
                           L"Found %d cache files using %.1f MiB in %%TEMP%% (JOC: %.1f MiB, YouTube: %.1f MiB).\r\n\r\nDelete inactive cache files?") \
    X(MSG_CACHE_DONE_FMT,  L"Limpieza completada: %.1f MiB liberados (%d archivos eliminados).", \
                           L"Cleanup complete: %.1f MiB freed (%d files removed).") \
    X(MSG_CACHE_SKIP_FMT,  L"Limpieza completada: %.1f MiB liberados (%d eliminados, %d en uso omitidos).", \
                           L"Cleanup complete: %.1f MiB freed (%d removed, %d in-use skipped).") \
    X(MSG_PHASE3_DIAG,     L"El cuadro de di\u00E1logo nativo de Diagn\u00F3stico se integrar\u00E1 en la Fase 3.", \
                           L"The native Diagnostics dialog will be integrated in Phase 3.") \
    X(MSG_HELP_QUICK_T,    L"Ayuda y Atajos de Teclado",     L"Help & Keyboard Shortcuts") \
    X(MSG_HELP_QUICK_B,    L"Atajos globales:\r\n  Ctrl+O : Abrir archivos\r\n  Ctrl+V : Pegar y reproducir URL de YouTube\r\n  Ctrl+R : Re-renderizar pista JOC\r\n  Ctrl+Izq / Der : Pista anterior / siguiente\r\n  F1 : Ayuda y atajos\r\n\r\nAtajos r\u00E1pidos (fuera de campos de texto):\r\n  Espacio : Pausar / Reanudar\r\n  Izq / Der : Retroceder / Avanzar 5 s\r\n  Arriba / Abajo : Volumen +5% / -5%\r\n  G : Cambiar geometr\u00EDa Trapecio / Cuadrado\r\n  I : Mostrar / Ocultar IDs de objetos 3D\r\n  0 : Mirar al frente (0\u00B0)", \
                           L"Global shortcuts:\r\n  Ctrl+O : Open files\r\n  Ctrl+V : Paste & play YouTube URL\r\n  Ctrl+R : Re-render active JOC track\r\n  Ctrl+Left / Right : Previous / Next track\r\n  F1 : Help & shortcuts\r\n\r\nQuick shortcuts (outside text inputs):\r\n  Space : Play / Pause\r\n  Left / Right : Seek -5 s / +5 s\r\n  Up / Down : Volume +5% / -5%\r\n  G : Toggle Trapezoid / Square geometry\r\n  I : Toggle 3D object IDs\r\n  0 : Face front (0\u00B0)") \
    X(MSG_ABOUT_TITLE,     L"Acerca de Monitor 360",         L"About Monitor 360") \
    X(MSG_ABOUT_BODY,      L"Monitor 360 v1.0.0\r\n\r\nEstaci\u00F3n nativa de escucha cr\u00EDtica y auditor\u00EDa de audio espacial (5.1, 7.1, 7.1.4, Dolby Atmos ADM/JOC, Eclipsa IAMF y YouTube multicanal).\r\n\r\nMotores y bibliotecas: FFmpeg, Direct2D/DirectWrite, WASAPI ISpatialAudioClient, Cavern 2.1, OpenJOC, yt-dlp.", \
                           L"Monitor 360 v1.0.0\r\n\r\nNative spatial audio monitoring & critical listening workstation (5.1, 7.1, 7.1.4, Dolby Atmos ADM/JOC, Eclipsa IAMF & multichannel YouTube).\r\n\r\nEngines & libraries: FFmpeg, Direct2D/DirectWrite, WASAPI ISpatialAudioClient, Cavern 2.1, OpenJOC, yt-dlp.") \
    \
    /* Visualizador Direct2D y GDI */ \
    X(VIS_ROOM_PREFIX,     L"SALA 3D",                       L"3D ROOM") \
    X(VIS_OBJ_SHORT,       L"OBJ",                           L"OBJ") \
    X(VIS_IDS_ON,          L"IDs ON",                        L"IDs ON") \
    X(VIS_IDS_OFF,         L"IDs OFF",                       L"IDs OFF") \
    X(VIS_MODE_RAW,        L"MODO CRUDO (CUADRADO)",         L"RAW MODE (SQUARE)") \
    X(VIS_MODE_SPATIAL,    L"SPATIAL 3D NATIVO",             L"NATIVE 3D SPATIAL") \
    X(VIS_MODE_WIN_MULTI,  L"MULTICANAL WINDOWS",            L"WINDOWS MULTICHANNEL") \
    X(VIS_MODE_BINAURAL,   L"BINAURAL 360\u00B0",            L"360\u00B0 BINAURAL") \
    X(VIS_MTR_0,           L"1. L (Frontal Izq)",            L"1. L (Front Left)") \
    X(VIS_MTR_1,           L"2. R (Frontal Der)",            L"2. R (Front Right)") \
    X(VIS_MTR_2,           L"3. C (Central)",                L"3. C (Center)") \
    X(VIS_MTR_3,           L"4. LFE (Subgraves)",            L"4. LFE (Subwoofer)") \
    X(VIS_MTR_4,           L"5. Ls (Surround Izq)",          L"5. Ls (Left Surround)") \
    X(VIS_MTR_5,           L"6. Rs (Surround Der)",          L"6. Rs (Right Surround)") \
    X(VIS_MTR_6,           L"7. Lrs (Trasero Izq)",          L"7. Lrs (Left Rear Surr)") \
    X(VIS_MTR_7,           L"8. Rrs (Trasero Der)",          L"8. Rrs (Right Rear Surr)") \
    X(VIS_MTR_8,           L"9. Ltf (Techo Fr. Izq)",        L"9. Ltf (Left Top Front)") \
    X(VIS_MTR_9,           L"10. Rtf (Techo Fr. Der)",       L"10. Rtf (Right Top Front)") \
    X(VIS_MTR_10,          L"11. Ltr (Techo Tr. Izq)",       L"11. Ltr (Left Top Rear)") \
    X(VIS_MTR_11,          L"12. Rtr (Techo Tr. Der)",       L"12. Rtr (Right Top Rear)") \
    X(VIS_MTR_12,          L"OUT L (Aud\u00EDfonos)",        L"OUT L (Headphones)") \
    X(VIS_MTR_13,          L"OUT R (Aud\u00EDfonos)",        L"OUT R (Headphones)") \
    \
    /* Barra de menus (preparada para Fase 2) */ \
    X(MENU_FILE,           L"&Archivo",                      L"&File") \
    X(MENU_FILE_OPEN,      L"&Abrir archivos...\tCtrl+O",    L"&Open Files...\tCtrl+O") \
    X(MENU_FILE_QUEUE,     L"A\u00F1adir a la &cola...",     L"Add to &Queue...") \
    X(MENU_FILE_PASTE_YT,  L"&Pegar enlace de YouTube\tCtrl+V", L"&Paste YouTube Link\tCtrl+V") \
    X(MENU_FILE_CLEAR_PL,  L"&Vaciar lista de reproducci\u00F3n", L"&Clear Playlist") \
    X(MENU_FILE_RERENDER,  L"&Re-renderizar pista JOC...\tCtrl+R", L"&Re-render JOC Track...\tCtrl+R") \
    X(MENU_FILE_EXPORT,    L"&Exportar video...\tCtrl+E",          L"&Export Video...\tCtrl+E") \
    X(MENU_FILE_CLEARCACHE,L"Gestionar cach\u00E9s en %&TEMP%...", L"Manage %&TEMP% Caches...") \
    X(MENU_FILE_EXIT,      L"&Salir\tAlt+F4",                L"E&xit\tAlt+F4") \
    X(MENU_PLAY,           L"&Reproducci\u00F3n",            L"&Playback") \
    X(MENU_PLAY_TOGGLE,    L"&Pausar / Reanudar\tEspacio",   L"&Play / Pause\tSpace") \
    X(MENU_PLAY_PREV,      L"Pista &Anterior\tCtrl+Izq",     L"&Previous Track\tCtrl+Left") \
    X(MENU_PLAY_NEXT,      L"Pista &Siguiente\tCtrl+Der",    L"&Next Track\tCtrl+Right") \
    X(MENU_PLAY_REW,       L"&Retroceder 5 s\tIzq",          L"&Seek Back 5 s\tLeft") \
    X(MENU_PLAY_FWD,       L"&Avanzar 5 s\tDer",             L"&Seek Forward 5 s\tRight") \
    X(MENU_PLAY_VOL_UP,    L"&Subir volumen\tArriba",        L"Volume &Up\tUp") \
    X(MENU_PLAY_VOL_DN,    L"&Bajar volumen\tAbajo",         L"Volume &Down\tDown") \
    X(MENU_PLAY_FRONT,     L"Mirar al &Frente (0\u00B0)\t0", L"Face &Front (0\u00B0)\t0") \
    X(MENU_PLAY_ORBIT,     L"&\u00D3rbita autom\u00E1tica 360\u00B0", L"Auto 360\u00B0 &Orbit") \
    X(MENU_PLAY_SHUFFLE,   L"Reproducci\u00F3n a&leatoria (Shuffle)", L"&Shuffle Playback") \
    X(MENU_PLAY_REPEAT,    L"Modo &Repetir",                 L"&Repeat Mode") \
    X(MENU_PLAY_REP_OFF,   L"&Desactivado",                  L"&Off") \
    X(MENU_PLAY_REP_ALL,   L"Repetir &lista",                L"Repeat &All") \
    X(MENU_PLAY_REP_ONE,   L"Repetir &pista actual",         L"Repeat &One") \
    X(MENU_AUDIO,          L"&Audio",                        L"&Audio") \
    X(MENU_AUDIO_SPATIAL,  L"Usar Sonido &Espacial de Windows", L"Use Windows &Spatial Sound") \
    X(MENU_AUDIO_RAW,      L"Modo &Crudo (Sin virtualizaci\u00F3n)", L"&Raw Mode (No Virtualization)") \
    X(MENU_AUDIO_DRC,      L"Desactivar Compresi\u00F3n &Dolby (DRC)", L"Disable &Dolby Compression (DRC)") \
    X(MENU_AUDIO_LFE,      L"Filtro de Graves &LFE",         L"&LFE Low-Pass Filter") \
    X(MENU_AUDIO_GEOM,     L"&Geometr\u00EDa de sala",       L"Room &Geometry") \
    X(MENU_AUDIO_TRAP,     L"&Trapecio (ITU)\tG",            L"&Trapezoid (ITU)\tG") \
    X(MENU_AUDIO_SQ,       L"&Cuadrado\tG",                  L"&Square\tG") \
    X(MENU_AUDIO_JOC,      L"Motor &Dolby JOC",              L"&Dolby JOC Engine") \
    X(MENU_AUDIO_RESET_CH, L"&Restablecer canales y picos",  L"&Reset Channels && Peaks") \
    X(MENU_AUDIO_MMSYS,    L"Abrir &Panel de Sonido de Windows...", L"Open Windows &Sound Panel...") \
    X(MENU_VIEW,           L"&Ver",                          L"&View") \
    X(MENU_VIEW_YT,        L"Barra de &YouTube",             L"&YouTube Bar") \
    X(MENU_VIEW_INFO,      L"&Informaci\u00F3n y Lista de Reproducci\u00F3n", L"&Track Info && Playlist") \
    X(MENU_VIEW_HEAD,      L"Panel de &Giro de Cabeza 360\u00B0", L"360\u00B0 &Head Rotation Panel") \
    X(MENU_VIEW_PARAMS,    L"&Par\u00E1metros de Audio y DSP", L"Audio && DSP &Parameters") \
    X(MENU_VIEW_CHANNELS,  L"&Matriz de Canales (Mute/Solo)", L"Channel &Matrix (Mute/Solo)") \
    X(MENU_VIEW_ALL,       L"Mostrar &todos los paneles",    L"Show &All Panels") \
    X(MENU_VIEW_MONITOR,   L"Modo &Monitor (Solo Sala 3D y Medidores)", L"&Monitor Mode (3D Room && Meters Only)") \
    X(MENU_VIEW_TECH,      L"Mostrar &detalles t\u00E9cnicos en Informaci\u00F3n", L"Show &Technical Details in Track Info") \
    X(MENU_VIEW_OBJ_IDS,   L"Mostrar &IDs de objetos 3D\tI", L"Show 3D Object &IDs\tI") \
    X(MENU_LANG,           L"&Idioma",                       L"&Language") \
    X(MENU_HELP,           L"A&yuda",                        L"&Help") \
    X(MENU_HELP_SHORTCUTS, L"&Ayuda y Atajos de Teclado...\tF1", L"&Help && Keyboard Shortcuts...\tF1") \
    X(MENU_HELP_DIAG,      L"&Diagn\u00F3stico de Motores...", L"Engine &Diagnostics...") \
    X(MENU_HELP_ABOUT,     L"&Acerca de Monitor 360...",     L"&About Monitor 360...") \
    \
    /* Dialogos nativos (Fase 3) */ \
    X(DLG_BTN_CLOSE,       L"Cerrar",                        L"Close") \
    X(DLG_BTN_COPY,        L"Copiar",                        L"Copy") \
    X(DLG_BTN_REFRESH,     L"Actualizar",                    L"Refresh") \
    X(DLG_COPIED_OK,       L"Texto copiado al portapapeles.", L"Text copied to clipboard.") \
    X(DLG_DIAG_TITLE,      L"Diagn\u00F3stico de Motores \u2014 Monitor 360", L"Engine Diagnostics \u2014 Monitor 360") \
    X(DLG_CACHE_TITLE,     L"Gestor de Cach\u00E9 en %TEMP% \u2014 Monitor 360", L"%TEMP% Cache Manager \u2014 Monitor 360") \
    X(DLG_CACHE_COL_TRACK, L"Pista / Video asociado",        L"Associated Track / Video") \
    X(DLG_CACHE_COL_ENG,   L"Renders / Formatos",            L"Renders / Formats") \
    X(DLG_CACHE_COL_SIZE,  L"Tama\u00F1o disco",             L"Disk Size") \
    X(DLG_CACHE_COL_STATE, L"Estado",                        L"Status") \
    X(DLG_CACHE_COL_FILE,  L"Archivo en %TEMP%",             L"File in %TEMP%") \
    X(DLG_CACHE_DETAIL_LBL,L"Renders / archivos de la pista seleccionada (marca para borrar individualmente):", \
                           L"Renders / files for the selected track (check to delete individually):") \
    X(DLG_CACHE_ST_ACTIVE, L"En uso",                        L"In use") \
    X(DLG_CACHE_ST_IDLE,   L"Inactivo",                      L"Inactive") \
    X(DLG_CACHE_ENG_OBJ,   L"Cavern 3D (Objetos)",           L"Cavern 3D (Objects)") \
    X(DLG_CACHE_ENG_CAV,   L"Cavern 2.1 (7.1.4)",            L"Cavern 2.1 (7.1.4)") \
    X(DLG_CACHE_ENG_OJC,   L"OpenJOC (7.1.4)",               L"OpenJOC (7.1.4)") \
    X(DLG_CACHE_ENG_YT,    L"YouTube Audio (.m360yt)",       L"YouTube Audio (.m360yt)") \
    X(DLG_CACHE_ENG_META,  L"YouTube Registro (.meta)",      L"YouTube Registry (.meta)") \
    X(DLG_CACHE_UNINDEXED, L"(Render anterior sin \u00EDndice)", L"(Legacy unindexed render)") \
    X(DLG_CACHE_BTN_SELIN, L"Marcar inactivas",              L"Check Inactive") \
    X(DLG_CACHE_BTN_DELSEL,L"Eliminar pistas marcadas...",   L"Delete Checked Tracks...") \
    X(DLG_CACHE_BTN_DELDET,L"Eliminar renders marcados...",  L"Delete Checked Renders...") \
    X(DLG_CACHE_BTN_CLRALL,L"Vaciar todo...",                L"Clear All...") \
    X(DLG_CACHE_NO_SEL,    L"Marca al menos una casilla para eliminar.", L"Check at least one item to delete.") \
    X(DLG_CACHE_SUM_FMT,   L"Total: %d pistas (%d archivos)  |  %.1f MiB en disco  (JOC: %.1f MiB  \u00B7  YouTube: %.1f MiB)", \
                           L"Total: %d tracks (%d files)  |  %.1f MiB on disk  (JOC: %.1f MiB  \u00B7  YouTube: %.1f MiB)") \
    X(DLG_CACHE_CONF_SEL,  L"\u00BFDeseas eliminar %d archivos de cach\u00E9 seleccionados (%.1f MiB)?\r\nLos archivos en reproducci\u00F3n activa se omitir\u00E1n autom\u00E1ticamente.", \
                           L"Delete %d selected cache files (%.1f MiB)?\r\nFiles currently playing will be skipped automatically.") \
    X(DLG_CACHE_CONF_ALL,  L"\u00BFDeseas vaciar por completo todo el cach\u00E9 inactivo en %%TEMP%% (%d archivos, %.1f MiB)?", \
                           L"Completely clear all inactive cache files in %%TEMP%% (%d files, %.1f MiB)?") \
    \
    /* Reorganizacion con pestanas, transporte compacto, caratula y letras (Fase B) */ \
    X(BTN_ADD_SHORT,       L"+ Abrir",                    L"+ Open") \
    X(BTN_PREV_SHORT,      L"|<<",                        L"|<<") \
    X(BTN_REW_SHORT,       L"-5s",                        L"-5s") \
    X(BTN_PLAY_SHORT,      L"Pausar",                     L"Play/Pause") \
    X(BTN_FWD_SHORT,       L"+5s",                        L"+5s") \
    X(BTN_NEXT_SHORT,      L">>|",                        L">>|") \
    X(BTN_SHUF_OFF_S,      L"\u21C4 Off",                 L"\u21C4 Off") \
    X(BTN_SHUF_ON_S,       L"\u21C4 ON",                  L"\u21C4 ON") \
    X(BTN_REP_OFF_S,       L"\u21BB Off",                 L"\u21BB Off") \
    X(BTN_REP_ALL_S,       L"\u21BB Lista",               L"\u21BB All") \
    X(BTN_REP_ONE_S,       L"\u21BB 1",                   L"\u21BB 1") \
    X(BTN_LAY_TRAP_S,      L"Trapecio",                   L"Trapezoid") \
    X(BTN_LAY_SQ_S,        L"Cuadrado",                   L"Square") \
    X(GRP_NOW_PLAYING,     L"En Reproducci\u00F3n",       L"Now Playing") \
    X(ART_NO_COVER,        L"Sin car\u00E1tula",          L"No Cover") \
    X(TAB_PLAYLIST,        L"Lista",                      L"Playlist") \
    X(TAB_LYRICS,          L"Letras",                     L"Lyrics") \
    X(TAB_HEAD360,         L"Giro 360\u00B0",             L"360\u00B0 Head") \
    X(TAB_AUDIO_DSP,       L"Audio y DSP",                L"Audio && DSP") \
    X(TAB_CHANNELS,        L"Canales 7.1.4",              L"7.1.4 Channels") \
    X(INFO_ARTIST_ALBUM,   L"Artista",                    L"Artist") \
    X(LYR_SRC_NONE,        L"Letras: No disponibles",     L"Lyrics: Unavailable") \
    X(LYR_SRC_LRC,         L"Sincronizada (.lrc)",        L"Synced (.lrc)") \
    X(LYR_SRC_EMBED,       L"Embebida en metadatos",      L"Embedded Metadata") \
    X(LYR_SRC_PLAIN,       L"Texto plano (.txt)",         L"Plain Text (.txt)") \
    X(LYR_SRC_CUSTOM,      L"Archivo .lrc cargado",       L"Loaded .lrc File") \
    X(LYR_SYNC_FMT,        L"%ls  \u00B7  Desfase: %+.1fs", L"%ls  \u00B7  Offset: %+.1fs") \
    X(LYR_BTN_LOAD,        L"Cargar .lrc...",             L"Load .lrc...") \
    X(LYR_EMPTY_HINT,      L"No se encontraron letras para esta pista.\nColoca un archivo .lrc junto al audio o usa \"Cargar .lrc...\".", \
                           L"No lyrics found for this track.\nPlace a .lrc file next to the audio or click \"Load .lrc...\".") \
    X(LYR_OPEN_TITLE,      L"Abrir archivo de letras (.lrc / .txt)", L"Open Lyrics File (.lrc / .txt)") \
    X(HEAD360_HINT,        L"Consejo: pulsa '0' para centrar al frente o usa [+] M\u00E1s Giros para activar \u00D3rbita 360\u00B0.", \
                           L"Tip: press '0' to center ahead or open [+] More Angles for 360\u00B0 Auto-Orbit.") \
    X(LBL_JOC_ENGINE,      L"Motor Dolby JOC:",           L"Dolby JOC Engine:") \
    X(CHK_MUTE_SHORT,      L"M",                          L"M") \
    X(CHK_SOLO_SHORT,      L"S",                          L"S") \
    X(TIP_MUTE_FMT,        L"Silenciar (Mute) \u2014 %ls",L"Mute \u2014 %ls") \
    X(TIP_SOLO_FMT,        L"Aislar (Solo) \u2014 %ls",   L"Solo \u2014 %ls") \
    X(MENU_VIEW_DECK,      L"&Panel de Control (Car\u00E1tula y Pesta\u00F1as)", L"&Control Deck (Artwork && Tabs)") \
    X(MENU_VIEW_TAB_PL,    L"Pesta\u00F1a: &Lista de Reproducci\u00F3n", L"Tab: &Playlist") \
    X(MENU_VIEW_TAB_LYR,   L"Pesta\u00F1a: L&etras",      L"Tab: &Lyrics") \
    X(MENU_VIEW_TAB_HEAD,  L"Pesta\u00F1a: &Giro 360\u00B0", L"Tab: &360\u00B0 Head") \
    X(MENU_VIEW_TAB_AUDIO, L"Pesta\u00F1a: &Audio y DSP", L"Tab: &Audio && DSP") \
    X(MENU_VIEW_TAB_CH,    L"Pesta\u00F1a: &Canales 7.1.4", L"Tab: 7.1.4 &Channels") \
    X(MENU_VIEW_CAM3D,     L"&C\u00E1mara Sala 3D",         L"3D Room &Camera") \
    X(CAM3D_ISO,           L"Vista Isom\u00E9trica 3D (Predeterminada)", L"3D Isometric View (Default)") \
    X(CAM3D_FRONT,         L"Vista Frontal DAW (Cl\u00E1sica)", L"DAW Front View (Classic)") \
    X(CAM3D_ELEVATED,      L"Vista Elevada (Techo 3/4)",  L"Elevated View (3/4 Ceiling)") \
    X(CAM3D_TOP,           L"Vista Superior (Planta)",    L"Top-Down View") \
    X(CAM3D_SIDE,          L"Vista Lateral Izquierda",    L"Left Side View") \
    X(CAM3D_REAR,          L"Vista Trasera (Desde Pantalla)", L"Rear View (From Screen)") \
    X(CAM3D_RESET_ZOOM,    L"Restablecer Zoom (100%)",    L"Reset Zoom (100%)") \
    X(DLG_BTN_GITHUB,      L"Perfil de GitHub",           L"GitHub Profile") \
    X(DLG_BTN_OPENJOC,     L"OpenJOC",                    L"OpenJOC") \
    X(DLG_BTN_CAVERN,      L"Cavern",                     L"Cavern") \
    \
    /* Exportador de Video (Fase D) */ \
    X(EXP_TITLE,           L"Exportar Video \u2014 Monitor 360", L"Export Video \u2014 Monitor 360") \
    X(EXP_ERR_NO_TRACK,    L"Carga una pista de audio antes de exportar un video.", L"Please load an audio track before exporting a video.") \
    X(EXP_GRP_FORMAT,      L"Formato y Nitidez Visual",   L"Format && Visual Crispness") \
    X(EXP_GRP_CONTENT,     L"Qu\u00E9 mostrar en el video", L"What to Show in the Video") \
    X(EXP_GRP_AUDIO,       L"Audio, Motor y C\u00E1mara", L"Audio, Engine && Camera") \
    X(EXP_GRP_OUTPUT,      L"Archivo de destino y Progreso", L"Destination File && Progress") \
    X(EXP_LBL_ASPECT,      L"Proporci\u00F3n:",           L"Aspect Ratio:") \
    X(EXP_LBL_RES,         L"Resoluci\u00F3n:",           L"Resolution:") \
    X(EXP_LBL_FPS,         L"Fluidez:",                   L"Frame Rate:") \
    X(EXP_LBL_QUALITY,     L"Calidad de video:",          L"Video Quality:") \
    X(EXP_ASP_16_9,        L"Horizontal 16:9 (YouTube)", L"Landscape 16:9 (YouTube)") \
    X(EXP_ASP_9_16,        L"Vertical 9:16 (Reels / TikTok)", L"Portrait 9:16 (Reels / TikTok)") \
    X(EXP_RES_480,         L"SD 480p (Muy r\u00E1pido)",  L"SD 480p (Fastest)") \
    X(EXP_RES_720,         L"HD 720p (R\u00E1pido)",     L"HD 720p (Fast)") \
    X(EXP_RES_1080,        L"Full HD 1080p (Ideal)",      L"Full HD 1080p (Best)") \
    X(EXP_RES_1440,        L"Quad HD 1440p (Ultra)",      L"Quad HD 1440p (Ultra)") \
    X(EXP_RES_2160,        L"Ultra HD 4K 2160p",          L"Ultra HD 4K 2160p") \
    X(EXP_FPS_30,          L"30 FPS (Est\u00E1ndar)",    L"30 FPS (Standard)") \
    X(EXP_FPS_60,          L"60 FPS (Muy fluido)",       L"60 FPS (Ultra smooth)") \
    X(EXP_QUAL_HIGH,       L"Alta nitidez (Redes)",       L"High sharpness (Social)") \
    X(EXP_QUAL_BAL,        L"Equilibrada",                L"Balanced") \
    X(EXP_QUAL_FAST,       L"R\u00E1pida (Ligera)",       L"Fast (Compact)") \
    X(EXP_CHK_ROOM,        L"Sala 3D de objetos",         L"3D Object Room") \
    X(EXP_CHK_RADAR,       L"Radar 360\u00B0",            L"360\u00B0 Radar") \
    X(EXP_CHK_METERS,      L"Medidores de nivel",         L"Level Meters") \
    X(EXP_CHK_BRAND,       L"Mostrar car\u00E1tula, t\u00EDtulo y barra de progreso", \
                           L"Show artwork, title && progress bar") \
    X(EXP_CHK_LYRICS,      L"Mostrar letra sincronizada (.lrc) si est\u00E1 disponible", \
                           L"Show synced lyrics (.lrc) if available") \
    X(EXP_CHK_GPU,         L"Usar aceleraci\u00F3n por GPU (Renderizado D3D11 + video por hardware)", \
                           L"Use GPU acceleration (D3D11 rendering + hardware H.264)") \
    X(EXP_LBL_OBJMODE,     L"Objetos 3D:",                L"3D Objects:") \
    X(EXP_OBJ_NATIVE,      L"Brillo por volumen real (Objetos nativos Cavern \u2014 mayor detalle)", \
                           L"Brightness by real volume (Cavern native objects \u2014 highest detail)") \
    X(EXP_OBJ_FAST,        L"Modo r\u00E1pido (Trayectorias OAMD directas \u2014 sin espera previa)", \
                           L"Fast mode (Direct OAMD trajectory scan \u2014 no wait)") \
    X(EXP_LBL_CAMERA,      L"\u00C1ngulo 3D:",             L"3D Angle:") \
    X(EXP_CAM_CURRENT,     L"Usar vista actual de la ventana", L"Use current window angle") \
    X(EXP_CAM_ISO,         L"Vista Isom\u00E9trica 3D (Cl\u00E1sica)", L"3D Isometric View (Classic)") \
    X(EXP_CAM_FRONT,       L"Vista Frontal DAW",          L"DAW Front View") \
    X(EXP_CAM_ELEV,        L"Vista Elevada 3/4",          L"Elevated 3/4 View") \
    X(EXP_CAM_ORBIT,       L"\u00D3rbita cinematogr\u00E1fica lenta (360\u00B0)", L"Slow cinematic orbit (360\u00B0)") \
    X(EXP_LBL_AUDIO,       L"Audio del video:",           L"Video Audio:") \
    X(EXP_AUD_BINAURAL,    L"Binaural 360\u00B0 para aud\u00EDfonos (Ideal YouTube / Reels / TikTok)", \
                           L"360\u00B0 Binaural for headphones (Best for YouTube / Reels / TikTok)") \
    X(EXP_AUD_ORIGINAL,    L"Conservar audio original intacto (Sin perder Atmos/calidad \u2014 FFmpeg)", \
                           L"Keep original audio untouched (Preserves Atmos/lossless \u2014 FFmpeg)") \
    X(EXP_AUD_51,          L"Surround 5.1 (Compatible con YouTube 5.1 y TV)", \
                           L"Surround 5.1 (YouTube 5.1 & TV compatible)") \
    X(EXP_LBL_BIN_ENGINE,  L"Motor binaural:",            L"Binaural Engine:") \
    X(EXP_BIN_OPENJOC_KU100, L"OpenJOC HRTF Estudio \u2014 Neumann KU 100 (Recomendado)", \
                             L"OpenJOC Studio HRTF \u2014 Neumann KU 100 (Recommended)") \
    X(EXP_BIN_OPENJOC_KEMAR, L"OpenJOC HRTF Estudio \u2014 KEMAR", \
                             L"OpenJOC Studio HRTF \u2014 KEMAR") \
    X(EXP_BIN_INTERNAL,    L"Monitor 360 Binaural Interno (Cl\u00E1sico)", \
                           L"Monitor 360 Internal Binaural (Classic)") \
    X(EXP_LBL_ENGINE,      L"Exportar con:",              L"Export Engine:") \
    X(EXP_ENG_FF_MP4,      L"FFmpeg \u2014 Video MP4 (H.264 GPU/CPU + AAC 320 kbps Hi-Fi)", \
                           L"FFmpeg \u2014 MP4 Video (GPU/CPU H.264 + 320 kbps Hi-Fi AAC)") \
    X(EXP_ENG_FF_MKV,      L"FFmpeg \u2014 Video MKV (H.264 GPU/CPU + FLAC 24-bit sin p\u00E9rdida / Original)", \
                           L"FFmpeg \u2014 MKV Video (GPU/CPU H.264 + 24-bit lossless FLAC / Original)") \
    X(EXP_ENG_WMF_MP4,     L"Windows nativo (WMF) \u2014 Video MP4 (Sin programas extra, AAC 192 kbps)", \
                           L"Windows Native (WMF) \u2014 MP4 Video (No extra tools, 192 kbps AAC)") \
    X(EXP_LBL_FILE,        L"Guardar en:",                L"Save to:") \
    X(EXP_BTN_BROWSE,      L"Examinar...",                L"Browse...") \
    X(EXP_BTN_START,       L"Exportar video",             L"Export Video") \
    X(EXP_BTN_PAUSE,       L"Pausar",                     L"Pause") \
    X(EXP_BTN_RESUME,      L"Reanudar",                   L"Resume") \
    X(EXP_BTN_OPEN_DIR,    L"Abrir carpeta",              L"Open Folder") \
    X(EXP_BTN_CANCEL,      L"Cancelar",                   L"Cancel") \
    X(EXP_ST_READY,        L"Listo para exportar.",       L"Ready to export.") \
    X(EXP_ST_PAUSED,       L"Exportaci\u00F3n en pausa. Pulsa Reanudar para continuar.", L"Export paused. Click Resume to continue.") \
    X(EXP_CONF_CANCEL_T,   L"Cancelar exportaci\u00F3n",  L"Cancel Export") \
    X(EXP_CONF_CANCEL_B,   L"\u00BFSeguro que deseas cancelar la exportaci\u00F3n del video en curso?\nSe descartar\u00E1 el avance actual.", \
                           L"Are you sure you want to cancel the video export in progress?\nCurrent progress will be discarded.") \
    X(EXP_ST_PREP,         L"Preparando audio y escena espacial (%.0f%%)...", L"Preparing audio and spatial scene (%.0f%%)...") \
    X(EXP_ST_RENDER_FMT,   L"Exportando video: %llu / %llu cuadros (%.0f%%) \u00B7 %.1fx", \
                           L"Exporting video: %llu / %llu frames (%.0f%%) \u00B7 %.1fx") \
    X(EXP_ST_FINALIZING,   L"Cerrando archivo de video y sincronizando audio...", L"Finalizing video file and syncing audio...") \
    X(EXP_ST_DONE_FMT,     L"Exportaci\u00F3n completada en %.1f s (%.1f MiB).", L"Export completed in %.1f s (%.1f MiB).") \
    X(EXP_ST_CANCELING,    L"Cancelando exportaci\u00F3n...", L"Canceling export...") \
    X(EXP_ST_CANCELED,     L"Exportaci\u00F3n cancelada.", L"Export canceled.") \
    X(EXP_ST_ERR_PREFIX,   L"Error al exportar: %ls",     L"Export error: %ls") \
    X(EXP_SUM_FFMPEG_OK,   L"FFmpeg detectado. Tip: usa Binaural 360\u00B0 para YouTube/Reels/TikTok o Original para conservar el archivo intacto.", \
                           L"FFmpeg detected. Tip: use 360\u00B0 Binaural for YouTube/Reels/TikTok, or Original to keep the source stream intact.") \
    X(EXP_SUM_NO_FFMPEG,   L"Usando codificador nativo de Windows (WMF). Para copiar audio Atmos/Original sin recomprimir instala ffmpeg.exe.", \
                           L"Using native Windows (WMF) encoder. To copy original Atmos/lossless audio untouched, add ffmpeg.exe.")

enum class StrId : int {
#define M360_GEN_ENUM(id, es, en) id,
    M360_I18N_TABLE(M360_GEN_ENUM)
#undef M360_GEN_ENUM
    COUNT
};

inline constexpr const wchar_t* kStringsES[static_cast<int>(StrId::COUNT)] = {
#define M360_GEN_ES(id, es, en) es,
    M360_I18N_TABLE(M360_GEN_ES)
#undef M360_GEN_ES
};

inline constexpr const wchar_t* kStringsEN[static_cast<int>(StrId::COUNT)] = {
#define M360_GEN_EN(id, es, en) en,
    M360_I18N_TABLE(M360_GEN_EN)
#undef M360_GEN_EN
};

inline constexpr const wchar_t* const* kLanguageTables[static_cast<int>(UiLang::COUNT)] = {
    kStringsES,
    kStringsEN
};

inline const wchar_t* TrFor(UiLang lang, StrId id) {
    int idx = static_cast<int>(id);
    if (idx < 0 || idx >= static_cast<int>(StrId::COUNT)) return L"";
    int langIdx = static_cast<int>(lang);
    if (langIdx >= 0 && langIdx < static_cast<int>(UiLang::COUNT)) {
        const wchar_t* s = kLanguageTables[langIdx][idx];
        if (s && *s) return s;
    }
    // Respaldo automatico: Ingles -> Espanol (util al agregar futuros idiomas parciales)
    if (kStringsEN[idx] && *kStringsEN[idx]) return kStringsEN[idx];
    return kStringsES[idx] ? kStringsES[idx] : L"";
}

inline const wchar_t* Tr(StrId id) {
    return TrFor(GetCurrentLang(), id);
}

// Filtro de dialogo de apertura de archivos (doble terminador NUL requerido por GetOpenFileNameW)
inline const wchar_t* GetOpenFileDialogFilter() {
    if (GetCurrentLang() == UiLang::EN) {
        return
            L"Audio / IAMF Files (*.wav;*.flac;*.m4a;*.iamf;*.eac3;*.ac3;*.mp4;*.mkv;*.mp3;*.ogg)\0"
            L"*.wav;*.flac;*.m4a;*.iamf;*.eac3;*.ac3;*.mp4;*.mkv;*.mp3;*.ogg\0"
            L"M4A / Eclipsa IAMF / Dolby Files (*.m4a;*.iamf;*.eac3;*.ac3;*.mp4)\0"
            L"*.m4a;*.iamf;*.eac3;*.ac3;*.mp4\0"
            L"WAV / FLAC Files (*.wav;*.flac)\0*.wav;*.flac\0"
            L"All Files (*.*)\0*.*\0";
    }
    return
        L"Archivos de Audio / IAMF (*.wav;*.flac;*.m4a;*.iamf;*.eac3;*.ac3;*.mp4;*.mkv;*.mp3;*.ogg)\0"
        L"*.wav;*.flac;*.m4a;*.iamf;*.eac3;*.ac3;*.mp4;*.mkv;*.mp3;*.ogg\0"
        L"Archivos M4A / Eclipsa IAMF / Dolby (*.m4a;*.iamf;*.eac3;*.ac3;*.mp4)\0"
        L"*.m4a;*.iamf;*.eac3;*.ac3;*.mp4\0"
        L"Archivos WAV / FLAC (*.wav;*.flac)\0*.wav;*.flac\0"
        L"Todos los archivos (*.*)\0*.*\0";
}

inline const wchar_t* GetLyricsFileDialogFilter() {
    if (GetCurrentLang() == UiLang::EN) {
        return
            L"Lyrics Files (*.lrc;*.txt)\0*.lrc;*.txt\0"
            L"LRC Synced Lyrics (*.lrc)\0*.lrc\0"
            L"Text Files (*.txt)\0*.txt\0"
            L"All Files (*.*)\0*.*\0";
    }
    return
        L"Archivos de Letras (*.lrc;*.txt)\0*.lrc;*.txt\0"
        L"Letras Sincronizadas LRC (*.lrc)\0*.lrc\0"
        L"Archivos de Texto (*.txt)\0*.txt\0"
        L"Todos los archivos (*.*)\0*.*\0";
}
