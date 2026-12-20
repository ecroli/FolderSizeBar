// ============================================================================
// FolderSizeBar 独立桌面版 (普通用户双击即用 · 无需 Windhawk / 无需手动装服务)
// ============================================================================
// 功能:
//   1. 双击启动后自动驻留系统托盘，后台 1~3 秒完成全盘 NTFS MFT 建树并开启 USN 实时监听
//   2. 自动吸附在当前打开的 Windows 文件资源管理器窗口底部/栏位，以彩色分段图形条
//      实时展示当前目录下各子文件夹与文件的空间占比
//   3. 自动适配 Windows 深色/浅色主题，点击任意色块可直接打开对应子文件夹
//   4. 零进程注入、不修改 explorer.exe，兼容 Windows 10 / 11 各版本更新
//
// MSVC 编译命令 (x64 Native Tools Command Prompt):
//   cl /std:c++20 /O2 /EHsc /W4 /DUNICODE /D_UNICODE FolderSizeBar_App.cpp ^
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

constexpr UINT WM_TRAYICON       = WM_APP + 1;
constexpr UINT_PTR kTimerPollId  = 1001;
constexpr UINT kTrayIconId       = 1;
constexpr UINT kMenuToggleBar    = 2001;
constexpr UINT kMenuExit         = 2002;
constexpr int  kBarHeightBase    = 36;

// ----------------------------------------------------------------------------
// 多卷后台引擎管理器 (内置于单文件程序，无需额外安装 Windows Service)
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
            scanningCount_.fetch_add(1);
            initThreads_.emplace_back([this, eng]() {
                if (eng->InitializeAndScan()) {
                    eng->StartUsnWatcher();
                }
                scanningCount_.fetch_sub(1);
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

    bool IsAnyScanning() const { return scanningCount_.load() > 0; }

    // 返回值: 0=成功, 1=正在扫描, 2=不支持或未找到
    int Query(const std::wstring& path, uint64_t& outTotal, std::vector<fsbar::engine::ChildEntry>& outEntries) const {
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
        return eng->QueryDirectory(path, outTotal, outEntries) ? 0 : 2;
    }

private:
    mutable std::shared_mutex rwLock_;
    std::unordered_map<wchar_t, std::shared_ptr<fsbar::engine::NtfsVolumeEngine>> volumes_;
    std::vector<std::thread> initThreads_;
    std::atomic<int> scanningCount_{ 0 };
};

// ----------------------------------------------------------------------------
// 辅助工具：格式化体积、主题检测、COM 获取资源管理器当前标签页路径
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

bool GetExplorerActivePath(HWND explorerHwnd, std::wstring& outPath) {
    outPath.clear();
    IShellWindows* pShellWindows = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows))) || !pShellWindows) {
        return false;
    }

    long count = 0;
    pShellWindows->get_Count(&count);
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
                BSTR bstrUrl = nullptr;
                if (SUCCEEDED(pBrowser->get_LocationURL(&bstrUrl)) && bstrUrl) {
                    wchar_t localPath[MAX_PATH * 2] = {};
                    DWORD cch = ARRAYSIZE(localPath);
                    if (SUCCEEDED(PathCreateFromUrlW(bstrUrl, localPath, &cch, 0))) {
                        // 检查是否为 Windows 11 多标签中的当前可见标签页
                        bool isActiveTab = false;
                        IServiceProvider* pSp = nullptr;
                        if (SUCCEEDED(pBrowser->QueryInterface(IID_PPV_ARGS(&pSp))) && pSp) {
                            IShellBrowser* pSb = nullptr;
                            if (SUCCEEDED(pSp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&pSb))) && pSb) {
                                HWND tabHwnd = nullptr;
                                if (SUCCEEDED(pSb->GetWindow(&tabHwnd)) && tabHwnd && IsWindowVisible(tabHwnd)) {
                                    isActiveTab = true;
                                }
                                pSb->Release();
                            }
                            pSp->Release();
                        }

                        if (isActiveTab) {
                            outPath = localPath;
                            SysFreeString(bstrUrl);
                            pBrowser->Release();
                            pDisp->Release();
                            pShellWindows->Release();
                            return true;
                        }
                        if (fallbackPath.empty()) fallbackPath = localPath;
                    }
                    SysFreeString(bstrUrl);
                }
            }
            pBrowser->Release();
        }
        pDisp->Release();
    }

    pShellWindows->Release();
    if (!fallbackPath.empty()) {
        outPath = fallbackPath;
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// 图形条分段数据与 UI 渲染窗口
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

struct AppState {
    EmbeddedVolumeManager  volumes;
    HWND                   hwndBar       = nullptr;
    HWND                   targetExplorer = nullptr;
    NOTIFYICONDATAW        nid{};
    bool                   barEnabled    = true;

    std::wstring           currentPath;
    uint64_t               dirTotalSize  = 0;
    int                    queryState    = 2; // 0=OK, 1=Scanning, 2=Unsupported
    std::vector<fsbar::engine::ChildEntry> entries;
    std::vector<BarSegment> segments;
    int                    hoveredIdx    = -1;
};

static AppState g_app;

void RebuildSegments(int width, int height, bool isDark) {
    g_app.segments.clear();
    if (g_app.queryState != 0 || g_app.dirTotalSize == 0 || g_app.entries.empty()) return;

    const float leftMargin  = 210.0f; // 左侧留给总大小汇总标签
    const float rightMargin = 10.0f;
    const float barTop      = 6.0f;
    const float barHeight   = static_cast<float>(std::max(16, height - 12));
    const float availWidth  = static_cast<float>(width) - leftMargin - rightMargin;
    if (availWidth < 60.0f) return;

    static const Gdiplus::Color kPaletteDark[] = {
        Gdiplus::Color(230, 56, 152, 236),
        Gdiplus::Color(230, 232, 108, 74),
        Gdiplus::Color(230, 62, 180, 137),
        Gdiplus::Color(230, 235, 179, 52),
        Gdiplus::Color(230, 168, 118, 232),
        Gdiplus::Color(230, 224, 108, 159),
    };
    static const Gdiplus::Color kPaletteLight[] = {
        Gdiplus::Color(230, 0, 120, 212),
        Gdiplus::Color(230, 216, 75, 48),
        Gdiplus::Color(230, 16, 137, 62),
        Gdiplus::Color(230, 202, 138, 4),
        Gdiplus::Color(230, 136, 78, 208),
        Gdiplus::Color(230, 194, 57, 120),
    };
    const auto* palette = isDark ? kPaletteDark : kPaletteLight;

    float cursorX = leftMargin;
    uint64_t shownBytes = 0;
    size_t maxTop = std::min<size_t>(g_app.entries.size(), 6);

    for (size_t i = 0; i < maxTop; ++i) {
        const auto& e = g_app.entries[i];
        if (e.ratio < 0.025f && i >= 3) break;

        float segW = availWidth * e.ratio;
        if (segW < 4.0f) break;

        BarSegment seg{};
        seg.rect = Gdiplus::RectF(cursorX, barTop, std::max(2.0f, segW - 2.0f), barHeight);
        seg.name = e.name;
        seg.fullPath = g_app.currentPath;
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

    if (g_app.dirTotalSize > shownBytes && cursorX < leftMargin + availWidth - 4.0f) {
        uint64_t rest = g_app.dirTotalSize - shownBytes;
        BarSegment other{};
        other.rect = Gdiplus::RectF(cursorX, barTop, (leftMargin + availWidth) - cursorX, barHeight);
        other.name = L"其他";
        other.size = rest;
        other.ratio = static_cast<float>(static_cast<double>(rest) / static_cast<double>(g_app.dirTotalSize));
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

    // 双缓冲绘制，杜绝闪烁
    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    bool isDark = IsSystemDarkMode();
    RebuildSegments(w, h, isDark);

    Gdiplus::Graphics g(memDc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    // 背景与顶部分割线
    Gdiplus::Color bgColor = isDark ? Gdiplus::Color(255, 32, 32, 32) : Gdiplus::Color(255, 243, 243, 243);
    Gdiplus::Color borderColor = isDark ? Gdiplus::Color(255, 58, 58, 58) : Gdiplus::Color(255, 218, 218, 218);
    Gdiplus::Color textColor = isDark ? Gdiplus::Color(255, 238, 238, 238) : Gdiplus::Color(255, 30, 30, 30);

    g.Clear(bgColor);
    Gdiplus::Pen borderPen(borderColor, 1.0f);
    g.DrawLine(&borderPen, 0, 0, w, 0);

    Gdiplus::FontFamily fontFamily(L"Segoe UI");
    Gdiplus::Font titleFont(&fontFamily, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font segFont(&fontFamily, 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));

    Gdiplus::StringFormat sf;
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    // 左侧状态 / 总占用文字
    std::wstring leftLabel;
    if (g_app.queryState == 1) {
        leftLabel = L"正在极速扫描 NTFS 索引...";
    } else if (g_app.queryState == 0) {
        if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(g_app.segments.size())) {
            const auto& seg = g_app.segments[static_cast<size_t>(g_app.hoveredIdx)];
            std::wostringstream oss;
            oss << seg.name << L" · " << FormatBytes(seg.size)
                << L" (" << std::fixed << std::setprecision(1) << (seg.ratio * 100.0f) << L"%)";
            leftLabel = oss.str();
        } else {
            leftLabel = L"当前目录总计: " + FormatBytes(g_app.dirTotalSize);
        }
    } else {
        leftLabel = L"空间条 (仅支持本地 NTFS 盘)";
    }

    Gdiplus::RectF labelRect(10.0f, 0.0f, 195.0f, static_cast<float>(h));
    g.DrawString(leftLabel.c_str(), -1, &titleFont, labelRect, &sf, &textBrush);

    // 绘制各子项彩色占比条
    for (size_t i = 0; i < g_app.segments.size(); ++i) {
        const auto& seg = g_app.segments[i];
        Gdiplus::SolidBrush segBrush(seg.color);
        g.FillRectangle(&segBrush, seg.rect);

        if (static_cast<int>(i) == g_app.hoveredIdx) {
            Gdiplus::Pen hiPen(Gdiplus::Color(255, 255, 255, 255), 1.5f);
            g.DrawRectangle(&hiPen, seg.rect);
        }

        // 宽度足够时在色块内显示名称与百分比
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

void UpdateDockAndData() {
    if (!g_app.barEnabled) {
        ShowWindow(g_app.hwndBar, SW_HIDE);
        return;
    }

    HWND fg = GetForegroundWindow();
    if (fg == nullptr) return;

    HWND explorerHwnd = nullptr;
    if (fg == g_app.hwndBar) {
        explorerHwnd = g_app.targetExplorer;
    } else {
        wchar_t cls[64] = {};
        if (GetClassNameW(fg, cls, ARRAYSIZE(cls)) > 0 && _wcsicmp(cls, L"CabinetWClass") == 0) {
            explorerHwnd = fg;
        }
    }

    if (!explorerHwnd || !IsWindow(explorerHwnd) || IsIconic(explorerHwnd)) {
        ShowWindow(g_app.hwndBar, SW_HIDE);
        return;
    }

    g_app.targetExplorer = explorerHwnd;

    std::wstring path;
    if (GetExplorerActivePath(explorerHwnd, path)) {
        g_app.currentPath = path;
        g_app.queryState = g_app.volumes.Query(path, g_app.dirTotalSize, g_app.entries);
    } else {
        g_app.queryState = 2;
        g_app.entries.clear();
    }

    RECT expRc{};
    if (FAILED(DwmGetWindowAttribute(explorerHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
        GetWindowRect(explorerHwnd, &expRc);
    }

    int barW = std::max(280, static_cast<int>(expRc.right - expRc.left) - 2);
    int barX = expRc.left + 1;
    int barY = expRc.bottom - kBarHeightBase - 1;

    SetWindowPos(
        g_app.hwndBar, HWND_TOPMOST,
        barX, barY, barW, kBarHeightBase,
        SWP_NOACTIVATE | SWP_SHOWWINDOW
    );
    InvalidateRect(g_app.hwndBar, nullptr, FALSE);
}

LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_TIMER:
            if (wParam == kTimerPollId) UpdateDockAndData();
            return 0;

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
                AppendMenuW(menu, MF_STRING | (g_app.barEnabled ? MF_CHECKED : 0),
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
                g_app.barEnabled = !g_app.barEnabled;
                UpdateDockAndData();
            } else if (LOWORD(wParam) == kMenuExit) {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerPollId);
            Shell_NotifyIconW(NIM_DELETE, &g_app.nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    // 单实例互斥体，防止重复双击启动多个副本
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeBar_ConsumerApp_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    Gdiplus::GdiplusStartupInput gdipInput{};
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    g_app.volumes.StartAll();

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

    // 注册系统托盘图标
    g_app.nid.cbSize = sizeof(g_app.nid);
    g_app.nid.hWnd = g_app.hwndBar;
    g_app.nid.uID = kTrayIconId;
    g_app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_app.nid.uCallbackMessage = WM_TRAYICON;
    g_app.nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_app.nid.szTip, L"FolderSizeBar - 资源管理器实时空间占比条");
    Shell_NotifyIconW(NIM_ADD, &g_app.nid);

    SetTimer(g_app.hwndBar, kTimerPollId, 200, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.volumes.StopAll();
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return 0;
}
