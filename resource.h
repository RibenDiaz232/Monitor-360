#pragma once
// ============================================================================
// resource.h - Identificadores centralizados para Monitor 360 v20
// Compatible con C++17 y windres (.rc)
// ============================================================================

// Iconos y recursos principales (100+)
#define IDI_APP_ICON                101
#define IDR_MAIN_ACCEL              301

// Dialogos nativos (200+) - Fase 3
#define IDD_HELP_SHORTCUTS          201
#define IDD_DIAGNOSTICS             202
#define IDD_ABOUT                   203

// Controles de la ventana principal (1000+)
#define IDC_BTN_ADD_FILES           1001
#define IDC_BTN_PREV_TRACK          1002
#define IDC_BTN_REW_5S              1003
#define IDC_BTN_PLAY                1004
#define IDC_BTN_FWD_5S              1005
#define IDC_BTN_NEXT_TRACK          1006
#define IDC_BTN_SHUFFLE             1008
#define IDC_BTN_REPEAT              1009
#define IDC_BTN_LAYOUT              1007

#define IDC_EDIT_YT_URL             1010
#define IDC_COMBO_YT_CODEC          1011
#define IDC_BTN_YT_PROBE            1012
#define IDC_BTN_YT_ADD_PLAY         1013

#define IDC_SLIDER_SEEK             1020

#define IDC_EDIT_MEDIA_INFO         1025
#define IDC_TAB_MAIN                1026
#define IDC_LIST_PLAYLIST           1030
#define IDC_BTN_PL_ADD              1031
#define IDC_BTN_PL_DEL              1032
#define IDC_BTN_PL_UP               1033
#define IDC_BTN_PL_DOWN             1034
#define IDC_BTN_PL_CLEAR            1035

#define IDC_SLIDER_YAW              1040
#define IDC_BTN_ROT_PRESET_BASE     1041 // 1041..1045 (5 presets)
#define IDC_BTN_PLUS_ANGLES         1046

#define IDC_CHK_WIN_SPATIAL         1050
#define IDC_COMBO_IAMF_PROFILE      1051
#define IDC_BTN_OPEN_MMSYS          1052
#define IDC_CHK_BYPASS              1053
#define IDC_CHK_DRC_SCALE           1054
#define IDC_SLIDER_REVERB           1055
#define IDC_SLIDER_DEPTH            1056
#define IDC_SLIDER_GAIN             1057
#define IDC_CHK_LFE_FILTER          1058
#define IDC_COMBO_JOC_MODE          1059
#define IDC_SLIDER_LFE_HZ           1060
#define IDC_LBL_JOC_MODE            1061
#define IDC_LBL_HEAD_HINT           1062

// Controles de pestana Letras (1070+)
#define IDC_LBL_LYRICS_STATUS       1070
#define IDC_BTN_LYR_OFF_DEC         1071
#define IDC_BTN_LYR_OFF_RST         1072
#define IDC_BTN_LYR_OFF_INC         1073
#define IDC_BTN_LYRICS_LOAD         1074

// Matriz de canales (1200..1350)
#define IDC_CHK_MUTE_BASE           1200 // 1200..1211 (12 canales)
#define IDC_CHK_SOLO_BASE           1300 // 1300..1311 (12 canales)
#define IDC_BTN_RESET_CH            1350

// Menu emergente de angulos extra y orbita (1400..1449)
#define IDC_ANG_LOOK_L              1401
#define IDC_ANG_LOOK_R              1402
#define IDC_ANG_LOOK_LS             1403
#define IDC_ANG_LOOK_RS             1404
#define IDC_ANG_LOOK_LB             1405
#define IDC_ANG_LOOK_RB             1406
#define IDC_ANG_DIAG_FL             1407
#define IDC_ANG_DIAG_FR             1408
#define IDC_ANG_DIAG_BL             1409
#define IDC_ANG_DIAG_BR             1410
#define IDC_ANG_AUTO_ORBIT          1420
#define IDC_ANG_SPEED_SLOW          1430
#define IDC_ANG_SPEED_NATURAL       1431
#define IDC_ANG_SPEED_INSTANT       1432

// Controles internos de dialogos (1500+)
#define IDC_DLG_TEXT_CONTENT        1501
#define IDC_DLG_BTN_REFRESH         1502
#define IDC_DLG_BTN_COPY            1503
#define IDC_DLG_BTN_LINK            1504
#define IDC_DLG_BTN_LINK2           1505
#define IDC_DLG_BTN_LINK3           1506
#define IDC_DLG_LIST_CACHE          1510
#define IDC_DLG_LBL_CACHE_SUMMARY   1511
#define IDC_DLG_BTN_SELECT_INACTIVE 1512
#define IDC_DLG_BTN_DELETE_SEL      1513
#define IDC_DLG_BTN_CLEAR_ALL       1514
#define IDC_DLG_BTN_CLOSE           1515
#define IDC_DLG_LBL_CACHE_DETAIL    1516
#define IDC_DLG_LIST_CACHE_DETAIL   1517
#define IDC_DLG_BTN_DELETE_DETAIL   1518

// Dialogo Exportar Video (1600+)
#define IDC_EXP_COMBO_ASPECT        1601
#define IDC_EXP_COMBO_RES           1602
#define IDC_EXP_COMBO_FPS           1603
#define IDC_EXP_COMBO_QUALITY       1604
#define IDC_EXP_CHK_ROOM3D          1605
#define IDC_EXP_CHK_RADAR           1606
#define IDC_EXP_CHK_METERS          1607
#define IDC_EXP_CHK_BRANDING        1608
#define IDC_EXP_CHK_LYRICS          1609
#define IDC_EXP_COMBO_OBJMODE       1610
#define IDC_EXP_COMBO_CAMERA        1611
#define IDC_EXP_COMBO_AUDIO         1612
#define IDC_EXP_COMBO_ENGINE        1613
#define IDC_EXP_EDIT_OUTPUT         1614
#define IDC_EXP_BTN_BROWSE          1615
#define IDC_EXP_LBL_SUMMARY         1616
#define IDC_EXP_PROGRESS            1617
#define IDC_EXP_LBL_STATUS          1618
#define IDC_EXP_BTN_START           1619
#define IDC_EXP_BTN_OPEN_FOLDER     1620
#define IDC_EXP_BTN_CANCEL          1621
#define IDC_EXP_CHK_GPU             1622
#define IDC_EXP_BTN_PAUSE           1623
#define IDC_EXP_COMBO_BIN_ENGINE    1624

// Barra de menus principal (2000+) - Fase 2
// Archivo
#define IDM_FILE_OPEN               2001
#define IDM_FILE_ADD_QUEUE          2002
#define IDM_FILE_PASTE_YT           2003
#define IDM_FILE_CLEAR_PLAYLIST     2004
#define IDM_FILE_CLEAR_CACHE        2005
#define IDM_FILE_RERENDER_JOC       2006
#define IDM_FILE_EXPORT_VIDEO       2007
#define IDM_FILE_EXIT               2009

// Reproduccion
#define IDM_PLAY_TOGGLE             2101
#define IDM_PLAY_PREV               2102
#define IDM_PLAY_NEXT               2103
#define IDM_PLAY_REW_5S             2104
#define IDM_PLAY_FWD_5S             2105
#define IDM_PLAY_VOL_UP             2106
#define IDM_PLAY_VOL_DOWN           2107
#define IDM_PLAY_HEAD_FRONT         2108
#define IDM_PLAY_TOGGLE_ORBIT       2109
#define IDM_PLAY_SHUFFLE            2110
#define IDM_PLAY_REPEAT_OFF         2111
#define IDM_PLAY_REPEAT_ALL         2112
#define IDM_PLAY_REPEAT_ONE         2113

// Audio
#define IDM_AUDIO_WIN_SPATIAL       2201
#define IDM_AUDIO_BYPASS            2202
#define IDM_AUDIO_DRC_DISABLE       2203
#define IDM_AUDIO_LFE_FILTER        2204
#define IDM_AUDIO_LAYOUT_TRAPEZOID  2210
#define IDM_AUDIO_LAYOUT_SQUARE     2211
#define IDM_AUDIO_LAYOUT_TOGGLE     2212
#define IDM_AUDIO_JOC_OFF           2220
#define IDM_AUDIO_JOC_CAVERN714     2221
#define IDM_AUDIO_JOC_OPENJOC       2222
#define IDM_AUDIO_JOC_CAVERN3D      2223
#define IDM_AUDIO_RESET_CHANNELS    2230
#define IDM_AUDIO_OPEN_MMSYS        2231

// Ver
#define IDM_VIEW_YOUTUBE_BAR        2301
#define IDM_VIEW_CONTROL_DECK       2302
#define IDM_VIEW_INFO_PLAYLIST      2302
#define IDM_VIEW_HEAD_TRACK         2303
#define IDM_VIEW_AUDIO_PARAMS       2304
#define IDM_VIEW_CHANNEL_MATRIX     2305
#define IDM_VIEW_SHOW_ALL           2306
#define IDM_VIEW_MONITOR_ONLY       2307
#define IDM_VIEW_TECH_INFO          2308
#define IDM_VIEW_OBJECT_IDS         2309
#define IDM_VIEW_TAB_BASE           2310
#define IDM_VIEW_TAB_PLAYLIST       2310
#define IDM_VIEW_TAB_LYRICS         2311
#define IDM_VIEW_TAB_HEAD360        2312
#define IDM_VIEW_TAB_AUDIO          2313
#define IDM_VIEW_TAB_CHANNELS       2314
#define IDM_CAM3D_ISO               2320
#define IDM_CAM3D_FRONT             2321
#define IDM_CAM3D_ELEVATED          2322
#define IDM_CAM3D_TOP               2323
#define IDM_CAM3D_SIDE              2324
#define IDM_CAM3D_REAR              2325
#define IDM_CAM3D_RESET_ZOOM        2326

// Idioma (2400..2449 extensible a futuros idiomas)
#define IDM_LANG_BASE               2400
#define IDM_LANG_ES                 2400
#define IDM_LANG_EN                 2401

// Ayuda
#define IDM_HELP_SHORTCUTS          2501
#define IDM_HELP_DIAGNOSTICS        2502
#define IDM_HELP_ABOUT              2503
