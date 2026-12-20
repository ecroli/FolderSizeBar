// ============================================================================
// FolderSizeBar 独立桌面版 v1.3
// ============================================================================
// v1.3 全面升级:
//   1. 丝滑缩放重绘: 完整响应 WM_SIZE / WM_ERASEBKGND，拉伸资源管理器窗口时
//      分段空间条同帧实时重算并无闪烁重绘
//   2. 左侧标题自适应宽度 + 原生悬浮 Tooltip: 根据文字实际像素动态扩展左侧区域，
//      鼠标悬停在标题或任意色块上均显示完整路径、精确字节数与占比
//   3. 单击文件显示详细属性: 在资源管理器中单击选中单个文件时，空间条自动切换为
//      [文件属性] 视图，展示文件名、精确大小、类型、修改时间与只读/隐藏属性
//   4. 个性化设置界面 + 持久化 INI: 托盘右键打开设置窗口，支持自定义无目录提示标题、
//      4 套配色主题、空间条高度、透明度、圆角以及文件属性模式开关
//   5. 崩溃/卡顿自动诊断报告: 内置异常捕获 (SEH + MiniDump) 与 UI 心跳看门狗，
//      发生崩溃或卡顿超过 5 秒自动在 logs\ 目录生成错误报告
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <exdisp.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwctype>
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
constexpr int IDC_CHK_FILE_INFO      = 3006;
constexpr int IDC_BTN_SAVE           = 3007;
constexpr int IDC_BTN_RESET          = 3008;
constexpr int IDC_BTN_OPEN_LOGS      = 3009;

// ----------------------------------------------------------------------------
// 个性化配置结构 + INI 持久化
// ----------------------------------------------------------------------------
struct UserSettings {
    std::wstring customIdleTitle     = L"空间条 (仅支持本地 NTFS 盘)";
    int          barHeight           = 36;  // 28 ~ 56 px
    int          barOpacity          = 245; // 140 ~ 255
    int          cornerRadius        = 4;   // 0 ~ 8 px
    int          colorTheme          = 0;   // 0=默认多彩, 1=柔和莫兰迪, 2=商务蓝橙, 3=科技霓虹
    bool         showSelectedFileInfo = true;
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

UserSettings LoadUserSettings() {
    UserSettings s{};
    std::wstring ini = GetIniPath();
    wchar_t titleBuf[256] = {};
    GetPrivateProfileStringW(L"General", L"CustomIdleTitle", s.customIdleTitle.c_str(), titleBuf, ARRAYSIZE(titleBuf), ini.c_str());
    s.customIdleTitle      = titleBuf;
    s.barHeight            = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarHeight", 36, ini.c_str())), 28, 56);
    s.barOpacity           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"BarOpacity", 245, ini.c_str())), 140, 255);
    s.cornerRadius         = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"CornerRadius", 4, ini.c_str())), 0, 8);
    s.colorTheme           = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"ColorTheme", 0, ini.c_str())), 0, 3);
    s.showSelectedFileInfo = GetPrivateProfileIntW(L"General", L"ShowSelectedFileInfo", 1, ini.c_str()) != 0;
    return s;
}

void SaveUserSettings(const UserSettings& s) {
    std::wstring ini = GetIniPath();
    WritePrivateProfileStringW(L"General", L"CustomIdleTitle", s.customIdleTitle.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"General", L"ShowSelectedFileInfo", s.showSelectedFileInfo ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarHeight", std::to_wstring(s.barHeight).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"BarOpacity", std::to_wstring(s.barOpacity).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CornerRadius", std::to_wstring(s.cornerRadius).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"ColorTheme", std::to_wstring(s.colorTheme).c_str(), ini.c_str());
}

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
// 选中文件详细属性结构
// ----------------------------------------------------------------------------
struct SelectedFileDetails {
    bool         valid = false;
    std::wstring fullPath;
    std::wstring fileName;
    std::wstring typeName;
    std::wstring modifiedTime;
    std::wstring attrFlags;
    uint64_t     fileSize = 0;
};

bool QuerySelectedFileDetails(const std::wstring& filePath, SelectedFileDetails& outDetails) {
    outDetails = SelectedFileDetails{};
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &fad)) return false;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false; // 仅对单个具体文件启用属性模式

    outDetails.valid = true;
    outDetails.fullPath = filePath;
    size_t slash = filePath.find_last_of(L"\\/");
    outDetails.fileName = (slash == std::wstring::npos) ? filePath : filePath.substr(slash + 1);

    ULARGE_INTEGER sz{};
    sz.LowPart  = fad.nFileSizeLow;
    sz.HighPart = fad.nFileSizeHigh;
    outDetails.fileSize = sz.QuadPart;
    outDetails.modifiedTime = FormatFileTimeLocal(fad.ftLastWriteTime);

    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(filePath.c_str(), fad.dwFileAttributes, &sfi, sizeof(sfi),
                       SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES)) {
        outDetails.typeName = sfi.szTypeName;
    } else {
        outDetails.typeName = L"文件";
    }

    std::wstring flags;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) flags += L"只读 ";
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)   flags += L"隐藏 ";
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM)   flags += L"系统 ";
    if (!flags.empty() && flags.back() == L' ') flags.pop_back();
    outDetails.attrFlags = flags.empty() ? L"常规" : flags;
    return true;
}

// 后台线程：精准获取活动标签路径 + 当前选中的单个文件路径
bool GetExplorerTabContext(IShellWindows* pShellWindows,
                           HWND explorerHwnd,
                           HWND activeTabHwnd,
                           bool querySelection,
                           std::wstring& outDirPath,
                           SelectedFileDetails& outSelectedFile) {
    outDirPath.clear();
    outSelectedFile = SelectedFileDetails{};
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
                    // 1. 提取当前目录路径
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

                    // 2. 若启用了单文件属性模式，检查是否单击选中了单个具体文件
                    if (querySelection && pMatchedSb) {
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
                                                QuerySelectedFileDetails(pszPath, outSelectedFile);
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
    SelectedFileDetails                    selectedFile;
};

struct AppState {
    HINSTANCE             hInstance       = nullptr;
    EmbeddedVolumeManager volumes;
    HWND                  hwndBar         = nullptr;
    HWND                  hwndTooltip     = nullptr;
    HWND                  hwndSettings    = nullptr;
    NOTIFYICONDATAW       nid{};

    std::shared_mutex     settingsMutex;
    UserSettings          settings;

    std::atomic<bool>     barEnabled{ true };
    std::atomic<bool>     running{ false };
    std::atomic<uint64_t> lastUiHeartbeatMs{ 0 };
    HANDLE                wakeBgEvent     = nullptr;
    std::thread           dataThread;
    std::thread           watchdogThread;

    std::atomic<HWND>     targetExplorer{ nullptr };
    std::atomic<HWND>     targetTab{ nullptr };

    std::mutex            dataMutex;
    DirDataSnapshot       sharedData;

    // 仅 UI 线程访问
    DirDataSnapshot       uiData;
    RECT                  lastBarRect{};
    bool                  barVisible      = false;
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

// ----------------------------------------------------------------------------
// 诊断与崩溃/卡顿错误报告生成器
// ----------------------------------------------------------------------------
std::wstring WriteDiagnosticReport(const wchar_t* kind, DWORD exceptionCode = 0, void* faultAddr = nullptr) {
    std::wstring dir = GetLogsDir();
    std::wstring filePath = dir + L"\\" + kind + L"_" + GetTimestampForFile() + L".txt";

    std::wstring curPath;
    int curState = -1;
    uint64_t curTotal = 0;
    {
        if (g_app.dataMutex.try_lock()) {
            curPath  = g_app.sharedData.currentPath;
            curState = g_app.sharedData.queryState;
            curTotal = g_app.sharedData.dirTotalSize;
            g_app.dataMutex.unlock();
        }
    }

    std::wofstream ofs(filePath);
    if (ofs.is_open()) {
        ofs << L"=== FolderSizeBar v1.3 诊断错误报告 ===\n";
        ofs << L"报告类型: " << kind << L"\n";
        ofs << L"时间戳:   " << GetTimestampForFile() << L"\n";
        if (exceptionCode != 0) {
            ofs << L"异常代码: 0x" << std::hex << exceptionCode << std::dec << L"\n";
            ofs << L"异常地址: 0x" << std::hex << reinterpret_cast<uintptr_t>(faultAddr) << std::dec << L"\n";
        }
        ofs << L"目标窗口: 0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.targetExplorer.load()) << std::dec << L"\n";
        ofs << L"目标标签: 0x" << std::hex << reinterpret_cast<uintptr_t>(g_app.targetTab.load()) << std::dec << L"\n";
        ofs << L"当前路径: " << (curPath.empty() ? L"(无)" : curPath) << L"\n";
        ofs << L"查询状态: " << curState << L" | 目录总字节: " << curTotal << L"\n";
        ofs.close();
    }
    return filePath;
}

LONG WINAPI CrashExceptionHandler(EXCEPTION_POINTERS* ep) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    WriteDiagnosticReport(L"CrashReport", code, addr);

    // 尝试动态调用 DbgHelp.dll 生成 MiniDump (.dmp)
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

// UI 心跳看门狗：若 UI 线程连续 6 秒未响应，自动输出 HangReport
void WatchdogLoop() {
    bool reportedCurrentHang = false;
    while (g_app.running.load()) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        if (!g_app.running.load()) break;

        uint64_t nowMs = GetTickCount64();
        uint64_t lastHb = g_app.lastUiHeartbeatMs.load();
        if (lastHb > 0 && nowMs > lastHb && (nowMs - lastHb) > 6000) {
            if (!reportedCurrentHang) {
                WriteDiagnosticReport(L"HangReport");
                reportedCurrentHang = true;
            }
        } else {
            reportedCurrentHang = false;
        }
    }
}

// ----------------------------------------------------------------------------
// UI 线程：零延迟同步与实时缩放重绘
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
    {
        std::shared_lock lock(g_app.settingsMutex);
        barH = g_app.settings.barHeight;
    }

    RECT expRc{};
    if (FAILED(DwmGetWindowAttribute(explorerHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
        GetWindowRect(explorerHwnd, &expRc);
    }

    int barW = std::max(280, static_cast<int>(expRc.right - expRc.left) - 2);
    RECT newRc{};
    newRc.left   = expRc.left + 1;
    newRc.top    = expRc.bottom - barH - 1;
    newRc.right  = newRc.left + barW;
    newRc.bottom = newRc.top + barH;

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
        // 缩放窗口时立即触发全区域重绘，杜绝拖动边框时内容卡顿
        if (sizeChanged || forceRepaint) {
            InvalidateRect(g_app.hwndBar, nullptr, FALSE);
            UpdateWindow(g_app.hwndBar);
        }
    }
}

void CheckActiveExplorerAndTabOnUiThread() {
    if (!g_app.barEnabled.load()) {
        HideBarImmediate();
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
    int lastState = -1;
    uint64_t lastTotal = UINT64_MAX;
    size_t lastEntryCount = SIZE_MAX;

    while (g_app.running.load()) {
        WaitForSingleObject(g_app.wakeBgEvent, 600);
        if (!g_app.running.load()) break;

        HWND expHwnd = g_app.targetExplorer.load();
        HWND tabHwnd = g_app.targetTab.load();
        if (!expHwnd || !g_app.barEnabled.load()) continue;

        bool wantFileInfo = true;
        {
            std::shared_lock lock(g_app.settingsMutex);
            wantFileInfo = g_app.settings.showSelectedFileInfo;
        }

        if (!pShellWindows) {
            CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));
        }

        std::wstring path;
        SelectedFileDetails selFile{};
        bool hasPath = GetExplorerTabContext(pShellWindows, expHwnd, tabHwnd, wantFileInfo, path, selFile);

        DirDataSnapshot snap{};
        snap.selectedFile = selFile;
        if (hasPath) {
            snap.currentPath = path;
            snap.queryState = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries);
        } else {
            snap.queryState = 2;
        }

        bool changed = (snap.currentPath != lastPath) ||
                       (snap.selectedFile.fullPath != lastSelPath) ||
                       (snap.queryState != lastState) ||
                       (snap.dirTotalSize != lastTotal) ||
                       (snap.entries.size() != lastEntryCount);

        if (changed) {
            lastPath       = snap.currentPath;
            lastSelPath    = snap.selectedFile.fullPath;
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
// 主题配色与圆角绘制辅助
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

    Gdiplus::FontFamily fontFamily(L"Microsoft YaHei UI");
    Gdiplus::Font titleFont(&fontFamily, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font segFont(&fontFamily, 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush subBrush(subTextCol);
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));

    Gdiplus::StringFormat sf;
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    const auto& data = g_app.uiData;
    g_app.segments.clear();

    // 模式 A：单击选中了单个具体文件 -> 显示详细属性信息栏
    if (cfg.showSelectedFileInfo && data.selectedFile.valid) {
        const auto& f = data.selectedFile;
        Gdiplus::RectF badgeRc(10.0f, 6.0f, 66.0f, static_cast<float>(std::max(16, h - 12)));
        Gdiplus::SolidBrush badgeBrush(isDark ? Gdiplus::Color(235, 56, 152, 236) : Gdiplus::Color(235, 0, 120, 212));
        FillRoundedRect(g, badgeRc, static_cast<float>(cfg.cornerRadius), badgeBrush);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"文件属性", -1, &segFont, badgeRc, &sfCenter, &whiteBrush);

        std::wostringstream info;
        info << f.fileName
             << L"   |   大小: " << FormatBytes(f.fileSize) << L" (" << f.fileSize << L" B)"
             << L"   |   类型: " << f.typeName
             << L"   |   修改: " << f.modifiedTime
             << L"   |   属性: " << f.attrFlags;

        std::wstring infoStr = info.str();
        g_app.leftLabelRect = Gdiplus::RectF(84.0f, 0.0f, static_cast<float>(std::max(100, w - 94)), static_cast<float>(h));
        g_app.leftFullTooltip = f.fullPath + L"\n" + infoStr;
        g.DrawString(infoStr.c_str(), -1, &titleFont, g_app.leftLabelRect, &sf, &textBrush);

        BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        return;
    }

    // 模式 B：目录彩色分段空间条模式
    std::wstring leftLabel;
    if (data.queryState == 1) {
        leftLabel = L"正在极速扫描 NTFS 索引...";
        g_app.leftFullTooltip = leftLabel;
    } else if (data.queryState == 0) {
        if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(data.entries.size())) {
            // 优先使用上一次已构建的 segment 信息在后面同步，这里先拼基础标签
        }
        leftLabel = L"当前目录总计: " + FormatBytes(data.dirTotalSize);
        g_app.leftFullTooltip = data.currentPath + L"\n总占用: " + FormatBytes(data.dirTotalSize);
    } else {
        leftLabel = cfg.customIdleTitle.empty() ? L"空间条" : cfg.customIdleTitle;
        g_app.leftFullTooltip = leftLabel;
    }

    // 动态测量左侧文字宽度 (175px ~ 窗口宽度的 46%，最长可达 420px，彻底解决长名称截断)
    Gdiplus::RectF measured{};
    g.MeasureString(leftLabel.c_str(), -1, &titleFont, Gdiplus::PointF(0, 0), &sf, &measured);
    float maxLabelW = std::min(420.0f, static_cast<float>(w) * 0.46f);
    float labelW = (data.queryState == 0)
        ? std::clamp(measured.Width + 14.0f, 175.0f, std::max(175.0f, maxLabelW))
        : static_cast<float>(std::max(180, w - 20));

    g_app.leftLabelRect = Gdiplus::RectF(10.0f, 0.0f, labelW, static_cast<float>(h));

    // 先构建右侧分段，再根据是否悬停色块微调左侧文字
    if (data.queryState == 0 && data.dirTotalSize > 0 && !data.entries.empty()) {
        const float leftMargin  = 10.0f + labelW + 8.0f;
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

    // 若悬停在某个色块上，左侧同步显示该项的完整信息并动态重测
    if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(g_app.segments.size())) {
        const auto& seg = g_app.segments[static_cast<size_t>(g_app.hoveredIdx)];
        std::wostringstream oss;
        oss << seg.name << L" · " << FormatBytes(seg.size)
            << L" (" << std::fixed << std::setprecision(1) << (seg.ratio * 100.0f) << L"%)";
        leftLabel = oss.str();
    }

    g.DrawString(leftLabel.c_str(), -1, &titleFont, g_app.leftLabelRect, &sf,
                 data.queryState == 2 ? &subBrush : &textBrush);

    // 绘制各子项彩色占比条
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
// 个性化设置窗口 (纯 Win32 原生对话框，托盘右键打开)
// ----------------------------------------------------------------------------
LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            static HFONT hFont = nullptr;
            if (!hFont) {
                hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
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

            addCtrl(L"STATIC", L"无目录时显示标题:", 0, 20, 22, 130, 22, 0);
            addCtrl(L"EDIT", cur.customIdleTitle.c_str(), WS_BORDER | ES_AUTOHSCROLL, 155, 18, 250, 26, IDC_EDIT_IDLE_TITLE);

            addCtrl(L"STATIC", L"空间条配色主题:", 0, 20, 60, 130, 22, 0);
            HWND cb = addCtrl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 155, 56, 250, 140, IDC_COMBO_THEME);
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"默认多彩 (自适应深浅色)"));
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"柔和莫兰迪"));
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"商务蓝橙"));
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"科技霓虹"));
            SendMessageW(cb, CB_SETCURSEL, cur.colorTheme, 0);

            addCtrl(L"STATIC", L"空间条高度 (28-56 px):", 0, 20, 98, 135, 22, 0);
            addCtrl(L"EDIT", std::to_wstring(cur.barHeight).c_str(), WS_BORDER | ES_NUMBER, 155, 94, 80, 26, IDC_EDIT_HEIGHT);

            addCtrl(L"STATIC", L"不透明度 (140-255):", 0, 245, 98, 120, 22, 0);
            addCtrl(L"EDIT", std::to_wstring(cur.barOpacity).c_str(), WS_BORDER | ES_NUMBER, 365, 94, 40, 26, IDC_EDIT_OPACITY);

            addCtrl(L"STATIC", L"色块圆角 (0-8 px):", 0, 20, 136, 130, 22, 0);
            addCtrl(L"EDIT", std::to_wstring(cur.cornerRadius).c_str(), WS_BORDER | ES_NUMBER, 155, 132, 80, 26, IDC_EDIT_RADIUS);

            HWND chk = addCtrl(L"BUTTON", L"单击选中具体文件时，切换显示文件详细属性信息", BS_AUTOCHECKBOX,
                               20, 174, 385, 24, IDC_CHK_FILE_INFO);
            SendMessageW(chk, BM_SETCHECK, cur.showSelectedFileInfo ? BST_CHECKED : BST_UNCHECKED, 0);

            addCtrl(L"BUTTON", L"保存并生效", BS_DEFPUSHBUTTON, 20, 218, 110, 32, IDC_BTN_SAVE);
            addCtrl(L"BUTTON", L"恢复默认", 0, 145, 218, 100, 32, IDC_BTN_RESET);
            addCtrl(L"BUTTON", L"打开错误日志目录", 0, 260, 218, 145, 32, IDC_BTN_OPEN_LOGS);
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_BTN_SAVE) {
                UserSettings s{};
                wchar_t buf[256] = {};
                GetDlgItemTextW(hwnd, IDC_EDIT_IDLE_TITLE, buf, ARRAYSIZE(buf));
                s.customIdleTitle = buf;
                s.colorTheme      = static_cast<int>(SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_GETCURSEL, 0, 0));
                s.barHeight       = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, nullptr, FALSE)), 28, 56);
                s.barOpacity      = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_OPACITY, nullptr, FALSE)), 140, 255);
                s.cornerRadius    = std::clamp(static_cast<int>(GetDlgItemInt(hwnd, IDC_EDIT_RADIUS, nullptr, FALSE)), 0, 8);
                s.showSelectedFileInfo = (IsDlgButtonChecked(hwnd, IDC_CHK_FILE_INFO) == BST_CHECKED);

                {
                    std::unique_lock lock(g_app.settingsMutex);
                    g_app.settings = s;
                }
                SaveUserSettings(s);
                ApplyBarOpacity();
                SyncBarPositionImmediate(g_app.targetExplorer.load(), true);
                if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
                MessageBoxW(hwnd, L"设置已保存并立即生效！", L"FolderSizeBar", MB_OK | MB_ICONINFORMATION);
                DestroyWindow(hwnd);
            } else if (id == IDC_BTN_RESET) {
                UserSettings def{};
                SetDlgItemTextW(hwnd, IDC_EDIT_IDLE_TITLE, def.customIdleTitle.c_str());
                SendDlgItemMessageW(hwnd, IDC_COMBO_THEME, CB_SETCURSEL, def.colorTheme, 0);
                SetDlgItemInt(hwnd, IDC_EDIT_HEIGHT, def.barHeight, FALSE);
                SetDlgItemInt(hwnd, IDC_EDIT_OPACITY, def.barOpacity, FALSE);
                SetDlgItemInt(hwnd, IDC_EDIT_RADIUS, def.cornerRadius, FALSE);
                CheckDlgButton(hwnd, IDC_CHK_FILE_INFO, def.showSelectedFileInfo ? BST_CHECKED : BST_UNCHECKED);
            } else if (id == IDC_BTN_OPEN_LOGS) {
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
        wc.lpszClassName = L"FolderSizeBarSettingsClass";
        RegisterClassExW(&wc);
        clsRegistered = true;
    }

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int winW = 440, winH = 300;
    g_app.hwndSettings = CreateWindowExW(
        WS_EX_TOPMOST,
        L"FolderSizeBarSettingsClass",
        L"FolderSizeBar 个性化设置",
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
            return 1; // 双缓冲绘制，阻止背景擦除闪烁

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
    SetUnhandledExceptionFilter(CrashExceptionHandler);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeBar_ConsumerApp_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    g_app.hInstance = hInstance;
    g_app.settings  = LoadUserSettings();

    Gdiplus::GdiplusStartupInput gdipInput{};
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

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

    // 初始化原生悬浮 Tooltip (支持长文件名完整预览)
    g_app.hwndTooltip = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        g_app.hwndBar, nullptr, hInstance, nullptr
    );
    if (g_app.hwndTooltip) {
        SendMessageW(g_app.hwndTooltip, TTM_SETMAXTIPWIDTH, 0, 480);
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
    g_app.nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_app.nid.szTip, L"FolderSizeBar v1.3 - 双击打开设置");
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
    SetTimer(g_app.hwndBar, kTimerHeartbeatId, 1000, nullptr);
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

    if (g_app.wakeBgEvent) CloseHandle(g_app.wakeBgEvent);
    Gdiplus::GdiplusShutdown(gdipToken);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}