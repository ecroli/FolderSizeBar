// ============================================================================
// FolderSizeBar 独立桌面版 v1.5
// ============================================================================
// v1.5 调整与优化:
//   1. 空间条外观独立自定义：绘制样式（扁平/立体渐变/胶囊/极简线框）、背景模式
//      （自动深浅色/浅色/深色/自定义背景与文字色）、配色主题、高度、透明度、圆角、色块间距
//   2. 中英文字体独立自定义：分别指定中文（CJK）与英文/数字（ASCII）字体及字号，
//      混合排版实时精准测量与省略
//   3. 简化底部吸附方式：精简为「窗口底部内嵌重叠」或「窗口底部外侧贴靠」（自动防出界）
//   4. 属性显示顺序拖拽排序：设置窗口内置支持复选框 + 鼠标上下拖拽排序的原生列表，
//      即时调整文件/文件夹属性显示顺序与开关
//   5. 自定义托盘图标与设置界面程序图标：独立配置程序窗口图标及各运行状态托盘图标
//   6. 保留 3 秒极速崩溃/卡顿详细诊断报告、多标签追踪与无闪烁缩放重绘
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <exdisp.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <deque>
#include <exception>
#include <fstream>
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

// 自动链接所需系统库 (无需修改 GitHub Actions yml)
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")

namespace {

constexpr UINT     WM_TRAYICON       = WM_APP + 1;
constexpr UINT     WM_APP_DATA_READY = WM_APP + 2;
constexpr UINT_PTR kTimerTabWatchId  = 1002;
constexpr UINT_PTR kTimerHeartbeatId = 1003;
constexpr UINT     kTrayIconId       = 1;

// 托盘菜单命令 ID
constexpr UINT kMenuToggleBar        = 2001;
constexpr UINT kMenuSettings         = 2002;
constexpr UINT kMenuExportDiag       = 2003;
constexpr UINT kMenuExit             = 2004;

// 设置窗口控件 ID
constexpr int IDC_EDIT_IDLE_TITLE    = 3001;
constexpr int IDC_COMBO_THEME        = 3002;
constexpr int IDC_COMBO_BAR_STYLE    = 3003;
constexpr int IDC_COMBO_BG_MODE      = 3004;
constexpr int IDC_BTN_PICK_BG_COLOR  = 3005;
constexpr int IDC_BTN_PICK_TXT_COLOR = 3006;
constexpr int IDC_EDIT_HEIGHT        = 3007;
constexpr int IDC_EDIT_OPACITY       = 3008;
constexpr int IDC_EDIT_RADIUS        = 3009;
constexpr int IDC_EDIT_SEG_GAP       = 3010;
constexpr int IDC_CHK_SHOW_BORDER    = 3011;

constexpr int IDC_COMBO_FONT_CN      = 3012;
constexpr int IDC_BTN_PICK_FONT_CN   = 3013;
constexpr int IDC_COMBO_FONT_EN      = 3014;
constexpr int IDC_BTN_PICK_FONT_EN   = 3015;
constexpr int IDC_EDIT_FONT_SIZE     = 3016;
constexpr int IDC_COMBO_LABEL_MODE   = 3017;
constexpr int IDC_EDIT_LABEL_WIDTH   = 3018;

constexpr int IDC_COMBO_BOTTOM_DOCK  = 3019;

constexpr int IDC_CHK_FILE_INFO      = 3020;
constexpr int IDC_CHK_FOLDER_INFO    = 3021;
constexpr int IDC_LIST_PROP_ORDER    = 3022;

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

// 属性字段 ID (用于拖拽排序与显示控制)
constexpr int kPropCount = 6;
enum PropFieldId : int {
    PROP_SIZE     = 0,
    PROP_TYPE     = 1,
    PROP_MODIFIED = 2,
    PROP_CREATED  = 3,
    PROP_ATTRS    = 4,
    PROP_PATH     = 5
};

const wchar_t* GetPropFieldDisplayName(int propId) {
    switch (propId) {
        case PROP_SIZE:     return L"大小 (含精确字节)";
        case PROP_TYPE:     return L"文件 / 文件夹类型";
        case PROP_MODIFIED: return L"修改时间";
        case PROP_CREATED:  return L"创建时间";
        case PROP_ATTRS:    return L"系统属性 (只读/隐藏/系统)";
        case PROP_PATH:     return L"完整路径";
        default:            return L"未知属性";
    }
}

// 运行状态枚举（用于动态切换托盘与空间条状态图标）
enum class AppVisualState : int {
    Active   = 0,
    Scanning = 1,
    Idle     = 2,
    FileProp = 3,
    Error    = 4
};

// ----------------------------------------------------------------------------
// 个性化配置结构 + INI 持久化
// ----------------------------------------------------------------------------
struct UserSettings {
    std::wstring customIdleTitle      = L"空间条 (仅支持本地 NTFS 盘)";

    // 中英文字体分离
    std::wstring fontNameCN           = L"Microsoft YaHei UI";
    std::wstring fontNameEN           = L"Segoe UI";
    int          fontSize             = 9;    // 7 ~ 18 pt

    // 空间条外观样式独立配置
    int          barStyle             = 0;    // 0=扁平现代, 1=立体渐变, 2=胶囊分段, 3=极简线框
    int          barBgMode            = 0;    // 0=跟随系统深浅色, 1=浅色, 2=深色, 3=自定义颜色
    COLORREF     customBgColor        = RGB(32, 34, 40);
    COLORREF     customTextColor      = RGB(240, 242, 245);
    int          colorTheme           = 0;    // 0=默认多彩, 1=柔和莫兰迪, 2=商务蓝橙, 3=科技霓虹
    int          barHeight            = 36;   // 28 ~ 64 px
    int          barOpacity           = 245;  // 140 ~ 255
    int          cornerRadius         = 4;    // 0 ~ 12 px
    int          segmentGap           = 2;    // 0 ~ 8 px
    bool         showBorder           = true;

    int          labelWidthMode       = 0;    // 0=随字体内容自动伸缩, 1=固定宽度
    int          labelMaxWidth        = 420;  // 140 ~ 700 px

    // 简化后的底部吸附模式：0=窗口底部内嵌重叠, 1=窗口底部外侧贴靠
    int          bottomDockMode       = 0;

    // 选中项属性模式 + 拖拽自定义顺序
    bool         showSelectedFileInfo   = true;
    bool         showSelectedFolderInfo = false;
    std::array<bool, kPropCount> propEnabled = { true, true, true, false, true, false };
    std::array<int, kPropCount>  propOrder   = { PROP_SIZE, PROP_TYPE, PROP_MODIFIED, PROP_ATTRS, PROP_CREATED, PROP_PATH };

    // 自定义程序图标 & 5 种状态托盘图标
    std::wstring iconPathAppWindow;
    std::wstring iconPathActive;
    std::wstring iconPathScanning;
    std::wstring iconPathIdle;
    std::wstring iconPathFileProp;
    std::wstring iconPathError;
};

std::wstring GetExeDirectory() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t pos = p.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : p.substr(0, pos);
}

std::wstring GetIniPath() {
    return GetExeDirectory() + L"\\FolderSizeBar.ini";
}

std::wstring GetLogsDir() {
    std::wstring dir = GetExeDirectory() + L"\\logs";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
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
    for (int i = 0; i < kPropCount; ++i) {
        result[static_cast<size_t>(i)] = parsed[static_cast<size_t>(i)];
    }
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

UserSettings LoadUserSettings() {
    UserSettings s{};
    std::wstring ini = GetIniPath();
    s.customIdleTitle = ReadIniStr(L"General", L"CustomIdleTitle", s.customIdleTitle, ini);

    s.fontNameCN = ReadIniStr(L"Font", L"FontNameCN", s.fontNameCN, ini);
    s.fontNameEN = ReadIniStr(L"Font", L"FontNameEN", s.fontNameEN, ini);
    if (s.fontNameCN.empty()) s.fontNameCN = L"Microsoft YaHei UI";
    if (s.fontNameEN.empty()) s.fontNameEN = L"Segoe UI";
    s.fontSize = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Font", L"FontSize", 9, ini.c_str())), 7, 18);

    s.barStyle        = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarStyle", 0, ini.c_str())), 0, 3);
    s.barBgMode       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarBgMode", 0, ini.c_str())), 0, 3);
    s.customBgColor   = static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"CustomBgColor", RGB(32, 34, 40), ini.c_str()));
    s.customTextColor = static_cast<COLORREF>(GetPrivateProfileIntW(L"Appearance", L"CustomTextColor", RGB(240, 242, 245), ini.c_str()));
    s.colorTheme      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"ColorTheme", 0, ini.c_str())), 0, 3);
    s.barHeight       = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarHeight", 36, ini.c_str())), 28, 64);
    s.barOpacity      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarOpacity", 245, ini.c_str())), 140, 255);
    s.cornerRadius    = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"CornerRadius", 4, ini.c_str())), 0, 12);
    s.segmentGap      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"SegmentGap", 2, ini.c_str())), 0, 8);
    s.showBorder      = GetPrivateProfileIntW(L"Appearance", L"ShowBorder", 1, ini.c_str()) != 0;
    s.labelWidthMode  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"LabelWidthMode", 0, ini.c_str())), 0, 1);
    s.labelMaxWidth   = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"LabelMaxWidth", 420, ini.c_str())), 140, 700);

    s.bottomDockMode  = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Docking", L"BottomDockMode", 0, ini.c_str())), 0, 1);

    s.showSelectedFileInfo   = GetPrivateProfileIntW(L"FileProps", L"ShowSelectedFileInfo", 1, ini.c_str()) != 0;
    s.showSelectedFolderInfo = GetPrivateProfileIntW(L"FileProps", L"ShowSelectedFolderInfo", 0, ini.c_str()) != 0;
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

void SaveUserSettings(const UserSettings& s) {
    std::wstring ini = GetIniPath();
    WritePrivateProfileStringW(L"General", L"CustomIdleTitle", s.customIdleTitle.c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Font", L"FontNameCN", s.fontNameCN.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Font", L"FontNameEN", s.fontNameEN.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Font", L"FontSize", std::to_wstring(s.fontSize).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Appearance", L"BarStyle", std::to_wstring(s.barStyle).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarBgMode", std::to_wstring(s.barBgMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CustomBgColor", std::to_wstring(static_cast<unsigned long>(s.customBgColor)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CustomTextColor", std::to_wstring(static_cast<unsigned long>(s.customTextColor)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"ColorTheme", std::to_wstring(s.colorTheme).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarHeight", std::to_wstring(s.barHeight).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarOpacity", std::to_wstring(s.barOpacity).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CornerRadius", std::to_wstring(s.cornerRadius).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"SegmentGap", std::to_wstring(s.segmentGap).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"ShowBorder", s.showBorder ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"LabelWidthMode", std::to_wstring(s.labelWidthMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"LabelMaxWidth", std::to_wstring(s.labelMaxWidth).c_str(), ini.c_str());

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

// ----------------------------------------------------------------------------
// 自定义程序窗口图标 & 5 种状态托盘图标管理器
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
        LoadSlot(appWindowSlot_, s.iconPathAppWindow);
        const std::wstring paths[5] = {
            s.iconPathActive, s.iconPathScanning, s.iconPathIdle, s.iconPathFileProp, s.iconPathError
        };
        for (int i = 0; i < 5; ++i) {
            LoadSlot(stateSlots_[i], paths[i]);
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
        if (appWindowSlot_.hIcon && st != AppVisualState::Error) return appWindowSlot_.hIcon;
        switch (st) {
            case AppVisualState::Error:    return LoadIconW(nullptr, IDI_ERROR);
            case AppVisualState::Scanning: return LoadIconW(nullptr, IDI_INFORMATION);
            default:                       return LoadIconW(nullptr, IDI_APPLICATION);
        }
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

    static void LoadSlot(StateIconSlot& slot, const std::wstring& path) {
        if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;

        HICON hIco = static_cast<HICON>(LoadImageW(
            nullptr, path.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
        if (hIco) {
            slot.hIcon = hIco;
            slot.ownsIcon = true;
            std::shared_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromHICON(hIco));
            if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
                slot.barBitmap = std::move(bmp);
            }
            return;
        }

        std::shared_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromFile(path.c_str()));
        if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
            slot.barBitmap = bmp;
            HICON hFromBmp = nullptr;
            if (bmp->GetHICON(&hFromBmp) == Gdiplus::Ok && hFromBmp) {
                slot.hIcon = hFromBmp;
                slot.ownsIcon = true;
            }
        }
    }

    StateIconSlot appWindowSlot_;
    StateIconSlot stateSlots_[5];
};

// ----------------------------------------------------------------------------
// 多卷后台引擎管理器
// ----------------------------------------------------------------------------
class EmbeddedVolumeManager {
public:
    ~EmbeddedVolumeManager() { StopAll(); }

    void StartAll() {
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if ((mask & (1U << i)) == 0) continue;
            wchar_t letter = static_cast<wchar_t>(L'A' + i);
            std::wstring root = std::wstring(1, letter) + L":\\";
            if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) continue;

            wchar_t fsName[32] = {};
            if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, fsName, 32)) continue;
            if (_wcsicmp(fsName, L"NTFS") != 0) continue;

            auto eng = std::make_shared<fsbar::engine::NtfsVolumeEngine>(letter);
            {
                std::unique_lock lock(rwLock_);
                volumes_[letter] = eng;
            }
            initThreads_.emplace_back([eng]() {
                if (eng->InitializeAndScan()) {
                    eng->StartUsnWatcher();
                }
            });
        }
    }

    void StopAll() {
        for (auto& t : initThreads_) {
            if (t.joinable()) t.join();
        }
        initThreads_.clear();
        std::unique_lock lock(rwLock_);
        for (auto& [letter, eng] : volumes_) {
            if (eng) eng->StopUsnWatcher();
        }
        volumes_.clear();
    }

    int QueryTop(const std::wstring& path, uint64_t& outTotal, std::vector<fsbar::engine::ChildEntry>& outEntries) const {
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
        return eng->QueryDirectory(path, outTotal, outEntries, 16) ? 0 : 2;
    }

private:
    mutable std::shared_mutex rwLock_;
    std::unordered_map<wchar_t, std::shared_ptr<fsbar::engine::NtfsVolumeEngine>> volumes_;
    std::vector<std::thread> initThreads_;
};

// ----------------------------------------------------------------------------
// 辅助函数
// ----------------------------------------------------------------------------
std::wstring FormatBytes(uint64_t bytes) {
    constexpr const wchar_t* kUnits[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double val = static_cast<double>(bytes);
    int unit = 0;
    while (val >= 1024.0 && unit < 4) {
        val /= 1024.0;
        ++unit;
    }
    std::wostringstream oss;
    oss << std::fixed << std::setprecision(unit == 0 ? 0 : 1) << val << L" " << kUnits[unit];
    return oss.str();
}

std::wstring FormatFileTimeLocal(const FILETIME& ft) {
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) {
        return L"-";
    }
    std::wostringstream oss;
    oss << std::setfill(L'0')
        << std::setw(4) << st.wYear << L"-"
        << std::setw(2) << st.wMonth << L"-"
        << std::setw(2) << st.wDay << L" "
        << std::setw(2) << st.wHour << L":"
        << std::setw(2) << st.wMinute;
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

bool IsSystemDarkMode() {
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
    return GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0 && _wcsicmp(cls, L"CabinetWClass") == 0;
}

HWND GetActiveExplorerTabHwnd(HWND explorerHwnd) {
    if (!explorerHwnd || !IsWindow(explorerHwnd)) return nullptr;
    return FindWindowExW(explorerHwnd, nullptr, L"ShellTabWindowClass", nullptr);
}

// ----------------------------------------------------------------------------
// 选中项（文件或文件夹）详细属性结构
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
        outDetails.typeName = isDir ? L"文件夹" : L"文件";
    }

    std::wstring flags;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) flags += L"只读 ";
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)   flags += L"隐藏 ";
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)   flags += L"系统 ";
    if (!flags.empty() && flags.back() == L' ') flags.pop_back();
    outDetails.attrFlags = flags.empty() ? L"常规" : flags;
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
// 全局状态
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
    std::vector<fsbar::engine::ChildEntry> entries;
    SelectedItemDetails                    selectedItem;
};

struct AppState {
    HINSTANCE             hInstance       = nullptr;
    uint64_t              startTickMs     = 0;
    EmbeddedVolumeManager volumes;
    StateIconManager      iconManager;
    HWND                  hwndBar         = nullptr;
    HWND                  hwndTooltip     = nullptr;
    HWND                  hwndSettings    = nullptr;
    NOTIFYICONDATAW       nid{};

    std::shared_mutex     settingsMutex;
    UserSettings          settings;

    std::atomic<bool>     barEnabled{ true };
    std::atomic<bool>     running{ false };
    std::atomic<bool>     hasRecentError{ false };
    std::atomic<uint64_t> lastUiHeartbeatMs{ 0 };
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
    AppVisualState        currentVisual   = AppVisualState::Idle;
    std::vector<BarSegment> segments;
    Gdiplus::RectF        leftLabelRect{};
    std::wstring          leftFullTooltip;
    std::wstring          lastTooltipText;
    int                   hoveredIdx      = -2;

    // 设置窗口暂存状态（自定义颜色 + 属性拖拽索引）
    COLORREF              editBgColor     = RGB(32, 34, 40);
    COLORREF              editTextColor   = RGB(240, 242, 245);
    int                   dragPropIndex   = -1;

    HWINEVENTHOOK         hookLocation    = nullptr;
    HWINEVENTHOOK         hookForeground  = nullptr;
    HWINEVENTHOOK         hookTabSelect   = nullptr;
};

static AppState g_app;

void PushDiagEvent(const std::wstring& msg) {
    if (!g_app.eventLogMutex.try_lock()) return;
    g_app.recentEvents.push_back(L"[" + GetTimestampReadable() + L"] " + msg);
    if (g_app.recentEvents.size() > 25) g_app.recentEvents.pop_front();
    g_app.eventLogMutex.unlock();
}

// ----------------------------------------------------------------------------
// 3 秒极速详细诊断与崩溃/卡顿报告生成器
// ----------------------------------------------------------------------------
const wchar_t* ExceptionCodeToName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:      return L"ACCESS_VIOLATION (内存访问冲突)";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return L"ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:    return L"FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION:   return L"ILLEGAL_INSTRUCTION";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:    return L"INT_DIVIDE_BY_ZERO";
        case EXCEPTION_STACK_OVERFLOW:        return L"STACK_OVERFLOW (栈溢出)";
        case 0xE06D7363:                      return L"C++ Unhandled Exception (MSVC)";
        default:                              return L"Unknown Exception";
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

    UserSettings cfgSnap{};
    if (g_app.settingsMutex.try_lock_shared()) {
        cfgSnap = g_app.settings;
        g_app.settingsMutex.unlock_shared();
    }

    MEMORYSTATUSEX memStat{ sizeof(memStat) };
    GlobalMemoryStatusEx(&memStat);
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    uint64_t uptimeSec = (GetTickCount64() - g_app.startTickMs) / 1000;

    std::wofstream ofs(filePath);
    if (ofs.is_open()) {
        ofs << L"============================================================\n";
        ofs << L"FolderSizeBar v1.5 详细错误与运行诊断报告\n";
        ofs << L"============================================================\n";
        ofs << L"报告类型:   " << kind << L"\n";
        ofs << L"生成时间:   " << GetTimestampReadable() << L"\n";
        ofs << L"运行时长:   " << uptimeSec << L" 秒\n";
        ofs << L"操作系统:   " << GetWindowsVersionString() << L"\n";
        ofs << L"CPU 核心数: " << sysInfo.dwNumberOfProcessors
            << L" | 内存占用: " << memStat.dwMemoryLoad << L"% ("
            << FormatBytes(memStat.ullTotalPhys - memStat.ullAvailPhys) << L" / "
            << FormatBytes(memStat.ullTotalPhys) << L")\n";
        ofs << L"进程 PID:   " << GetCurrentProcessId() << L" | 触发线程 TID: " << GetCurrentThreadId() << L"\n\n";

        if (exceptionCode != 0) {
            ofs << L"[异常详情]\n";
            ofs << L"异常代码:   0x" << std::hex << exceptionCode << std::dec
                << L" (" << ExceptionCodeToName(exceptionCode) << L")\n";
            ofs << L"故障地址:   " << DescribeModuleAddress(faultAddr) << L"\n\n";
        }

        ofs << L"[当前窗口与目录快照]\n";
        ofs << L"目标资源管理器 HWND: 0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.targetExplorer.load()) << std::dec << L"\n";
        ofs << L"目标活动标签页 HWND: 0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.targetTab.load()) << std::dec << L"\n";
        ofs << L"当前目录路径:        " << (curPath.empty() ? L"(无)" : curPath) << L"\n";
        ofs << L"当前选中项路径:      " << (curSel.empty() ? L"(无)" : curSel) << L"\n";
        ofs << L"查询状态码:          " << curState << L" | 目录统计大小: " << FormatBytes(curTotal) << L"\n\n";

        ofs << L"[当前个性化设置]\n";
        ofs << L"中文字体: " << cfgSnap.fontNameCN << L" | 英文字体: " << cfgSnap.fontNameEN
            << L" (" << cfgSnap.fontSize << L"pt) | 样式: " << cfgSnap.barStyle
            << L" | 底部吸附: " << (cfgSnap.bottomDockMode == 0 ? L"底部内嵌重叠" : L"底部外侧贴靠")
            << L" | 属性顺序: " << SerializePropOrder(cfgSnap.propOrder) << L"\n\n";

        ofs << L"[当前线程调用栈 (Stack Backtrace)]\n";
        void* frames[24] = {};
        USHORT captured = CaptureStackBackTrace(0, 24, frames, nullptr);
        for (USHORT i = 0; i < captured; ++i) {
            ofs << L"  #" << std::setw(2) << i << L" " << DescribeModuleAddress(frames[i]) << L"\n";
        }
        ofs << L"\n[最近运行事件日志]\n";
        if (g_app.eventLogMutex.try_lock()) {
            for (const auto& ev : g_app.recentEvents) ofs << L"  " << ev << L"\n";
            g_app.eventLogMutex.unlock();
        }
        ofs.close();
    }
    return filePath;
}

LONG WINAPI CrashExceptionHandler(EXCEPTION_POINTERS* ep) {
    g_app.hasRecentError.store(true);
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    WriteDiagnosticReport(L"CrashReport", code, addr);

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
    return EXCEPTION_EXECUTE_HANDLER;
}

void AppTerminateHandler() {
    g_app.hasRecentError.store(true);
    WriteDiagnosticReport(L"TerminateReport", 0xE06D7363, nullptr);
    std::abort();
}

void AppInvalidParamHandler(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
    g_app.hasRecentError.store(true);
    WriteDiagnosticReport(L"InvalidParamReport", STATUS_INVALID_PARAMETER, nullptr);
    std::abort();
}

void AppPureCallHandler() {
    g_app.hasRecentError.store(true);
    WriteDiagnosticReport(L"PureCallReport", 0xE0000001, nullptr);
    std::abort();
}

void WatchdogLoop() {
    bool reportedCurrentHang = false;
    while (g_app.running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (!g_app.running.load()) break;

        uint64_t nowMs = GetTickCount64();
        uint64_t lastHb = g_app.lastUiHeartbeatMs.load();
        if (lastHb > 0 && nowMs > lastHb && (nowMs - lastHb) >= 3000) {
            if (!reportedCurrentHang) {
                g_app.hasRecentError.store(true);
                WriteDiagnosticReport(L"HangReport_3s");
                reportedCurrentHang = true;
            }
        } else {
            reportedCurrentHang = false;
        }
    }
}

// ----------------------------------------------------------------------------
// 状态计算、托盘图标与窗口程序图标同步
// ----------------------------------------------------------------------------
AppVisualState ComputeCurrentVisualState(const UserSettings& cfg, const DirDataSnapshot& data) {
    if (g_app.hasRecentError.load()) return AppVisualState::Error;
    if (!g_app.barEnabled.load())    return AppVisualState::Idle;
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
    g_app.currentVisual = st;
    g_app.nid.hIcon = g_app.iconManager.GetTrayIcon(st);
    const wchar_t* stateTip = L"FolderSizeBar v1.5";
    switch (st) {
        case AppVisualState::Active:   stateTip = L"FolderSizeBar v1.5 - 空间条活跃"; break;
        case AppVisualState::Scanning: stateTip = L"FolderSizeBar v1.5 - 正在扫描索引"; break;
        case AppVisualState::Idle:     stateTip = L"FolderSizeBar v1.5 - 空闲"; break;
        case AppVisualState::FileProp: stateTip = L"FolderSizeBar v1.5 - 属性模式"; break;
        case AppVisualState::Error:    stateTip = L"FolderSizeBar v1.5 - 已生成诊断日志"; break;
    }
    wcscpy_s(g_app.nid.szTip, stateTip);
    Shell_NotifyIconW(NIM_MODIFY, &g_app.nid);
}

// ----------------------------------------------------------------------------
// UI 线程：精简底部吸附（底部内嵌重叠 / 底部外侧贴靠）+ 实时缩放重绘
// ----------------------------------------------------------------------------
void HideBarImmediate() {
    if (g_app.barVisible && g_app.hwndBar) {
        ShowWindow(g_app.hwndBar, SW_HIDE);
        g_app.barVisible = false;
    }
}

void ApplyBarOpacity() {
    if (!g_app.hwndBar) return;
    int alpha = 245;
    {
        std::shared_lock lock(g_app.settingsMutex);
        alpha = g_app.settings.barOpacity;
    }
    SetLayeredWindowAttributes(g_app.hwndBar, 0, static_cast<BYTE>(alpha), LWA_ALPHA);
}

void SyncBarPositionImmediate(HWND explorerHwnd, bool forceRepaint = false) {
    if (!g_app.hwndBar || !g_app.barEnabled.load()) {
        HideBarImmediate();
        return;
    }
    if (!explorerHwnd || !IsWindow(explorerHwnd) || IsIconic(explorerHwnd)) {
        HideBarImmediate();
        return;
    }

    int barH = 36;
    int dockMode = 0;
    {
        std::shared_lock lock(g_app.settingsMutex);
        barH     = g_app.settings.barHeight;
        dockMode = g_app.settings.bottomDockMode;
    }

    RECT expRc{};
    if (FAILED(DwmGetWindowAttribute(explorerHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
        GetWindowRect(explorerHwnd, &expRc);
    }

    HMONITOR hMon = MonitorFromWindow(explorerHwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    RECT workRc = expRc;
    if (GetMonitorInfoW(hMon, &mi)) {
        workRc = mi.rcWork;
    }

    bool isMax = IsZoomed(explorerHwnd) != FALSE;
    RECT refRc = expRc;
    if (isMax) {
        refRc.left   = std::max(expRc.left, workRc.left);
        refRc.right  = std::min(expRc.right, workRc.right);
        refRc.top    = std::max(expRc.top, workRc.top);
        refRc.bottom = std::min(expRc.bottom, workRc.bottom);
    }

    int barW = std::max(280, static_cast<int>(refRc.right - refRc.left) - 2);
    int left = refRc.left + 1;
    // 0 = 窗口底部内嵌重叠, 1 = 窗口底部外侧贴靠
    int top = (dockMode == 0) ? (refRc.bottom - barH - 1) : (refRc.bottom + 1);

    // 若外侧贴靠导致超出屏幕工作区底部（例如窗口最大化或贴近任务栏），自动贴靠工作区底边防遮挡
    if (top + barH > workRc.bottom) top = std::max(workRc.top, workRc.bottom - barH);
    if (top < workRc.top) top = workRc.top;

    RECT newRc{ left, top, left + barW, top + barH };
    int oldW = g_app.lastBarRect.right - g_app.lastBarRect.left;
    int oldH = g_app.lastBarRect.bottom - g_app.lastBarRect.top;
    bool sizeChanged = (barW != oldW) || (barH != oldH);
    bool moved = !g_app.barVisible ||
                 newRc.left != g_app.lastBarRect.left ||
                 newRc.top  != g_app.lastBarRect.top ||
                 sizeChanged;

    if (moved || forceRepaint) {
        SetWindowPos(
            g_app.hwndBar, HWND_TOPMOST,
            newRc.left, newRc.top, barW, barH,
            SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_SHOWWINDOW
        );
        g_app.lastBarRect = newRc;
        g_app.barVisible = true;
        if (sizeChanged || forceRepaint) {
            InvalidateRect(g_app.hwndBar, nullptr, FALSE);
            UpdateWindow(g_app.hwndBar);
        }
    }
}

void CheckActiveExplorerAndTabOnUiThread() {
    if (!g_app.barEnabled.load()) {
        HideBarImmediate();
        RefreshTrayIconForState(AppVisualState::Idle);
        return;
    }

    HWND fg = GetForegroundWindow();
    HWND explorerHwnd = nullptr;
    if (fg == g_app.hwndBar || (g_app.hwndSettings && fg == g_app.hwndSettings)) {
        explorerHwnd = g_app.targetExplorer.load();
    } else if (IsExplorerWindow(fg)) {
        explorerHwnd = fg;
    }

    if (!explorerHwnd || !IsWindow(explorerHwnd) || IsIconic(explorerHwnd)) {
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
        if (idObject == OBJID_WINDOW && idChild == CHILDID_SELF &&
            hwnd != nullptr && hwnd == g_app.targetExplorer.load()) {
            SyncBarPositionImmediate(hwnd);
        }
        return;
    }

    if (event == EVENT_SYSTEM_FOREGROUND ||
        event == EVENT_SYSTEM_MINIMIZESTART ||
        event == EVENT_SYSTEM_MINIMIZEEND) {
        CheckActiveExplorerAndTabOnUiThread();
        return;
    }

    if (event == EVENT_OBJECT_NAMECHANGE || event == EVENT_OBJECT_SHOW ||
        event == EVENT_OBJECT_REORDER || event == EVENT_OBJECT_SELECTION ||
        event == EVENT_OBJECT_SELECTIONWITHIN) {
        HWND curExp = g_app.targetExplorer.load();
        if (curExp && (hwnd == curExp || GetAncestor(hwnd, GA_ROOT) == curExp)) {
            HWND activeTab = GetActiveExplorerTabHwnd(curExp);
            g_app.targetTab.store(activeTab);
            if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
        }
    }
}

// ----------------------------------------------------------------------------
// 后台数据线程
// ----------------------------------------------------------------------------
void BackgroundDataLoop() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    IShellWindows* pShellWindows = nullptr;
    CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));

    std::wstring lastPath;
    std::wstring lastSelPath;
    uint64_t lastSelSize = UINT64_MAX;
    int lastState = -1;
    uint64_t lastTotal = UINT64_MAX;
    size_t lastEntryCount = SIZE_MAX;

    while (g_app.running.load()) {
        WaitForSingleObject(g_app.wakeBgEvent, 500);
        if (!g_app.running.load()) break;

        HWND expHwnd = g_app.targetExplorer.load();
        HWND tabHwnd = g_app.targetTab.load();
        if (!expHwnd || !g_app.barEnabled.load()) continue;

        bool wantFile = true, wantFolder = false;
        {
            std::shared_lock lock(g_app.settingsMutex);
            wantFile   = g_app.settings.showSelectedFileInfo;
            wantFolder = g_app.settings.showSelectedFolderInfo;
        }

        if (!pShellWindows) {
            CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));
        }

        std::wstring path;
        SelectedItemDetails selItem{};
        bool hasPath = GetExplorerTabContext(pShellWindows, expHwnd, tabHwnd, wantFile, wantFolder, path, selItem);

        if (selItem.valid && selItem.isDirectory) {
            uint64_t dirSz = 0;
            std::vector<fsbar::engine::ChildEntry> dummy;
            if (g_app.volumes.QueryTop(selItem.fullPath, dirSz, dummy) == 0) {
                selItem.itemSize  = dirSz;
                selItem.sizeKnown = true;
            }
        }

        DirDataSnapshot snap{};
        snap.selectedItem = selItem;
        if (hasPath) {
            snap.currentPath = path;
            snap.queryState = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries);
        } else {
            snap.queryState = 2;
        }

        bool changed = (snap.currentPath != lastPath) ||
                       (snap.selectedItem.fullPath != lastSelPath) ||
                       (snap.selectedItem.itemSize != lastSelSize) ||
                       (snap.queryState != lastState) ||
                       (snap.dirTotalSize != lastTotal) ||
                       (snap.entries.size() != lastEntryCount);

        if (changed) {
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
            if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
                PostMessageW(g_app.hwndBar, WM_APP_DATA_READY, 0, 0);
            }
        }
    }

    if (pShellWindows) pShellWindows->Release();
    CoUninitialize();
}

// ----------------------------------------------------------------------------
// 中英文分字体测量与绘制引擎
// ----------------------------------------------------------------------------
std::unique_ptr<Gdiplus::FontFamily> CreateFontFamilySafe(const std::wstring& name, const wchar_t* fallback) {
    auto ff = std::make_unique<Gdiplus::FontFamily>(name.c_str());
    if (ff->GetLastStatus() == Gdiplus::Ok) return ff;
    ff = std::make_unique<Gdiplus::FontFamily>(fallback);
    if (ff->GetLastStatus() == Gdiplus::Ok) return ff;
    return std::unique_ptr<Gdiplus::FontFamily>(Gdiplus::FontFamily::GenericSansSerif()->Clone());
}

struct TextRun {
    bool         isAscii;
    std::wstring text;
};

std::vector<TextRun> SplitCnEnRuns(const std::wstring& text) {
    std::vector<TextRun> runs;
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

    float totalW = 0.0f;
    float maxH = 0.0f;
    auto runs = SplitCnEnRuns(text);
    for (const auto& run : runs) {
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
    auto runs = SplitCnEnRuns(drawText);
    for (const auto& run : runs) {
        const Gdiplus::Font& f = run.isAscii ? fontEN : fontCN;
        Gdiplus::RectF box{};
        g.MeasureString(run.text.c_str(), -1, &f, Gdiplus::PointF(0, 0), &sf, &box);
        float y = rect.Y + (rect.Height - box.Height) * 0.5f;
        g.DrawString(run.text.c_str(), -1, &f, Gdiplus::PointF(curX, y), &sf, &brush);
        curX += box.Width;
    }
}

// ----------------------------------------------------------------------------
// 主题配色、圆角与 4 种空间条样式绘制
// ----------------------------------------------------------------------------
const Gdiplus::Color* GetThemePalette(int themeIdx, bool isDark) {
    static const Gdiplus::Color kDefaultDark[6] = {
        {235, 56, 152, 236}, {235, 232, 108, 74}, {235, 62, 180, 137},
        {235, 235, 179, 52}, {235, 168, 118, 232}, {235, 224, 108, 159}
    };
    static const Gdiplus::Color kDefaultLight[6] = {
        {235, 0, 120, 212}, {235, 216, 75, 48}, {235, 16, 137, 62},
        {235, 202, 138, 4}, {235, 136, 78, 208}, {235, 194, 57, 120}
    };
    static const Gdiplus::Color kPastel[6] = {
        {235, 118, 158, 196}, {235, 208, 138, 128}, {235, 128, 178, 156},
        {235, 214, 182, 118}, {235, 166, 146, 192}, {235, 194, 142, 166}
    };
    static const Gdiplus::Color kBusiness[6] = {
        {235, 24, 90, 189}, {235, 46, 125, 210}, {235, 217, 119, 6},
        {235, 71, 85, 105}, {235, 13, 148, 136}, {235, 100, 116, 139}
    };
    static const Gdiplus::Color kCyber[6] = {
        {235, 0, 194, 255}, {235, 255, 64, 129}, {235, 124, 77, 255},
        {235, 0, 230, 118}, {235, 255, 171, 0}, {235, 24, 255, 255}
    };

    if (themeIdx == 1) return kPastel;
    if (themeIdx == 2) return kBusiness;
    if (themeIdx == 3) return kCyber;
    return isDark ? kDefaultDark : kDefaultLight;
}

void BuildRoundedPath(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rc, float radius) {
    float r = std::min({ radius, rc.Width * 0.5f, rc.Height * 0.5f });
    if (r <= 0.5f) {
        path.AddRectangle(rc);
        return;
    }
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
                       float cornerRadius) {
    float effRadius = (barStyle == 2) ? (rc.Height * 0.5f) : cornerRadius;
    Gdiplus::GraphicsPath path;
    BuildRoundedPath(path, rc, effRadius);

    if (barStyle == 1) {
        // 立体渐变样式
        Gdiplus::Color topCol(
            col.GetA(),
            static_cast<BYTE>(std::min(255, col.GetR() + 34)),
            static_cast<BYTE>(std::min(255, col.GetG() + 34)),
            static_cast<BYTE>(std::min(255, col.GetB() + 34))
        );
        Gdiplus::Color botCol(
            col.GetA(),
            static_cast<BYTE>(std::max(0, col.GetR() - 24)),
            static_cast<BYTE>(std::max(0, col.GetG() - 24)),
            static_cast<BYTE>(std::max(0, col.GetB() - 24))
        );
        Gdiplus::LinearGradientBrush grad(
            Gdiplus::PointF(rc.X, rc.Y),
            Gdiplus::PointF(rc.X, rc.Y + rc.Height),
            topCol, botCol
        );
        g.FillPath(&grad, &path);
    } else if (barStyle == 3) {
        // 极简线框样式（半透明淡底 + 清晰彩框）
        Gdiplus::SolidBrush fillBr(Gdiplus::Color(48, col.GetR(), col.GetG(), col.GetB()));
        Gdiplus::Pen outlinePen(col, 1.5f);
        g.FillPath(&fillBr, &path);
        g.DrawPath(&outlinePen, &path);
    } else {
        // 0=扁平现代 或 2=胶囊分段
        Gdiplus::SolidBrush br(col);
        g.FillPath(&br, &path);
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
        case AppVisualState::Active:   col = Gdiplus::Color(255, 45, 164, 78);  break;
        case AppVisualState::Scanning: col = Gdiplus::Color(255, 235, 170, 30); break;
        case AppVisualState::FileProp: col = Gdiplus::Color(255, 56, 152, 236); break;
        case AppVisualState::Error:    col = Gdiplus::Color(255, 224, 68, 68);  break;
        default:                       col = Gdiplus::Color(255, 140, 145, 155); break;
    }
    Gdiplus::SolidBrush br(col);
    g.FillEllipse(&br, rc);

    Gdiplus::Pen whitePen(Gdiplus::Color(255, 255, 255, 255), 1.6f);
    float cx = rc.X + rc.Width * 0.5f;
    float cy = rc.Y + rc.Height * 0.5f;
    float r  = rc.Width * 0.26f;
    if (st == AppVisualState::Active) {
        g.DrawLine(&whitePen, cx - r, cy + r * 0.3f, cx - r, cy - r * 0.4f);
        g.DrawLine(&whitePen, cx,     cy + r * 0.3f, cx,     cy - r);
        g.DrawLine(&whitePen, cx + r, cy + r * 0.3f, cx + r, cy - r * 0.1f);
    } else if (st == AppVisualState::FileProp) {
        g.DrawLine(&whitePen, cx, cy - r, cx, cy - r * 0.6f);
        g.DrawLine(&whitePen, cx, cy - r * 0.2f, cx, cy + r);
    } else if (st == AppVisualState::Error) {
        g.DrawLine(&whitePen, cx - r * 0.7f, cy - r * 0.7f, cx + r * 0.7f, cy + r * 0.7f);
        g.DrawLine(&whitePen, cx + r * 0.7f, cy - r * 0.7f, cx - r * 0.7f, cy + r * 0.7f);
    } else if (st == AppVisualState::Scanning) {
        g.DrawArc(&whitePen, cx - r, cy - r, r * 2.0f, r * 2.0f, 0.0f, 240.0f);
    } else {
        g.DrawLine(&whitePen, cx - r, cy, cx + r, cy);
    }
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

void PaintBar(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }

    UserSettings cfg{};
    {
        std::shared_lock lock(g_app.settingsMutex);
        cfg = g_app.settings;
    }

    const auto& data = g_app.uiData;
    AppVisualState visState = ComputeCurrentVisualState(cfg, data);
    RefreshTrayIconForState(visState);

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    bool sysDark = IsSystemDarkMode();
    bool isDark = (cfg.barBgMode == 0) ? sysDark : (cfg.barBgMode == 2);

    Gdiplus::Color bgColor, borderColor, textColor, subTextCol;
    if (cfg.barBgMode == 3) {
        bgColor     = Gdiplus::Color(255, GetRValue(cfg.customBgColor), GetGValue(cfg.customBgColor), GetBValue(cfg.customBgColor));
        textColor   = Gdiplus::Color(255, GetRValue(cfg.customTextColor), GetGValue(cfg.customTextColor), GetBValue(cfg.customTextColor));
        subTextCol  = Gdiplus::Color(190, textColor.GetR(), textColor.GetG(), textColor.GetB());
        borderColor = Gdiplus::Color(90,  textColor.GetR(), textColor.GetG(), textColor.GetB());
        // 根据背景亮度判断深浅色（用于配色主题微调）
        int luma = (bgColor.GetR() * 299 + bgColor.GetG() * 587 + bgColor.GetB() * 114) / 1000;
        isDark = (luma < 128);
    } else {
        bgColor     = isDark ? Gdiplus::Color(255, 32, 32, 32)    : Gdiplus::Color(255, 243, 243, 243);
        borderColor = isDark ? Gdiplus::Color(255, 58, 58, 58)    : Gdiplus::Color(255, 218, 218, 218);
        textColor   = isDark ? Gdiplus::Color(255, 238, 238, 238) : Gdiplus::Color(255, 30, 30, 30);
        subTextCol  = isDark ? Gdiplus::Color(255, 180, 185, 195) : Gdiplus::Color(255, 90, 95, 105);
    }

    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    g.Clear(bgColor);
    if (cfg.showBorder) {
        Gdiplus::Pen borderPen(borderColor, 1.0f);
        g.DrawRectangle(&borderPen, 0.0f, 0.0f, static_cast<float>(w - 1), static_cast<float>(h - 1));
    }

    // 分别构建中文与英文字体
    auto ffCN = CreateFontFamilySafe(cfg.fontNameCN, L"Microsoft YaHei UI");
    auto ffEN = CreateFontFamilySafe(cfg.fontNameEN, L"Segoe UI");
    float titlePt = static_cast<float>(cfg.fontSize);
    float segPt   = std::max(7.0f, titlePt - 0.5f);

    Gdiplus::Font titleFontCN(ffCN.get(), titlePt, Gdiplus::FontStyleBold,    Gdiplus::UnitPoint);
    Gdiplus::Font titleFontEN(ffEN.get(), titlePt, Gdiplus::FontStyleBold,    Gdiplus::UnitPoint);
    Gdiplus::Font segFontCN(ffCN.get(),   segPt,   Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::Font segFontEN(ffEN.get(),   segPt,   Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);

    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush subBrush(subTextCol);
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::SolidBrush segTextBrush(cfg.barStyle == 3 ? textColor : Gdiplus::Color(255, 255, 255, 255));

    g_app.segments.clear();

    // 左侧状态图标
    float iconSize = std::clamp(static_cast<float>(h) - 14.0f, 14.0f, 24.0f);
    Gdiplus::RectF iconRc(10.0f, (static_cast<float>(h) - iconSize) * 0.5f, iconSize, iconSize);
    DrawStateIcon(g, visState, iconRc);
    float contentStartX = iconRc.GetRight() + 8.0f;

    // ------------------------------------------------------------------------
    // 模式 A：选中文件或文件夹 -> 按用户拖拽顺序渲染属性信息
    // ------------------------------------------------------------------------
    bool usePropMode = data.selectedItem.valid &&
                       ((!data.selectedItem.isDirectory && cfg.showSelectedFileInfo) ||
                        (data.selectedItem.isDirectory && cfg.showSelectedFolderInfo));
    if (usePropMode) {
        const auto& item = data.selectedItem;
        std::wstring badgeText = item.isDirectory ? L"目录属性" : L"文件属性";

        Gdiplus::SizeF badgeSz = MeasureMixedFont(g, badgeText, segFontCN, segFontEN);
        float badgeW = std::clamp(badgeSz.Width + 16.0f, 52.0f, 160.0f);
        float badgeH = std::clamp(badgeSz.Height + 6.0f, 18.0f, static_cast<float>(std::max(18, h - 8)));
        Gdiplus::RectF badgeRc(contentStartX, (static_cast<float>(h) - badgeH) * 0.5f, badgeW, badgeH);

        Gdiplus::Color badgeCol = item.isDirectory
            ? (isDark ? Gdiplus::Color(235, 62, 180, 137) : Gdiplus::Color(235, 16, 137, 62))
            : (isDark ? Gdiplus::Color(235, 56, 152, 236) : Gdiplus::Color(235, 0, 120, 212));
        DrawStyledSegment(g, badgeRc, badgeCol, cfg.barStyle == 3 ? 0 : cfg.barStyle, static_cast<float>(cfg.cornerRadius));
        DrawMixedFontString(g, badgeText, segFontCN, segFontEN, badgeRc, whiteBrush, true);

        std::wostringstream info;
        info << item.itemName;
        for (int propId : cfg.propOrder) {
            if (propId < 0 || propId >= kPropCount || !cfg.propEnabled[static_cast<size_t>(propId)]) continue;
            switch (propId) {
                case PROP_SIZE:
                    if (item.sizeKnown) {
                        info << L"  |  大小: " << FormatBytes(item.itemSize);
                        if (!item.isDirectory) info << L" (" << item.itemSize << L" B)";
                    } else {
                        info << L"  |  大小: (索引中/非NTFS)";
                    }
                    break;
                case PROP_TYPE:
                    info << L"  |  类型: " << item.typeName;
                    break;
                case PROP_MODIFIED:
                    info << L"  |  修改: " << item.modifiedTime;
                    break;
                case PROP_CREATED:
                    info << L"  |  创建: " << item.createdTime;
                    break;
                case PROP_ATTRS:
                    info << L"  |  属性: " << item.attrFlags;
                    break;
                case PROP_PATH:
                    info << L"  |  路径: " << item.fullPath;
                    break;
            }
        }

        std::wstring infoStr = info.str();
        float textX = badgeRc.GetRight() + 8.0f;
        float textW = std::max(80.0f, static_cast<float>(w) - textX - 10.0f);
        g_app.leftLabelRect = Gdiplus::RectF(textX, 0.0f, textW, static_cast<float>(h));
        g_app.leftFullTooltip = item.fullPath + L"\n" + infoStr;
        DrawMixedFontString(g, infoStr, titleFontCN, titleFontEN, g_app.leftLabelRect, textBrush, false);

        BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        return;
    }

    // ------------------------------------------------------------------------
    // 模式 B：目录彩色分段空间条模式
    // ------------------------------------------------------------------------
    std::wstring leftLabel;
    if (data.queryState == 1) {
        leftLabel = L"正在极速扫描 NTFS 索引...";
        g_app.leftFullTooltip = leftLabel;
    } else if (data.queryState == 0) {
        leftLabel = L"当前目录总计: " + FormatBytes(data.dirTotalSize);
        g_app.leftFullTooltip = data.currentPath + L"\n总占用: " + FormatBytes(data.dirTotalSize);
        if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(data.entries.size())) {
            const auto& he = data.entries[static_cast<size_t>(g_app.hoveredIdx)];
            std::wostringstream oss;
            oss << he.name << L" · " << FormatBytes(he.size)
                << L" (" << std::fixed << std::setprecision(1) << (he.ratio * 100.0f) << L"%)";
            leftLabel = oss.str();
        }
    } else {
        leftLabel = cfg.customIdleTitle.empty() ? L"空间条" : cfg.customIdleTitle;
        g_app.leftFullTooltip = leftLabel;
    }

    Gdiplus::SizeF measured = MeasureMixedFont(g, leftLabel, titleFontCN, titleFontEN);
    float availTotalW = std::max(120.0f, static_cast<float>(w) - contentStartX - 10.0f);
    float labelW = availTotalW;
    if (data.queryState == 0) {
        float userCap = static_cast<float>(cfg.labelMaxWidth);
        float hardCap = std::min(userCap, availTotalW * 0.58f);
        if (cfg.labelWidthMode == 1) {
            labelW = std::clamp(userCap, 120.0f, std::max(120.0f, availTotalW - 80.0f));
        } else {
            labelW = std::clamp(measured.Width + 12.0f, 140.0f, std::max(140.0f, hardCap));
        }
    }

    g_app.leftLabelRect = Gdiplus::RectF(contentStartX, 0.0f, labelW, static_cast<float>(h));
    DrawMixedFontString(g, leftLabel, titleFontCN, titleFontEN, g_app.leftLabelRect,
                        data.queryState == 2 ? subBrush : textBrush, false);

    if (data.queryState == 0 && data.dirTotalSize > 0 && !data.entries.empty()) {
        const float leftMargin  = contentStartX + labelW + 8.0f;
        const float rightMargin = 10.0f;
        const float barTop      = 6.0f;
        const float barHeight   = static_cast<float>(std::max(16, h - 12));
        const float availWidth  = static_cast<float>(w) - leftMargin - rightMargin;
        const float gap         = static_cast<float>(cfg.segmentGap);

        if (availWidth >= 60.0f) {
            const auto* palette = GetThemePalette(cfg.colorTheme, isDark);
            float cursorX = leftMargin;
            uint64_t shownBytes = 0;
            size_t maxTop = std::min<size_t>(data.entries.size(), 6);

            for (size_t i = 0; i < maxTop; ++i) {
                const auto& e = data.entries[i];
                if (e.ratio < 0.025f && i >= 3) break;

                float segW = availWidth * e.ratio;
                if (segW < 4.0f) break;

                BarSegment seg{};
                seg.rect = Gdiplus::RectF(cursorX, barTop, std::max(2.0f, segW - gap), barHeight);
                seg.name = e.name;
                seg.fullPath = data.currentPath;
                if (!seg.fullPath.empty() && seg.fullPath.back() != L'\\') seg.fullPath.push_back(L'\\');
                seg.fullPath += e.name;
                seg.size = e.size;
                seg.ratio = e.ratio;
                seg.isDirectory = e.isDirectory;
                seg.color = palette[i % 6];

                g_app.segments.push_back(std::move(seg));
                cursorX += segW;
                shownBytes += e.size;
            }

            if (data.dirTotalSize > shownBytes && cursorX < leftMargin + availWidth - 4.0f) {
                uint64_t rest = data.dirTotalSize - shownBytes;
                BarSegment other{};
                other.rect = Gdiplus::RectF(cursorX, barTop, (leftMargin + availWidth) - cursorX, barHeight);
                other.name = L"其他";
                other.size = rest;
                other.ratio = static_cast<float>(static_cast<double>(rest) / static_cast<double>(data.dirTotalSize));
                other.isOthers = true;
                other.color = isDark ? Gdiplus::Color(200, 90, 95, 105) : Gdiplus::Color(200, 175, 180, 190);
                g_app.segments.push_back(std::move(other));
            }
        }
    }

    float rad = static_cast<float>(cfg.cornerRadius);
    for (size_t i = 0; i < g_app.segments.size(); ++i) {
        const auto& seg = g_app.segments[i];
        DrawStyledSegment(g, seg.rect, seg.color, cfg.barStyle, rad);

        if (static_cast<int>(i) == g_app.hoveredIdx) {
            Gdiplus::GraphicsPath hiPath;
            BuildRoundedPath(hiPath, seg.rect, cfg.barStyle == 2 ? seg.rect.Height * 0.5f : rad);
            Gdiplus::Pen hiPen(Gdiplus::Color(255, 255, 255, 255), 1.5f);
            g.DrawPath(&hiPen, &hiPath);
        }

        if (seg.rect.Width >= 56.0f) {
            std::wostringstream oss;
            oss << seg.name << L" " << static_cast<int>(seg.ratio * 100.0f + 0.5f) << L"%";
            Gdiplus::RectF txtRc(seg.rect.X + 5.0f, seg.rect.Y, seg.rect.Width - 10.0f, seg.rect.Height);
            DrawMixedFontString(g, oss.str(), segFontCN, segFontEN, txtRc, segTextBrush, false);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

// ----------------------------------------------------------------------------
// 辅助对话框：字体 / 颜色 / 图标文件选择
// ----------------------------------------------------------------------------
bool BrowseIconFile(HWND owner, std::wstring& outPath) {
    wchar_t fileBuf[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = L"图标与图片 (*.ico;*.png;*.bmp)\0*.ico;*.png;*.bmp\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile   = fileBuf;
    ofn.nMaxFile    = ARRAYSIZE(fileBuf);
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        outPath = fileBuf;
        return true;
    }
    return false;
}

bool PickFontDialog(HWND owner, std::wstring& ioFontName, int& ioFontSize) {
    HDC hdc = GetDC(owner);
    int logPixY = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(owner, hdc);

    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(ioFontSize, logPixY, 72);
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
    static COLORREF customColors[16] = {};
    CHOOSECOLORW cc{};
    cc.lStructSize  = sizeof(cc);
    cc.hwndOwner    = owner;
    cc.rgbResult    = ioColor;
    cc.lpCustColors = customColors;
    cc.Flags        = CC_RGBINIT | CC_FULLOPEN;
    if (ChooseColorW(&cc)) {
        ioColor = cc.rgbResult;
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// 属性拖拽排序列表辅助函数 (WC_LISTVIEWW)
// ----------------------------------------------------------------------------
void PopulatePropOrderList(HWND hList, const UserSettings& cur) {
    ListView_DeleteAllItems(hList);
    for (int i = 0; i < kPropCount; ++i) {
        int propId = cur.propOrder[static_cast<size_t>(i)];
        LVITEMW item{};
        item.mask     = LVIF_TEXT | LVIF_PARAM;
        item.iItem    = i;
        item.pszText  = const_cast<LPWSTR>(GetPropFieldDisplayName(propId));
        item.lParam   = static_cast<LPARAM>(propId);
        int inserted  = ListView_InsertItem(hList, &item);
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
// 个性化设置窗口 (双栏分区 + 属性拖拽排序 + 自定义程序与托盘图标)
// ----------------------------------------------------------------------------
void PopulateSettingsControls(HWND hwnd, const UserSettings& cur) {
    g_app.editBgColor   = cur.customBgColor;
    g_app.editTextColor = cur.customTextColor;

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

    SendDlgItemMessageW(hwnd, IDC_COMBO_BOTTOM_DOCK, CB_SETCURSEL, cur.bottomDockMode, 0);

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
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            static HFONT hFont = nullptr;
            if (!hFont) {
                hFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
            }
            UserSettings cur{};
            {
                std::shared_lock lock(g_app.settingsMutex);
                cur = g_app.settings;
            }

            auto addCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
                HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                         x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                         g_app.hInstance, nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
                return c;
            };

            // ==================== 左栏：空间条外观、中英字体、底部吸附 ====================
            addCtrl(L"BUTTON", L"空间条外观样式自定义", BS_GROUPBOX, 14, 10, 356, 206, 0);

            addCtrl(L"STATIC", L"绘制样式:", 0, 26, 36, 66, 20, 0);
            HWND cbStyle = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 96, 32, 114, 110, IDC_COMBO_BAR_STYLE);
            SendMessageW(cbStyle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"扁平现代"));
            SendMessageW(cbStyle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"立体渐变"));
            SendMessageW(cbStyle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"胶囊分段"));
            SendMessageW(cbStyle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"极简线框"));

            addCtrl(L"STATIC", L"配色:", 0, 218, 36, 36, 20, 0);
            HWND cbTheme = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 256, 32, 102, 110, IDC_COMBO_THEME);
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"默认多彩"));
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"柔和莫兰迪"));
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"商务蓝橙"));
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"科技霓虹"));

            addCtrl(L"STATIC", L"背景色彩:", 0, 26, 68, 66, 20, 0);
            HWND cbBg = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 96, 64, 114, 110, IDC_COMBO_BG_MODE);
            SendMessageW(cbBg, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跟随系统深浅"));
            SendMessageW(cbBg, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"浅色背景"));
            SendMessageW(cbBg, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"深色背景"));
            SendMessageW(cbBg, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义颜色"));
            addCtrl(L"BUTTON", L"背景色", 0, 218, 63, 66, 25, IDC_BTN_PICK_BG_COLOR);
            addCtrl(L"BUTTON", L"文字色", 0, 290, 63, 68, 25, IDC_BTN_PICK_TXT_COLOR);

            addCtrl(L"STATIC", L"高度(28-64):", 0, 26, 102, 82, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 110, 98, 44, 24, IDC_EDIT_HEIGHT);
            addCtrl(L"STATIC", L"不透明(140-255):", 0, 166, 102, 106, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 274, 98, 44, 24, IDC_EDIT_OPACITY);

            addCtrl(L"STATIC", L"圆角(0-12):", 0, 26, 134, 76, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 110, 130, 44, 24, IDC_EDIT_RADIUS);
            addCtrl(L"STATIC", L"色块间距(0-8):", 0, 166, 134, 94, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 274, 130, 44, 24, IDC_EDIT_SEG_GAP);

            addCtrl(L"BUTTON", L"显示空间条外边框", BS_AUTOCHECKBOX, 26, 164, 150, 22, IDC_CHK_SHOW_BORDER);

            addCtrl(L"STATIC", L"无目录标题:", 0, 26, 188, 76, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 104, 185, 254, 23, IDC_EDIT_IDLE_TITLE);

            // 左栏中：中英文字体独立自定义 & 文字栏宽度
            addCtrl(L"BUTTON", L"中英文字体与文字栏宽度", BS_GROUPBOX, 14, 224, 356, 158, 0);

            addCtrl(L"STATIC", L"中文字体:", 0, 26, 250, 66, 20, 0);
            HWND cbCn = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, 96, 246, 190, 140, IDC_COMBO_FONT_CN);
            const wchar_t* kCnFonts[] = { L"Microsoft YaHei UI", L"SimHei", L"SimSun", L"DengXian", L"KaiTi", L"FangSong" };
            for (const auto* f : kCnFonts) SendMessageW(cbCn, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
            addCtrl(L"BUTTON", L"选择...", 0, 292, 245, 66, 25, IDC_BTN_PICK_FONT_CN);

            addCtrl(L"STATIC", L"英文字体:", 0, 26, 282, 66, 20, 0);
            HWND cbEn = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, 96, 278, 190, 140, IDC_COMBO_FONT_EN);
            const wchar_t* kEnFonts[] = { L"Segoe UI", L"Consolas", L"Arial", L"Calibri", L"Tahoma", L"Verdana" };
            for (const auto* f : kEnFonts) SendMessageW(cbEn, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
            addCtrl(L"BUTTON", L"选择...", 0, 292, 277, 66, 25, IDC_BTN_PICK_FONT_EN);

            addCtrl(L"STATIC", L"字号(7-18):", 0, 26, 314, 74, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 102, 310, 44, 24, IDC_EDIT_FONT_SIZE);

            addCtrl(L"STATIC", L"文字栏宽:", 0, 26, 346, 66, 20, 0);
            HWND cbLbl = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 96, 342, 166, 90, IDC_COMBO_LABEL_MODE);
            SendMessageW(cbLbl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"随字体内容自动伸缩"));
            SendMessageW(cbLbl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"固定宽度"));
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 270, 342, 58, 24, IDC_EDIT_LABEL_WIDTH);
            addCtrl(L"STATIC", L"px", 0, 332, 346, 22, 20, 0);

            // 左栏下：精简后的底部吸附位置
            addCtrl(L"BUTTON", L"窗口底部吸附方式", BS_GROUPBOX, 14, 390, 356, 66, 0);
            addCtrl(L"STATIC", L"吸附模式:", 0, 26, 418, 66, 20, 0);
            HWND cbDock = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 96, 414, 262, 90, IDC_COMBO_BOTTOM_DOCK);
            SendMessageW(cbDock, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"窗口底部内嵌重叠 (贴在窗口底部内侧)"));
            SendMessageW(cbDock, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"窗口底部外侧贴靠 (贴在窗口底部外侧)"));

            // ==================== 右栏：属性拖拽排序 & 程序/托盘图标 ====================
            addCtrl(L"BUTTON", L"单击选中属性模式（勾选并上下拖拽调整顺序）", BS_GROUPBOX, 382, 10, 360, 222, 0);

            addCtrl(L"BUTTON", L"单击选中【具体文件】切换属性模式", BS_AUTOCHECKBOX, 396, 32, 330, 22, IDC_CHK_FILE_INFO);
            addCtrl(L"BUTTON", L"单击选中【文件夹】切换属性模式",   BS_AUTOCHECKBOX, 396, 56, 330, 22, IDC_CHK_FOLDER_INFO);
            addCtrl(L"STATIC", L"按住鼠标左键上下拖拽条目即可调整显示顺序:", 0, 396, 82, 330, 18, 0);

            HWND hList = CreateWindowExW(
                WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                396, 102, 332, 120, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LIST_PROP_ORDER)),
                g_app.hInstance, nullptr
            );
            SendMessageW(hList, WM_SETFONT, reinterpret_cast<WPARAM>(hFont), TRUE);
            ListView_SetExtendedListViewStyle(hList, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
            LVCOLUMNW col{};
            col.mask = LVCF_WIDTH;
            col.cx   = 308;
            ListView_InsertColumn(hList, 0, &col);

            // 右栏下：自定义程序图标 & 各状态托盘图标
            addCtrl(L"BUTTON", L"自定义程序图标与托盘状态图标 (.ico/.png/.bmp)", BS_GROUPBOX, 382, 240, 360, 216, 0);

            struct IconRow { const wchar_t* label; int editId; int btnId; int y; };
            const IconRow rows[6] = {
                { L"设置程序:", IDC_EDIT_ICON_APP,    IDC_BTN_BROWSE_APP,    264 },
                { L"托盘活跃:", IDC_EDIT_ICON_ACTIVE, IDC_BTN_BROWSE_ACTIVE, 295 },
                { L"托盘扫描:", IDC_EDIT_ICON_SCAN,   IDC_BTN_BROWSE_SCAN,   326 },
                { L"托盘空闲:", IDC_EDIT_ICON_IDLE,   IDC_BTN_BROWSE_IDLE,   357 },
                { L"托盘属性:", IDC_EDIT_ICON_PROP,   IDC_BTN_BROWSE_PROP,   388 },
                { L"托盘异常:", IDC_EDIT_ICON_ERROR,  IDC_BTN_BROWSE_ERROR,  419 },
            };
            for (const auto& r : rows) {
                addCtrl(L"STATIC", r.label, 0, 396, r.y + 3, 64, 20, 0);
                addCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 462, r.y, 208, 24, r.editId);
                addCtrl(L"BUTTON", L"浏览...", 0, 676, r.y - 1, 54, 26, r.btnId);
            }

            // ==================== 底部操作栏 ====================
            addCtrl(L"BUTTON", L"保存并立即生效", BS_DEFPUSHBUTTON, 14, 468, 136, 34, IDC_BTN_SAVE);
            addCtrl(L"BUTTON", L"恢复默认设置",   0, 164, 468, 120, 34, IDC_BTN_RESET);
            addCtrl(L"BUTTON", L"立即生成诊断报告并打开日志目录", 0, 512, 468, 230, 34, IDC_BTN_OPEN_LOGS);

            PopulateSettingsControls(hwnd, cur);
            return 0;
        }

        case WM_NOTIFY: {
            auto* nmhdr = reinterpret_cast<NMHDR*>(lParam);
            if (nmhdr && nmhdr->idFrom == IDC_LIST_PROP_ORDER && nmhdr->code == LVN_BEGINDRAG) {
                auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                g_app.dragPropIndex = nmlv->iItem;
                SetCapture(hwnd);
                SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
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
            }
            return 0;
        }

        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            if (g_app.dragPropIndex >= 0) {
                g_app.dragPropIndex = -1;
                if (msg == WM_LBUTTONUP) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            }
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_BTN_PICK_BG_COLOR) {
                if (PickColorDialog(hwnd, g_app.editBgColor)) {
                    SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_SETCURSEL, 3, 0);
                }
            } else if (id == IDC_BTN_PICK_TXT_COLOR) {
                if (PickColorDialog(hwnd, g_app.editTextColor)) {
                    SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_SETCURSEL, 3, 0);
                }
            } else if (id == IDC_BTN_PICK_FONT_CN || id == IDC_BTN_PICK_FONT_EN) {
                int targetCombo = (id == IDC_BTN_PICK_FONT_CN) ? IDC_COMBO_FONT_CN : IDC_COMBO_FONT_EN;
                wchar_t fBuf[128] = {};
                GetDlgItemTextW(hwnd, targetCombo, fBuf, ARRAYSIZE(fBuf));
                std::wstring fName = fBuf[0] ? fBuf : L"Microsoft YaHei UI";
                int fSize = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, nullptr, FALSE)), 7, 18);
                if (PickFontDialog(hwnd, fName, fSize)) {
                    SetDlgItemTextW(hwnd, targetCombo, fName.c_str());
                    SetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, fSize, FALSE);
                }
            } else if (id >= IDC_BTN_BROWSE_APP && id <= IDC_BTN_BROWSE_ERROR) {
                int editId = IDC_EDIT_ICON_APP + (id - IDC_BTN_BROWSE_APP);
                std::wstring picked;
                if (BrowseIconFile(hwnd, picked)) {
                    SetDlgItemTextW(hwnd, editId, picked.c_str());
                }
            } else if (id == IDC_BTN_SAVE) {
                UserSettings s{};
                auto getText = [&](int cid) -> std::wstring {
                    wchar_t b[512] = {};
                    GetDlgItemTextW(hwnd, cid, b, ARRAYSIZE(b));
                    return b;
                };
                s.customIdleTitle = getText(IDC_EDIT_IDLE_TITLE);

                s.fontNameCN = getText(IDC_COMBO_FONT_CN);
                s.fontNameEN = getText(IDC_COMBO_FONT_EN);
                if (s.fontNameCN.empty()) s.fontNameCN = L"Microsoft YaHei UI";
                if (s.fontNameEN.empty()) s.fontNameEN = L"Segoe UI";
                s.fontSize = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, nullptr, FALSE)), 7, 18);

                s.barStyle        = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_BAR_STYLE, CB_GETCURSEL, 0, 0)), 0, 3);
                s.barBgMode       = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_BG_MODE, CB_GETCURSEL, 0, 0)), 0, 3);
                s.customBgColor   = g_app.editBgColor;
                s.customTextColor = g_app.editTextColor;
                s.colorTheme      = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_GETCURSEL, 0, 0)), 0, 3);
                s.barHeight       = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, nullptr, FALSE)), 28, 64);
                s.barOpacity      = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_OPACITY, nullptr, FALSE)), 140, 255);
                s.cornerRadius    = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_RADIUS, nullptr, FALSE)), 0, 12);
                s.segmentGap      = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_SEG_GAP, nullptr, FALSE)), 0, 8);
                s.showBorder      = (IsDlgButtonChecked(hwnd, IDC_CHK_SHOW_BORDER) == BST_CHECKED);
                s.labelWidthMode  = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_LABEL_MODE, CB_GETCURSEL, 0, 0)), 0, 1);
                s.labelMaxWidth   = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_LABEL_WIDTH, nullptr, FALSE)), 140, 700);

                s.bottomDockMode  = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_BOTTOM_DOCK, CB_GETCURSEL, 0, 0)), 0, 1);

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

                {
                    std::unique_lock lock(g_app.settingsMutex);
                    g_app.settings = s;
                }
                SaveUserSettings(s);
                g_app.iconManager.Reload(s);
                ApplyAppWindowIcons();
                RefreshTrayIconForState(ComputeCurrentVisualState(s, g_app.uiData), true);
                ApplyBarOpacity();
                SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
                PushDiagEvent(L"用户保存并应用了 v1.5 个性化设置");
                if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);

                MessageBoxW(hwnd, L"设置已保存并立即生效！", L"FolderSizeBar v1.5", MB_OK | MB_ICONINFORMATION);
                DestroyWindow(hwnd);
            } else if (id == IDC_BTN_RESET) {
                UserSettings def{};
                PopulateSettingsControls(hwnd, def);
            } else if (id == IDC_BTN_OPEN_LOGS) {
                WriteDiagnosticReport(L"ManualDiag");
                std::wstring dir = GetLogsDir();
                ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return 0;
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            g_app.dragPropIndex = -1;
            g_app.hwndSettings  = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void OpenSettingsWindow() {
    if (g_app.hwndSettings && IsWindow(g_app.hwndSettings)) {
        SetForegroundWindow(g_app.hwndSettings);
        return;
    }

    static bool clsRegistered = false;
    if (!clsRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = g_app.hInstance;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"FolderSizeBarSettingsClassV15";
        RegisterClassExW(&wc);
        clsRegistered = true;
    }

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int winW = 772, winH = 556;
    g_app.hwndSettings = CreateWindowExW(
        WS_EX_TOPMOST,
        L"FolderSizeBarSettingsClassV15",
        L"FolderSizeBar v1.5 个性化设置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        (sw - winW) / 2, (sh - winH) / 2, winW, winH,
        nullptr, nullptr, g_app.hInstance, nullptr
    );
    ApplyAppWindowIcons();
    ShowWindow(g_app.hwndSettings, SW_SHOW);
    UpdateWindow(g_app.hwndSettings);
}

// ----------------------------------------------------------------------------
// 主窗口过程
// ----------------------------------------------------------------------------
LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_TIMER:
            if (wParam == kTimerTabWatchId) {
                CheckActiveExplorerAndTabOnUiThread();
            } else if (wParam == kTimerHeartbeatId) {
                g_app.lastUiHeartbeatMs.store(GetTickCount64());
            }
            return 0;

        case WM_APP_DATA_READY: {
            {
                std::lock_guard lock(g_app.dataMutex);
                g_app.uiData = g_app.sharedData;
            }
            g_app.hoveredIdx = -2;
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
                        oss << seg.name << L"\n大小: " << FormatBytes(seg.size)
                            << L" (" << std::fixed << std::setprecision(1) << (seg.ratio * 100.0f) << L"%)";
                        if (seg.isDirectory && !seg.isOthers) oss << L"\n(单击直接打开此文件夹)";
                        tip = oss.str();
                        break;
                    }
                }
            }

            if (newHover != g_app.hoveredIdx) {
                g_app.hoveredIdx = newHover;
                UpdateNativeTooltip(tip);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (g_app.hoveredIdx != -2) {
                g_app.hoveredIdx = -2;
                UpdateNativeTooltip(L"");
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            for (const auto& seg : g_app.segments) {
                if (seg.rect.Contains(x, y) && seg.isDirectory && !seg.isOthers) {
                    ShellExecuteW(nullptr, L"open", seg.fullPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    break;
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
                            kMenuToggleBar, L"启用资源管理器空间图形条");
                AppendMenuW(menu, MF_STRING, kMenuSettings, L"个性化设置...");
                AppendMenuW(menu, MF_STRING, kMenuExportDiag, L"生成诊断报告并打开日志目录");
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, kMenuExit, L"退出 FolderSizeBar");
                SetForegroundWindow(hwnd);
                TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                OpenSettingsWindow();
            }
            return 0;

        case WM_COMMAND:
            if (LOWORD(wParam) == kMenuToggleBar) {
                g_app.barEnabled.store(!g_app.barEnabled.load());
                CheckActiveExplorerAndTabOnUiThread();
            } else if (LOWORD(wParam) == kMenuSettings) {
                OpenSettingsWindow();
            } else if (LOWORD(wParam) == kMenuExportDiag) {
                WriteDiagnosticReport(L"ManualDiag");
                ShellExecuteW(nullptr, L"open", GetLogsDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (LOWORD(wParam) == kMenuExit) {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerTabWatchId);
            KillTimer(hwnd, kTimerHeartbeatId);
            if (g_app.hookLocation)   UnhookWinEvent(g_app.hookLocation);
            if (g_app.hookForeground) UnhookWinEvent(g_app.hookForeground);
            if (g_app.hookTabSelect)  UnhookWinEvent(g_app.hookTabSelect);
            Shell_NotifyIconW(NIM_DELETE, &g_app.nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    g_app.startTickMs = GetTickCount64();

    SetUnhandledExceptionFilter(CrashExceptionHandler);
    std::set_terminate(AppTerminateHandler);
    _set_invalid_parameter_handler(AppInvalidParamHandler);
    _set_purecall_handler(AppPureCallHandler);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeBar_ConsumerApp_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_WIN95_CLASSES | ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);

    g_app.hInstance = hInstance;
    g_app.settings  = LoadUserSettings();
    PushDiagEvent(L"FolderSizeBar v1.5 启动");

    Gdiplus::GdiplusStartupInput gdipInput{};
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    g_app.iconManager.Reload(g_app.settings);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = BarWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"FolderSizeBarOverlayClass";
    RegisterClassExW(&wc);

    g_app.hwndBar = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED,
        wc.lpszClassName, L"FolderSizeBar",
        WS_POPUP,
        0, 0, 400, g_app.settings.barHeight,
        nullptr, nullptr, hInstance, nullptr
    );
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
    wcscpy_s(g_app.nid.szTip, L"FolderSizeBar v1.5 - 双击打开设置");
    Shell_NotifyIconW(NIM_ADD, &g_app.nid);

    g_app.wakeBgEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_app.running.store(true);
    g_app.lastUiHeartbeatMs.store(GetTickCount64());

    g_app.volumes.StartAll();
    g_app.dataThread     = std::thread(BackgroundDataLoop);
    g_app.watchdogThread = std::thread(WatchdogLoop);

    DWORD hookFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_app.hookLocation   = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, WinEventProc, 0, 0, hookFlags);
    g_app.hookForeground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, WinEventProc, 0, 0, hookFlags);
    g_app.hookTabSelect  = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_NAMECHANGE, nullptr, WinEventProc, 0, 0, hookFlags);

    SetTimer(g_app.hwndBar, kTimerTabWatchId, 250, nullptr);
    SetTimer(g_app.hwndBar, kTimerHeartbeatId, 500, nullptr);
    CheckActiveExplorerAndTabOnUiThread();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.running.store(false);
    if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
    if (g_app.dataThread.joinable())     g_app.dataThread.join();
    if (g_app.watchdogThread.joinable()) g_app.watchdogThread.join();
    g_app.volumes.StopAll();

    g_app.iconManager.Clear();

    if (g_app.wakeBgEvent) CloseHandle(g_app.wakeBgEvent);
    Gdiplus::GdiplusShutdown(gdipToken);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}