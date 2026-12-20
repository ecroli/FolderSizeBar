// ============================================================================
// FolderSizeBar 独立桌面版 v1.4
// ============================================================================
// v1.4 全面升级:
//   1. 可自定义单击选中「文件」或「文件夹」时是否切换为属性模式，并自由勾选
//      要显示的属性字段（大小、类型、修改时间、创建时间、系统属性、完整路径）
//   2. 空间条全部文字栏（含文件/目录属性徽章、左侧标题、悬停文字）按当前字体
//      实时测量自适应伸缩，同时支持「自动伸缩」或「固定宽度」自定义
//   3. 支持自定义程序字体与字号（内置常用字体下拉 + 系统字体选择对话框）
//   4. 支持自定义空间条吸附位置（顶部/底部）、与资源管理器窗口是否重叠
//      （内嵌重叠 / 外侧贴靠不重叠）、满屏/最大化策略及垂直偏移微调
//   5. 3 秒极速崩溃/卡顿详细诊断报告（SEH + terminate + 3秒UI心跳看门狗，
//      输出系统版本、模块偏移调用栈、最近20条运行事件、配置快照与 MiniDump）
//   6. 支持自定义 5 种运行状态图标（活跃/扫描/空闲/属性模式/异常），
//      同时作用于系统托盘图标与空间条左侧状态图标（支持 .ico/.png/.bmp）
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
constexpr int IDC_EDIT_HEIGHT        = 3003;
constexpr int IDC_EDIT_OPACITY       = 3004;
constexpr int IDC_EDIT_RADIUS        = 3005;
constexpr int IDC_COMBO_FONT         = 3006;
constexpr int IDC_EDIT_FONT_SIZE     = 3007;
constexpr int IDC_BTN_PICK_FONT      = 3008;
constexpr int IDC_COMBO_LABEL_MODE   = 3009;
constexpr int IDC_EDIT_LABEL_WIDTH   = 3010;

constexpr int IDC_COMBO_DOCK_POS     = 3011;
constexpr int IDC_COMBO_DOCK_OVERLAP = 3012;
constexpr int IDC_COMBO_MAX_BEHAVIOR = 3013;
constexpr int IDC_EDIT_OFFSET_Y      = 3014;

constexpr int IDC_CHK_FILE_INFO      = 3020;
constexpr int IDC_CHK_FOLDER_INFO    = 3021;
constexpr int IDC_CHK_PROP_SIZE      = 3022;
constexpr int IDC_CHK_PROP_TYPE      = 3023;
constexpr int IDC_CHK_PROP_MODIFIED  = 3024;
constexpr int IDC_CHK_PROP_CREATED   = 3025;
constexpr int IDC_CHK_PROP_ATTRS     = 3026;
constexpr int IDC_CHK_PROP_PATH      = 3027;

constexpr int IDC_EDIT_ICON_ACTIVE   = 3030;
constexpr int IDC_EDIT_ICON_SCAN     = 3031;
constexpr int IDC_EDIT_ICON_IDLE     = 3032;
constexpr int IDC_EDIT_ICON_PROP     = 3033;
constexpr int IDC_EDIT_ICON_ERROR    = 3034;
constexpr int IDC_BTN_BROWSE_ACTIVE  = 3040;
constexpr int IDC_BTN_BROWSE_SCAN    = 3041;
constexpr int IDC_BTN_BROWSE_IDLE    = 3042;
constexpr int IDC_BTN_BROWSE_PROP    = 3043;
constexpr int IDC_BTN_BROWSE_ERROR   = 3044;

constexpr int IDC_BTN_SAVE           = 3050;
constexpr int IDC_BTN_RESET          = 3051;
constexpr int IDC_BTN_OPEN_LOGS      = 3052;

// 运行状态枚举（用于动态切换托盘与空间条状态图标）
enum class AppVisualState : int {
    Active   = 0, // 正常吸附并显示目录空间条
    Scanning = 1, // 正在扫描 NTFS 索引
    Idle     = 2, // 空闲 / 未选中 NTFS 目录 / 已暂停
    FileProp = 3, // 单击选中文件或文件夹的属性模式
    Error    = 4  // 异常 / 发生过卡顿或错误
};

// ----------------------------------------------------------------------------
// 个性化配置结构 + INI 持久化
// ----------------------------------------------------------------------------
struct UserSettings {
    std::wstring customIdleTitle      = L"空间条 (仅支持本地 NTFS 盘)";
    std::wstring fontName             = L"Microsoft YaHei UI";
    int          fontSize             = 9;    // 7 ~ 18 pt
    int          barHeight            = 36;   // 28 ~ 64 px
    int          barOpacity           = 245;  // 140 ~ 255
    int          cornerRadius         = 4;    // 0 ~ 10 px
    int          colorTheme           = 0;    // 0=默认多彩, 1=柔和莫兰迪, 2=商务蓝橙, 3=科技霓虹

    int          labelWidthMode       = 0;    // 0=随字体内容自动伸缩, 1=固定宽度
    int          labelMaxWidth        = 420;  // 140 ~ 700 px

    int          dockPosition         = 0;    // 0=底部, 1=顶部
    int          dockOverlap          = 0;    // 0=内嵌重叠, 1=外侧贴靠不重叠
    int          maximizedBehavior    = 0;    // 0=跟随上述设置(防出界), 1=满屏强制内嵌重叠, 2=满屏贴靠工作区边缘
    int          dockOffsetY          = 0;    // -120 ~ 120 px

    bool         showSelectedFileInfo   = true;
    bool         showSelectedFolderInfo = false;
    bool         propShowSize           = true;
    bool         propShowType           = true;
    bool         propShowModified       = true;
    bool         propShowCreated        = false;
    bool         propShowAttrs          = true;
    bool         propShowPath           = false;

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

UserSettings LoadUserSettings() {
    UserSettings s{};
    std::wstring ini = GetIniPath();
    s.customIdleTitle        = ReadIniStr(L"General", L"CustomIdleTitle", s.customIdleTitle, ini);
    s.fontName               = ReadIniStr(L"Appearance", L"FontName", s.fontName, ini);
    if (s.fontName.empty()) s.fontName = L"Microsoft YaHei UI";
    s.fontSize               = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"FontSize", 9, ini.c_str())), 7, 18);
    s.barHeight              = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarHeight", 36, ini.c_str())), 28, 64);
    s.barOpacity             = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarOpacity", 245, ini.c_str())), 140, 255);
    s.cornerRadius           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"CornerRadius", 4, ini.c_str())), 0, 10);
    s.colorTheme             = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"ColorTheme", 0, ini.c_str())), 0, 3);
    s.labelWidthMode         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"LabelWidthMode", 0, ini.c_str())), 0, 1);
    s.labelMaxWidth          = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"LabelMaxWidth", 420, ini.c_str())), 140, 700);

    s.dockPosition           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Docking", L"DockPosition", 0, ini.c_str())), 0, 1);
    s.dockOverlap            = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Docking", L"DockOverlap", 0, ini.c_str())), 0, 1);
    s.maximizedBehavior      = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Docking", L"MaximizedBehavior", 0, ini.c_str())), 0, 2);
    s.dockOffsetY            = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Docking", L"DockOffsetY", 0, ini.c_str())), -120, 120);

    s.showSelectedFileInfo   = GetPrivateProfileIntW(L"FileProps", L"ShowSelectedFileInfo", 1, ini.c_str()) != 0;
    s.showSelectedFolderInfo = GetPrivateProfileIntW(L"FileProps", L"ShowSelectedFolderInfo", 0, ini.c_str()) != 0;
    s.propShowSize           = GetPrivateProfileIntW(L"FileProps", L"PropShowSize", 1, ini.c_str()) != 0;
    s.propShowType           = GetPrivateProfileIntW(L"FileProps", L"PropShowType", 1, ini.c_str()) != 0;
    s.propShowModified       = GetPrivateProfileIntW(L"FileProps", L"PropShowModified", 1, ini.c_str()) != 0;
    s.propShowCreated        = GetPrivateProfileIntW(L"FileProps", L"PropShowCreated", 0, ini.c_str()) != 0;
    s.propShowAttrs          = GetPrivateProfileIntW(L"FileProps", L"PropShowAttrs", 1, ini.c_str()) != 0;
    s.propShowPath           = GetPrivateProfileIntW(L"FileProps", L"PropShowPath", 0, ini.c_str()) != 0;

    s.iconPathActive         = ReadIniStr(L"Icons", L"Active", L"", ini);
    s.iconPathScanning       = ReadIniStr(L"Icons", L"Scanning", L"", ini);
    s.iconPathIdle           = ReadIniStr(L"Icons", L"Idle", L"", ini);
    s.iconPathFileProp       = ReadIniStr(L"Icons", L"FileProp", L"", ini);
    s.iconPathError          = ReadIniStr(L"Icons", L"Error", L"", ini);
    return s;
}

void SaveUserSettings(const UserSettings& s) {
    std::wstring ini = GetIniPath();
    WritePrivateProfileStringW(L"General", L"CustomIdleTitle", s.customIdleTitle.c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Appearance", L"FontName", s.fontName.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"FontSize", std::to_wstring(s.fontSize).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarHeight", std::to_wstring(s.barHeight).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarOpacity", std::to_wstring(s.barOpacity).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CornerRadius", std::to_wstring(s.cornerRadius).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"ColorTheme", std::to_wstring(s.colorTheme).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"LabelWidthMode", std::to_wstring(s.labelWidthMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"LabelMaxWidth", std::to_wstring(s.labelMaxWidth).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"Docking", L"DockPosition", std::to_wstring(s.dockPosition).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Docking", L"DockOverlap", std::to_wstring(s.dockOverlap).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Docking", L"MaximizedBehavior", std::to_wstring(s.maximizedBehavior).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Docking", L"DockOffsetY", std::to_wstring(s.dockOffsetY).c_str(), ini.c_str());

    WritePrivateProfileStringW(L"FileProps", L"ShowSelectedFileInfo", s.showSelectedFileInfo ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"ShowSelectedFolderInfo", s.showSelectedFolderInfo ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowSize", s.propShowSize ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowType", s.propShowType ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowModified", s.propShowModified ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowCreated", s.propShowCreated ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowAttrs", s.propShowAttrs ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"FileProps", L"PropShowPath", s.propShowPath ? L"1" : L"0", ini.c_str());

    WritePrivateProfileStringW(L"Icons", L"Active", s.iconPathActive.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Scanning", s.iconPathScanning.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Idle", s.iconPathIdle.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"FileProp", s.iconPathFileProp.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Icons", L"Error", s.iconPathError.c_str(), ini.c_str());
}

// ----------------------------------------------------------------------------
// 自定义状态图标缓存管理器（支持 .ico / .png / .bmp，自动回退内置矢量图标）
// ----------------------------------------------------------------------------
struct StateIconSlot {
    HICON                            trayIcon = nullptr;
    bool                             ownsIcon = false;
    std::shared_ptr<Gdiplus::Bitmap> barBitmap;
};

class StateIconManager {
public:
    void Reload(const UserSettings& s) {
        Clear();
        const std::wstring paths[5] = {
            s.iconPathActive, s.iconPathScanning, s.iconPathIdle, s.iconPathFileProp, s.iconPathError
        };
        for (int i = 0; i < 5; ++i) {
            LoadSlot(i, paths[i]);
        }
    }

    void Clear() {
        for (auto& slot : slots_) {
            if (slot.trayIcon && slot.ownsIcon) {
                DestroyIcon(slot.trayIcon);
            }
            slot.trayIcon = nullptr;
            slot.ownsIcon = false;
            slot.barBitmap.reset();
        }
    }

    HICON GetTrayIcon(AppVisualState st) const {
        int idx = std::clamp(static_cast<int>(st), 0, 4);
        if (slots_[idx].trayIcon) return slots_[idx].trayIcon;
        // 内置托盘默认图标回退
        switch (st) {
            case AppVisualState::Error:    return LoadIconW(nullptr, IDI_ERROR);
            case AppVisualState::Scanning: return LoadIconW(nullptr, IDI_INFORMATION);
            default:                       return LoadIconW(nullptr, IDI_APPLICATION);
        }
    }

    std::shared_ptr<Gdiplus::Bitmap> GetBarBitmap(AppVisualState st) const {
        int idx = std::clamp(static_cast<int>(st), 0, 4);
        return slots_[idx].barBitmap;
    }

private:
    void LoadSlot(int idx, const std::wstring& path) {
        if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return;

        // 1. 尝试直接加载 .ico 作为 HICON
        HICON hIco = static_cast<HICON>(LoadImageW(
            nullptr, path.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
        if (hIco) {
            slots_[idx].trayIcon = hIco;
            slots_[idx].ownsIcon = true;
            std::shared_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromHICON(hIco));
            if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
                slots_[idx].barBitmap = std::move(bmp);
            }
            return;
        }

        // 2. 尝试通过 GDI+ 加载 .png / .bmp / .jpg
        std::shared_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromFile(path.c_str()));
        if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
            slots_[idx].barBitmap = bmp;
            HICON hFromBmp = nullptr;
            if (bmp->GetHICON(&hFromBmp) == Gdiplus::Ok && hFromBmp) {
                slots_[idx].trayIcon = hFromBmp;
                slots_[idx].ownsIcon = true;
            }
        }
    }

    StateIconSlot slots_[5];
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

// 后台线程：精准获取活动标签路径 + 当前选中的单个文件/文件夹属性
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
    int                                    queryState   = 2; // 0=OK, 1=Scanning, 2=Unsupported/Idle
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
    int                   hoveredIdx      = -2; // -2=无, -1=左侧标签, >=0=色块索引

    HWINEVENTHOOK         hookLocation    = nullptr;
    HWINEVENTHOOK         hookForeground  = nullptr;
    HWINEVENTHOOK         hookTabSelect   = nullptr;
};

static AppState g_app;

void PushDiagEvent(const std::wstring& msg) {
    if (!g_app.eventLogMutex.try_lock()) return;
    g_app.recentEvents.push_back(L"[" + GetTimestampReadable() + L"] " + msg);
    if (g_app.recentEvents.size() > 25) {
        g_app.recentEvents.pop_front();
    }
    g_app.eventLogMutex.unlock();
}

// ----------------------------------------------------------------------------
// 3 秒极速详细诊断与崩溃/卡顿报告生成器
// ----------------------------------------------------------------------------
const wchar_t* ExceptionCodeToName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:         return L"ACCESS_VIOLATION (内存访问冲突)";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return L"ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_DATATYPE_MISALIGNMENT:    return L"DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return L"FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return L"ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR:            return L"IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return L"INT_DIVIDE_BY_ZERO";
        case EXCEPTION_STACK_OVERFLOW:           return L"STACK_OVERFLOW (栈溢出)";
        case 0xE06D7363:                         return L"C++ Unhandled Exception (MSVC)";
        default:                                 return L"Unknown Exception";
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
        ofs << L"FolderSizeBar v1.4 详细错误与运行诊断报告\n";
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
        ofs << L"字体: " << cfgSnap.fontName << L" (" << cfgSnap.fontSize << L"pt)"
            << L" | 高度: " << cfgSnap.barHeight << L"px | 透明度: " << cfgSnap.barOpacity
            << L" | 吸附位置: " << (cfgSnap.dockPosition == 0 ? L"底部" : L"顶部")
            << L" | 重叠模式: " << (cfgSnap.dockOverlap == 0 ? L"内嵌重叠" : L"外侧不重叠")
            << L" | 满屏策略: " << cfgSnap.maximizedBehavior
            << L" | 垂直偏移: " << cfgSnap.dockOffsetY << L"px\n\n";

        ofs << L"[当前线程调用栈 (Stack Backtrace)]\n";
        void* frames[24] = {};
        USHORT captured = CaptureStackBackTrace(0, 24, frames, nullptr);
        for (USHORT i = 0; i < captured; ++i) {
            ofs << L"  #" << std::setw(2) << i << L" " << DescribeModuleAddress(frames[i]) << L"\n";
        }
        ofs << L"\n[最近运行事件日志]\n";
        if (g_app.eventLogMutex.try_lock()) {
            for (const auto& ev : g_app.recentEvents) {
                ofs << L"  " << ev << L"\n";
            }
            g_app.eventLogMutex.unlock();
        } else {
            ofs << L"  (事件日志锁被占用)\n";
        }
        ofs.close();
    }
    return filePath;
}

LONG WINAPI CrashExceptionHandler(EXCEPTION_POINTERS* ep) {
    g_app.hasRecentError.store(true);
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;

    // 第一时间立即落盘详细文本报告（毫秒级完成，确保 3 秒内完整产出）
    WriteDiagnosticReport(L"CrashReport", code, addr);

    // 同步尝试动态生成 MiniDump (.dmp)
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
                pDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, 0 /* MiniDumpNormal */, &mei, nullptr, nullptr);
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

// UI 心跳看门狗：UI 线程连续卡顿超过 3 秒立即自动输出详细 HangReport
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
// 状态计算与托盘图标同步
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

void RefreshTrayIconForState(AppVisualState st, bool forceUpdate = false) {
    if (!g_app.hwndBar) return;
    if (!forceUpdate && st == g_app.currentVisual) return;
    g_app.currentVisual = st;
    g_app.nid.hIcon = g_app.iconManager.GetTrayIcon(st);
    const wchar_t* stateTip = L"FolderSizeBar v1.4";
    switch (st) {
        case AppVisualState::Active:   stateTip = L"FolderSizeBar v1.4 - 空间条活跃"; break;
        case AppVisualState::Scanning: stateTip = L"FolderSizeBar v1.4 - 正在扫描索引"; break;
        case AppVisualState::Idle:     stateTip = L"FolderSizeBar v1.4 - 空闲"; break;
        case AppVisualState::FileProp: stateTip = L"FolderSizeBar v1.4 - 属性模式"; break;
        case AppVisualState::Error:    stateTip = L"FolderSizeBar v1.4 - 已生成诊断日志"; break;
    }
    wcscpy_s(g_app.nid.szTip, stateTip);
    Shell_NotifyIconW(NIM_MODIFY, &g_app.nid);
}

// ----------------------------------------------------------------------------
// UI 线程：零延迟同步、自定义吸附位置/重叠与实时缩放重绘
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

    UserSettings cfg{};
    {
        std::shared_lock lock(g_app.settingsMutex);
        cfg = g_app.settings;
    }
    int barH = cfg.barHeight;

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
        // 最大化窗口有时略超出工作区边框，裁剪至工作区避免越界
        refRc.left   = std::max(expRc.left, workRc.left);
        refRc.right  = std::min(expRc.right, workRc.right);
        refRc.top    = std::max(expRc.top, workRc.top);
        refRc.bottom = std::min(expRc.bottom, workRc.bottom);
    }

    int barW = std::max(280, static_cast<int>(refRc.right - refRc.left) - 2);
    int left = refRc.left + 1;
    int top  = 0;

    bool insideOverlap = (cfg.dockOverlap == 0);
    if (isMax && cfg.maximizedBehavior == 1) {
        insideOverlap = true;
    }

    if (isMax && cfg.maximizedBehavior == 2) {
        top = (cfg.dockPosition == 0) ? (workRc.bottom - barH) : workRc.top;
    } else if (cfg.dockPosition == 0) {
        // 底部吸附
        top = insideOverlap ? (refRc.bottom - barH - 1) : (refRc.bottom + 1);
    } else {
        // 顶部吸附
        top = insideOverlap ? (refRc.top + 1) : (refRc.top - barH - 1);
    }

    top += cfg.dockOffsetY;

    // 防止在满屏或贴边状态下跑出屏幕工作区外导致看不见
    if (top < workRc.top) top = workRc.top;
    if (top + barH > workRc.bottom) top = std::max(workRc.top, workRc.bottom - barH);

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

        // 若选中了文件夹并启用了文件夹属性模式，利用 MFT 引擎补充实时总大小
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
// 主题配色、圆角与状态图标绘制辅助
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

void FillRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& rc, float radius, const Gdiplus::Brush& brush) {
    if (radius <= 0.5f || rc.Width < radius * 2.0f || rc.Height < radius * 2.0f) {
        g.FillRectangle(&brush, rc);
        return;
    }
    float d = radius * 2.0f;
    Gdiplus::GraphicsPath path;
    path.AddArc(rc.X, rc.Y, d, d, 180, 90);
    path.AddArc(rc.X + rc.Width - d, rc.Y, d, d, 270, 90);
    path.AddArc(rc.X + rc.Width - d, rc.Y + rc.Height - d, d, d, 0, 90);
    path.AddArc(rc.X, rc.Y + rc.Height - d, d, d, 90, 90);
    path.CloseFigure();
    g.FillPath(&brush, &path);
}

void DrawStateIcon(Gdiplus::Graphics& g, AppVisualState st, const Gdiplus::RectF& rc) {
    auto bmp = g_app.iconManager.GetBarBitmap(st);
    if (bmp) {
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.DrawImage(bmp.get(), rc);
        return;
    }

    // 内置不同状态矢量图标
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

    // 图标内部白色符号区分状态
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

    bool isDark = IsSystemDarkMode();
    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::Color bgColor     = isDark ? Gdiplus::Color(255, 32, 32, 32)    : Gdiplus::Color(255, 243, 243, 243);
    Gdiplus::Color borderColor = isDark ? Gdiplus::Color(255, 58, 58, 58)    : Gdiplus::Color(255, 218, 218, 218);
    Gdiplus::Color textColor   = isDark ? Gdiplus::Color(255, 238, 238, 238) : Gdiplus::Color(255, 30, 30, 30);
    Gdiplus::Color subTextCol  = isDark ? Gdiplus::Color(255, 180, 185, 195) : Gdiplus::Color(255, 90, 95, 105);

    g.Clear(bgColor);
    Gdiplus::Pen borderPen(borderColor, 1.0f);
    g.DrawLine(&borderPen, 0, 0, w, 0);

    // 创建自定义字体（若系统无该字体自动回退到 Microsoft YaHei UI）
    std::unique_ptr<Gdiplus::FontFamily> fontFamily = std::make_unique<Gdiplus::FontFamily>(cfg.fontName.c_str());
    if (fontFamily->GetLastStatus() != Gdiplus::Ok) {
        fontFamily = std::make_unique<Gdiplus::FontFamily>(L"Microsoft YaHei UI");
    }
    if (fontFamily->GetLastStatus() != Gdiplus::Ok) {
        fontFamily.reset(Gdiplus::FontFamily::GenericSansSerif()->Clone());
    }

    float titlePt = static_cast<float>(cfg.fontSize);
    float segPt   = std::max(7.0f, titlePt - 0.5f);
    Gdiplus::Font titleFont(fontFamily.get(), titlePt, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font segFont(fontFamily.get(), segPt, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush subBrush(subTextCol);
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));

    Gdiplus::StringFormat sf;
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    g_app.segments.clear();

    // 左侧状态图标区域（随高度自适应）
    float iconSize = std::clamp(static_cast<float>(h) - 14.0f, 14.0f, 24.0f);
    Gdiplus::RectF iconRc(10.0f, (static_cast<float>(h) - iconSize) * 0.5f, iconSize, iconSize);
    DrawStateIcon(g, visState, iconRc);
    float contentStartX = iconRc.GetRight() + 8.0f;

    // ------------------------------------------------------------------------
    // 模式 A：选中文件或文件夹 -> 自定义属性详情模式（徽章与文字栏均随字体自适应）
    // ------------------------------------------------------------------------
    bool usePropMode = data.selectedItem.valid &&
                       ((!data.selectedItem.isDirectory && cfg.showSelectedFileInfo) ||
                        (data.selectedItem.isDirectory && cfg.showSelectedFolderInfo));
    if (usePropMode) {
        const auto& item = data.selectedItem;
        std::wstring badgeText = item.isDirectory ? L"目录属性" : L"文件属性";

        Gdiplus::RectF badgeMeasured{};
        g.MeasureString(badgeText.c_str(), -1, &segFont, Gdiplus::PointF(0, 0), &sf, &badgeMeasured);
        float badgeW = std::clamp(badgeMeasured.Width + 16.0f, 52.0f, 160.0f);
        float badgeH = std::clamp(badgeMeasured.Height + 6.0f, 18.0f, static_cast<float>(std::max(18, h - 8)));
        Gdiplus::RectF badgeRc(contentStartX, (static_cast<float>(h) - badgeH) * 0.5f, badgeW, badgeH);

        Gdiplus::SolidBrush badgeBrush(item.isDirectory
            ? (isDark ? Gdiplus::Color(235, 62, 180, 137) : Gdiplus::Color(235, 16, 137, 62))
            : (isDark ? Gdiplus::Color(235, 56, 152, 236) : Gdiplus::Color(235, 0, 120, 212)));
        FillRoundedRect(g, badgeRc, static_cast<float>(cfg.cornerRadius), badgeBrush);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        g.DrawString(badgeText.c_str(), -1, &segFont, badgeRc, &sfCenter, &whiteBrush);

        std::wostringstream info;
        info << item.itemName;
        if (cfg.propShowSize) {
            if (item.sizeKnown) {
                info << L"  |  大小: " << FormatBytes(item.itemSize);
                if (!item.isDirectory) info << L" (" << item.itemSize << L" B)";
            } else {
                info << L"  |  大小: (非NTFS或索引中)";
            }
        }
        if (cfg.propShowType)     info << L"  |  类型: " << item.typeName;
        if (cfg.propShowModified) info << L"  |  修改: " << item.modifiedTime;
        if (cfg.propShowCreated)  info << L"  |  创建: " << item.createdTime;
        if (cfg.propShowAttrs)    info << L"  |  属性: " << item.attrFlags;
        if (cfg.propShowPath)     info << L"  |  路径: " << item.fullPath;

        std::wstring infoStr = info.str();
        float textX = badgeRc.GetRight() + 8.0f;
        float textW = std::max(80.0f, static_cast<float>(w) - textX - 10.0f);
        g_app.leftLabelRect = Gdiplus::RectF(textX, 0.0f, textW, static_cast<float>(h));
        g_app.leftFullTooltip = item.fullPath + L"\n" + infoStr;
        g.DrawString(infoStr.c_str(), -1, &titleFont, g_app.leftLabelRect, &sf, &textBrush);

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

    // 左侧文字栏宽度：支持「随字体内容自适应伸缩」或「用户固定宽度」
    Gdiplus::RectF measured{};
    g.MeasureString(leftLabel.c_str(), -1, &titleFont, Gdiplus::PointF(0, 0), &sf, &measured);
    float availTotalW = std::max(120.0f, static_cast<float>(w) - contentStartX - 10.0f);
    float labelW = availTotalW;
    if (data.queryState == 0) {
        float userCap = static_cast<float>(cfg.labelMaxWidth);
        float hardCap = std::min(userCap, availTotalW * 0.58f);
        if (cfg.labelWidthMode == 1) {
            // 固定宽度模式
            labelW = std::clamp(userCap, 120.0f, std::max(120.0f, availTotalW - 80.0f));
        } else {
            // 随字体与内容自动伸缩模式
            labelW = std::clamp(measured.Width + 14.0f, 140.0f, std::max(140.0f, hardCap));
        }
    }

    g_app.leftLabelRect = Gdiplus::RectF(contentStartX, 0.0f, labelW, static_cast<float>(h));
    g.DrawString(leftLabel.c_str(), -1, &titleFont, g_app.leftLabelRect, &sf,
                 data.queryState == 2 ? &subBrush : &textBrush);

    // 右侧彩色分段空间条
    if (data.queryState == 0 && data.dirTotalSize > 0 && !data.entries.empty()) {
        const float leftMargin  = contentStartX + labelW + 8.0f;
        const float rightMargin = 10.0f;
        const float barTop      = 6.0f;
        const float barHeight   = static_cast<float>(std::max(16, h - 12));
        const float availWidth  = static_cast<float>(w) - leftMargin - rightMargin;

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
                seg.rect = Gdiplus::RectF(cursorX, barTop, std::max(2.0f, segW - 2.0f), barHeight);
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
        Gdiplus::SolidBrush segBrush(seg.color);
        FillRoundedRect(g, seg.rect, rad, segBrush);

        if (static_cast<int>(i) == g_app.hoveredIdx) {
            Gdiplus::Pen hiPen(Gdiplus::Color(255, 255, 255, 255), 1.5f);
            g.DrawRectangle(&hiPen, seg.rect);
        }

        if (seg.rect.Width >= 56.0f) {
            std::wostringstream oss;
            oss << seg.name << L" " << static_cast<int>(seg.ratio * 100.0f + 0.5f) << L"%";
            Gdiplus::RectF txtRc(seg.rect.X + 4.0f, seg.rect.Y, seg.rect.Width - 8.0f, seg.rect.Height);
            g.DrawString(oss.str().c_str(), -1, &segFont, txtRc, &sf, &whiteBrush);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

// ----------------------------------------------------------------------------
// 辅助对话框：选择字体 / 选择自定义图标文件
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

// ----------------------------------------------------------------------------
// 个性化设置窗口 (双栏分区 Win32 原生对话框，涵盖全部 6 项自定义能力)
// ----------------------------------------------------------------------------
void PopulateSettingsControls(HWND hwnd, const UserSettings& cur) {
    SetDlgItemTextW(hwnd, IDC_EDIT_IDLE_TITLE, cur.customIdleTitle.c_str());
    SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_SETCURSEL, cur.colorTheme, 0);
    SetDlgItemTextW(hwnd, IDC_COMBO_FONT, cur.fontName.c_str());
    SetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, cur.fontSize, FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, cur.barHeight, FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_OPACITY, cur.barOpacity, FALSE);
    SetDlgItemInt(hwnd, IDC_EDIT_RADIUS, cur.cornerRadius, FALSE);
    SendDlgItemMessageW(hwnd, IDC_COMBO_LABEL_MODE, CB_SETCURSEL, cur.labelWidthMode, 0);
    SetDlgItemInt(hwnd, IDC_EDIT_LABEL_WIDTH, cur.labelMaxWidth, FALSE);

    SendDlgItemMessageW(hwnd, IDC_COMBO_DOCK_POS, CB_SETCURSEL, cur.dockPosition, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_DOCK_OVERLAP, CB_SETCURSEL, cur.dockOverlap, 0);
    SendDlgItemMessageW(hwnd, IDC_COMBO_MAX_BEHAVIOR, CB_SETCURSEL, cur.maximizedBehavior, 0);
    SetDlgItemInt(hwnd, IDC_EDIT_OFFSET_Y, static_cast<UINT>(cur.dockOffsetY), TRUE);

    CheckDlgButton(hwnd, IDC_CHK_FILE_INFO,     cur.showSelectedFileInfo   ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_FOLDER_INFO,   cur.showSelectedFolderInfo ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PROP_SIZE,     cur.propShowSize           ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PROP_TYPE,     cur.propShowType           ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PROP_MODIFIED, cur.propShowModified       ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PROP_CREATED,  cur.propShowCreated        ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PROP_ATTRS,    cur.propShowAttrs          ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_CHK_PROP_PATH,     cur.propShowPath           ? BST_CHECKED : BST_UNCHECKED);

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

            // ==================== 左栏：外观、字体与吸附 ====================
            addCtrl(L"BUTTON", L"外观、字体与文字栏宽度", BS_GROUPBOX, 14, 10, 344, 224, 0);

            addCtrl(L"STATIC", L"配色主题:", 0, 26, 36, 70, 20, 0);
            HWND cbTheme = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 100, 32, 244, 120, IDC_COMBO_THEME);
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"默认多彩 (自适应深浅色)"));
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"柔和莫兰迪"));
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"商务蓝橙"));
            SendMessageW(cbTheme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"科技霓虹"));

            addCtrl(L"STATIC", L"程序字体:", 0, 26, 68, 70, 20, 0);
            HWND cbFont = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, 100, 64, 168, 160, IDC_COMBO_FONT);
            const wchar_t* kFonts[] = { L"Microsoft YaHei UI", L"Segoe UI", L"SimSun", L"SimHei", L"DengXian", L"KaiTi", L"Consolas" };
            for (const auto* f : kFonts) SendMessageW(cbFont, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));
            addCtrl(L"BUTTON", L"选择...", 0, 274, 63, 70, 25, IDC_BTN_PICK_FONT);

            addCtrl(L"STATIC", L"字号(7-18):", 0, 26, 100, 74, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 100, 96, 46, 24, IDC_EDIT_FONT_SIZE);
            addCtrl(L"STATIC", L"高度(28-64):", 0, 158, 100, 82, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 242, 96, 46, 24, IDC_EDIT_HEIGHT);

            addCtrl(L"STATIC", L"透明(140-255):", 0, 26, 132, 96, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 122, 128, 46, 24, IDC_EDIT_OPACITY);
            addCtrl(L"STATIC", L"圆角(0-10):", 0, 182, 132, 74, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 258, 128, 46, 24, IDC_EDIT_RADIUS);

            addCtrl(L"STATIC", L"文字栏宽:", 0, 26, 164, 70, 20, 0);
            HWND cbLblMode = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 100, 160, 150, 90, IDC_COMBO_LABEL_MODE);
            SendMessageW(cbLblMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"随字体自动伸缩"));
            SendMessageW(cbLblMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"固定宽度"));
            addCtrl(L"EDIT", L"", WS_BORDER | ES_NUMBER, 258, 160, 56, 24, IDC_EDIT_LABEL_WIDTH);
            addCtrl(L"STATIC", L"px", 0, 318, 164, 24, 20, 0);

            addCtrl(L"STATIC", L"无目录标题:", 0, 26, 198, 76, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 104, 194, 240, 24, IDC_EDIT_IDLE_TITLE);

            // 左栏下：吸附位置与重叠策略
            addCtrl(L"BUTTON", L"资源管理器吸附位置与重叠 (含满屏策略)", BS_GROUPBOX, 14, 242, 344, 166, 0);

            addCtrl(L"STATIC", L"吸附位置:", 0, 26, 268, 70, 20, 0);
            HWND cbPos = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 100, 264, 244, 90, IDC_COMBO_DOCK_POS);
            SendMessageW(cbPos, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"资源管理器底部"));
            SendMessageW(cbPos, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"资源管理器顶部"));

            addCtrl(L"STATIC", L"窗口重叠:", 0, 26, 302, 70, 20, 0);
            HWND cbOvl = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 100, 298, 244, 90, IDC_COMBO_DOCK_OVERLAP);
            SendMessageW(cbOvl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"内嵌重叠 (贴在窗口内部边缘)"));
            SendMessageW(cbOvl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"外侧贴靠 (与窗口不重叠)"));

            addCtrl(L"STATIC", L"满屏策略:", 0, 26, 336, 70, 20, 0);
            HWND cbMax = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 100, 332, 244, 110, IDC_COMBO_MAX_BEHAVIOR);
            SendMessageW(cbMax, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跟随上述设置 (自动防出界)"));
            SendMessageW(cbMax, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"满屏时强制内嵌重叠"));
            SendMessageW(cbMax, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"满屏时贴靠屏幕工作区边缘"));

            addCtrl(L"STATIC", L"垂直偏移 (-120 ~ 120 px):", 0, 26, 370, 168, 20, 0);
            addCtrl(L"EDIT", L"", WS_BORDER, 200, 366, 70, 24, IDC_EDIT_OFFSET_Y);

            // ==================== 右栏：选中属性模式 & 状态图标 ====================
            addCtrl(L"BUTTON", L"单击选中项属性模式自定义", BS_GROUPBOX, 370, 10, 344, 174, 0);

            addCtrl(L"BUTTON", L"单击选中【具体文件】时切换为属性模式", BS_AUTOCHECKBOX, 384, 34, 316, 22, IDC_CHK_FILE_INFO);
            addCtrl(L"BUTTON", L"单击选中【文件夹】时切换为属性模式",   BS_AUTOCHECKBOX, 384, 60, 316, 22, IDC_CHK_FOLDER_INFO);

            addCtrl(L"STATIC", L"自定义显示的属性项:", 0, 384, 88, 160, 20, 0);
            addCtrl(L"BUTTON", L"大小 (含精确字节)", BS_AUTOCHECKBOX, 384, 110, 155, 22, IDC_CHK_PROP_SIZE);
            addCtrl(L"BUTTON", L"文件/目录类型",     BS_AUTOCHECKBOX, 548, 110, 150, 22, IDC_CHK_PROP_TYPE);
            addCtrl(L"BUTTON", L"修改时间",          BS_AUTOCHECKBOX, 384, 134, 155, 22, IDC_CHK_PROP_MODIFIED);
            addCtrl(L"BUTTON", L"创建时间",          BS_AUTOCHECKBOX, 548, 134, 150, 22, IDC_CHK_PROP_CREATED);
            addCtrl(L"BUTTON", L"系统属性(只读等)",  BS_AUTOCHECKBOX, 384, 158, 155, 22, IDC_CHK_PROP_ATTRS);
            addCtrl(L"BUTTON", L"完整路径",          BS_AUTOCHECKBOX, 548, 158, 150, 22, IDC_CHK_PROP_PATH);

            // 右栏下：不同状态图标自定义
            addCtrl(L"BUTTON", L"不同状态显示图标 (.ico/.png/.bmp，留空用内置)", BS_GROUPBOX, 370, 192, 344, 216, 0);

            struct IconRow { const wchar_t* label; int editId; int btnId; int y; };
            const IconRow rows[5] = {
                { L"活跃状态:", IDC_EDIT_ICON_ACTIVE, IDC_BTN_BROWSE_ACTIVE, 220 },
                { L"扫描状态:", IDC_EDIT_ICON_SCAN,   IDC_BTN_BROWSE_SCAN,   256 },
                { L"空闲状态:", IDC_EDIT_ICON_IDLE,   IDC_BTN_BROWSE_IDLE,   292 },
                { L"属性模式:", IDC_EDIT_ICON_PROP,   IDC_BTN_BROWSE_PROP,   328 },
                { L"异常状态:", IDC_EDIT_ICON_ERROR,  IDC_BTN_BROWSE_ERROR,  364 },
            };
            for (const auto& r : rows) {
                addCtrl(L"STATIC", r.label, 0, 384, r.y + 3, 66, 20, 0);
                addCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 452, r.y, 194, 24, r.editId);
                addCtrl(L"BUTTON", L"浏览...", 0, 652, r.y - 1, 52, 26, r.btnId);
            }

            // ==================== 底部操作栏 ====================
            addCtrl(L"BUTTON", L"保存并立即生效", BS_DEFPUSHBUTTON, 14, 422, 136, 34, IDC_BTN_SAVE);
            addCtrl(L"BUTTON", L"恢复默认设置",   0, 164, 422, 120, 34, IDC_BTN_RESET);
            addCtrl(L"BUTTON", L"立即生成诊断报告并打开日志目录", 0, 484, 422, 230, 34, IDC_BTN_OPEN_LOGS);

            PopulateSettingsControls(hwnd, cur);
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_BTN_PICK_FONT) {
                wchar_t fBuf[128] = {};
                GetDlgItemTextW(hwnd, IDC_COMBO_FONT, fBuf, ARRAYSIZE(fBuf));
                std::wstring fName = fBuf[0] ? fBuf : L"Microsoft YaHei UI";
                int fSize = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, nullptr, FALSE)), 7, 18);
                if (PickFontDialog(hwnd, fName, fSize)) {
                    SetDlgItemTextW(hwnd, IDC_COMBO_FONT, fName.c_str());
                    SetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, fSize, FALSE);
                }
            } else if (id >= IDC_BTN_BROWSE_ACTIVE && id <= IDC_BTN_BROWSE_ERROR) {
                int editId = IDC_EDIT_ICON_ACTIVE + (id - IDC_BTN_BROWSE_ACTIVE);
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
                s.customIdleTitle        = getText(IDC_EDIT_IDLE_TITLE);
                s.fontName               = getText(IDC_COMBO_FONT);
                if (s.fontName.empty()) s.fontName = L"Microsoft YaHei UI";
                s.fontSize               = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_FONT_SIZE, nullptr, FALSE)), 7, 18);
                s.colorTheme             = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_GETCURSEL, 0, 0)), 0, 3);
                s.barHeight              = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, nullptr, FALSE)), 28, 64);
                s.barOpacity             = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_OPACITY, nullptr, FALSE)), 140, 255);
                s.cornerRadius           = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_RADIUS, nullptr, FALSE)), 0, 10);
                s.labelWidthMode         = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_LABEL_MODE, CB_GETCURSEL, 0, 0)), 0, 1);
                s.labelMaxWidth          = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_LABEL_WIDTH, nullptr, FALSE)), 140, 700);

                s.dockPosition           = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_DOCK_POS, CB_GETCURSEL, 0, 0)), 0, 1);
                s.dockOverlap            = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_DOCK_OVERLAP, CB_GETCURSEL, 0, 0)), 0, 1);
                s.maximizedBehavior      = std::clamp(static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_MAX_BEHAVIOR, CB_GETCURSEL, 0, 0)), 0, 2);
                BOOL okOff = FALSE;
                int offVal = static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_OFFSET_Y, &okOff, TRUE));
                s.dockOffsetY            = okOff ? std::clamp(offVal, -120, 120) : 0;

                s.showSelectedFileInfo   = (IsDlgButtonChecked(hwnd, IDC_CHK_FILE_INFO)     == BST_CHECKED);
                s.showSelectedFolderInfo = (IsDlgButtonChecked(hwnd, IDC_CHK_FOLDER_INFO)   == BST_CHECKED);
                s.propShowSize           = (IsDlgButtonChecked(hwnd, IDC_CHK_PROP_SIZE)     == BST_CHECKED);
                s.propShowType           = (IsDlgButtonChecked(hwnd, IDC_CHK_PROP_TYPE)     == BST_CHECKED);
                s.propShowModified       = (IsDlgButtonChecked(hwnd, IDC_CHK_PROP_MODIFIED) == BST_CHECKED);
                s.propShowCreated        = (IsDlgButtonChecked(hwnd, IDC_CHK_PROP_CREATED)  == BST_CHECKED);
                s.propShowAttrs          = (IsDlgButtonChecked(hwnd, IDC_CHK_PROP_ATTRS)    == BST_CHECKED);
                s.propShowPath           = (IsDlgButtonChecked(hwnd, IDC_CHK_PROP_PATH)     == BST_CHECKED);

                s.iconPathActive         = getText(IDC_EDIT_ICON_ACTIVE);
                s.iconPathScanning       = getText(IDC_EDIT_ICON_SCAN);
                s.iconPathIdle           = getText(IDC_EDIT_ICON_IDLE);
                s.iconPathFileProp       = getText(IDC_EDIT_ICON_PROP);
                s.iconPathError          = getText(IDC_EDIT_ICON_ERROR);

                {
                    std::unique_lock lock(g_app.settingsMutex);
                    g_app.settings = s;
                }
                SaveUserSettings(s);
                g_app.iconManager.Reload(s);
                RefreshTrayIconForState(ComputeCurrentVisualState(s, g_app.uiData), true);
                ApplyBarOpacity();
                SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
                PushDiagEvent(L"用户保存并应用了个性化设置");
                if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);

                MessageBoxW(hwnd, L"设置已保存并立即生效！", L"FolderSizeBar v1.4", MB_OK | MB_ICONINFORMATION);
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
            g_app.hwndSettings = nullptr;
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
        wc.lpszClassName = L"FolderSizeBarSettingsClassV14";
        RegisterClassExW(&wc);
        clsRegistered = true;
    }

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int winW = 744, winH = 510;
    g_app.hwndSettings = CreateWindowExW(
        WS_EX_TOPMOST,
        L"FolderSizeBarSettingsClassV14",
        L"FolderSizeBar v1.4 个性化设置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        (sw - winW) / 2, (sh - winH) / 2, winW, winH,
        nullptr, nullptr, g_app.hInstance, nullptr
    );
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

    // 注册全链路崩溃捕获（SEH + C++ terminate + CRT 异常）
    SetUnhandledExceptionFilter(CrashExceptionHandler);
    std::set_terminate(AppTerminateHandler);
    _set_invalid_parameter_handler(AppInvalidParamHandler);
    _set_purecall_handler(AppPureCallHandler);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeBar_ConsumerApp_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    g_app.hInstance = hInstance;
    g_app.settings  = LoadUserSettings();
    PushDiagEvent(L"FolderSizeBar v1.4 启动");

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
    wcscpy_s(g_app.nid.szTip, L"FolderSizeBar v1.4 - 双击打开设置");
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

    // 必须在 GdiplusShutdown 前释放所有 Gdiplus::Bitmap 对象
    g_app.iconManager.Clear();

    if (g_app.wakeBgEvent) CloseHandle(g_app.wakeBgEvent);
    Gdiplus::GdiplusShutdown(gdipToken);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}