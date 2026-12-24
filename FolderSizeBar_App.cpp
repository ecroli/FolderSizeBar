// ============================================================================
// FolderSizeBar 独立桌面版 v2.0 (系统级重构 · 极致低占用 · Fluent UI 美学版)
// ============================================================================
// v2.0 全面重构优化（100% 保留全部既有功能）:
//   [内存优化]
//     - 配套 v2.0 扁平 32B FsNode + 侵入式链表 + UTF-8 字符串池引擎，内存降约 70%
//     - 离屏双缓冲位图 (BackBuffer) 与 GDI+ 中英文字体缓存 (FontCache) 复用，
//       杜绝重绘/悬停/缩放时反复创建销毁 GDI/GDI+ 对象
//   [CPU 优化]
//     - 纯事件驱动空闲休眠：无资源管理器前台时后台线程 INFINITE 挂起、定时器自动停用 (0.0% CPU)
//     - WinEvent 60ms 节流合并突发事件；系统深浅色状态缓存（仅 WM_SETTINGCHANGE 刷新）
//     - 多卷 MFT 扫描单线程顺序低优先级执行，避免并发抢占 CPU 与峰值内存
//   [磁盘优化]
//     - 崩溃守护面包屑改用 4KB 命名共享内存 (SharedMemory)，彻底消除周期性写盘 (0 磁盘写入)
//     - 仅在真正发生崩溃/卡顿或手动导出时写入 UTF-8 BOM 诊断报告
//   [UI 美学升级]
//     - Windows 11 原生圆角 (DWMWA_WINDOW_CORNER_PREFERENCE)、精细分割线、柔和悬停光晕
//     - 基于亮度感知的自动文字反色对比度 (WCAG)，单色渐变浅色块文字依然清晰锐利
//     - 子目录空间占用图示弹窗与可缩放换肤设置界面全面遵循 8px 网格与 Fluent 视觉规范
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <cstring>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <exdisp.h>
#include <dbt.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <gdiplus.h>
#include <psapi.h>
#include <winnetwk.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <deque>
#include <exception>
#include <iomanip>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "mft_volume_engine.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "mpr.lib")

namespace {

constexpr UINT     WM_TRAYICON       = WM_APP + 1;
constexpr UINT     WM_APP_DATA_READY      = WM_APP + 2;
constexpr UINT     WM_APP_DEFERRED_MCLICK = WM_APP + 3;
constexpr UINT     WM_APP_STATE_SYNC      = WM_APP + 4;
constexpr UINT_PTR kTimerPostSettingsSyncId = 7;
constexpr UINT_PTR kTimerTabWatchId  = 1002;
constexpr UINT_PTR kTimerHeartbeatId = 1003;
constexpr UINT     kTrayIconId       = 1;

constexpr DWORD    kDwmUseImmersiveDarkMode   = 20;
constexpr DWORD    kDwmWindowCornerPreference = 33;
constexpr DWORD    kDwmWcpRound               = 2;
constexpr DWORD    kDwmWcpRoundSmall          = 3;

// 托盘菜单命令 ID
constexpr UINT kMenuToggleBar        = 2001;
constexpr UINT kMenuSettings         = 2002;
constexpr UINT kMenuExportDiag       = 2003;
constexpr UINT kMenuExit             = 2004;

// 空间条右键菜单命令 ID
constexpr UINT kSegMenuVisualChart   = 2101;
constexpr UINT kSegMenuOpen          = 2102;
constexpr UINT kSegMenuLocate        = 2103;
constexpr UINT kSegMenuCopyPath      = 2104;
constexpr UINT kSegMenuProps         = 2105;
constexpr UINT kSegMenuNativeShell   = 2106;

// 设置窗口控件 ID
constexpr int IDC_GRP_APPEARANCE     = 3100;
constexpr int IDC_GRP_FONT           = 3101;
constexpr int IDC_GRP_DOCK_SYS       = 3102;
constexpr int IDC_GRP_PROPS          = 3103;
constexpr int IDC_GRP_ICONS          = 3104;

constexpr int IDC_LBL_STYLE          = 3201;
constexpr int IDC_LBL_THEME          = 3202;
constexpr int IDC_LBL_BG             = 3203;
constexpr int IDC_LBL_MONO           = 3204;
constexpr int IDC_LBL_HEIGHT         = 3205;
constexpr int IDC_LBL_OPACITY        = 3206;
constexpr int IDC_LBL_RADIUS         = 3207;
constexpr int IDC_LBL_GAP            = 3208;
constexpr int IDC_LBL_IDLE           = 3209;
constexpr int IDC_LBL_FONT_CN        = 3210;
constexpr int IDC_LBL_FONT_EN        = 3211;
constexpr int IDC_LBL_FONT_SIZE      = 3212;
constexpr int IDC_LBL_LABEL_W        = 3213;
constexpr int IDC_LBL_LABEL_PX       = 3214;
constexpr int IDC_LBL_DOCK           = 3215;
constexpr int IDC_LBL_RCLICK         = 3216;
constexpr int IDC_LBL_SET_THEME      = 3217;
constexpr int IDC_LBL_PROP_HINT      = 3218;
constexpr int IDC_LBL_ICON_0         = 3220;

constexpr int IDC_EDIT_IDLE_TITLE    = 3001;
constexpr int IDC_COMBO_THEME        = 3002;
constexpr int IDC_COMBO_BAR_STYLE    = 3003;
constexpr int IDC_COMBO_BG_MODE      = 3004;
constexpr int IDC_BTN_PICK_BG_COLOR  = 3005;
constexpr int IDC_BTN_PICK_TXT_COLOR = 3006;
constexpr int IDC_BTN_PICK_DIR_MONO  = 3007;
constexpr int IDC_BTN_PICK_FILE_MONO = 3008;
constexpr int IDC_EDIT_HEIGHT        = 3009;
constexpr int IDC_EDIT_OPACITY       = 3010;
constexpr int IDC_EDIT_RADIUS        = 3011;
constexpr int IDC_EDIT_SEG_GAP       = 3012;
constexpr int IDC_CHK_SHOW_BORDER    = 3013;

constexpr int IDC_COMBO_FONT_CN      = 3014;
constexpr int IDC_BTN_PICK_FONT_CN   = 3015;
constexpr int IDC_COMBO_FONT_EN      = 3016;
constexpr int IDC_BTN_PICK_FONT_EN   = 3017;
constexpr int IDC_EDIT_FONT_SIZE     = 3018;
constexpr int IDC_COMBO_LABEL_MODE   = 3019;
constexpr int IDC_EDIT_LABEL_WIDTH   = 3020;

constexpr int IDC_COMBO_BOTTOM_DOCK  = 3021;
constexpr int IDC_COMBO_RCLICK_MODE  = 3022;
constexpr int IDC_COMBO_SET_THEME    = 3023;
constexpr int IDC_CHK_AUTO_START     = 3024;

constexpr int IDC_CHK_FILE_INFO      = 3025;
constexpr int IDC_CHK_FOLDER_INFO    = 3026;
constexpr int IDC_LIST_PROP_ORDER    = 3027;

constexpr int IDC_EDIT_ICON_APP      = 3030;
constexpr int IDC_EDIT_ICON_ACTIVE   = 3031;
constexpr int IDC_EDIT_ICON_SCAN     = 3032;
constexpr int IDC_EDIT_ICON_IDLE     = 3033;
constexpr int IDC_EDIT_ICON_PROP     = 3034;
constexpr int IDC_EDIT_ICON_ERROR    = 3035;
constexpr int IDC_BTN_BROWSE_APP     = 3040;
constexpr int IDC_BTN_BROWSE_ACTIVE  = 3041;
constexpr int IDC_BTN_BROWSE_SCAN    = 3042;
constexpr int IDC_BTN_BROWSE_IDLE    = 3043;
constexpr int IDC_BTN_BROWSE_PROP    = 3044;
constexpr int IDC_BTN_BROWSE_ERROR   = 3045;

constexpr int IDC_BTN_SAVE           = 3050;
constexpr int IDC_BTN_RESET          = 3051;
constexpr int IDC_BTN_OPEN_LOGS      = 3052;
constexpr int IDC_COMBO_LCLICK_MODE  = 3053;
constexpr int IDC_COMBO_MCLICK_MODE  = 3054;
constexpr int IDC_COMBO_SEG_LABEL    = 3055;
constexpr int IDC_BTN_PREVIEW        = 3056;
constexpr int IDC_BTN_EXPORT_CFG     = 3057;
constexpr int IDC_BTN_IMPORT_CFG     = 3058;
constexpr int IDC_LBL_LCLICK         = 3230;
constexpr int IDC_LBL_MCLICK         = 3231;
constexpr int IDC_LBL_SEG_LABEL      = 3232;
constexpr int kHotkeyToggleBarId     = 9001;
constexpr UINT kMenuRefreshDrive     = 1005;
constexpr UINT kMenuIgnoreCurrentDir = 1006;
constexpr int  IDC_TAB_SETTINGS      = 3060;
constexpr int  IDC_GRP_FILTER        = 3105;
constexpr int  IDC_GRP_MAINT         = 3106;
constexpr int  IDC_LBL_IGNORE_PATHS  = 3233;
constexpr int  IDC_EDIT_IGNORE_PATHS = 3061;
constexpr int  IDC_BTN_ADD_CUR_IGN   = 3062;
constexpr int  IDC_BTN_CLEAR_IGN     = 3063;
constexpr int  IDC_LBL_IGNORE_HINT   = 3234;
constexpr int  IDC_BTN_CANCEL        = 3064;
constexpr int  IDC_LBL_LIVE_HINT     = 3235;
constexpr int  IDC_CHK_IGN_HIDDEN    = 3065;
constexpr int  IDC_CHK_IGN_SYSTEM    = 3066;
constexpr int  IDC_COMBO_IGN_PRESET  = 3067;
constexpr int  IDC_BTN_ADD_PRESET    = 3068;
constexpr int  IDC_LBL_IGN_PRESET    = 3236;
constexpr int  IDC_COMBO_LANG        = 3069;
constexpr int  IDC_LBL_LANG          = 3237;
constexpr int  IDC_CHK_GUIDE_BUBBLES = 3070;
constexpr int  IDC_COMBO_GUIDE_STYLE = 3071;
constexpr int  IDC_COMBO_GUIDE_SIZE  = 3072;
constexpr int  IDC_LBL_GUIDE_STYLE   = 3238;
constexpr int  IDC_LBL_GUIDE_SIZE    = 3239;
constexpr int  IDC_PREVIEW_ICON_0    = 3240;
constexpr int  IDC_COMBO_EXT_REFRESH = 3073;
constexpr int  IDC_EDIT_EXT_DELAY    = 3074;
constexpr int  IDC_LBL_EXT_REFRESH   = 3246;
constexpr int  IDC_LBL_EXT_DELAY     = 3247;
constexpr int  IDC_EDIT_GUIDE_SCALE  = 3075;
constexpr int  IDC_COMBO_QMENU_SIZE  = 3076;
constexpr int  IDC_EDIT_QMENU_SCALE  = 3077;
constexpr int  IDC_COMBO_POPUP_SIZE  = 3078;
constexpr int  IDC_EDIT_POPUP_SCALE  = 3079;
constexpr int  IDC_EDIT_GUIDE_DUR    = 3080;
constexpr int  IDC_COMBO_NET_PROFILE = 3081;
constexpr int  IDC_EDIT_NET_DEPTH    = 3082;
constexpr int  IDC_EDIT_NET_SEC      = 3083;
constexpr int  IDC_EDIT_NET_CACHE    = 3084;
constexpr int  IDC_LBL_QMENU_SIZE    = 3248;
constexpr int  IDC_LBL_GUIDE_PCT     = 3249;
constexpr int  IDC_LBL_QMENU_PCT     = 3250;
constexpr int  IDC_LBL_POPUP_SIZE    = 3251;
constexpr int  IDC_LBL_POPUP_PCT     = 3252;
constexpr int  IDC_LBL_GUIDE_DUR     = 3253;
constexpr int  IDC_LBL_GUIDE_SEC     = 3254;
constexpr int  IDC_LBL_NET_PROFILE   = 3255;
constexpr int  IDC_LBL_NET_DEPTH     = 3256;
constexpr int  IDC_LBL_NET_SEC       = 3257;
constexpr int  IDC_LBL_NET_CACHE     = 3258;
constexpr UINT_PTR kTimerGuideBarId      = 5;
constexpr UINT_PTR kTimerHideGraceId     = 6;
constexpr UINT_PTR kTimerSettingsGuideId = 101;
constexpr UINT_PTR kTimerPopupGuideId    = 102;


// ----------------------------------------------------------------------------
// 多语言国际化引擎 (0=English 默认, 1=简体中文, 2=繁體中文, 3=日本語, 4=한국어, 5=Español)
// ----------------------------------------------------------------------------
constexpr int kUiLangCount = 6;
static std::atomic<int> g_uiLang{ 0 };

enum class UiStr : int {
    PropSize = 0, PropType, PropModified, PropCreated, PropAttrs, PropPath, PropUnknown,
    DefaultIdleTitle, ShortIdleTitle,
    FolderWord, FileWord, AttrReadOnly, AttrHidden, AttrSystem, AttrNormal,
    TrayActive, TrayScanning, TrayIdle, TrayFileProp, TrayError, TrayInitTip,
    PopupTitlePrefix, PopupTabItems, PopupTabCategory, PopupTabExt, PopupTabTopFiles,
    PopupKeyHint, PopupEmpty, PopupWindowTitle,
    PrefixDir, PrefixFile, PrefixFolder,
    MenuViewRatio, MenuOpenFolder, MenuOpenFile, MenuLocate, MenuCopyPath, MenuProps, MenuNativeShell,
    MenuRefreshDrive, MenuIgnoreCurDir, MenuSettings, MenuToggleBar, MenuExportDiag, MenuExit,
    BadgeDirProp, BadgeFileProp,
    PropSepSize, PropSepSizePending, PropSepType, PropSepModified, PropSepCreated, PropSepAttrs, PropSepPath,
    BarIndexing, BarDirTotal, BarTipTotal, BarNonNtfs, BarNonNtfsTip, BarOthers,
    TipSizeLabel, TipDirHint, TipFileHint,
    FilterIcons, FilterIni, MsgConfigExported,
    SettingsTitle,
    TabAppearance, TabInteraction, TabProps, TabIcons,
    GrpAppearance, GrpFont, GrpDockSys, GrpFilter, GrpProps, GrpIcons, GrpMaint,
    LblStyle, StyleFlat, StyleGradient, StylePill, StyleOutline,
    LblTheme, ThemeRainbow, ThemeMorandi, ThemeBiz, ThemeNeon, ThemeMono,
    LblBg, BgFollowSys, BgLight, BgDark, BgCustom, BtnBgColor, BtnTextColor,
    LblMono, BtnDirColor, BtnFileColor,
    LblSegLabel, SegNamePct, SegNameSize, SegSizePct, SegNameOnly,
    LblHeight, LblOpacity, LblRadius, LblGap, ChkShowBorder, LblIdleTitle,
    LblFontCN, LblFontEN, BtnPickFont, LblFontSize, LblLabelWidth, LblModeAuto, LblModeFixed,
    LblDock, DockInner, DockOuter, LblSetTheme, LblLang,
    LblLClick, LblMClick, LblRClick,
    ActOpen, ActRatioPopup, ActQuickMenu, ActNativeMenu, ActCopyPath, ActLocate, ActNone,
    ChkAutoStart, ChkIgnHidden, ChkIgnSystem, LblIgnPreset, BtnAddPreset,
    PresetSys, PresetDev, PresetTemp, PresetProg, PresetHidden,
    LblIgnorePaths, BtnAddCurIgn, BtnClearIgn, LblIgnoreHint,
    ChkFileInfo, ChkFolderInfo, LblPropHint,
    LblIcon0, LblIcon1, LblIcon2, LblIcon3, LblIcon4, LblIcon5, BtnBrowse,
    BtnImportCfg, BtnExportCfg, BtnReset, BtnOpenLogs,
    LblLiveHint, BtnSaveClose, BtnCancel,
    CatVideo, CatImage, CatAudio, CatArchive, CatSystem, CatDoc, CatCode, CatOther, CatNoExt,
    ChkGuideBubbles,
    GuideBarLeftTitle, GuideBarLeftBody,
    GuideBarSegTitle, GuideBarSegBody,
    GuideBarPropTitle, GuideBarPropBody,
    GuidePopupCrumbTitle, GuidePopupCrumbBody,
    GuidePopupTabTitle, GuidePopupTabBody,
    GuideSetAppearTitle, GuideSetAppearBody,
    GuideSetFontTitle, GuideSetFontBody,
    GuideSetDockLangTitle, GuideSetDockLangBody,
    GuideSetMouseTitle, GuideSetMouseBody,
    GuideSetFilterTitle, GuideSetFilterBody,
    GuideSetPropsTitle, GuideSetPropsBody,
    GuideSetIconsTitle, GuideSetIconsBody,
    GuideSetMaintTitle, GuideSetMaintBody,
    LblGuideStyle, GuideStyleFrosted, GuideStyleSolid, GuideStyleVibrant, GuideStyleMinimal,
    LblGuideSize, GuideSizeCompact, GuideSizeStd, GuideSizeLarge,
    LblExtRefresh, ExtModeAuto, ExtModeDelay, ExtModeManual, ExtModeDisabled, LblExtDelay,
    BarExtManual, BarExtDelay, BarExtDelayTail, BarExtDisabled, MsgAutoStartFail,
    LblQuickMenuSize, MenuSizeXL,
    LblPopupSize, LblGuideDur, LblGuideSecHint,
    LblNetProfile, NetProfLight, NetProfBalanced, NetProfDeep, NetProfCustom,
    LblNetDepth, LblNetSec, LblNetCache,
    Count
};

static const wchar_t* kUiTable[][kUiLangCount] = {
    // Prop fields
    { L"Size", L"大小", L"大小", L"サイズ", L"크기", L"Tamaño" },
    { L"Type", L"类型", L"類型", L"種類", L"유형", L"Tipo" },
    { L"Modified", L"修改时间", L"修改時間", L"更新日時", L"수정 날짜", L"Modificado" },
    { L"Created", L"创建时间", L"建立時間", L"作成日時", L"만든 날짜", L"Creado" },
    { L"Attributes", L"系统属性", L"系統屬性", L"属性", L"속성", L"Atributos" },
    { L"Full Path", L"完整路径", L"完整路徑", L"フルパス", L"전체 경로", L"Ruta completa" },
    { L"Unknown", L"未知属性", L"未知屬性", L"不明", L"알 수 없음", L"Desconocido" },
    // Idle titles
    { L"SizeBar · NTFS volumes only", L"空间条 · 仅支持 NTFS 卷", L"空間條 · 僅支援 NTFS 磁碟區", L"SizeBar · NTFS ボリュームのみ対応", L"SizeBar · NTFS 볼륨만 지원", L"SizeBar · Solo volúmenes NTFS" },
    { L"SizeBar", L"空间条", L"空間條", L"SizeBar", L"SizeBar", L"SizeBar" },
    // File/Folder words & attrs
    { L"Folder", L"文件夹", L"資料夾", L"フォルダー", L"폴더", L"Carpeta" },
    { L"File", L"文件", L"檔案", L"ファイル", L"파일", L"Archivo" },
    { L"Read-only ", L"只读 ", L"唯讀 ", L"読み取り専用 ", L"읽기 전용 ", L"Solo lectura " },
    { L"Hidden ", L"隐藏 ", L"隱藏 ", L"隠し ", L"숨김 ", L"Oculto " },
    { L"System ", L"系统 ", L"系統 ", L"システム ", L"시스템 ", L"Sistema " },
    { L"Normal", L"常规", L"一般", L"標準", L"일반", L"Normal" },
    // Tray tips
    { L"FolderSizeBar · Active", L"FolderSizeBar · 活跃", L"FolderSizeBar · 作用中", L"FolderSizeBar · アクティブ", L"FolderSizeBar · 활성", L"FolderSizeBar · Activo" },
    { L"FolderSizeBar · Indexing", L"FolderSizeBar · 索引中", L"FolderSizeBar · 索引中", L"FolderSizeBar · インデックス中", L"FolderSizeBar · 인덱싱 중", L"FolderSizeBar · Indexando" },
    { L"FolderSizeBar · Idle", L"FolderSizeBar · 待机", L"FolderSizeBar · 待機", L"FolderSizeBar · 待機中", L"FolderSizeBar · 대기", L"FolderSizeBar · Inactivo" },
    { L"FolderSizeBar · Property Mode", L"FolderSizeBar · 属性模式", L"FolderSizeBar · 屬性模式", L"FolderSizeBar · プロパティ表示", L"FolderSizeBar · 속성 모드", L"FolderSizeBar · Modo propiedades" },
    { L"FolderSizeBar · Log Exported", L"FolderSizeBar · 已导出日志", L"FolderSizeBar · 已匯出記錄", L"FolderSizeBar · ログ出力済み", L"FolderSizeBar · 로그 내보냄", L"FolderSizeBar · Registro exportado" },
    { L"FolderSizeBar · Double-click for Settings", L"FolderSizeBar · 双击打开设置", L"FolderSizeBar · 連按兩下開啟設定", L"FolderSizeBar · ダブルクリックで設定", L"FolderSizeBar · 더블클릭하여 설정 열기", L"FolderSizeBar · Doble clic para Ajustes" },
    // Popup
    { L"Usage · Total ", L"目录占用 · 共 ", L"目錄佔用 · 共 ", L"使用量 · 合計 ", L"사용량 · 총 ", L"Uso · Total " },
    { L"Items", L"子项", L"子項目", L"項目", L"항목", L"Elementos" },
    { L"Types", L"类型", L"類型", L"種類", L"유형", L"Tipos" },
    { L"Ext", L"扩展名", L"副檔名", L"拡張子", L"확장자", L"Ext" },
    { L"Top", L"大文件", L"大檔案", L"大容量", L"대용량", L"Mayores" },
    { L"1-4 Views · Backspace Up · Esc Close", L"1-4 切换 · Backspace 上级 · Esc 关闭", L"1-4 切換 · Backspace 上層 · Esc 關閉", L"1-4 切替 · Backspace 上へ · Esc 閉じる", L"1-4 전환 · Backspace 상위 · Esc 닫기", L"1-4 Vistas · Backspace Subir · Esc Cerrar" },
    { L"Empty folder or no NTFS index", L"当前目录为空或无 NTFS 索引", L"目前目錄為空或無 NTFS 索引", L"空のフォルダーまたは NTFS 未インデックス", L"빈 폴더이거나 NTFS 인덱스가 없습니다", L"Carpeta vacía o sin índice NTFS" },
    { L"Folder Space Breakdown", L"目录空间占比", L"目錄空間佔比", L"フォルダー容量内訳", L"폴더 공간 비율", L"Desglose de espacio" },
    // Prefixes
    { L"[Dir] ", L"[目录] ", L"[目錄] ", L"[DIR] ", L"[폴더] ", L"[Dir] " },
    { L"[File] ", L"[文件] ", L"[檔案] ", L"[FILE] ", L"[파일] ", L"[Arch] " },
    { L"[Folder] ", L"[文件夹] ", L"[資料夾] ", L"[フォルダー] ", L"[폴더] ", L"[Carpeta] " },
    // Menus
    { L"Folder Breakdown...", L"查看目录占比...", L"檢視目錄佔比...", L"容量内訳を表示...", L"폴더 비율 보기...", L"Ver desglose..." },
    { L"Open Folder", L"打开文件夹", L"開啟資料夾", L"フォルダーを開く", L"폴더 열기", L"Abrir carpeta" },
    { L"Open File", L"打开文件", L"開啟檔案", L"ファイルを開く", L"파일 열기", L"Abrir archivo" },
    { L"Reveal in Explorer", L"定位所在位置", L"定位所在位置", L"エクスプローラーで表示", L"위치 열기", L"Mostrar en Explorador" },
    { L"Copy Path", L"复制路径", L"複製路徑", L"パスをコピー", L"경로 복사", L"Copiar ruta" },
    { L"Properties", L"属性", L"內容", L"プロパティ", L"속성", L"Propiedades" },
    { L"System Context Menu...", L"系统右键菜单...", L"系統右鍵選單...", L"システムメニュー...", L"시스템 메뉴...", L"Menú del sistema..." },
    { L"Refresh Drive Index", L"刷新当前盘索引", L"重新整理目前磁碟索引", L"ドライブ索引を更新", L"드라이브 인덱스 새로고침", L"Actualizar índice" },
    { L"Ignore Current Folder", L"忽略当前目录", L"忽略目前目錄", L"このフォルダーを除外", L"현재 폴더 무시", L"Ignorar carpeta actual" },
    { L"Settings...", L"设置...", L"設定...", L"設定...", L"설정...", L"Ajustes..." },
    { L"Enable Size Bar (Alt+Shift+S)", L"启用空间条 (Alt+Shift+S)", L"啟用空間條 (Alt+Shift+S)", L"サイズバー有効 (Alt+Shift+S)", L"크기 막대 사용 (Alt+Shift+S)", L"Activar barra (Alt+Shift+S)" },
    { L"Export Diagnostic Log", L"导出诊断日志", L"匯出診斷記錄", L"診断ログを出力", L"진단 로그 내보내기", L"Exportar registro" },
    { L"Exit", L"退出", L"結束", L"終了", L"종료", L"Salir" },
    // Bar Property Mode
    { L"Folder Info", L"目录属性", L"目錄屬性", L"フォルダー情報", L"폴더 속성", L"Info carpeta" },
    { L"File Info", L"文件属性", L"檔案屬性", L"ファイル情報", L"파일 속성", L"Info archivo" },
    { L"  ·  Size: ", L"  ·  大小: ", L"  ·  大小: ", L"  ·  サイズ: ", L"  ·  크기: ", L"  ·  Tamaño: " },
    { L"  ·  Size: (Indexing/Non-NTFS)", L"  ·  大小: (索引中/非NTFS)", L"  ·  大小: (索引中/非NTFS)", L"  ·  サイズ: (索引中/非NTFS)", L"  ·  크기: (인덱싱/비NTFS)", L"  ·  Tamaño: (Indexando/No NTFS)" },
    { L"  ·  Type: ", L"  ·  类型: ", L"  ·  類型: ", L"  ·  種類: ", L"  ·  유형: ", L"  ·  Tipo: " },
    { L"  ·  Modified: ", L"  ·  修改: ", L"  ·  修改: ", L"  ·  更新: ", L"  ·  수정: ", L"  ·  Modif.: " },
    { L"  ·  Created: ", L"  ·  创建: ", L"  ·  建立: ", L"  ·  作成: ", L"  ·  생성: ", L"  ·  Creado: " },
    { L"  ·  Attrs: ", L"  ·  属性: ", L"  ·  屬性: ", L"  ·  属性: ", L"  ·  속성: ", L"  ·  Atrib.: " },
    { L"  ·  Path: ", L"  ·  路径: ", L"  ·  路徑: ", L"  ·  パス: ", L"  ·  경로: ", L"  ·  Ruta: " },
    // Bar Status
    { L"Indexing NTFS volume...", L"正在建立 NTFS 索引...", L"正在建立 NTFS 索引...", L"NTFS インデックス作成中...", L"NTFS 인덱스 생성 중...", L"Indexando volumen NTFS..." },
    { L"Total: ", L"目录总计: ", L"目錄總計: ", L"合計: ", L"합계: ", L"Total: " },
    { L"\nTotal Size: ", L"\n总占用: ", L"\n總佔用: ", L"\n合計サイズ: ", L"\n총 용량: ", L"\nTamaño total: " },
    { L"Non-NTFS / Network · Click to Scan", L"非 NTFS / 网盘 · 点击按需统计", L"非 NTFS / 網路磁碟 · 點擊按需統計", L"非NTFS/ネットワーク · クリックで集計", L"비NTFS/네트워크 · 클릭하여 집계", L"No NTFS / Red · Clic para escanear" },
    { L"\nClick left label for a quick single-level scan (no background lock)", L"\n点击左侧标签执行单次轻量统计（仅统计当前层文件，不常驻后台）", L"\n點擊左側標籤執行單次輕量統計（僅統計目前層檔案，不常駐背景）", L"\n左ラベルをクリックして現在階層のみ軽量集計（常駐なし）", L"\n왼쪽 라벨 클릭 시 현재 폴더만 1회 가볍게 집계합니다", L"\nClic en la etiqueta izquierda para escaneo rápido de este nivel" },
    { L"Others", L"其他", L"其他", L"その他", L"기타", L"Otros" },
    // Tooltips
    { L"\nSize: ", L"\n大小: ", L"\n大小: ", L"\nサイズ: ", L"\n크기: ", L"\nTamaño: " },
    { L"\nLeft-click Open · Right-click Menu", L"\n左键打开 · 右键更多操作", L"\n左鍵開啟 · 右鍵更多操作", L"\n左クリックで開く · 右クリックでメニュー", L"\n좌클릭 열기 · 우클릭 메뉴", L"\nClic izq. Abrir · Clic der. Menú" },
    { L"\nRight-click for more options", L"\n右键更多操作", L"\n右鍵更多操作", L"\n右クリックでメニュー", L"\n우클릭으로 메뉴 열기", L"\nClic der. para más opciones" },
    // Dialogs
    { L"Icons & Images (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0All Files (*.*)\0*.*\0",
      L"图标与图片 (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0所有文件 (*.*)\0*.*\0",
      L"圖示與圖片 (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0所有檔案 (*.*)\0*.*\0",
      L"アイコン・画像 (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0すべてのファイル (*.*)\0*.*\0",
      L"아이콘 및 이미지 (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0모든 파일 (*.*)\0*.*\0",
      L"Iconos e imágenes (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0Todos los archivos (*.*)\0*.*\0" },
    { L"Config File (*.ini)\0*.ini\0All Files (*.*)\0*.*\0",
      L"配置文件 (*.ini)\0*.ini\0所有文件 (*.*)\0*.*\0",
      L"設定檔 (*.ini)\0*.ini\0所有檔案 (*.*)\0*.*\0",
      L"設定ファイル (*.ini)\0*.ini\0すべてのファイル (*.*)\0*.*\0",
      L"설정 파일 (*.ini)\0*.ini\0모든 파일 (*.*)\0*.*\0",
      L"Archivo de config (*.ini)\0*.ini\0Todos los archivos (*.*)\0*.*\0" },
    { L"Configuration exported.", L"配置已导出。", L"設定已匯出。", L"設定をエクスポートしました。", L"설정을 내보냈습니다.", L"Configuración exportada." },
    // Settings Window
    { L"FolderSizeBar Settings", L"FolderSizeBar 设置", L"FolderSizeBar 設定", L"FolderSizeBar 設定", L"FolderSizeBar 설정", L"Ajustes de FolderSizeBar" },
    { L"Appearance & Font", L"外观与字体", L"外觀與字型", L"外観とフォント", L"외관 및 글꼴", L"Apariencia y fuente" },
    { L"Behavior & Filter", L"交互与过滤", L"互動與過濾", L"操作とフィルター", L"동작 및 필터", L"Acciones y filtros" },
    { L"Selection Info", L"选中属性栏", L"選取屬性列", L"選択プロパティ", L"선택 속성 표시줄", L"Info de selección" },
    { L"Icons & Tools", L"图标与维护", L"圖示與維護", L"アイコンと管理", L"아이콘 및 관리", L"Iconos y gestión" },
    // GroupBoxes
    { L"Bar Appearance", L"空间条外观", L"空間條外觀", L"バーの外観", L"막대 외관", L"Apariencia de barra" },
    { L"Font & Labels", L"字体与标签", L"字型與標籤", L"フォントとラベル", L"글꼴 및 라벨", L"Fuente y etiquetas" },
    { L"Docking, Theme & Mouse", L"停靠与鼠标交互", L"停靠與滑鼠互動", L"ドック・テーマ・マウス", L"도킹, 테마 및 마우스", L"Anclaje, tema y ratón" },
    { L"Folder & File Filter Rules", L"目录与文件过滤规则", L"目錄與檔案過濾規則", L"フォルダー・ファイル除外ルール", L"폴더 및 파일 필터 규칙", L"Reglas de filtrado" },
    { L"Selected Item Properties", L"单击选中属性栏配置", L"單擊選取屬性列設定", L"選択項目のプロパティ表示", L"선택 항목 속성 표시줄 설정", L"Propiedades de selección" },
    { L"App & Tray Status Icons (.ico/.png/.bmp)", L"程序与托盘状态图标 (.ico/.png/.bmp)", L"程式與系統匣狀態圖示 (.ico/.png/.bmp)", L"アプリ・トレイ状態アイコン (.ico/.png/.bmp)", L"앱 및 트레이 상태 아이콘 (.ico/.png/.bmp)", L"Iconos de app y bandeja (.ico/.png/.bmp)" },
    { L"Config & Diagnostics", L"配置迁移与诊断维护", L"設定移轉與診斷維護", L"設定管理と診断", L"설정 백업 및 진단", L"Configuración y diagnóstico" },
    // Appearance Controls
    { L"Style:", L"样式:", L"樣式:", L"スタイル:", L"스타일:", L"Estilo:" },
    { L"Flat", L"扁平", L"扁平", L"フラット", L"플랫", L"Plano" },
    { L"Gradient", L"渐变", L"漸層", L"グラデーション", L"그라데이션", L"Degradado" },
    { L"Pill", L"胶囊", L"膠囊", L"ピル", L"캡슐", L"Cápsula" },
    { L"Outline", L"线框", L"線框", L"アウトライン", L"윤곽선", L"Contorno" },
    { L"Palette:", L"配色:", L"配色:", L"配色:", L"색상표:", L"Paleta:" },
    { L"Vibrant", L"默认多彩", L"預設多彩", L"カラフル", L"기본 컬러", L"Multicolor" },
    { L"Morandi", L"莫兰迪", L"莫蘭迪", L"モランディ", L"모란디", L"Morandi" },
    { L"Business", L"商务蓝橙", L"商務藍橘", L"ビジネス", L"비즈니스", L"Negocios" },
    { L"Neon", L"科技霓虹", L"科技霓虹", L"ネオン", L"네온", L"Neón" },
    { L"Mono Grad", L"单色渐变", L"單色漸層", L"単色グラデ", L"단색 그라데", L"Monocromo" },
    { L"Bg:", L"背景:", L"背景:", L"背景:", L"배경:", L"Fondo:" },
    { L"Follow System", L"跟随系统", L"跟隨系統", L"システムに従う", L"시스템 설정", L"Sistema" },
    { L"Light", L"浅色", L"淺色", L"ライト", L"밝게", L"Claro" },
    { L"Dark", L"深色", L"深色", L"ダーク", L"어둡게", L"Oscuro" },
    { L"Custom", L"自定义", L"自訂", L"カスタム", L"사용자 지정", L"Personalizado" },
    { L"Bg Col", L"背景色", L"背景色", L"背景色", L"배경색", L"Fondo" },
    { L"Txt Col", L"文字色", L"文字色", L"文字色", L"글자색", L"Texto" },
    { L"Mono:", L"单色基色:", L"單色基色:", L"単色基調:", L"단색 기준:", L"Base:" },
    { L"Folder...", L"文件夹色...", L"資料夾色...", L"フォルダー...", L"폴더색...", L"Carpeta..." },
    { L"File...", L"文件色...", L"檔案色...", L"ファイル...", L"파일색...", L"Archivo..." },
    { L"Label:", L"分段文字:", L"分段文字:", L"表示形式:", L"항목 표시:", L"Etiqueta:" },
    { L"Name + %", L"名称+占比", L"名稱+佔比", L"名前 + %", L"이름 + %", L"Nombre + %" },
    { L"Name + Size", L"名称+大小", L"名稱+大小", L"名前 + サイズ", L"이름 + 크기", L"Nombre + Tam." },
    { L"Size + %", L"大小+占比", L"大小+佔比", L"サイズ + %", L"크기 + %", L"Tam. + %" },
    { L"Name Only", L"仅名称", L"僅名稱", L"名前のみ", L"이름만", L"Solo nombre" },
    { L"Height(28-64):", L"高度(28-64):", L"高度(28-64):", L"高さ(28-64):", L"높이(28-64):", L"Alto(28-64):" },
    { L"Alpha(140-255):", L"透明度(140-255):", L"透明度(140-255):", L"不透明度(140-255):", L"투명도(140-255):", L"Opac.(140-255):" },
    { L"Radius(0-12):", L"圆角(0-12):", L"圓角(0-12):", L"角丸(0-12):", L"모서리(0-12):", L"Radio(0-12):" },
    { L"Gap(0-8):", L"间距(0-8):", L"間距(0-8):", L"間隔(0-8):", L"간격(0-8):", L"Espacio(0-8):" },
    { L"Show outer border", L"显示外边框", L"顯示外框線", L"外枠を表示", L"외곽선 표시", L"Mostrar borde exterior" },
    { L"Idle Title:", L"空闲标题:", L"閒置標題:", L"待機表示:", L"대기 제목:", L"Título:" },
    // Font Controls
    { L"CJK Font:", L"中文字体:", L"中文字型:", L"日本語フォント:", L"한글 글꼴:", L"Fuente CJK:" },
    { L"Latin Font:", L"英文字体:", L"英文字型:", L"英字フォント:", L"영문 글꼴:", L"Fuente Latín:" },
    { L"Pick...", L"选择...", L"選擇...", L"選択...", L"선택...", L"Elegir..." },
    { L"Size(7-18):", L"字号(7-18):", L"字級(7-18):", L"サイズ(7-18):", L"크기(7-18):", L"Tam.(7-18):" },
    { L"Label W:", L"标签宽度:", L"標籤寬度:", L"ラベル幅:", L"라벨 너비:", L"Ancho:" },
    { L"Auto", L"自适应", L"自動調整", L"自動", L"자동", L"Auto" },
    { L"Fixed", L"固定宽度", L"固定寬度", L"固定幅", L"고정 너비", L"Fijo" },
    // Tab 1 Controls
    { L"Docking:", L"底部停靠:", L"底部停靠:", L"配置位置:", L"하단 도킹:", L"Anclaje:" },
    { L"Overlap Bottom", L"底部内嵌", L"底部內嵌", L"下部に重ねる", L"하단 겹침", L"Superponer abajo" },
    { L"Attach Below", L"底部外贴", L"底部外貼", L"下端に外付け", L"하단 외곽 부착", L"Adjuntar debajo" },
    { L"UI Theme:", L"界面主题:", L"介面主題:", L"UI テーマ:", L"UI 테마:", L"Tema UI:" },
    { L"Language:", L"界面语言:", L"介面語言:", L"表示言語:", L"표시 언어:", L"Idioma:" },
    { L"Left Click:", L"左键动作:", L"左鍵動作:", L"左クリック:", L"좌클릭:", L"Clic izq.:" },
    { L"Mid Click:", L"中键动作:", L"中鍵動作:", L"中クリック:", L"중클릭:", L"Clic med.:" },
    { L"Right Click:", L"右键动作:", L"右鍵動作:", L"右クリック:", L"우클릭:", L"Clic der.:" },
    { L"Open Folder / File", L"打开目录 / 文件", L"開啟目錄 / 檔案", L"フォルダー / ファイルを開く", L"폴더 / 파일 열기", L"Abrir carpeta / archivo" },
    { L"Folder Breakdown", L"目录占比视图", L"目錄佔比檢視", L"容量内訳ポップアップ", L"폴더 비율 팝업", L"Vista de desglose" },
    { L"Quick Menu", L"快捷菜单", L"快捷選單", L"クイックメニュー", L"빠른 메뉴", L"Menú rápido" },
    { L"System Context Menu", L"系统右键菜单", L"系統右鍵選單", L"システム右クリックメニュー", L"시스템 우클릭 메뉴", L"Menú del sistema" },
    { L"Copy Path", L"复制路径", L"複製路徑", L"パスをコピー", L"경로 복사", L"Copiar ruta" },
    { L"Reveal in Explorer", L"定位所在位置", L"定位所在位置", L"エクスプローラーで表示", L"위치 열기", L"Mostrar en Explorador" },
    { L"Do Nothing", L"无操作", L"無動作", L"何もしない", L"동작 없음", L"Sin acción" },
    { L"Start automatically with Windows", L"开机自启", L"開機自動啟動", L"Windows 起動時に自動実行", L"Windows 시작 시 자동 실행", L"Iniciar con Windows" },
    { L"Ignore hidden folders & files", L"忽略隐藏目录与隐藏文件", L"忽略隱藏目錄與隱藏檔案", L"隠しフォルダー・ファイルを除外", L"숨김 폴더 및 파일 무시", L"Ignorar carpetas y archivos ocultos" },
    { L"Ignore system protected items", L"忽略系统保护目录与文件", L"忽略系統保護目錄與檔案", L"システム保護項目を除外", L"시스템 보호 항목 무시", L"Ignorar elementos del sistema" },
    { L"Presets:", L"常用预设:", L"常用預設:", L"プリセット:", L"프리셋:", L"Preajustes:" },
    { L"Add", L"添加预设", L"新增預設", L"追加", L"추가", L"Añadir" },
    { L"System Dirs (Windows / ProgramData / Recycle Bin)", L"系统目录 (Windows / ProgramData / 回收站)", L"系統目錄 (Windows / ProgramData / 資源回收筒)", L"システム (Windows / ProgramData / ごみ箱)", L"시스템 폴더 (Windows / ProgramData / 휴지통)", L"Sistema (Windows / ProgramData / Papelera)" },
    { L"Dev Dependencies (node_modules / .git / build / dist)", L"开发依赖 (node_modules / .git / build / dist)", L"開發相依 (node_modules / .git / build / dist)", L"開発依存 (node_modules / .git / build / dist)", L"개발 종속성 (node_modules / .git / build / dist)", L"Desarrollo (node_modules / .git / build / dist)" },
    { L"Temp & Cache (Temp / Cache / Code Cache)", L"临时与缓存 (Temp / Cache / Code Cache)", L"暫存與快取 (Temp / Cache / Code Cache)", L"一時・キャッシュ (Temp / Cache / Code Cache)", L"임시 및 캐시 (Temp / Cache / Code Cache)", L"Temp y caché (Temp / Cache / Code Cache)" },
    { L"Program Files (Program Files / x86)", L"软件安装目录 (Program Files)", L"軟體安裝目錄 (Program Files)", L"プログラム (Program Files)", L"프로그램 설치 폴더 (Program Files)", L"Archivos de programa (Program Files)" },
    { L"Hidden Configs (.vscode / .idea / .cache)", L"隐藏配置目录 (.vscode / .idea / .cache)", L"隱藏設定目錄 (.vscode / .idea / .cache)", L"隠し設定 (.vscode / .idea / .cache)", L"숨김 설정 폴더 (.vscode / .idea / .cache)", L"Configs ocultas (.vscode / .idea / .cache)" },
    { L"Custom ignored paths or folder names (semicolon ; separated):", L"自定义忽略路径或目录名（分号 ; 分隔，命中时自动隐藏空间条）:", L"自訂忽略路徑或目錄名（分號 ; 分隔，命中時自動隱藏空間條）:", L"カスタム除外パス・フォルダー名（セミコロン ; 区切り）:", L"사용자 지정 무시 경로/폴더명 (세미콜론 ; 으로 구분):", L"Rutas o carpetas ignoradas (separadas por punto y coma ;):" },
    { L"Add Current Folder", L"添加当前浏览目录", L"新增目前瀏覽目錄", L"現在のフォルダーを追加", L"현재 폴더 추가", L"Añadir carpeta actual" },
    { L"Clear", L"清空规则", L"清空規則", L"クリア", L"초기화", L"Limpiar" },
    { L"Tip: Press Alt+Shift+S anytime to toggle the space bar.", L"提示: 全局快捷键 Alt+Shift+S 可随时一键隐藏或显示空间条。", L"提示: 全域快速鍵 Alt+Shift+S 可隨時一鍵隱藏或顯示空間條。", L"ヒント: Alt+Shift+S でいつでもバーの表示/非表示を切替できます。", L"팁: Alt+Shift+S 단축키로 언제든 크기 막대를 숨기거나 표시할 수 있습니다.", L"Consejo: Pulsa Alt+Shift+S para ocultar o mostrar la barra." },
    // Tab 2 Controls
    { L"Show properties on file click", L"选中文件时显示属性", L"選取檔案時顯示屬性", L"ファイル選択時にプロパティ表示", L"파일 선택 시 속성 표시", L"Mostrar propiedades al seleccionar archivo" },
    { L"Show properties on folder click", L"选中文件夹时显示属性", L"選取資料夾時顯示屬性", L"フォルダー選択時にプロパティ表示", L"폴더 선택 시 속성 표시", L"Mostrar propiedades al seleccionar carpeta" },
    { L"Check items to show, drag rows to reorder:", L"勾选显示项，拖拽条目调整顺序:", L"勾選顯示項，拖曳項目調整順序:", L"表示項目をチェックし、ドラッグで並び替え:", L"표시할 항목을 선택하고 드래그하여 순서를 변경하세요:", L"Marca los campos a mostrar y arrastra para reordenar:" },
    // Tab 3 Controls
    { L"Window:", L"窗口图标:", L"視窗圖示:", L"ウィンドウ:", L"창 아이콘:", L"Ventana:" },
    { L"Active:", L"活跃状态:", L"作用中:", L"アクティブ:", L"활성 상태:", L"Activo:" },
    { L"Indexing:", L"索引状态:", L"索引狀態:", L"索引中:", L"인덱싱:", L"Indexando:" },
    { L"Idle:", L"待机状态:", L"待機狀態:", L"待機中:", L"대기 상태:", L"Inactivo:" },
    { L"Prop Mode:", L"属性模式:", L"屬性模式:", L"プロパティ:", L"속성 모드:", L"Propiedades:" },
    { L"Error:", L"异常状态:", L"異常狀態:", L"異常状態:", L"오류 상태:", L"Error:" },
    { L"Browse...", L"浏览...", L"瀏覽...", L"参照...", L"찾아보기...", L"Examinar..." },
    { L"Import INI", L"导入配置", L"匯入設定", L"設定インポート", L"설정 가져오기", L"Importar INI" },
    { L"Export INI", L"导出配置", L"匯出設定", L"設定エクスポート", L"설정 내보내기", L"Exportar INI" },
    { L"Reset Default", L"恢复默认", L"恢復預設", L"既定に戻す", L"기본값 복원", L"Restablecer" },
    { L"Export Logs", L"导出诊断日志", L"匯出診斷記錄", L"診断ログ出力", L"진단 로그", L"Exportar logs" },
    // Footer
    { L"Changes preview live immediately", L"所有修改即时预览生效", L"所有修改即時預覽生效", L"変更は即座にライブプレビューされます", L"모든 변경 사항이 즉시 미리보기됩니다", L"Los cambios se previsualizan al instante" },
    { L"Save & Close", L"保存并关闭", L"儲存並關閉", L"保存して閉じる", L"저장 및 닫기", L"Guardar y cerrar" },
    { L"Cancel", L"取消", L"取消", L"キャンセル", L"취소", L"Cancelar" },
    // Engine Category Translations
    { L"Videos", L"视频", L"影片", L"動画", L"동영상", L"Vídeos" },
    { L"Images", L"图片", L"圖片", L"画像", L"이미지", L"Imágenes" },
    { L"Audio", L"音频", L"音訊", L"音声", L"오디오", L"Audio" },
    { L"Archives & ISOs", L"压缩与镜像", L"壓縮與映像", L"アーカイブ", L"압축 및 이미지", L"Archivos e ISO" },
    { L"Apps & System", L"程序与系统", L"程式與系統", L"アプリ・システム", L"프로그램 및 시스템", L"Apps y sistema" },
    { L"Documents", L"文档", L"文件", L"ドキュメント", L"문서", L"Documentos" },
    { L"Code & Config", L"代码与配置", L"程式碼與設定", L"コード・設定", L"코드 및 설정", L"Código y config" },
    { L"Others", L"其他", L"其他", L"その他", L"기타", L"Otros" },
    { L"(No extension)", L"(无扩展名)", L"(無副檔名)", L"(拡張子なし)", L"(확장자 없음)", L"(Sin extensión)" },
    { L"Hover guide bubbles", L"悬停功能引导泡泡", L"懸停功能引導泡泡", L"ホバーガイドバブル", L"호버 가이드 버블", L"Burbujas de guía al pasar" },
    { L"Folder Summary & Quick Actions", L"目录总览与快捷入口", L"目錄總覽與快捷入口", L"フォルダ概要とクイック操作", L"폴더 요약 및 빠른 작업", L"Resumen y acciones rápidas" },
    { L"Left-click to open the 4-view breakdown popup. Right-click to refresh drive index or ignore this folder.", L"左键点击打开四视图空间占比弹窗；右键点击可一键刷新当前盘索引或忽略此目录。", L"左鍵點擊開啟四視圖空間占比彈窗；右鍵點擊可一鍵重新整理索引或忽略此目錄。", L"左クリックで4ビュー内訳ポップアップを表示。右クリックでインデックス更新やフォルダ除外。", L"왼쪽 클릭으로 4-뷰 분석 팝업을 엽니다. 오른쪽 클릭으로 드라이브 새로고침 또는 폴더 무시.", L"Clic izquierdo para abrir el desglose de 4 vistas. Clic derecho para actualizar o ignorar carpeta." },
    { L"Disk Space Segment", L"磁盘空间占比分段", L"磁碟空間占比分段", L"ディスク容量セグメント", L"디스크 공간 비율 세그먼트", L"Segmento de espacio en disco" },
    { L"Width reflects each item's share. Customize Left/Middle/Right click actions in Settings.", L"色块宽度代表空间占比，可在设置中自定义左键、中键、右键的点击功能。", L"色塊寬度代表空間占比，可在設定中自訂左鍵、中鍵、右鍵的點擊功能。", L"幅は占有率を示します。設定で左・中・右クリックの動作をカスタマイズできます。", L"너비는 공간 비중을 나타냅니다. 설정에서 좌/중/우 클릭 동작을 변경할 수 있습니다.", L"El ancho muestra su proporción. Personaliza clic izquierdo, central y derecho en Configuración." },
    { L"Selected Item Property Bar", L"选中项属性详情栏", L"選中項屬性詳情欄", L"選択項目のプロパティバー", L"선택 항목 속성 표시줄", L"Barra de propiedades" },
    { L"Shows metadata for the currently selected file or folder. Reorder or toggle fields in Settings.", L"单选文件或文件夹时即时展示体积、类型与时间等详情，可在设置中拖拽排序字段。", L"單選檔案或資料夾時即時展示大小、類型與時間等詳情，可在設定中拖曳排序欄位。", L"選択中のファイル・フォルダの詳細を表示。設定で表示項目の切替や並び替えが可能。", L"선택한 파일/폴더의 크기, 유형, 날짜 등을 표시합니다. 설정에서 항목을 편집할 수 있습니다.", L"Muestra detalles del elemento seleccionado. Personaliza y ordena los campos en Configuración." },
    { L"Breadcrumb Navigation", L"面包屑路径导航", L"麵包屑路徑導航", L"パンくずリストナビゲーション", L"경로 이동(브레드크럼)", L"Navegación de ruta" },
    { L"Click any parent folder segment to jump up immediately, or press Backspace.", L"点击任意上级目录名称即可快速跳转，也可按 Backspace 键返回上一级。", L"點擊任意上級目錄名稱即可快速跳轉，也可按 Backspace 鍵返回上一級。", L"親フォルダ名をクリックして即座に移動、または Backspace キーで上の階層へ戻ります。", L"상위 폴더 이름을 클릭해 바로 이동하거나 Backspace 키를 누르세요.", L"Haz clic en cualquier carpeta superior para subir al instante, o pulsa Retroceso." },
    { L"Four-View Analysis Tabs", L"四视图分析切换", L"四視圖分析切換", L"4ビュー分析タブ", L"4가지 분석 보기 탭", L"Pestañas de 4 vistas" },
    { L"Switch between Subitems, Recursive Top Files, File Categories, and Extensions (shortcuts 1-4, F5 refresh).", L"支持在子项排行、递归大文件、文件大类、扩展名间切换（快捷键 1-4，F5 刷新，Esc 关闭）。", L"支援在子項排行、遞迴大檔、檔案大類、副檔名間切換（快捷鍵 1-4，F5 重新整理）。", L"子項目・再帰大ファイル・カテゴリ・拡張子を切替（キー 1-4、F5 更新、Esc 閉じる）。", L"하위 항목, 재귀 대용량 파일, 파일 유형, 확장자별 보기를 전환합니다 (단축키 1-4, F5 새로고침).", L"Cambia entre Subelementos, Archivos grandes, Categorías y Extensiones (teclas 1-4, F5 actualizar)." },
    { L"Appearance & Style", L"外观样式与配色", L"外觀樣式與配色", L"外観スタイルと配色", L"외관 스타일 및 색상", L"Apariencia y estilo" },
    { L"Customize bar style, color palette, height, opacity, corner radius, and segment labels with live preview.", L"自由调整空间条样式、配色方案、高度、透明度、圆角及分段文字，所有改动即时预览。", L"自由調整空間條樣式、配色方案、高度、透明度、圓角及分段文字，所有改動即時預覽。", L"バーのスタイル、配色、高さ、透明度、角丸、ラベル表示をリアルタイムプレビューで調整。", L"바 스타일, 색상 테마, 높이, 투명도, 둥근 모서리 및 라벨을 실시간 미리보기로 조정합니다.", L"Personaliza estilo, paleta, altura, opacidad, radio y etiquetas con vista previa en vivo." },
    { L"Fonts & Label Width", L"字体与标签宽度", L"字體與標籤寬度", L"フォントとラベル幅", L"글꼴 및 라벨 너비", L"Fuentes y ancho de etiqueta" },
    { L"Pick pinned or any installed system font for CJK/English text and customize the idle title.", L"支持精选常见中英文字体及系统全部已安装字体，并可自定义空闲时的显示标题。", L"支援精選常見中英文字體及系統全部已安裝字體，並可自訂閒置時的顯示標題。", L"定番フォントやシステム上の全フォントを選択可能。待機時のタイトルも変更できます。", L"기본 추천 글꼴 및 시스템에 설치된 모든 글꼴을 선택하고 대기 제목을 설정합니다.", L"Elige fuentes destacadas o del sistema y personaliza el título en espera." },
    { L"Docking, Theme, Language & Guide", L"停靠、主题、语言与引导", L"停靠、主題、語言與引導", L"配置・テーマ・言語・ガイド", L"도킹, 테마, 언어 및 가이드", L"Anclaje, tema, idioma y guía" },
    { L"Switch UI language live without restarting, toggle Light/Dark theme, autostart, or hover guide bubbles.", L"免重启实时切换 6 国语言、深浅色界面主题、开机自启以及悬停引导泡泡开关。", L"免重啟即時切換 6 國語言、深淺色介面主題、開機自啟及懸停引導泡泡開關。", L"再起動なしで6言語を即時切替。ライト/ダークテーマ、自動起動、ガイドバブルを設定。", L"재시작 없이 6개 언어 즉시 전환, 다크/라이트 테마, 자동 시작 및 호버 가이드를 설정합니다.", L"Cambia entre 6 idiomas sin reiniciar, tema claro/oscuro, inicio automático o guías flotantes." },
    { L"Custom Mouse Actions", L"自定义鼠标交互", L"自訂滑鼠互動", L"マウス操作のカスタマイズ", L"마우스 클릭 동작 설정", L"Acciones de ratón" },
    { L"Bind Left, Middle, and Right clicks on bar segments independently to open, inspect, copy, or show menus.", L"为左键、中键、右键分别指定打开目录、弹窗占比、快捷菜单、系统右键或复制路径。", L"為左鍵、中鍵、右鍵分別指定開啟目錄、彈窗占比、快捷選單、系統右鍵或複製路徑。", L"セグメント上の左・中・右クリックにフォルダを開く・内訳表示・メニュー等を個別割当。", L"세그먼트의 좌/중/우 클릭에 폴더 열기, 분석 팝업, 메뉴 표시, 경로 복사 등을 지정합니다.", L"Asigna acciones independientes al clic izquierdo, central y derecho sobre los segmentos." },
    { L"Directory Ignore Rules", L"目录忽略与过滤规则", L"目錄忽略與過濾規則", L"フォルダ除外・フィルタ設定", L"폴더 무시 및 필터 규칙", L"Reglas de exclusión" },
    { L"Hide the bar in excluded folders, filter hidden/system items, or add rules quickly from presets.", L"可快速添加开发/缓存等预设规则，或忽略隐藏与系统项目，命中规则的目录自动隐藏空间条。", L"可快速新增開發/快取等預設規則，或忽略隱藏與系統項目，命中規則的目錄自動隱藏空間條。", L"プリセットから除外ルールをワンクリック追加。隠し項目・システム項目の除外も可能。", L"프리셋으로 무시 규칙을 빠르게 추가하거나 숨김/시스템 항목을 제외할 수 있습니다.", L"Agrega reglas desde preajustes o filtra elementos ocultos y del sistema." },
    { L"Property Bar Fields", L"选中属性栏字段排序", L"選中屬性欄欄位排序", L"プロパティバー項目の並び替え", L"속성 표시줄 필드 순서", L"Campos de propiedades" },
    { L"Check fields to display on single-click and drag items up or down to change their order.", L"勾选单击文件/文件夹时要展示的属性，并直接上下拖拽调整展示顺序。", L"勾選單擊檔案/資料夾時要展示的屬性，並直接上下拖曳調整展示順序。", L"単一選択時に表示する項目をチェックし、上下ドラッグで表示順を変更できます。", L"단일 클릭 시 표시할 속성을 체크하고 드래그하여 표시 순서를 바꿀 수 있습니다.", L"Marca los campos a mostrar al seleccionar y arrástralos para reordenarlos." },
    { L"Scarecrow Preset & Custom Icons", L"稻草人预设与自定义图标", L"稻草人預設與自訂圖示", L"かかし既定・カスタムアイコン", L"허수아비 기본 및 사용자 아이콘", L"Icono espantapájaros y propios" },
    { L"Uses the built-in Scarecrow icon for app and tray states by default. Pick .ico/.png/.bmp to override.", L"默认使用内置稻草人图标及状态角标；留空即用默认稻草人，也可选择本地图片替换。", L"預設使用內建稻草人圖示及狀態角標；留空即用預設稻草人，也可選擇本機圖片替換。", L"既定では内蔵のかかしアイコンを使用。ローカルの .ico/.png/.bmp で上書き可能です。", L"기본값으로 내장 허수아비 아이콘을 사용합니다. 원하는 .ico/.png/.bmp 파일로 변경할 수 있습니다.", L"Usa el icono de espantapájaros por defecto. Elige .ico/.png/.bmp para personalizarlo." },
    { L"Config Backup & Diagnostics", L"配置迁移与诊断日志", L"設定備份與診斷日誌", L"設定のバックアップと診断", L"설정 백업 및 진단 로그", L"Respaldo y diagnóstico" },
    { L"Import or export .ini presets, restore factory defaults, or open diagnostic logs for troubleshooting.", L"支持一键导入导出 .ini 配置文件、恢复出厂默认，或打开诊断日志目录排查异常。", L"支援一鍵匯入匯出 .ini 設定檔、恢復出廠預設，或開啟診斷日誌目錄排查異常。", L".ini 設定のインポート/エクスポート、初期化、トラブルシューティング用ログを開きます。", L".ini 설정 가져오기/내보내기, 기본값 복원 및 문제 해결용 진단 로그 폴더를 엽니다.", L"Importa/exporta ajustes .ini, restablece valores por defecto o abre registros de diagnóstico." },
    // Guide bubble style & size
    { L"Bubble Style:", L"泡泡风格:", L"泡泡風格:", L"バブルスタイル:", L"버블 스타일:", L"Estilo burbuja:" },
    { L"Frosted Glass", L"磨砂半透明", L"磨砂半透明", L"フロストガラス", L"반투명 유리", L"Vidrio esmerilado" },
    { L"Solid Card", L"实色卡片", L"實色卡片", L"ソリッドカード", L"솔리드 카드", L"Tarjeta sólida" },
    { L"Vibrant Accent", L"炫彩高亮", L"炫彩高亮", L"ビビッドアクセント", L"비비드 강조", L"Acento vibrante" },
    { L"Minimal Pill", L"极简胶囊", L"極簡膠囊", L"ミニマルピル", L"미니멀 필", L"Cápsula minimal" },
    { L"Bubble Size:", L"泡泡尺寸:", L"泡泡尺寸:", L"バブルサイズ:", L"버블 크기:", L"Tamaño burbuja:" },
    { L"Compact", L"紧凑小号", L"緊湊小號", L"コンパクト", L"작게", L"Compacto" },
    { L"Standard", L"标准中号", L"標準中號", L"標準", L"표준", L"Estándar" },
    { L"Large", L"宽大清晰", L"寬大清晰", L"大きめ", L"크게", L"Grande" },
    // External/Server drive refresh & AutoStart
    { L"Ext/Server:", L"外部/网络盘:", L"外部/網路碟:", L"外部/サーバー:", L"외부/서버:", L"Ext./Servidor:" },
    { L"Auto Refresh", L"自动刷新", L"自動重新整理", L"自動更新", L"자동 새로고침", L"Auto actualizar" },
    { L"Delayed Refresh", L"延迟刷新", L"延遲重新整理", L"遅延更新", L"지연 새로고침", L"Con retraso" },
    { L"Manual Click", L"手动点击刷新", L"手動點擊重新整理", L"手動クリック更新", L"수동 클릭", L"Clic manual" },
    { L"Disabled (Skip)", L"禁用外部扫描", L"停用外部掃描", L"無効 (スキップ)", L"사용 안 함", L"Desactivado" },
    { L"Delay(s):", L"延迟(秒):", L"延遲(秒):", L"遅延(秒):", L"지연(초):", L"Retraso(s):" },
    { L"External/Server drive · Click to scan", L"外部/网络盘 · 点击手动扫描索引", L"外部/網路碟 · 點擊手動掃描索引", L"外部/サーバー · クリックしてスキャン", L"외부/서버 드라이브 · 클릭하여 스캔", L"Unidad ext./servidor · Clic para escanear" },
    { L"External/Server drive · Auto-scan in ", L"外部/网络盘 · 延迟自动扫描倒计时 ", L"外部/網路碟 · 延遲自動掃描倒數 ", L"外部/サーバー · 自動スキャンまで ", L"외부/서버 · 자동 스캔 대기 ", L"Unidad ext./servidor · Escaneo en " },
    { L"s (Click now)", L" 秒（点击立即扫描）", L" 秒（點擊立即掃描）", L"秒（クリックで即時）", L"초 (클릭 시 즉시)", L"s (Clic ahora)" },
    { L"External/Server scan disabled", L"已禁用外部/网络盘自动扫描", L"已停用外部/網路碟自動掃描", L"外部/サーバーのスキャン無効", L"외부/서버 스캔 비활성화됨", L"Escaneo ext./servidor desactivado" },
    { L"Failed to register Windows Task Scheduler auto-start. Please run as Administrator.", L"注册 Windows 计划任务开机自启失败，请确认以管理员身份运行。", L"註冊 Windows 工作排程開機自啟失敗，請確認以系統管理員身分執行。", L"Windows タスクスケジューラへの自動起動登録に失敗しました。管理者権限で実行してください。", L"Windows 작업 스케줄러 자동 실행 등록에 실패했습니다. 관리자 권한으로 실행해 주세요.", L"Error al registrar el inicio automático en el Programador de tareas. Ejecute como administrador." },
    { L"Quick Menu:", L"快捷菜单大小:", L"快捷選單大小:", L"クイックメニュー:", L"빠른 메뉴 크기:", L"Menú rápido:" },
    { L"Extra Large", L"超大清晰", L"超大清晰", L"特大", L"매우 크게", L"Muy grande" },
    { L"Ratio View:", L"占比视图:", L"佔比檢視:", L"割合ビュー:", L"비율 보기:", L"Vista ratio:" },
    { L"Bubble Time:", L"泡泡时长:", L"泡泡時長:", L"バブル時間:", L"버블 시간:", L"Duración:" },
    { L"s (0=hover)", L"秒 (0=悬停常驻)", L"秒 (0=懸停常駐)", L"秒 (0=ホバー中)", L"초 (0=호버 유지)", L"s (0=al pasar)" },
    { L"Server Scan:", L"服务器扫描:", L"伺服器掃描:", L"サーバー走査:", L"서버 스캔:", L"Escaneo srv:" },
    { L"Ultra-Light (Safe)", L"极轻护服 (推荐)", L"極輕護服 (推薦)", L"超軽量 (安全)", L"초경량 (안전)", L"Ultraligero (Seguro)" },
    { L"Balanced", L"均衡估算", L"均衡估算", L"バランス", L"균형", L"Equilibrado" },
    { L"Deep (Thorough)", L"深度精确", L"深度精確", L"詳細スキャン", L"정밀 스캔", L"Profundo" },
    { L"Custom", L"自定义", L"自訂", L"カスタム", L"사용자 지정", L"Personalizado" },
    { L"Depth", L"层", L"層", L"階層", L"깊이", L"Niv" },
    { L"s", L"秒", L"秒", L"秒", L"초", L"s" },
    { L"m cache", L"分缓", L"分快取", L"分保持", L"분캐시", L"m cach" },
};
static_assert(std::size(kUiTable) == static_cast<size_t>(UiStr::Count), "UiStr / kUiTable mismatch");

inline const wchar_t* Tr(UiStr id, int lang) {
    int l = std::clamp(lang, 0, kUiLangCount - 1);
    return kUiTable[static_cast<int>(id)][l];
}

inline const wchar_t* TrCur(UiStr id) {
    return Tr(id, g_uiLang.load(std::memory_order_relaxed));
}

inline std::wstring TranslateEngineCategory(const std::wstring& raw, int lang) {
    if (raw == L"视频") return Tr(UiStr::CatVideo, lang);
    if (raw == L"图片") return Tr(UiStr::CatImage, lang);
    if (raw == L"音频") return Tr(UiStr::CatAudio, lang);
    if (raw == L"压缩与镜像") return Tr(UiStr::CatArchive, lang);
    if (raw == L"程序与系统") return Tr(UiStr::CatSystem, lang);
    if (raw == L"文档") return Tr(UiStr::CatDoc, lang);
    if (raw == L"代码与配置") return Tr(UiStr::CatCode, lang);
    if (raw == L"其他") return Tr(UiStr::CatOther, lang);
    if (raw == L"(无扩展名)") return Tr(UiStr::CatNoExt, lang);
    return raw;
}

constexpr int kPropCount = 6;
enum PropFieldId : int {
    PROP_SIZE     = 0,
    PROP_TYPE     = 1,
    PROP_MODIFIED = 2,
    PROP_CREATED  = 3,
    PROP_ATTRS    = 4,
    PROP_PATH     = 5
};

const wchar_t* GetPropFieldDisplayName(int propId, int lang = -1) {
    if (lang < 0) lang = g_uiLang.load(std::memory_order_relaxed);
    switch (propId) {
        case PROP_SIZE:     return Tr(UiStr::PropSize, lang);
        case PROP_TYPE:     return Tr(UiStr::PropType, lang);
        case PROP_MODIFIED: return Tr(UiStr::PropModified, lang);
        case PROP_CREATED:  return Tr(UiStr::PropCreated, lang);
        case PROP_ATTRS:    return Tr(UiStr::PropAttrs, lang);
        case PROP_PATH:     return Tr(UiStr::PropPath, lang);
        default:            return Tr(UiStr::PropUnknown, lang);
    }
}

enum class AppVisualState : int {
    Active   = 0,
    Scanning = 1,
    Idle     = 2,
    FileProp = 3,
    Error    = 4
};

// 零磁盘写入的共享内存崩溃面包屑结构 (4 KB)
constexpr size_t kShmEventRingCap = 40;
struct SharedCrashBreadcrumb {
    uint32_t version;
    uint32_t ringWriteCount;
    uint64_t uptimeSec;
    uint64_t dirTotalSize;
    uint64_t lastUiHeartbeatMs;
    uint64_t uiPhaseStartMs;
    uint64_t bgLastTickMs;
    uint64_t watchdogLastTickMs;
    uint64_t workingSetBytes;
    uint64_t privateBytes;
    DWORD    uiThreadId;
    DWORD    bgThreadId;
    DWORD    lastWin32Err;
    DWORD    gdiObjCount;
    DWORD    userObjCount;
    UINT     uiLastMsg;
    int32_t  queryState;
    int32_t  visualState;
    int32_t  barEnabled;
    int32_t  barVisible;
    int32_t  settingsOpen;
    int32_t  hasRecentError;
    int32_t  uiModalDepth;
    int32_t  systemSuspended;
    int32_t  uiLang;
    uintptr_t targetExplorerHwnd;
    uintptr_t targetTabHwnd;
    uintptr_t lastBarAnchorHwnd;
    wchar_t  lastTime[32];
    wchar_t  currentPath[300];
    wchar_t  selectedPath[300];
    wchar_t  lastEvent[200];
    wchar_t  uiActivePhase[64];
    wchar_t  bgActivePhase[64];
    wchar_t  volumeSummary[256];
    wchar_t  lastStallUiRip[160];
    wchar_t  eventRing[kShmEventRingCap][192];
};

// ----------------------------------------------------------------------------
// 个性化配置结构 + INI 持久化
// ----------------------------------------------------------------------------
struct UserSettings {
    int          uiLanguage             = 0;    // 0=English(默认), 1=简体中文, 2=繁體中文, 3=日本語, 4=한국어, 5=Español
    std::wstring customIdleTitle;
    std::wstring ignoredPaths;

    std::wstring fontNameCN             = L"Microsoft YaHei UI";
    std::wstring fontNameEN             = L"Segoe UI";
    int          fontSize               = 9;

    int          barStyle               = 1;    // 0=扁平现代, 1=立体渐变(默认更具层次感), 2=胶囊分段, 3=极简线框
    int          barBgMode              = 0;    // 0=跟随系统深浅, 1=浅色, 2=深色, 3=自定义颜色
    COLORREF     customBgColor          = RGB(32, 34, 40);
    COLORREF     customTextColor        = RGB(240, 242, 245);
    int          colorTheme             = 4;    // 0=默认多彩, 1=柔和莫兰迪, 2=商务蓝橙, 3=科技霓虹, 4=目录/文件单色渐变
    COLORREF     folderMonoColor        = RGB(30, 136, 229);
    COLORREF     fileMonoColor          = RGB(235, 128, 36);
    int          barHeight              = 36;
    int          barOpacity             = 255;
    int          cornerRadius           = 5;
    int          segmentGap             = 3;
    bool         showBorder             = true;

    int          labelWidthMode         = 0;
    int          labelMaxWidth          = 420;

    int          bottomDockMode         = 0;    // 0=窗口底部内嵌, 1=窗口底部外贴
    int          leftClickMode          = 0;    // 统一动作 0=打开, 1=占比视图, 2=快捷菜单, 3=系统菜单, 4=复制路径, 5=定位, 6=无操作
    int          middleClickMode        = 1;
    int          rightClickMode         = 2;
    bool         ignoreHiddenItems      = false;
    bool         ignoreSystemItems      = false;
    int          segLabelMode           = 0;    // 0=名称+占比, 1=名称+大小, 2=名称+大小+占比, 3=仅名称
    bool         autoStart              = false;
    bool         showGuideBubbles       = true;
    int          guideBubbleStyle       = 0;    // 0=磨砂半透明, 1=实色卡片, 2=炫彩高亮, 3=极简胶囊
    int          guideBubbleSize        = 1;    // 0=紧凑小号, 1=标准中号, 2=宽大清晰
    int          guideBubbleScale       = 100;  // 50..200 (%) 自定义悬停功能引导泡泡大小
    int          guideBubbleDurationSec = 6;    // 0..60 (秒) 引导泡泡自动隐藏时长（0=悬停常驻）
    int          quickMenuScale         = 100;  // 70..200 (%) 自定义右键快捷菜单大小
    int          subdirPopupScale       = 100;  // 70..200 (%) 自定义目录占比视图弹窗大小
    int          netScanProfile         = 0;    // 0=极轻护服(默认), 1=均衡, 2=深度精确, 3=自定义
    int          netScanMaxDepth        = 2;    // 1..32 层，限制服务器盘最大递归深度
    int          netScanMaxSec          = 5;    // 2..60 秒，限制单次服务器扫描最大耗时
    int          netScanCacheMin        = 10;   // 0..120 分钟，同一服务器目录缓存复用时长
    int          externalRefreshMode    = 1;    // 0=自动刷新, 1=延迟刷新, 2=手动点击刷新, 3=禁用外部扫描
    int          externalRefreshDelaySec= 3;    // 延迟刷新等待秒数 (1..60)

    int          settingsTheme          = 0;    // 0=跟随系统, 1=浅色简约, 2=深色护眼
    int          settingsWinW           = 660;
    int          settingsWinH           = 590;

    bool         showSelectedFileInfo   = true;
    bool         showSelectedFolderInfo = false;
    std::array<bool, kPropCount> propEnabled = { true, true, true, false, true, false };
    std::array<int, kPropCount>  propOrder   = { PROP_SIZE, PROP_TYPE, PROP_MODIFIED, PROP_ATTRS, PROP_CREATED, PROP_PATH };

    std::wstring iconPathAppWindow;
    std::wstring iconPathActive;
    std::wstring iconPathScanning;
    std::wstring iconPathIdle;
    std::wstring iconPathFileProp;
    std::wstring iconPathError;
};

// ----------------------------------------------------------------------------
// 路径与可靠 UTF-8 原生文件写入
// ----------------------------------------------------------------------------
std::wstring GetExePath() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

std::wstring GetExeDirectory() {
    std::wstring p = GetExePath();
    size_t pos = p.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : p.substr(0, pos);
}

std::wstring GetIniPath() {
    return GetExeDirectory() + L"\\FolderSizeBar.ini";
}

bool WriteUtf8FileRaw(const std::wstring& filePath, const std::wstring& content) {
    HANDLE hFile = CreateFileW(
        filePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
    DWORD written = 0;
    WriteFile(hFile, bom, 3, &written, nullptr);

    if (!content.empty()) {
        int needed = WideCharToMultiByte(CP_UTF8, 0, content.c_str(), static_cast<int>(content.size()), nullptr, 0, nullptr, nullptr);
        if (needed > 0) {
            std::string utf8(static_cast<size_t>(needed), '\0');
            WideCharToMultiByte(CP_UTF8, 0, content.c_str(), static_cast<int>(content.size()), utf8.data(), needed, nullptr, nullptr);
            WriteFile(hFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
        }
    }
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    return true;
}

std::wstring GetLogsDir() {
    std::wstring primary = GetExeDirectory() + L"\\logs";
    CreateDirectoryW(primary.c_str(), nullptr);
    std::wstring probe = primary + L"\\.write_probe";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return primary;
    }

    wchar_t localApp[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, ARRAYSIZE(localApp)) > 0) {
        std::wstring base = std::wstring(localApp) + L"\\FolderSizeBar";
        CreateDirectoryW(base.c_str(), nullptr);
        std::wstring fallback = base + L"\\logs";
        CreateDirectoryW(fallback.c_str(), nullptr);
        return fallback;
    }
    return primary;
}

bool RunHiddenProcess(const std::wstring& cmdLine, DWORD* outExitCode = nullptr) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmdLine;
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 5000);
    if (outExitCode) GetExitCodeProcess(pi.hProcess, outExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

std::wstring EscapeXmlAttr(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
            case L'&':  out += L"&amp;";  break;
            case L'<':  out += L"&lt;";   break;
            case L'>':  out += L"&gt;";   break;
            case L'"':  out += L"&quot;"; break;
            case L'\'': out += L"&apos;"; break;
            default:    out.push_back(c); break;
        }
    }
    return out;
}

bool QueryAutoStartTaskEnabled() {
    DWORD code = 1;
    return RunHiddenProcess(L"schtasks.exe /Query /TN \"FolderSizeBar_AutoStart\"", &code) && code == 0;
}

bool ApplyAutoStartTask(bool enable) {
    DWORD code = 1;
    if (enable) {
        std::wstring exe = GetExePath();
        std::wstring dir = GetExeDirectory();

        // 通过标准 UTF-16LE XML 注册计划任务：允许电池模式启动、不因拔电停止、取消 72h 超时强杀、登录后延迟 3 秒避开桌面初始化竞态
        std::wstring xml =
            L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
            L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
            L"  <RegistrationInfo><Description>FolderSizeBar AutoStart</Description></RegistrationInfo>\r\n"
            L"  <Triggers>\r\n"
            L"    <LogonTrigger>\r\n"
            L"      <Enabled>true</Enabled>\r\n"
            L"      <Delay>PT3S</Delay>\r\n"
            L"    </LogonTrigger>\r\n"
            L"  </Triggers>\r\n"
            L"  <Principals>\r\n"
            L"    <Principal id=\"Author\">\r\n"
            L"      <LogonType>InteractiveToken</LogonType>\r\n"
            L"      <RunLevel>HighestAvailable</RunLevel>\r\n"
            L"    </Principal>\r\n"
            L"  </Principals>\r\n"
            L"  <Settings>\r\n"
            L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
            L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
            L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
            L"    <AllowHardTerminate>false</AllowHardTerminate>\r\n"
            L"    <StartWhenAvailable>true</StartWhenAvailable>\r\n"
            L"    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\r\n"
            L"    <AllowStartOnDemand>true</AllowStartOnDemand>\r\n"
            L"    <Enabled>true</Enabled>\r\n"
            L"    <Hidden>false</Hidden>\r\n"
            L"    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\r\n"
            L"    <Priority>7</Priority>\r\n"
            L"  </Settings>\r\n"
            L"  <Actions Context=\"Author\">\r\n"
            L"    <Exec>\r\n"
            L"      <Command>" + EscapeXmlAttr(exe) + L"</Command>\r\n"
            L"      <WorkingDirectory>" + EscapeXmlAttr(dir) + L"</WorkingDirectory>\r\n"
            L"    </Exec>\r\n"
            L"  </Actions>\r\n"
            L"</Task>\r\n";

        wchar_t tmpDir[MAX_PATH] = {};
        GetTempPathW(ARRAYSIZE(tmpDir), tmpDir);
        std::wstring xmlPath = std::wstring(tmpDir) + L"FolderSizeBar_AutoStart.xml";

        bool wroteXml = false;
        HANDLE hXml = CreateFileW(xmlPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hXml != INVALID_HANDLE_VALUE) {
            const WORD bom = 0xFEFF;
            DWORD written = 0;
            WriteFile(hXml, &bom, sizeof(bom), &written, nullptr);
            WriteFile(hXml, xml.data(), static_cast<DWORD>(xml.size() * sizeof(wchar_t)), &written, nullptr);
            FlushFileBuffers(hXml);
            CloseHandle(hXml);
            wroteXml = true;
        }

        bool ok = false;
        if (wroteXml) {
            std::wstring cmd = L"schtasks.exe /Create /TN \"FolderSizeBar_AutoStart\" /XML \"" + xmlPath + L"\" /F";
            ok = RunHiddenProcess(cmd, &code) && code == 0;
            DeleteFileW(xmlPath.c_str());
        }
        if (!ok) {
            std::wstring cmd = L"schtasks.exe /Create /TN \"FolderSizeBar_AutoStart\" /TR \"\\\"" + exe + L"\\\"\" /SC ONLOGON /RL HIGHEST /F";
            ok = RunHiddenProcess(cmd, &code) && code == 0;
        }
        return ok;
    } else {
        std::wstring cmd = L"schtasks.exe /Delete /TN \"FolderSizeBar_AutoStart\" /F";
        RunHiddenProcess(cmd, &code);
        return true;
    }
}

std::wstring ReadIniStr(const wchar_t* sec, const wchar_t* key, const std::wstring& defVal, const std::wstring& ini) {
    wchar_t buf[512] = {};
    GetPrivateProfileStringW(sec, key, defVal.c_str(), buf, ARRAYSIZE(buf), ini.c_str());
    return buf;
}

std::array<int, kPropCount> ParsePropOrder(const std::wstring& str) {
    std::array<int, kPropCount> result = { PROP_SIZE, PROP_TYPE, PROP_MODIFIED, PROP_ATTRS, PROP_CREATED, PROP_PATH };
    std::array<bool, kPropCount> seen{};
    std::vector<int> parsed;
    std::wstringstream ss(str);
    std::wstring tok;
    while (std::getline(ss, tok, L',')) {
        try {
            int v = std::stoi(tok);
            if (v >= 0 && v < kPropCount && !seen[static_cast<size_t>(v)]) {
                seen[static_cast<size_t>(v)] = true;
                parsed.push_back(v);
            }
        } catch (...) {}
    }
    for (int i = 0; i < kPropCount; ++i) {
        if (!seen[static_cast<size_t>(i)]) parsed.push_back(i);
    }
    for (int i = 0; i < kPropCount; ++i) result[static_cast<size_t>(i)] = parsed[static_cast<size_t>(i)];
    return result;
}

std::wstring SerializePropOrder(const std::array<int, kPropCount>& order) {
    std::wostringstream oss;
    for (int i = 0; i < kPropCount; ++i) {
        if (i > 0) oss << L",";
        oss << order[static_cast<size_t>(i)];
    }
    return oss.str();
}

UserSettings LoadUserSettingsFrom(const std::wstring& ini) {
    UserSettings s{};
    s.uiLanguage      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"UiLanguage", 0, ini.c_str())), 0, kUiLangCount - 1);
    s.customIdleTitle = ReadIniStr(L"General", L"CustomIdleTitle", L"", ini);
    s.ignoredPaths    = ReadIniStr(L"General", L"IgnoredPaths", L"", ini);
    s.autoStart       = GetPrivateProfileIntW(L"General", L"AutoStart", 0, ini.c_str()) != 0;
    s.showGuideBubbles= GetPrivateProfileIntW(L"General", L"ShowGuideBubbles", 1, ini.c_str()) != 0;
    s.guideBubbleStyle= std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"GuideBubbleStyle", 0, ini.c_str())), 0, 3);
    s.guideBubbleSize        = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"GuideBubbleSize", 1, ini.c_str())), 0, 2);
    int defBubblePct = (s.guideBubbleSize == 0) ? 80 : ((s.guideBubbleSize == 2) ? 125 : 100);
    s.guideBubbleScale       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"GuideBubbleScale", defBubblePct, ini.c_str())), 50, 200);
    s.guideBubbleDurationSec = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"GuideBubbleDurationSec", 6, ini.c_str())), 0, 60);
    s.quickMenuScale         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"QuickMenuScale", 100, ini.c_str())), 70, 200);
    s.subdirPopupScale       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"SubdirPopupScale", 100, ini.c_str())), 70, 200);
    s.netScanProfile         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"NetScanProfile", 0, ini.c_str())), 0, 3);
    s.netScanMaxDepth        = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"NetScanMaxDepth", 2, ini.c_str())), 1, 32);
    s.netScanMaxSec          = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"NetScanMaxSec", 5, ini.c_str())), 2, 60);
    s.netScanCacheMin        = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"NetScanCacheMin", 10, ini.c_str())), 0, 120);
    s.externalRefreshMode    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"ExternalRefreshMode", 1, ini.c_str())), 0, 3);
    s.externalRefreshDelaySec= std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"ExternalRefreshDelaySec", 3, ini.c_str())), 1, 60);
    s.leftClickMode     = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"LeftClickModeV2", 0, ini.c_str())), 0, 6);
    s.middleClickMode   = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"MiddleClickModeV2", 1, ini.c_str())), 0, 6);
    s.rightClickMode    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"RightClickModeV2", 2, ini.c_str())), 0, 6);
    s.ignoreHiddenItems = GetPrivateProfileIntW(L"General", L"IgnoreHiddenItems", 0, ini.c_str()) != 0;
    s.ignoreSystemItems = GetPrivateProfileIntW(L"General", L"IgnoreSystemItems", 0, ini.c_str()) != 0;
    s.segLabelMode    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"SegLabelMode", 0, ini.c_str())), 0, 3);

    s.fontNameCN = ReadIniStr(L"Font", L"FontNameCN", s.fontNameCN, ini);
    s.fontNameEN = ReadIniStr(L"Font", L"FontNameEN", s.fontNameEN, ini);
    if (s.fontNameCN.empty()) s.fontNameCN = L"Microsoft YaHei UI";
    if (s.fontNameEN.empty()) s.fontNameEN = L"Segoe UI";
    s.fontSize = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Font", L"FontSize", 9, ini.c_str())), 7, 18);

    s.barStyle        = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarStyle", 1, ini.c_str())), 0, 3);
    s.barBgMode       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarBgMode", 0, ini.c_str())), 0, 3);
    s.customBgColor   = static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"CustomBgColor", RGB(32, 34, 40), ini.c_str()));
    s.customTextColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"CustomTextColor", RGB(240, 242, 245), ini.c_str()));
    s.colorTheme      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"ColorTheme", 4, ini.c_str())), 0, 4);
    s.folderMonoColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"FolderMonoColor", RGB(30, 136, 229), ini.c_str()));
    s.fileMonoColor   = static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"FileMonoColor", RGB(235, 128, 36), ini.c_str()));
    s.barHeight       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarHeight", 36, ini.c_str())), 28, 64);
    s.barOpacity      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarOpacity", 255, ini.c_str())), 140, 255);
    s.cornerRadius    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"CornerRadius", 5, ini.c_str())), 0, 12);
    s.segmentGap      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"SegmentGap", 3, ini.c_str())), 0, 8);
    s.showBorder      = GetPrivateProfileIntW(L"Appearance", L"ShowBorder", 1, ini.c_str()) != 0;
    s.labelWidthMode  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"LabelWidthMode", 0, ini.c_str())), 0, 1);
    s.labelMaxWidth   = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"LabelMaxWidth", 420, ini.c_str())), 140, 700);

    s.settingsTheme   = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"SettingsUI", L"Theme", 0, ini.c_str())), 0, 2);
    s.settingsWinW    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"SettingsUI", L"Width", 660, ini.c_str())), 580, 1400);
    s.settingsWinH    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"SettingsUI", L"Height", 560, ini.c_str())), 500, 1000);

    s.bottomDockMode  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Docking", L"BottomDockMode", 0, ini.c_str())), 0, 1);

    s.showSelectedFileInfo       = GetPrivateProfileIntW(L"FileProps", L"ShowSelectedFileInfo", 1, ini.c_str()) != 0;
    s.showSelectedFolderInfo     = GetPrivateProfileIntW(L"FileProps", L"ShowSelectedFolderInfo", 0, ini.c_str()) != 0;
    s.propEnabled[PROP_SIZE]     = GetPrivateProfileIntW(L"FileProps", L"PropShowSize", 1, ini.c_str()) != 0;
    s.propEnabled[PROP_TYPE]     = GetPrivateProfileIntW(L"FileProps", L"PropShowType", 1, ini.c_str()) != 0;
    s.propEnabled[PROP_MODIFIED] = GetPrivateProfileIntW(L"FileProps", L"PropShowModified", 1, ini.c_str()) != 0;
    s.propEnabled[PROP_CREATED]  = GetPrivateProfileIntW(L"FileProps", L"PropShowCreated", 0, ini.c_str()) != 0;
    s.propEnabled[PROP_ATTRS]    = GetPrivateProfileIntW(L"FileProps", L"PropShowAttrs", 1, ini.c_str()) != 0;
    s.propEnabled[PROP_PATH]     = GetPrivateProfileIntW(L"FileProps", L"PropShowPath", 0, ini.c_str()) != 0;
    s.propOrder = ParsePropOrder(ReadIniStr(L"FileProps", L"PropOrder", L"0,1,2,4,3,5", ini));

    s.iconPathAppWindow = ReadIniStr(L"Icons", L"AppWindow", L"", ini);
    s.iconPathActive    = ReadIniStr(L"Icons", L"Active", L"", ini);
    s.iconPathScanning  = ReadIniStr(L"Icons", L"Scanning", L"", ini);
    s.iconPathIdle      = ReadIniStr(L"Icons", L"Idle", L"", ini);
    s.iconPathFileProp  = ReadIniStr(L"Icons", L"FileProp", L"", ini);
    s.iconPathError     = ReadIniStr(L"Icons", L"Error", L"", ini);
    return s;
}

UserSettings LoadUserSettings() {
    return LoadUserSettingsFrom(GetIniPath());
}

void SaveUserSettingsTo(const UserSettings& s, const std::wstring& ini) {
    WritePrivateProfileStringW(L"General", L"UiLanguage", std::to_wstring(s.uiLanguage).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"CustomIdleTitle", s.customIdleTitle.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"IgnoredPaths", s.ignoredPaths.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"AutoStart", s.autoStart ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"General", L"ShowGuideBubbles", s.showGuideBubbles ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"General", L"GuideBubbleStyle", std::to_wstring(s.guideBubbleStyle).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"GuideBubbleSize", std::to_wstring(s.guideBubbleSize).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"GuideBubbleScale", std::to_wstring(s.guideBubbleScale).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"GuideBubbleDurationSec", std::to_wstring(s.guideBubbleDurationSec).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"QuickMenuScale", std::to_wstring(s.quickMenuScale).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"SubdirPopupScale", std::to_wstring(s.subdirPopupScale).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"NetScanProfile", std::to_wstring(s.netScanProfile).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"NetScanMaxDepth", std::to_wstring(s.netScanMaxDepth).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"NetScanMaxSec", std::to_wstring(s.netScanMaxSec).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"NetScanCacheMin", std::to_wstring(s.netScanCacheMin).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"ExternalRefreshMode", std::to_wstring(s.externalRefreshMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"ExternalRefreshDelaySec", std::to_wstring(s.externalRefreshDelaySec).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"LeftClickModeV2", std::to_wstring(s.leftClickMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"MiddleClickModeV2", std::to_wstring(s.middleClickMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"RightClickModeV2", std::to_wstring(s.rightClickMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"IgnoreHiddenItems", s.ignoreHiddenItems ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"General", L"IgnoreSystemItems", s.ignoreSystemItems ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"SegLabelMode", std::to_wstring(s.segLabelMode).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Font", L"FontNameCN", s.fontNameCN.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Font", L"FontNameEN", s.fontNameEN.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Font", L"FontSize", std::to_wstring(s.fontSize).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Appearance", L"BarStyle", std::to_wstring(s.barStyle).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarBgMode", std::to_wstring(s.barBgMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CustomBgColor", std::to_wstring(static_cast<unsigned long>(s.customBgColor)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CustomTextColor", std::to_wstring(static_cast<unsigned long>(s.customTextColor)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"ColorTheme", std::to_wstring(s.colorTheme).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"FolderMonoColor", std::to_wstring(static_cast<unsigned long>(s.folderMonoColor)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"FileMonoColor", std::to_wstring(static_cast<unsigned long>(s.fileMonoColor)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarHeight", std::to_wstring(s.barHeight).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarOpacity", std::to_wstring(s.barOpacity).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CornerRadius", std::to_wstring(s.cornerRadius).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"SegmentGap", std::to_wstring(s.segmentGap).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"ShowBorder", s.showBorder ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"LabelWidthMode", std::to_wstring(s.labelWidthMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"LabelMaxWidth", std::to_wstring(s.labelMaxWidth).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"SettingsUI", L"Theme", std::to_wstring(s.settingsTheme).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"SettingsUI", L"Width", std::to_wstring(s.settingsWinW).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"SettingsUI", L"Height", std::to_wstring(s.settingsWinH).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Docking", L"BottomDockMode", std::to_wstring(s.bottomDockMode).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"FileProps", L"ShowSelectedFileInfo", s.showSelectedFileInfo ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"ShowSelectedFolderInfo", s.showSelectedFolderInfo ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowSize", s.propEnabled[PROP_SIZE] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowType", s.propEnabled[PROP_TYPE] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowModified", s.propEnabled[PROP_MODIFIED] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowCreated", s.propEnabled[PROP_CREATED] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowAttrs", s.propEnabled[PROP_ATTRS] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowPath", s.propEnabled[PROP_PATH] ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropOrder", SerializePropOrder(s.propOrder).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Icons", L"AppWindow", s.iconPathAppWindow.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Active", s.iconPathActive.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Scanning", s.iconPathScanning.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Idle", s.iconPathIdle.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"FileProp", s.iconPathFileProp.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Error", s.iconPathError.c_str(), ini.c_str());
}

void SaveUserSettings(const UserSettings& s) {
    SaveUserSettingsTo(s, GetIniPath());
}

// ----------------------------------------------------------------------------
// 复用渲染资源缓存：离屏双缓冲位图 + GDI+ 中英文字体缓存 (杜绝每帧堆分配)
// ----------------------------------------------------------------------------
class ReusableBackBuffer {
public:
    ~ReusableBackBuffer() { Release(); }

    HDC Acquire(HDC targetDc, int w, int h) {
        if (w <= 0 || h <= 0) return nullptr;
        if (memDc_ && bmp_ && w == width_ && h == height_) return memDc_;
        Release();
        memDc_  = CreateCompatibleDC(targetDc);
        bmp_    = CreateCompatibleBitmap(targetDc, w, h);
        oldBmp_ = SelectObject(memDc_, bmp_);
        width_  = w;
        height_ = h;
        return memDc_;
    }

    void Release() {
        if (memDc_) {
            if (oldBmp_) SelectObject(memDc_, oldBmp_);
            if (bmp_) DeleteObject(bmp_);
            DeleteDC(memDc_);
        }
        memDc_  = nullptr;
        bmp_    = nullptr;
        oldBmp_ = nullptr;
        width_  = 0;
        height_ = 0;
    }

private:
    HDC     memDc_  = nullptr;
    HBITMAP bmp_    = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    int     width_  = 0;
    int     height_ = 0;
};

// ----------------------------------------------------------------------------
// Per-Monitor DPI v2 辅助 + 目录忽略规则匹配
// ----------------------------------------------------------------------------
void EnablePerMonitorDpiV2() {
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (!hUser32) return;
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(hUser32, "SetProcessDpiAwarenessContext"));
    if (fn) fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

UINT GetWindowDpiSafe(HWND hwnd) {
    if (!hwnd) return 96;
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(hUser32, "GetDpiForWindow"));
        if (fn) {
            UINT d = fn(hwnd);
            if (d >= 72 && d <= 480) return d;
        }
    }
    return 96;
}

float GetDpiScale(HWND hwnd) {
    return static_cast<float>(GetWindowDpiSafe(hwnd)) / 96.0f;
}

int ScalePx(int px, float scale) {
    return static_cast<int>(std::round(static_cast<float>(px) * scale));
}

bool IsPathIgnored(const std::wstring& path, const std::wstring& rules) {
    if (path.empty() || rules.empty()) return false;
    auto toLowerCopy = [](std::wstring s) {
        for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
        return s;
    };
    std::wstring pLow = toLowerCopy(path);
    while (pLow.size() > 3 && (pLow.back() == L'\\' || pLow.back() == L'/')) pLow.pop_back();

    std::wstringstream ss(rules);
    std::wstring tok;
    while (std::getline(ss, tok, L';')) {
        size_t b = tok.find_first_not_of(L" \t\r\n");
        if (b == std::wstring::npos) continue;
        size_t e = tok.find_last_not_of(L" \t\r\n");
        std::wstring rule = toLowerCopy(tok.substr(b, e - b + 1));
        while (rule.size() > 3 && (rule.back() == L'\\' || rule.back() == L'/')) rule.pop_back();
        if (rule.empty()) continue;

        if (rule.find(L':') != std::wstring::npos || rule.find(L'\\') != std::wstring::npos) {
            if (pLow == rule) return true;
            if (pLow.size() > rule.size() && pLow.compare(0, rule.size(), rule) == 0 &&
                (rule.back() == L'\\' || pLow[rule.size()] == L'\\')) {
                return true;
            }
        } else {
            // 按目录名段匹配（如 node_modules / .git）
            size_t pos = 0;
            while (pos < pLow.size()) {
                size_t next = pLow.find(L'\\', pos);
                std::wstring seg = (next == std::wstring::npos) ? pLow.substr(pos) : pLow.substr(pos, next - pos);
                if (seg == rule) return true;
                if (next == std::wstring::npos) break;
                pos = next + 1;
            }
        }
    }
    return false;
}

class FontCache {
public:
    void Ensure(const std::wstring& cnName, const std::wstring& enName, int ptSize, float dpiScale = 1.0f) {
        int dpiPct = std::max(50, static_cast<int>(std::round(dpiScale * 100.0f)));
        if (valid_ && cnName == cachedCn_ && enName == cachedEn_ && ptSize == cachedPt_ && dpiPct == cachedDpiPct_) return;
        Clear();

        ffCN_ = CreateFamilySafe(cnName, L"Microsoft YaHei UI");
        ffEN_ = CreateFamilySafe(enName, L"Segoe UI");
        float tPx = static_cast<float>(ptSize) * (96.0f / 72.0f) * dpiScale;
        float sPx = std::max(9.0f, (static_cast<float>(ptSize) - 0.5f) * (96.0f / 72.0f) * dpiScale);

        titleCN_ = std::make_unique<Gdiplus::Font>(ffCN_.get(), tPx, Gdiplus::FontStyleBold,    Gdiplus::UnitPixel);
        titleEN_ = std::make_unique<Gdiplus::Font>(ffEN_.get(), tPx, Gdiplus::FontStyleBold,    Gdiplus::UnitPixel);
        segCN_   = std::make_unique<Gdiplus::Font>(ffCN_.get(), sPx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        segEN_   = std::make_unique<Gdiplus::Font>(ffEN_.get(), sPx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        cachedCn_     = cnName;
        cachedEn_     = enName;
        cachedPt_     = ptSize;
        cachedDpiPct_ = dpiPct;
        valid_        = true;
    }

    void Clear() {
        titleCN_.reset(); titleEN_.reset();
        segCN_.reset();   segEN_.reset();
        ffCN_.reset();    ffEN_.reset();
        valid_ = false;
    }

    const Gdiplus::Font& TitleCN() const { return *titleCN_; }
    const Gdiplus::Font& TitleEN() const { return *titleEN_; }
    const Gdiplus::Font& SegCN()   const { return *segCN_; }
    const Gdiplus::Font& SegEN()   const { return *segEN_; }

private:
    static std::wstring MapChineseFontAlias(const std::wstring& name) {
        if (name == L"微软雅黑") return L"Microsoft YaHei";
        if (name == L"微软雅黑 UI") return L"Microsoft YaHei UI";
        if (name == L"黑体") return L"SimHei";
        if (name == L"宋体") return L"SimSun";
        if (name == L"新宋体") return L"NSimSun";
        if (name == L"楷体") return L"KaiTi";
        if (name == L"仿宋") return L"FangSong";
        if (name == L"等线") return L"DengXian";
        if (name == L"幼圆") return L"YouYuan";
        if (name == L"隶书") return L"LiSu";
        if (name == L"华文细黑") return L"STXihei";
        if (name == L"华文楷体") return L"STKaiti";
        if (name == L"华文宋体") return L"STSong";
        if (name == L"华文中宋") return L"STZhongsong";
        if (name == L"思源黑体") return L"Source Han Sans SC";
        return name;
    }

    static std::unique_ptr<Gdiplus::FontFamily> CreateFamilySafe(const std::wstring& name, const wchar_t* fallback) {
        auto ff = std::make_unique<Gdiplus::FontFamily>(name.c_str());
        if (ff->GetLastStatus() == Gdiplus::Ok) return ff;
        std::wstring mapped = MapChineseFontAlias(name);
        if (mapped != name) {
            ff = std::make_unique<Gdiplus::FontFamily>(mapped.c_str());
            if (ff->GetLastStatus() == Gdiplus::Ok) return ff;
        }
        ff = std::make_unique<Gdiplus::FontFamily>(fallback);
        if (ff->GetLastStatus() == Gdiplus::Ok) return ff;
        return std::unique_ptr<Gdiplus::FontFamily>(Gdiplus::FontFamily::GenericSansSerif()->Clone());
    }

    bool valid_ = false;
    std::wstring cachedCn_, cachedEn_;
    int cachedPt_ = 0;
    int cachedDpiPct_ = 100;
    std::unique_ptr<Gdiplus::FontFamily> ffCN_, ffEN_;
    std::unique_ptr<Gdiplus::Font> titleCN_, titleEN_, segCN_, segEN_;
};

// ----------------------------------------------------------------------------
// 自定义图标缓存管理器
// ----------------------------------------------------------------------------
struct StateIconSlot {
    HICON                            hIcon    = nullptr;
    bool                             ownsIcon = false;
    std::shared_ptr<Gdiplus::Bitmap> barBitmap;
};

class StateIconManager {
public:
    void Reload(const UserSettings& s) {
        Clear();
        if (!LoadSlot(appWindowSlot_, s.iconPathAppWindow)) {
            CreateScarecrowSlot(appWindowSlot_, AppVisualState::Active, true);
        }
        const std::wstring paths[5] = {
            s.iconPathActive, s.iconPathScanning, s.iconPathIdle, s.iconPathFileProp, s.iconPathError
        };
        for (int i = 0; i < 5; ++i) {
            if (!LoadSlot(stateSlots_[i], paths[i])) {
                CreateScarecrowSlot(stateSlots_[i], static_cast<AppVisualState>(i), false);
            }
        }
    }

    void Clear() {
        ClearSlot(appWindowSlot_);
        for (auto& slot : stateSlots_) ClearSlot(slot);
    }

    HICON GetAppWindowIcon() const {
        if (appWindowSlot_.hIcon) return appWindowSlot_.hIcon;
        if (stateSlots_[0].hIcon) return stateSlots_[0].hIcon;
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    HICON GetTrayIcon(AppVisualState st) const {
        int idx = std::clamp(static_cast<int>(st), 0, 4);
        if (stateSlots_[idx].hIcon) return stateSlots_[idx].hIcon;
        if (appWindowSlot_.hIcon) return appWindowSlot_.hIcon;
        return LoadIconW(nullptr, IDI_APPLICATION);
    }

    std::shared_ptr<Gdiplus::Bitmap> GetAppWindowBitmap() const {
        return appWindowSlot_.barBitmap;
    }

    std::shared_ptr<Gdiplus::Bitmap> GetBarBitmap(AppVisualState st) const {
        int idx = std::clamp(static_cast<int>(st), 0, 4);
        return stateSlots_[idx].barBitmap;
    }

private:
    static void ClearSlot(StateIconSlot& slot) {
        if (slot.hIcon && slot.ownsIcon) DestroyIcon(slot.hIcon);
        slot.hIcon = nullptr;
        slot.ownsIcon = false;
        slot.barBitmap.reset();
    }

    // 预设高辨识度矢量稻草人图标（64x64 透明抗锯齿渲染，6 种状态拥有独立配色、神态与醒目状态徽章，16x16 托盘亦清晰可辨）
    static void CreateScarecrowSlot(StateIconSlot& slot, AppVisualState st, bool isAppIcon) {
        constexpr int kSz = 64;
        auto bmp = std::make_shared<Gdiplus::Bitmap>(kSz, kSz, PixelFormat32bppPARGB);
        if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return;

        Gdiplus::Graphics g(bmp.get());
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        // 每种状态独立鲜明的主色调（帽子、衣衫、帽带、脸部色调、徽章）
        Gdiplus::Color hatFill(255, 238, 178, 52);
        Gdiplus::Color hatEdge(255, 136, 86, 22);
        Gdiplus::Color bandCol(255, 206, 62, 46);
        Gdiplus::Color shirtFill(255, 58, 142, 78);
        Gdiplus::Color shirtEdge(255, 34, 86, 48);
        Gdiplus::Color headFill(255, 248, 218, 160);
        Gdiplus::Color headEdge(255, 142, 96, 46);
        Gdiplus::Color strawCol(255, 238, 186, 66);
        Gdiplus::Color woodCol(255, 126, 78, 42);
        Gdiplus::Color badgeCol(255, 34, 197, 94);

        if (!isAppIcon) {
            switch (st) {
                case AppVisualState::Active:
                    hatFill   = Gdiplus::Color(255, 34, 197, 94);
                    hatEdge   = Gdiplus::Color(255, 20, 108, 54);
                    bandCol   = Gdiplus::Color(255, 250, 204, 21);
                    shirtFill = Gdiplus::Color(255, 22, 163, 74);
                    shirtEdge = Gdiplus::Color(255, 15, 92, 44);
                    badgeCol  = Gdiplus::Color(255, 22, 163, 74);
                    break;
                case AppVisualState::Scanning:
                    hatFill   = Gdiplus::Color(255, 14, 165, 233);
                    hatEdge   = Gdiplus::Color(255, 7, 89, 133);
                    bandCol   = Gdiplus::Color(255, 240, 249, 255);
                    shirtFill = Gdiplus::Color(255, 2, 132, 199);
                    shirtEdge = Gdiplus::Color(255, 12, 74, 110);
                    strawCol  = Gdiplus::Color(255, 125, 211, 252);
                    badgeCol  = Gdiplus::Color(255, 2, 132, 199);
                    break;
                case AppVisualState::Idle:
                    hatFill   = Gdiplus::Color(255, 148, 163, 184);
                    hatEdge   = Gdiplus::Color(255, 71, 85, 105);
                    bandCol   = Gdiplus::Color(255, 100, 116, 139);
                    shirtFill = Gdiplus::Color(255, 100, 116, 139);
                    shirtEdge = Gdiplus::Color(255, 51, 65, 85);
                    headFill  = Gdiplus::Color(255, 218, 224, 232);
                    headEdge  = Gdiplus::Color(255, 100, 116, 139);
                    strawCol  = Gdiplus::Color(255, 180, 190, 204);
                    woodCol   = Gdiplus::Color(255, 100, 108, 118);
                    badgeCol  = Gdiplus::Color(255, 100, 116, 139);
                    break;
                case AppVisualState::FileProp:
                    hatFill   = Gdiplus::Color(255, 139, 92, 246);
                    hatEdge   = Gdiplus::Color(255, 76, 29, 149);
                    bandCol   = Gdiplus::Color(255, 245, 208, 254);
                    shirtFill = Gdiplus::Color(255, 124, 58, 237);
                    shirtEdge = Gdiplus::Color(255, 76, 29, 149);
                    badgeCol  = Gdiplus::Color(255, 124, 58, 237);
                    break;
                case AppVisualState::Error:
                    hatFill   = Gdiplus::Color(255, 239, 68, 68);
                    hatEdge   = Gdiplus::Color(255, 127, 29, 29);
                    bandCol   = Gdiplus::Color(255, 254, 240, 138);
                    shirtFill = Gdiplus::Color(255, 185, 28, 28);
                    shirtEdge = Gdiplus::Color(255, 127, 29, 29);
                    headFill  = Gdiplus::Color(255, 254, 226, 226);
                    headEdge  = Gdiplus::Color(255, 153, 27, 27);
                    badgeCol  = Gdiplus::Color(255, 220, 38, 38);
                    break;
            }
        }

        // 十字木桩支架
        Gdiplus::SolidBrush woodBrush(woodCol);
        Gdiplus::Pen woodOutline(Gdiplus::Color(255, 58, 36, 22), 1.6f);
        g.FillRectangle(&woodBrush, 28.5f, 38.0f, 7.0f, 22.0f);
        g.FillRectangle(&woodBrush, 6.0f,  42.0f, 52.0f, 5.5f);
        g.DrawRectangle(&woodOutline, 28.5f, 38.0f, 7.0f, 22.0f);

        // 稻草双臂与耳际碎草
        Gdiplus::Pen strawPen(strawCol, 2.5f);
        strawPen.SetStartCap(Gdiplus::LineCapRound);
        strawPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&strawPen, 10.0f, 44.0f, 4.0f,  40.0f);
        g.DrawLine(&strawPen, 10.0f, 45.0f, 3.0f,  45.5f);
        g.DrawLine(&strawPen, 10.0f, 46.0f, 5.0f,  50.0f);
        g.DrawLine(&strawPen, 54.0f, 44.0f, 60.0f, 40.0f);
        g.DrawLine(&strawPen, 54.0f, 45.0f, 61.0f, 45.5f);
        g.DrawLine(&strawPen, 54.0f, 46.0f, 59.0f, 50.0f);

        // 稻草人衣衫
        Gdiplus::SolidBrush shirtBrush(shirtFill);
        Gdiplus::PointF coatPts[6] = {
            { 19.0f, 40.0f }, { 45.0f, 40.0f }, { 53.0f, 47.0f },
            { 43.0f, 58.0f }, { 21.0f, 58.0f }, { 11.0f, 47.0f }
        };
        g.FillPolygon(&shirtBrush, coatPts, 6);
        Gdiplus::Pen shirtOut(shirtEdge, 1.8f);
        g.DrawPolygon(&shirtOut, coatPts, 6);

        // 补丁装饰
        Gdiplus::SolidBrush patchBrush(bandCol);
        g.FillRectangle(&patchBrush, 24.0f, 46.5f, 6.5f, 6.5f);

        // 鬓角稻草
        g.DrawLine(&strawPen, 17.5f, 25.0f, 11.5f, 28.0f);
        g.DrawLine(&strawPen, 18.5f, 28.5f, 12.5f, 33.0f);
        g.DrawLine(&strawPen, 46.5f, 25.0f, 52.5f, 28.0f);
        g.DrawLine(&strawPen, 45.5f, 28.5f, 51.5f, 33.0f);

        // 头部
        Gdiplus::SolidBrush headBrush(headFill);
        Gdiplus::Pen headOut(headEdge, 2.0f);
        g.FillEllipse(&headBrush, 17.5f, 18.0f, 29.0f, 24.5f);
        g.DrawEllipse(&headOut,   17.5f, 18.0f, 29.0f, 24.5f);

        // 差异化面部神态
        Gdiplus::Color faceInk(255, 38, 28, 22);
        if (!isAppIcon && st == AppVisualState::Idle) {
            // 待机：闭合安睡双眼 + 小圆嘴
            Gdiplus::Pen sleepPen(Gdiplus::Color(255, 71, 85, 105), 2.3f);
            sleepPen.SetStartCap(Gdiplus::LineCapRound);
            sleepPen.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&sleepPen, 23.0f, 28.5f, 28.5f, 28.5f);
            g.DrawLine(&sleepPen, 35.5f, 28.5f, 41.0f, 28.5f);
            g.DrawEllipse(&sleepPen, 30.0f, 34.0f, 4.0f, 4.0f);
        } else if (!isAppIcon && st == AppVisualState::Error) {
            // 异常：醒目 X X 告警眼 + 倒弯惊恐嘴
            Gdiplus::Pen errPen(Gdiplus::Color(255, 153, 27, 27), 2.4f);
            errPen.SetStartCap(Gdiplus::LineCapRound);
            errPen.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&errPen, 23.0f, 25.5f, 28.0f, 30.5f);
            g.DrawLine(&errPen, 28.0f, 25.5f, 23.0f, 30.5f);
            g.DrawLine(&errPen, 36.0f, 25.5f, 41.0f, 30.5f);
            g.DrawLine(&errPen, 41.0f, 25.5f, 36.0f, 30.5f);
            g.DrawArc(&errPen, 25.0f, 34.0f, 14.0f, 7.0f, 200.0f, 140.0f);
        } else {
            // 常规 / 活跃 / 索引 / 属性模式：明亮双眼 + 萝卜鼻 + 微笑
            Gdiplus::SolidBrush eyeBrush(faceInk);
            g.FillEllipse(&eyeBrush, 23.5f, 26.0f, 4.6f, 4.6f);
            g.FillEllipse(&eyeBrush, 35.9f, 26.0f, 4.6f, 4.6f);

            Gdiplus::PointF nosePts[3] = { { 32.0f, 28.5f }, { 29.2f, 33.2f }, { 34.8f, 33.2f } };
            Gdiplus::SolidBrush noseBrush(Gdiplus::Color(255, 234, 114, 34));
            g.FillPolygon(&noseBrush, nosePts, 3);

            Gdiplus::Pen smilePen(Gdiplus::Color(255, 76, 48, 28), 2.0f);
            smilePen.SetStartCap(Gdiplus::LineCapRound);
            smilePen.SetEndCap(Gdiplus::LineCapRound);
            g.DrawArc(&smilePen, 24.0f, 29.5f, 16.0f, 9.0f, 20.0f, 140.0f);
        }

        // 尖顶草帽 + 帽带
        Gdiplus::SolidBrush hatBrush(hatFill);
        Gdiplus::Pen hatOut(hatEdge, 2.0f);
        g.FillEllipse(&hatBrush, 5.5f, 15.0f, 53.0f, 10.5f);
        g.DrawEllipse(&hatOut,   5.5f, 15.0f, 53.0f, 10.5f);

        Gdiplus::PointF crownPts[4] = {
            { 18.5f, 19.5f }, { 29.0f, 3.5f }, { 39.0f, 6.8f }, { 45.5f, 19.5f }
        };
        g.FillPolygon(&hatBrush, crownPts, 4);
        g.DrawPolygon(&hatOut,   crownPts, 4);

        Gdiplus::SolidBrush bandBrush(bandCol);
        g.FillRectangle(&bandBrush, 19.0f, 15.8f, 26.0f, 4.0f);

        // 右下角大号高对比度状态徽章（含专属符号，16x16 托盘下依然一眼区分）
        if (!isAppIcon) {
            Gdiplus::SolidBrush ringBrush(Gdiplus::Color(250, 255, 255, 255));
            Gdiplus::SolidBrush dotBrush(badgeCol);
            g.FillEllipse(&ringBrush, 36.0f, 36.0f, 27.0f, 27.0f);
            g.FillEllipse(&dotBrush,  39.0f, 39.0f, 21.0f, 21.0f);

            Gdiplus::Pen symPen(Gdiplus::Color(255, 255, 255, 255), 2.8f);
            symPen.SetStartCap(Gdiplus::LineCapRound);
            symPen.SetEndCap(Gdiplus::LineCapRound);
            symPen.SetLineJoin(Gdiplus::LineJoinRound);
            Gdiplus::SolidBrush symBr(Gdiplus::Color(255, 255, 255, 255));

            switch (st) {
                case AppVisualState::Active: {
                    // 勾号 ✓
                    Gdiplus::PointF chk[3] = { { 44.2f, 49.8f }, { 48.0f, 53.6f }, { 55.2f, 45.6f } };
                    g.DrawLines(&symPen, chk, 3);
                    break;
                }
                case AppVisualState::Scanning: {
                    // 旋转扫描弧 ↻
                    g.DrawArc(&symPen, 43.8f, 43.8f, 11.4f, 11.4f, -60.0f, 265.0f);
                    Gdiplus::PointF arr[3] = { { 53.5f, 43.0f }, { 56.2f, 47.0f }, { 51.8f, 47.4f } };
                    g.FillPolygon(&symBr, arr, 3);
                    break;
                }
                case AppVisualState::Idle: {
                    // 暂停双竖线 ‖
                    g.DrawLine(&symPen, 46.5f, 44.5f, 46.5f, 54.5f);
                    g.DrawLine(&symPen, 52.5f, 44.5f, 52.5f, 54.5f);
                    break;
                }
                case AppVisualState::FileProp: {
                    // 信息符号 i
                    g.FillEllipse(&symBr, 48.0f, 43.2f, 3.2f, 3.2f);
                    g.DrawLine(&symPen, 49.6f, 48.6f, 49.6f, 55.2f);
                    break;
                }
                case AppVisualState::Error: {
                    // 感叹号 !
                    g.DrawLine(&symPen, 49.6f, 43.4f, 49.6f, 50.8f);
                    g.FillEllipse(&symBr, 47.9f, 53.4f, 3.4f, 3.4f);
                    break;
                }
            }
        }

        slot.barBitmap = bmp;
        HICON hFromBmp = nullptr;
        if (bmp->GetHICON(&hFromBmp) == Gdiplus::Ok && hFromBmp) {
            slot.hIcon = hFromBmp;
            slot.ownsIcon = true;
        }
    }

    static bool LoadSlot(StateIconSlot& slot, const std::wstring& path) {
        if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        HICON hIco = static_cast<HICON>(LoadImageW(
            nullptr, path.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
        if (hIco) {
            slot.hIcon = hIco;
            slot.ownsIcon = true;
            std::shared_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromHICON(hIco));
            if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) slot.barBitmap = std::move(bmp);
            return true;
        }
        std::shared_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromFile(path.c_str()));
        if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
            slot.barBitmap = bmp;
            HICON hFromBmp = nullptr;
            if (bmp->GetHICON(&hFromBmp) == Gdiplus::Ok && hFromBmp) {
                slot.hIcon = hFromBmp;
                slot.ownsIcon = true;
            }
            return true;
        }
        return false;
    }

    StateIconSlot appWindowSlot_;
    StateIconSlot stateSlots_[5];
};

// ----------------------------------------------------------------------------
// 多卷后台引擎管理器（内置盘常驻实时监听，移动硬盘零句柄占用支持随时安全弹出）
// ----------------------------------------------------------------------------
class EmbeddedVolumeManager {
public:
    ~EmbeddedVolumeManager() { StopAll(); }

    void SetNotifyTargetHwnd(HWND hwnd) {
        notifyHwnd_.store(hwnd, std::memory_order_release);
    }

    static void TrimProcessWorkingSet() {
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }

    void StartAll() {
        stopRequested_.store(false);
        std::vector<std::shared_ptr<fsbar::engine::NtfsVolumeEngine>> toScan;
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if ((mask & (1U << i)) == 0) continue;
            wchar_t letter = static_cast<wchar_t>(L'A' + i);
            std::wstring root = std::wstring(1, letter) + L":\\";
            if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) continue;
            // 外接移动硬盘不随启动常驻挂载，打开对应目录时再按需快照扫描并立即释放句柄
            if (fsbar::engine::IsExternalOrRemovableVolume(letter)) continue;

            wchar_t fsName[32] = {};
            if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fsName, 32)) continue;
            if (_wcsicmp(fsName, L"NTFS") != 0) continue;

            auto eng = std::make_shared<fsbar::engine::NtfsVolumeEngine>(letter);
            {
                std::unique_lock lock(rwLock_);
                volumes_[letter] = eng;
            }
            toScan.push_back(eng);
        }

        // 单一后台低优先级线程顺序扫描内置盘，避免并发读造成磁盘与内存尖峰
        scanWorker_ = std::thread([this, list = std::move(toScan)]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            for (const auto& eng : list) {
                if (stopRequested_.load()) break;
                if (eng->InitializeAndScan() && !stopRequested_.load()) {
                    eng->StartUsnWatcher();
                    RegisterVolumeNotify(eng->DriveLetter(), eng->GetNotifyHandle());
                }
            }
            if (!stopRequested_.load()) {
                // 全卷初始扫描完成后主动归还峰值临时工作集给操作系统，大幅降低笔记本任务管理器内存占用
                TrimProcessWorkingSet();
            }
        });
    }

    void StopAll() {
        stopRequested_.store(true);
        {
            std::shared_lock lock(rwLock_);
            for (auto& [letter, eng] : volumes_) {
                if (eng) eng->AbortAndReleaseHandles();
            }
        }
        if (scanWorker_.joinable()) scanWorker_.join();
        {
            std::lock_guard<std::mutex> lk(extThreadMutex_);
            if (extScanWorker_.joinable()) extScanWorker_.join();
        }
        UnregisterAllNotifies();
        std::unique_lock lock(rwLock_);
        for (auto& [letter, eng] : volumes_) {
            if (eng) eng->AbortAndReleaseHandles();
        }
        volumes_.clear();
    }

    // 响应系统安全删除硬件 / 设备移除：立即中止扫描、关闭卷句柄并清理缓存
    void ReleaseDrive(wchar_t letter) {
        letter = static_cast<wchar_t>(std::towupper(letter));
        UnregisterVolumeNotify(letter);
        std::shared_ptr<fsbar::engine::NtfsVolumeEngine> eng;
        {
            std::unique_lock lock(rwLock_);
            auto it = volumes_.find(letter);
            if (it != volumes_.end()) {
                eng = std::move(it->second);
                volumes_.erase(it);
            }
        }
        if (eng) {
            eng->AbortAndReleaseHandles();
        }
    }

    void ReleaseDriveByHandle(HANDLE hTarget) {
        if (!hTarget || hTarget == INVALID_HANDLE_VALUE) return;
        wchar_t targetLetter = 0;
        {
            std::shared_lock lock(rwLock_);
            for (const auto& [letter, eng] : volumes_) {
                if (eng && eng->GetNotifyHandle() == hTarget) {
                    targetLetter = letter;
                    break;
                }
            }
        }
        if (targetLetter != 0) ReleaseDrive(targetLetter);
    }

    void ReleaseAllExternalDrives() {
        std::vector<wchar_t> extLetters;
        {
            std::shared_lock lock(rwLock_);
            for (const auto& [letter, eng] : volumes_) {
                if (eng && eng->IsExternal()) extLetters.push_back(letter);
            }
        }
        for (wchar_t l : extLetters) ReleaseDrive(l);
    }

    int QueryTop(const std::wstring& path, uint64_t& outTotal, std::vector<fsbar::engine::ChildEntry>& outEntries, size_t maxItems = 16, bool allowExternalScan = true) {
        if (path.size() < 2 || path[1] != L':' || !std::iswalpha(path[0])) return 2;
        wchar_t letter = static_cast<wchar_t>(std::towupper(path[0]));

        std::shared_ptr<fsbar::engine::NtfsVolumeEngine> eng;
        {
            std::shared_lock lock(rwLock_);
            auto it = volumes_.find(letter);
            if (it != volumes_.end()) eng = it->second;
        }

        // 若为未索引的 NTFS 外接/移动硬盘，仅在用户实际进入目录时才按需后台低 I/O 扫描（选中盘符不触发）
        if (!eng) {
            if (allowExternalScan && TryStartOnDemandExternalScan(letter)) return 1;
            return 2;
        }
        if (!eng->IsReady()) return 1;
        return eng->QueryDirectory(path, outTotal, outEntries, maxItems) ? 0 : 2;
    }

    int QueryTopFiles(const std::wstring& path, uint64_t& outTotal, std::vector<fsbar::engine::ChildEntry>& outFiles, size_t maxItems = 20) const {
        if (path.size() < 2 || path[1] != L':' || !std::iswalpha(path[0])) return 2;
        wchar_t letter = static_cast<wchar_t>(std::towupper(path[0]));
        std::shared_ptr<fsbar::engine::NtfsVolumeEngine> eng;
        {
            std::shared_lock lock(rwLock_);
            auto it = volumes_.find(letter);
            if (it == volumes_.end()) return 2;
            eng = it->second;
        }
        if (!eng->IsReady()) return 1;
        return eng->QueryRecursiveTopFiles(path, outTotal, outFiles, maxItems) ? 0 : 2;
    }

    int QueryTypeBreakdown(const std::wstring& path, uint64_t& outTotal, std::vector<fsbar::engine::ChildEntry>& outGroups, bool byCategory, size_t maxItems = 16) const {
        if (path.size() < 2 || path[1] != L':' || !std::iswalpha(path[0])) return 2;
        wchar_t letter = static_cast<wchar_t>(std::towupper(path[0]));
        std::shared_ptr<fsbar::engine::NtfsVolumeEngine> eng;
        {
            std::shared_lock lock(rwLock_);
            auto it = volumes_.find(letter);
            if (it == volumes_.end()) return 2;
            eng = it->second;
        }
        if (!eng->IsReady()) return 1;
        return eng->QueryFileTypeBreakdown(path, outTotal, outGroups, byCategory, maxItems) ? 0 : 2;
    }

    // 全异步一键刷新指定盘符索引：绝不阻塞 UI 线程，避免移动硬盘刷盘卡顿与连续反复读写
    bool RefreshDrive(wchar_t letter) {
        if (stopRequested_.load()) return false;
        letter = static_cast<wchar_t>(std::towupper(letter));
        {
            std::lock_guard<std::mutex> lk(cooldownMutex_);
            failedCooldownUntilMs_.erase(letter);
        }
        if (extScanBusy_.load() && activeScanLetter_.load() == letter) {
            return true;
        }
        std::thread([this, letter]() {
            ReleaseDrive(letter);
            TryStartOnDemandExternalScan(letter, true);
        }).detach();
        return true;
    }

    bool IsAnyScanInProgress() const {
        if (extScanBusy_.load()) return true;
        std::shared_lock lock(rwLock_);
        for (const auto& [l, eng] : volumes_) {
            if (eng && !eng->IsReady()) return true;
        }
        return false;
    }

    std::wstring GetDiagnosticVolumeSummary() const {
        std::wostringstream oss;
        std::shared_lock lock(rwLock_);
        if (volumes_.empty()) return L"(none)";
        bool first = true;
        for (const auto& [l, eng] : volumes_) {
            if (!first) oss << L", ";
            first = false;
            oss << l << L":(ext=" << (eng && eng->IsExternal() ? 1 : 0)
                << L",ready=" << (eng && eng->IsReady() ? 1 : 0)
                << L",err=" << (eng ? eng->GetLastWin32Error() : 0) << L")";
        }
        return oss.str();
    }

    bool IsDriveExternal(wchar_t letter) const {
        return fsbar::engine::IsExternalOrRemovableVolume(static_cast<wchar_t>(std::towupper(letter)));
    }

private:
    bool TryStartOnDemandExternalScan(wchar_t letter, bool forceBypassCooldown = false) {
        if (stopRequested_.load()) return false;
        letter = static_cast<wchar_t>(std::towupper(letter));

        if (!forceBypassCooldown) {
            uint64_t nowMs = GetTickCount64();
            std::lock_guard<std::mutex> lk(cooldownMutex_);
            auto cit = failedCooldownUntilMs_.find(letter);
            if (cit != failedCooldownUntilMs_.end() && nowMs < cit->second) {
                return false;
            }
        }

        if (extScanBusy_.load()) {
            return (activeScanLetter_.load() == letter);
        }

        std::wstring root = std::wstring(1, letter) + L":\\";
        UINT dtype = GetDriveTypeW(root.c_str());
        if (dtype != DRIVE_FIXED && dtype != DRIVE_REMOVABLE) return false;

        wchar_t fsName[32] = {};
        if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fsName, 32)) {
            std::lock_guard<std::mutex> lk(cooldownMutex_);
            failedCooldownUntilMs_[letter] = GetTickCount64() + 10000;
            return false;
        }
        if (_wcsicmp(fsName, L"NTFS") != 0) {
            std::lock_guard<std::mutex> lk(cooldownMutex_);
            failedCooldownUntilMs_[letter] = GetTickCount64() + 30000;
            return false;
        }

        auto eng = std::make_shared<fsbar::engine::NtfsVolumeEngine>(letter);
        {
            std::unique_lock lock(rwLock_);
            if (volumes_.find(letter) != volumes_.end()) return true;
            volumes_[letter] = eng;
        }

        std::lock_guard<std::mutex> lk(extThreadMutex_);
        if (extScanWorker_.joinable()) {
            if (!extScanBusy_.load()) {
                extScanWorker_.join();
            } else {
                std::unique_lock lock(rwLock_);
                auto it = volumes_.find(letter);
                if (it != volumes_.end() && it->second == eng) volumes_.erase(it);
                return false;
            }
        }
        extScanBusy_.store(true);
        activeScanLetter_.store(letter);
        HWND notifyHwnd = notifyHwnd_.load(std::memory_order_acquire);
        if (notifyHwnd && IsWindow(notifyHwnd)) PostMessageW(notifyHwnd, WM_APP_STATE_SYNC, 0, 0);

        extScanWorker_ = std::thread([this, eng, letter]() {
            for (int i = 0; i < 9 && !stopRequested_.load(); ++i) Sleep(50);
            if (stopRequested_.load()) {
                std::unique_lock lock(rwLock_);
                auto it = volumes_.find(letter);
                if (it != volumes_.end() && it->second == eng) volumes_.erase(it);
                activeScanLetter_.store(0);
                extScanBusy_.store(false);
                return;
            }
            BOOL bgMode = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
            if (!bgMode) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
            bool ok = eng->InitializeAndScan();
            if (bgMode) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);

            if (!ok) {
                {
                    std::lock_guard<std::mutex> clk(cooldownMutex_);
                    failedCooldownUntilMs_[letter] = GetTickCount64() + 10000;
                }
                std::unique_lock lock(rwLock_);
                auto it = volumes_.find(letter);
                if (it != volumes_.end() && it->second == eng) volumes_.erase(it);
            } else if (!eng->IsExternal() && !stopRequested_.load()) {
                eng->StartUsnWatcher();
                RegisterVolumeNotify(letter, eng->GetNotifyHandle());
            }
            activeScanLetter_.store(0);
            extScanBusy_.store(false);
            if (!stopRequested_.load()) {
                TrimProcessWorkingSet();
            }

            HWND hNotify = notifyHwnd_.load(std::memory_order_acquire);
            if (hNotify && IsWindow(hNotify)) {
                PostMessageW(hNotify, WM_APP_STATE_SYNC, 1, static_cast<LPARAM>(ok ? 0 : eng->GetLastWin32Error()));
            }
        });
        return true;
    }

    void RegisterVolumeNotify(wchar_t letter, HANDLE hVol) {
        HWND hwnd = notifyHwnd_.load(std::memory_order_acquire);
        if (!hwnd || !IsWindow(hwnd) || hVol == INVALID_HANDLE_VALUE || hVol == nullptr) return;
        DEV_BROADCAST_HANDLE dbh{};
        dbh.dbch_size       = sizeof(dbh);
        dbh.dbch_devicetype = DBT_DEVTYP_HANDLE;
        dbh.dbch_handle     = hVol;
        HDEVNOTIFY hNotify  = RegisterDeviceNotificationW(hwnd, &dbh, DEVICE_NOTIFY_WINDOW_HANDLE);
        if (hNotify) {
            std::lock_guard<std::mutex> lk(notifyMutex_);
            auto it = devNotifies_.find(letter);
            if (it != devNotifies_.end() && it->second) UnregisterDeviceNotification(it->second);
            devNotifies_[letter] = hNotify;
        }
    }

    void UnregisterVolumeNotify(wchar_t letter) {
        std::lock_guard<std::mutex> lk(notifyMutex_);
        auto it = devNotifies_.find(letter);
        if (it != devNotifies_.end()) {
            if (it->second) UnregisterDeviceNotification(it->second);
            devNotifies_.erase(it);
        }
    }

    void UnregisterAllNotifies() {
        std::lock_guard<std::mutex> lk(notifyMutex_);
        for (auto& [letter, h] : devNotifies_) {
            if (h) UnregisterDeviceNotification(h);
        }
        devNotifies_.clear();
    }

    mutable std::shared_mutex rwLock_;
    std::unordered_map<wchar_t, std::shared_ptr<fsbar::engine::NtfsVolumeEngine>> volumes_;
    std::atomic<bool> stopRequested_{ false };
    std::atomic<HWND> notifyHwnd_{ nullptr };
    std::thread scanWorker_;

    std::mutex extThreadMutex_;
    std::thread extScanWorker_;
    std::atomic<bool>    extScanBusy_{ false };
    std::atomic<wchar_t> activeScanLetter_{ 0 };
    std::mutex cooldownMutex_;
    std::unordered_map<wchar_t, uint64_t> failedCooldownUntilMs_;

    std::mutex notifyMutex_;
    std::unordered_map<wchar_t, HDEVNOTIFY> devNotifies_;
};

// ----------------------------------------------------------------------------
// 辅助函数
// ----------------------------------------------------------------------------
std::wstring FormatBytes(uint64_t bytes) {
    constexpr const wchar_t* kUnits[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double val = static_cast<double>(bytes);
    int unit = 0;
    while (val >= 1024.0 && unit < 4) { val /= 1024.0; ++unit; }
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(unit == 0 ? 0 : 1) << val << L" " << kUnits[unit];
    return oss.str();
}

std::wstring FormatFileTimeLocal(const FILETIME& ft) {
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) return L"-";
    std::wostringstream oss;
    oss << std::setfill(L'0')
        << std::setw(4) << st.wYear << L"-" << std::setw(2) << st.wMonth << L"-" << std::setw(2) << st.wDay
        << L" " << std::setw(2) << st.wHour << L":" << std::setw(2) << st.wMinute;
    return oss.str();
}

std::wstring GetTimestampForFile() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::wostringstream oss;
    oss << std::setfill(L'0')
        << std::setw(4) << st.wYear << std::setw(2) << st.wMonth << std::setw(2) << st.wDay
        << L"_" << std::setw(2) << st.wHour << std::setw(2) << st.wMinute << std::setw(2) << st.wSecond;
    return oss.str();
}

std::wstring GetTimestampReadable() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::wostringstream oss;
    oss << std::setfill(L'0')
        << std::setw(4) << st.wYear << L"-" << std::setw(2) << st.wMonth << L"-" << std::setw(2) << st.wDay
        << L" " << std::setw(2) << st.wHour << L":" << std::setw(2) << st.wMinute << L":" << std::setw(2) << st.wSecond
        << L"." << std::setw(3) << st.wMilliseconds;
    return oss.str();
}

bool QuerySystemDarkModeRegistry() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value == 0;
    }
    return false;
}

bool IsExplorerWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) <= 0) return false;
    return _wcsicmp(cls, L"CabinetWClass") == 0 || _wcsicmp(cls, L"ExploreWClass") == 0;
}

HWND ResolveExplorerRootWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return nullptr;
    if (IsExplorerWindow(hwnd)) return hwnd;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (root && IsExplorerWindow(root)) return root;
    HWND owner = GetWindow(root ? root : hwnd, GW_OWNER);
    if (owner && IsExplorerWindow(owner)) return owner;
    return nullptr;
}

HWND GetActiveExplorerTabHwnd(HWND explorerHwnd) {
    if (!explorerHwnd || !IsWindow(explorerHwnd)) return nullptr;
    return FindWindowExW(explorerHwnd, nullptr, L"ShellTabWindowClass", nullptr);
}

void CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        void* dst = GlobalLock(hMem);
        if (dst) {
            memcpy(dst, text.c_str(), bytes);
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        }
    }
    CloseClipboard();
}

// ----------------------------------------------------------------------------
// 选中项（文件或文件夹）详细属性
// ----------------------------------------------------------------------------
struct SelectedItemDetails {
    bool         valid       = false;
    bool         isDirectory = false;
    bool         sizeKnown   = false;
    std::wstring fullPath;
    std::wstring itemName;
    std::wstring typeName;
    std::wstring modifiedTime;
    std::wstring createdTime;
    std::wstring attrFlags;
    uint64_t     itemSize    = 0;
};

bool QuerySelectedItemDetails(const std::wstring& itemPath,
                              bool allowFile,
                              bool allowFolder,
                              SelectedItemDetails& outDetails) {
    outDetails = SelectedItemDetails{};
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(itemPath.c_str(), GetFileExInfoStandard, &fad)) return false;

    bool isDir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (isDir && !allowFolder) return false;
    if (!isDir && !allowFile)  return false;

    outDetails.valid       = true;
    outDetails.isDirectory = isDir;
    outDetails.fullPath    = itemPath;
    size_t slash = itemPath.find_last_of(L"\\/");
    outDetails.itemName = (slash == std::wstring::npos) ? itemPath : itemPath.substr(slash + 1);

    if (!isDir) {
        ULARGE_INTEGER sz{};
        sz.LowPart  = fad.nFileSizeLow;
        sz.HighPart = fad.nFileSizeHigh;
        outDetails.itemSize  = sz.QuadPart;
        outDetails.sizeKnown = true;
    }
    outDetails.modifiedTime = FormatFileTimeLocal(fad.ftLastWriteTime);
    outDetails.createdTime  = FormatFileTimeLocal(fad.ftCreationTime);

    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(itemPath.c_str(), fad.dwFileAttributes, &sfi, sizeof(sfi),
                       SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) {
        outDetails.typeName = sfi.szTypeName;
    } else {
        outDetails.typeName = isDir ? TrCur(UiStr::FolderWord) : TrCur(UiStr::FileWord);
    }

    std::wstring flags;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) flags += TrCur(UiStr::AttrReadOnly);
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)   flags += TrCur(UiStr::AttrHidden);
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)   flags += TrCur(UiStr::AttrSystem);
    if (!flags.empty() && flags.back() == L' ') flags.pop_back();
    outDetails.attrFlags = flags.empty() ? TrCur(UiStr::AttrNormal) : flags;
    return true;
}

bool GetExplorerTabContext(IShellWindows* pShellWindows,
                           HWND explorerHwnd,
                           HWND activeTabHwnd,
                           bool wantFileInfo,
                           bool wantFolderInfo,
                           std::wstring& outDirPath,
                           SelectedItemDetails& outSelectedItem) {
    outDirPath.clear();
    outSelectedItem = SelectedItemDetails{};
    if (!pShellWindows || !explorerHwnd) return false;

    long count = 0;
    if (FAILED(pShellWindows->get_Count(&count))) return false;

    for (long i = 0; i < count; ++i) {
        VARIANT vIdx{};
        vIdx.vt = VT_I4;
        vIdx.lVal = i;

        IDispatch* pDisp = nullptr;
        if (FAILED(pShellWindows->Item(vIdx, &pDisp)) || !pDisp) continue;

        IWebBrowserApp* pBrowser = nullptr;
        if (SUCCEEDED(pDisp->QueryInterface(IID_PPV_ARGS(&pBrowser))) && pBrowser) {
            SHANDLE_PTR hwndPtr = 0;
            if (SUCCEEDED(pBrowser->get_HWND(&hwndPtr)) && reinterpret_cast<HWND>(hwndPtr) == explorerHwnd) {
                bool isExactTab = (activeTabHwnd == nullptr);
                IShellBrowser* pMatchedSb = nullptr;

                IServiceProvider* pSp = nullptr;
                if (SUCCEEDED(pBrowser->QueryInterface(IID_PPV_ARGS(&pSp))) && pSp) {
                    IShellBrowser* pSb = nullptr;
                    if (SUCCEEDED(pSp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&pSb))) && pSb) {
                        HWND tabHwnd = nullptr;
                        if (activeTabHwnd == nullptr || (SUCCEEDED(pSb->GetWindow(&tabHwnd)) && tabHwnd == activeTabHwnd)) {
                            isExactTab = true;
                            pMatchedSb = pSb;
                            pMatchedSb->AddRef();
                        }
                        pSb->Release();
                    }
                    pSp->Release();
                }

                if (isExactTab) {
                    BSTR bstrUrl = nullptr;
                    bool hasLocalDir = false;
                    if (SUCCEEDED(pBrowser->get_LocationURL(&bstrUrl)) && bstrUrl) {
                        wchar_t localPath[MAX_PATH * 2] = {};
                        DWORD cch = ARRAYSIZE(localPath);
                        if (SUCCEEDED(PathCreateFromUrlW(bstrUrl, localPath, &cch, 0))) {
                            outDirPath = localPath;
                            hasLocalDir = true;
                        }
                        SysFreeString(bstrUrl);
                    }

                    if ((wantFileInfo || wantFolderInfo) && pMatchedSb) {
                        IShellView* pSv = nullptr;
                        if (SUCCEEDED(pMatchedSb->QueryActiveShellView(&pSv)) && pSv) {
                            IFolderView* pFv = nullptr;
                            if (SUCCEEDED(pSv->QueryInterface(IID_PPV_ARGS(&pFv))) && pFv) {
                                int selCount = 0;
                                if (SUCCEEDED(pFv->ItemCount(SVGIO_SELECTION, &selCount)) && selCount == 1) {
                                    IShellItemArray* pItems = nullptr;
                                    if (SUCCEEDED(pFv->Items(SVGIO_SELECTION, IID_PPV_ARGS(&pItems))) && pItems) {
                                        IShellItem* pItem = nullptr;
                                        if (SUCCEEDED(pItems->GetItemAt(0, &pItem)) && pItem) {
                                            PWSTR pszPath = nullptr;
                                            if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                                                QuerySelectedItemDetails(pszPath, wantFileInfo, wantFolderInfo, outSelectedItem);
                                                CoTaskMemFree(pszPath);
                                            }
                                            pItem->Release();
                                        }
                                        pItems->Release();
                                    }
                                }
                                pFv->Release();
                            }
                            pSv->Release();
                        }
                    }

                    if (pMatchedSb) pMatchedSb->Release();
                    pBrowser->Release();
                    pDisp->Release();
                    return hasLocalDir;
                }
            }
            pBrowser->Release();
        }
        pDisp->Release();
    }
    return false;
}

// ----------------------------------------------------------------------------
// 全局应用状态
// ----------------------------------------------------------------------------
struct BarSegment {
    Gdiplus::RectF rect;
    std::wstring   name;
    std::wstring   fullPath;
    uint64_t       size        = 0;
    float          ratio       = 0.0f;
    bool           isDirectory = false;
    bool           isOthers    = false;
    Gdiplus::Color color;
};

struct DirDataSnapshot {
    std::wstring                           currentPath;
    uint64_t                               dirTotalSize = 0;
    int                                    queryState   = 2;
    bool                                   isApprox     = false;
    std::vector<fsbar::engine::ChildEntry> entries;
    SelectedItemDetails                    selectedItem;
};

struct NetScanCacheEntry {
    std::wstring                           path;
    uint64_t                               totalSize  = 0;
    std::vector<fsbar::engine::ChildEntry> entries;
    bool                                   isApprox   = false;
    uint64_t                               cachedAtMs = 0;
};

struct BreadcrumbItem {
    std::wstring   label;
    std::wstring   fullPath;
    Gdiplus::RectF rect;
};

struct SubdirPopupState {
    HWND                                   hwnd         = nullptr;
    std::wstring                           dirPath;
    uint64_t                               totalSize    = 0;
    int                                    viewMode     = 0; // 0=子项, 1=类型, 2=扩展名, 3=大文件
    std::vector<fsbar::engine::ChildEntry> entries;
    std::vector<Gdiplus::RectF>            rowRects;
    std::vector<Gdiplus::RectF>            tabRects;
    std::vector<BreadcrumbItem>            crumbs;
    int                                    hoveredRow   = -1;
    int                                    hoveredTab   = -1;
    int                                    hoveredCrumb = -1;
};

struct AppState {
    HINSTANCE             hInstance       = nullptr;
    uint64_t              startTickMs     = 0;
    HANDLE                cleanExitEvent  = nullptr;
    HANDLE                sharedMemHandle = nullptr;
    SharedCrashBreadcrumb* sharedCrumb    = nullptr;

    EmbeddedVolumeManager volumes;
    StateIconManager      iconManager;
    ReusableBackBuffer    barBackBuffer;
    FontCache             fontCache;

    HWND                  hwndBar         = nullptr;
    HWND                  hwndTooltip     = nullptr;
    HWND                  hwndSettings    = nullptr;
    NOTIFYICONDATAW       nid{};

    std::shared_mutex     settingsMutex;
    UserSettings          settings;

    std::atomic<bool>     barEnabled{ true };
    std::atomic<bool>     running{ false };
    std::atomic<bool>     hasRecentError{ false };
    std::atomic<bool>     systemSuspended{ false };
    std::atomic<bool>     crashReportWritten{ false };
    std::atomic<bool>     cachedSysDark{ false };
    std::atomic<DWORD>    uiThreadId{ 0 };
    std::atomic<DWORD>    bgThreadId{ 0 };
    std::atomic<const wchar_t*> bgActivePhase{ L"Init" };
    std::atomic<uint64_t> bgLastTickMs{ 0 };
    std::atomic<int>      uiModalDepth{ 0 };
    std::atomic<UINT>     uiLastMsg{ 0 };
    std::atomic<const wchar_t*> uiActivePhase{ L"Idle" };
    std::atomic<uint64_t> uiPhaseStartMs{ 0 };
    std::atomic<uint64_t> lastUiHeartbeatMs{ 0 };
    std::atomic<uint64_t> lastWakeTickMs{ 0 };
    std::atomic<DWORD>    lastDiagWin32Err{ 0 };
    HWND                  lastBarAnchorHwnd = nullptr;
    HANDLE                wakeBgEvent     = nullptr;
    std::thread           dataThread;
    std::thread           watchdogThread;

    std::atomic<HWND>     targetExplorer{ nullptr };
    std::atomic<HWND>     targetTab{ nullptr };

    std::mutex            dataMutex;
    DirDataSnapshot       sharedData;

    std::mutex            eventLogMutex;
    std::deque<std::wstring> recentEvents;

    // 仅 UI 线程访问
    DirDataSnapshot       uiData;
    RECT                  lastBarRect{};
    bool                  barVisible      = false;
    bool                  tabTimerActive  = false;
    AppVisualState        currentVisual   = AppVisualState::Idle;
    struct QuickMenuEntry {
        UINT         id    = 0;
        std::wstring text;
        bool         isSep = false;
    };
    std::vector<QuickMenuEntry> activeQuickMenu;
    std::vector<BarSegment> segments;
    Gdiplus::RectF        leftLabelRect{};
    std::wstring          leftFullTooltip;
    std::wstring          lastTooltipText;
    std::atomic<bool>     nonNtfsScanBusy{ false };
    std::atomic<uint64_t> nonNtfsScanGen{ 0 };
    std::wstring          lastNonNtfsPath;
    std::vector<NetScanCacheEntry> netScanCache;
    std::atomic<int>      extDelayRemainSec{ 0 };
    UserSettings          settingsBeforeEdit{};
    bool                  populatingSettings = false;
    bool                  settingsSaved      = false;
    bool                  settingsModalOpen  = false;
    uint64_t              keepBarAliveUntilMs = 0;
    int                   settingsActiveTab  = 0;
    HFONT                 settingsUiFont     = nullptr;
    int                   hoveredIdx      = -2;

    // 设置窗口暂存状态与主题画刷
    COLORREF              editBgColor     = RGB(32, 34, 40);
    COLORREF              editTextColor   = RGB(240, 242, 245);
    COLORREF              editDirMono     = RGB(30, 136, 229);
    COLORREF              editFileMono    = RGB(235, 128, 36);
    int                   dragPropIndex   = -1;
    bool                  settingsIsDark  = false;
    HBRUSH                settingsBgBrush = nullptr;
    HBRUSH                settingsEdBrush = nullptr;

    SubdirPopupState      subdirPopup;

    HWINEVENTHOOK         hookLocation    = nullptr;
    HWINEVENTHOOK         hookForeground  = nullptr;
    HWINEVENTHOOK         hookTabSelect   = nullptr;
};

static AppState g_app;

struct ScopedUiModalGuard {
    ScopedUiModalGuard() {
        uint64_t nowMs = GetTickCount64();
        g_app.uiModalDepth.fetch_add(1, std::memory_order_relaxed);
        g_app.lastUiHeartbeatMs.store(nowMs, std::memory_order_relaxed);
        g_app.keepBarAliveUntilMs = std::max(g_app.keepBarAliveUntilMs, nowMs + 1200);
    }
    ~ScopedUiModalGuard() {
        uint64_t nowMs = GetTickCount64();
        g_app.lastUiHeartbeatMs.store(nowMs, std::memory_order_relaxed);
        g_app.keepBarAliveUntilMs = std::max(g_app.keepBarAliveUntilMs, nowMs + 1200);
        g_app.uiModalDepth.fetch_sub(1, std::memory_order_relaxed);
    }
};

struct ScopedSettingsModal {
    ScopedUiModalGuard uiGuard;
    ScopedSettingsModal()  { g_app.settingsModalOpen = true; }
    ~ScopedSettingsModal() { g_app.settingsModalOpen = false; }
};

struct ScopedUiPhase {
    const wchar_t* prevPhase;
    uint64_t       prevStartMs;
    explicit ScopedUiPhase(const wchar_t* phase)
        : prevPhase(g_app.uiActivePhase.load(std::memory_order_relaxed)),
          prevStartMs(g_app.uiPhaseStartMs.load(std::memory_order_relaxed)) {
        uint64_t nowMs = GetTickCount64();
        g_app.uiActivePhase.store(phase, std::memory_order_relaxed);
        g_app.uiPhaseStartMs.store(nowMs, std::memory_order_relaxed);
        if (g_app.sharedCrumb && phase) {
            wcsncpy_s(g_app.sharedCrumb->uiActivePhase, phase, _TRUNCATE);
            g_app.sharedCrumb->uiPhaseStartMs = nowMs;
        }
    }
    ~ScopedUiPhase() {
        g_app.uiActivePhase.store(prevPhase, std::memory_order_relaxed);
        g_app.uiPhaseStartMs.store(prevStartMs, std::memory_order_relaxed);
        if (g_app.sharedCrumb && prevPhase) {
            wcsncpy_s(g_app.sharedCrumb->uiActivePhase, prevPhase, _TRUNCATE);
            g_app.sharedCrumb->uiPhaseStartMs = prevStartMs;
        }
    }
};


void UpdateSharedBreadcrumbInRam(const std::wstring& latestEvent = L"", bool includeHeavyStats = false) {
    auto* c = g_app.sharedCrumb;
    if (!c) return;
    uint64_t nowMs = GetTickCount64();
    c->version            = 2;
    c->uptimeSec          = (nowMs >= g_app.startTickMs) ? ((nowMs - g_app.startTickMs) / 1000) : 0;
    c->lastUiHeartbeatMs  = g_app.lastUiHeartbeatMs.load(std::memory_order_relaxed);
    c->uiPhaseStartMs     = g_app.uiPhaseStartMs.load(std::memory_order_relaxed);
    c->bgLastTickMs       = g_app.bgLastTickMs.load(std::memory_order_relaxed);
    c->uiThreadId         = g_app.uiThreadId.load(std::memory_order_relaxed);
    c->bgThreadId         = g_app.bgThreadId.load(std::memory_order_relaxed);
    c->lastWin32Err       = g_app.lastDiagWin32Err.load(std::memory_order_relaxed);
    c->uiLastMsg          = g_app.uiLastMsg.load(std::memory_order_relaxed);
    c->visualState        = static_cast<int32_t>(g_app.currentVisual);
    c->barEnabled         = g_app.barEnabled.load(std::memory_order_relaxed) ? 1 : 0;
    c->barVisible         = g_app.barVisible ? 1 : 0;
    c->settingsOpen       = (g_app.hwndSettings && IsWindow(g_app.hwndSettings) && IsWindowVisible(g_app.hwndSettings)) ? 1 : 0;
    c->hasRecentError     = g_app.hasRecentError.load(std::memory_order_relaxed) ? 1 : 0;
    c->uiModalDepth       = g_app.uiModalDepth.load(std::memory_order_relaxed);
    c->systemSuspended    = g_app.systemSuspended.load(std::memory_order_relaxed) ? 1 : 0;
    c->uiLang             = g_uiLang.load(std::memory_order_relaxed);
    c->targetExplorerHwnd = reinterpret_cast<uintptr_t>(g_app.targetExplorer.load(std::memory_order_relaxed));
    c->targetTabHwnd      = reinterpret_cast<uintptr_t>(g_app.targetTab.load(std::memory_order_relaxed));
    c->lastBarAnchorHwnd  = reinterpret_cast<uintptr_t>(g_app.lastBarAnchorHwnd);

    const wchar_t* up = g_app.uiActivePhase.load(std::memory_order_relaxed);
    const wchar_t* bp = g_app.bgActivePhase.load(std::memory_order_relaxed);
    if (up) wcsncpy_s(c->uiActivePhase, up, _TRUNCATE);
    if (bp) wcsncpy_s(c->bgActivePhase, bp, _TRUNCATE);

    wcsncpy_s(c->lastTime, GetTimestampReadable().c_str(), _TRUNCATE);
    if (!latestEvent.empty()) {
        wcsncpy_s(c->lastEvent, latestEvent.c_str(), _TRUNCATE);
    }
    if (g_app.dataMutex.try_lock()) {
        c->dirTotalSize = g_app.sharedData.dirTotalSize;
        c->queryState   = g_app.sharedData.queryState;
        wcsncpy_s(c->currentPath, g_app.sharedData.currentPath.c_str(), _TRUNCATE);
        wcsncpy_s(c->selectedPath, g_app.sharedData.selectedItem.fullPath.c_str(), _TRUNCATE);
        g_app.dataMutex.unlock();
    }
    if (includeHeavyStats) {
        c->watchdogLastTickMs = nowMs;
        HANDLE hSelf = GetCurrentProcess();
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(hSelf, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            c->workingSetBytes = pmc.WorkingSetSize;
            c->privateBytes    = pmc.PrivateUsage;
        }
        c->gdiObjCount  = GetGuiResources(hSelf, GR_GDIOBJECTS);
        c->userObjCount = GetGuiResources(hSelf, GR_USEROBJECTS);
        std::wstring vs = g_app.volumes.GetDiagnosticVolumeSummary();
        wcsncpy_s(c->volumeSummary, vs.c_str(), _TRUNCATE);
    }
}

const wchar_t* VisualStateToCodeName(AppVisualState st) {
    switch (st) {
        case AppVisualState::Active:   return L"ACTIVE(0)";
        case AppVisualState::Scanning: return L"SCANNING(1)";
        case AppVisualState::Idle:     return L"IDLE(2)";
        case AppVisualState::FileProp: return L"FILE_PROP(3)";
        case AppVisualState::Error:    return L"ERROR(4)";
        default:                       return L"UNKNOWN";
    }
}

void PushDiagEvent(const std::wstring& msg) {
    std::wostringstream oss;
    oss << L"[" << GetTimestampReadable()
        << L"][TID=" << GetCurrentThreadId()
        << L"][ST=" << VisualStateToCodeName(g_app.currentVisual)
        << L"] " << msg;
    std::wstring line = oss.str();
    if (g_app.eventLogMutex.try_lock()) {
        g_app.recentEvents.push_back(line);
        if (g_app.recentEvents.size() > 200) g_app.recentEvents.pop_front();
        if (g_app.sharedCrumb) {
            uint32_t slot = g_app.sharedCrumb->ringWriteCount % static_cast<uint32_t>(kShmEventRingCap);
            wcsncpy_s(g_app.sharedCrumb->eventRing[slot], line.c_str(), _TRUNCATE);
            g_app.sharedCrumb->ringWriteCount++;
        }
        g_app.eventLogMutex.unlock();
    }
    UpdateSharedBreadcrumbInRam(msg);
}

void PushDiagCode(const wchar_t* tag, int code, const std::wstring& detail) {
    std::wostringstream oss;
    oss << L"[" << tag << L"] code=" << code;
    if (!detail.empty()) oss << L" | " << detail;
    PushDiagEvent(oss.str());
}

// ----------------------------------------------------------------------------
// 双保险崩溃/卡顿详细诊断系统（0 平时磁盘写入 + 共享内存外部守护）
// ----------------------------------------------------------------------------
const wchar_t* ExceptionCodeToName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      return L"ACCESS_VIOLATION (内存访问冲突)";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return L"ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:    return L"FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION:   return L"ILLEGAL_INSTRUCTION";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:    return L"INT_DIVIDE_BY_ZERO";
        case EXCEPTION_STACK_OVERFLOW:        return L"STACK_OVERFLOW (栈溢出)";
        case 0xC0000409:                      return L"STATUS_STACK_BUFFER_OVERRUN / FAST_FAIL";
        case 0xC000041D:                      return L"STATUS_FATAL_USER_CALLBACK_EXCEPTION";
        case 0xE06D7363:                      return L"C++ Unhandled Exception (MSVC)";
        case 0xCFFFFFFF:                      return L"STATUS_APPLICATION_HANG (无响应被系统/用户强制终止)";
        case 0xC0000374:                      return L"STATUS_HEAP_CORRUPTION (堆内存损坏)";
        case 0x40010004:                      return L"DBG_TERMINATE_PROCESS (外部强制结束进程)";
        case 0xC000013A:                      return L"STATUS_CONTROL_C_EXIT (系统关机/会话中止)";
        case 0x80000003:                      return L"STATUS_BREAKPOINT";
        default:                              return L"Abnormal Termination / Unknown Code";
    }
}

std::wstring GetWindowsVersionString() {
    HMODULE hNt = GetModuleHandleW(L"ntdll.dll");
    if (hNt) {
        using RtlGetVersion_t = LONG(WINAPI*)(OSVERSIONINFOW*);
        auto pRtl = reinterpret_cast<RtlGetVersion_t>(GetProcAddress(hNt, "RtlGetVersion"));
        if (pRtl) {
            OSVERSIONINFOW osvi{};
            osvi.dwOSVersionInfoSize = sizeof(osvi);
            if (pRtl(&osvi) == 0) {
                std::wostringstream oss;
                oss << L"Windows " << osvi.dwMajorVersion << L"." << osvi.dwMinorVersion
                    << L" (Build " << osvi.dwBuildNumber << L")";
                return oss.str();
            }
        }
    }
    return L"Windows (Unknown Build)";
}

std::wstring DescribeModuleAddress(void* addr) {
    if (!addr) return L"0x0";
    std::wostringstream oss;
    oss << L"0x" << std::hex << reinterpret_cast<uintptr_t>(addr) << std::dec;
    HMODULE hMod = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr), &hMod) && hMod) {
        wchar_t modPath[MAX_PATH] = {};
        if (GetModuleFileNameW(hMod, modPath, MAX_PATH) > 0) {
            std::wstring mp(modPath);
            size_t slash = mp.find_last_of(L"\\/");
            std::wstring modName = (slash == std::wstring::npos) ? mp : mp.substr(slash + 1);
            uintptr_t rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(hMod);
            oss << L" (" << modName << L"+0x" << std::hex << rva << std::dec << L")";
        }
    }
    return oss.str();
}

std::wstring CaptureRemoteThreadRip(DWORD tid) {
    if (tid == 0 || tid == GetCurrentThreadId()) return L"(同当前线程)";
    HANDLE hThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, tid);
    if (!hThread) return L"(OpenThread 失败)";
    void* ip = nullptr;
    bool ok = false;
    if (SuspendThread(hThread) != static_cast<DWORD>(-1)) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(hThread, &ctx)) {
#if defined(_M_AMD64)
            ip = reinterpret_cast<void*>(ctx.Rip);
#elif defined(_M_ARM64)
            ip = reinterpret_cast<void*>(ctx.Pc);
#else
            ip = reinterpret_cast<void*>(ctx.Eip);
#endif
            ok = true;
        }
        ResumeThread(hThread);
    }
    CloseHandle(hThread);
    return ok ? DescribeModuleAddress(ip) : L"(GetThreadContext 失败)";
}

std::wstring WriteDiagnosticReport(const wchar_t* kind, DWORD exceptionCode = 0, void* faultAddr = nullptr) {
    std::wstring dir = GetLogsDir();
    std::wstring filePath = dir + L"\\" + kind + L"_" + GetTimestampForFile() + L".txt";

    std::wstring curPath, curSel;
    int curState = -1;
    uint64_t curTotal = 0;
    if (g_app.dataMutex.try_lock()) {
        curPath  = g_app.sharedData.currentPath;
        curSel   = g_app.sharedData.selectedItem.fullPath;
        curState = g_app.sharedData.queryState;
        curTotal = g_app.sharedData.dirTotalSize;
        g_app.dataMutex.unlock();
    }

    MEMORYSTATUSEX memStat{ sizeof(memStat) };
    GlobalMemoryStatusEx(&memStat);
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    uint64_t uptimeSec = (GetTickCount64() - g_app.startTickMs) / 1000;

    std::wostringstream oss;
    oss << L"============================================================\r\n"
        << L"FolderSizeBar 诊断报告\r\n"
        << L"============================================================\r\n"
        << L"报告类型:   " << kind << L"\r\n"
        << L"生成时间:   " << GetTimestampReadable() << L"\r\n"
        << L"运行时长:   " << uptimeSec << L" 秒\r\n"
        << L"操作系统:   " << GetWindowsVersionString() << L"\r\n"
        << L"CPU 核心数: " << sysInfo.dwNumberOfProcessors
        << L" | 内存占用: " << memStat.dwMemoryLoad << L"% ("
        << FormatBytes(memStat.ullTotalPhys - memStat.ullAvailPhys) << L" / "
        << FormatBytes(memStat.ullTotalPhys) << L")\r\n"
        << L"进程 PID:   " << GetCurrentProcessId() << L" | 触发线程 TID: " << GetCurrentThreadId() << L"\r\n\r\n";

    if (exceptionCode != 0) {
        oss << L"[异常详情]\r\n"
            << L"异常代码:   0x" << std::hex << exceptionCode << std::dec
            << L" (" << ExceptionCodeToName(exceptionCode) << L")\r\n"
            << L"故障地址:   " << DescribeModuleAddress(faultAddr) << L"\r\n\r\n";
    }

    uint64_t nowDiagMs = GetTickCount64();
    uint64_t lastHbDiag = g_app.lastUiHeartbeatMs.load();
    uint64_t hbLagMs = (lastHbDiag > 0 && nowDiagMs >= lastHbDiag) ? (nowDiagMs - lastHbDiag) : 0;
    DWORD uiTid = g_app.uiThreadId.load(std::memory_order_relaxed);
    const wchar_t* uiPhase = g_app.uiActivePhase.load(std::memory_order_relaxed);
    uint64_t phaseStart = g_app.uiPhaseStartMs.load(std::memory_order_relaxed);
    uint64_t phaseElapsed = (phaseStart > 0 && nowDiagMs >= phaseStart) ? (nowDiagMs - phaseStart) : 0;
    UINT lastUiMsg = g_app.uiLastMsg.load(std::memory_order_relaxed);
    int modalDepth = g_app.uiModalDepth.load(std::memory_order_relaxed);

    oss << L"[运行状态与诊断代码]\r\n"
        << L"视觉/托盘状态码:     " << VisualStateToCodeName(g_app.currentVisual) << L"\r\n"
        << L"异常标志 hasError:   " << (g_app.hasRecentError.load() ? L"1 (ACTIVE_ERROR)" : L"0 (NORMAL)")
        << L" | 最近 Win32 错误码: " << g_app.lastDiagWin32Err.load() << L"\r\n"
        << L"UI 心跳延迟(ms):     " << hbLagMs << L" ms | 模态嵌套深度: " << modalDepth << L"\r\n"
        << L"UI 线程与卡顿阶段:   TID=" << uiTid
        << L" | Phase=" << (uiPhase ? uiPhase : L"Unknown")
        << L" (" << phaseElapsed << L" ms) | LastMsg=0x" << std::hex << lastUiMsg << std::dec << L"\r\n"
        << L"空间条状态:          enabled=" << (g_app.barEnabled.load() ? 1 : 0)
        << L", visible=" << (g_app.barVisible ? 1 : 0)
        << L", settingsOpen=" << ((g_app.hwndSettings && IsWindow(g_app.hwndSettings) && IsWindowVisible(g_app.hwndSettings)) ? 1 : 0)
        << L", uiLang=" << g_uiLang.load(std::memory_order_relaxed) << L"\r\n"
        << L"卷引擎索引状态:      " << g_app.volumes.GetDiagnosticVolumeSummary() << L"\r\n\r\n"
        << L"[当前窗口与目录快照]\r\n"
        << L"目标资源管理器 HWND: 0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.targetExplorer.load()) << std::dec << L"\r\n"
        << L"目标活动标签页 HWND: 0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.targetTab.load()) << std::dec << L"\r\n"
        << L"上次吸附宿主 HWND:   0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.lastBarAnchorHwnd) << std::dec << L"\r\n"
        << L"当前目录路径:        " << (curPath.empty() ? L"(无)" : curPath) << L"\r\n"
        << L"当前选中项路径:      " << (curSel.empty() ? L"(无)" : curSel) << L"\r\n"
        << L"查询状态码:          " << curState << L" | 目录统计大小: " << FormatBytes(curTotal) << L"\r\n\r\n";

    if (uiTid != 0 && uiTid != GetCurrentThreadId()) {
        std::wstring uiRip = CaptureRemoteThreadRip(uiTid);
        if (g_app.sharedCrumb) {
            wcsncpy_s(g_app.sharedCrumb->lastStallUiRip, uiRip.c_str(), _TRUNCATE);
        }
        oss << L"[目标 UI 线程卡顿现场 (Live UI Thread Snapshot)]\r\n"
            << L"  UI TID=" << uiTid << L" | 当前指令地址(RIP): " << uiRip << L"\r\n\r\n";
    }
    oss << L"[当前线程调用栈 (Stack Backtrace)]\r\n";
    void* frames[24] = {};
    USHORT captured = CaptureStackBackTrace(0, 24, frames, nullptr);
    for (USHORT i = 0; i < captured; ++i) {
        oss << L"  #" << std::setw(2) << i << L" " << DescribeModuleAddress(frames[i]) << L"\r\n";
    }

    oss << L"\r\n[最近运行事件日志]\r\n";
    if (g_app.eventLogMutex.try_lock()) {
        for (const auto& ev : g_app.recentEvents) oss << L"  " << ev << L"\r\n";
        g_app.eventLogMutex.unlock();
    }

    WriteUtf8FileRaw(filePath, oss.str());
    return filePath;
}

void WriteCrashDumpAndReport(EXCEPTION_POINTERS* ep, const wchar_t* tag) {
    if (g_app.crashReportWritten.exchange(true)) return;
    g_app.hasRecentError.store(true);
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    WriteDiagnosticReport(tag, code, addr);

    HMODULE hDbg = LoadLibraryW(L"dbghelp.dll");
    if (hDbg) {
        using MiniDumpWriteDump_t = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, DWORD, void*, void*, void*);
        auto pDump = reinterpret_cast<MiniDumpWriteDump_t>(GetProcAddress(hDbg, "MiniDumpWriteDump"));
        if (pDump) {
            std::wstring dmpPath = GetLogsDir() + L"\\CrashDump_" + GetTimestampForFile() + L".dmp";
            HANDLE hFile = CreateFileW(dmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                struct MINIDUMP_EX_INFO {
                    DWORD ThreadId;
                    EXCEPTION_POINTERS* ExceptionPointers;
                    BOOL ClientPointers;
                } mei{ GetCurrentThreadId(), ep, FALSE };
                pDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, 0, &mei, nullptr, nullptr);
                CloseHandle(hFile);
            }
        }
        FreeLibrary(hDbg);
    }
}

LONG WINAPI VectoredCrashHandler(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION ||
        code == EXCEPTION_STACK_OVERFLOW ||
        code == EXCEPTION_ILLEGAL_INSTRUCTION ||
        code == EXCEPTION_INT_DIVIDE_BY_ZERO ||
        code == EXCEPTION_IN_PAGE_ERROR ||
        code == 0xC0000409 ||
        code == 0xC000041D) {
        WriteCrashDumpAndReport(ep, L"CrashReport_VEH");
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI CrashExceptionHandler(EXCEPTION_POINTERS* ep) {
    WriteCrashDumpAndReport(ep, L"CrashReport_SEH");
    return EXCEPTION_EXECUTE_HANDLER;
}

void AppTerminateHandler() {
    if (!g_app.crashReportWritten.exchange(true)) WriteDiagnosticReport(L"CrashReport_Terminate", 0xE06D7363, nullptr);
    std::abort();
}

void AppInvalidParamHandler(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
    if (!g_app.crashReportWritten.exchange(true)) WriteDiagnosticReport(L"CrashReport_InvalidParam", STATUS_INVALID_PARAMETER, nullptr);
    std::abort();
}

void AppPureCallHandler() {
    if (!g_app.crashReportWritten.exchange(true)) WriteDiagnosticReport(L"CrashReport_PureCall", 0xE0000001, nullptr);
    std::abort();
}

std::wstring DescribeExternalProcessAddress(HANDLE hProc, void* addr) {
    if (!addr) return L"0x0";
    std::wostringstream oss;
    oss << L"0x" << std::hex << reinterpret_cast<uintptr_t>(addr) << std::dec;
    if (!hProc) return oss.str();
    HMODULE mods[256] = {};
    DWORD needed = 0;
    if (EnumProcessModules(hProc, mods, sizeof(mods), &needed)) {
        DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), ARRAYSIZE(mods));
        uintptr_t target = reinterpret_cast<uintptr_t>(addr);
        for (DWORD i = 0; i < count; ++i) {
            MODULEINFO mi{};
            if (GetModuleInformation(hProc, mods[i], &mi, sizeof(mi))) {
                uintptr_t base = reinterpret_cast<uintptr_t>(mi.lpBaseOfDll);
                if (target >= base && target < base + mi.SizeOfImage) {
                    wchar_t modName[MAX_PATH] = {};
                    if (GetModuleBaseNameW(hProc, mods[i], modName, MAX_PATH) > 0) {
                        oss << L" (" << modName << L"+0x" << std::hex << (target - base) << std::dec << L")";
                    }
                    break;
                }
            }
        }
    }
    return oss.str();
}

std::wstring CaptureExternalThreadRip(HANDLE hProc, DWORD tid) {
    if (tid == 0) return L"(未知 TID)";
    HANDLE hThread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, tid);
    if (!hThread) return L"(OpenThread 失败)";
    void* ip = nullptr;
    bool ok = false;
    if (SuspendThread(hThread) != static_cast<DWORD>(-1)) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(hThread, &ctx)) {
#if defined(_M_AMD64)
            ip = reinterpret_cast<void*>(ctx.Rip);
#elif defined(_M_ARM64)
            ip = reinterpret_cast<void*>(ctx.Pc);
#else
            ip = reinterpret_cast<void*>(ctx.Eip);
#endif
            ok = true;
        }
        ResumeThread(hThread);
    }
    CloseHandle(hThread);
    return ok ? DescribeExternalProcessAddress(hProc, ip) : L"(GetThreadContext 失败)";
}

std::wstring WriteExternalMiniDump(HANDLE hProc, DWORD pid, const wchar_t* prefix) {
    HMODULE hDbg = LoadLibraryW(L"dbghelp.dll");
    if (!hDbg) return L"";
    using MiniDumpWriteDump_t = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, DWORD, void*, void*, void*);
    auto pDump = reinterpret_cast<MiniDumpWriteDump_t>(GetProcAddress(hDbg, "MiniDumpWriteDump"));
    std::wstring dmpPath;
    if (pDump) {
        dmpPath = GetLogsDir() + L"\\" + prefix + L"_" + GetTimestampForFile() + L".dmp";
        HANDLE hFile = CreateFileW(dmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            if (!pDump(hProc, pid, hFile, 0, nullptr, nullptr, nullptr)) {
                dmpPath.clear();
            }
            CloseHandle(hFile);
        } else {
            dmpPath.clear();
        }
    }
    FreeLibrary(hDbg);
    return dmpPath;
}

void AppendBreadcrumbDetails(std::wostringstream& oss, const SharedCrashBreadcrumb& c, uint64_t nowMs) {
    uint64_t uiLag = (c.lastUiHeartbeatMs > 0 && nowMs >= c.lastUiHeartbeatMs) ? (nowMs - c.lastUiHeartbeatMs) : 0;
    uint64_t phLag = (c.uiPhaseStartMs > 0 && nowMs >= c.uiPhaseStartMs) ? (nowMs - c.uiPhaseStartMs) : 0;
    uint64_t bgLag = (c.bgLastTickMs > 0 && nowMs >= c.bgLastTickMs) ? (nowMs - c.bgLastTickMs) : 0;
    uint64_t wdLag = (c.watchdogLastTickMs > 0 && nowMs >= c.watchdogLastTickMs) ? (nowMs - c.watchdogLastTickMs) : 0;

    oss << L"[崩溃/卡顿前完整状态快照 (黑匣子共享内存)]\r\n"
        << L"最后心跳时间:   " << (c.lastTime[0] ? c.lastTime : L"(无)") << L" | 运行时长: " << c.uptimeSec << L" 秒\r\n"
        << L"进程内存与句柄: WorkingSet=" << FormatBytes(c.workingSetBytes)
        << L" | Private=" << FormatBytes(c.privateBytes)
        << L" | GDI=" << c.gdiObjCount << L" | USER=" << c.userObjCount << L"\r\n"
        << L"视觉/异常状态:  state=" << VisualStateToCodeName(static_cast<AppVisualState>(c.visualState))
        << L" | hasError=" << c.hasRecentError << L" | Win32Err=" << c.lastWin32Err << L"\r\n"
        << L"空间条标志:     enabled=" << c.barEnabled << L", visible=" << c.barVisible
        << L", settingsOpen=" << c.settingsOpen << L", modalDepth=" << c.uiModalDepth
        << L", suspended=" << c.systemSuspended << L", uiLang=" << c.uiLang << L"\r\n"
        << L"UI 主线程状态:  TID=" << c.uiThreadId
        << L" | 心跳延迟=" << uiLag << L" ms"
        << L" | 阶段=" << (c.uiActivePhase[0] ? c.uiActivePhase : L"(无)") << L" (" << phLag << L" ms)"
        << L" | LastMsg=0x" << std::hex << c.uiLastMsg << std::dec << L"\r\n"
        << L"后台数据线程:   TID=" << c.bgThreadId
        << L" | 阶段=" << (c.bgActivePhase[0] ? c.bgActivePhase : L"(无)")
        << L" | 距上次活跃=" << bgLag << L" ms\r\n"
        << L"看门狗线程:     距上次心跳=" << wdLag << L" ms\r\n"
        << L"窗口句柄快照:   Explorer=0x" << std::hex << c.targetExplorerHwnd
        << L" | Tab=0x" << c.targetTabHwnd
        << L" | Anchor=0x" << c.lastBarAnchorHwnd << std::dec << L"\r\n"
        << L"当前目录路径:   " << (c.currentPath[0] ? c.currentPath : L"(无)") << L"\r\n"
        << L"当前选中项:     " << (c.selectedPath[0] ? c.selectedPath : L"(无)") << L"\r\n"
        << L"查询状态码:     " << c.queryState << L" | 目录大小: " << FormatBytes(c.dirTotalSize) << L"\r\n"
        << L"卷引擎状态:     " << (c.volumeSummary[0] ? c.volumeSummary : L"(无)") << L"\r\n";
    if (c.lastStallUiRip[0]) {
        oss << L"最近卡顿 UI RIP: " << c.lastStallUiRip << L"\r\n";
    }
    oss << L"最后一条事件:   " << (c.lastEvent[0] ? c.lastEvent : L"(无)") << L"\r\n\r\n";

    oss << L"[崩溃前最近事件时间线 (共享内存环形缓冲)]\r\n";
    uint32_t total = c.ringWriteCount;
    uint32_t count = std::min<uint32_t>(total, static_cast<uint32_t>(kShmEventRingCap));
    uint32_t start = (total >= count) ? (total - count) : 0;
    for (uint32_t i = start; i < total; ++i) {
        const wchar_t* ev = c.eventRing[i % static_cast<uint32_t>(kShmEventRingCap)];
        if (ev[0]) oss << L"  " << ev << L"\r\n";
    }
}

// 进程外守护模式 (--crash-monitor <parentPid>)：平时 ~0% CPU、0 磁盘写入；主进程卡死 >= 12s 时抢先抓活体现场与 Dump，异常退出时输出完整黑匣子报告
int RunCrashMonitorGuardian(DWORD parentPid) {
    HANDLE hParent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, parentPid);
    if (!hParent) {
        hParent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parentPid);
    }
    if (!hParent) return 0;

    std::wstring shmName = L"Local\\FolderSizeBar_State_" + std::to_wstring(parentPid);
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, shmName.c_str());
    const SharedCrashBreadcrumb* pCrumb = hMap
        ? static_cast<const SharedCrashBreadcrumb*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(SharedCrashBreadcrumb)))
        : nullptr;

    std::wstring cleanEvName = L"Local\\FolderSizeBar_CleanExit_" + std::to_wstring(parentPid);
    std::wstring preExitUiRip, preExitBgRip, preExitDumpPath;
    bool hangCaptured = false;
    uint64_t prevWaitMs = GetTickCount64();

    while (true) {
        DWORD wr = WaitForSingleObject(hParent, 3000);
        if (wr == WAIT_OBJECT_0) break;
        if (wr != WAIT_TIMEOUT) break;

        uint64_t nowMs = GetTickCount64();
        bool wakeJump = (nowMs > prevWaitMs && (nowMs - prevWaitMs) > 6000);
        prevWaitMs = nowMs;
        if (wakeJump || !pCrumb || pCrumb->version < 2) continue;

        uint64_t lastHb = pCrumb->lastUiHeartbeatMs;
        bool isStalled = (lastHb > 0 && nowMs > lastHb && (nowMs - lastHb) >= 12000 &&
                          pCrumb->uiModalDepth == 0 && pCrumb->systemSuspended == 0);
        if (isStalled && !hangCaptured) {
            hangCaptured = true;
            preExitUiRip = CaptureExternalThreadRip(hParent, pCrumb->uiThreadId);
            preExitBgRip = CaptureExternalThreadRip(hParent, pCrumb->bgThreadId);
            preExitDumpPath = WriteExternalMiniDump(hParent, parentPid, L"GuardianHangDump");

            SharedCrashBreadcrumb snap = *pCrumb;
            MEMORYSTATUSEX memStat{ sizeof(memStat) };
            GlobalMemoryStatusEx(&memStat);
            std::wostringstream hoss;
            hoss << L"============================================================\r\n"
                 << L"FolderSizeBar 进程外活体卡死捕获报告 (>= 12s)\r\n"
                 << L"============================================================\r\n"
                 << L"捕获时间:     " << GetTimestampReadable() << L"\r\n"
                 << L"目标进程 PID: " << parentPid << L"\r\n"
                 << L"操作系统:     " << GetWindowsVersionString() << L"\r\n"
                 << L"系统内存占用: " << memStat.dwMemoryLoad << L"%\r\n"
                 << L"活体 UI RIP:  " << preExitUiRip << L"\r\n"
                 << L"活体 BG RIP:  " << preExitBgRip << L"\r\n"
                 << L"活体 Dump:    " << (preExitDumpPath.empty() ? L"(未生成)" : preExitDumpPath) << L"\r\n\r\n";
            AppendBreadcrumbDetails(hoss, snap, nowMs);
            std::wstring hangPath = GetLogsDir() + L"\\GuardianHangReport_" + GetTimestampForFile() + L".txt";
            WriteUtf8FileRaw(hangPath, hoss.str());
        } else if (!isStalled) {
            hangCaptured = false;
        }
    }

    DWORD exitCode = 0;
    GetExitCodeProcess(hParent, &exitCode);
    CloseHandle(hParent);

    bool cleanExit = false;
    HANDLE hEv = OpenEventW(SYNCHRONIZE, FALSE, cleanEvName.c_str());
    if (hEv) {
        if (WaitForSingleObject(hEv, 0) == WAIT_OBJECT_0) cleanExit = true;
        CloseHandle(hEv);
    }

    if (!cleanExit) {
        MEMORYSTATUSEX memStat{ sizeof(memStat) };
        GlobalMemoryStatusEx(&memStat);

        std::wostringstream oss;
        oss << L"============================================================\r\n"
            << L"FolderSizeBar 崩溃守护报告 (完整黑匣子版)\r\n"
            << L"============================================================\r\n"
            << L"捕获时间:     " << GetTimestampReadable() << L"\r\n"
            << L"崩溃进程 PID: " << parentPid << L"\r\n"
            << L"进程退出码:   0x" << std::hex << exitCode << std::dec
            << L" (" << ExceptionCodeToName(exitCode) << L")\r\n"
            << L"操作系统:     " << GetWindowsVersionString() << L"\r\n"
            << L"系统内存占用: " << memStat.dwMemoryLoad << L"% ("
            << FormatBytes(memStat.ullTotalPhys - memStat.ullAvailPhys) << L" / "
            << FormatBytes(memStat.ullTotalPhys) << L")\r\n";
        if (!preExitUiRip.empty() || !preExitDumpPath.empty()) {
            oss << L"退出前捕获 UI RIP: " << (preExitUiRip.empty() ? L"(无)" : preExitUiRip) << L"\r\n"
                << L"退出前捕获 BG RIP: " << (preExitBgRip.empty() ? L"(无)" : preExitBgRip) << L"\r\n"
                << L"退出前活体 Dump:   " << (preExitDumpPath.empty() ? L"(无)" : preExitDumpPath) << L"\r\n";
        }
        oss << L"\r\n";

        if (pCrumb) {
            SharedCrashBreadcrumb snap = *pCrumb;
            AppendBreadcrumbDetails(oss, snap, GetTickCount64());
        }
        std::wstring reportPath = GetLogsDir() + L"\\CrashReport_Guardian_" + GetTimestampForFile() + L".txt";
        WriteUtf8FileRaw(reportPath, oss.str());
    }

    if (pCrumb) UnmapViewOfFile(pCrumb);
    if (hMap) CloseHandle(hMap);
    return 0;
}

void SpawnCrashMonitorGuardian() {
    DWORD pid = GetCurrentProcessId();
    std::wstring cleanEvName = L"Local\\FolderSizeBar_CleanExit_" + std::to_wstring(pid);
    g_app.cleanExitEvent = CreateEventW(nullptr, TRUE, FALSE, cleanEvName.c_str());

    std::wstring shmName = L"Local\\FolderSizeBar_State_" + std::to_wstring(pid);
    g_app.sharedMemHandle = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedCrashBreadcrumb), shmName.c_str());
    if (g_app.sharedMemHandle) {
        g_app.sharedCrumb = static_cast<SharedCrashBreadcrumb*>(
            MapViewOfFile(g_app.sharedMemHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedCrashBreadcrumb)));
        if (g_app.sharedCrumb) {
            ZeroMemory(g_app.sharedCrumb, sizeof(SharedCrashBreadcrumb));
            UpdateSharedBreadcrumbInRam(L"启动完成");
        }
    }

    std::wstring cmd = L"\"" + GetExePath() + L"\" --crash-monitor " + std::to_wstring(pid);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void WatchdogLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    bool reportedCurrentHang = false;
    uint64_t prevLoopMs = GetTickCount64();
    while (g_app.running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        if (!g_app.running.load()) break;

        uint64_t nowMs = GetTickCount64();
        UpdateSharedBreadcrumbInRam(L"", true);
        // 检测休眠/现代待机时钟跳变，或 UI 正处于右键菜单/系统对话框等合法模态循环中，重置心跳避免误报红灯
        if (g_app.systemSuspended.load() ||
            g_app.uiModalDepth.load(std::memory_order_relaxed) > 0 ||
            (nowMs > prevLoopMs && (nowMs - prevLoopMs) > 4000)) {
            g_app.lastUiHeartbeatMs.store(nowMs);
            prevLoopMs = nowMs;
            continue;
        }
        prevLoopMs = nowMs;

        uint64_t lastHb = g_app.lastUiHeartbeatMs.load();
        if (lastHb > 0 && nowMs > lastHb && (nowMs - lastHb) >= 5000) {
            if (!reportedCurrentHang) {
                g_app.hasRecentError.store(true);
                PushDiagCode(L"WATCHDOG_STALL", static_cast<int>(nowMs - lastHb), L"UI heartbeat stalled >= 5000ms");
                WriteDiagnosticReport(L"HangReport_5s");
                if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                    PostMessageW(g_app.hwndBar, WM_APP_STATE_SYNC, 0, 0);
                }
                reportedCurrentHang = true;
            }
        } else {
            if (reportedCurrentHang || g_app.hasRecentError.load()) {
                reportedCurrentHang = false;
                if (g_app.hasRecentError.exchange(false)) {
                    PushDiagCode(L"STATE_RECOVERED", 0, L"UI heartbeat normal, cleared Error state");
                    if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                        PostMessageW(g_app.hwndBar, WM_APP_STATE_SYNC, 0, 0);
                    }
                }
            }
        }
    }
}

// ----------------------------------------------------------------------------
// 状态计算、托盘图标与窗口图标同步
// ----------------------------------------------------------------------------
AppVisualState ComputeCurrentVisualState(const UserSettings& cfg, const DirDataSnapshot& data) {
    if (g_app.hasRecentError.load()) return AppVisualState::Error;
    if (g_app.volumes.IsAnyScanInProgress()) return AppVisualState::Scanning;
    if (!g_app.barEnabled.load() || !g_app.barVisible || !g_app.hwndBar || !IsWindowVisible(g_app.hwndBar)) return AppVisualState::Idle;
    if (data.selectedItem.valid) {
        if ((!data.selectedItem.isDirectory && cfg.showSelectedFileInfo) ||
            (data.selectedItem.isDirectory && cfg.showSelectedFolderInfo)) {
            return AppVisualState::FileProp;
        }
    }
    if (data.queryState == 1) return AppVisualState::Scanning;
    if (data.queryState == 0) return AppVisualState::Active;
    return AppVisualState::Idle;
}

void ApplyAppWindowIcons() {
    HICON hAppIcon = g_app.iconManager.GetAppWindowIcon();
    if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
        SendMessageW(g_app.hwndBar, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hAppIcon));
        SendMessageW(g_app.hwndBar, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hAppIcon));
    }
    if (g_app.hwndSettings && IsWindow(g_app.hwndSettings)) {
        SendMessageW(g_app.hwndSettings, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hAppIcon));
        SendMessageW(g_app.hwndSettings, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hAppIcon));
    }
}

void RefreshTrayIconForState(AppVisualState st, bool forceUpdate = false) {
    if (!g_app.hwndBar) return;
    if (!forceUpdate && st == g_app.currentVisual) return;
    AppVisualState prev = g_app.currentVisual;
    g_app.currentVisual = st;
    if (prev != st) {
        std::wostringstream oss;
        oss << VisualStateToCodeName(prev) << L" -> " << VisualStateToCodeName(st)
            << L" (queryState=" << g_app.uiData.queryState
            << L", barVis=" << (g_app.barVisible ? 1 : 0) << L")";
        PushDiagCode(L"STATE_CHANGE", static_cast<int>(st), oss.str());
    }
    g_app.nid.hIcon = g_app.iconManager.GetTrayIcon(st);
    const wchar_t* stateTip = TrCur(UiStr::TrayIdle);
    switch (st) {
        case AppVisualState::Active:   stateTip = TrCur(UiStr::TrayActive); break;
        case AppVisualState::Scanning: stateTip = TrCur(UiStr::TrayScanning); break;
        case AppVisualState::Idle:     stateTip = TrCur(UiStr::TrayIdle); break;
        case AppVisualState::FileProp: stateTip = TrCur(UiStr::TrayFileProp); break;
        case AppVisualState::Error:    stateTip = TrCur(UiStr::TrayError); break;
    }
    wcscpy_s(g_app.nid.szTip, stateTip);
    Shell_NotifyIconW(NIM_MODIFY, &g_app.nid);
}

void SyncVisualStateAndTrayIcon(bool forceUpdate = false) {
    UserSettings cfg{};
    { std::shared_lock lock(g_app.settingsMutex); cfg = g_app.settings; }
    AppVisualState st = ComputeCurrentVisualState(cfg, g_app.uiData);
    RefreshTrayIconForState(st, forceUpdate);
}

// ----------------------------------------------------------------------------
// 中英文分字体测量与绘制引擎（零多余对象创建）
// ----------------------------------------------------------------------------
struct TextRun {
    bool         isAscii;
    std::wstring text;
};

std::vector<TextRun> SplitCnEnRuns(const std::wstring& text) {
    std::vector<TextRun> runs;
    runs.reserve(8);
    for (wchar_t ch : text) {
        bool ascii = (ch < 0x0080);
        if (runs.empty() || runs.back().isAscii != ascii) {
            runs.push_back({ ascii, std::wstring(1, ch) });
        } else {
            runs.back().text.push_back(ch);
        }
    }
    return runs;
}

Gdiplus::SizeF MeasureMixedFont(Gdiplus::Graphics& g,
                                const std::wstring& text,
                                const Gdiplus::Font& fontCN,
                                const Gdiplus::Font& fontEN) {
    if (text.empty()) return Gdiplus::SizeF(0.0f, 0.0f);
    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);

    float totalW = 0.0f, maxH = 0.0f;
    for (const auto& run : SplitCnEnRuns(text)) {
        const Gdiplus::Font& f = run.isAscii ? fontEN : fontCN;
        Gdiplus::RectF box{};
        g.MeasureString(run.text.c_str(), -1, &f, Gdiplus::PointF(0, 0), &sf, &box);
        totalW += box.Width;
        maxH = std::max(maxH, box.Height);
    }
    return Gdiplus::SizeF(totalW, maxH);
}

void DrawMixedFontString(Gdiplus::Graphics& g,
                         const std::wstring& text,
                         const Gdiplus::Font& fontCN,
                         const Gdiplus::Font& fontEN,
                         const Gdiplus::RectF& rect,
                         const Gdiplus::Brush& brush,
                         bool centerAlign = false) {
    if (text.empty() || rect.Width <= 4.0f) return;

    Gdiplus::StringFormat sf(Gdiplus::StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces | Gdiplus::StringFormatFlagsNoWrap);

    Gdiplus::SizeF fullSz = MeasureMixedFont(g, text, fontCN, fontEN);
    std::wstring drawText = text;
    if (fullSz.Width > rect.Width) {
        Gdiplus::RectF ellBox{};
        g.MeasureString(L"...", -1, &fontEN, Gdiplus::PointF(0, 0), &sf, &ellBox);
        float budget = std::max(0.0f, rect.Width - ellBox.Width);
        std::wstring clipped;
        float accW = 0.0f;
        for (wchar_t ch : text) {
            wchar_t one[2] = { ch, 0 };
            const Gdiplus::Font& f = (ch < 0x0080) ? fontEN : fontCN;
            Gdiplus::RectF cb{};
            g.MeasureString(one, 1, &f, Gdiplus::PointF(0, 0), &sf, &cb);
            if (accW + cb.Width > budget) break;
            accW += cb.Width;
            clipped.push_back(ch);
        }
        drawText = clipped + L"...";
        fullSz = MeasureMixedFont(g, drawText, fontCN, fontEN);
    }

    float curX = centerAlign ? (rect.X + std::max(0.0f, (rect.Width - fullSz.Width) * 0.5f)) : rect.X;
    for (const auto& run : SplitCnEnRuns(drawText)) {
        const Gdiplus::Font& f = run.isAscii ? fontEN : fontCN;
        Gdiplus::RectF box{};
        g.MeasureString(run.text.c_str(), -1, &f, Gdiplus::PointF(0, 0), &sf, &box);
        float y = rect.Y + (rect.Height - box.Height) * 0.5f;
        g.DrawString(run.text.c_str(), -1, &f, Gdiplus::PointF(curX, y), &sf, &brush);
        curX += box.Width;
    }
}

// ----------------------------------------------------------------------------
// Fluent UI 色彩系统：对比度自适应 + 目录/文件单色渐变 + 4 套设计师色板
// ----------------------------------------------------------------------------
Gdiplus::Color PickContrastTextColor(const Gdiplus::Color& bg) {
    // 依据感知亮度 (ITU-R BT.601) 自动选择白色或深炭色文字，保证清晰可读
    int luma = (bg.GetR() * 299 + bg.GetG() * 587 + bg.GetB() * 114) / 1000;
    return (luma > 168) ? Gdiplus::Color(255, 24, 28, 36) : Gdiplus::Color(255, 255, 255, 255);
}

Gdiplus::Color DeriveMonoGradientShade(COLORREF baseRgb, int rankIndex, bool isDark) {
    float r = static_cast<float>(GetRValue(baseRgb));
    float g = static_cast<float>(GetGValue(baseRgb));
    float b = static_cast<float>(GetBValue(baseRgb));

    float step = std::min(rankIndex, 5) * 0.115f;
    float target = isDark ? 218.0f : 234.0f;
    if (rankIndex == 0) {
        r *= 0.92f; g *= 0.92f; b *= 0.92f;
    } else {
        r = r + (target - r) * step;
        g = g + (target - g) * step;
        b = b + (target - b) * step;
    }
    return Gdiplus::Color(
        242,
        static_cast<BYTE>(std::clamp(static_cast<int>(r), 0, 255)),
        static_cast<BYTE>(std::clamp(static_cast<int>(g), 0, 255)),
        static_cast<BYTE>(std::clamp(static_cast<int>(b), 0, 255))
    );
}

Gdiplus::Color PickSegmentColor(const UserSettings& cfg, bool isDark, bool isDirectory, int globalIdx, int sameTypeRank) {
    if (cfg.colorTheme == 4) {
        COLORREF base = isDirectory ? cfg.folderMonoColor : cfg.fileMonoColor;
        return DeriveMonoGradientShade(base, sameTypeRank, isDark);
    }

    static const Gdiplus::Color kFluentDark[6] = {
        {242, 76, 162, 242}, {242, 238, 118, 86}, {242, 66, 188, 148},
        {242, 240, 186, 64}, {242, 174, 128, 240}, {242, 232, 114, 166}
    };
    static const Gdiplus::Color kFluentLight[6] = {
        {242, 16, 124, 212}, {242, 218, 82, 54}, {242, 22, 148, 82},
        {242, 210, 146, 18}, {242, 138, 86, 212}, {242, 202, 68, 130}
    };
    static const Gdiplus::Color kPastel[6] = {
        {242, 118, 158, 196}, {242, 208, 138, 128}, {242, 128, 178, 156},
        {242, 214, 182, 118}, {242, 166, 146, 192}, {242, 194, 142, 166}
    };
    static const Gdiplus::Color kBusiness[6] = {
        {242, 28, 96, 196}, {242, 52, 132, 214}, {242, 218, 124, 14},
        {242, 78, 92, 114}, {242, 18, 152, 140}, {242, 108, 122, 146}
    };
    static const Gdiplus::Color kCyber[6] = {
        {242, 0, 194, 255}, {242, 255, 64, 129}, {242, 124, 77, 255},
        {242, 0, 226, 118}, {242, 255, 174, 0}, {242, 24, 245, 255}
    };

    const Gdiplus::Color* pal = isDark ? kFluentDark : kFluentLight;
    if (cfg.colorTheme == 1) pal = kPastel;
    else if (cfg.colorTheme == 2) pal = kBusiness;
    else if (cfg.colorTheme == 3) pal = kCyber;
    return pal[globalIdx % 6];
}

void BuildRoundedPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rc, float radius) {
    float r = std::min({ radius, rc.Width * 0.5f, rc.Height * 0.5f });
    if (r <= 0.5f) { path.AddRectangle(rc); return; }
    float d = r * 2.0f;
    path.AddArc(rc.X, rc.Y, d, d, 180, 90);
    path.AddArc(rc.X + rc.Width - d, rc.Y, d, d, 270, 90);
    path.AddArc(rc.X + rc.Width - d, rc.Y + rc.Height - d, d, d, 0, 90);
    path.AddArc(rc.X, rc.Y + rc.Height - d, d, d, 90, 90);
    path.CloseFigure();
}

void DrawStyledSegment(Gdiplus::Graphics& g,
                       const Gdiplus::RectF& rc,
                       const Gdiplus::Color& col,
                       int barStyle,
                       float cornerRadius,
                       bool hovered = false) {
    float effRadius = (barStyle == 2) ? (rc.Height * 0.5f) : cornerRadius;
    Gdiplus::GraphicsPath path;
    BuildRoundedPath(path, rc, effRadius);

    if (barStyle == 1) {
        Gdiplus::Color topCol(col.GetA(),
            static_cast<BYTE>(std::min(255, col.GetR() + 26)),
            static_cast<BYTE>(std::min(255, col.GetG() + 26)),
            static_cast<BYTE>(std::min(255, col.GetB() + 26)));
        Gdiplus::Color botCol(col.GetA(),
            static_cast<BYTE>(std::max(0, col.GetR() - 18)),
            static_cast<BYTE>(std::max(0, col.GetG() - 18)),
            static_cast<BYTE>(std::max(0, col.GetB() - 18)));
        Gdiplus::LinearGradientBrush grad(
            Gdiplus::PointF(rc.X, rc.Y), Gdiplus::PointF(rc.X, rc.Y + rc.Height), topCol, botCol);
        g.FillPath(&grad, &path);
        // 顶部 1px 微弱高光，增加 Fluent 精致质感
        Gdiplus::Pen sheenPen(Gdiplus::Color(48, 255, 255, 255), 1.0f);
        g.DrawLine(&sheenPen, rc.X + effRadius, rc.Y + 0.8f, rc.X + rc.Width - effRadius, rc.Y + 0.8f);
    } else if (barStyle == 3) {
        Gdiplus::SolidBrush fillBr(Gdiplus::Color(42, col.GetR(), col.GetG(), col.GetB()));
        Gdiplus::Pen outlinePen(col, 1.5f);
        g.FillPath(&fillBr, &path);
        g.DrawPath(&outlinePen, &path);
    } else {
        Gdiplus::SolidBrush br(col);
        g.FillPath(&br, &path);
    }

    if (hovered) {
        Gdiplus::SolidBrush glowBr(Gdiplus::Color(36, 255, 255, 255));
        g.FillPath(&glowBr, &path);
        Gdiplus::Pen hiPen(Gdiplus::Color(210, 255, 255, 255), 1.25f);
        g.DrawPath(&hiPen, &path);
    }
}

void DrawStateIcon(Gdiplus::Graphics& g, AppVisualState st, const Gdiplus::RectF& rc) {
    auto bmp = g_app.iconManager.GetBarBitmap(st);
    if (bmp) {
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.DrawImage(bmp.get(), rc);
        return;
    }

    Gdiplus::Color col;
    switch (st) {
        case AppVisualState::Active:   col = Gdiplus::Color(255, 38, 166, 91);  break;
        case AppVisualState::Scanning: col = Gdiplus::Color(255, 235, 168, 32); break;
        case AppVisualState::FileProp: col = Gdiplus::Color(255, 36, 144, 236); break;
        case AppVisualState::Error:    col = Gdiplus::Color(255, 224, 68, 68);  break;
        default:                       col = Gdiplus::Color(255, 134, 142, 154); break;
    }
    Gdiplus::GraphicsPath bgPath;
    BuildRoundedPath(bgPath, rc, rc.Width * 0.32f);
    Gdiplus::SolidBrush br(col);
    g.FillPath(&br, &bgPath);

    Gdiplus::Pen whitePen(Gdiplus::Color(255, 255, 255, 255), 1.6f);
    whitePen.SetStartCap(Gdiplus::LineCapRound);
    whitePen.SetEndCap(Gdiplus::LineCapRound);
    float cx = rc.X + rc.Width * 0.5f;
    float cy = rc.Y + rc.Height * 0.5f;
    float r  = rc.Width * 0.25f;
    if (st == AppVisualState::Active) {
        g.DrawLine(&whitePen, cx - r, cy + r * 0.45f, cx - r, cy - r * 0.25f);
        g.DrawLine(&whitePen, cx,     cy + r * 0.45f, cx,     cy - r * 0.85f);
        g.DrawLine(&whitePen, cx + r, cy + r * 0.45f, cx + r, cy - r * 0.05f);
    } else if (st == AppVisualState::FileProp) {
        g.DrawLine(&whitePen, cx, cy - r * 0.85f, cx, cy - r * 0.55f);
        g.DrawLine(&whitePen, cx, cy - r * 0.15f, cx, cy + r * 0.85f);
    } else if (st == AppVisualState::Error) {
        g.DrawLine(&whitePen, cx - r * 0.65f, cy - r * 0.65f, cx + r * 0.65f, cy + r * 0.65f);
        g.DrawLine(&whitePen, cx + r * 0.65f, cy - r * 0.65f, cx - r * 0.65f, cy + r * 0.65f);
    } else if (st == AppVisualState::Scanning) {
        g.DrawArc(&whitePen, cx - r, cy - r, r * 2.0f, r * 2.0f, 0.0f, 250.0f);
    } else {
        g.DrawLine(&whitePen, cx - r, cy, cx + r, cy);
    }
}

// ----------------------------------------------------------------------------
// 悬浮半透明功能引导泡泡（UpdateLayeredWindow 逐像素透明，不抢焦点不拦截点击）
// ----------------------------------------------------------------------------
class GuideBubbleOverlay {
public:
    static constexpr UINT_PTR kTimerAutoHideId = 1;

    static LRESULT CALLBACK BubbleWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            if (cs && cs->lpCreateParams) {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            }
            return TRUE;
        }
        if (msg == WM_TIMER && wParam == kTimerAutoHideId) {
            auto* self = reinterpret_cast<GuideBubbleOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (self) self->Hide();
            else {
                KillTimer(hwnd, kTimerAutoHideId);
                ShowWindow(hwnd, SW_HIDE);
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void EnsureCreated(HINSTANCE hInst) {
        if (hwnd_ && IsWindow(hwnd_)) return;
        static bool clsReg = false;
        if (!clsReg) {
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.lpfnWndProc   = BubbleWndProc;
            wc.hInstance     = hInst;
            wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"FolderSizeBarGuideBubbleV27";
            RegisterClassExW(&wc);
            clsReg = true;
        }
        hwnd_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            L"FolderSizeBarGuideBubbleV27", L"",
            WS_POPUP,
            0, 0, 1, 1,
            nullptr, nullptr, hInst, this
        );
        if (hwnd_) {
            BOOL disableTrans = TRUE;
            DwmSetWindowAttribute(hwnd_, DWMWA_TRANSITIONS_FORCEDISABLED, &disableTrans, sizeof(disableTrans));
        }
    }

    void Hide() {
        visible_ = false;
        lastKey_.clear();
        if (hwnd_ && IsWindow(hwnd_)) {
            KillTimer(hwnd_, kTimerAutoHideId);
            ShowWindow(hwnd_, SW_HIDE);
        }
    }

    void Destroy() {
        Hide();
        if (hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }

    bool IsVisible() const { return visible_; }

    void Show(const std::wstring& key,
              const std::wstring& title,
              const std::wstring& body,
              POINT anchorPt,
              bool preferAbove,
              bool darkMode,
              float dpiScale,
              HINSTANCE hInst) {
        if (title.empty() && body.empty()) { Hide(); return; }
        EnsureCreated(hInst);
        if (!hwnd_) return;

        int bubbleStyle = 0, bubbleScalePct = 100, bubbleDurSec = 6;
        {
            std::shared_lock lock(g_app.settingsMutex);
            bubbleStyle    = std::clamp(g_app.settings.guideBubbleStyle, 0, 3);
            bubbleScalePct = std::clamp(g_app.settings.guideBubbleScale, 50, 200);
            bubbleDurSec   = std::clamp(g_app.settings.guideBubbleDurationSec, 0, 60);
        }

        dpiScale = std::clamp(dpiScale, 1.0f, 3.0f);
        float userScale = static_cast<float>(bubbleScalePct) / 100.0f;
        auto S = [&](float v) { return v * dpiScale * userScale; };

        float padXBase = 14.0f, padYBase = 11.0f, maxTextBase = 290.0f, minWBase = 160.0f;
        float titlePt = 9.8f, bodyPt = 8.8f, gapTBBase = 4.0f;

        const int padX = static_cast<int>(std::lround(S(padXBase)));
        const int padY = static_cast<int>(std::lround(S(padYBase)));
        const int maxTextW = static_cast<int>(std::lround(S(maxTextBase)));

        int curLang = g_uiLang.load(std::memory_order_relaxed);
        std::wstring fontName = (curLang == 0 || curLang == 5) ? L"Segoe UI" : L"Microsoft YaHei UI";
        Gdiplus::FontFamily ff(fontName.c_str());
        const Gdiplus::FontFamily* useFF = (ff.GetLastStatus() == Gdiplus::Ok) ? &ff : Gdiplus::FontFamily::GenericSansSerif();
        Gdiplus::Font titleFont(useFF, S(titlePt), Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
        Gdiplus::Font bodyFont(useFF, S(bodyPt), Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

        HDC screenDc = GetDC(nullptr);
        Gdiplus::Graphics mg(screenDc);
        mg.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        Gdiplus::StringFormat sf;
        sf.SetTrimming(Gdiplus::StringTrimmingEllipsisWord);

        Gdiplus::RectF tLayout(0, 0, static_cast<float>(maxTextW), S(80.0f));
        Gdiplus::RectF bLayout(0, 0, static_cast<float>(maxTextW), S(200.0f));
        Gdiplus::RectF tBox{}, bBox{};
        mg.MeasureString(title.c_str(), -1, &titleFont, tLayout, &sf, &tBox);
        mg.MeasureString(body.c_str(),  -1, &bodyFont,  bLayout, &sf, &bBox);
        ReleaseDC(nullptr, screenDc);

        const int shadowM   = static_cast<int>(std::lround(S(bubbleStyle == 3 ? 5.0f : 6.0f)));
        const int accentGap = (bubbleStyle == 3) ? 0 : static_cast<int>(std::lround(S(10.0f)));
        const int contentW  = std::max(static_cast<int>(std::ceil(std::max(tBox.Width, bBox.Width))), static_cast<int>(S(minWBase)));
        const int titleH    = std::max(static_cast<int>(std::ceil(tBox.Height)), static_cast<int>(S(15.0f)));
        const int bodyH     = std::max(static_cast<int>(std::ceil(bBox.Height)), static_cast<int>(S(15.0f)));
        const int gapTB     = static_cast<int>(std::lround(S(gapTBBase)));

        const int cardW = contentW + padX * 2 + accentGap;
        const int cardH = titleH + gapTB + bodyH + padY * 2;
        const int winW  = cardW + shadowM * 2;
        const int winH  = cardH + shadowM * 2;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = winW;
        bmi.bmiHeader.biHeight      = -winH;
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        HDC sdc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(sdc);
        void* pBits = nullptr;
        HBITMAP hBmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
        if (!hBmp || !pBits) {
            if (hBmp) DeleteObject(hBmp);
            DeleteDC(memDc);
            ReleaseDC(nullptr, sdc);
            return;
        }
        HGDIOBJ oldBmp = SelectObject(memDc, hBmp);
        std::memset(pBits, 0, static_cast<size_t>(winW) * static_cast<size_t>(winH) * 4);

        {
            Gdiplus::Graphics g(memDc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

            const float rad = S(bubbleStyle == 3 ? 16.0f : (bubbleStyle == 1 ? 8.0f : 11.0f));
            const int shAlphaStep = (bubbleStyle == 1) ? 22 : (bubbleStyle == 3 ? 13 : 18);
            for (int k = 3; k >= 1; --k) {
                float off = static_cast<float>(k) * S(1.4f);
                Gdiplus::RectF shRc(static_cast<float>(shadowM) - off * 0.4f,
                                    static_cast<float>(shadowM) + off * 0.8f,
                                    static_cast<float>(cardW) + off * 0.8f,
                                    static_cast<float>(cardH) + off * 0.6f);
                Gdiplus::GraphicsPath shPath;
                BuildRoundedPath(shPath, shRc, rad + off * 0.4f);
                Gdiplus::SolidBrush shBr(Gdiplus::Color(static_cast<BYTE>(shAlphaStep * (4 - k)), 0, 0, 0));
                g.FillPath(&shBr, &shPath);
            }

            Gdiplus::RectF cardRc(static_cast<float>(shadowM), static_cast<float>(shadowM),
                                  static_cast<float>(cardW), static_cast<float>(cardH));
            Gdiplus::GraphicsPath cardPath;
            BuildRoundedPath(cardPath, cardRc, rad);

            Gdiplus::Color fillCol   = darkMode ? Gdiplus::Color(214, 26, 30, 40)    : Gdiplus::Color(224, 252, 253, 255);
            Gdiplus::Color borderCol = darkMode ? Gdiplus::Color(165, 110, 148, 224) : Gdiplus::Color(165, 92, 134, 210);
            Gdiplus::Color accentCol = darkMode ? Gdiplus::Color(235, 96, 165, 250)  : Gdiplus::Color(235, 37, 99, 235);
            Gdiplus::Color titleCol  = darkMode ? Gdiplus::Color(250, 244, 247, 255) : Gdiplus::Color(250, 22, 28, 42);
            Gdiplus::Color bodyCol   = darkMode ? Gdiplus::Color(230, 198, 208, 226) : Gdiplus::Color(235, 68, 78, 98);

            if (bubbleStyle == 1) {
                // 实色卡片：高不透明度、锐利中性描边
                fillCol   = darkMode ? Gdiplus::Color(252, 32, 36, 46)    : Gdiplus::Color(252, 255, 255, 255);
                borderCol = darkMode ? Gdiplus::Color(230, 82, 92, 112)   : Gdiplus::Color(225, 188, 198, 214);
                accentCol = darkMode ? Gdiplus::Color(255, 76, 160, 255)  : Gdiplus::Color(255, 26, 115, 232);
            } else if (bubbleStyle == 2) {
                // 炫彩高亮：深蓝紫渐变底 + 亮青描边 + 高亮白字
                Gdiplus::LinearGradientBrush gradBr(
                    Gdiplus::PointF(cardRc.X, cardRc.Y),
                    Gdiplus::PointF(cardRc.X + cardRc.Width, cardRc.Y + cardRc.Height),
                    darkMode ? Gdiplus::Color(242, 30, 41, 82) : Gdiplus::Color(244, 37, 99, 235),
                    darkMode ? Gdiplus::Color(242, 76, 29, 149) : Gdiplus::Color(244, 124, 58, 237));
                g.FillPath(&gradBr, &cardPath);
                borderCol = Gdiplus::Color(210, 125, 211, 252);
                accentCol = Gdiplus::Color(255, 250, 204, 21);
                titleCol  = Gdiplus::Color(255, 255, 255, 255);
                bodyCol   = Gdiplus::Color(240, 224, 238, 255);
            } else if (bubbleStyle == 3) {
                // 极简胶囊：柔和轻透 + 细腻灰边 + 无左侧色条
                fillCol   = darkMode ? Gdiplus::Color(206, 22, 24, 30)    : Gdiplus::Color(218, 250, 251, 253);
                borderCol = darkMode ? Gdiplus::Color(140, 130, 142, 160) : Gdiplus::Color(145, 168, 178, 196);
            }

            if (bubbleStyle != 2) {
                Gdiplus::SolidBrush fillBr(fillCol);
                g.FillPath(&fillBr, &cardPath);
            }
            Gdiplus::Pen borderPen(borderCol, bubbleStyle == 2 ? 1.35f : 1.15f);
            g.DrawPath(&borderPen, &cardPath);

            if (bubbleStyle != 3) {
                Gdiplus::RectF barRc(cardRc.X + S(9.0f), cardRc.Y + S(10.0f), S(3.5f), cardRc.Height - S(20.0f));
                Gdiplus::GraphicsPath barPath;
                BuildRoundedPath(barPath, barRc, S(1.8f));
                Gdiplus::SolidBrush accentBr(accentCol);
                g.FillPath(&accentBr, &barPath);
            }

            float tx = cardRc.X + static_cast<float>(padX + accentGap) - (bubbleStyle == 3 ? 0.0f : S(4.0f));
            float ty = cardRc.Y + static_cast<float>(padY);
            Gdiplus::SolidBrush titleBr(titleCol);
            Gdiplus::SolidBrush bodyBr(bodyCol);
            Gdiplus::RectF tDraw(tx, ty, static_cast<float>(contentW) + S(6.0f), static_cast<float>(titleH) + S(4.0f));
            Gdiplus::RectF bDraw(tx, ty + static_cast<float>(titleH + gapTB), static_cast<float>(contentW) + S(6.0f), static_cast<float>(bodyH) + S(8.0f));
            g.DrawString(title.c_str(), -1, &titleFont, tDraw, &sf, &titleBr);
            g.DrawString(body.c_str(),  -1, &bodyFont,  bDraw, &sf, &bodyBr);
        }

        HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{ sizeof(mi) };
        RECT workRc{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        if (GetMonitorInfoW(hMon, &mi)) workRc = mi.rcWork;

        int offsetY = static_cast<int>(std::lround(S(16.0f)));
        int px = anchorPt.x - winW / 3;
        int py = preferAbove ? (anchorPt.y - winH - offsetY) : (anchorPt.y + offsetY);
        if (preferAbove && py < workRc.top + 4) py = anchorPt.y + offsetY;
        if (!preferAbove && py + winH > workRc.bottom - 4) py = anchorPt.y - winH - offsetY;
        px = std::clamp(px, static_cast<int>(workRc.left) + 4, std::max(static_cast<int>(workRc.left) + 4, static_cast<int>(workRc.right) - winW - 4));
        py = std::clamp(py, static_cast<int>(workRc.top) + 4,  std::max(static_cast<int>(workRc.top) + 4,  static_cast<int>(workRc.bottom) - winH - 4));

        POINT ptDst{ px, py };
        SIZE  szDst{ winW, winH };
        POINT ptSrc{ 0, 0 };
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(hwnd_, sdc, &ptDst, &szDst, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
        SetWindowPos(hwnd_, HWND_TOPMOST, px, py, winW, winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);

        SelectObject(memDc, oldBmp);
        DeleteObject(hBmp);
        DeleteDC(memDc);
        ReleaseDC(nullptr, sdc);

        KillTimer(hwnd_, kTimerAutoHideId);
        if (bubbleDurSec > 0) {
            SetTimer(hwnd_, kTimerAutoHideId, static_cast<UINT>(bubbleDurSec) * 1000u, nullptr);
        }
        visible_ = true;
        lastKey_ = key;
    }

private:
    HWND         hwnd_ = nullptr;
    bool         visible_ = false;
    std::wstring lastKey_;
};

static GuideBubbleOverlay g_guideBubble;

// ----------------------------------------------------------------------------
// 子目录磁盘空间占用弹窗（面包屑导航 + 4视图切换 + 键盘快捷键）
// ----------------------------------------------------------------------------
std::wstring GetParentDirectoryPath(const std::wstring& path) {
    if (path.size() <= 3) return path;
    std::wstring p = path;
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return p;
    if (pos <= 2) return p.substr(0, 2) + L"\\";
    return p.substr(0, pos);
}

void LaunchShellOpenAsync(const std::wstring& target, const std::wstring& params = L"") {
    if (target.empty()) return;
    std::thread([target, params]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ShellExecuteW(nullptr, L"open", target.c_str(),
                      params.empty() ? nullptr : params.c_str(), nullptr, SW_SHOWNORMAL);
        CoUninitialize();
    }).detach();
}

void ReloadSubdirPopupData(const std::wstring& dirPath, int viewMode) {
    ScopedUiPhase uiPhase(L"ReloadSubdirPopupData");
    auto& pop = g_app.subdirPopup;
    pop.dirPath  = dirPath;
    pop.viewMode = std::clamp(viewMode, 0, 3);
    pop.entries.clear();
    pop.totalSize  = 0;
    pop.hoveredRow = -1;

    int qRes = 2;
    if (pop.viewMode == 0) {
        qRes = g_app.volumes.QueryTop(dirPath, pop.totalSize, pop.entries, 14);
    } else if (pop.viewMode == 1) {
        qRes = g_app.volumes.QueryTypeBreakdown(dirPath, pop.totalSize, pop.entries, true, 14);
    } else if (pop.viewMode == 2) {
        qRes = g_app.volumes.QueryTypeBreakdown(dirPath, pop.totalSize, pop.entries, false, 14);
    } else {
        qRes = g_app.volumes.QueryTopFiles(dirPath, pop.totalSize, pop.entries, 14);
    }
    if (qRes != 0 && pop.viewMode == 0) {
        std::lock_guard lock(g_app.dataMutex);
        if (_wcsicmp(g_app.lastNonNtfsPath.c_str(), dirPath.c_str()) == 0 &&
            g_app.sharedData.queryState == 0) {
            pop.totalSize = g_app.sharedData.dirTotalSize;
            pop.entries   = g_app.sharedData.entries;
            if (pop.entries.size() > 14) pop.entries.resize(14);
        }
    }

    pop.crumbs.clear();
    if (dirPath.size() >= 2 && dirPath[1] == L':') {
        std::wstring root = dirPath.substr(0, 2) + L"\\";
        pop.crumbs.push_back({ dirPath.substr(0, 2), root, Gdiplus::RectF{} });
        size_t pos = 2;
        while (pos < dirPath.size() && (dirPath[pos] == L'\\' || dirPath[pos] == L'/')) ++pos;
        std::wstring acc = root;
        while (pos < dirPath.size()) {
            size_t next = dirPath.find_first_of(L"\\/", pos);
            std::wstring part = (next == std::wstring::npos) ? dirPath.substr(pos) : dirPath.substr(pos, next - pos);
            if (!part.empty()) {
                if (!acc.empty() && acc.back() != L'\\') acc.push_back(L'\\');
                acc += part;
                pop.crumbs.push_back({ part, acc, Gdiplus::RectF{} });
            }
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
    }

    if (pop.hwnd && IsWindow(pop.hwnd)) {
        InvalidateRect(pop.hwnd, nullptr, FALSE);
    }
}

void PaintSubdirPopup(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    UserSettings cfg{};
    {
        std::shared_lock lock(g_app.settingsMutex);
        cfg = g_app.settings;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    bool isDark = (cfg.barBgMode == 0) ? g_app.cachedSysDark.load() : (cfg.barBgMode == 2);
    Gdiplus::Color bgCol     = isDark ? Gdiplus::Color(255, 28, 30, 36)    : Gdiplus::Color(255, 252, 252, 254);
    Gdiplus::Color cardCol   = isDark ? Gdiplus::Color(255, 42, 46, 56)    : Gdiplus::Color(255, 238, 242, 248);
    Gdiplus::Color trackCol  = isDark ? Gdiplus::Color(255, 36, 39, 48)    : Gdiplus::Color(255, 228, 232, 240);
    Gdiplus::Color textCol   = isDark ? Gdiplus::Color(255, 240, 242, 248) : Gdiplus::Color(255, 24, 28, 36);
    Gdiplus::Color subCol    = isDark ? Gdiplus::Color(255, 162, 170, 184) : Gdiplus::Color(255, 96, 104, 118);
    Gdiplus::Color borderCol = isDark ? Gdiplus::Color(255, 66, 72, 86)    : Gdiplus::Color(255, 206, 212, 222);
    Gdiplus::Color accentCol = isDark ? Gdiplus::Color(255, 76, 160, 255)  : Gdiplus::Color(255, 26, 115, 232);

    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.Clear(bgCol);

    Gdiplus::Pen borderPen(borderCol, 1.0f);
    g.DrawRectangle(&borderPen, 0.5f, 0.5f, static_cast<float>(w - 1), static_cast<float>(h - 1));

    float sc = GetDpiScale(hwnd) * (static_cast<float>(std::clamp(cfg.subdirPopupScale, 70, 200)) / 100.0f);
    auto S = [&](float v) { return v * sc; };

    g_app.fontCache.Ensure(cfg.fontNameCN, cfg.fontNameEN, std::max(9, cfg.fontSize), sc);
    const auto& hdrCN = g_app.fontCache.TitleCN();
    const auto& hdrEN = g_app.fontCache.TitleEN();
    const auto& rowCN = g_app.fontCache.SegCN();
    const auto& rowEN = g_app.fontCache.SegEN();

    Gdiplus::SolidBrush textBr(textCol);
    Gdiplus::SolidBrush subBr(subCol);
    Gdiplus::SolidBrush cardBr(cardCol);
    Gdiplus::SolidBrush trackBr(trackCol);
    Gdiplus::SolidBrush accentBr(accentCol);

    auto& pop = g_app.subdirPopup;
    int lang = g_uiLang.load(std::memory_order_relaxed);
    std::wstring title = std::wstring(Tr(UiStr::PopupTitlePrefix, lang)) + FormatBytes(pop.totalSize);
    float tabW = S(60.0f);
    float tabGap = S(6.0f);
    float tabsTotalW = tabW * 4.0f + tabGap * 3.0f;
    float titleW = std::max(S(140.0f), static_cast<float>(w) - S(36.0f) - tabsTotalW);
    DrawMixedFontString(g, title, hdrCN, hdrEN, Gdiplus::RectF(S(16.0f), S(10.0f), titleW, S(24.0f)), textBr);

    const wchar_t* kTabNames[4] = {
        Tr(UiStr::PopupTabItems, lang), Tr(UiStr::PopupTabCategory, lang),
        Tr(UiStr::PopupTabExt, lang),   Tr(UiStr::PopupTabTopFiles, lang)
    };
    pop.tabRects.clear();
    float tabRight = static_cast<float>(w) - S(14.0f);
    for (int t = 3; t >= 0; --t) {
        Gdiplus::RectF tRc(tabRight - tabW, S(10.0f), tabW, S(24.0f));
        tabRight -= (tabW + tabGap);
        pop.tabRects.insert(pop.tabRects.begin(), tRc);
    }
    for (int t = 0; t < 4; ++t) {
        bool active = (pop.viewMode == t);
        bool hov    = (pop.hoveredTab == t);
        if (active || hov) {
            Gdiplus::GraphicsPath tp;
            BuildRoundedPath(tp, pop.tabRects[t], S(5.0f));
            Gdiplus::SolidBrush tb(active ? accentCol : cardCol);
            g.FillPath(&tb, &tp);
        }
        Gdiplus::SolidBrush txtB(active ? Gdiplus::Color(255, 255, 255, 255) : (hov ? textCol : subCol));
        DrawMixedFontString(g, kTabNames[t], rowCN, rowEN, pop.tabRects[t], txtB, true);
    }

    float cx = S(16.0f);
    float crumbY = S(38.0f);
    float hintW = S(232.0f);
    float maxCrumbX = static_cast<float>(w) - hintW - S(16.0f);
    for (size_t i = 0; i < pop.crumbs.size(); ++i) {
        auto& cr = pop.crumbs[i];
        Gdiplus::SizeF sz = MeasureMixedFont(g, cr.label, rowCN, rowEN);
        float cw = std::min(sz.Width + S(10.0f), S(124.0f));
        if (cx + cw > maxCrumbX && i > 0 && i + 1 < pop.crumbs.size()) {
            cr.rect = Gdiplus::RectF{};
            continue;
        }
        cr.rect = Gdiplus::RectF(cx, crumbY, cw, S(20.0f));
        if (static_cast<int>(i) == pop.hoveredCrumb) {
            Gdiplus::GraphicsPath cp;
            BuildRoundedPath(cp, cr.rect, S(4.0f));
            g.FillPath(&cardBr, &cp);
        }
        DrawMixedFontString(g, cr.label, rowCN, rowEN, cr.rect,
                            (i + 1 == pop.crumbs.size()) ? textBr : accentBr, true);
        cx += cw;
        if (i + 1 < pop.crumbs.size()) {
            DrawMixedFontString(g, L"›", rowCN, rowEN, Gdiplus::RectF(cx, crumbY, S(12.0f), S(20.0f)), subBr, true);
            cx += S(12.0f);
        }
    }
    DrawMixedFontString(g, Tr(UiStr::PopupKeyHint, lang), rowCN, rowEN,
                        Gdiplus::RectF(static_cast<float>(w) - hintW - S(14.0f), crumbY, hintW, S(20.0f)), subBr, false);

    Gdiplus::Pen divPen(borderCol, 1.0f);
    g.DrawLine(&divPen, S(16.0f), S(64.0f), static_cast<float>(w) - S(16.0f), S(64.0f));

    pop.rowRects.clear();
    float curY = S(72.0f);
    float rowH = S(27.0f);
    float nameX = S(34.0f);
    float nameW = S(174.0f);
    float barX  = nameX + nameW + S(6.0f);
    float sizeColW = S(98.0f);
    float barMaxW = std::max(S(80.0f), static_cast<float>(w) - barX - sizeColW - S(18.0f));

    int dirRank = 0, fileRank = 0;
    size_t maxRows = std::min<size_t>(pop.entries.size(), 14);
    if (maxRows == 0) {
        DrawMixedFontString(g, Tr(UiStr::PopupEmpty, lang), rowCN, rowEN,
                            Gdiplus::RectF(S(16.0f), curY, static_cast<float>(w) - S(32.0f), S(26.0f)), subBr);
    } else {
        for (size_t i = 0; i < maxRows; ++i) {
            const auto& e = pop.entries[i];
            Gdiplus::RectF rRect(S(12.0f), curY, static_cast<float>(w) - S(24.0f), rowH - S(2.0f));
            pop.rowRects.push_back(rRect);

            if (static_cast<int>(i) == pop.hoveredRow) {
                Gdiplus::GraphicsPath hp;
                BuildRoundedPath(hp, rRect, S(6.0f));
                g.FillPath(&cardBr, &hp);
            }

            int rank = e.isDirectory ? dirRank++ : fileRank++;
            Gdiplus::Color segCol = PickSegmentColor(cfg, isDark, e.isDirectory, static_cast<int>(i), rank);
            Gdiplus::SolidBrush dotBr(segCol);
            float dotSz = S(8.0f);
            g.FillEllipse(&dotBr, S(20.0f), curY + (rowH - S(2.0f) - dotSz) * 0.5f, dotSz, dotSz);

            std::wstring prefix = (pop.viewMode == 0) ? (e.isDirectory ? Tr(UiStr::PrefixDir, lang) : Tr(UiStr::PrefixFile, lang)) : L"";
            std::wstring dispName = (pop.viewMode == 1 || pop.viewMode == 2) ? TranslateEngineCategory(e.name, lang) : e.name;
            DrawMixedFontString(g, prefix + dispName, rowCN, rowEN,
                                Gdiplus::RectF(nameX, curY, nameW, rowH - S(2.0f)), textBr);

            float barH = std::max(S(8.0f), rowH - S(14.0f));
            float barY = curY + (rowH - S(2.0f) - barH) * 0.5f;
            Gdiplus::RectF trackRc(barX, barY, barMaxW, barH);
            Gdiplus::GraphicsPath trPath;
            BuildRoundedPath(trPath, trackRc, S(5.0f));
            g.FillPath(&trackBr, &trPath);

            float fillW = std::max(S(5.0f), barMaxW * std::clamp(e.ratio, 0.0f, 1.0f));
            Gdiplus::RectF fillRc(barX, barY, fillW, barH);
            DrawStyledSegment(g, fillRc, segCol, cfg.barStyle == 3 ? 0 : cfg.barStyle, S(5.0f), false);

            std::wostringstream szOss;
            szOss << FormatBytes(e.size) << L" (" << std::fixed << std::setprecision(1) << (e.ratio * 100.0f) << L"%)";
            DrawMixedFontString(g, szOss.str(), rowCN, rowEN,
                                Gdiplus::RectF(barX + barMaxW + S(8.0f), curY, static_cast<float>(w) - (barX + barMaxW + S(16.0f)), rowH - S(2.0f)),
                                subBr);
            curY += rowH;
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK SubdirPopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            PaintSubdirPopup(hwnd);
            return 0;

        case WM_MOUSEMOVE: {
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            auto& pop = g_app.subdirPopup;
            int hitRow = -1, hitTab = -1, hitCrumb = -1;
            for (size_t i = 0; i < pop.tabRects.size(); ++i) {
                if (pop.tabRects[i].Contains(x, y)) { hitTab = static_cast<int>(i); break; }
            }
            for (size_t i = 0; i < pop.crumbs.size(); ++i) {
                if (pop.crumbs[i].rect.Width > 0 && pop.crumbs[i].rect.Contains(x, y)) { hitCrumb = static_cast<int>(i); break; }
            }
            for (size_t i = 0; i < pop.rowRects.size(); ++i) {
                if (pop.rowRects[i].Contains(x, y)) { hitRow = static_cast<int>(i); break; }
            }
            if (hitRow != pop.hoveredRow || hitTab != pop.hoveredTab || hitCrumb != pop.hoveredCrumb) {
                pop.hoveredRow = hitRow;
                pop.hoveredTab = hitTab;
                pop.hoveredCrumb = hitCrumb;
                g_guideBubble.Hide();
                if (hitCrumb >= 0 || hitTab >= 0) SetTimer(hwnd, kTimerPopupGuideId, 380, nullptr);
                else KillTimer(hwnd, kTimerPopupGuideId);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_TIMER:
            if (wParam == kTimerPopupGuideId) {
                KillTimer(hwnd, kTimerPopupGuideId);
                bool guideOn = false;
                { std::shared_lock lock(g_app.settingsMutex); guideOn = g_app.settings.showGuideBubbles; }
                if (guideOn && IsWindowVisible(hwnd)) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    bool dark = g_app.cachedSysDark.load();
                    if (g_app.subdirPopup.hoveredCrumb >= 0) {
                        g_guideBubble.Show(L"pop_crumb", TrCur(UiStr::GuidePopupCrumbTitle), TrCur(UiStr::GuidePopupCrumbBody), pt, true, dark, GetDpiScale(hwnd), g_app.hInstance);
                    } else if (g_app.subdirPopup.hoveredTab >= 0) {
                        g_guideBubble.Show(L"pop_tab", TrCur(UiStr::GuidePopupTabTitle), TrCur(UiStr::GuidePopupTabBody), pt, true, dark, GetDpiScale(hwnd), g_app.hInstance);
                    }
                }
                return 0;
            }
            break;

        case WM_MOUSELEAVE:
            KillTimer(hwnd, kTimerPopupGuideId);
            g_guideBubble.Hide();
            return 0;

        case WM_LBUTTONUP: {
            KillTimer(hwnd, kTimerPopupGuideId);
            g_guideBubble.Hide();
            auto& pop = g_app.subdirPopup;
            if (pop.hoveredTab >= 0 && pop.hoveredTab <= 3) {
                ReloadSubdirPopupData(pop.dirPath, pop.hoveredTab);
                return 0;
            }
            if (pop.hoveredCrumb >= 0 && pop.hoveredCrumb < static_cast<int>(pop.crumbs.size())) {
                ReloadSubdirPopupData(pop.crumbs[static_cast<size_t>(pop.hoveredCrumb)].fullPath, pop.viewMode);
                return 0;
            }
            int idx = pop.hoveredRow;
            if (idx >= 0 && idx < static_cast<int>(pop.entries.size())) {
                const auto& entry = pop.entries[static_cast<size_t>(idx)];
                if (pop.viewMode == 0 && entry.isDirectory) {
                    std::wstring nextDir = pop.dirPath;
                    if (!nextDir.empty() && nextDir.back() != L'\\') nextDir.push_back(L'\\');
                    nextDir += entry.name;
                    ReloadSubdirPopupData(nextDir, 0);
                } else if (pop.viewMode == 0 || pop.viewMode == 3) {
                    std::wstring target = pop.dirPath;
                    if (!target.empty() && target.back() != L'\\') target.push_back(L'\\');
                    target += entry.name;
                    std::wstring arg = L"/select,\"" + target + L"\"";
                    LaunchShellOpenAsync(L"explorer.exe", arg);
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
            } else if (wParam == VK_BACK) {
                std::wstring parent = GetParentDirectoryPath(g_app.subdirPopup.dirPath);
                if (parent != g_app.subdirPopup.dirPath) ReloadSubdirPopupData(parent, g_app.subdirPopup.viewMode);
            } else if (wParam == '1') {
                ReloadSubdirPopupData(g_app.subdirPopup.dirPath, 0);
            } else if (wParam == '2') {
                ReloadSubdirPopupData(g_app.subdirPopup.dirPath, 1);
            } else if (wParam == '3') {
                ReloadSubdirPopupData(g_app.subdirPopup.dirPath, 2);
            } else if (wParam == '4') {
                ReloadSubdirPopupData(g_app.subdirPopup.dirPath, 3);
            } else if (wParam == VK_F5) {
                if (g_app.subdirPopup.dirPath.size() >= 2 && g_app.subdirPopup.dirPath[1] == L':') {
                    g_app.volumes.RefreshDrive(g_app.subdirPopup.dirPath[0]);
                }
            }
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                POINT pt{};
                GetCursorPos(&pt);
                if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                    RECT barRc{};
                    GetWindowRect(g_app.hwndBar, &barRc);
                    if (PtInRect(&barRc, pt)) {
                        // 用户正在连续点击空间条，保护空间条不因弹窗销毁时的瞬时焦点切换而消失
                        g_app.keepBarAliveUntilMs = GetTickCount64() + 600;
                    }
                }
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            g_app.subdirPopup.hwnd = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ShowSubdirVisualPopup(const std::wstring& dirPath, POINT anchorPt, int initialMode = 0) {
    g_app.keepBarAliveUntilMs = GetTickCount64() + 600;
    if (g_app.subdirPopup.hwnd && IsWindow(g_app.subdirPopup.hwnd)) DestroyWindow(g_app.subdirPopup.hwnd);

    ReloadSubdirPopupData(dirPath, initialMode);

    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SubdirPopupWndProc;
        wc.hInstance = g_app.hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
        wc.lpszClassName = L"FolderSizeBarSubdirPopupClassV2";
        RegisterClassExW(&wc);
        reg = true;
    }

    int popupPct = 100;
    {
        std::shared_lock lock(g_app.settingsMutex);
        popupPct = std::clamp(g_app.settings.subdirPopupScale, 70, 200);
    }
    float dpiSc = GetDpiScale(g_app.hwndBar ? g_app.hwndBar : GetDesktopWindow());
    float popSc = dpiSc * (static_cast<float>(popupPct) / 100.0f);

    HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    RECT workRc{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (GetMonitorInfoW(hMon, &mi)) workRc = mi.rcWork;
    int maxW = std::max(360, static_cast<int>(workRc.right - workRc.left) - 16);
    int maxH = std::max(260, static_cast<int>(workRc.bottom - workRc.top) - 16);

    int popW = std::clamp(ScalePx(636, popSc), 360, maxW);
    int popH = std::clamp(ScalePx(78 + 14 * 27, popSc), 260, maxH);

    int x = std::clamp(static_cast<int>(anchorPt.x) - popW / 2, static_cast<int>(workRc.left + 8), static_cast<int>(workRc.right - popW - 8));
    int y = anchorPt.y - popH - 12;
    if (y < workRc.top + 8) y = std::min(static_cast<int>(anchorPt.y + 12), static_cast<int>(workRc.bottom - popH - 8));
    y = std::clamp(y, static_cast<int>(workRc.top + 8), std::max(static_cast<int>(workRc.top + 8), static_cast<int>(workRc.bottom - popH - 8)));

    g_app.subdirPopup.hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"FolderSizeBarSubdirPopupClassV2", TrCur(UiStr::PopupWindowTitle),
        WS_POPUP, x, y, popW, popH,
        g_app.hwndBar, nullptr, g_app.hInstance, nullptr
    );
    DWORD cornerPref = kDwmWcpRound;
    DwmSetWindowAttribute(g_app.subdirPopup.hwnd, kDwmWindowCornerPreference, &cornerPref, sizeof(cornerPref));
    ShowWindow(g_app.subdirPopup.hwnd, SW_SHOW);
    SetForegroundWindow(g_app.subdirPopup.hwnd);
    UpdateWindow(g_app.subdirPopup.hwnd);
}

// ----------------------------------------------------------------------------
// 原生 Windows Shell 右键菜单 (IContextMenu)
// ----------------------------------------------------------------------------
// ----------------------------------------------------------------------------
// 右键菜单弹出期间的线程级鼠标中键捕获钩子（允许在菜单展开时直接中键点击其他分段）
// ----------------------------------------------------------------------------
struct ScopedMenuMiddleClickHook {
    static inline HHOOK  s_hook = nullptr;
    static inline bool   s_captured = false;
    static inline POINT  s_pt{};
    static inline HWND   s_barHwnd = nullptr;

    static LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam) {
        if (nCode >= 0 && (wParam == WM_MBUTTONDOWN || wParam == WM_NCMBUTTONDOWN)) {
            auto* mhs = reinterpret_cast<MOUSEHOOKSTRUCT*>(lParam);
            if (mhs && s_barHwnd && IsWindow(s_barHwnd)) {
                RECT rc{};
                GetWindowRect(s_barHwnd, &rc);
                if (PtInRect(&rc, mhs->pt)) {
                    s_captured = true;
                    s_pt = mhs->pt;
                    PostMessageW(s_barHwnd, WM_CANCELMODE, 0, 0);
                }
            }
        }
        return CallNextHookEx(s_hook, nCode, wParam, lParam);
    }

    explicit ScopedMenuMiddleClickHook(HWND barHwnd) {
        s_captured = false;
        s_pt = { 0, 0 };
        s_barHwnd = barHwnd;
        s_hook = SetWindowsHookExW(WH_MOUSE, HookProc, nullptr, GetCurrentThreadId());
    }
    ~ScopedMenuMiddleClickHook() {
        if (s_hook) {
            UnhookWindowsHookEx(s_hook);
            s_hook = nullptr;
        }
    }
};

void ShowNativeShellContextMenu(HWND owner, const std::wstring& fullPath, POINT screenPt) {
    ScopedUiPhase uiPhase(L"ShowNativeShellContextMenu");
    ScopedUiModalGuard modalGuard;
    PIDLIST_ABSOLUTE pidlFull = nullptr;
    if (FAILED(SHParseDisplayName(fullPath.c_str(), nullptr, &pidlFull, 0, nullptr)) || !pidlFull) return;

    IShellFolder* pParent = nullptr;
    PCUITEMID_CHILD pidlChild = nullptr;
    if (SUCCEEDED(SHBindToParent(pidlFull, IID_PPV_ARGS(&pParent), &pidlChild)) && pParent) {
        IContextMenu* pCm = nullptr;
        if (SUCCEEDED(pParent->GetUIObjectOf(owner, 1, &pidlChild, IID_IContextMenu, nullptr, reinterpret_cast<void**>(&pCm))) && pCm) {
            HMENU hMenu = CreatePopupMenu();
            if (hMenu) {
                if (SUCCEEDED(pCm->QueryContextMenu(hMenu, 0, 1, 0x7FFF, CMF_NORMAL))) {
                    g_app.keepBarAliveUntilMs = GetTickCount64() + 650;
                    UINT cmd = 0;
                    bool midCaptured = false;
                    POINT midPt{};
                    {
                        ScopedMenuMiddleClickHook mHook(owner);
                        SetForegroundWindow(owner);
                        cmd = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, owner, nullptr);
                        midCaptured = ScopedMenuMiddleClickHook::s_captured;
                        midPt = ScopedMenuMiddleClickHook::s_pt;
                    }
                    PostMessageW(owner, WM_NULL, 0, 0);
                    if (cmd == 0 && (midCaptured || (GetAsyncKeyState(VK_MBUTTON) & 0x8000))) {
                        if (!midCaptured) GetCursorPos(&midPt);
                        PostMessageW(owner, WM_APP_DEFERRED_MCLICK, static_cast<WPARAM>(midPt.x), static_cast<LPARAM>(midPt.y));
                    }
                    if (cmd > 0) {
                        CMINVOKECOMMANDINFOEX ici{};
                        ici.cbSize   = sizeof(ici);
                        ici.fMask    = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
                        ici.hwnd     = owner;
                        ici.lpVerb   = MAKEINTRESOURCEA(cmd - 1);
                        ici.lpVerbW  = MAKEINTRESOURCEW(cmd - 1);
                        ici.nShow    = SW_SHOWNORMAL;
                        ici.ptInvoke = screenPt;
                        pCm->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici));
                    }
                }
                DestroyMenu(hMenu);
            }
            pCm->Release();
        }
        pParent->Release();
    }
    CoTaskMemFree(pidlFull);
}

std::wstring ResolveAccessibleScanPath(const std::wstring& dirPath) {
    if (dirPath.empty()) return dirPath;
    DWORD attr = GetFileAttributesW(dirPath.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) return dirPath;

    // UAC 管理员提权会话下，映射网络盘（如 Z:\）可能被拆分令牌隔离而无法直接通过盘符访问；
    // 自动通过 WNetGetConnectionW 与 HKCU\Network\<盘符>\RemotePath 解析为真实 UNC 路径 \\server\share\...
    if (dirPath.size() >= 2 && dirPath[1] == L':' && std::iswalpha(dirPath[0])) {
        wchar_t drv = static_cast<wchar_t>(std::towupper(dirPath[0]));
        wchar_t localName[4] = { drv, L':', L'\0', L'\0' };
        std::wstring remoteRoot;

        wchar_t uncBuf[1024] = {};
        DWORD uncLen = ARRAYSIZE(uncBuf);
        if (WNetGetConnectionW(localName, uncBuf, &uncLen) == NO_ERROR && uncBuf[0] == L'\\') {
            remoteRoot = uncBuf;
        }
        if (remoteRoot.empty()) {
            std::wstring regPath = std::wstring(L"Network\\") + drv;
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, regPath.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
                wchar_t valBuf[1024] = {};
                DWORD valBytes = sizeof(valBuf);
                DWORD valType = 0;
                if (RegQueryValueExW(hKey, L"RemotePath", nullptr, &valType, reinterpret_cast<LPBYTE>(valBuf), &valBytes) == ERROR_SUCCESS &&
                    (valType == REG_SZ || valType == REG_EXPAND_SZ) && valBuf[0] == L'\\') {
                    remoteRoot = valBuf;
                }
                RegCloseKey(hKey);
            }
        }
        if (!remoteRoot.empty()) {
            while (!remoteRoot.empty() && remoteRoot.back() == L'\\') remoteRoot.pop_back();
            std::wstring tail = (dirPath.size() > 2) ? dirPath.substr(2) : L"";
            if (tail.empty()) tail = L"\\";
            else if (tail.front() != L'\\') tail.insert(tail.begin(), L'\\');
            std::wstring candidate = remoteRoot + tail;
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
                return candidate;
            }
        }
    }
    return dirPath;
}

void InvalidateNetScanCacheForPath(const std::wstring& dirPath) {
    std::lock_guard lock(g_app.dataMutex);
    if (_wcsicmp(g_app.lastNonNtfsPath.c_str(), dirPath.c_str()) == 0) {
        g_app.lastNonNtfsPath.clear();
    }
    auto& cache = g_app.netScanCache;
    cache.erase(std::remove_if(cache.begin(), cache.end(), [&](const NetScanCacheEntry& e) {
        return _wcsicmp(e.path.c_str(), dirPath.c_str()) == 0;
    }), cache.end());
}

void RunNonNtfsOnDemandScan(const std::wstring& dirPath) {
    if (dirPath.empty()) return;
    uint64_t myGen = g_app.nonNtfsScanGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    g_app.nonNtfsScanBusy.store(true, std::memory_order_release);

    bool ignHidden = false, ignSys = false;
    int prof = 0, maxDepth = 2, maxSec = 5;
    {
        std::shared_lock lock(g_app.settingsMutex);
        ignHidden = g_app.settings.ignoreHiddenItems;
        ignSys    = g_app.settings.ignoreSystemItems;
        prof      = std::clamp(g_app.settings.netScanProfile, 0, 3);
        maxDepth  = std::clamp(g_app.settings.netScanMaxDepth, 1, 32);
        maxSec    = std::clamp(g_app.settings.netScanMaxSec, 2, 60);
    }
    // 根据护服档位自动匹配条目上限与批次节流休眠，彻底避免高 IOPS 冲击共享服务器/NAS
    size_t maxEntriesBudget = (prof == 0) ? 15000u : ((prof == 1) ? 50000u : ((prof == 2) ? 200000u : 80000u));
    DWORD  paceSleepMs      = (prof == 0) ? 12u    : ((prof == 1) ? 6u     : ((prof == 2) ? 2u      : 8u));
    uint64_t maxElapsedMs   = static_cast<uint64_t>(maxSec) * 1000ULL;

    std::thread([dirPath, myGen, ignHidden, ignSys, maxDepth, maxEntriesBudget, maxElapsedMs, paceSleepMs]() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        auto isCancelled = [&]() {
            return !g_app.running.load(std::memory_order_relaxed) ||
                   g_app.nonNtfsScanGen.load(std::memory_order_acquire) != myGen;
        };

        std::wstring scanRoot = ResolveAccessibleScanPath(dirPath);
        if (!scanRoot.empty() && scanRoot.back() == L'\\' && scanRoot.size() > 3 && !(scanRoot[0] == L'\\' && scanRoot[1] == L'\\')) {
            scanRoot.pop_back();
        }

        auto makePattern = [](const std::wstring& base) -> std::wstring {
            std::wstring p = base;
            if (!p.empty() && p.back() != L'\\') p.push_back(L'\\');
            p += L"*";
            return p;
        };

        std::vector<fsbar::engine::ChildEntry> items;
        uint64_t total = 0;
        DWORD rootErr = 0;
        bool hitLimit = false;

        WIN32_FIND_DATAW fd{};
        std::wstring rootPat = makePattern(scanRoot);
        HANDLE hFind = FindFirstFileExW(rootPat.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind == INVALID_HANDLE_VALUE) {
            hFind = FindFirstFileW(rootPat.c_str(), &fd);
        }
        if (hFind == INVALID_HANDLE_VALUE) {
            rootErr = GetLastError();
        } else {
            int topGuard = 0;
            do {
                if (isCancelled()) break;
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                if (ignHidden && (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
                if (ignSys && (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)) continue;
                bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                uint64_t sz = 0;
                if (!isDir) {
                    sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                    total += sz;
                }
                items.push_back({ fd.cFileName, sz, isDir, 0.0f });
            } while (FindNextFileW(hFind, &fd) && ++topGuard < 4000);
            FindClose(hFind);
        }

        if (isCancelled()) return;

        if (rootErr != 0) {
            PushDiagCode(L"NET_SCAN_FAIL", static_cast<int>(rootErr),
                         L"Cannot enumerate directory: " + scanRoot);
            if (g_app.nonNtfsScanGen.load(std::memory_order_acquire) == myGen) {
                g_app.nonNtfsScanBusy.store(false, std::memory_order_release);
                if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                    PostMessageW(g_app.hwndBar, WM_APP_STATE_SYNC, 0, static_cast<LPARAM>(rootErr));
                }
            }
            return;
        }

        auto publishSnapshot = [&](bool isFinal) {
            if (isCancelled()) return;
            std::vector<fsbar::engine::ChildEntry> snapItems = items;
            for (auto& it : snapItems) {
                it.ratio = (total > 0) ? static_cast<float>(static_cast<double>(it.size) / static_cast<double>(total)) : 0.0f;
            }
            std::sort(snapItems.begin(), snapItems.end(), [](const fsbar::engine::ChildEntry& a, const fsbar::engine::ChildEntry& b) {
                if (a.size != b.size) return a.size > b.size;
                return a.name < b.name;
            });
            if (snapItems.size() > 16) snapItems.resize(16);

            {
                std::lock_guard lock(g_app.dataMutex);
                g_app.lastNonNtfsPath         = dirPath;
                g_app.sharedData.currentPath  = dirPath;
                g_app.sharedData.dirTotalSize = total;
                g_app.sharedData.isApprox     = hitLimit;
                g_app.sharedData.entries      = snapItems;
                g_app.sharedData.queryState   = 0;

                if (isFinal) {
                    auto& cache = g_app.netScanCache;
                    cache.erase(std::remove_if(cache.begin(), cache.end(), [&](const NetScanCacheEntry& e) {
                        return _wcsicmp(e.path.c_str(), dirPath.c_str()) == 0;
                    }), cache.end());
                    if (cache.size() >= 32) cache.erase(cache.begin());
                    cache.push_back({ dirPath, total, std::move(snapItems), hitLimit, GetTickCount64() });
                }
            }
            if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                PostMessageW(g_app.hwndBar, WM_APP_DATA_READY, 0, 0);
                if (isFinal) PostMessageW(g_app.hwndBar, WM_APP_STATE_SYNC, 1, 0);
            }
        };

        // 迭代深度优先递归统计（单线程 + 批次节流让步 + 深度/条目/耗时三重安全阀）
        uint64_t scanStartMs    = GetTickCount64();
        uint64_t lastPublishMs  = scanStartMs;
        size_t   visitedEntries = items.size();
        size_t   dirsScanned    = 0;

        for (auto& topItem : items) {
            if (isCancelled()) return;
            if (!topItem.isDirectory) continue;
            if (visitedEntries >= maxEntriesBudget || (GetTickCount64() - scanStartMs) >= maxElapsedMs) {
                hitLimit = true;
                break;
            }

            std::wstring subRoot = scanRoot;
            if (!subRoot.empty() && subRoot.back() != L'\\') subRoot.push_back(L'\\');
            subRoot += topItem.name;

            DWORD subAttr = GetFileAttributesW(subRoot.c_str());
            if (subAttr != INVALID_FILE_ATTRIBUTES && (subAttr & FILE_ATTRIBUTE_REPARSE_POINT)) continue;

            std::vector<std::pair<std::wstring, int>> dirStack;
            dirStack.reserve(64);
            dirStack.emplace_back(std::move(subRoot), 1);

            uint64_t subTotal = 0;
            while (!dirStack.empty()) {
                if (isCancelled()) return;
                if (visitedEntries >= maxEntriesBudget || (GetTickCount64() - scanStartMs) >= maxElapsedMs) {
                    hitLimit = true;
                    break;
                }

                auto [curDir, curDepth] = std::move(dirStack.back());
                dirStack.pop_back();

                // 批次节流：每枚举 120 个目录主动让步，平滑压低对共享服务器/NAS 的元数据 IOPS
                if (paceSleepMs > 0 && (++dirsScanned % 120) == 0) {
                    Sleep(paceSleepMs);
                    if (isCancelled()) return;
                }

                WIN32_FIND_DATAW sfd{};
                std::wstring pat = makePattern(curDir);
                HANDLE hs = FindFirstFileExW(pat.c_str(), FindExInfoBasic, &sfd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
                if (hs == INVALID_HANDLE_VALUE) continue;

                do {
                    if (wcscmp(sfd.cFileName, L".") == 0 || wcscmp(sfd.cFileName, L"..") == 0) continue;
                    if (++visitedEntries >= maxEntriesBudget) {
                        hitLimit = true;
                        break;
                    }
                    if (ignHidden && (sfd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
                    if (ignSys && (sfd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)) continue;

                    if (sfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                        if ((sfd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                            if (curDepth < maxDepth && dirStack.size() < 4096) {
                                std::wstring child = curDir;
                                if (!child.empty() && child.back() != L'\\') child.push_back(L'\\');
                                child += sfd.cFileName;
                                dirStack.emplace_back(std::move(child), curDepth + 1);
                            } else {
                                hitLimit = true;
                            }
                        }
                    } else {
                        uint64_t fsz = (static_cast<uint64_t>(sfd.nFileSizeHigh) << 32) | sfd.nFileSizeLow;
                        subTotal += fsz;
                    }
                } while (FindNextFileW(hs, &sfd));
                FindClose(hs);
            }

            topItem.size = subTotal;
            total += subTotal;

            uint64_t nowMs = GetTickCount64();
            if (nowMs - lastPublishMs >= 700) {
                lastPublishMs = nowMs;
                publishSnapshot(false);
            }
        }

        if (isCancelled()) return;
        if (g_app.nonNtfsScanGen.load(std::memory_order_acquire) == myGen) {
            g_app.nonNtfsScanBusy.store(false, std::memory_order_release);
        }
        publishSnapshot(true);
    }).detach();
}

void AddOwnerDrawQuickMenuItem(HMENU menu, UINT id, const std::wstring& text, bool isSep = false) {
    size_t idx = g_app.activeQuickMenu.size();
    g_app.activeQuickMenu.push_back({ id, text, isSep });
    AppendMenuW(menu, MF_OWNERDRAW | (isSep ? MF_SEPARATOR : 0),
                isSep ? 0 : id,
                reinterpret_cast<LPCWSTR>(static_cast<uintptr_t>(idx + 1)));
}

void ShowSegmentQuickMenu(HWND hwnd, const BarSegment& seg, POINT screenPt) {
    ScopedUiPhase uiPhase(L"ShowSegmentQuickMenu");
    g_app.activeQuickMenu.clear();
    HMENU menu = CreatePopupMenu();
    if (seg.isDirectory) {
        AddOwnerDrawQuickMenuItem(menu, kSegMenuVisualChart, TrCur(UiStr::MenuViewRatio));
        AddOwnerDrawQuickMenuItem(menu, 0, L"", true);
    }
    AddOwnerDrawQuickMenuItem(menu, kSegMenuOpen,        seg.isDirectory ? TrCur(UiStr::MenuOpenFolder) : TrCur(UiStr::MenuOpenFile));
    AddOwnerDrawQuickMenuItem(menu, kSegMenuLocate,      TrCur(UiStr::MenuLocate));
    AddOwnerDrawQuickMenuItem(menu, kSegMenuCopyPath,    TrCur(UiStr::MenuCopyPath));
    AddOwnerDrawQuickMenuItem(menu, kSegMenuProps,       TrCur(UiStr::MenuProps));
    AddOwnerDrawQuickMenuItem(menu, 0, L"", true);
    AddOwnerDrawQuickMenuItem(menu, kSegMenuNativeShell, TrCur(UiStr::MenuNativeShell));

    g_app.keepBarAliveUntilMs = GetTickCount64() + 1200;
    UINT cmd = 0;
    bool midCaptured = false;
    POINT midPt{};
    {
        ScopedUiModalGuard modalGuard;
        ScopedMenuMiddleClickHook mHook(hwnd);
        SetForegroundWindow(hwnd);
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_BOTTOMALIGN | TPM_LEFTALIGN, screenPt.x, screenPt.y, 0, hwnd, nullptr);
        midCaptured = ScopedMenuMiddleClickHook::s_captured;
        midPt = ScopedMenuMiddleClickHook::s_pt;
    }
    g_app.keepBarAliveUntilMs = GetTickCount64() + 1200;
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    g_app.activeQuickMenu.clear();
    if (cmd == 0 && (midCaptured || (GetAsyncKeyState(VK_MBUTTON) & 0x8000))) {
        if (!midCaptured) GetCursorPos(&midPt);
        PushDiagCode(L"MENU_MCLICK_FWD", 1, L"Forwarded middle-click while segment menu open");
        PostMessageW(hwnd, WM_APP_DEFERRED_MCLICK, static_cast<WPARAM>(midPt.x), static_cast<LPARAM>(midPt.y));
        return;
    }

    if (cmd == kSegMenuVisualChart && seg.isDirectory) {
        ShowSubdirVisualPopup(seg.fullPath, screenPt, 0);
    } else if (cmd == kSegMenuOpen) {
        LaunchShellOpenAsync(seg.fullPath);
    } else if (cmd == kSegMenuLocate) {
        std::wstring arg = L"/select,\"" + seg.fullPath + L"\"";
        LaunchShellOpenAsync(L"explorer.exe", arg);
    } else if (cmd == kSegMenuCopyPath) {
        CopyTextToClipboard(hwnd, seg.fullPath);
    } else if (cmd == kSegMenuProps) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask  = SEE_MASK_INVOKEIDLIST;
        sei.hwnd   = hwnd;
        sei.lpVerb = L"properties";
        sei.lpFile = seg.fullPath.c_str();
        sei.nShow  = SW_SHOW;
        ShellExecuteExW(&sei);
    } else if (cmd == kSegMenuNativeShell) {
        ShowNativeShellContextMenu(hwnd, seg.fullPath, screenPt);
    }
}

// 统一鼠标动作执行器（0=打开, 1=占比视图, 2=快捷菜单, 3=系统菜单, 4=复制路径, 5=定位, 6=无操作）
void ExecuteSegmentAction(HWND hwnd, const BarSegment& seg, POINT screenPt, int action) {
    if (seg.isOthers || seg.fullPath.empty()) return;
    switch (action) {
        case 0:
            LaunchShellOpenAsync(seg.fullPath);
            break;
        case 1:
            if (seg.isDirectory) ShowSubdirVisualPopup(seg.fullPath, screenPt, 0);
            else ShowSegmentQuickMenu(hwnd, seg, screenPt);
            break;
        case 2:
            ShowSegmentQuickMenu(hwnd, seg, screenPt);
            break;
        case 3:
            ShowNativeShellContextMenu(hwnd, seg.fullPath, screenPt);
            break;
        case 4:
            CopyTextToClipboard(hwnd, seg.fullPath);
            break;
        case 5: {
            std::wstring arg = L"/select,\"" + seg.fullPath + L"\"";
            LaunchShellOpenAsync(L"explorer.exe", arg);
            break;
        }
        default:
            break;
    }
}

void HandleSegmentLeftClick(HWND hwnd, const BarSegment& seg, POINT screenPt) {
    int mode = 0;
    { std::shared_lock lock(g_app.settingsMutex); mode = g_app.settings.leftClickMode; }
    ExecuteSegmentAction(hwnd, seg, screenPt, mode);
}

void HandleSegmentMiddleClick(HWND hwnd, const BarSegment& seg, POINT screenPt) {
    int mode = 1;
    { std::shared_lock lock(g_app.settingsMutex); mode = g_app.settings.middleClickMode; }
    ExecuteSegmentAction(hwnd, seg, screenPt, mode);
}

void HandleSegmentRightClick(HWND hwnd, const BarSegment& seg, POINT screenPt) {
    int mode = 2;
    { std::shared_lock lock(g_app.settingsMutex); mode = g_app.settings.rightClickMode; }
    ExecuteSegmentAction(hwnd, seg, screenPt, mode);
}

// ----------------------------------------------------------------------------
// UI 线程：零空闲 CPU 定时管理 + 精简底部吸附 + 实时缩放重绘
// ----------------------------------------------------------------------------
void SetTabWatchTimerState(bool active) {
    if (!g_app.hwndBar || g_app.tabTimerActive == active) return;
    g_app.tabTimerActive = active;
    if (active) SetTimer(g_app.hwndBar, kTimerTabWatchId, 150, nullptr);
    else        KillTimer(g_app.hwndBar, kTimerTabWatchId);
}

void HideBarImmediate() {
    g_guideBubble.Hide();
    if (g_app.hwndBar) KillTimer(g_app.hwndBar, kTimerGuideBarId);
    if (g_app.hwndBar && (g_app.barVisible || IsWindowVisible(g_app.hwndBar))) {
        ShowWindow(g_app.hwndBar, SW_HIDE);
    }
    g_app.barVisible = false;
    g_app.lastBarAnchorHwnd = nullptr;
    g_app.barBackBuffer.Release();
    SetTabWatchTimerState(false);
    SyncVisualStateAndTrayIcon();
}

bool IsPopupMenuOrFlyoutWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t cls[96] = {};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return false;
    return (_wcsicmp(cls, L"#32768") == 0 ||
            _wcsicmp(cls, L"Xaml_WindowedPopupClass") == 0 ||
            _wcsicmp(cls, L"PopupHost") == 0 ||
            _wcsicmp(cls, L"Auto-Suggest Dropdown") == 0 ||
            _wcsicmp(cls, L"ComboLBox") == 0 ||
            _wcsicmp(cls, L"DropDown") == 0);
}

bool IsGhostOrShadowWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return true;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return true;
    LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOPMOST) != 0) return true;
    if ((exStyle & WS_EX_TRANSPARENT) != 0) return true;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return true;
    }
    if (exStyle & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 45) {
            return true;
        }
    }
    RECT rc{};
    if (GetWindowRect(hwnd, &rc)) {
        if ((rc.right - rc.left) <= 2 || (rc.bottom - rc.top) <= 2) return true;
    }
    wchar_t cls[96] = {};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0) {
        if (_wcsicmp(cls, L"SysShadow") == 0 ||
            _wcsicmp(cls, L"tooltips_class32") == 0 ||
            _wcsicmp(cls, L"MSCTFIME UI") == 0 ||
            _wcsicmp(cls, L"IME") == 0) {
            return true;
        }
    }
    return false;
}

bool IsBarAboveAnchor(HWND anchorHwnd) {
    if (!g_app.hwndBar || !anchorHwnd) return false;
    for (HWND w = GetWindow(anchorHwnd, GW_HWNDPREV); w != nullptr; w = GetWindow(w, GW_HWNDPREV)) {
        if (w == g_app.hwndBar) return true;
    }
    return false;
}

bool IsTransientShellWindow(HWND hwnd, HWND prevExplorer = nullptr) {
    if (!hwnd) return true;
    if (prevExplorer && IsWindow(prevExplorer)) {
        if (GetWindow(hwnd, GW_OWNER) == prevExplorer || GetAncestor(hwnd, GA_ROOTOWNER) == prevExplorer) {
            return true;
        }
    }
    wchar_t cls[96] = {};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return false;
    return (_wcsicmp(cls, L"TaskSwitchingWnd") == 0 ||
            _wcsicmp(cls, L"MultitaskingViewFrame") == 0 ||
            _wcsicmp(cls, L"XamlExplorerHostIslandWindow") == 0 ||
            _wcsicmp(cls, L"Xaml_WindowedPopupClass") == 0 ||
            _wcsicmp(cls, L"PopupHost") == 0 ||
            _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            _wcsicmp(cls, L"Auto-Suggest Dropdown") == 0 ||
            _wcsicmp(cls, L"ComboLBox") == 0 ||
            _wcsicmp(cls, L"DropDown") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
            _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
            _wcsicmp(cls, L"NotifyIconOverflowWindow") == 0 ||
            _wcsicmp(cls, L"TaskListThumbnailWnd") == 0 ||
            _wcsicmp(cls, L"Shell_InputSwitchTopLevelWindow") == 0 ||
            _wcsicmp(cls, L"OperationStatusWindow") == 0 ||
            _wcsicmp(cls, L"SysShadow") == 0 ||
            _wcsicmp(cls, L"MSCTFIME UI") == 0 ||
            _wcsicmp(cls, L"IME") == 0 ||
            _wcsicmp(cls, L"#32768") == 0);
}

void ApplyBarOpacity() {
    if (!g_app.hwndBar) return;
    int alpha = 248;
    {
        std::shared_lock lock(g_app.settingsMutex);
        alpha = g_app.settings.barOpacity;
    }
    SetLayeredWindowAttributes(g_app.hwndBar, 0, static_cast<BYTE>(std::clamp(alpha, 100, 255)), LWA_ALPHA);
}

bool IsOwnAppWindowOrOwnedDialog(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

bool IsExplorerVisiblyUnoccluded(HWND expHwnd) {
    if (!expHwnd || !IsWindow(expHwnd) || !IsWindowVisible(expHwnd) || IsIconic(expHwnd)) return false;
    RECT expRc{};
    if (FAILED(DwmGetWindowAttribute(expHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
        GetWindowRect(expHwnd, &expRc);
    }
    int expW = expRc.right - expRc.left;
    int expH = expRc.bottom - expRc.top;
    if (expW <= 40 || expH <= 40) return false;

    // 采样资源管理器底边贴靠区 3 点及中心点，判断其是否被其他应用程序完全遮挡
    POINT pts[4] = {
        { expRc.left + expW / 2,       expRc.top + expH / 2 },
        { expRc.left + expW / 4,       expRc.bottom - 18 },
        { expRc.left + expW / 2,       expRc.bottom - 18 },
        { expRc.left + (expW * 3) / 4, expRc.bottom - 18 }
    };
    bool covered[4] = { false, false, false, false };

    for (HWND cur = GetWindow(expHwnd, GW_HWNDPREV); cur != nullptr; cur = GetWindow(cur, GW_HWNDPREV)) {
        if (!IsWindowVisible(cur) || IsIconic(cur)) continue;
        if (IsOwnAppWindowOrOwnedDialog(cur)) continue;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(cur, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) continue;
        LONG exStyle = GetWindowLongW(cur, GWL_EXSTYLE);
        if (exStyle & WS_EX_LAYERED) {
            BYTE alpha = 255;
            DWORD flags = 0;
            if (GetLayeredWindowAttributes(cur, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 40) continue;
        }
        RECT curRc{};
        if (FAILED(DwmGetWindowAttribute(cur, DWMWA_EXTENDED_FRAME_BOUNDS, &curRc, sizeof(curRc)))) {
            GetWindowRect(cur, &curRc);
        }
        if (curRc.right <= curRc.left || curRc.bottom <= curRc.top) continue;
        for (int i = 0; i < 4; ++i) {
            if (!covered[i] && PtInRect(&curRc, pts[i])) covered[i] = true;
        }
        // 底边贴靠区全部被遮挡，或中心与大半底边被遮挡时视为不可见
        int botCov = (covered[1] ? 1 : 0) + (covered[2] ? 1 : 0) + (covered[3] ? 1 : 0);
        if (botCov == 3 || (covered[0] && botCov >= 2)) return false;
    }
    return true;
}

HWND FindAnyVisibleExplorerWindow(bool requireUnoccluded = false) {
    struct FindCtx { HWND found = nullptr; bool requireUnoccluded = false; } ctx{ nullptr, requireUnoccluded };
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<FindCtx*>(lp);
        if (IsWindowVisible(h) && !IsIconic(h) && IsExplorerWindow(h)) {
            if (!c->requireUnoccluded || IsExplorerVisiblyUnoccluded(h)) {
                c->found = h;
                return FALSE;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

void SyncBarPositionImmediate(HWND explorerHwnd, bool forceRepaint = false) {
    ScopedUiPhase uiPhase(L"SyncBarPositionImmediate");
    bool settingsOpen = (g_app.hwndSettings && IsWindow(g_app.hwndSettings) && IsWindowVisible(g_app.hwndSettings) && !IsIconic(g_app.hwndSettings));
    bool settingsInFg = settingsOpen && IsOwnAppWindowOrOwnedDialog(GetForegroundWindow());
    if (!g_app.hwndBar || (!g_app.barEnabled.load() && !settingsInFg)) { HideBarImmediate(); return; }

    int barHBase = 36, dockMode = 0;
    std::wstring ignRules;
    {
        std::shared_lock lock(g_app.settingsMutex);
        barHBase = g_app.settings.barHeight;
        dockMode = g_app.settings.bottomDockMode;
        ignRules = g_app.settings.ignoredPaths;
    }

    // 若当前路径命中忽略目录规则（且不在设置前台预览态，且属于同一资源管理器窗口的实时路径），自动隐藏空间条
    if (!settingsInFg && explorerHwnd && explorerHwnd == g_app.lastBarAnchorHwnd &&
        !g_app.uiData.currentPath.empty() && IsPathIgnored(g_app.uiData.currentPath, ignRules)) {
        HideBarImmediate();
        return;
    }

    // 确定吸附宿主窗口：当设置窗口位于前台时，始终稳定吸附在设置窗口下方作为实时预览（绝不乱跳或被设置窗口遮挡）；
    // 当切回资源管理器时立即恢复紧贴活动资源管理器窗口
    HWND anchorHwnd = explorerHwnd;
    bool previewOnSettings = false;
    if (settingsInFg) {
        anchorHwnd = g_app.hwndSettings;
        previewOnSettings = true;
    } else if (!anchorHwnd || !IsWindow(anchorHwnd) || IsIconic(anchorHwnd)) {
        HideBarImmediate();
        return;
    }

    float dpiScale = GetDpiScale(anchorHwnd);
    int barH = std::max(24, ScalePx(barHBase, dpiScale));

    RECT expRc{};
    if (FAILED(DwmGetWindowAttribute(anchorHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
        GetWindowRect(anchorHwnd, &expRc);
    }

    HMONITOR hMon = MonitorFromWindow(anchorHwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    RECT workRc = expRc;
    if (GetMonitorInfoW(hMon, &mi)) workRc = mi.rcWork;

    bool isMax = (IsZoomed(anchorHwnd) != FALSE);
    RECT refRc = expRc;
    if (isMax) {
        refRc.left   = std::max(expRc.left, workRc.left);
        refRc.right  = std::min(expRc.right, workRc.right);
        refRc.top    = std::max(expRc.top, workRc.top);
        refRc.bottom = std::min(expRc.bottom, workRc.bottom);
    }

    int barW = std::max(ScalePx(280, dpiScale), static_cast<int>(refRc.right - refRc.left) - 2);
    int left = refRc.left + 1;
    int top  = 0;
    if (previewOnSettings) {
        if (isMax) {
            // 设置窗口最大化/全屏时，固定贴靠在底部预留预览带内，绝不遮挡标签栏和底部按钮
            top = refRc.bottom - barH - 2;
        } else {
            // 非最大化时始终紧贴设置窗口外部正下方，绝不覆盖“保存/取消/恢复默认”按钮；若下方空间不足则自动放到正上方
            int gapPx = ScalePx(6, dpiScale);
            top = refRc.bottom + gapPx;
            if (top + barH > workRc.bottom) {
                if (refRc.top - barH - gapPx >= workRc.top) top = refRc.top - barH - gapPx;
                else top = workRc.bottom - barH;
            }
        }
    } else {
        top = (dockMode == 0) ? (refRc.bottom - barH - 1) : (refRc.bottom + 1);
        if (top + barH > workRc.bottom) top = std::max(workRc.top, workRc.bottom - barH);
    }
    if (top < workRc.top) top = workRc.top;

    // 计算普通层 Z 序位置：跳过所有阴影/透明/幽灵/DWM 隐藏层，避免空间条被夹在半透明层后变暗或被遮挡
    bool anchorTopmost = (GetWindowLongW(anchorHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    HWND insertAfter = HWND_TOP;
    if (anchorTopmost) {
        insertAfter = HWND_TOPMOST;
    } else {
        HWND fgNow = GetForegroundWindow();
        bool anchorIsFg = (fgNow == anchorHwnd) || previewOnSettings;
        HWND above = GetWindow(anchorHwnd, GW_HWNDPREV);
        while (above) {
            bool skip = (above == g_app.hwndBar) || IsGhostOrShadowWindow(above);
            // 当宿主本身就在前台时，仅避让真实的右键菜单/Win11 弹层（绝不排到其他普通背景窗口下方）
            if (!skip && anchorIsFg && !IsPopupMenuOrFlyoutWindow(above) && !IsOwnAppWindowOrOwnedDialog(above)) {
                skip = true;
            }
            if (!skip) break;
            above = GetWindow(above, GW_HWNDPREV);
        }
        insertAfter = above ? above : HWND_TOP;
    }

    // 使用系统真实可见性 IsWindowVisible 校正状态（防止 Win+D / 桌面切换导致 barVisible 假阳性永久隐藏）
    bool wasVisible = g_app.barVisible && (IsWindowVisible(g_app.hwndBar) != FALSE);
    bool anchorChanged = (anchorHwnd != g_app.lastBarAnchorHwnd);
    bool zNeedsFix = !wasVisible || anchorChanged;
    if (wasVisible && !IsBarAboveAnchor(anchorHwnd)) {
        zNeedsFix = true;
    }

    RECT newRc{ left, top, left + barW, top + barH };
    RECT actualRc{};
    bool hasActualRc = (GetWindowRect(g_app.hwndBar, &actualRc) != FALSE);
    int oldW = g_app.lastBarRect.right - g_app.lastBarRect.left;
    int oldH = g_app.lastBarRect.bottom - g_app.lastBarRect.top;
    bool drifted = hasActualRc && (std::abs(actualRc.left - newRc.left) > 2 || std::abs(actualRc.top - newRc.top) > 2 ||
                                   std::abs((actualRc.right - actualRc.left) - barW) > 2 ||
                                   std::abs((actualRc.bottom - actualRc.top) - barH) > 2);
    bool sizeChanged = !wasVisible || drifted || (barW != oldW) || (barH != oldH);
    bool posChanged  = !wasVisible || drifted || (newRc.left != g_app.lastBarRect.left) || (newRc.top != g_app.lastBarRect.top);

    if (posChanged || sizeChanged || forceRepaint || zNeedsFix) {
        if (!anchorTopmost && (GetWindowLongW(g_app.hwndBar, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
            SetWindowPos(g_app.hwndBar, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            zNeedsFix = true;
        }
        if (!wasVisible || forceRepaint || zNeedsFix) {
            ApplyBarOpacity();
        }
        UINT swpFlags = SWP_NOACTIVATE | SWP_NOSENDCHANGING;
        if (!zNeedsFix)  swpFlags |= SWP_NOZORDER;
        if (!wasVisible) swpFlags |= SWP_SHOWWINDOW;
        if (!posChanged) swpFlags |= SWP_NOMOVE;
        if (!sizeChanged) {
            swpFlags |= SWP_NOSIZE;
            // 仅在纯平移拖动（Z 序未变、尺寸未变、原本可见）时启用 SWP_NOREDRAW；Z 序修复时必须正常重绘防止 DWM 变暗残帧
            if (wasVisible && !forceRepaint && !zNeedsFix) swpFlags |= SWP_NOREDRAW;
        }
        SetWindowPos(
            g_app.hwndBar, zNeedsFix ? insertAfter : nullptr,
            newRc.left, newRc.top, barW, barH,
            swpFlags
        );
        // 兜底校验：后台进程长时间待机后，Windows 前台锁机制会忽略非前台进程的 HWND_TOP；
        // 使用瞬时 TOPMOST -> NOTOPMOST 原子置顶法，确保空间条 100% 浮现到资源管理器上方且不抢占常驻置顶层
        if (!IsWindowVisible(g_app.hwndBar) || !IsBarAboveAnchor(anchorHwnd)) {
            ShowWindow(g_app.hwndBar, SW_SHOWNOACTIVATE);
            if (anchorTopmost) {
                SetWindowPos(g_app.hwndBar, HWND_TOPMOST, newRc.left, newRc.top, barW, barH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            } else {
                SetWindowPos(g_app.hwndBar, HWND_TOPMOST,   newRc.left, newRc.top, barW, barH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                SetWindowPos(g_app.hwndBar, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            ApplyBarOpacity();
        }
        g_app.lastBarRect = newRc;
        g_app.lastBarAnchorHwnd = anchorHwnd;
        g_app.barVisible = (IsWindowVisible(g_app.hwndBar) != FALSE);
        SetTabWatchTimerState(g_app.barVisible);
        if (sizeChanged || forceRepaint || !wasVisible || zNeedsFix) {
            InvalidateRect(g_app.hwndBar, nullptr, FALSE);
            if (!wasVisible) UpdateWindow(g_app.hwndBar);
        }
    }
}

void CheckActiveExplorerAndTabOnUiThread() {
    ScopedUiPhase uiPhase(L"CheckActiveExplorerAndTab");
    bool settingsActive = (g_app.hwndSettings && IsWindow(g_app.hwndSettings) &&
                           IsWindowVisible(g_app.hwndSettings) && !IsIconic(g_app.hwndSettings));
    HWND fg = GetForegroundWindow();
    bool ownFg = IsOwnAppWindowOrOwnedDialog(fg);

    if (!g_app.barEnabled.load() && !(settingsActive && ownFg)) {
        HideBarImmediate();
        RefreshTrayIconForState(AppVisualState::Idle);
        return;
    }

    HWND explorerHwnd = nullptr;
    if (ownFg) {
        // 当设置窗口在前台时，始终在设置窗口下方保持稳定的实时预览（不抢占资源管理器位置）
        if (settingsActive) {
            SyncBarPositionImmediate(nullptr, true);
            return;
        }
        explorerHwnd = g_app.targetExplorer.load();
    } else if (HWND fgExp = ResolveExplorerRootWindow(fg)) {
        explorerHwnd = fgExp;
    }

    if (!explorerHwnd || !IsWindow(explorerHwnd) || IsIconic(explorerHwnd)) {
        if (settingsActive && ownFg) {
            SyncBarPositionImmediate(nullptr, true);
            return;
        }
        // 连续中键/右键操作、菜单展开期间（uiModalDepth > 0）或短暂焦点过渡期，若原资源管理器仍可见则绝不隐藏空间条
        HWND prevValidExp = g_app.targetExplorer.load();
        bool modalActive = (g_app.uiModalDepth.load(std::memory_order_relaxed) > 0);
        bool transientFg = modalActive || IsTransientShellWindow(fg, prevValidExp);
        bool inGrace = transientFg || (GetTickCount64() < g_app.keepBarAliveUntilMs);
        if (inGrace && prevValidExp && IsWindow(prevValidExp) && IsWindowVisible(prevValidExp) && !IsIconic(prevValidExp)) {
            if (transientFg && g_app.hwndBar) {
                SetTimer(g_app.hwndBar, kTimerHideGraceId, 260, nullptr);
            }
            SyncBarPositionImmediate(prevValidExp, false);
            return;
        }
        g_app.targetExplorer.store(nullptr);
        g_app.targetTab.store(nullptr);
        HideBarImmediate();
        return;
    }

    HWND activeTab = GetActiveExplorerTabHwnd(explorerHwnd);
    HWND prevExp   = g_app.targetExplorer.exchange(explorerHwnd);
    HWND prevTab   = g_app.targetTab.exchange(activeTab);

    SyncBarPositionImmediate(explorerHwnd);

    if ((explorerHwnd != prevExp || activeTab != prevTab) && g_app.wakeBgEvent) {
        PushDiagEvent(L"切换活动资源管理器或标签页");
        SetEvent(g_app.wakeBgEvent);
    }
}

void CALLBACK WinEventProc(
    HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD
) {
    if (!g_app.hwndBar || !g_app.running.load()) return;

    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (idObject == OBJID_WINDOW && idChild == CHILDID_SELF && hwnd != nullptr) {
            if (hwnd == g_app.targetExplorer.load()) {
                SyncBarPositionImmediate(hwnd);
            } else if (g_app.hwndSettings && hwnd == g_app.hwndSettings && !IsIconic(hwnd) && IsOwnAppWindowOrOwnedDialog(GetForegroundWindow())) {
                SyncBarPositionImmediate(g_app.targetExplorer.load(), false);
            }
        }
        return;
    }

    if (event == EVENT_SYSTEM_FOREGROUND ||
        event == EVENT_SYSTEM_MINIMIZESTART ||
        event == EVENT_SYSTEM_MINIMIZEEND ||
        event == EVENT_SYSTEM_MOVESIZEEND ||
        event == EVENT_SYSTEM_MENUEND ||
        event == EVENT_SYSTEM_MENUPOPUPEND ||
        event == EVENT_SYSTEM_CAPTUREEND ||
        event == EVENT_SYSTEM_SWITCHEND) {
        CheckActiveExplorerAndTabOnUiThread();
        return;
    }

    if (event == EVENT_OBJECT_FOCUS ||
        event == EVENT_OBJECT_NAMECHANGE || event == EVENT_OBJECT_SHOW ||
        event == EVENT_OBJECT_REORDER || event == EVENT_OBJECT_SELECTION ||
        event == EVENT_OBJECT_SELECTIONWITHIN) {
        HWND curExp = g_app.targetExplorer.load();
        if (curExp && (hwnd == curExp || GetAncestor(hwnd, GA_ROOT) == curExp)) {
            // 点击已处于前台的资源管理器内部时，系统会把资源管理器提到空间条之上且不发 FOREGROUND；此处零延迟立即拉回 Z 序
            if (g_app.barEnabled.load() && (!g_app.barVisible || !IsWindowVisible(g_app.hwndBar) || !IsBarAboveAnchor(curExp))) {
                SyncBarPositionImmediate(curExp, false);
            }
            HWND activeTab = GetActiveExplorerTabHwnd(curExp);
            g_app.targetTab.store(activeTab);
            // 60ms 节流合并高频事件风暴，显著降低后台 COM 查询 CPU 占用
            uint64_t now = GetTickCount64();
            uint64_t prev = g_app.lastWakeTickMs.load();
            if (now - prev >= 60 && g_app.wakeBgEvent) {
                g_app.lastWakeTickMs.store(now);
                SetEvent(g_app.wakeBgEvent);
            }
        } else if ((event == EVENT_OBJECT_FOCUS || event == EVENT_OBJECT_SHOW) && hwnd && ResolveExplorerRootWindow(hwnd)) {
            CheckActiveExplorerAndTabOnUiThread();
        }
    }
}

// ----------------------------------------------------------------------------
// 后台数据线程（无资源管理器前台时 INFINITE 深度休眠，0.00% CPU）
// ----------------------------------------------------------------------------
void BackgroundDataLoop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    IShellWindows* pShellWindows = nullptr;
    CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));

    auto isExternalOrNetworkPath = [](const std::wstring& p) -> bool {
        if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') return true;
        if (p.size() >= 2 && p[1] == L':' && std::iswalpha(p[0])) {
            wchar_t drv = static_cast<wchar_t>(std::towupper(p[0]));
            std::wstring root = std::wstring(1, drv) + L":\\";
            UINT dt = GetDriveTypeW(root.c_str());
            if (dt != DRIVE_FIXED) return true;
            if (g_app.volumes.IsDriveExternal(drv)) return true;
        }
        return false;
    };

    std::wstring lastPath, lastSelPath;
    std::wstring pendingDelayPath;
    uint64_t pendingDelaySinceMs = 0;
    std::wstring lastAutoNonNtfsPath;
    uint64_t lastSelSize = UINT64_MAX;
    int lastState = -1;
    uint64_t lastTotal = UINT64_MAX;
    size_t lastEntryCount = SIZE_MAX;

    g_app.bgThreadId.store(GetCurrentThreadId(), std::memory_order_relaxed);
    while (g_app.running.load()) {
        g_app.bgActivePhase.store(L"IdleWait", std::memory_order_relaxed);
        g_app.bgLastTickMs.store(GetTickCount64(), std::memory_order_relaxed);
        HWND expHwnd = g_app.targetExplorer.load();
        // 空闲时 INFINITE 挂起等待事件唤醒；资源管理器活跃时仅 1 秒低频保底刷新
        DWORD waitMs = (expHwnd && g_app.barEnabled.load()) ? (pendingDelayPath.empty() ? 1000 : 400) : INFINITE;
        WaitForSingleObject(g_app.wakeBgEvent, waitMs);
        if (!g_app.running.load()) break;
        g_app.bgLastTickMs.store(GetTickCount64(), std::memory_order_relaxed);

        expHwnd = g_app.targetExplorer.load();
        HWND tabHwnd = g_app.targetTab.load();
        if (!expHwnd || !g_app.barEnabled.load()) continue;
        g_app.bgActivePhase.store(L"QueryExplorerCOM", std::memory_order_relaxed);

        bool wantFile = true, wantFolder = false;
        {
            std::shared_lock lock(g_app.settingsMutex);
            wantFile   = g_app.settings.showSelectedFileInfo;
            wantFolder = g_app.settings.showSelectedFolderInfo;
        }

        if (pShellWindows) {
            long probeCnt = 0;
            HRESULT hrProbe = pShellWindows->get_Count(&probeCnt);
            if (hrProbe == RPC_E_DISCONNECTED || hrProbe == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) || hrProbe == CO_E_OBJNOTCONNECTED) {
                pShellWindows->Release();
                pShellWindows = nullptr;
                PushDiagCode(L"COM_RECONNECT", static_cast<int>(hrProbe), L"Explorer restarted; reconnecting IShellWindows");
            }
        }
        if (!pShellWindows) {
            CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));
        }

        std::wstring path;
        SelectedItemDetails selItem{};
        bool hasPath = GetExplorerTabContext(pShellWindows, expHwnd, tabHwnd, wantFile, wantFolder, path, selItem);
        g_app.bgActivePhase.store(L"QueryMftVolume", std::memory_order_relaxed);
        g_app.bgLastTickMs.store(GetTickCount64(), std::memory_order_relaxed);

        if (selItem.valid && selItem.isDirectory) {
            uint64_t dirSz = 0;
            std::vector<fsbar::engine::ChildEntry> dummy;
            // 单击选中目录/盘符时绝不触发外接盘 MFT 扫描，避免抢占资源管理器打开移动硬盘的磁盘 I/O
            if (g_app.volumes.QueryTop(selItem.fullPath, dirSz, dummy, 1, false) == 0) {
                selItem.itemSize  = dirSz;
                selItem.sizeKnown = true;
            }
        }

        DirDataSnapshot snap{};
        snap.selectedItem = selItem;
        if (hasPath) {
            snap.currentPath = path;
            bool ignHidden = false, ignSys = false;
            int extMode = 1, extDelaySec = 3;
            {
                std::shared_lock lock(g_app.settingsMutex);
                ignHidden   = g_app.settings.ignoreHiddenItems;
                ignSys      = g_app.settings.ignoreSystemItems;
                extMode     = std::clamp(g_app.settings.externalRefreshMode, 0, 3);
                extDelaySec = std::clamp(g_app.settings.externalRefreshDelaySec, 1, 60);
            }
            const size_t fetchCap = (ignHidden || ignSys) ? 48 : 16;
            const bool isExtOrNet = isExternalOrNetworkPath(path);

            if (!isExtOrNet) {
                pendingDelayPath.clear();
                g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                snap.queryState = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries, fetchCap, true);
            } else {
                // 先查询是否已在内存中建好索引（不触发新扫描）
                int q = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries, fetchCap, false);
                if (q == 0 || q == 1) {
                    pendingDelayPath.clear();
                    g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                    snap.queryState = q;
                } else {
                    // 检查 32 路径服务器/非 NTFS 缓存表（按用户设定的缓存有效期复用，切换目录零重复请求）
                    bool hasCachedNonNtfs = false;
                    uint64_t cacheTtlMs = 0;
                    {
                        std::shared_lock lock(g_app.settingsMutex);
                        cacheTtlMs = static_cast<uint64_t>(std::clamp(g_app.settings.netScanCacheMin, 0, 120)) * 60000ULL;
                    }
                    {
                        uint64_t nowMs = GetTickCount64();
                        std::lock_guard lock(g_app.dataMutex);
                        for (auto it = g_app.netScanCache.rbegin(); it != g_app.netScanCache.rend(); ++it) {
                            if (_wcsicmp(it->path.c_str(), path.c_str()) == 0) {
                                if (cacheTtlMs > 0 && (nowMs - it->cachedAtMs) <= cacheTtlMs) {
                                    snap.dirTotalSize = it->totalSize;
                                    snap.entries      = it->entries;
                                    snap.isApprox     = it->isApprox;
                                    snap.queryState   = 0;
                                    hasCachedNonNtfs  = true;
                                }
                                break;
                            }
                        }
                        if (!hasCachedNonNtfs && g_app.lastNonNtfsPath == path && g_app.sharedData.currentPath == path && g_app.sharedData.queryState == 0) {
                            snap.dirTotalSize = g_app.sharedData.dirTotalSize;
                            snap.entries      = g_app.sharedData.entries;
                            snap.isApprox     = g_app.sharedData.isApprox;
                            snap.queryState   = 0;
                            hasCachedNonNtfs  = true;
                        }
                    }
                    if (hasCachedNonNtfs) {
                        pendingDelayPath.clear();
                        g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                    } else if (g_app.nonNtfsScanBusy.load()) {
                        snap.queryState = 1;
                    } else if (extMode == 0) {
                        // 自动刷新：外接 NTFS 走低 I/O MFT，网络/服务器/exFAT 走按需枚举
                        pendingDelayPath.clear();
                        g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                        int q2 = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries, fetchCap, true);
                        if (q2 == 0 || q2 == 1) {
                            snap.queryState = q2;
                        } else if (lastAutoNonNtfsPath != path) {
                            lastAutoNonNtfsPath = path;
                            RunNonNtfsOnDemandScan(path);
                            snap.queryState = 1;
                        } else {
                            snap.queryState = 2;
                        }
                    } else if (extMode == 1) {
                        // 延迟刷新：停留满 N 秒后自动启动扫描，快速浏览切目录零读写
                        uint64_t nowMs = GetTickCount64();
                        if (pendingDelayPath != path) {
                            pendingDelayPath    = path;
                            pendingDelaySinceMs = nowMs;
                        }
                        uint64_t elapsedMs = nowMs - pendingDelaySinceMs;
                        uint64_t targetMs  = static_cast<uint64_t>(extDelaySec) * 1000ULL;
                        if (elapsedMs < targetMs) {
                            int rem = std::max(1, static_cast<int>((targetMs - elapsedMs + 999) / 1000));
                            g_app.extDelayRemainSec.store(rem, std::memory_order_relaxed);
                            snap.queryState = 4; // 延迟倒计时等待态
                        } else {
                            pendingDelayPath.clear();
                            g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                            int q2 = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries, fetchCap, true);
                            if (q2 == 0 || q2 == 1) {
                                snap.queryState = q2;
                            } else if (lastAutoNonNtfsPath != path) {
                                lastAutoNonNtfsPath = path;
                                RunNonNtfsOnDemandScan(path);
                                snap.queryState = 1;
                            } else {
                                snap.queryState = 2;
                            }
                        }
                    } else if (extMode == 2) {
                        // 手动点击刷新：零自动读写，点击空间条即刻触发
                        pendingDelayPath.clear();
                        g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                        snap.queryState = 3;
                    } else {
                        // 禁用外部/网络盘扫描
                        pendingDelayPath.clear();
                        g_app.extDelayRemainSec.store(0, std::memory_order_relaxed);
                        snap.queryState = 5;
                    }
                }
            }
            if (snap.queryState == 0 && (ignHidden || ignSys)) {
                std::vector<fsbar::engine::ChildEntry> filtered;
                uint64_t newTotal = 0;
                for (auto& e : snap.entries) {
                    std::wstring fp = path;
                    if (!fp.empty() && fp.back() != L'\\') fp.push_back(L'\\');
                    fp += e.name;
                    DWORD attrs = GetFileAttributesW(fp.c_str());
                    if (attrs != INVALID_FILE_ATTRIBUTES) {
                        if (ignHidden && (attrs & FILE_ATTRIBUTE_HIDDEN)) continue;
                        if (ignSys && (attrs & FILE_ATTRIBUTE_SYSTEM)) continue;
                    }
                    newTotal += e.size;
                    filtered.push_back(std::move(e));
                    if (filtered.size() >= 16) break;
                }
                for (auto& e : filtered) {
                    e.ratio = (newTotal > 0) ? static_cast<float>(static_cast<double>(e.size) / static_cast<double>(newTotal)) : 0.0f;
                }
                snap.dirTotalSize = newTotal;
                snap.entries = std::move(filtered);
            }
        } else {
            snap.queryState = 2;
        }

        static int s_lastDelayRem = -1;
        int curDelayRem = (snap.queryState == 4) ? g_app.extDelayRemainSec.load(std::memory_order_relaxed) : 0;
        bool changed = (snap.currentPath != lastPath) || (curDelayRem != s_lastDelayRem) ||
                       (snap.selectedItem.fullPath != lastSelPath) ||
                       (snap.selectedItem.itemSize != lastSelSize) ||
                       (snap.queryState != lastState) ||
                       (snap.dirTotalSize != lastTotal) ||
                       (snap.entries.size() != lastEntryCount);

        if (changed) {
            s_lastDelayRem = curDelayRem;
            lastPath       = snap.currentPath;
            lastSelPath    = snap.selectedItem.fullPath;
            lastSelSize    = snap.selectedItem.itemSize;
            lastState      = snap.queryState;
            lastTotal      = snap.dirTotalSize;
            lastEntryCount = snap.entries.size();

            {
                std::lock_guard lock(g_app.dataMutex);
                g_app.sharedData = std::move(snap);
            }
            UpdateSharedBreadcrumbInRam();
            if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                PostMessageW(g_app.hwndBar, WM_APP_DATA_READY, 0, 0);
            }
        }
    }

    if (pShellWindows) pShellWindows->Release();
    CoUninitialize();
}

void UpdateNativeTooltip(const std::wstring& text) {
    if (!g_app.hwndTooltip || text == g_app.lastTooltipText) return;
    g_app.lastTooltipText = text;

    TOOLINFOW ti{};
    ti.cbSize   = sizeof(ti);
    ti.uFlags   = TTF_IDISHWND;
    ti.hwnd     = g_app.hwndBar;
    ti.uId      = reinterpret_cast<UINT_PTR>(g_app.hwndBar);
    ti.lpszText = const_cast<LPWSTR>(text.c_str());
    SendMessageW(g_app.hwndTooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

// ----------------------------------------------------------------------------
// 空间条主绘制（复用离屏缓冲 + 复用字体缓存 + Fluent UI 美学）
// ----------------------------------------------------------------------------
void PaintBar(HWND hwnd) {
    ScopedUiPhase uiPhase(L"PaintBar");
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    UserSettings cfg{};
    {
        std::shared_lock lock(g_app.settingsMutex);
        cfg = g_app.settings;
    }

    bool settingsOpen = (g_app.hwndSettings && IsWindow(g_app.hwndSettings) &&
                         IsWindowVisible(g_app.hwndSettings) && !IsIconic(g_app.hwndSettings));
    bool settingsPreview = settingsOpen && IsOwnAppWindowOrOwnedDialog(GetForegroundWindow());
    bool previewIdleTitle = settingsPreview && g_app.hwndSettings &&
                            (GetFocus() == GetDlgItem(g_app.hwndSettings, IDC_EDIT_IDLE_TITLE));

    DirDataSnapshot previewSnap{};
    bool useSynthData = false;
    if (settingsPreview && !previewIdleTitle && g_app.settingsActiveTab != 2 &&
        (g_app.uiData.queryState != 0 || g_app.uiData.dirTotalSize == 0 || g_app.uiData.entries.empty())) {
        useSynthData = true;
        previewSnap.currentPath = L"D:\\Workspace";
        previewSnap.queryState  = 0;
        constexpr uint64_t kGB = 1024ULL * 1024ULL * 1024ULL;
        previewSnap.dirTotalSize = 128ULL * kGB;
        auto addE = [&](const wchar_t* nm, uint64_t gb, bool isDir) {
            fsbar::engine::ChildEntry e{};
            e.name = nm;
            e.size = gb * kGB;
            e.ratio = static_cast<float>(static_cast<double>(e.size) / static_cast<double>(previewSnap.dirTotalSize));
            e.isDirectory = isDir;
            previewSnap.entries.push_back(std::move(e));
        };
        addE(L"Projects",        44, true);
        addE(L"Media",           28, true);
        addE(L"Assets",          20, true);
        addE(L"Backup_2026.zip", 16, false);
        addE(L"Dataset_v4.bin",  12, false);
        addE(L"Demo_4K.mp4",      8, false);
    }
    const auto& data = useSynthData ? previewSnap : g_app.uiData;
    AppVisualState visState = ComputeCurrentVisualState(cfg, g_app.uiData);
    RefreshTrayIconForState(visState);

    HDC memDc = g_app.barBackBuffer.Acquire(hdc, w, h);
    if (!memDc) { EndPaint(hwnd, &ps); return; }

    bool sysDark = g_app.cachedSysDark.load();
    bool isDark  = (cfg.barBgMode == 0) ? sysDark : (cfg.barBgMode == 2);

    Gdiplus::Color bgColor, borderColor, textColor, subTextCol, dividerCol;
    if (cfg.barBgMode == 3) {
        bgColor     = Gdiplus::Color(255, GetRValue(cfg.customBgColor), GetGValue(cfg.customBgColor), GetBValue(cfg.customBgColor));
        textColor   = Gdiplus::Color(255, GetRValue(cfg.customTextColor), GetGValue(cfg.customTextColor), GetBValue(cfg.customTextColor));
        subTextCol  = Gdiplus::Color(185, textColor.GetR(), textColor.GetG(), textColor.GetB());
        borderColor = Gdiplus::Color(70,  textColor.GetR(), textColor.GetG(), textColor.GetB());
        dividerCol  = Gdiplus::Color(42,  textColor.GetR(), textColor.GetG(), textColor.GetB());
        int luma = (bgColor.GetR() * 299 + bgColor.GetG() * 587 + bgColor.GetB() * 114) / 1000;
        isDark = (luma < 128);
    } else {
        bgColor     = isDark ? Gdiplus::Color(255, 30, 32, 38)    : Gdiplus::Color(255, 248, 249, 252);
        borderColor = isDark ? Gdiplus::Color(255, 56, 60, 72)    : Gdiplus::Color(255, 214, 220, 228);
        textColor   = isDark ? Gdiplus::Color(255, 240, 242, 248) : Gdiplus::Color(255, 26, 30, 38);
        subTextCol  = isDark ? Gdiplus::Color(255, 166, 174, 188) : Gdiplus::Color(255, 94, 102, 116);
        dividerCol  = isDark ? Gdiplus::Color(48, 255, 255, 255)  : Gdiplus::Color(36, 0, 0, 0);
    }

    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    g.Clear(bgColor);
    if (cfg.showBorder) {
        Gdiplus::Pen borderPen(borderColor, 1.0f);
        g.DrawRectangle(&borderPen, 0.5f, 0.5f, static_cast<float>(w - 1), static_cast<float>(h - 1));
    }

    float dpiScale = GetDpiScale(hwnd);
    g_app.fontCache.Ensure(cfg.fontNameCN, cfg.fontNameEN, cfg.fontSize, dpiScale);
    const auto& titleFontCN = g_app.fontCache.TitleCN();
    const auto& titleFontEN = g_app.fontCache.TitleEN();
    const auto& segFontCN   = g_app.fontCache.SegCN();
    const auto& segFontEN   = g_app.fontCache.SegEN();

    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush subBrush(subTextCol);

    g_app.segments.clear();

    float iconSize = std::clamp(static_cast<float>(h) - 14.0f * dpiScale, 14.0f * dpiScale, 24.0f * dpiScale);
    Gdiplus::RectF iconRc(11.0f * dpiScale, (static_cast<float>(h) - iconSize) * 0.5f, iconSize, iconSize);
    // 模式 A：选中项属性模式（设置页签 2“文件属性”下强制预览属性条；其他页签下优先展示彩色分段空间条）
    bool usePropMode = false;
    SelectedItemDetails synthItem{};
    const SelectedItemDetails* propItemPtr = &data.selectedItem;
    if (settingsPreview) {
        if (g_app.settingsActiveTab == 2) {
            usePropMode = true;
            if (!data.selectedItem.valid) {
                synthItem.valid        = true;
                synthItem.isDirectory  = false;
                synthItem.sizeKnown    = true;
                synthItem.itemName     = L"Project_Design_2026.pdf";
                synthItem.fullPath     = L"D:\\Workspace\\Project_Design_2026.pdf";
                synthItem.itemSize     = 44879052ULL;
                synthItem.typeName     = L"PDF Document";
                synthItem.modifiedTime = L"2026-12-21 10:30";
                synthItem.createdTime  = L"2026-11-05 09:15";
                synthItem.attrFlags    = L"A";
                propItemPtr = &synthItem;
            }
        }
    } else {
        usePropMode = data.selectedItem.valid &&
                      ((!data.selectedItem.isDirectory && cfg.showSelectedFileInfo) ||
                       (data.selectedItem.isDirectory && cfg.showSelectedFolderInfo));
    }
    AppVisualState drawState = visState;
    if (settingsPreview) {
        drawState = previewIdleTitle ? AppVisualState::Idle
                                     : (usePropMode ? AppVisualState::FileProp : AppVisualState::Active);
    }
    DrawStateIcon(g, drawState, iconRc);
    float contentStartX = iconRc.GetRight() + 8.0f * dpiScale;

    int uiLang = cfg.uiLanguage;
    if (usePropMode) {
        const auto& item = *propItemPtr;
        std::wstring badgeText = item.isDirectory ? Tr(UiStr::BadgeDirProp, uiLang) : Tr(UiStr::BadgeFileProp, uiLang);

        Gdiplus::SizeF badgeSz = MeasureMixedFont(g, badgeText, segFontCN, segFontEN);
        float badgeW = std::clamp(badgeSz.Width + 16.0f, 54.0f, 160.0f);
        float badgeH = std::clamp(badgeSz.Height + 6.0f, 18.0f, static_cast<float>(std::max(18, h - 10)));
        Gdiplus::RectF badgeRc(contentStartX, (static_cast<float>(h) - badgeH) * 0.5f, badgeW, badgeH);

        Gdiplus::Color badgeCol = item.isDirectory
            ? Gdiplus::Color(240, GetRValue(cfg.folderMonoColor), GetGValue(cfg.folderMonoColor), GetBValue(cfg.folderMonoColor))
            : Gdiplus::Color(240, GetRValue(cfg.fileMonoColor), GetGValue(cfg.fileMonoColor), GetBValue(cfg.fileMonoColor));
        DrawStyledSegment(g, badgeRc, badgeCol, cfg.barStyle == 3 ? 0 : cfg.barStyle, static_cast<float>(cfg.cornerRadius));
        Gdiplus::SolidBrush badgeTxtBr(PickContrastTextColor(badgeCol));
        DrawMixedFontString(g, badgeText, segFontCN, segFontEN, badgeRc, badgeTxtBr, true);

        std::wostringstream info;
        info << item.itemName;
        for (int propId : cfg.propOrder) {
            if (propId < 0 || propId >= kPropCount || !cfg.propEnabled[static_cast<size_t>(propId)]) continue;
            switch (propId) {
                case PROP_SIZE:
                    if (item.sizeKnown) {
                        info << Tr(UiStr::PropSepSize, uiLang) << FormatBytes(item.itemSize);
                        if (!item.isDirectory) info << L" (" << item.itemSize << L" B)";
                    } else {
                        info << Tr(UiStr::PropSepSizePending, uiLang);
                    }
                    break;
                case PROP_TYPE:     info << Tr(UiStr::PropSepType, uiLang) << item.typeName; break;
                case PROP_MODIFIED: info << Tr(UiStr::PropSepModified, uiLang) << item.modifiedTime; break;
                case PROP_CREATED:  info << Tr(UiStr::PropSepCreated, uiLang) << item.createdTime; break;
                case PROP_ATTRS:    info << Tr(UiStr::PropSepAttrs, uiLang) << item.attrFlags; break;
                case PROP_PATH:     info << Tr(UiStr::PropSepPath, uiLang) << item.fullPath; break;
            }
        }

        std::wstring infoStr = info.str();
        float textX = badgeRc.GetRight() + 10.0f;
        float textW = std::max(80.0f, static_cast<float>(w) - textX - 12.0f);
        g_app.leftLabelRect = Gdiplus::RectF(textX, 0.0f, textW, static_cast<float>(h));
        g_app.leftFullTooltip = item.fullPath + L"\n" + infoStr;
        DrawMixedFontString(g, infoStr, titleFontCN, titleFontEN, g_app.leftLabelRect, textBrush, false);

        BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return;
    }

    // 模式 B：目录彩色分段空间条模式
    std::wstring leftLabel;
    if (previewIdleTitle) {
        leftLabel = cfg.customIdleTitle.empty() ? Tr(UiStr::DefaultIdleTitle, uiLang) : cfg.customIdleTitle;
        g_app.leftFullTooltip = leftLabel;
    } else if (data.queryState == 1) {
        leftLabel = Tr(UiStr::BarIndexing, uiLang);
        g_app.leftFullTooltip = leftLabel;
    } else if (data.queryState == 0) {
        std::wstring approxMark = data.isApprox ? L"~" : L"";
        leftLabel = std::wstring(Tr(UiStr::BarDirTotal, uiLang)) + approxMark + FormatBytes(data.dirTotalSize);
        g_app.leftFullTooltip = data.currentPath + Tr(UiStr::BarTipTotal, uiLang) + approxMark + FormatBytes(data.dirTotalSize);
        if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(data.entries.size())) {
            const auto& he = data.entries[static_cast<size_t>(g_app.hoveredIdx)];
            std::wostringstream oss;
            oss << (he.isDirectory ? Tr(UiStr::PrefixDir, uiLang) : Tr(UiStr::PrefixFile, uiLang)) << he.name << L" · " << FormatBytes(he.size)
                << L" (" << std::fixed << std::setprecision(1) << (he.ratio * 100.0f) << L"%)";
            leftLabel = oss.str();
        }
    } else if (data.queryState == 3 && !data.currentPath.empty()) {
        leftLabel = Tr(UiStr::BarExtManual, uiLang);
        g_app.leftFullTooltip = data.currentPath + L"  |  " + leftLabel;
    } else if (data.queryState == 4 && !data.currentPath.empty()) {
        int rem = std::max(1, g_app.extDelayRemainSec.load(std::memory_order_relaxed));
        leftLabel = std::wstring(Tr(UiStr::BarExtDelay, uiLang)) + std::to_wstring(rem) + Tr(UiStr::BarExtDelayTail, uiLang);
        g_app.leftFullTooltip = data.currentPath + L"  |  " + leftLabel;
    } else if (data.queryState == 5 && !data.currentPath.empty()) {
        leftLabel = Tr(UiStr::BarExtDisabled, uiLang);
        g_app.leftFullTooltip = data.currentPath + L"  |  " + leftLabel;
    } else if (!data.currentPath.empty()) {
        leftLabel = Tr(UiStr::BarNonNtfs, uiLang);
        g_app.leftFullTooltip = data.currentPath + Tr(UiStr::BarNonNtfsTip, uiLang);
    } else {
        leftLabel = cfg.customIdleTitle.empty() ? Tr(UiStr::DefaultIdleTitle, uiLang) : cfg.customIdleTitle;
        g_app.leftFullTooltip = leftLabel;
    }

    Gdiplus::SizeF measured = MeasureMixedFont(g, leftLabel, titleFontCN, titleFontEN);
    float availTotalW = std::max(120.0f, static_cast<float>(w) - contentStartX - 12.0f);
    float labelW = availTotalW;
    if (!previewIdleTitle && data.queryState == 0) {
        float userCap = static_cast<float>(cfg.labelMaxWidth) * dpiScale;
        float hardCap = std::min(userCap, availTotalW * 0.56f);
        if (cfg.labelWidthMode == 1) {
            labelW = std::clamp(userCap, 120.0f * dpiScale, std::max(120.0f * dpiScale, availTotalW - 88.0f * dpiScale));
        } else {
            labelW = std::clamp(measured.Width + 12.0f * dpiScale, 140.0f * dpiScale, std::max(140.0f * dpiScale, hardCap));
        }
    }

    g_app.leftLabelRect = Gdiplus::RectF(contentStartX, 0.0f, labelW, static_cast<float>(h));
    DrawMixedFontString(g, leftLabel, titleFontCN, titleFontEN, g_app.leftLabelRect,
                        (data.queryState == 2 || data.queryState == 5) ? subBrush : textBrush, false);

    if (!previewIdleTitle && data.queryState == 0 && data.dirTotalSize > 0 && !data.entries.empty()) {
        // 细微垂直分割线提升左右层次感
        float divX = contentStartX + labelW + 6.0f;
        Gdiplus::Pen divPen(dividerCol, 1.0f);
        g.DrawLine(&divPen, divX, 8.0f, divX, static_cast<float>(h - 8));

        const float leftMargin  = divX + 8.0f;
        const float rightMargin = 12.0f;
        const float barTop      = 5.0f * dpiScale;
        const float barHeight   = std::max(14.0f * dpiScale, static_cast<float>(h) - 10.0f * dpiScale);
        const float availWidth  = static_cast<float>(w) - leftMargin - rightMargin;
        const float gap         = static_cast<float>(cfg.segmentGap) * dpiScale;

        if (availWidth >= 60.0f) {
            float cursorX = leftMargin;
            uint64_t shownBytes = 0;
            size_t maxTop = std::min<size_t>(data.entries.size(), 6);
            int dirRank = 0, fileRank = 0;

            for (size_t i = 0; i < maxTop; ++i) {
                const auto& e = data.entries[i];
                if (e.ratio < 0.025f && i >= 3) break;

                float segW = availWidth * e.ratio;
                if (segW < 5.0f) break;

                int typeRank = e.isDirectory ? dirRank++ : fileRank++;
                BarSegment seg{};
                seg.rect = Gdiplus::RectF(cursorX, barTop, std::max(3.0f, segW - gap), barHeight);
                seg.name = e.name;
                seg.fullPath = data.currentPath;
                if (!seg.fullPath.empty() && seg.fullPath.back() != L'\\') seg.fullPath.push_back(L'\\');
                seg.fullPath += e.name;
                seg.size = e.size;
                seg.ratio = e.ratio;
                seg.isDirectory = e.isDirectory;
                seg.color = PickSegmentColor(cfg, isDark, e.isDirectory, static_cast<int>(i), typeRank);

                g_app.segments.push_back(std::move(seg));
                cursorX += segW;
                shownBytes += e.size;
            }

            if (data.dirTotalSize > shownBytes && cursorX < leftMargin + availWidth - 4.0f) {
                uint64_t rest = data.dirTotalSize - shownBytes;
                BarSegment other{};
                other.rect = Gdiplus::RectF(cursorX, barTop, (leftMargin + availWidth) - cursorX, barHeight);
                other.name = Tr(UiStr::BarOthers, uiLang);
                other.size = rest;
                other.ratio = static_cast<float>(static_cast<double>(rest) / static_cast<double>(data.dirTotalSize));
                other.isOthers = true;
                other.color = isDark ? Gdiplus::Color(210, 82, 88, 100) : Gdiplus::Color(210, 178, 184, 196);
                g_app.segments.push_back(std::move(other));
            }
        }
    }

    float rad = static_cast<float>(cfg.cornerRadius) * dpiScale;
    for (size_t i = 0; i < g_app.segments.size(); ++i) {
        const auto& seg = g_app.segments[i];
        bool isHov = (static_cast<int>(i) == g_app.hoveredIdx);
        DrawStyledSegment(g, seg.rect, seg.color, cfg.barStyle, rad, isHov);

        if (seg.rect.Width >= 56.0f) {
            std::wostringstream oss;
            oss << seg.name;
            int pct = static_cast<int>(seg.ratio * 100.0f + 0.5f);
            if (cfg.segLabelMode == 0) oss << L" " << pct << L"%";
            else if (cfg.segLabelMode == 1) oss << L" " << FormatBytes(seg.size);
            else if (cfg.segLabelMode == 2) oss << L" " << FormatBytes(seg.size) << L" (" << pct << L"%)";
            Gdiplus::RectF txtRc(seg.rect.X + 6.0f, seg.rect.Y, seg.rect.Width - 12.0f, seg.rect.Height);
            Gdiplus::Color txtCol = (cfg.barStyle == 3) ? textColor : PickContrastTextColor(seg.color);
            Gdiplus::SolidBrush segTxtBr(txtCol);
            DrawMixedFontString(g, oss.str(), segFontCN, segFontEN, txtRc, segTxtBr, false);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    EndPaint(hwnd, &ps);
}

// ----------------------------------------------------------------------------
// 辅助对话框：字体 / 颜色 / 图标文件选择
// ----------------------------------------------------------------------------
bool BrowseIconFile(HWND owner, std::wstring& outPath) {
    ScopedSettingsModal modalGuard;
    wchar_t fileBuf[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = TrCur(UiStr::FilterIcons);
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = ARRAYSIZE(fileBuf);
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) { outPath = fileBuf; return true; }
    return false;
}

bool PickFontDialog(HWND owner, std::wstring& ioFontName, int& ioFontSize) {
    ScopedSettingsModal modalGuard;
    HDC hdc = GetDC(owner);
    int logPixY = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(owner, hdc);

    LOGFONTW lf{};
    lf.lfHeight  = -MulDiv(ioFontSize, logPixY, 72);
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, ioFontName.c_str(), _TRUNCATE);

    CHOOSEFONTW cf{};
    cf.lStructSize = sizeof(cf);
    cf.hwndOwner   = owner;
    cf.lpLogFont   = &lf;
    cf.Flags       = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT;
    if (ChooseFontW(&cf)) {
        ioFontName = lf.lfFaceName;
        ioFontSize = std::clamp(static_cast<int>(std::round(cf.iPointSize / 10.0)), 7, 18);
        return true;
    }
    return false;
}

bool PickColorDialog(HWND owner, COLORREF& ioColor) {
    ScopedSettingsModal modalGuard;
    static COLORREF customColors[16] = {};
    CHOOSECOLORW cc{};
    cc.lStructSize  = sizeof(cc);
    cc.hwndOwner    = owner;
    cc.rgbResult    = ioColor;
    cc.lpCustColors = customColors;
    cc.Flags        = CC_RGBINIT | CC_FULLOPEN;
    if (ChooseColorW(&cc)) { ioColor = cc.rgbResult; return true; }
    return false;
}

// ----------------------------------------------------------------------------
// 属性拖拽排序列表辅助
// ----------------------------------------------------------------------------
void PopulatePropOrderList(HWND hList, const UserSettings& cur) {
    ListView_DeleteAllItems(hList);
    for (int i = 0; i < kPropCount; ++i) {
        int propId = cur.propOrder[static_cast<size_t>(i)];
        LVITEMW item{};
        item.mask    = LVIF_TEXT | LVIF_PARAM;
        item.iItem   = i;
        item.pszText = const_cast<LPWSTR>(GetPropFieldDisplayName(propId));
        item.lParam  = static_cast<LPARAM>(propId);
        int inserted = ListView_InsertItem(hList, &item);
        if (inserted >= 0) {
            ListView_SetCheckState(hList, inserted, cur.propEnabled[static_cast<size_t>(propId)] ? TRUE : FALSE);
        }
    }
}

void MoveListViewItem(HWND hList, int fromIdx, int toIdx) {
    int cnt = ListView_GetItemCount(hList);
    if (fromIdx < 0 || fromIdx >= cnt || toIdx < 0 || toIdx >= cnt || fromIdx == toIdx) return;

    wchar_t textBuf[128] = {};
    LVITEMW item{};
    item.mask       = LVIF_TEXT | LVIF_PARAM;
    item.iItem      = fromIdx;
    item.pszText    = textBuf;
    item.cchTextMax = ARRAYSIZE(textBuf);
    if (!ListView_GetItem(hList, &item)) return;
    BOOL checked = ListView_GetCheckState(hList, fromIdx);
    ListView_DeleteItem(hList, fromIdx);

    item.iItem = toIdx;
    int newIdx = ListView_InsertItem(hList, &item);
    if (newIdx >= 0) {
        ListView_SetCheckState(hList, newIdx, checked);
        ListView_SetItemState(hList, newIdx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

// ----------------------------------------------------------------------------
// 可缩放 + 全暗黑统一皮肤 + 4分页 + 即时预览 + Per-Monitor DPI v2 设置窗口
// ----------------------------------------------------------------------------
void EnableAppDarkModeSupport(HWND hwnd, bool dark, bool flushThemes = true) {
    HMODULE hUx = GetModuleHandleW(L"uxtheme.dll");
    if (!hUx) hUx = LoadLibraryW(L"uxtheme.dll");
    if (hUx) {
        using SetPreferredAppModeFn    = int(WINAPI*)(int);
        using AllowDarkModeForWindowFn = bool(WINAPI*)(HWND, bool);
        using FlushMenuThemesFn        = void(WINAPI*)();
        auto setPref   = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(hUx, MAKEINTRESOURCEA(135)));
        auto allowWin  = reinterpret_cast<AllowDarkModeForWindowFn>(GetProcAddress(hUx, MAKEINTRESOURCEA(133)));
        auto flushMenu = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(hUx, MAKEINTRESOURCEA(136)));
        if (setPref && flushThemes) setPref(dark ? 2 : 3); // ForceDark : ForceLight
        if (allowWin && hwnd) allowWin(hwnd, dark);
        if (flushMenu && flushThemes) flushMenu();
    }
}

LRESULT CALLBACK TabDarkSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND) {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH br = CreateSolidBrush(g_app.settingsIsDark ? RGB(28, 30, 36) : RGB(249, 250, 252));
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        return 1;
    }
    if (msg == WM_PAINT && g_app.settingsIsDark) {
        // 先让 TabControl 触发 owner-draw 绘制标签页，再覆盖暗色页面底与边框消除浅色残留
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH bgBr = CreateSolidBrush(RGB(28, 30, 36));
        FillRect(hdc, &rc, bgBr);
        DeleteObject(bgBr);

        RECT paneRc = rc;
        TabCtrl_AdjustRect(hwnd, FALSE, &paneRc);
        RECT borderRc{ rc.left, paneRc.top - 2, rc.right, rc.bottom };
        HBRUSH paneBr = CreateSolidBrush(RGB(32, 35, 42));
        FillRect(hdc, &borderRc, paneBr);
        DeleteObject(paneBr);
        HBRUSH frameBr = CreateSolidBrush(RGB(62, 68, 82));
        FrameRect(hdc, &borderRc, frameBr);
        DeleteObject(frameBr);

        int count = TabCtrl_GetItemCount(hwnd);
        int curSel = TabCtrl_GetCurSel(hwnd);
        HFONT oldF = g_app.settingsUiFont ? static_cast<HFONT>(SelectObject(hdc, g_app.settingsUiFont)) : nullptr;
        for (int i = 0; i < count; ++i) {
            RECT itemRc{};
            if (!TabCtrl_GetItemRect(hwnd, i, &itemRc)) continue;
            bool selected = (i == curSel);
            if (selected) itemRc.bottom += 2;
            HBRUSH tabBr = CreateSolidBrush(selected ? RGB(48, 54, 66) : RGB(34, 37, 45));
            FillRect(hdc, &itemRc, tabBr);
            DeleteObject(tabBr);

            HBRUSH tabEdge = CreateSolidBrush(RGB(62, 68, 82));
            FrameRect(hdc, &itemRc, tabEdge);
            DeleteObject(tabEdge);

            if (selected) {
                HBRUSH acc = CreateSolidBrush(RGB(76, 160, 255));
                RECT ind{ itemRc.left + 1, itemRc.bottom - 3, itemRc.right - 1, itemRc.bottom };
                FillRect(hdc, &ind, acc);
                DeleteObject(acc);
            }

            wchar_t text[64] = {};
            TCITEMW ti{};
            ti.mask = TCIF_TEXT;
            ti.pszText = text;
            ti.cchTextMax = ARRAYSIZE(text);
            TabCtrl_GetItem(hwnd, i, &ti);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, selected ? RGB(248, 250, 255) : RGB(172, 180, 196));
            DrawTextW(hdc, text, -1, &itemRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        if (oldF) SelectObject(hdc, oldF);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void EnumInstalledFontNames(std::vector<std::wstring>& outFonts) {
    outFonts.clear();
    HDC hdc = GetDC(nullptr);
    if (!hdc) return;
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(hdc, &lf, [](const LOGFONTW* lpelfe, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
        if (!lpelfe || lpelfe->lfFaceName[0] == L'\0' || lpelfe->lfFaceName[0] == L'@') return 1;
        auto* vec = reinterpret_cast<std::vector<std::wstring>*>(lp);
        vec->emplace_back(lpelfe->lfFaceName);
        return 1;
    }, reinterpret_cast<LPARAM>(&outFonts), 0);
    ReleaseDC(nullptr, hdc);
    std::sort(outFonts.begin(), outFonts.end());
    outFonts.erase(std::unique(outFonts.begin(), outFonts.end()), outFonts.end());
}

void AppendUniqueIgnoreRules(HWND hwnd, const std::wstring& toAdd) {
    if (toAdd.empty()) return;
    wchar_t buf[2048] = {};
    GetDlgItemTextW(hwnd, IDC_EDIT_IGNORE_PATHS, buf, ARRAYSIZE(buf));
    std::vector<std::wstring> existing;
    auto pushToks = [&](const std::wstring& s) {
        std::wstringstream ss(s);
        std::wstring tok;
        while (std::getline(ss, tok, L';')) {
            size_t b = tok.find_first_not_of(L" \t\r\n");
            if (b == std::wstring::npos) continue;
            size_t e = tok.find_last_not_of(L" \t\r\n");
            std::wstring clean = tok.substr(b, e - b + 1);
            bool dup = false;
            for (const auto& ex : existing) {
                if (_wcsicmp(ex.c_str(), clean.c_str()) == 0) { dup = true; break; }
            }
            if (!dup) existing.push_back(std::move(clean));
        }
    };
    pushToks(buf);
    pushToks(toAdd);
    std::wostringstream oss;
    for (size_t i = 0; i < existing.size(); ++i) {
        if (i > 0) oss << L";";
        oss << existing[i];
    }
    SetDlgItemTextW(hwnd, IDC_EDIT_IGNORE_PATHS, oss.str().c_str());
}

void ApplySettingsWindowTheme(HWND hwnd, int themeMode) {
    bool dark = (themeMode == 0) ? g_app.cachedSysDark.load() : (themeMode == 2);
    g_app.settingsIsDark = dark;

    EnableAppDarkModeSupport(hwnd, dark, true);
    BOOL darkVal = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, kDwmUseImmersiveDarkMode, &darkVal, sizeof(darkVal));

    if (g_app.settingsBgBrush) DeleteObject(g_app.settingsBgBrush);
    if (g_app.settingsEdBrush) DeleteObject(g_app.settingsEdBrush);
    g_app.settingsBgBrush = CreateSolidBrush(dark ? RGB(32, 35, 42) : RGB(249, 250, 252));
    g_app.settingsEdBrush = CreateSolidBrush(dark ? RGB(44, 48, 58) : RGB(255, 255, 255));

    // 遍历所有子控件应用深色主题 + 自绘按钮/标签栏，彻底消除浅色按钮与下拉框割裂感
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        bool isDark = (lp != 0);
        EnableAppDarkModeSupport(child, isDark, false);
        wchar_t cls[64] = {};
        GetClassNameW(child, cls, ARRAYSIZE(cls));
        if (_wcsicmp(cls, L"ComboBox") == 0) {
            SetWindowTheme(child, isDark ? L"DarkMode_CFD" : L"Explorer", nullptr);
            COMBOBOXINFO cbi{ sizeof(cbi) };
            if (GetComboBoxInfo(child, &cbi)) {
                if (cbi.hwndItem) {
                    EnableAppDarkModeSupport(cbi.hwndItem, isDark, false);
                    SetWindowTheme(cbi.hwndItem, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
                }
                if (cbi.hwndList) {
                    EnableAppDarkModeSupport(cbi.hwndList, isDark, false);
                    SetWindowTheme(cbi.hwndList, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
                }
            }
        } else if (_wcsicmp(cls, L"Button") == 0) {
            LONG style = GetWindowLongW(child, GWL_STYLE);
            LONG btype = style & BS_TYPEMASK;
            if (btype == BS_GROUPBOX || btype == BS_AUTOCHECKBOX || btype == BS_CHECKBOX) {
                SetWindowTheme(child, isDark ? L"" : L"Explorer", isDark ? L"" : nullptr);
            } else if (btype != BS_OWNERDRAW) {
                SetWindowTheme(child, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
            }
        } else if (_wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"SysListView32") == 0) {
            SetWindowTheme(child, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        }
        return TRUE;
    }, dark ? 1 : 0);

    HWND hList = GetDlgItem(hwnd, IDC_LIST_PROP_ORDER);
    if (hList) {
        ListView_SetBkColor(hList, dark ? RGB(40, 44, 52) : RGB(255, 255, 255));
        ListView_SetTextBkColor(hList, dark ? RGB(40, 44, 52) : RGB(255, 255, 255));
        ListView_SetTextColor(hList, dark ? RGB(238, 240, 246) : RGB(26, 30, 38));
    }
    RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void UpdateSettingsTabVisibility(HWND hwnd, int tab) {
    g_app.settingsActiveTab = std::clamp(tab, 0, 3);
    auto showIds = [&](const std::vector<int>& ids, bool vis) {
        int cmd = vis ? SW_SHOW : SW_HIDE;
        for (int id : ids) {
            HWND c = GetDlgItem(hwnd, id);
            if (c) ShowWindow(c, cmd);
        }
    };

    showIds({
        IDC_GRP_APPEARANCE, IDC_LBL_STYLE, IDC_COMBO_BAR_STYLE, IDC_LBL_THEME, IDC_COMBO_THEME,
        IDC_LBL_BG, IDC_COMBO_BG_MODE, IDC_BTN_PICK_BG_COLOR, IDC_BTN_PICK_TXT_COLOR,
        IDC_LBL_MONO, IDC_BTN_PICK_DIR_MONO, IDC_BTN_PICK_FILE_MONO,
        IDC_LBL_SEG_LABEL, IDC_COMBO_SEG_LABEL,
        IDC_LBL_HEIGHT, IDC_EDIT_HEIGHT, IDC_LBL_OPACITY, IDC_EDIT_OPACITY,
        IDC_LBL_RADIUS, IDC_EDIT_RADIUS, IDC_LBL_GAP, IDC_EDIT_SEG_GAP,
        IDC_CHK_SHOW_BORDER, IDC_LBL_IDLE, IDC_EDIT_IDLE_TITLE,
        IDC_GRP_FONT, IDC_LBL_FONT_CN, IDC_COMBO_FONT_CN, IDC_BTN_PICK_FONT_CN,
        IDC_LBL_FONT_EN, IDC_COMBO_FONT_EN, IDC_BTN_PICK_FONT_EN,
        IDC_LBL_FONT_SIZE, IDC_EDIT_FONT_SIZE, IDC_LBL_LABEL_W, IDC_COMBO_LABEL_MODE,
        IDC_EDIT_LABEL_WIDTH, IDC_LBL_LABEL_PX
    }, g_app.settingsActiveTab == 0);

    showIds({
        IDC_GRP_DOCK_SYS, IDC_LBL_DOCK, IDC_COMBO_BOTTOM_DOCK,
        IDC_LBL_LCLICK, IDC_COMBO_LCLICK_MODE, IDC_LBL_MCLICK, IDC_COMBO_MCLICK_MODE,
        IDC_LBL_RCLICK, IDC_COMBO_RCLICK_MODE, IDC_LBL_SET_THEME, IDC_COMBO_SET_THEME, IDC_LBL_LANG, IDC_COMBO_LANG, IDC_CHK_AUTO_START, IDC_CHK_GUIDE_BUBBLES,
        IDC_LBL_GUIDE_STYLE, IDC_COMBO_GUIDE_STYLE, IDC_LBL_GUIDE_SIZE, IDC_COMBO_GUIDE_SIZE, IDC_EDIT_GUIDE_SCALE, IDC_LBL_GUIDE_PCT,
        IDC_LBL_QMENU_SIZE, IDC_COMBO_QMENU_SIZE, IDC_EDIT_QMENU_SCALE, IDC_LBL_QMENU_PCT,
        IDC_LBL_POPUP_SIZE, IDC_COMBO_POPUP_SIZE, IDC_EDIT_POPUP_SCALE, IDC_LBL_POPUP_PCT,
        IDC_LBL_GUIDE_DUR, IDC_EDIT_GUIDE_DUR, IDC_LBL_GUIDE_SEC,
        IDC_LBL_EXT_REFRESH, IDC_COMBO_EXT_REFRESH, IDC_LBL_EXT_DELAY, IDC_EDIT_EXT_DELAY,
        IDC_LBL_NET_PROFILE, IDC_COMBO_NET_PROFILE,
        IDC_LBL_NET_DEPTH, IDC_EDIT_NET_DEPTH, IDC_LBL_NET_SEC, IDC_EDIT_NET_SEC, IDC_LBL_NET_CACHE, IDC_EDIT_NET_CACHE,
        IDC_GRP_FILTER, IDC_CHK_IGN_HIDDEN, IDC_CHK_IGN_SYSTEM,
        IDC_LBL_IGN_PRESET, IDC_COMBO_IGN_PRESET, IDC_BTN_ADD_PRESET,
        IDC_LBL_IGNORE_PATHS, IDC_EDIT_IGNORE_PATHS,
        IDC_BTN_ADD_CUR_IGN, IDC_BTN_CLEAR_IGN, IDC_LBL_IGNORE_HINT
    }, g_app.settingsActiveTab == 1);

    showIds({
        IDC_GRP_PROPS, IDC_CHK_FILE_INFO, IDC_CHK_FOLDER_INFO, IDC_LBL_PROP_HINT, IDC_LIST_PROP_ORDER
    }, g_app.settingsActiveTab == 2);

    std::vector<int> tab3 = {
        IDC_GRP_ICONS, IDC_GRP_MAINT, IDC_BTN_IMPORT_CFG, IDC_BTN_EXPORT_CFG, IDC_BTN_RESET, IDC_BTN_OPEN_LOGS
    };
    for (int i = 0; i < 6; ++i) {
        tab3.push_back(IDC_LBL_ICON_0 + i);
        tab3.push_back(IDC_PREVIEW_ICON_0 + i);
        tab3.push_back(IDC_EDIT_ICON_APP + i);
        tab3.push_back(IDC_BTN_BROWSE_APP + i);
    }
    showIds(tab3, g_app.settingsActiveTab == 3);
}

void LayoutSettingsWindow(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw < 320 || ch < 300) return;

    float sc = GetDpiScale(hwnd);
    auto S = [&](int v) { return ScalePx(v, sc); };

    const int pad     = S(10);
    const int footerH = S(42);
    int maxBottomReserve = 0;
    if (IsZoomed(hwnd)) {
        int barHBase = 36;
        { std::shared_lock lock(g_app.settingsMutex); barHBase = g_app.settings.barHeight; }
        maxBottomReserve = std::max(S(28), S(barHBase)) + S(8);
    }
    const int effH    = std::max(S(300), ch - maxBottomReserve);
    const int tabTop  = pad;
    const int tabW    = std::max(S(300), cw - pad * 2);
    const int tabH    = std::max(S(240), effH - footerH - pad * 2);

    // 先定位 TabControl，再用 TabCtrl_AdjustRect 获取精确内页区域，杜绝任意拉伸时的边缘重叠
    HWND hTab = GetDlgItem(hwnd, IDC_TAB_SETTINGS);
    if (hTab) {
        SetWindowPos(hTab, nullptr, pad, tabTop, tabW, tabH, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    RECT pageRc{ pad, tabTop, pad + tabW, tabTop + tabH };
    if (hTab) {
        TabCtrl_AdjustRect(hTab, FALSE, &pageRc);
    } else {
        pageRc.top += S(28);
    }
    int px = pageRc.left + S(8);
    int py = pageRc.top  + S(6);
    int pw = std::max(S(260), static_cast<int>(pageRc.right - pageRc.left) - S(16));
    int ph = std::max(S(220), static_cast<int>(pageRc.bottom - pageRc.top) - S(12));
    int ix = px + S(12);
    int iw = std::max(S(230), pw - S(24));
    int halfGap = S(14);
    int halfW   = (iw - halfGap) / 2;
    int col2X   = ix + halfW + halfGap;
    int col2W   = iw - halfW - halfGap;

    HDWP hdwp = BeginDeferWindowPos(96);
    auto mv = [&](int id, int x, int y, int w, int h) {
        HWND c = GetDlgItem(hwnd, id);
        if (!c) return;
        int cwSafe = std::max(S(18), w);
        int chSafe = std::max(S(18), h);
        if (hdwp) hdwp = DeferWindowPos(hdwp, c, nullptr, x, y, cwSafe, chSafe, SWP_NOZORDER | SWP_NOACTIVATE);
        else      SetWindowPos(c, nullptr, x, y, cwSafe, chSafe, SWP_NOZORDER | SWP_NOACTIVATE);
    };

    // ---------- Tab 0: 外观与字体（严格约束 yApp + hApp + gap + hFont == py + ph）----------
    int gapY  = S(8);
    int hApp  = std::min(S(214), std::max(S(198), ph - S(112) - gapY));
    int hFont = std::max(S(104), ph - hApp - gapY);
    int yApp  = py;
    int yFont = yApp + hApp + gapY;

    mv(IDC_GRP_APPEARANCE, px, yApp, pw, hApp);
    int r1 = yApp + S(20);
    mv(IDC_LBL_STYLE,       ix, r1 + S(3), S(48), S(18));
    mv(IDC_COMBO_BAR_STYLE, ix + S(50), r1, halfW - S(50), S(140));
    mv(IDC_LBL_THEME,       col2X, r1 + S(3), S(48), S(18));
    mv(IDC_COMBO_THEME,     col2X + S(50), r1, col2W - S(50), S(160));

    int r2 = yApp + S(47);
    int btnPairW = S(122);
    mv(IDC_LBL_BG,             ix, r2 + S(3), S(48), S(18));
    mv(IDC_COMBO_BG_MODE,      ix + S(50), r2, std::max(S(60), iw - S(50) - btnPairW - S(8)), S(140));
    mv(IDC_BTN_PICK_BG_COLOR,  ix + iw - btnPairW, r2 - 1, S(58), S(23));
    mv(IDC_BTN_PICK_TXT_COLOR, ix + iw - S(58),    r2 - 1, S(58), S(23));

    int r3 = yApp + S(74);
    int monoBtnW = std::max(S(50), (halfW - S(62) - S(6)) / 2);
    mv(IDC_LBL_MONO,           ix, r3 + S(3), S(60), S(18));
    mv(IDC_BTN_PICK_DIR_MONO,  ix + S(62), r3 - 1, monoBtnW, S(23));
    mv(IDC_BTN_PICK_FILE_MONO, ix + S(62) + monoBtnW + S(6), r3 - 1, std::max(S(50), halfW - S(62) - monoBtnW - S(6)), S(23));
    mv(IDC_LBL_SEG_LABEL,      col2X, r3 + S(3), S(60), S(18));
    mv(IDC_COMBO_SEG_LABEL,    col2X + S(62), r3, std::max(S(60), col2W - S(62)), S(140));

    int r4 = yApp + S(101);
    int numW = S(52);
    mv(IDC_LBL_HEIGHT,   ix, r4 + S(3), halfW - numW - S(6), S(18));
    mv(IDC_EDIT_HEIGHT,  ix + halfW - numW, r4, numW, S(21));
    mv(IDC_LBL_OPACITY,  col2X, r4 + S(3), col2W - numW - S(6), S(18));
    mv(IDC_EDIT_OPACITY, col2X + col2W - numW, r4, numW, S(21));

    int r5 = yApp + S(128);
    mv(IDC_LBL_RADIUS,   ix, r5 + S(3), halfW - numW - S(6), S(18));
    mv(IDC_EDIT_RADIUS,  ix + halfW - numW, r5, numW, S(21));
    mv(IDC_LBL_GAP,      col2X, r5 + S(3), col2W - numW - S(6), S(18));
    mv(IDC_EDIT_SEG_GAP, col2X + col2W - numW, r5, numW, S(21));

    int r6 = yApp + S(155);
    mv(IDC_CHK_SHOW_BORDER, ix, r6, iw, S(19));

    int r7 = yApp + S(180);
    mv(IDC_LBL_IDLE,        ix, r7 + S(3), S(62), S(18));
    mv(IDC_EDIT_IDLE_TITLE, ix + S(66), r7, iw - S(66), S(21));

    mv(IDC_GRP_FONT, px, yFont, pw, hFont);
    int f1 = yFont + S(20);
    mv(IDC_LBL_FONT_CN,      ix, f1 + S(3), S(62), S(18));
    mv(IDC_COMBO_FONT_CN,    ix + S(66), f1, std::max(S(80), iw - S(66) - S(66)), S(200));
    mv(IDC_BTN_PICK_FONT_CN, ix + iw - S(58), f1 - 1, S(58), S(23));

    int f2 = yFont + S(48);
    mv(IDC_LBL_FONT_EN,      ix, f2 + S(3), S(62), S(18));
    mv(IDC_COMBO_FONT_EN,    ix + S(66), f2, std::max(S(80), iw - S(66) - S(66)), S(200));
    mv(IDC_BTN_PICK_FONT_EN, ix + iw - S(58), f2 - 1, S(58), S(23));

    int f3 = yFont + S(76);
    int lblPxW   = S(18);
    int lblEditW = S(44);
    int lblCapW  = S(56);
    int lblCombW = std::max(S(48), col2W - lblCapW - lblEditW - lblPxW - S(10));
    mv(IDC_LBL_FONT_SIZE,    ix, f3 + S(3), S(62), S(18));
    mv(IDC_EDIT_FONT_SIZE,   ix + S(66), f3, S(52), S(21));
    mv(IDC_LBL_LABEL_W,      col2X, f3 + S(3), lblCapW, S(18));
    mv(IDC_COMBO_LABEL_MODE, col2X + lblCapW + S(2), f3, lblCombW, S(110));
    mv(IDC_EDIT_LABEL_WIDTH, col2X + col2W - lblPxW - lblEditW - S(2), f3, lblEditW, S(21));
    mv(IDC_LBL_LABEL_PX,     col2X + col2W - lblPxW, f3 + S(3), lblPxW, S(18));

    // ---------- Tab 1: 交互与过滤（含语言切换，严格约束 yDock + hDock + gapY + hFilt == py + ph）----------
    int hDock = S(274);
    int hFilt = std::max(S(126), ph - hDock - gapY);
    int yDock = py;
    int yFilt = yDock + hDock + gapY;

    mv(IDC_GRP_DOCK_SYS, px, yDock, pw, hDock);
    int d1 = yDock + S(20);
    mv(IDC_LBL_DOCK,          ix, d1 + S(3), S(68), S(18));
    mv(IDC_COMBO_BOTTOM_DOCK, ix + S(70), d1, halfW - S(70), S(110));
    mv(IDC_LBL_SET_THEME,     col2X, d1 + S(3), S(68), S(18));
    mv(IDC_COMBO_SET_THEME,   col2X + S(70), d1, col2W - S(70), S(110));

    int d2 = yDock + S(48);
    mv(IDC_LBL_LCLICK,        ix, d2 + S(3), S(68), S(18));
    mv(IDC_COMBO_LCLICK_MODE, ix + S(70), d2, halfW - S(70), S(160));
    mv(IDC_LBL_MCLICK,        col2X, d2 + S(3), S(68), S(18));
    mv(IDC_COMBO_MCLICK_MODE, col2X + S(70), d2, col2W - S(70), S(160));

    int d3 = yDock + S(76);
    mv(IDC_LBL_RCLICK,        ix, d3 + S(3), S(68), S(18));
    mv(IDC_COMBO_RCLICK_MODE, ix + S(70), d3, halfW - S(70), S(160));
    mv(IDC_LBL_LANG,          col2X, d3 + S(3), S(68), S(18));
    mv(IDC_COMBO_LANG,        col2X + S(70), d3, col2W - S(70), S(160));

    int d4 = yDock + S(104);
    mv(IDC_CHK_AUTO_START,    ix, d4, halfW, S(20));
    mv(IDC_CHK_GUIDE_BUBBLES, col2X, d4, col2W, S(20));

    int d5 = yDock + S(132);
    mv(IDC_LBL_GUIDE_STYLE,   ix, d5 + S(3), S(68), S(18));
    mv(IDC_COMBO_GUIDE_STYLE, ix + S(70), d5, halfW - S(70), S(140));
    mv(IDC_LBL_GUIDE_SIZE,    col2X, d5 + S(3), S(68), S(18));
    int gScaleW = S(42), pctW = S(16);
    mv(IDC_COMBO_GUIDE_SIZE,  col2X + S(70), d5, std::max(S(64), col2W - S(70) - gScaleW - pctW - S(6)), S(140));
    mv(IDC_EDIT_GUIDE_SCALE,  col2X + col2W - gScaleW - pctW - S(2), d5, gScaleW, S(21));
    mv(IDC_LBL_GUIDE_PCT,     col2X + col2W - pctW, d5 + S(3), pctW, S(18));

    int d6 = yDock + S(160);
    mv(IDC_LBL_QMENU_SIZE,    ix, d6 + S(3), S(68), S(18));
    mv(IDC_COMBO_QMENU_SIZE,  ix + S(70), d6, std::max(S(64), halfW - S(70) - gScaleW - pctW - S(6)), S(140));
    mv(IDC_EDIT_QMENU_SCALE,  ix + halfW - gScaleW - pctW - S(2), d6, gScaleW, S(21));
    mv(IDC_LBL_QMENU_PCT,     ix + halfW - pctW, d6 + S(3), pctW, S(18));
    mv(IDC_LBL_POPUP_SIZE,    col2X, d6 + S(3), S(68), S(18));
    mv(IDC_COMBO_POPUP_SIZE,  col2X + S(70), d6, std::max(S(64), col2W - S(70) - gScaleW - pctW - S(6)), S(140));
    mv(IDC_EDIT_POPUP_SCALE,  col2X + col2W - gScaleW - pctW - S(2), d6, gScaleW, S(21));
    mv(IDC_LBL_POPUP_PCT,     col2X + col2W - pctW, d6 + S(3), pctW, S(18));

    int d7 = yDock + S(188);
    mv(IDC_LBL_GUIDE_DUR,     ix, d7 + S(3), S(68), S(18));
    mv(IDC_EDIT_GUIDE_DUR,    ix + S(70), d7, S(46), S(21));
    mv(IDC_LBL_GUIDE_SEC,     ix + S(120), d7 + S(3), std::max(S(80), iw - S(120)), S(18));

    int d8 = yDock + S(216);
    mv(IDC_LBL_EXT_REFRESH,   ix, d8 + S(3), S(68), S(18));
    mv(IDC_COMBO_EXT_REFRESH, ix + S(70), d8, halfW - S(70), S(140));
    mv(IDC_LBL_EXT_DELAY,     col2X, d8 + S(3), S(68), S(18));
    mv(IDC_EDIT_EXT_DELAY,    col2X + S(70), d8, S(56), S(21));

    int d9 = yDock + S(244);
    mv(IDC_LBL_NET_PROFILE,   ix, d9 + S(3), S(68), S(18));
    mv(IDC_COMBO_NET_PROFILE, ix + S(70), d9, halfW - S(70), S(140));
    int nEdW = S(34), nLbl1W = S(28), nLbl2W = S(20), nLbl3W = S(38);
    int nx = col2X;
    mv(IDC_EDIT_NET_DEPTH, nx, d9, nEdW, S(21)); nx += nEdW + S(2);
    mv(IDC_LBL_NET_DEPTH,  nx, d9 + S(3), nLbl1W, S(18)); nx += nLbl1W + S(4);
    mv(IDC_EDIT_NET_SEC,   nx, d9, nEdW, S(21)); nx += nEdW + S(2);
    mv(IDC_LBL_NET_SEC,    nx, d9 + S(3), nLbl2W, S(18)); nx += nLbl2W + S(4);
    mv(IDC_EDIT_NET_CACHE, nx, d9, nEdW, S(21)); nx += nEdW + S(2);
    mv(IDC_LBL_NET_CACHE,  nx, d9 + S(3), std::max(nLbl3W, col2X + col2W - nx), S(18));

    mv(IDC_GRP_FILTER, px, yFilt, pw, hFilt);
    int g1 = yFilt + S(20);
    mv(IDC_CHK_IGN_HIDDEN,    ix, g1, halfW, S(19));
    mv(IDC_CHK_IGN_SYSTEM,    col2X, g1, col2W, S(19));

    int g2 = yFilt + S(46);
    mv(IDC_LBL_IGN_PRESET,    ix, g2 + S(3), S(60), S(18));
    mv(IDC_COMBO_IGN_PRESET,  ix + S(62), g2, std::max(S(100), iw - S(62) - S(76)), S(160));
    mv(IDC_BTN_ADD_PRESET,    ix + iw - S(70), g2 - 1, S(70), S(23));

    int g3 = yFilt + S(74);
    mv(IDC_LBL_IGNORE_PATHS,  ix, g3, iw, S(18));
    int btnIgnY = yFilt + hFilt - S(52);
    int editTop = g3 + S(20);
    int editH   = std::max(S(36), btnIgnY - editTop - S(6));
    mv(IDC_EDIT_IGNORE_PATHS, ix, editTop, iw, editH);

    mv(IDC_BTN_ADD_CUR_IGN,   ix, btnIgnY, S(118), S(24));
    mv(IDC_BTN_CLEAR_IGN,     ix + S(126), btnIgnY, S(74), S(24));
    mv(IDC_LBL_IGNORE_HINT,   ix, yFilt + hFilt - S(24), iw, S(18));

    // ---------- Tab 2: 选中属性栏 ----------
    mv(IDC_GRP_PROPS,       px, py, pw, ph);
    mv(IDC_CHK_FILE_INFO,   ix, py + S(22), halfW, S(20));
    mv(IDC_CHK_FOLDER_INFO, col2X, py + S(22), col2W, S(20));
    mv(IDC_LBL_PROP_HINT,   ix, py + S(48), iw, S(18));
    mv(IDC_LIST_PROP_ORDER, ix, py + S(70), iw, std::max(S(120), ph - S(82)));

    // ---------- Tab 3: 图标与维护 ----------
    int hIcons = S(202);
    int hMaint = std::max(S(74), ph - hIcons - gapY);
    int yIcons = py;
    int yMaint = yIcons + hIcons + gapY;

    mv(IDC_GRP_ICONS, px, yIcons, pw, hIcons);
    for (int i = 0; i < 6; ++i) {
        int ry = yIcons + S(22) + i * S(28);
        int prevSz = S(24);
        mv(IDC_LBL_ICON_0 + i,     ix, ry + S(3), S(68), S(18));
        mv(IDC_PREVIEW_ICON_0 + i, ix + S(70), ry - S(1), prevSz, prevSz);
        mv(IDC_EDIT_ICON_APP + i,  ix + S(70) + prevSz + S(6), ry, std::max(S(70), iw - S(70) - prevSz - S(6) - S(64)), S(21));
        mv(IDC_BTN_BROWSE_APP + i, ix + iw - S(58), ry - 1, S(58), S(23));
    }

    mv(IDC_GRP_MAINT, px, yMaint, pw, hMaint);
    int mBtnW = std::min(S(116), std::max(S(64), (iw - S(24)) / 4));
    int mBtnH = S(28);
    int mBtnY = yMaint + std::max(S(24), (hMaint - mBtnH + S(10)) / 2);
    mv(IDC_BTN_IMPORT_CFG, ix, mBtnY, mBtnW, mBtnH);
    mv(IDC_BTN_EXPORT_CFG, ix + (mBtnW + S(8)), mBtnY, mBtnW, mBtnH);
    mv(IDC_BTN_RESET,      ix + (mBtnW + S(8)) * 2, mBtnY, mBtnW, mBtnH);
    mv(IDC_BTN_OPEN_LOGS,  ix + (mBtnW + S(8)) * 3, mBtnY, mBtnW, mBtnH);

    // ---------- 底部固定操作栏 ----------
    int fy = effH - footerH + S(6);
    int hintW = std::max(S(120), cw - pad * 2 - S(206));
    mv(IDC_LBL_LIVE_HINT, pad, fy + S(7), hintW, S(18));
    mv(IDC_BTN_CANCEL,    cw - pad - S(84),  fy, S(84),  S(30));
    mv(IDC_BTN_SAVE,      cw - pad - S(198), fy, S(106), S(30));

    if (hdwp) EndDeferWindowPos(hdwp);

    HWND hList = GetDlgItem(hwnd, IDC_LIST_PROP_ORDER);
    if (hList) ListView_SetColumnWidth(hList, 0, std::max(S(150), iw - S(24)));

    RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void RepopulateComboKeepSel(HWND hwnd, int ctrlId, std::initializer_list<const wchar_t*> items) {
    HWND cb = GetDlgItem(hwnd, ctrlId);
    if (!cb) return;
    int sel = static_cast<int>(SendMessageW(cb, CB_GETCURSEL, 0, 0));
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    int idx = 0;
    for (const auto* s : items) {
        SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        ++idx;
    }
    if (sel >= 0 && sel < idx) SendMessageW(cb, CB_SETCURSEL, sel, 0);
    else if (idx > 0) SendMessageW(cb, CB_SETCURSEL, 0, 0);
}

void RefreshSettingsWindowLanguage(HWND hwnd, int lang) {
    if (!hwnd || !IsWindow(hwnd)) return;
    bool prevPop = g_app.populatingSettings;
    g_app.populatingSettings = true;

    SetWindowTextW(hwnd, Tr(UiStr::SettingsTitle, lang));

    HWND hTab = GetDlgItem(hwnd, IDC_TAB_SETTINGS);
    if (hTab) {
        const wchar_t* tabs[4] = {
            Tr(UiStr::TabAppearance, lang), Tr(UiStr::TabInteraction, lang),
            Tr(UiStr::TabProps, lang),      Tr(UiStr::TabIcons, lang)
        };
        for (int i = 0; i < 4; ++i) {
            TCITEMW ti{};
            ti.mask = TCIF_TEXT;
            ti.pszText = const_cast<LPWSTR>(tabs[i]);
            TabCtrl_SetItem(hTab, i, &ti);
        }
    }

    auto setTxt = [&](int id, UiStr sid) { SetDlgItemTextW(hwnd, id, Tr(sid, lang)); };
    setTxt(IDC_GRP_APPEARANCE, UiStr::GrpAppearance);
    setTxt(IDC_GRP_FONT,       UiStr::GrpFont);
    setTxt(IDC_GRP_DOCK_SYS,   UiStr::GrpDockSys);
    setTxt(IDC_GRP_FILTER,     UiStr::GrpFilter);
    setTxt(IDC_GRP_PROPS,      UiStr::GrpProps);
    setTxt(IDC_GRP_ICONS,      UiStr::GrpIcons);
    setTxt(IDC_GRP_MAINT,      UiStr::GrpMaint);

    setTxt(IDC_LBL_STYLE,          UiStr::LblStyle);
    setTxt(IDC_LBL_THEME,          UiStr::LblTheme);
    setTxt(IDC_LBL_BG,             UiStr::LblBg);
    setTxt(IDC_BTN_PICK_BG_COLOR,  UiStr::BtnBgColor);
    setTxt(IDC_BTN_PICK_TXT_COLOR, UiStr::BtnTextColor);
    setTxt(IDC_LBL_MONO,           UiStr::LblMono);
    setTxt(IDC_BTN_PICK_DIR_MONO,  UiStr::BtnDirColor);
    setTxt(IDC_BTN_PICK_FILE_MONO, UiStr::BtnFileColor);
    setTxt(IDC_LBL_SEG_LABEL,      UiStr::LblSegLabel);
    setTxt(IDC_LBL_HEIGHT,         UiStr::LblHeight);
    setTxt(IDC_LBL_OPACITY,        UiStr::LblOpacity);
    setTxt(IDC_LBL_RADIUS,         UiStr::LblRadius);
    setTxt(IDC_LBL_GAP,            UiStr::LblGap);
    setTxt(IDC_CHK_SHOW_BORDER,    UiStr::ChkShowBorder);
    setTxt(IDC_LBL_IDLE,           UiStr::LblIdleTitle);
    setTxt(IDC_LBL_FONT_CN,        UiStr::LblFontCN);
    setTxt(IDC_BTN_PICK_FONT_CN,   UiStr::BtnPickFont);
    setTxt(IDC_LBL_FONT_EN,        UiStr::LblFontEN);
    setTxt(IDC_BTN_PICK_FONT_EN,   UiStr::BtnPickFont);
    setTxt(IDC_LBL_FONT_SIZE,      UiStr::LblFontSize);
    setTxt(IDC_LBL_LABEL_W,        UiStr::LblLabelWidth);

    RepopulateComboKeepSel(hwnd, IDC_COMBO_BAR_STYLE, {
        Tr(UiStr::StyleFlat, lang), Tr(UiStr::StyleGradient, lang),
        Tr(UiStr::StylePill, lang), Tr(UiStr::StyleOutline, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_THEME, {
        Tr(UiStr::ThemeRainbow, lang), Tr(UiStr::ThemeMorandi, lang),
        Tr(UiStr::ThemeBiz, lang), Tr(UiStr::ThemeNeon, lang), Tr(UiStr::ThemeMono, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_BG_MODE, {
        Tr(UiStr::BgFollowSys, lang), Tr(UiStr::BgLight, lang),
        Tr(UiStr::BgDark, lang), Tr(UiStr::BgCustom, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_SEG_LABEL, {
        Tr(UiStr::SegNamePct, lang), Tr(UiStr::SegNameSize, lang),
        Tr(UiStr::SegSizePct, lang), Tr(UiStr::SegNameOnly, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_LABEL_MODE, {
        Tr(UiStr::LblModeAuto, lang), Tr(UiStr::LblModeFixed, lang)
    });

    setTxt(IDC_LBL_DOCK,         UiStr::LblDock);
    setTxt(IDC_LBL_SET_THEME,    UiStr::LblSetTheme);
    setTxt(IDC_LBL_LANG,         UiStr::LblLang);
    setTxt(IDC_LBL_LCLICK,       UiStr::LblLClick);
    setTxt(IDC_LBL_MCLICK,       UiStr::LblMClick);
    setTxt(IDC_LBL_RCLICK,       UiStr::LblRClick);
    setTxt(IDC_CHK_AUTO_START,    UiStr::ChkAutoStart);
    setTxt(IDC_CHK_GUIDE_BUBBLES, UiStr::ChkGuideBubbles);
    setTxt(IDC_LBL_GUIDE_STYLE,   UiStr::LblGuideStyle);
    setTxt(IDC_LBL_GUIDE_SIZE,    UiStr::LblGuideSize);
    setTxt(IDC_LBL_QMENU_SIZE,    UiStr::LblQuickMenuSize);
    setTxt(IDC_LBL_POPUP_SIZE,    UiStr::LblPopupSize);
    setTxt(IDC_LBL_GUIDE_DUR,     UiStr::LblGuideDur);
    setTxt(IDC_LBL_GUIDE_SEC,     UiStr::LblGuideSecHint);
    setTxt(IDC_LBL_NET_PROFILE,   UiStr::LblNetProfile);
    setTxt(IDC_LBL_NET_DEPTH,     UiStr::LblNetDepth);
    setTxt(IDC_LBL_NET_SEC,       UiStr::LblNetSec);
    setTxt(IDC_LBL_NET_CACHE,     UiStr::LblNetCache);
    setTxt(IDC_LBL_EXT_REFRESH,   UiStr::LblExtRefresh);
    setTxt(IDC_LBL_EXT_DELAY,     UiStr::LblExtDelay);
    setTxt(IDC_CHK_IGN_HIDDEN,   UiStr::ChkIgnHidden);
    setTxt(IDC_CHK_IGN_SYSTEM,   UiStr::ChkIgnSystem);
    setTxt(IDC_LBL_IGN_PRESET,   UiStr::LblIgnPreset);
    setTxt(IDC_BTN_ADD_PRESET,   UiStr::BtnAddPreset);
    setTxt(IDC_LBL_IGNORE_PATHS, UiStr::LblIgnorePaths);
    setTxt(IDC_BTN_ADD_CUR_IGN,  UiStr::BtnAddCurIgn);
    setTxt(IDC_BTN_CLEAR_IGN,    UiStr::BtnClearIgn);
    setTxt(IDC_LBL_IGNORE_HINT,  UiStr::LblIgnoreHint);

    RepopulateComboKeepSel(hwnd, IDC_COMBO_BOTTOM_DOCK, {
        Tr(UiStr::DockInner, lang), Tr(UiStr::DockOuter, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_SET_THEME, {
        Tr(UiStr::BgFollowSys, lang), Tr(UiStr::BgLight, lang), Tr(UiStr::BgDark, lang)
    });
    auto acts = {
        Tr(UiStr::ActOpen, lang), Tr(UiStr::ActRatioPopup, lang), Tr(UiStr::ActQuickMenu, lang),
        Tr(UiStr::ActNativeMenu, lang), Tr(UiStr::ActCopyPath, lang), Tr(UiStr::ActLocate, lang), Tr(UiStr::ActNone, lang)
    };
    RepopulateComboKeepSel(hwnd, IDC_COMBO_LCLICK_MODE, acts);
    RepopulateComboKeepSel(hwnd, IDC_COMBO_MCLICK_MODE, acts);
    RepopulateComboKeepSel(hwnd, IDC_COMBO_RCLICK_MODE, acts);
    RepopulateComboKeepSel(hwnd, IDC_COMBO_GUIDE_STYLE, {
        Tr(UiStr::GuideStyleFrosted, lang), Tr(UiStr::GuideStyleSolid, lang),
        Tr(UiStr::GuideStyleVibrant, lang), Tr(UiStr::GuideStyleMinimal, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_GUIDE_SIZE, {
        Tr(UiStr::GuideSizeCompact, lang), Tr(UiStr::GuideSizeStd, lang), Tr(UiStr::GuideSizeLarge, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_QMENU_SIZE, {
        Tr(UiStr::GuideSizeCompact, lang), Tr(UiStr::GuideSizeStd, lang), Tr(UiStr::GuideSizeLarge, lang), Tr(UiStr::MenuSizeXL, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_POPUP_SIZE, {
        Tr(UiStr::GuideSizeCompact, lang), Tr(UiStr::GuideSizeStd, lang), Tr(UiStr::GuideSizeLarge, lang), Tr(UiStr::MenuSizeXL, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_EXT_REFRESH, {
        Tr(UiStr::ExtModeAuto, lang), Tr(UiStr::ExtModeDelay, lang),
        Tr(UiStr::ExtModeManual, lang), Tr(UiStr::ExtModeDisabled, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_NET_PROFILE, {
        Tr(UiStr::NetProfLight, lang), Tr(UiStr::NetProfBalanced, lang),
        Tr(UiStr::NetProfDeep, lang),  Tr(UiStr::NetProfCustom, lang)
    });
    RepopulateComboKeepSel(hwnd, IDC_COMBO_IGN_PRESET, {
        Tr(UiStr::PresetSys, lang), Tr(UiStr::PresetDev, lang), Tr(UiStr::PresetTemp, lang),
        Tr(UiStr::PresetProg, lang), Tr(UiStr::PresetHidden, lang)
    });

    setTxt(IDC_CHK_FILE_INFO,   UiStr::ChkFileInfo);
    setTxt(IDC_CHK_FOLDER_INFO, UiStr::ChkFolderInfo);
    setTxt(IDC_LBL_PROP_HINT,   UiStr::LblPropHint);
    HWND hList = GetDlgItem(hwnd, IDC_LIST_PROP_ORDER);
    if (hList) {
        int cnt = ListView_GetItemCount(hList);
        for (int i = 0; i < cnt; ++i) {
            LVITEMW item{};
            item.mask  = LVIF_PARAM;
            item.iItem = i;
            if (ListView_GetItem(hList, &item)) {
                int propId = static_cast<int>(item.lParam);
                LVITEMW upd{};
                upd.mask    = LVIF_TEXT;
                upd.iItem   = i;
                upd.pszText = const_cast<LPWSTR>(GetPropFieldDisplayName(propId, lang));
                ListView_SetItem(hList, &upd);
            }
        }
    }

    const UiStr iconLbls[6] = {
        UiStr::LblIcon0, UiStr::LblIcon1, UiStr::LblIcon2,
        UiStr::LblIcon3, UiStr::LblIcon4, UiStr::LblIcon5
    };
    for (int i = 0; i < 6; ++i) {
        setTxt(IDC_LBL_ICON_0 + i, iconLbls[i]);
        setTxt(IDC_BTN_BROWSE_APP + i, UiStr::BtnBrowse);
    }
    setTxt(IDC_BTN_IMPORT_CFG, UiStr::BtnImportCfg);
    setTxt(IDC_BTN_EXPORT_CFG, UiStr::BtnExportCfg);
    setTxt(IDC_BTN_RESET,      UiStr::BtnReset);
    setTxt(IDC_BTN_OPEN_LOGS,  UiStr::BtnOpenLogs);

    setTxt(IDC_LBL_LIVE_HINT, UiStr::LblLiveHint);
    setTxt(IDC_BTN_SAVE,      UiStr::BtnSaveClose);
    setTxt(IDC_BTN_CANCEL,    UiStr::BtnCancel);

    g_app.populatingSettings = prevPop;
    RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void PopulateSettingsControls(HWND hwnd, const UserSettings& cur) {
    g_app.populatingSettings = true;

    g_app.editBgColor   = cur.customBgColor;
    g_app.editTextColor = cur.customTextColor;
    g_app.editDirMono   = cur.folderMonoColor;
    g_app.editFileMono  = cur.fileMonoColor;

    SendDlgItemMessageW(hwnd, IDC_COMBO_BAR_STYLE, CB_SETCURSEL, cur.barStyle, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_SETCURSEL, cur.barBgMode, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_SETCURSEL, cur.colorTheme, 0);
    SetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, cur.barHeight, FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_OPACITY, cur.barOpacity, FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_RADIUS, cur.cornerRadius, FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_SEG_GAP, cur.segmentGap, FALSE);
    CheckDlgButton(hwnd, IDC_CHK_SHOW_BORDER, cur.showBorder ? BST_CHECKED : BST_UNCHECKED);

    SetDlgItemTextW(hwnd, IDC_COMBO_FONT_CN, cur.fontNameCN.c_str());
    SetDlgItemTextW(hwnd, IDC_COMBO_FONT_EN, cur.fontNameEN.c_str());
    SetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, cur.fontSize, FALSE);
    SendDlgItemMessageW(hwnd, IDC_COMBO_LABEL_MODE, CB_SETCURSEL, cur.labelWidthMode, 0);
    SetDlgItemInt(hwnd, IDC_EDIT_LABEL_WIDTH, cur.labelMaxWidth, FALSE);
    SetDlgItemTextW(hwnd, IDC_EDIT_IDLE_TITLE, cur.customIdleTitle.c_str());
    SetDlgItemTextW(hwnd, IDC_EDIT_IGNORE_PATHS, cur.ignoredPaths.c_str());

    SendDlgItemMessageW(hwnd, IDC_COMBO_BOTTOM_DOCK, CB_SETCURSEL, cur.bottomDockMode, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_LCLICK_MODE, CB_SETCURSEL, cur.leftClickMode, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_MCLICK_MODE, CB_SETCURSEL, cur.middleClickMode, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_RCLICK_MODE, CB_SETCURSEL, cur.rightClickMode, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_SEG_LABEL,   CB_SETCURSEL, cur.segLabelMode, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_SET_THEME,   CB_SETCURSEL, cur.settingsTheme, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_LANG,        CB_SETCURSEL, std::clamp(cur.uiLanguage, 0, kUiLangCount - 1), 0);
    bool actualAutoStart = cur.autoStart ? QueryAutoStartTaskEnabled() : false;
    CheckDlgButton(hwnd, IDC_CHK_AUTO_START, actualAutoStart ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_GUIDE_BUBBLES, cur.showGuideBubbles ? BST_CHECKED : BST_UNCHECKED);
    SendDlgItemMessageW(hwnd, IDC_COMBO_GUIDE_STYLE, CB_SETCURSEL, std::clamp(cur.guideBubbleStyle, 0, 3), 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_GUIDE_SIZE,  CB_SETCURSEL, std::clamp(cur.guideBubbleSize,  0, 2), 0);
    SetDlgItemInt(hwnd, IDC_EDIT_GUIDE_SCALE, std::clamp(cur.guideBubbleScale, 50, 200), FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_GUIDE_DUR,   std::clamp(cur.guideBubbleDurationSec, 0, 60), FALSE);
    int qmIdx = (cur.quickMenuScale <= 92) ? 0 : ((cur.quickMenuScale <= 112) ? 1 : ((cur.quickMenuScale <= 137) ? 2 : 3));
    SendDlgItemMessageW(hwnd, IDC_COMBO_QMENU_SIZE,  CB_SETCURSEL, qmIdx, 0);
    SetDlgItemInt(hwnd, IDC_EDIT_QMENU_SCALE, std::clamp(cur.quickMenuScale, 70, 200), FALSE);
    int ppIdx = (cur.subdirPopupScale <= 92) ? 0 : ((cur.subdirPopupScale <= 112) ? 1 : ((cur.subdirPopupScale <= 137) ? 2 : 3));
    SendDlgItemMessageW(hwnd, IDC_COMBO_POPUP_SIZE,  CB_SETCURSEL, ppIdx, 0);
    SetDlgItemInt(hwnd, IDC_EDIT_POPUP_SCALE, std::clamp(cur.subdirPopupScale, 70, 200), FALSE);
    SendDlgItemMessageW(hwnd, IDC_COMBO_NET_PROFILE, CB_SETCURSEL, std::clamp(cur.netScanProfile, 0, 3), 0);
    SetDlgItemInt(hwnd, IDC_EDIT_NET_DEPTH, std::clamp(cur.netScanMaxDepth, 1, 32), FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_NET_SEC,   std::clamp(cur.netScanMaxSec, 2, 60), FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_NET_CACHE, std::clamp(cur.netScanCacheMin, 0, 120), FALSE);
    SendDlgItemMessageW(hwnd, IDC_COMBO_EXT_REFRESH, CB_SETCURSEL, std::clamp(cur.externalRefreshMode, 0, 3), 0);
    SetDlgItemInt(hwnd, IDC_EDIT_EXT_DELAY, std::clamp(cur.externalRefreshDelaySec, 1, 60), FALSE);
    EnableWindow(GetDlgItem(hwnd, IDC_EDIT_EXT_DELAY), cur.externalRefreshMode == 1 ? TRUE : FALSE);
    CheckDlgButton(hwnd, IDC_CHK_IGN_HIDDEN, cur.ignoreHiddenItems ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_IGN_SYSTEM, cur.ignoreSystemItems ? BST_CHECKED : BST_UNCHECKED);

    CheckDlgButton(hwnd, IDC_CHK_FILE_INFO,   cur.showSelectedFileInfo   ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_FOLDER_INFO, cur.showSelectedFolderInfo ? BST_CHECKED : BST_UNCHECKED);
    HWND hList = GetDlgItem(hwnd, IDC_LIST_PROP_ORDER);
    if (hList) PopulatePropOrderList(hList, cur);

    SetDlgItemTextW(hwnd, IDC_EDIT_ICON_APP,    cur.iconPathAppWindow.c_str());
    SetDlgItemTextW(hwnd, IDC_EDIT_ICON_ACTIVE, cur.iconPathActive.c_str());
    SetDlgItemTextW(hwnd, IDC_EDIT_ICON_SCAN,   cur.iconPathScanning.c_str());
    SetDlgItemTextW(hwnd, IDC_EDIT_ICON_IDLE,   cur.iconPathIdle.c_str());
    SetDlgItemTextW(hwnd, IDC_EDIT_ICON_PROP,   cur.iconPathFileProp.c_str());
    SetDlgItemTextW(hwnd, IDC_EDIT_ICON_ERROR,  cur.iconPathError.c_str());

    g_app.populatingSettings = false;
}

UserSettings ReadSettingsFromControls(HWND hwnd) {
    UserSettings s{};
    auto getText = [&](int cid) -> std::wstring {
        wchar_t b[2048] = {};
        GetDlgItemTextW(hwnd, cid, b, ARRAYSIZE(b));
        return b;
    };
    s.customIdleTitle = getText(IDC_EDIT_IDLE_TITLE);
    s.ignoredPaths    = getText(IDC_EDIT_IGNORE_PATHS);

    s.fontNameCN = getText(IDC_COMBO_FONT_CN);
    s.fontNameEN = getText(IDC_COMBO_FONT_EN);
    if (s.fontNameCN.empty()) s.fontNameCN = L"Microsoft YaHei UI";
    if (s.fontNameEN.empty()) s.fontNameEN = L"Segoe UI";
    s.fontSize = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, nullptr, FALSE)), 7, 18);

    s.barStyle        = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_BAR_STYLE, CB_GETCURSEL, 0, 0)), 0, 3);
    s.barBgMode       = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_GETCURSEL, 0, 0)), 0, 3);
    s.customBgColor   = g_app.editBgColor;
    s.customTextColor = g_app.editTextColor;
    s.colorTheme      = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_GETCURSEL, 0, 0)), 0, 4);
    s.folderMonoColor = g_app.editDirMono;
    s.fileMonoColor   = g_app.editFileMono;
    s.barHeight       = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, nullptr, FALSE)), 28, 64);
    s.barOpacity      = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_OPACITY, nullptr, FALSE)), 140, 255);
    s.cornerRadius    = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_RADIUS, nullptr, FALSE)), 0, 12);
    s.segmentGap      = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_SEG_GAP, nullptr, FALSE)), 0, 8);
    s.showBorder      = (IsDlgButtonChecked(hwnd, IDC_CHK_SHOW_BORDER) == BST_CHECKED);
    s.labelWidthMode  = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_LABEL_MODE, CB_GETCURSEL, 0, 0)), 0, 1);
    s.labelMaxWidth   = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_LABEL_WIDTH, nullptr, FALSE)), 140, 700);

    s.bottomDockMode    = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_BOTTOM_DOCK, CB_GETCURSEL, 0, 0)), 0, 1);
    s.leftClickMode     = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_LCLICK_MODE, CB_GETCURSEL, 0, 0)), 0, 6);
    s.middleClickMode   = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_MCLICK_MODE, CB_GETCURSEL, 0, 0)), 0, 6);
    s.rightClickMode    = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_RCLICK_MODE, CB_GETCURSEL, 0, 0)), 0, 6);
    s.segLabelMode      = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_SEG_LABEL,   CB_GETCURSEL, 0, 0)), 0, 3);
    s.settingsTheme     = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_SET_THEME,   CB_GETCURSEL, 0, 0)), 0, 2);
    s.uiLanguage        = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_LANG,        CB_GETCURSEL, 0, 0)), 0, kUiLangCount - 1);
    s.autoStart         = (IsDlgButtonChecked(hwnd, IDC_CHK_AUTO_START) == BST_CHECKED);
    s.showGuideBubbles  = (IsDlgButtonChecked(hwnd, IDC_CHK_GUIDE_BUBBLES) == BST_CHECKED);
    s.guideBubbleStyle  = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_GUIDE_STYLE, CB_GETCURSEL, 0, 0)), 0, 3);
    s.guideBubbleSize         = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_GUIDE_SIZE,  CB_GETCURSEL, 0, 0)), 0, 2);
    s.guideBubbleScale        = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_GUIDE_SCALE, nullptr, FALSE)), 50, 200);
    s.guideBubbleDurationSec  = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_GUIDE_DUR, nullptr, FALSE)), 0, 60);
    s.quickMenuScale          = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_QMENU_SCALE, nullptr, FALSE)), 70, 200);
    s.subdirPopupScale        = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_POPUP_SCALE, nullptr, FALSE)), 70, 200);
    s.netScanProfile          = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_NET_PROFILE, CB_GETCURSEL, 0, 0)), 0, 3);
    s.netScanMaxDepth         = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_NET_DEPTH, nullptr, FALSE)), 1, 32);
    s.netScanMaxSec           = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_NET_SEC, nullptr, FALSE)), 2, 60);
    s.netScanCacheMin         = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_NET_CACHE, nullptr, FALSE)), 0, 120);
    s.externalRefreshMode     = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_EXT_REFRESH, CB_GETCURSEL, 0, 0)), 0, 3);
    s.externalRefreshDelaySec = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_EXT_DELAY, nullptr, FALSE)), 1, 60);
    s.ignoreHiddenItems = (IsDlgButtonChecked(hwnd, IDC_CHK_IGN_HIDDEN) == BST_CHECKED);
    s.ignoreSystemItems = (IsDlgButtonChecked(hwnd, IDC_CHK_IGN_SYSTEM) == BST_CHECKED);

    RECT winRc{};
    GetWindowRect(hwnd, &winRc);
    float sc = GetDpiScale(hwnd);
    s.settingsWinW = std::clamp(static_cast<int>(std::round((winRc.right - winRc.left) / sc)), 520, 1400);
    s.settingsWinH = std::clamp(static_cast<int>(std::round((winRc.bottom - winRc.top) / sc)), 440, 1000);

    s.showSelectedFileInfo   = (IsDlgButtonChecked(hwnd, IDC_CHK_FILE_INFO)   == BST_CHECKED);
    s.showSelectedFolderInfo = (IsDlgButtonChecked(hwnd, IDC_CHK_FOLDER_INFO) == BST_CHECKED);

    HWND hList = GetDlgItem(hwnd, IDC_LIST_PROP_ORDER);
    if (hList) {
        int cnt = std::min(kPropCount, ListView_GetItemCount(hList));
        for (int i = 0; i < cnt; ++i) {
            LVITEMW item{};
            item.mask  = LVIF_PARAM;
            item.iItem = i;
            if (ListView_GetItem(hList, &item)) {
                int propId = static_cast<int>(item.lParam);
                if (propId >= 0 && propId < kPropCount) {
                    s.propOrder[static_cast<size_t>(i)] = propId;
                    s.propEnabled[static_cast<size_t>(propId)] = (ListView_GetCheckState(hList, i) != FALSE);
                }
            }
        }
    }

    s.iconPathAppWindow = getText(IDC_EDIT_ICON_APP);
    s.iconPathActive    = getText(IDC_EDIT_ICON_ACTIVE);
    s.iconPathScanning  = getText(IDC_EDIT_ICON_SCAN);
    s.iconPathIdle      = getText(IDC_EDIT_ICON_IDLE);
    s.iconPathFileProp  = getText(IDC_EDIT_ICON_PROP);
    s.iconPathError     = getText(IDC_EDIT_ICON_ERROR);
    return s;
}

void ApplySettingsLive(const UserSettings& s, bool persistToDisk) {
    g_uiLang.store(std::clamp(s.uiLanguage, 0, kUiLangCount - 1), std::memory_order_relaxed);
    {
        std::unique_lock lock(g_app.settingsMutex);
        g_app.settings = s;
    }
    if (persistToDisk) {
        SaveUserSettings(s);
    }
    g_app.iconManager.Reload(s);
    ApplyAppWindowIcons();
    if (g_app.hwndSettings && IsWindow(g_app.hwndSettings)) {
        if (IsZoomed(g_app.hwndSettings)) {
            LayoutSettingsWindow(g_app.hwndSettings);
        }
        for (int i = 0; i < 6; ++i) {
            HWND hPrev = GetDlgItem(g_app.hwndSettings, IDC_PREVIEW_ICON_0 + i);
            if (hPrev) InvalidateRect(hPrev, nullptr, FALSE);
        }
    }
    RefreshTrayIconForState(ComputeCurrentVisualState(s, g_app.uiData), true);
    if (!s.showGuideBubbles) g_guideBubble.Hide();
    ApplyBarOpacity();
    SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
    if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
        InvalidateRect(g_app.hwndBar, nullptr, FALSE);
        UpdateWindow(g_app.hwndBar);
    }
    if (g_app.subdirPopup.hwnd && IsWindow(g_app.subdirPopup.hwnd)) {
        SetWindowTextW(g_app.subdirPopup.hwnd, TrCur(UiStr::PopupWindowTitle));
        RECT prc{};
        if (GetWindowRect(g_app.subdirPopup.hwnd, &prc)) {
            float popSc = GetDpiScale(g_app.subdirPopup.hwnd) * (static_cast<float>(std::clamp(s.subdirPopupScale, 70, 200)) / 100.0f);
            HMONITOR hMon = MonitorFromWindow(g_app.subdirPopup.hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{ sizeof(mi) };
            RECT workRc{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
            if (GetMonitorInfoW(hMon, &mi)) workRc = mi.rcWork;
            int maxW = std::max(360, static_cast<int>(workRc.right - workRc.left) - 16);
            int maxH = std::max(260, static_cast<int>(workRc.bottom - workRc.top) - 16);
            int newW = std::clamp(ScalePx(636, popSc), 360, maxW);
            int newH = std::clamp(ScalePx(78 + 14 * 27, popSc), 260, maxH);
            int newX = std::clamp(static_cast<int>(prc.left), static_cast<int>(workRc.left + 8), std::max(static_cast<int>(workRc.left + 8), static_cast<int>(workRc.right - newW - 8)));
            int newY = std::clamp(static_cast<int>(prc.top),  static_cast<int>(workRc.top + 8),  std::max(static_cast<int>(workRc.top + 8),  static_cast<int>(workRc.bottom - newH - 8)));
            SetWindowPos(g_app.subdirPopup.hwnd, nullptr, newX, newY, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(g_app.subdirPopup.hwnd, nullptr, FALSE);
        UpdateWindow(g_app.subdirPopup.hwnd);
    }
    if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
}

void UpdateSettingsUiFontForDpi(HWND hwnd) {
    float sc = GetDpiScale(hwnd);
    // 紧凑清爽的 11px (约 8.5-9pt) 基准字号，按显示器 DPI 精确缩放
    HFONT newFont = CreateFontW(-ScalePx(11, sc), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    if (!newFont) return;
    HFONT oldFont = g_app.settingsUiFont;
    g_app.settingsUiFont = newFont;
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(newFont));
    if (oldFont) DeleteObject(oldFont);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ENTERSIZEMOVE:
            g_app.uiModalDepth.fetch_add(1, std::memory_order_relaxed);
            g_app.lastUiHeartbeatMs.store(GetTickCount64(), std::memory_order_relaxed);
            return 0;
        case WM_CREATE: {
            float sc = GetDpiScale(hwnd);
            g_app.settingsUiFont = CreateFontW(-ScalePx(11, sc), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                               CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
            UserSettings cur{};
            {
                std::shared_lock lock(g_app.settingsMutex);
                cur = g_app.settings;
            }
            g_app.settingsBeforeEdit = cur;
            g_app.settingsSaved = false;

            auto addCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
                DWORD finalStyle = style;
                // 所有普通命令按钮统一使用 BS_OWNERDRAW，在深色/浅色主题下均由 WM_DRAWITEM 精确绘制
                if (_wcsicmp(cls, L"BUTTON") == 0) {
                    DWORD btype = style & BS_TYPEMASK;
                    if (btype == BS_PUSHBUTTON || btype == BS_DEFPUSHBUTTON) {
                        finalStyle = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
                    }
                }
                HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | finalStyle,
                                         0, 0, 80, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                         g_app.hInstance, nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.settingsUiFont), TRUE);
                return c;
            };

            // Owner-draw + Subclass TabControl，彻底消除深色模式下标签栏与页面底色浅灰残留
            HWND hTab = addCtrl(WC_TABCONTROLW, L"", WS_CLIPSIBLINGS | TCS_OWNERDRAWFIXED, IDC_TAB_SETTINGS);
            SetWindowSubclass(hTab, TabDarkSubclassProc, 1, 0);
            const wchar_t* kTabTitles[4] = { L"外观与字体", L"交互与过滤", L"选中属性栏", L"图标与维护" };
            for (int i = 0; i < 4; ++i) {
                TCITEMW ti{};
                ti.mask = TCIF_TEXT;
                ti.pszText = const_cast<LPWSTR>(kTabTitles[i]);
                TabCtrl_InsertItem(hTab, i, &ti);
            }

            // Tab 0
            addCtrl(L"BUTTON", L"空间条外观", BS_GROUPBOX, IDC_GRP_APPEARANCE);
            addCtrl(L"BUTTON", L"字体与标签", BS_GROUPBOX, IDC_GRP_FONT);

            addCtrl(L"STATIC", L"样式:", 0, IDC_LBL_STYLE);
            HWND cbStyle = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_BAR_STYLE);
            for (const auto* s : { L"扁平", L"渐变", L"胶囊", L"线框" }) SendMessageW(cbStyle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));

            addCtrl(L"STATIC", L"配色:", 0, IDC_LBL_THEME);
            HWND cbTheme = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_THEME);
            for (const auto* s : { L"默认多彩", L"莫兰迪", L"商务蓝橙", L"科技霓虹", L"单色渐变" }) SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));

            addCtrl(L"STATIC", L"背景:", 0, IDC_LBL_BG);
            HWND cbBg = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_BG_MODE);
            for (const auto* s : { L"跟随系统", L"浅色", L"深色", L"自定义" }) SendMessageW(cbBg, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
            addCtrl(L"BUTTON", L"背景色", 0, IDC_BTN_PICK_BG_COLOR);
            addCtrl(L"BUTTON", L"文字色", 0, IDC_BTN_PICK_TXT_COLOR);

            addCtrl(L"STATIC", L"单色基色:", 0, IDC_LBL_MONO);
            addCtrl(L"BUTTON", L"文件夹色...", 0, IDC_BTN_PICK_DIR_MONO);
            addCtrl(L"BUTTON", L"文件色...",   0, IDC_BTN_PICK_FILE_MONO);

            addCtrl(L"STATIC", L"分段文字:", 0, IDC_LBL_SEG_LABEL);
            HWND cbSl = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_SEG_LABEL);
            for (const auto* s : { L"名称+占比", L"名称+大小", L"大小+占比", L"仅名称" }) SendMessageW(cbSl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));

            addCtrl(L"STATIC", L"高度(28-64):", 0, IDC_LBL_HEIGHT);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, IDC_EDIT_HEIGHT);
            addCtrl(L"STATIC", L"透明度(140-255):", 0, IDC_LBL_OPACITY);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, IDC_EDIT_OPACITY);

            addCtrl(L"STATIC", L"圆角(0-12):", 0, IDC_LBL_RADIUS);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, IDC_EDIT_RADIUS);
            addCtrl(L"STATIC", L"间距(0-8):", 0, IDC_LBL_GAP);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, IDC_EDIT_SEG_GAP);

            addCtrl(L"BUTTON", L"显示外边框", BS_AUTOCHECKBOX, IDC_CHK_SHOW_BORDER);

            addCtrl(L"STATIC", L"空闲标题:", 0, IDC_LBL_IDLE);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, IDC_EDIT_IDLE_TITLE);

            // 动态枚举本机全部字体，并将最常用中/英文字体置顶
            std::vector<std::wstring> sysFonts;
            EnumInstalledFontNames(sysFonts);

            addCtrl(L"STATIC", L"中文字体:", 0, IDC_LBL_FONT_CN);
            HWND cbCn = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, IDC_COMBO_FONT_CN);
            const wchar_t* kTopCnFonts[] = {
                L"微软雅黑", L"微软雅黑 UI", L"黑体", L"宋体", L"新宋体", L"楷体", L"仿宋", L"等线",
                L"幼圆", L"隶书", L"华文细黑", L"华文楷体", L"华文宋体", L"华文中宋", L"思源黑体",
                L"Microsoft YaHei UI", L"Microsoft YaHei"
            };
            for (const auto* f : kTopCnFonts) SendMessageW(cbCn, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
            for (const auto& f : sysFonts) {
                if (SendMessageW(cbCn, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(f.c_str())) == CB_ERR) {
                    SendMessageW(cbCn, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f.c_str()));
                }
            }
            addCtrl(L"BUTTON", L"选择...", 0, IDC_BTN_PICK_FONT_CN);

            addCtrl(L"STATIC", L"英文字体:", 0, IDC_LBL_FONT_EN);
            HWND cbEn = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, IDC_COMBO_FONT_EN);
            const wchar_t* kTopEnFonts[] = {
                L"Segoe UI", L"Segoe UI Variable", L"Cascadia Code", L"Consolas",
                L"Arial", L"Calibri", L"Tahoma", L"Verdana", L"Georgia", L"Trebuchet MS"
            };
            for (const auto* f : kTopEnFonts) SendMessageW(cbEn, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
            for (const auto& f : sysFonts) {
                if (SendMessageW(cbEn, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(f.c_str())) == CB_ERR) {
                    SendMessageW(cbEn, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f.c_str()));
                }
            }
            addCtrl(L"BUTTON", L"选择...", 0, IDC_BTN_PICK_FONT_EN);

            addCtrl(L"STATIC", L"字号(7-18):", 0, IDC_LBL_FONT_SIZE);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, IDC_EDIT_FONT_SIZE);
            addCtrl(L"STATIC", L"标签宽度:", 0, IDC_LBL_LABEL_W);
            HWND cbLbl = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_LABEL_MODE);
            for (const auto* s : { L"自适应", L"固定宽度" }) SendMessageW(cbLbl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, IDC_EDIT_LABEL_WIDTH);
            addCtrl(L"STATIC", L"px", 0, IDC_LBL_LABEL_PX);

            // Tab 1: 统一左/中/右键动作选项 + 预设忽略规则
            addCtrl(L"BUTTON", L"停靠与鼠标交互", BS_GROUPBOX, IDC_GRP_DOCK_SYS);
            addCtrl(L"BUTTON", L"目录与文件过滤规则", BS_GROUPBOX, IDC_GRP_FILTER);

            addCtrl(L"STATIC", L"底部停靠:", 0, IDC_LBL_DOCK);
            HWND cbDock = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_BOTTOM_DOCK);
            for (const auto* s : { L"底部内嵌", L"底部外贴" }) SendMessageW(cbDock, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));

            addCtrl(L"STATIC", L"UI Theme:", 0, IDC_LBL_SET_THEME);
            HWND cbSetTheme = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_SET_THEME);
            for (const auto* s : { L"Follow System", L"Light", L"Dark" }) SendMessageW(cbSetTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));

            addCtrl(L"STATIC", L"Language:", 0, IDC_LBL_LANG);
            HWND cbLang = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_LANG);
            const wchar_t* kLangNames[kUiLangCount] = {
                L"English", L"简体中文", L"繁體中文", L"日本語", L"한국어", L"Español"
            };
            for (const auto* ln : kLangNames) SendMessageW(cbLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ln));

            const wchar_t* kUnifiedMouseActions[7] = {
                L"打开目录 / 文件", L"目录占比视图", L"快捷菜单",
                L"系统右键菜单", L"复制路径", L"定位所在位置", L"无操作"
            };
            addCtrl(L"STATIC", L"左键动作:", 0, IDC_LBL_LCLICK);
            HWND cbLc = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_LCLICK_MODE);
            addCtrl(L"STATIC", L"中键动作:", 0, IDC_LBL_MCLICK);
            HWND cbMc = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_MCLICK_MODE);
            addCtrl(L"STATIC", L"右键动作:", 0, IDC_LBL_RCLICK);
            HWND cbRc = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_RCLICK_MODE);
            for (const auto* act : kUnifiedMouseActions) {
                SendMessageW(cbLc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(act));
                SendMessageW(cbMc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(act));
                SendMessageW(cbRc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(act));
            }
            addCtrl(L"BUTTON", L"开机自启", BS_AUTOCHECKBOX, IDC_CHK_AUTO_START);
            addCtrl(L"BUTTON", L"悬停功能引导泡泡", BS_AUTOCHECKBOX, IDC_CHK_GUIDE_BUBBLES);
            addCtrl(L"STATIC", L"泡泡风格:", 0, IDC_LBL_GUIDE_STYLE);
            HWND cbGStyle = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_GUIDE_STYLE);
            for (int k = 0; k < 4; ++k) SendMessageW(cbGStyle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
            addCtrl(L"STATIC", L"泡泡尺寸:", 0, IDC_LBL_GUIDE_SIZE);
            HWND cbGSize = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_GUIDE_SIZE);
            for (int k = 0; k < 3; ++k) SendMessageW(cbGSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
            addCtrl(L"EDIT", L"100", WS_BORDER | ES_NUMBER, IDC_EDIT_GUIDE_SCALE);
            addCtrl(L"STATIC", L"%", 0, IDC_LBL_GUIDE_PCT);
            addCtrl(L"STATIC", L"快捷菜单大小:", 0, IDC_LBL_QMENU_SIZE);
            HWND cbQmSize = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_QMENU_SIZE);
            for (int k = 0; k < 4; ++k) SendMessageW(cbQmSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
            addCtrl(L"EDIT", L"100", WS_BORDER | ES_NUMBER, IDC_EDIT_QMENU_SCALE);
            addCtrl(L"STATIC", L"%", 0, IDC_LBL_QMENU_PCT);
            addCtrl(L"STATIC", L"占比视图:", 0, IDC_LBL_POPUP_SIZE);
            HWND cbPpSize = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_POPUP_SIZE);
            for (int k = 0; k < 4; ++k) SendMessageW(cbPpSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
            addCtrl(L"EDIT", L"100", WS_BORDER | ES_NUMBER, IDC_EDIT_POPUP_SCALE);
            addCtrl(L"STATIC", L"%", 0, IDC_LBL_POPUP_PCT);
            addCtrl(L"STATIC", L"泡泡时长:", 0, IDC_LBL_GUIDE_DUR);
            addCtrl(L"EDIT", L"6", WS_BORDER | ES_NUMBER, IDC_EDIT_GUIDE_DUR);
            addCtrl(L"STATIC", L"秒 (0=悬停常驻)", 0, IDC_LBL_GUIDE_SEC);
            addCtrl(L"STATIC", L"外部/网络盘:", 0, IDC_LBL_EXT_REFRESH);
            HWND cbExtRef = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_EXT_REFRESH);
            for (int k = 0; k < 4; ++k) SendMessageW(cbExtRef, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
            addCtrl(L"STATIC", L"延迟(秒):", 0, IDC_LBL_EXT_DELAY);
            addCtrl(L"EDIT", L"3", WS_BORDER | ES_NUMBER, IDC_EDIT_EXT_DELAY);
            addCtrl(L"STATIC", L"服务器扫描:", 0, IDC_LBL_NET_PROFILE);
            HWND cbNetProf = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_NET_PROFILE);
            for (int k = 0; k < 4; ++k) SendMessageW(cbNetProf, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
            addCtrl(L"EDIT", L"2", WS_BORDER | ES_NUMBER, IDC_EDIT_NET_DEPTH);
            addCtrl(L"STATIC", L"层", 0, IDC_LBL_NET_DEPTH);
            addCtrl(L"EDIT", L"5", WS_BORDER | ES_NUMBER, IDC_EDIT_NET_SEC);
            addCtrl(L"STATIC", L"秒", 0, IDC_LBL_NET_SEC);
            addCtrl(L"EDIT", L"10", WS_BORDER | ES_NUMBER, IDC_EDIT_NET_CACHE);
            addCtrl(L"STATIC", L"分缓", 0, IDC_LBL_NET_CACHE);

            addCtrl(L"BUTTON", L"忽略隐藏目录与隐藏文件", BS_AUTOCHECKBOX, IDC_CHK_IGN_HIDDEN);
            addCtrl(L"BUTTON", L"忽略系统保护目录与文件", BS_AUTOCHECKBOX, IDC_CHK_IGN_SYSTEM);
            addCtrl(L"STATIC", L"常用预设:", 0, IDC_LBL_IGN_PRESET);
            HWND cbPreset = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDC_COMBO_IGN_PRESET);
            const wchar_t* kIgnPresets[5] = {
                L"系统目录 (Windows / ProgramData / 回收站)",
                L"开发依赖 (node_modules / .git / build / dist)",
                L"临时与缓存 (Temp / Cache / Code Cache)",
                L"软件安装目录 (Program Files)",
                L"隐藏配置目录 (.vscode / .idea / .cache)"
            };
            for (const auto* pr : kIgnPresets) SendMessageW(cbPreset, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(pr));
            SendMessageW(cbPreset, CB_SETCURSEL, 0, 0);
            addCtrl(L"BUTTON", L"添加预设", 0, IDC_BTN_ADD_PRESET);

            addCtrl(L"STATIC", L"自定义忽略路径或目录名（分号 ; 分隔，命中时自动隐藏空间条）:", 0, IDC_LBL_IGNORE_PATHS);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL, IDC_EDIT_IGNORE_PATHS);
            addCtrl(L"BUTTON", L"添加当前浏览目录", 0, IDC_BTN_ADD_CUR_IGN);
            addCtrl(L"BUTTON", L"清空规则",         0, IDC_BTN_CLEAR_IGN);
            addCtrl(L"STATIC", L"提示: 全局快捷键 Alt+Shift+S 可随时一键隐藏或显示空间条。", 0, IDC_LBL_IGNORE_HINT);

            // Tab 2
            addCtrl(L"BUTTON", L"单击选中属性栏配置", BS_GROUPBOX, IDC_GRP_PROPS);
            addCtrl(L"BUTTON", L"选中文件时显示属性", BS_AUTOCHECKBOX, IDC_CHK_FILE_INFO);
            addCtrl(L"BUTTON", L"选中文件夹时显示属性", BS_AUTOCHECKBOX, IDC_CHK_FOLDER_INFO);
            addCtrl(L"STATIC", L"勾选显示项，拖拽条目调整顺序:", 0, IDC_LBL_PROP_HINT);

            HWND hList = CreateWindowExW(
                WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                0, 0, 200, 160, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIST_PROP_ORDER)),
                g_app.hInstance, nullptr
            );
            SendMessageW(hList, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.settingsUiFont), TRUE);
            ListView_SetExtendedListViewStyle(hList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
            LVCOLUMNW col{};
            col.mask = LVCF_WIDTH;
            col.cx   = 360;
            ListView_InsertColumn(hList, 0, &col);

            // Tab 3
            addCtrl(L"BUTTON", L"程序与托盘状态图标 (.ico/.png/.bmp)", BS_GROUPBOX, IDC_GRP_ICONS);
            const wchar_t* iconLabels[6] = { L"窗口图标:", L"活跃状态:", L"索引状态:", L"待机状态:", L"属性模式:", L"异常状态:" };
            for (int i = 0; i < 6; ++i) {
                addCtrl(L"STATIC", iconLabels[i], 0, IDC_LBL_ICON_0 + i);
                addCtrl(L"STATIC", L"", SS_OWNERDRAW, IDC_PREVIEW_ICON_0 + i);
                addCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, IDC_EDIT_ICON_APP + i);
                addCtrl(L"BUTTON", L"浏览...", 0, IDC_BTN_BROWSE_APP + i);
            }
            addCtrl(L"BUTTON", L"配置迁移与诊断维护", BS_GROUPBOX, IDC_GRP_MAINT);
            addCtrl(L"BUTTON", L"导入配置", 0, IDC_BTN_IMPORT_CFG);
            addCtrl(L"BUTTON", L"导出配置", 0, IDC_BTN_EXPORT_CFG);
            addCtrl(L"BUTTON", L"恢复默认", 0, IDC_BTN_RESET);
            addCtrl(L"BUTTON", L"导出诊断日志", 0, IDC_BTN_OPEN_LOGS);

            // Footer
            addCtrl(L"STATIC", L"所有修改即时预览生效", 0, IDC_LBL_LIVE_HINT);
            addCtrl(L"BUTTON", L"保存并关闭", BS_DEFPUSHBUTTON, IDC_BTN_SAVE);
            addCtrl(L"BUTTON", L"取消",       0, IDC_BTN_CANCEL);

            PopulateSettingsControls(hwnd, cur);
            RefreshSettingsWindowLanguage(hwnd, cur.uiLanguage);
            ApplySettingsWindowTheme(hwnd, cur.settingsTheme);
            UpdateSettingsTabVisibility(hwnd, 0);
            LayoutSettingsWindow(hwnd);
            SetTimer(hwnd, kTimerSettingsGuideId, 160, nullptr);
            return 0;
        }

        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis) break;
            bool dark = g_app.settingsIsDark;

            if (dis->CtlType == ODT_BUTTON) {
                bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
                bool focused  = (dis->itemState & ODS_FOCUS) != 0;
                bool isPrimary = (dis->CtlID == IDC_BTN_SAVE);

                COLORREF bg{}, border{}, fg{};
                if (isPrimary) {
                    bg     = pressed ? RGB(20, 95, 196) : (dark ? RGB(42, 128, 235) : RGB(26, 115, 232));
                    border = dark ? RGB(86, 162, 255) : RGB(20, 95, 196);
                    fg     = RGB(255, 255, 255);
                } else if (dark) {
                    bg     = pressed ? RGB(66, 72, 86) : RGB(48, 53, 64);
                    border = focused ? RGB(86, 162, 255) : RGB(76, 83, 98);
                    fg     = RGB(240, 243, 248);
                } else {
                    bg     = pressed ? RGB(226, 232, 242) : RGB(255, 255, 255);
                    border = focused ? RGB(26, 115, 232) : RGB(196, 204, 218);
                    fg     = RGB(28, 32, 40);
                }

                // 先用父背景色擦除圆角外缘，再绘制圆角按钮与居中文字
                HBRUSH outerBr = g_app.settingsBgBrush ? g_app.settingsBgBrush : CreateSolidBrush(dark ? RGB(32, 35, 42) : RGB(249, 250, 252));
                FillRect(dis->hDC, &dis->rcItem, outerBr);
                if (!g_app.settingsBgBrush) DeleteObject(outerBr);

                HBRUSH fillBr = CreateSolidBrush(bg);
                HPEN   pen    = CreatePen(PS_SOLID, 1, border);
                HGDIOBJ oldBr  = SelectObject(dis->hDC, fillBr);
                HGDIOBJ oldPen = SelectObject(dis->hDC, pen);
                RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, 6, 6);
                SelectObject(dis->hDC, oldPen);
                SelectObject(dis->hDC, oldBr);
                DeleteObject(pen);
                DeleteObject(fillBr);

                wchar_t btnText[128] = {};
                GetWindowTextW(dis->hwndItem, btnText, ARRAYSIZE(btnText));
                HFONT oldF = g_app.settingsUiFont ? static_cast<HFONT>(SelectObject(dis->hDC, g_app.settingsUiFont)) : nullptr;
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, fg);
                RECT txtRc = dis->rcItem;
                if (pressed) OffsetRect(&txtRc, 0, 1);
                DrawTextW(dis->hDC, btnText, -1, &txtRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                if (oldF) SelectObject(dis->hDC, oldF);
                return TRUE;
            }

            if (dis->CtlID >= IDC_PREVIEW_ICON_0 && dis->CtlID < IDC_PREVIEW_ICON_0 + 6) {
                int idx = static_cast<int>(dis->CtlID - IDC_PREVIEW_ICON_0);
                HBRUSH outerBr = g_app.settingsBgBrush ? g_app.settingsBgBrush : CreateSolidBrush(dark ? RGB(32, 35, 42) : RGB(249, 250, 252));
                FillRect(dis->hDC, &dis->rcItem, outerBr);
                if (!g_app.settingsBgBrush) DeleteObject(outerBr);

                HBRUSH tileBr = CreateSolidBrush(dark ? RGB(44, 48, 58) : RGB(255, 255, 255));
                HPEN   tilePen = CreatePen(PS_SOLID, 1, dark ? RGB(74, 82, 98) : RGB(206, 214, 226));
                HGDIOBJ oldBr  = SelectObject(dis->hDC, tileBr);
                HGDIOBJ oldPen = SelectObject(dis->hDC, tilePen);
                RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, 5, 5);
                SelectObject(dis->hDC, oldPen);
                SelectObject(dis->hDC, oldBr);
                DeleteObject(tilePen);
                DeleteObject(tileBr);

                auto bmp = (idx == 0)
                    ? g_app.iconManager.GetAppWindowBitmap()
                    : g_app.iconManager.GetBarBitmap(static_cast<AppVisualState>(idx - 1));
                if (bmp) {
                    Gdiplus::Graphics g(dis->hDC);
                    g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
                    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                    int pad = 2;
                    int w = std::max(8, static_cast<int>(dis->rcItem.right - dis->rcItem.left) - pad * 2);
                    int h = std::max(8, static_cast<int>(dis->rcItem.bottom - dis->rcItem.top) - pad * 2);
                    g.DrawImage(bmp.get(), dis->rcItem.left + pad, dis->rcItem.top + pad, w, h);
                }
                return TRUE;
            }

            if (dis->CtlID == IDC_TAB_SETTINGS) {
                bool selected = (dis->itemState & ODS_SELECTED) != 0;
                COLORREF bg = selected
                    ? (dark ? RGB(48, 54, 66) : RGB(255, 255, 255))
                    : (dark ? RGB(32, 35, 42) : RGB(238, 241, 246));
                COLORREF fg = selected
                    ? (dark ? RGB(248, 250, 255) : RGB(20, 24, 32))
                    : (dark ? RGB(172, 180, 196) : RGB(84, 92, 108));
                HBRUSH br = CreateSolidBrush(bg);
                FillRect(dis->hDC, &dis->rcItem, br);
                DeleteObject(br);

                if (selected) {
                    HBRUSH acc = CreateSolidBrush(dark ? RGB(76, 160, 255) : RGB(26, 115, 232));
                    RECT ind = dis->rcItem;
                    ind.top = ind.bottom - 2;
                    FillRect(dis->hDC, &ind, acc);
                    DeleteObject(acc);
                }

                wchar_t text[64] = {};
                TCITEMW ti{};
                ti.mask = TCIF_TEXT;
                ti.pszText = text;
                ti.cchTextMax = ARRAYSIZE(text);
                TabCtrl_GetItem(dis->hwndItem, dis->itemID, &ti);

                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, fg);
                DrawTextW(dis->hDC, text, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                return TRUE;
            }
            break;
        }

        case WM_ACTIVATEAPP:
            if (wParam == FALSE) {
                if (g_guideBubble.IsVisible()) g_guideBubble.Hide();
            }
            // 设置窗口保持正常桌面窗口行为：失焦时自然退到其他程序后面并保留在任务栏，同时立即重新对齐资源管理器空间条
            CheckActiveExplorerAndTabOnUiThread();
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                if (g_guideBubble.IsVisible()) g_guideBubble.Hide();
                CheckActiveExplorerAndTabOnUiThread();
            } else {
                SyncBarPositionImmediate(nullptr, true);
                if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                    InvalidateRect(g_app.hwndBar, nullptr, FALSE);
                    UpdateWindow(g_app.hwndBar);
                }
            }
            return 0;

        case WM_GETMINMAXINFO: {
            float sc = GetDpiScale(hwnd);
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = ScalePx(600, sc);
            mmi->ptMinTrackSize.y = ScalePx(612, sc);
            return 0;
        }

        case WM_DPICHANGED: {
            auto* suggested = reinterpret_cast<RECT*>(lParam);
            UpdateSettingsUiFontForDpi(hwnd);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutSettingsWindow(hwnd);
            return 0;
        }

        case WM_MOVING:
        case WM_MOVE:
            if (!IsIconic(hwnd)) SyncBarPositionImmediate(g_app.targetExplorer.load(), false);
            return 0;

        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                CheckActiveExplorerAndTabOnUiThread();
            } else {
                LayoutSettingsWindow(hwnd);
                SyncBarPositionImmediate(g_app.targetExplorer.load(), false);
            }
            return 0;

        case WM_EXITSIZEMOVE:
            g_app.lastUiHeartbeatMs.store(GetTickCount64(), std::memory_order_relaxed);
            if (g_app.uiModalDepth.load(std::memory_order_relaxed) > 0) {
                g_app.uiModalDepth.fetch_sub(1, std::memory_order_relaxed);
            }
            RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            SyncBarPositionImmediate(g_app.targetExplorer.load(), false);
            return 0;

        case WM_ERASEBKGND:
            if (g_app.settingsBgBrush) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                FillRect(reinterpret_cast<HDC>(wParam), &rc, g_app.settingsBgBrush);
                return 1;
            }
            break;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (g_app.settingsIsDark && g_app.settingsBgBrush) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, RGB(238, 240, 246));
                SetBkColor(hdc, RGB(32, 35, 42));
                return reinterpret_cast<LRESULT>(g_app.settingsBgBrush);
            }
            break;

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (g_app.settingsIsDark && g_app.settingsEdBrush) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, RGB(238, 240, 246));
                SetBkColor(hdc, RGB(44, 48, 58));
                return reinterpret_cast<LRESULT>(g_app.settingsEdBrush);
            }
            break;

        case WM_NOTIFY: {
            auto* nmhdr = reinterpret_cast<NMHDR*>(lParam);
            if (nmhdr && nmhdr->idFrom == IDC_TAB_SETTINGS && nmhdr->code == TCN_SELCHANGE) {
                int sel = TabCtrl_GetCurSel(nmhdr->hwndFrom);
                UpdateSettingsTabVisibility(hwnd, sel);
                RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
                if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                    InvalidateRect(g_app.hwndBar, nullptr, FALSE);
                    UpdateWindow(g_app.hwndBar);
                }
                return 0;
            }
            if (nmhdr && nmhdr->idFrom == IDC_LIST_PROP_ORDER && nmhdr->code == LVN_BEGINDRAG) {
                auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                g_app.dragPropIndex = nmlv->iItem;
                SetCapture(hwnd);
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                return 0;
            }
            if (nmhdr && nmhdr->idFrom == IDC_LIST_PROP_ORDER && nmhdr->code == LVN_ITEMCHANGED && !g_app.populatingSettings) {
                ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
            }
            break;
        }

        case WM_MOUSEMOVE:
            if (g_app.dragPropIndex >= 0) {
                HWND hList = GetDlgItem(hwnd, IDC_LIST_PROP_ORDER);
                if (hList) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    ScreenToClient(hList, &pt);
                    LVHITTESTINFO hti{};
                    hti.pt = pt;
                    int target = ListView_HitTest(hList, &hti);
                    if (target >= 0 && target != g_app.dragPropIndex) {
                        MoveListViewItem(hList, g_app.dragPropIndex, target);
                        g_app.dragPropIndex = target;
                    }
                }
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                return 0;
            }
            break;

        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED:
            if (g_app.dragPropIndex >= 0) {
                g_app.dragPropIndex = -1;
                if (msg == WM_LBUTTONUP) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                if (!g_app.populatingSettings) ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
            }
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_COMBO_SET_THEME && code == CBN_SELCHANGE) {
                int tm = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_SET_THEME, CB_GETCURSEL, 0, 0));
                ApplySettingsWindowTheme(hwnd, tm);
                if (!g_app.populatingSettings) ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
            } else if (id == IDC_COMBO_LANG && code == CBN_SELCHANGE) {
                int newLang = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_LANG, CB_GETCURSEL, 0, 0)), 0, kUiLangCount - 1);
                g_uiLang.store(newLang, std::memory_order_relaxed);
                RefreshSettingsWindowLanguage(hwnd, newLang);
                if (!g_app.populatingSettings) ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
            } else if (id == IDC_BTN_PICK_BG_COLOR) {
                if (PickColorDialog(hwnd, g_app.editBgColor)) {
                    SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_SETCURSEL, 3, 0);
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_PICK_TXT_COLOR) {
                if (PickColorDialog(hwnd, g_app.editTextColor)) {
                    SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_SETCURSEL, 3, 0);
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_PICK_DIR_MONO) {
                if (PickColorDialog(hwnd, g_app.editDirMono)) {
                    SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_SETCURSEL, 4, 0);
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_PICK_FILE_MONO) {
                if (PickColorDialog(hwnd, g_app.editFileMono)) {
                    SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_SETCURSEL, 4, 0);
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_PICK_FONT_CN || id == IDC_BTN_PICK_FONT_EN) {
                int targetCombo = (id == IDC_BTN_PICK_FONT_CN) ? IDC_COMBO_FONT_CN : IDC_COMBO_FONT_EN;
                wchar_t fBuf[128] = {};
                GetDlgItemTextW(hwnd, targetCombo, fBuf, ARRAYSIZE(fBuf));
                std::wstring fName = fBuf[0] ? fBuf : L"Microsoft YaHei UI";
                int fSize = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, nullptr, FALSE)), 7, 18);
                if (PickFontDialog(hwnd, fName, fSize)) {
                    g_app.populatingSettings = true;
                    SetDlgItemTextW(hwnd, targetCombo, fName.c_str());
                    SetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, fSize, FALSE);
                    g_app.populatingSettings = false;
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id >= IDC_BTN_BROWSE_APP && id <= IDC_BTN_BROWSE_ERROR) {
                int editId = IDC_EDIT_ICON_APP + (id - IDC_BTN_BROWSE_APP);
                std::wstring picked;
                if (BrowseIconFile(hwnd, picked)) {
                    SetDlgItemTextW(hwnd, editId, picked.c_str());
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_ADD_PRESET) {
                int sel = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_IGN_PRESET, CB_GETCURSEL, 0, 0));
                const wchar_t* kPresetValues[5] = {
                    L"C:\\Windows;C:\\ProgramData;C:\\$Recycle.Bin;System Volume Information",
                    L"node_modules;.git;.venv;target;build;dist;__pycache__",
                    L"Temp;Cache;Caches;Code Cache;GPUCache",
                    L"C:\\Program Files;C:\\Program Files (x86)",
                    L".vscode;.idea;.cache;.npm;.yarn"
                };
                if (sel >= 0 && sel < 5) {
                    AppendUniqueIgnoreRules(hwnd, kPresetValues[sel]);
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_ADD_CUR_IGN) {
                if (!g_app.uiData.currentPath.empty()) {
                    AppendUniqueIgnoreRules(hwnd, g_app.uiData.currentPath);
                    ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
                }
            } else if (id == IDC_BTN_CLEAR_IGN) {
                SetDlgItemTextW(hwnd, IDC_EDIT_IGNORE_PATHS, L"");
                ApplySettingsLive(ReadSettingsFromControls(hwnd), false);
            } else if (id == IDC_BTN_SAVE) {
                UserSettings s = ReadSettingsFromControls(hwnd);
                bool autoStartOk = ApplyAutoStartTask(s.autoStart);
                PushDiagCode(L"AUTOSTART_SET", autoStartOk ? (s.autoStart ? 1 : 0) : -1,
                             s.autoStart ? L"Register Task Scheduler auto-start" : L"Remove Task Scheduler auto-start");
                if (s.autoStart && !autoStartOk) {
                    s.autoStart = false;
                    CheckDlgButton(hwnd, IDC_CHK_AUTO_START, BST_UNCHECKED);
                    ScopedSettingsModal modalGuard;
                    MessageBoxW(hwnd, TrCur(UiStr::MsgAutoStartFail), L"FolderSizeBar", MB_OK | MB_ICONWARNING);
                }
                g_app.settingsSaved = true;
                ApplySettingsLive(s, true);
                PushDiagEvent(L"用户保存并应用了个性化设置");
                DestroyWindow(hwnd);
            } else if (id == IDC_BTN_CANCEL) {
                g_app.settingsSaved = false;
                ApplySettingsLive(g_app.settingsBeforeEdit, false);
                DestroyWindow(hwnd);
            } else if (id == IDC_BTN_RESET) {
                UserSettings def{};
                PopulateSettingsControls(hwnd, def);
                RefreshSettingsWindowLanguage(hwnd, def.uiLanguage);
                ApplySettingsWindowTheme(hwnd, def.settingsTheme);
                ApplySettingsLive(def, false);
            } else if (id == IDC_BTN_EXPORT_CFG) {
                ScopedSettingsModal modalGuard;
                wchar_t pathBuf[MAX_PATH] = L"FolderSizeBar_preset.ini";
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner   = hwnd;
                ofn.lpstrFilter = TrCur(UiStr::FilterIni);
                ofn.lpstrFile   = pathBuf;
                ofn.nMaxFile    = MAX_PATH;
                ofn.lpstrDefExt = L"ini";
                ofn.Flags       = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
                if (GetSaveFileNameW(&ofn)) {
                    SaveUserSettingsTo(ReadSettingsFromControls(hwnd), pathBuf);
                    MessageBoxW(hwnd, TrCur(UiStr::MsgConfigExported), L"FolderSizeBar", MB_OK | MB_ICONINFORMATION);
                }
            } else if (id == IDC_BTN_IMPORT_CFG) {
                ScopedSettingsModal modalGuard;
                wchar_t pathBuf[MAX_PATH] = {};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner   = hwnd;
                ofn.lpstrFilter = TrCur(UiStr::FilterIni);
                ofn.lpstrFile   = pathBuf;
                ofn.nMaxFile    = MAX_PATH;
                ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameW(&ofn)) {
                    UserSettings loaded = LoadUserSettingsFrom(pathBuf);
                    PopulateSettingsControls(hwnd, loaded);
                    RefreshSettingsWindowLanguage(hwnd, loaded.uiLanguage);
                    ApplySettingsWindowTheme(hwnd, loaded.settingsTheme);
                    ApplySettingsLive(loaded, false);
                }
            } else if (id == IDC_BTN_OPEN_LOGS) {
                WriteDiagnosticReport(L"ManualDiag");
                LaunchShellOpenAsync(GetLogsDir());
            } else if (id == IDC_EDIT_IDLE_TITLE && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
                if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                    InvalidateRect(g_app.hwndBar, nullptr, FALSE);
                    UpdateWindow(g_app.hwndBar);
                }
            } else if (!g_app.populatingSettings &&
                       (code == CBN_SELCHANGE || code == CBN_EDITCHANGE || code == BN_CLICKED || code == EN_CHANGE)) {
                if (id == IDC_COMBO_BAR_STYLE || id == IDC_COMBO_THEME || id == IDC_COMBO_BG_MODE ||
                    id == IDC_COMBO_SEG_LABEL || id == IDC_COMBO_FONT_CN || id == IDC_COMBO_FONT_EN ||
                    id == IDC_COMBO_LABEL_MODE || id == IDC_COMBO_BOTTOM_DOCK ||
                    id == IDC_COMBO_LCLICK_MODE || id == IDC_COMBO_MCLICK_MODE || id == IDC_COMBO_RCLICK_MODE ||
                    id == IDC_CHK_SHOW_BORDER || id == IDC_CHK_FILE_INFO || id == IDC_CHK_FOLDER_INFO ||
                    id == IDC_CHK_IGN_HIDDEN || id == IDC_CHK_IGN_SYSTEM || id == IDC_CHK_GUIDE_BUBBLES ||
                    id == IDC_COMBO_GUIDE_STYLE || id == IDC_COMBO_GUIDE_SIZE || id == IDC_EDIT_GUIDE_SCALE ||
                    id == IDC_EDIT_GUIDE_DUR ||
                    id == IDC_COMBO_QMENU_SIZE || id == IDC_EDIT_QMENU_SCALE ||
                    id == IDC_COMBO_POPUP_SIZE || id == IDC_EDIT_POPUP_SCALE ||
                    id == IDC_COMBO_EXT_REFRESH || id == IDC_EDIT_EXT_DELAY ||
                    id == IDC_COMBO_NET_PROFILE || id == IDC_EDIT_NET_DEPTH ||
                    id == IDC_EDIT_NET_SEC || id == IDC_EDIT_NET_CACHE ||
                    id == IDC_EDIT_HEIGHT || id == IDC_EDIT_OPACITY || id == IDC_EDIT_RADIUS ||
                    id == IDC_EDIT_SEG_GAP || id == IDC_EDIT_FONT_SIZE || id == IDC_EDIT_LABEL_WIDTH ||
                    id == IDC_EDIT_IDLE_TITLE || (id >= IDC_EDIT_ICON_APP && id <= IDC_EDIT_ICON_ERROR)) {
                    if (id == IDC_COMBO_GUIDE_SIZE && code == CBN_SELCHANGE) {
                        int gSel = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_GUIDE_SIZE, CB_GETCURSEL, 0, 0));
                        int pct = (gSel == 0) ? 80 : ((gSel == 2) ? 125 : 100);
                        g_app.populatingSettings = true;
                        SetDlgItemInt(hwnd, IDC_EDIT_GUIDE_SCALE, pct, FALSE);
                        g_app.populatingSettings = false;
                    } else if (id == IDC_COMBO_QMENU_SIZE && code == CBN_SELCHANGE) {
                        int qSel = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_QMENU_SIZE, CB_GETCURSEL, 0, 0));
                        const int kQmPct[4] = { 85, 100, 125, 150 };
                        int pct = (qSel >= 0 && qSel < 4) ? kQmPct[qSel] : 100;
                        g_app.populatingSettings = true;
                        SetDlgItemInt(hwnd, IDC_EDIT_QMENU_SCALE, pct, FALSE);
                        g_app.populatingSettings = false;
                    } else if (id == IDC_COMBO_POPUP_SIZE && code == CBN_SELCHANGE) {
                        int pSel = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_POPUP_SIZE, CB_GETCURSEL, 0, 0));
                        const int kPpPct[4] = { 85, 100, 125, 150 };
                        int pct = (pSel >= 0 && pSel < 4) ? kPpPct[pSel] : 100;
                        g_app.populatingSettings = true;
                        SetDlgItemInt(hwnd, IDC_EDIT_POPUP_SCALE, pct, FALSE);
                        g_app.populatingSettings = false;
                    } else if (id == IDC_COMBO_NET_PROFILE && code == CBN_SELCHANGE) {
                        int nSel = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_NET_PROFILE, CB_GETCURSEL, 0, 0));
                        if (nSel >= 0 && nSel <= 2) {
                            const int kDep[3] = { 2, 4, 16 };
                            const int kSec[3] = { 5, 8, 20 };
                            const int kCac[3] = { 10, 5, 3 };
                            g_app.populatingSettings = true;
                            SetDlgItemInt(hwnd, IDC_EDIT_NET_DEPTH, kDep[nSel], FALSE);
                            SetDlgItemInt(hwnd, IDC_EDIT_NET_SEC,   kSec[nSel], FALSE);
                            SetDlgItemInt(hwnd, IDC_EDIT_NET_CACHE, kCac[nSel], FALSE);
                            g_app.populatingSettings = false;
                        }
                    } else if ((id == IDC_EDIT_NET_DEPTH || id == IDC_EDIT_NET_SEC || id == IDC_EDIT_NET_CACHE) && code == EN_CHANGE) {
                        g_app.populatingSettings = true;
                        SendDlgItemMessageW(hwnd, IDC_COMBO_NET_PROFILE, CB_SETCURSEL, 3, 0);
                        g_app.populatingSettings = false;
                    }
                    UserSettings live = ReadSettingsFromControls(hwnd);
                    if (id == IDC_COMBO_EXT_REFRESH) {
                        EnableWindow(GetDlgItem(hwnd, IDC_EDIT_EXT_DELAY), live.externalRefreshMode == 1 ? TRUE : FALSE);
                    }
                    ApplySettingsLive(live, false);
                    if ((id == IDC_COMBO_GUIDE_STYLE || id == IDC_COMBO_GUIDE_SIZE || id == IDC_EDIT_GUIDE_SCALE || id == IDC_EDIT_GUIDE_DUR) && live.showGuideBubbles) {
                        HWND hCtl = GetDlgItem(hwnd, id);
                        RECT crc{};
                        if (hCtl && GetWindowRect(hCtl, &crc)) {
                            POINT pt{ (crc.left + crc.right) / 2, crc.top };
                            bool dark = (live.settingsTheme == 0) ? g_app.cachedSysDark.load() : (live.settingsTheme == 2);
                            g_guideBubble.Show(L"set_preview_bubble",
                                TrCur(UiStr::GuideSetDockLangTitle),
                                TrCur(UiStr::GuideSetDockLangBody),
                                pt, true, dark, GetDpiScale(hwnd), g_app.hInstance);
                        }
                    }
                }
            }
            return 0;
        }

        case WM_TIMER: {
            if (wParam == kTimerSettingsGuideId) {
                static int s_lastHoverTopic = -1;
                static uint64_t s_hoverSinceMs = 0;
                bool enabled = false;
                int themeMode = 0;
                {
                    std::shared_lock lock(g_app.settingsMutex);
                    enabled   = g_app.settings.showGuideBubbles;
                    themeMode = g_app.settings.settingsTheme;
                }
                if (!enabled || GetForegroundWindow() != hwnd || IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
                    s_lastHoverTopic = -1;
                    if (g_guideBubble.IsVisible()) g_guideBubble.Hide();
                    return 0;
                }
                POINT pt{};
                GetCursorPos(&pt);
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                if (!PtInRect(&wr, pt)) {
                    if (s_lastHoverTopic != -1) {
                        s_lastHoverTopic = -1;
                        g_guideBubble.Hide();
                    }
                    return 0;
                }
                POINT cpt = pt;
                ScreenToClient(hwnd, &cpt);
                HWND hChild = ChildWindowFromPointEx(hwnd, cpt, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
                int cid = (hChild && hChild != hwnd) ? GetDlgCtrlID(hChild) : 0;
                int topic = -1;
                if (cid == IDC_GRP_APPEARANCE || cid == IDC_COMBO_BAR_STYLE || cid == IDC_COMBO_THEME ||
                    cid == IDC_COMBO_BG_MODE || cid == IDC_COMBO_SEG_LABEL || cid == IDC_EDIT_HEIGHT ||
                    cid == IDC_EDIT_OPACITY || cid == IDC_EDIT_RADIUS || cid == IDC_EDIT_SEG_GAP ||
                    cid == IDC_CHK_SHOW_BORDER || cid == IDC_BTN_PICK_BG_COLOR || cid == IDC_BTN_PICK_TXT_COLOR ||
                    cid == IDC_BTN_PICK_DIR_MONO || cid == IDC_BTN_PICK_FILE_MONO ||
                    cid == IDC_LBL_STYLE || cid == IDC_LBL_THEME || cid == IDC_LBL_BG || cid == IDC_LBL_SEG_LABEL) {
                    topic = 0;
                } else if (cid == IDC_GRP_FONT || cid == IDC_COMBO_FONT_CN || cid == IDC_COMBO_FONT_EN ||
                           cid == IDC_BTN_PICK_FONT_CN || cid == IDC_BTN_PICK_FONT_EN || cid == IDC_EDIT_FONT_SIZE ||
                           cid == IDC_COMBO_LABEL_MODE || cid == IDC_EDIT_LABEL_WIDTH || cid == IDC_EDIT_IDLE_TITLE) {
                    topic = 1;
                } else if (cid == IDC_COMBO_BOTTOM_DOCK || cid == IDC_COMBO_SET_THEME || cid == IDC_COMBO_LANG ||
                           cid == IDC_CHK_AUTO_START || cid == IDC_CHK_GUIDE_BUBBLES ||
                           cid == IDC_COMBO_GUIDE_STYLE || cid == IDC_COMBO_GUIDE_SIZE ||
                           cid == IDC_LBL_GUIDE_STYLE || cid == IDC_LBL_GUIDE_SIZE ||
                           cid == IDC_COMBO_EXT_REFRESH || cid == IDC_EDIT_EXT_DELAY ||
                           cid == IDC_LBL_EXT_REFRESH || cid == IDC_LBL_EXT_DELAY ||
                           cid == IDC_LBL_DOCK || cid == IDC_LBL_SET_THEME || cid == IDC_LBL_LANG) {
                    topic = 2;
                } else if (cid == IDC_COMBO_LCLICK_MODE || cid == IDC_COMBO_MCLICK_MODE || cid == IDC_COMBO_RCLICK_MODE ||
                           cid == IDC_LBL_LCLICK || cid == IDC_LBL_MCLICK || cid == IDC_LBL_RCLICK) {
                    topic = 3;
                } else if (cid == IDC_GRP_FILTER || cid == IDC_CHK_IGN_HIDDEN || cid == IDC_CHK_IGN_SYSTEM ||
                           cid == IDC_COMBO_IGN_PRESET || cid == IDC_BTN_ADD_PRESET || cid == IDC_EDIT_IGNORE_PATHS ||
                           cid == IDC_BTN_ADD_CUR_IGN || cid == IDC_BTN_CLEAR_IGN) {
                    topic = 4;
                } else if (cid == IDC_GRP_PROPS || cid == IDC_CHK_FILE_INFO || cid == IDC_CHK_FOLDER_INFO ||
                           cid == IDC_LIST_PROP_ORDER || cid == IDC_LBL_PROP_HINT) {
                    topic = 5;
                } else if (cid == IDC_GRP_ICONS || (cid >= IDC_EDIT_ICON_APP && cid <= IDC_EDIT_ICON_ERROR) ||
                           (cid >= IDC_BTN_BROWSE_APP && cid <= IDC_BTN_BROWSE_ERROR) ||
                           (cid >= IDC_LBL_ICON_0 && cid <= (IDC_LBL_ICON_0 + 5)) ||
                           (cid >= IDC_PREVIEW_ICON_0 && cid <= (IDC_PREVIEW_ICON_0 + 5))) {
                    topic = 6;
                } else if (cid == IDC_GRP_MAINT || cid == IDC_BTN_IMPORT_CFG || cid == IDC_BTN_EXPORT_CFG ||
                           cid == IDC_BTN_RESET || cid == IDC_BTN_OPEN_LOGS) {
                    topic = 7;
                }

                if (topic != s_lastHoverTopic) {
                    s_lastHoverTopic = topic;
                    s_hoverSinceMs = GetTickCount64();
                    if (topic < 0 && g_guideBubble.IsVisible()) g_guideBubble.Hide();
                } else if (topic >= 0 && (GetTickCount64() - s_hoverSinceMs >= 320)) {
                    static const UiStr kTitles[8] = {
                        UiStr::GuideSetAppearTitle, UiStr::GuideSetFontTitle, UiStr::GuideSetDockLangTitle,
                        UiStr::GuideSetMouseTitle,  UiStr::GuideSetFilterTitle, UiStr::GuideSetPropsTitle,
                        UiStr::GuideSetIconsTitle,  UiStr::GuideSetMaintTitle
                    };
                    static const UiStr kBodies[8] = {
                        UiStr::GuideSetAppearBody, UiStr::GuideSetFontBody, UiStr::GuideSetDockLangBody,
                        UiStr::GuideSetMouseBody,  UiStr::GuideSetFilterBody, UiStr::GuideSetPropsBody,
                        UiStr::GuideSetIconsBody,  UiStr::GuideSetMaintBody
                    };
                    bool dark = (themeMode == 0) ? g_app.cachedSysDark.load() : (themeMode == 2);
                    g_guideBubble.Show(L"set_" + std::to_wstring(topic),
                                       TrCur(kTitles[topic]), TrCur(kBodies[topic]),
                                       pt, false, dark, GetDpiScale(hwnd), g_app.hInstance);
                }
                return 0;
            }
            break;
        }

        case WM_CLOSE: {
            if (!g_app.settingsSaved) {
                ApplySettingsLive(g_app.settingsBeforeEdit, false);
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            KillTimer(hwnd, kTimerSettingsGuideId);
            g_guideBubble.Hide();
            HWND hTab = GetDlgItem(hwnd, IDC_TAB_SETTINGS);
            if (hTab) RemoveWindowSubclass(hTab, TabDarkSubclassProc, 1);
            g_app.dragPropIndex = -1;
            g_app.hwndSettings      = nullptr;
            g_app.lastBarAnchorHwnd = nullptr;
            if (g_app.settingsBgBrush) { DeleteObject(g_app.settingsBgBrush); g_app.settingsBgBrush = nullptr; }
            if (g_app.settingsEdBrush) { DeleteObject(g_app.settingsEdBrush); g_app.settingsEdBrush = nullptr; }
            if (g_app.settingsUiFont)  { DeleteObject(g_app.settingsUiFont);  g_app.settingsUiFont  = nullptr; }
            CheckActiveExplorerAndTabOnUiThread();
            if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                SetTimer(g_app.hwndBar, kTimerPostSettingsSyncId, 90, nullptr);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void OpenSettingsWindow() {
    if (g_app.hwndSettings && IsWindow(g_app.hwndSettings)) {
        if (IsIconic(g_app.hwndSettings)) ShowWindow(g_app.hwndSettings, SW_RESTORE);
        else if (!IsWindowVisible(g_app.hwndSettings)) ShowWindow(g_app.hwndSettings, SW_SHOW);
        SetForegroundWindow(g_app.hwndSettings);
        g_app.lastBarAnchorHwnd = nullptr;
        ApplyBarOpacity();
        CheckActiveExplorerAndTabOnUiThread();
        SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
        if (g_app.hwndBar) SetTimer(g_app.hwndBar, kTimerPostSettingsSyncId, 120, nullptr);
        return;
    }

    static bool clsRegistered = false;
    if (!clsRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = g_app.hInstance;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.hIcon   = LoadIconW(g_app.hInstance, MAKEINTRESOURCEW(1));
        wc.hIconSm = LoadIconW(g_app.hInstance, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"FolderSizeBarSettingsClassV24";
        RegisterClassExW(&wc);
        clsRegistered = true;
    }

    int baseW = 660, baseH = 540;
    {
        std::shared_lock lock(g_app.settingsMutex);
        baseW = std::max(600, g_app.settings.settingsWinW);
        baseH = std::max(520, g_app.settings.settingsWinH);
    }
    HWND refWin = g_app.targetExplorer.load();
    if (!refWin || !IsWindow(refWin)) refWin = FindAnyVisibleExplorerWindow(false);
    float sc = refWin ? GetDpiScale(refWin) : 1.0f;
    int winW = ScalePx(baseW, sc);
    int winH = ScalePx(baseH, sc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    g_app.hwndSettings = CreateWindowExW(
        WS_EX_APPWINDOW,
        L"FolderSizeBarSettingsClassV24",
        TrCur(UiStr::SettingsTitle),
        WS_OVERLAPPEDWINDOW,
        std::max(20, (sw - winW) / 2), std::max(20, (sh - winH) / 2), winW, winH,
        nullptr, nullptr, g_app.hInstance, nullptr
    );
    ApplyAppWindowIcons();
    ShowWindow(g_app.hwndSettings, SW_SHOW);
    SetForegroundWindow(g_app.hwndSettings);
    UpdateWindow(g_app.hwndSettings);
    g_app.lastBarAnchorHwnd = nullptr;
    ApplyBarOpacity();
    CheckActiveExplorerAndTabOnUiThread();
    SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
    if (g_app.hwndBar) SetTimer(g_app.hwndBar, kTimerPostSettingsSyncId, 120, nullptr);
}

// ----------------------------------------------------------------------------
// 主窗口过程
// ----------------------------------------------------------------------------
LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static const UINT s_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (s_msgTaskbarCreated != 0 && msg == s_msgTaskbarCreated) {
        Shell_NotifyIconW(NIM_ADD, &g_app.nid);
        RefreshTrayIconForState(ComputeCurrentVisualState(g_app.settings, g_app.uiData), true);
        DWORD hookFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        if (!g_app.hookLocation)   g_app.hookLocation   = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, WinEventProc, 0, 0, hookFlags);
        if (!g_app.hookForeground) g_app.hookForeground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, WinEventProc, 0, 0, hookFlags);
        if (!g_app.hookTabSelect)  g_app.hookTabSelect  = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_NAMECHANGE, nullptr, WinEventProc, 0, 0, hookFlags);
        g_app.lastBarAnchorHwnd = nullptr;
        CheckActiveExplorerAndTabOnUiThread();
        PushDiagCode(L"TRAY_RESTORED", 1, L"TaskbarCreated received; tray icon & hooks restored");
        return 0;
    }
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_MEASUREITEM: {
            auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (mis && mis->CtlType == ODT_MENU && mis->itemData > 0) {
                size_t idx = static_cast<size_t>(mis->itemData - 1);
                if (idx < g_app.activeQuickMenu.size()) {
                    const auto& it = g_app.activeQuickMenu[idx];
                    int qPct = 100;
                    { std::shared_lock lock(g_app.settingsMutex); qPct = std::clamp(g_app.settings.quickMenuScale, 70, 200); }
                    float sc = GetDpiScale(hwnd) * (static_cast<float>(qPct) / 100.0f);
                    if (it.isSep) {
                        mis->itemWidth  = static_cast<UINT>(std::lround(140.0f * sc));
                        mis->itemHeight = static_cast<UINT>(std::max(6L, std::lround(9.0f * sc)));
                    } else {
                        HDC hdc = GetDC(hwnd);
                        HFONT hFont = CreateFontW(-static_cast<int>(std::lround(13.0f * sc)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                                  DEFAULT_PITCH, L"Microsoft YaHei UI");
                        HFONT oldF = hdc ? static_cast<HFONT>(SelectObject(hdc, hFont)) : nullptr;
                        SIZE sz{ 120, 20 };
                        if (hdc) GetTextExtentPoint32W(hdc, it.text.c_str(), static_cast<int>(it.text.size()), &sz);
                        if (hdc && oldF) SelectObject(hdc, oldF);
                        if (hFont) DeleteObject(hFont);
                        if (hdc) ReleaseDC(hwnd, hdc);
                        mis->itemWidth  = static_cast<UINT>(std::max<LONG>(static_cast<LONG>(std::lround(140.0f * sc)), sz.cx + static_cast<LONG>(std::lround(36.0f * sc))));
                        mis->itemHeight = static_cast<UINT>(std::max<LONG>(20, std::lround(28.0f * sc)));
                    }
                    return TRUE;
                }
            }
            break;
        }

        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (dis && dis->CtlType == ODT_MENU && dis->itemData > 0) {
                size_t idx = static_cast<size_t>(dis->itemData - 1);
                if (idx < g_app.activeQuickMenu.size()) {
                    const auto& it = g_app.activeQuickMenu[idx];
                    int qPct = 100, bgMode = 0;
                    {
                        std::shared_lock lock(g_app.settingsMutex);
                        qPct   = std::clamp(g_app.settings.quickMenuScale, 70, 200);
                        bgMode = g_app.settings.barBgMode;
                    }
                    bool dark = (bgMode == 0) ? g_app.cachedSysDark.load() : (bgMode == 2);
                    float sc = GetDpiScale(hwnd) * (static_cast<float>(qPct) / 100.0f);
                    bool selected = (dis->itemState & ODS_SELECTED) != 0;

                    COLORREF bgCol  = dark ? RGB(40, 42, 49) : RGB(250, 251, 253);
                    COLORREF selCol = dark ? RGB(60, 118, 210) : RGB(224, 238, 255);
                    COLORREF txtCol = dark ? RGB(240, 242, 248) : RGB(26, 30, 38);
                    COLORREF sepCol = dark ? RGB(72, 76, 86) : RGB(218, 222, 230);

                    HBRUSH hBg = CreateSolidBrush(bgCol);
                    FillRect(dis->hDC, &dis->rcItem, hBg);
                    DeleteObject(hBg);

                    if (it.isSep) {
                        int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                        HPEN hPen = CreatePen(PS_SOLID, 1, sepCol);
                        HPEN oldP = static_cast<HPEN>(SelectObject(dis->hDC, hPen));
                        MoveToEx(dis->hDC, dis->rcItem.left + static_cast<int>(8 * sc), cy, nullptr);
                        LineTo(dis->hDC, dis->rcItem.right - static_cast<int>(8 * sc), cy);
                        SelectObject(dis->hDC, oldP);
                        DeleteObject(hPen);
                    } else {
                        if (selected) {
                            RECT hi = dis->rcItem;
                            InflateRect(&hi, -static_cast<int>(3 * sc), -static_cast<int>(1 * sc));
                            HBRUSH hSel = CreateSolidBrush(selCol);
                            HPEN hNoPen = CreatePen(PS_NULL, 0, selCol);
                            HGDIOBJ oldB = SelectObject(dis->hDC, hSel);
                            HGDIOBJ oldP = SelectObject(dis->hDC, hNoPen);
                            int rad = std::max(4, static_cast<int>(6 * sc));
                            RoundRect(dis->hDC, hi.left, hi.top, hi.right, hi.bottom, rad, rad);
                            SelectObject(dis->hDC, oldB);
                            SelectObject(dis->hDC, oldP);
                            DeleteObject(hSel);
                            DeleteObject(hNoPen);
                        }
                        HFONT hFont = CreateFontW(-static_cast<int>(std::lround(13.0f * sc)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                                  DEFAULT_PITCH, L"Microsoft YaHei UI");
                        HFONT oldF = static_cast<HFONT>(SelectObject(dis->hDC, hFont));
                        SetBkMode(dis->hDC, TRANSPARENT);
                        SetTextColor(dis->hDC, txtCol);
                        RECT tr = dis->rcItem;
                        tr.left += static_cast<int>(14 * sc);
                        tr.right -= static_cast<int>(10 * sc);
                        DrawTextW(dis->hDC, it.text.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                        SelectObject(dis->hDC, oldF);
                        DeleteObject(hFont);
                    }
                    return TRUE;
                }
            }
            break;
        }

        case WM_DWMCOMPOSITIONCHANGED:
        case WM_DISPLAYCHANGE:
            g_app.lastBarAnchorHwnd = nullptr;
            ApplyBarOpacity();
            CheckActiveExplorerAndTabOnUiThread();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMSUSPEND) {
                g_app.systemSuspended.store(true);
                g_app.barBackBuffer.Release();
                PushDiagCode(L"PWR_SUSPEND", 0, L"System entering sleep/standby");
            } else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                g_app.systemSuspended.store(false);
                g_app.lastUiHeartbeatMs.store(GetTickCount64());
                PushDiagCode(L"PWR_RESUME", static_cast<int>(wParam), L"System resumed; heartbeat & bar refreshed");
                CheckActiveExplorerAndTabOnUiThread();
            }
            return TRUE;

        case WM_DEVICECHANGE: {
            if (wParam == DBT_DEVICEQUERYREMOVE || wParam == DBT_DEVICEREMOVEPENDING ||
                wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVICEARRIVAL) {
                auto* hdr = reinterpret_cast<DEV_BROADCAST_HDR*>(lParam);
                bool touchedDrive = false;
                if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_HANDLE) {
                    auto* pHandle = reinterpret_cast<DEV_BROADCAST_HANDLE*>(hdr);
                    g_app.volumes.ReleaseDriveByHandle(pHandle->dbch_handle);
                    touchedDrive = true;
                } else if (hdr && hdr->dbch_devicetype == DBT_DEVTYP_VOLUME) {
                    auto* pVol = reinterpret_cast<DEV_BROADCAST_VOLUME*>(hdr);
                    DWORD mask = pVol->dbcv_unitmask;
                    for (int i = 0; i < 26; ++i) {
                        if (mask & (1U << i)) {
                            g_app.volumes.ReleaseDrive(static_cast<wchar_t>(L'A' + i));
                            touchedDrive = true;
                        }
                    }
                }
                if (wParam == DBT_DEVICEQUERYREMOVE) {
                    // 安全弹出前保底中止一切外接卷扫描并释放句柄，允许系统立即弹出
                    g_app.volumes.ReleaseAllExternalDrives();
                    PushDiagEvent(L"响应安全弹出，已释放外接卷句柄");
                }
                if (touchedDrive || wParam == DBT_DEVICEQUERYREMOVE) {
                    if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return TRUE;
            }
            break;
        }

        case WM_SETTINGCHANGE:
            g_app.cachedSysDark.store(QuerySystemDarkModeRegistry());
            InvalidateRect(hwnd, nullptr, FALSE);
            if (g_app.hwndSettings && IsWindow(g_app.hwndSettings)) {
                int tm = 0;
                { std::shared_lock lock(g_app.settingsMutex); tm = g_app.settings.settingsTheme; }
                ApplySettingsWindowTheme(g_app.hwndSettings, tm);
            }
            return 0;

        case WM_DPICHANGED:
            SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
            return 0;

        case WM_SIZE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_TIMER:
            if (wParam == kTimerTabWatchId) {
                CheckActiveExplorerAndTabOnUiThread();
            } else if (wParam == kTimerHeartbeatId) {
                g_app.lastUiHeartbeatMs.store(GetTickCount64());
                if (g_app.barEnabled.load()) {
                    HWND fgNow = GetForegroundWindow();
                    HWND fgExp = ResolveExplorerRootWindow(fgNow);
                    bool shouldShow = (fgExp != nullptr) ||
                        (g_app.hwndSettings && IsWindowVisible(g_app.hwndSettings) && !IsIconic(g_app.hwndSettings) && IsOwnAppWindowOrOwnedDialog(fgNow));
                    bool alphaLow = false;
                    BYTE curAlpha = 255;
                    DWORD lFlags = 0;
                    if (GetLayeredWindowAttributes(hwnd, nullptr, &curAlpha, &lFlags) && (lFlags & LWA_ALPHA) && curAlpha < 20) {
                        alphaLow = true;
                    }
                    bool geoOff = false;
                    if (fgExp && IsWindowVisible(hwnd)) {
                        RECT bRc{}, eRc{};
                        if (GetWindowRect(hwnd, &bRc) && GetWindowRect(fgExp, &eRc)) {
                            if (bRc.right <= eRc.left || bRc.left >= eRc.right || std::abs(bRc.bottom - eRc.bottom) > 64) {
                                geoOff = true;
                            }
                        }
                    }
                    if (shouldShow && (!g_app.barVisible || !IsWindowVisible(hwnd) || alphaLow || geoOff || (fgExp && (!IsBarAboveAnchor(fgExp) || g_app.targetExplorer.load() != fgExp)))) {
                        PushDiagCode(L"BAR_SELF_HEAL", 1, L"Heartbeat restored missing, occluded, or drifted bar");
                        ApplyBarOpacity();
                        CheckActiveExplorerAndTabOnUiThread();
                        SyncBarPositionImmediate(fgExp ? fgExp : g_app.targetExplorer.load(), true);
                    }
                }
                SyncVisualStateAndTrayIcon();
            } else if (wParam == kTimerPostSettingsSyncId) {
                KillTimer(hwnd, kTimerPostSettingsSyncId);
                g_app.lastBarAnchorHwnd = nullptr;
                CheckActiveExplorerAndTabOnUiThread();
                SyncVisualStateAndTrayIcon();
            } else if (wParam == kTimerHideGraceId) {
                KillTimer(hwnd, kTimerHideGraceId);
                CheckActiveExplorerAndTabOnUiThread();
            } else if (wParam == kTimerGuideBarId) {
                KillTimer(hwnd, kTimerGuideBarId);
                bool guideOn = false;
                int bgMode = 0;
                bool useProp = false;
                {
                    std::shared_lock lock(g_app.settingsMutex);
                    guideOn = g_app.settings.showGuideBubbles;
                    bgMode  = g_app.settings.barBgMode;
                    useProp = g_app.uiData.selectedItem.valid &&
                              ((!g_app.uiData.selectedItem.isDirectory && g_app.settings.showSelectedFileInfo) ||
                               ( g_app.uiData.selectedItem.isDirectory && g_app.settings.showSelectedFolderInfo));
                }
                if (guideOn && g_app.barVisible) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    RECT br{};
                    GetWindowRect(hwnd, &br);
                    if (PtInRect(&br, pt)) {
                        bool dark = (bgMode == 0) ? g_app.cachedSysDark.load() : (bgMode == 2);
                        if (useProp) {
                            g_guideBubble.Show(L"bar_prop", TrCur(UiStr::GuideBarPropTitle), TrCur(UiStr::GuideBarPropBody), pt, true, dark, GetDpiScale(hwnd), g_app.hInstance);
                        } else if (g_app.hoveredIdx == -1) {
                            g_guideBubble.Show(L"bar_left", TrCur(UiStr::GuideBarLeftTitle), TrCur(UiStr::GuideBarLeftBody), pt, true, dark, GetDpiScale(hwnd), g_app.hInstance);
                        } else if (g_app.hoveredIdx >= 0) {
                            g_guideBubble.Show(L"bar_seg",  TrCur(UiStr::GuideBarSegTitle),  TrCur(UiStr::GuideBarSegBody),  pt, true, dark, GetDpiScale(hwnd), g_app.hInstance);
                        }
                    }
                }
            }
            return 0;

        case WM_APP_DATA_READY: {
            {
                std::lock_guard lock(g_app.dataMutex);
                g_app.uiData = g_app.sharedData;
            }
            g_app.hoveredIdx = -2;
            if (g_app.barEnabled.load() && (!g_app.barVisible || !IsWindowVisible(hwnd))) {
                HWND exp = g_app.targetExplorer.load();
                if (exp && IsWindow(exp) && !IsIconic(exp)) {
                    SyncBarPositionImmediate(exp, true);
                }
            }
            SyncVisualStateAndTrayIcon();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_STATE_SYNC: {
            if (lParam != 0) {
                g_app.lastDiagWin32Err.store(static_cast<DWORD>(lParam));
                PushDiagCode(L"VOL_SCAN_FAIL", static_cast<int>(lParam), L"Background volume scan failed");
            } else if (wParam == 1) {
                PushDiagCode(L"VOL_SCAN_DONE", 0, L"Background volume scan completed");
            }
            if (wParam == 1 && g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
            SyncVisualStateAndTrayIcon(true);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_PAINT:
            PaintBar(hwnd);
            return 0;

        case WM_MOUSEMOVE: {
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            int newHover = -2;
            std::wstring tip;

            if (g_app.leftLabelRect.Contains(x, y)) {
                newHover = -1;
                tip = g_app.leftFullTooltip;
            } else {
                for (size_t i = 0; i < g_app.segments.size(); ++i) {
                    if (g_app.segments[i].rect.Contains(x, y)) {
                        newHover = static_cast<int>(i);
                        const auto& seg = g_app.segments[i];
                        std::wostringstream oss;
                        oss << (seg.isOthers ? L"" : (seg.isDirectory ? TrCur(UiStr::PrefixFolder) : TrCur(UiStr::PrefixFile)))
                            << seg.name << TrCur(UiStr::TipSizeLabel) << FormatBytes(seg.size)
                            << L" (" << std::fixed << std::setprecision(1) << (seg.ratio * 100.0f) << L"%)";
                        if (!seg.isOthers) {
                            oss << (seg.isDirectory ? TrCur(UiStr::TipDirHint) : TrCur(UiStr::TipFileHint));
                        }
                        tip = oss.str();
                        break;
                    }
                }
            }

            if (newHover != g_app.hoveredIdx) {
                g_app.hoveredIdx = newHover;
                UpdateNativeTooltip(tip);
                g_guideBubble.Hide();
                if (newHover >= -1) SetTimer(hwnd, kTimerGuideBarId, 380, nullptr);
                else KillTimer(hwnd, kTimerGuideBarId);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            KillTimer(hwnd, kTimerGuideBarId);
            g_guideBubble.Hide();
            if (g_app.hoveredIdx != -2) {
                g_app.hoveredIdx = -2;
                UpdateNativeTooltip(L"");
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            KillTimer(hwnd, kTimerGuideBarId);
            g_guideBubble.Hide();
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            POINT pt{};
            GetCursorPos(&pt);
            if (g_app.leftLabelRect.Contains(x, y)) {
                if ((g_app.uiData.queryState == 2 || g_app.uiData.queryState == 3 || g_app.uiData.queryState == 4) && !g_app.uiData.currentPath.empty()) {
                    const std::wstring& p = g_app.uiData.currentPath;
                    bool triggeredNtfs = false;
                    if (p.size() >= 2 && p[1] == L':' && std::iswalpha(p[0])) {
                        wchar_t drv = static_cast<wchar_t>(std::towupper(p[0]));
                        std::wstring root = std::wstring(1, drv) + L":\\";
                        UINT dt = GetDriveTypeW(root.c_str());
                        wchar_t fsName[32] = {};
                        if ((dt == DRIVE_FIXED || dt == DRIVE_REMOVABLE) &&
                            GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fsName, 32) &&
                            _wcsicmp(fsName, L"NTFS") == 0) {
                            PushDiagCode(L"EXT_MANUAL_SCAN", drv, L"Manual click triggered external NTFS scan");
                            g_app.volumes.RefreshDrive(drv);
                            triggeredNtfs = true;
                        }
                    }
                    if (!triggeredNtfs) {
                        InvalidateNetScanCacheForPath(p);
                        PushDiagCode(L"NET_MANUAL_SCAN", 0, L"Manual click triggered network/non-NTFS scan");
                        RunNonNtfsOnDemandScan(p);
                    }
                    if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
                } else if (g_app.uiData.queryState == 0 && !g_app.uiData.currentPath.empty()) {
                    ShowSubdirVisualPopup(g_app.uiData.currentPath, pt, 0);
                }
                return 0;
            }
            for (const auto& seg : g_app.segments) {
                if (seg.rect.Contains(x, y) && !seg.isOthers) {
                    HandleSegmentLeftClick(hwnd, seg, pt);
                    break;
                }
            }
            return 0;
        }

        case WM_MBUTTONDOWN:
            g_app.keepBarAliveUntilMs = GetTickCount64() + 600;
            return 0;

        case WM_MBUTTONUP: {
            g_app.keepBarAliveUntilMs = GetTickCount64() + 600;
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            POINT pt{};
            GetCursorPos(&pt);
            for (const auto& seg : g_app.segments) {
                if (seg.rect.Contains(x, y) && !seg.isOthers) {
                    HandleSegmentMiddleClick(hwnd, seg, pt);
                    break;
                }
            }
            return 0;
        }

        case WM_APP_DEFERRED_MCLICK: {
            g_app.keepBarAliveUntilMs = GetTickCount64() + 600;
            POINT screenPt{ static_cast<LONG>(wParam), static_cast<LONG>(lParam) };
            POINT cliPt = screenPt;
            ScreenToClient(hwnd, &cliPt);
            float x = static_cast<float>(cliPt.x);
            float y = static_cast<float>(cliPt.y);
            for (const auto& seg : g_app.segments) {
                if (seg.rect.Contains(x, y) && !seg.isOthers) {
                    HandleSegmentMiddleClick(hwnd, seg, screenPt);
                    break;
                }
            }
            return 0;
        }

        case WM_HOTKEY:
            if (wParam == kHotkeyToggleBarId) {
                g_app.barEnabled.store(!g_app.barEnabled.load());
                CheckActiveExplorerAndTabOnUiThread();
            }
            return 0;

        case WM_RBUTTONDOWN:
            g_app.keepBarAliveUntilMs = GetTickCount64() + 1200;
            return 0;

        case WM_RBUTTONUP: {
            g_app.keepBarAliveUntilMs = GetTickCount64() + 1200;
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            POINT pt{};
            GetCursorPos(&pt);
            if (g_app.leftLabelRect.Contains(x, y) && !g_app.uiData.currentPath.empty()) {
                g_app.activeQuickMenu.clear();
                HMENU menu = CreatePopupMenu();
                AddOwnerDrawQuickMenuItem(menu, kMenuRefreshDrive,     TrCur(UiStr::MenuRefreshDrive));
                AddOwnerDrawQuickMenuItem(menu, kMenuIgnoreCurrentDir, TrCur(UiStr::MenuIgnoreCurDir));
                AddOwnerDrawQuickMenuItem(menu, 0, L"", true);
                AddOwnerDrawQuickMenuItem(menu, kMenuSettings,         TrCur(UiStr::MenuSettings));
                UINT lcmd = 0;
                bool midCaptured = false;
                POINT midPt{};
                {
                    ScopedUiModalGuard modalGuard;
                    ScopedMenuMiddleClickHook mHook(hwnd);
                    SetForegroundWindow(hwnd);
                    lcmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
                    midCaptured = ScopedMenuMiddleClickHook::s_captured;
                    midPt = ScopedMenuMiddleClickHook::s_pt;
                }
                g_app.keepBarAliveUntilMs = GetTickCount64() + 1200;
                PostMessageW(hwnd, WM_NULL, 0, 0);
                DestroyMenu(menu);
                g_app.activeQuickMenu.clear();
                if (lcmd != 0) {
                    PostMessageW(hwnd, WM_COMMAND, static_cast<WPARAM>(lcmd), 0);
                } else if (midCaptured || (GetAsyncKeyState(VK_MBUTTON) & 0x8000)) {
                    if (!midCaptured) GetCursorPos(&midPt);
                    PushDiagCode(L"MENU_MCLICK_FWD", 2, L"Forwarded middle-click while left-label menu open");
                    PostMessageW(hwnd, WM_APP_DEFERRED_MCLICK, static_cast<WPARAM>(midPt.x), static_cast<LPARAM>(midPt.y));
                }
                return 0;
            }
            for (const auto& seg : g_app.segments) {
                if (seg.rect.Contains(x, y) && !seg.isOthers) {
                    HandleSegmentRightClick(hwnd, seg, pt);
                    return 0;
                }
            }
            return 0;
        }

        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                POINT pt{};
                GetCursorPos(&pt);
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING | (g_app.barEnabled.load() ? MF_CHECKED : 0),
                            kMenuToggleBar, TrCur(UiStr::MenuToggleBar));
                AppendMenuW(menu, MF_STRING, kMenuRefreshDrive, TrCur(UiStr::MenuRefreshDrive));
                AppendMenuW(menu, MF_STRING, kMenuIgnoreCurrentDir, TrCur(UiStr::MenuIgnoreCurDir));
                AppendMenuW(menu, MF_STRING, kMenuSettings, TrCur(UiStr::MenuSettings));
                AppendMenuW(menu, MF_STRING, kMenuExportDiag, TrCur(UiStr::MenuExportDiag));
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, kMenuExit, TrCur(UiStr::MenuExit));
                {
                    ScopedUiModalGuard modalGuard;
                    SetForegroundWindow(hwnd);
                    TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
                }
                PostMessageW(hwnd, WM_NULL, 0, 0);
                DestroyMenu(menu);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                OpenSettingsWindow();
            }
            return 0;

        case WM_COMMAND:
            if (LOWORD(wParam) == kMenuToggleBar) {
                g_app.barEnabled.store(!g_app.barEnabled.load());
                CheckActiveExplorerAndTabOnUiThread();
            } else if (LOWORD(wParam) == kMenuRefreshDrive) {
                const std::wstring curP = g_app.uiData.currentPath;
                if (!curP.empty()) {
                    bool didNtfs = false;
                    if (curP.size() >= 2 && curP[1] == L':' && std::iswalpha(curP[0])) {
                        wchar_t drv = static_cast<wchar_t>(std::towupper(curP[0]));
                        std::wstring root = std::wstring(1, drv) + L":\\";
                        UINT dt = GetDriveTypeW(root.c_str());
                        wchar_t fsName[32] = {};
                        if ((dt == DRIVE_FIXED || dt == DRIVE_REMOVABLE) &&
                            GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fsName, 32) &&
                            _wcsicmp(fsName, L"NTFS") == 0) {
                            PushDiagCode(L"VOL_REFRESH_REQ", static_cast<int>(drv), std::wstring(1, drv) + L":\\ async refresh requested");
                            g_app.volumes.RefreshDrive(drv);
                            didNtfs = true;
                        }
                    }
                    if (!didNtfs) {
                        InvalidateNetScanCacheForPath(curP);
                        PushDiagCode(L"NET_REFRESH_REQ", 0, L"Manual menu refresh triggered network/non-NTFS scan");
                        RunNonNtfsOnDemandScan(curP);
                    }
                    SyncVisualStateAndTrayIcon(true);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else if (LOWORD(wParam) == kMenuIgnoreCurrentDir) {
                std::wstring curDir = g_app.uiData.currentPath;
                if (!curDir.empty()) {
                    UserSettings s{};
                    {
                        std::unique_lock lock(g_app.settingsMutex);
                        if (!g_app.settings.ignoredPaths.empty() && g_app.settings.ignoredPaths.back() != L';') {
                            g_app.settings.ignoredPaths += L";";
                        }
                        g_app.settings.ignoredPaths += curDir;
                        s = g_app.settings;
                    }
                    SaveUserSettings(s);
                    SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
                }
            } else if (LOWORD(wParam) == kMenuSettings) {
                OpenSettingsWindow();
            } else if (LOWORD(wParam) == kMenuExportDiag) {
                WriteDiagnosticReport(L"ManualDiag");
                LaunchShellOpenAsync(GetLogsDir());
            } else if (LOWORD(wParam) == kMenuExit) {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            SetTabWatchTimerState(false);
            UnregisterHotKey(hwnd, kHotkeyToggleBarId);
            KillTimer(hwnd, kTimerHeartbeatId);
            if (g_app.hookLocation)   UnhookWinEvent(g_app.hookLocation);
            if (g_app.hookForeground) UnhookWinEvent(g_app.hookForeground);
            if (g_app.hookTabSelect)  UnhookWinEvent(g_app.hookTabSelect);
            g_guideBubble.Destroy();
            if (g_app.subdirPopup.hwnd && IsWindow(g_app.subdirPopup.hwnd)) DestroyWindow(g_app.subdirPopup.hwnd);
            Shell_NotifyIconW(NIM_DELETE, &g_app.nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    // 1. 进程外崩溃守护模式
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 3 && _wcsicmp(argv[1], L"--crash-monitor") == 0) {
            DWORD parentPid = static_cast<DWORD>(_wtoi(argv[2]));
            LocalFree(argv);
            return RunCrashMonitorGuardian(parentPid);
        }
        LocalFree(argv);
    }

    EnablePerMonitorDpiV2();
    g_app.startTickMs = GetTickCount64();
    g_app.uiThreadId.store(GetCurrentThreadId(), std::memory_order_relaxed);

    // 2. 预留 32KB 异常保护栈 + 注册双层崩溃捕获
    ULONG stackGuarantee = 32768;
    SetThreadStackGuarantee(&stackGuarantee);
    AddVectoredExceptionHandler(1, VectoredCrashHandler);
    SetUnhandledExceptionFilter(CrashExceptionHandler);
    std::set_terminate(AppTerminateHandler);
    _set_invalid_parameter_handler(AppInvalidParamHandler);
    _set_purecall_handler(AppPureCallHandler);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeBar_ConsumerApp_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    SpawnCrashMonitorGuardian();

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);

    g_app.hInstance = hInstance;
    g_app.cachedSysDark.store(QuerySystemDarkModeRegistry());
    g_app.settings = LoadUserSettings();
    g_uiLang.store(std::clamp(g_app.settings.uiLanguage, 0, kUiLangCount - 1), std::memory_order_relaxed);
    PushDiagEvent(L"FolderSizeBar v2.0 启动");

    Gdiplus::GdiplusStartupInput gdipInput{};
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    g_app.iconManager.Reload(g_app.settings);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BarWndProc;
    wc.hInstance = hInstance;
    wc.hIcon   = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"FolderSizeBarOverlayClass";
    RegisterClassExW(&wc);

    g_app.hwndBar = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        wc.lpszClassName, L"FolderSizeBar",
        WS_POPUP,
        0, 0, 400, g_app.settings.barHeight,
        nullptr, nullptr, hInstance, nullptr
    );
    DWORD barCorner = kDwmWcpRoundSmall;
    DwmSetWindowAttribute(g_app.hwndBar, kDwmWindowCornerPreference, &barCorner, sizeof(barCorner));
    BOOL disableBarTrans = TRUE;
    DwmSetWindowAttribute(g_app.hwndBar, DWMWA_TRANSITIONS_FORCEDISABLED, &disableBarTrans, sizeof(disableBarTrans));
    ApplyAppWindowIcons();
    ApplyBarOpacity();

    g_app.hwndTooltip = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        g_app.hwndBar, nullptr, hInstance, nullptr
    );
    if (g_app.hwndTooltip) {
        SendMessageW(g_app.hwndTooltip, TTM_SETMAXTIPWIDTH, 0, 520);
        TOOLINFOW ti{};
        ti.cbSize   = sizeof(ti);
        ti.uFlags   = TTF_SUBCLASS | TTF_IDISHWND;
        ti.hwnd     = g_app.hwndBar;
        ti.uId      = reinterpret_cast<UINT_PTR>(g_app.hwndBar);
        ti.lpszText = const_cast<LPWSTR>(L"");
        SendMessageW(g_app.hwndTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    g_app.nid.cbSize = sizeof(g_app.nid);
    g_app.nid.hWnd = g_app.hwndBar;
    g_app.nid.uID = kTrayIconId;
    g_app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_app.nid.uCallbackMessage = WM_TRAYICON;
    g_app.nid.hIcon = g_app.iconManager.GetTrayIcon(AppVisualState::Idle);
    wcscpy_s(g_app.nid.szTip, TrCur(UiStr::TrayInitTip));
    Shell_NotifyIconW(NIM_ADD, &g_app.nid);

    g_app.wakeBgEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_app.running.store(true);
    g_app.lastUiHeartbeatMs.store(GetTickCount64());

    if (g_app.settings.autoStart) {
        std::thread([]() { ApplyAutoStartTask(true); }).detach();
    }
    g_app.volumes.SetNotifyTargetHwnd(g_app.hwndBar);
    g_app.volumes.StartAll();
    g_app.dataThread     = std::thread(BackgroundDataLoop);
    g_app.watchdogThread = std::thread(WatchdogLoop);

    DWORD hookFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_app.hookLocation   = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, WinEventProc, 0, 0, hookFlags);
    g_app.hookForeground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, WinEventProc, 0, 0, hookFlags);
    g_app.hookTabSelect  = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_NAMECHANGE, nullptr, WinEventProc, 0, 0, hookFlags);

    RegisterHotKey(g_app.hwndBar, kHotkeyToggleBarId, MOD_ALT | MOD_SHIFT, 'S');
    SetTimer(g_app.hwndBar, kTimerHeartbeatId, 500, nullptr);
    CheckActiveExplorerAndTabOnUiThread();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        g_app.lastUiHeartbeatMs.store(GetTickCount64(), std::memory_order_relaxed);
        g_app.uiLastMsg.store(msg.message, std::memory_order_relaxed);
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.running.store(false);
    if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
    if (g_app.dataThread.joinable())     g_app.dataThread.join();
    if (g_app.watchdogThread.joinable()) g_app.watchdogThread.join();
    g_app.volumes.StopAll();

    // 必须在 GdiplusShutdown 前释放所有 GDI+ 对象与位图缓冲
    g_app.fontCache.Clear();
    g_app.iconManager.Clear();
    g_app.barBackBuffer.Release();

    if (g_app.wakeBgEvent) CloseHandle(g_app.wakeBgEvent);
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();

    if (g_app.cleanExitEvent) {
        SetEvent(g_app.cleanExitEvent);
        CloseHandle(g_app.cleanExitEvent);
    }
    if (g_app.sharedCrumb) UnmapViewOfFile(g_app.sharedCrumb);
    if (g_app.sharedMemHandle) CloseHandle(g_app.sharedMemHandle);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}