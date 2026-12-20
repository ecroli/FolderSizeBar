// ============================================================================
// FolderSizeBar 独立桌面版 v1.2 (Win11 多标签精准跟踪 + 零延迟丝滑吸附版)
// ============================================================================
// 核心改进 (v1.2):
//   1. Windows 11 多标签精准识别: 通过 CabinetWClass 顶层 Z-Order 的
//      ShellTabWindowClass 精确匹配当前鼠标选中的标签页，切换标签毫秒级更新
//   2. 零延迟窗口吸附: 使用 SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE)
//      实时监听资源管理器移动/缩放事件，拖动窗口时空间条 60~144 FPS 紧贴不掉帧
//   3. 彻底解耦 UI 与 COM/磁盘查询: 位置同步在 UI 线程纯内存完成，路径识别与
//      空间计算完全隔离在后台线程，杜绝切回旧标签页时卡死
//
// 编译命令 (MSVC x64):
//   cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DUNICODE /D_UNICODE FolderSizeBar_App.cpp ^
//      user32.lib gdi32.lib gdiplus.lib ole32.lib oleaut32.lib shell32.lib ^
//      shlwapi.lib advapi32.lib dwmapi.lib /link /SUBSYSTEM:WINDOWS /OUT:FolderSizeBar.exe
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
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

namespace {

constexpr UINT     WM_TRAYICON       = WM_APP + 1;
constexpr UINT     WM_APP_DATA_READY = WM_APP + 2;
constexpr UINT_PTR kTimerTabWatchId  = 1002;
constexpr UINT     kTrayIconId       = 1;
constexpr UINT     kMenuToggleBar    = 2001;
constexpr UINT     kMenuExit         = 2002;
constexpr int      kBarHeightBase    = 36;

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

    // 返回值: 0=成功, 1=正在扫描, 2=不支持或未找到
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

// 获取 Win10/Win11 资源管理器当前选中的活动标签页句柄 (Z-Order 最顶层的 ShellTabWindowClass)
HWND GetActiveExplorerTabHwnd(HWND explorerHwnd) {
    if (!explorerHwnd || !IsWindow(explorerHwnd)) return nullptr;
    return FindWindowExW(explorerHwnd, nullptr, L"ShellTabWindowClass", nullptr);
}

// 后台线程专用：精准匹配 activeTabHwnd 对应的本地文件系统路径
bool GetExplorerTabPath(IShellWindows* pShellWindows, HWND explorerHwnd, HWND activeTabHwnd, std::wstring& outPath) {
    outPath.clear();
    if (!pShellWindows || !explorerHwnd) return false;

    long count = 0;
    if (FAILED(pShellWindows->get_Count(&count))) return false;
    std::wstring fallbackPath;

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
                bool isExactTab = false;
                if (activeTabHwnd != nullptr) {
                    IServiceProvider* pSp = nullptr;
                    if (SUCCEEDED(pBrowser->QueryInterface(IID_PPV_ARGS(&pSp))) && pSp) {
                        IShellBrowser* pSb = nullptr;
                        if (SUCCEEDED(pSp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&pSb))) && pSb) {
                            HWND tabHwnd = nullptr;
                            if (SUCCEEDED(pSb->GetWindow(&tabHwnd)) && tabHwnd == activeTabHwnd) {
                                isExactTab = true;
                            }
                            pSb->Release();
                        }
                        pSp->Release();
                    }
                }

                // 找到目标标签页时才读取 LocationURL，避免无谓的跨进程 COM 开销
                if (isExactTab || (activeTabHwnd == nullptr && fallbackPath.empty())) {
                    BSTR bstrUrl = nullptr;
                    if (SUCCEEDED(pBrowser->get_LocationURL(&bstrUrl)) && bstrUrl) {
                        wchar_t localPath[MAX_PATH * 2] = {};
                        DWORD cch = ARRAYSIZE(localPath);
                        if (SUCCEEDED(PathCreateFromUrlW(bstrUrl, localPath, &cch, 0))) {
                            if (isExactTab) {
                                outPath = localPath;
                                SysFreeString(bstrUrl);
                                pBrowser->Release();
                                pDisp->Release();
                                return true;
                            }
                            fallbackPath = localPath;
                        }
                        SysFreeString(bstrUrl);
                    }
                    // 若目标标签页本身是“此电脑/主文件夹”等虚拟路径，直接返回 false，不要误用其他标签页的路径
                    if (isExactTab) {
                        pBrowser->Release();
                        pDisp->Release();
                        return false;
                    }
                }
            }
            pBrowser->Release();
        }
        pDisp->Release();
    }

    if (!fallbackPath.empty()) {
        outPath = fallbackPath;
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// 全局状态：位置同步 (UI 线程) 与 数据查询 (后台线程) 彻底分离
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
    int                                    queryState   = 2; // 0=OK, 1=Scanning, 2=Unsupported
    std::vector<fsbar::engine::ChildEntry> entries;
};

struct AppState {
    EmbeddedVolumeManager volumes;
    HWND                  hwndBar         = nullptr;
    NOTIFYICONDATAW       nid{};
    std::atomic<bool>     barEnabled{ true };
    std::atomic<bool>     running{ false };
    HANDLE                wakeBgEvent     = nullptr;
    std::thread           dataThread;

    // UI 线程与后台线程共享的当前目标资源管理器/标签页句柄 (原子无锁读取)
    std::atomic<HWND>     targetExplorer{ nullptr };
    std::atomic<HWND>     targetTab{ nullptr };

    // 后台线程写入的数据快照 -> UI 线程读取绘制
    std::mutex            dataMutex;
    DirDataSnapshot       sharedData;

    // 仅 UI 线程访问
    DirDataSnapshot       uiData;
    RECT                  lastBarRect{};
    bool                  barVisible      = false;
    std::vector<BarSegment> segments;
    int                   hoveredIdx      = -1;

    HWINEVENTHOOK         hookLocation    = nullptr;
    HWINEVENTHOOK         hookForeground  = nullptr;
    HWINEVENTHOOK         hookTabChange   = nullptr;
};

static AppState g_app;

// ----------------------------------------------------------------------------
// UI 线程：零延迟窗口吸附 (直接响应 EVENT_OBJECT_LOCATIONCHANGE)
// ----------------------------------------------------------------------------
void HideBarImmediate() {
    if (g_app.barVisible && g_app.hwndBar) {
        ShowWindow(g_app.hwndBar, SW_HIDE);
        g_app.barVisible = false;
    }
}

void SyncBarPositionImmediate(HWND explorerHwnd) {
    if (!g_app.hwndBar || !g_app.barEnabled.load()) {
        HideBarImmediate();
        return;
    }
    if (!explorerHwnd || !IsWindow(explorerHwnd) || IsIconic(explorerHwnd)) {
        HideBarImmediate();
        return;
    }

    RECT expRc{};
    if (FAILED(DwmGetWindowAttribute(explorerHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
        GetWindowRect(explorerHwnd, &expRc);
    }

    int barW = std::max(280, static_cast<int>(expRc.right - expRc.left) - 2);
    RECT newRc{};
    newRc.left   = expRc.left + 1;
    newRc.top    = expRc.bottom - kBarHeightBase - 1;
    newRc.right  = newRc.left + barW;
    newRc.bottom = newRc.top + kBarHeightBase;

    bool moved = !g_app.barVisible ||
                 newRc.left   != g_app.lastBarRect.left ||
                 newRc.top    != g_app.lastBarRect.top ||
                 newRc.right  != g_app.lastBarRect.right ||
                 newRc.bottom != g_app.lastBarRect.bottom;

    if (moved) {
        UINT flags = SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_SHOWWINDOW;
        SetWindowPos(
            g_app.hwndBar, HWND_TOPMOST,
            newRc.left, newRc.top,
            newRc.right - newRc.left,
            newRc.bottom - newRc.top,
            flags
        );
        g_app.lastBarRect = newRc;
        g_app.barVisible = true;
    }
}

void CheckActiveExplorerAndTabOnUiThread() {
    if (!g_app.barEnabled.load()) {
        HideBarImmediate();
        return;
    }

    HWND fg = GetForegroundWindow();
    HWND explorerHwnd = nullptr;
    if (fg == g_app.hwndBar) {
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

    // 切换窗口或切换标签页时，立即唤醒后台线程抓取新目录数据
    if ((explorerHwnd != prevExp || activeTab != prevTab) && g_app.wakeBgEvent) {
        SetEvent(g_app.wakeBgEvent);
    }
}

void CALLBACK WinEventProc(
    HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD
) {
    if (!g_app.hwndBar || !g_app.running.load()) return;

    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        // 拖动或缩放当前资源管理器窗口：同帧零延迟跟随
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

    // 捕获 Win11 标签页切换、地址栏导航或标题变更事件
    if (event == EVENT_OBJECT_NAMECHANGE || event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_REORDER) {
        HWND curExp = g_app.targetExplorer.load();
        if (curExp && (hwnd == curExp || GetAncestor(hwnd, GA_ROOT) == curExp)) {
            HWND activeTab = GetActiveExplorerTabHwnd(curExp);
            HWND prevTab = g_app.targetTab.exchange(activeTab);
            if (activeTab != prevTab || event == EVENT_OBJECT_NAMECHANGE) {
                if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
            }
        }
    }
}

// ----------------------------------------------------------------------------
// 后台数据线程：异步解析活动标签路径并向内存引擎查询 Top 16
// ----------------------------------------------------------------------------
void BackgroundDataLoop() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    IShellWindows* pShellWindows = nullptr;
    CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));

    std::wstring lastPath;
    int lastState = -1;
    uint64_t lastTotal = UINT64_MAX;
    size_t lastEntryCount = SIZE_MAX;

    while (g_app.running.load()) {
        // 平时每 800ms 刷新一次 (同步 USN 变化)；切换标签时被 wakeBgEvent 毫秒级唤醒
        WaitForSingleObject(g_app.wakeBgEvent, 800);
        if (!g_app.running.load()) break;

        HWND expHwnd = g_app.targetExplorer.load();
        HWND tabHwnd = g_app.targetTab.load();
        if (!expHwnd || !g_app.barEnabled.load()) continue;

        if (!pShellWindows) {
            CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));
        }

        std::wstring path;
        bool hasPath = GetExplorerTabPath(pShellWindows, expHwnd, tabHwnd, path);

        DirDataSnapshot snap{};
        if (hasPath) {
            snap.currentPath = path;
            snap.queryState = g_app.volumes.QueryTop(path, snap.dirTotalSize, snap.entries);
        } else {
            snap.queryState = 2;
        }

        // 仅在数据真正变化时通知 UI 重绘，减少无谓重绘开销
        bool changed = (snap.currentPath != lastPath) ||
                       (snap.queryState != lastState) ||
                       (snap.dirTotalSize != lastTotal) ||
                       (snap.entries.size() != lastEntryCount);

        if (changed) {
            lastPath       = snap.currentPath;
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
// UI 渲染逻辑
// ----------------------------------------------------------------------------
void RebuildSegments(int width, int height, bool isDark) {
    g_app.segments.clear();
    const auto& data = g_app.uiData;
    if (data.queryState != 0 || data.dirTotalSize == 0 || data.entries.empty()) return;

    const float leftMargin  = 220.0f;
    const float rightMargin = 10.0f;
    const float barTop      = 6.0f;
    const float barHeight   = static_cast<float>(std::max(16, height - 12));
    const float availWidth  = static_cast<float>(width) - leftMargin - rightMargin;
    if (availWidth < 60.0f) return;

    static const Gdiplus::Color kPaletteDark[] = {
        Gdiplus::Color(235, 56, 152, 236),
        Gdiplus::Color(235, 232, 108, 74),
        Gdiplus::Color(235, 62, 180, 137),
        Gdiplus::Color(235, 235, 179, 52),
        Gdiplus::Color(235, 168, 118, 232),
        Gdiplus::Color(235, 224, 108, 159),
    };
    static const Gdiplus::Color kPaletteLight[] = {
        Gdiplus::Color(235, 0, 120, 212),
        Gdiplus::Color(235, 216, 75, 48),
        Gdiplus::Color(235, 16, 137, 62),
        Gdiplus::Color(235, 202, 138, 4),
        Gdiplus::Color(235, 136, 78, 208),
        Gdiplus::Color(235, 194, 57, 120),
    };
    const auto* palette = isDark ? kPaletteDark : kPaletteLight;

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

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    bool isDark = IsSystemDarkMode();
    RebuildSegments(w, h, isDark);

    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::Color bgColor     = isDark ? Gdiplus::Color(255, 32, 32, 32)    : Gdiplus::Color(255, 243, 243, 243);
    Gdiplus::Color borderColor = isDark ? Gdiplus::Color(255, 58, 58, 58)    : Gdiplus::Color(255, 218, 218, 218);
    Gdiplus::Color textColor   = isDark ? Gdiplus::Color(255, 238, 238, 238) : Gdiplus::Color(255, 30, 30, 30);

    g.Clear(bgColor);
    Gdiplus::Pen borderPen(borderColor, 1.0f);
    g.DrawLine(&borderPen, 0, 0, w, 0);

    Gdiplus::FontFamily fontFamily(L"Microsoft YaHei UI");
    Gdiplus::Font titleFont(&fontFamily, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font segFont(&fontFamily, 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));

    Gdiplus::StringFormat sf;
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    const auto& data = g_app.uiData;
    std::wstring leftLabel;
    if (data.queryState == 1) {
        leftLabel = L"正在极速扫描 NTFS 索引...";
    } else if (data.queryState == 0) {
        if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(g_app.segments.size())) {
            const auto& seg = g_app.segments[static_cast<size_t>(g_app.hoveredIdx)];
            std::wostringstream oss;
            oss << seg.name << L" · " << FormatBytes(seg.size)
                << L" (" << std::fixed << std::setprecision(1) << (seg.ratio * 100.0f) << L"%)";
            leftLabel = oss.str();
        } else {
            leftLabel = L"当前目录总计: " + FormatBytes(data.dirTotalSize);
        }
    } else {
        leftLabel = L"空间条 (仅支持本地 NTFS 盘)";
    }

    Gdiplus::RectF labelRect(10.0f, 0.0f, 205.0f, static_cast<float>(h));
    g.DrawString(leftLabel.c_str(), -1, &titleFont, labelRect, &sf, &textBrush);

    for (size_t i = 0; i < g_app.segments.size(); ++i) {
        const auto& seg = g_app.segments[i];
        Gdiplus::SolidBrush segBrush(seg.color);
        g.FillRectangle(&segBrush, seg.rect);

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

LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_TIMER:
            // 低频兜底检查 (250ms)，确保热键/鼠标切标签即使没触发 WinEvent 也能立刻同步
            if (wParam == kTimerTabWatchId) CheckActiveExplorerAndTabOnUiThread();
            return 0;

        case WM_APP_DATA_READY: {
            {
                std::lock_guard lock(g_app.dataMutex);
                g_app.uiData = g_app.sharedData;
            }
            g_app.hoveredIdx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_PAINT:
            PaintBar(hwnd);
            return 0;

        case WM_MOUSEMOVE: {
            float x = static_cast<float>(LOWORD(lParam));
            float y = static_cast<float>(HIWORD(lParam));
            int newHover = -1;
            for (size_t i = 0; i < g_app.segments.size(); ++i) {
                if (g_app.segments[i].rect.Contains(x, y)) {
                    newHover = static_cast<int>(i);
                    break;
                }
            }
            if (newHover != g_app.hoveredIdx) {
                g_app.hoveredIdx = newHover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (g_app.hoveredIdx != -1) {
                g_app.hoveredIdx = -1;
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
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, kMenuExit, L"退出 FolderSizeBar");
                SetForegroundWindow(hwnd);
                TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(menu);
            }
            return 0;

        case WM_COMMAND:
            if (LOWORD(wParam) == kMenuToggleBar) {
                g_app.barEnabled.store(!g_app.barEnabled.load());
                CheckActiveExplorerAndTabOnUiThread();
            } else if (LOWORD(wParam) == kMenuExit) {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerTabWatchId);
            if (g_app.hookLocation)   UnhookWinEvent(g_app.hookLocation);
            if (g_app.hookForeground) UnhookWinEvent(g_app.hookForeground);
            if (g_app.hookTabChange)  UnhookWinEvent(g_app.hookTabChange);
            Shell_NotifyIconW(NIM_DELETE, &g_app.nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeBar_ConsumerApp_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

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
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        wc.lpszClassName, L"FolderSizeBar",
        WS_POPUP,
        0, 0, 400, kBarHeightBase,
        nullptr, nullptr, hInstance, nullptr
    );

    g_app.nid.cbSize = sizeof(g_app.nid);
    g_app.nid.hWnd = g_app.hwndBar;
    g_app.nid.uID = kTrayIconId;
    g_app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_app.nid.uCallbackMessage = WM_TRAYICON;
    g_app.nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_app.nid.szTip, L"FolderSizeBar - 资源管理器实时空间占比条");
    Shell_NotifyIconW(NIM_ADD, &g_app.nid);

    g_app.wakeBgEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_app.running.store(true);
    g_app.volumes.StartAll();
    g_app.dataThread = std::thread(BackgroundDataLoop);

    // 注册进程外 WinEventHook：同帧响应窗口拖动、前台切换与 Win11 标签切换
    DWORD hookFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_app.hookLocation   = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, WinEventProc, 0, 0, hookFlags);
    g_app.hookForeground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, nullptr, WinEventProc, 0, 0, hookFlags);
    g_app.hookTabChange  = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_NAMECHANGE, nullptr, WinEventProc, 0, 0, hookFlags);

    SetTimer(g_app.hwndBar, kTimerTabWatchId, 250, nullptr);
    CheckActiveExplorerAndTabOnUiThread();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.running.store(false);
    if (g_app.wakeBgEvent) SetEvent(g_app.wakeBgEvent);
    if (g_app.dataThread.joinable()) g_app.dataThread.join();
    g_app.volumes.StopAll();

    if (g_app.wakeBgEvent) CloseHandle(g_app.wakeBgEvent);
    Gdiplus::GdiplusShutdown(gdipToken);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}