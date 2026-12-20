// ============================================================================
// FolderSizeBar 独立桌面版 v1.1 (已修复中文乱码与 UI 卡死问题)
// ============================================================================
// 编译命令 (MSVC x64，务必包含 /utf-8 避免中文乱码):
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

constexpr UINT WM_TRAYICON       = WM_APP + 1;
constexpr UINT WM_APP_SYNC_UI    = WM_APP + 2;
constexpr UINT kTrayIconId       = 1;
constexpr UINT kMenuToggleBar    = 2001;
constexpr UINT kMenuExit         = 2002;
constexpr int  kBarHeightBase    = 36;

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

    // 返回值: 0=成功, 1=正在扫描, 2=不支持或未找到 (仅取 Top 16 极速返回)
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
    std::atomic<int> scanningCount_{ 0 };
};

// ----------------------------------------------------------------------------
// 辅助工具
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

// 仅在后台工作线程中调用，绝不阻塞 UI 线程
bool GetExplorerActivePath(IShellWindows* pShellWindows, HWND explorerHwnd, std::wstring& outPath) {
    outPath.clear();
    if (!pShellWindows) return false;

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
                BSTR bstrUrl = nullptr;
                if (SUCCEEDED(pBrowser->get_LocationURL(&bstrUrl)) && bstrUrl) {
                    wchar_t localPath[MAX_PATH * 2] = {};
                    DWORD cch = ARRAYSIZE(localPath);
                    if (SUCCEEDED(PathCreateFromUrlW(bstrUrl, localPath, &cch, 0))) {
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

    if (!fallbackPath.empty()) {
        outPath = fallbackPath;
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// UI 快照与无阻塞渲染状态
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

struct UiSnapshot {
    bool                                   visible      = false;
    RECT                                   dockRect{};
    std::wstring                           currentPath;
    uint64_t                               dirTotalSize = 0;
    int                                    queryState   = 2; // 0=OK, 1=Scanning, 2=Unsupported
    std::vector<fsbar::engine::ChildEntry> entries;
};

struct AppState {
    EmbeddedVolumeManager volumes;
    HWND                  hwndBar = nullptr;
    NOTIFYICONDATAW       nid{};
    std::atomic<bool>     barEnabled{ true };
    std::atomic<bool>     running{ false };
    std::thread           pollThread;

    std::mutex            snapMutex;
    UiSnapshot            sharedSnap;     // 后台线程写入，UI 线程读取

    // 以下仅由 UI 线程访问，无需加锁
    UiSnapshot            uiSnap;
    RECT                  lastAppliedRect{};
    bool                  lastVisible = false;
    std::vector<BarSegment> segments;
    int                   hoveredIdx  = -1;
};

static AppState g_app;

// ----------------------------------------------------------------------------
// 后台轮询线程：独立执行 COM 路径获取与目录查询，彻底解放 UI 线程
// ----------------------------------------------------------------------------
void BackgroundPollLoop() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    IShellWindows* pShellWindows = nullptr;
    CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));

    HWND lastExplorer = nullptr;
    std::wstring lastPath;
    auto lastQueryTime = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    int lastQueryState = 2;
    uint64_t lastTotal = 0;
    std::vector<fsbar::engine::ChildEntry> lastEntries;

    while (g_app.running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        if (!g_app.running.load()) break;

        UiSnapshot next{};
        if (!g_app.barEnabled.load()) {
            next.visible = false;
        } else {
            HWND fg = GetForegroundWindow();
            HWND explorerHwnd = nullptr;
            if (fg == g_app.hwndBar) {
                explorerHwnd = lastExplorer;
            } else if (fg != nullptr) {
                wchar_t cls[64] = {};
                if (GetClassNameW(fg, cls, ARRAYSIZE(cls)) > 0 && _wcsicmp(cls, L"CabinetWClass") == 0) {
                    explorerHwnd = fg;
                }
            }

            if (explorerHwnd && IsWindow(explorerHwnd) && !IsIconic(explorerHwnd)) {
                lastExplorer = explorerHwnd;
                next.visible = true;

                RECT expRc{};
                if (FAILED(DwmGetWindowAttribute(explorerHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &expRc, sizeof(expRc)))) {
                    GetWindowRect(explorerHwnd, &expRc);
                }
                int barW = std::max(280, static_cast<int>(expRc.right - expRc.left) - 2);
                next.dockRect.left   = expRc.left + 1;
                next.dockRect.top    = expRc.bottom - kBarHeightBase - 1;
                next.dockRect.right  = next.dockRect.left + barW;
                next.dockRect.bottom = next.dockRect.top + kBarHeightBase;

                if (!pShellWindows) {
                    CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pShellWindows));
                }

                std::wstring path;
                bool hasPath = GetExplorerActivePath(pShellWindows, explorerHwnd, path);
                auto now = std::chrono::steady_clock::now();
                auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastQueryTime).count();

                // 仅在路径切换、仍在扫描或超过 1.2 秒时刷新数据，避免高频重复计算
                if (!hasPath) {
                    lastPath.clear();
                    lastQueryState = 2;
                    lastTotal = 0;
                    lastEntries.clear();
                } else if (path != lastPath || lastQueryState == 1 || elapsedMs >= 1200) {
                    lastPath = path;
                    lastQueryTime = now;
                    lastQueryState = g_app.volumes.QueryTop(path, lastTotal, lastEntries);
                }

                next.currentPath  = lastPath;
                next.queryState   = lastQueryState;
                next.dirTotalSize = lastTotal;
                next.entries      = lastEntries;
            } else {
                next.visible = false;
            }
        }

        {
            std::lock_guard lock(g_app.snapMutex);
            g_app.sharedSnap = std::move(next);
        }
        if (g_app.hwndBar && IsWindow(g_app.hwndBar)) {
            PostMessageW(g_app.hwndBar, WM_APP_SYNC_UI, 0, 0);
        }
    }

    if (pShellWindows) pShellWindows->Release();
    CoUninitialize();
}

// ----------------------------------------------------------------------------
// UI 渲染逻辑 (纯内存毫秒级绘制)
// ----------------------------------------------------------------------------
void RebuildSegments(int width, int height, bool isDark) {
    g_app.segments.clear();
    const auto& snap = g_app.uiSnap;
    if (snap.queryState != 0 || snap.dirTotalSize == 0 || snap.entries.empty()) return;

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
    size_t maxTop = std::min<size_t>(snap.entries.size(), 6);

    for (size_t i = 0; i < maxTop; ++i) {
        const auto& e = snap.entries[i];
        if (e.ratio < 0.025f && i >= 3) break;

        float segW = availWidth * e.ratio;
        if (segW < 4.0f) break;

        BarSegment seg{};
        seg.rect = Gdiplus::RectF(cursorX, barTop, std::max(2.0f, segW - 2.0f), barHeight);
        seg.name = e.name;
        seg.fullPath = snap.currentPath;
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

    if (snap.dirTotalSize > shownBytes && cursorX < leftMargin + availWidth - 4.0f) {
        uint64_t rest = snap.dirTotalSize - shownBytes;
        BarSegment other{};
        other.rect = Gdiplus::RectF(cursorX, barTop, (leftMargin + availWidth) - cursorX, barHeight);
        other.name = L"其他";
        other.size = rest;
        other.ratio = static_cast<float>(static_cast<double>(rest) / static_cast<double>(snap.dirTotalSize));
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

    Gdiplus::Color bgColor     = isDark ? Gdiplus::Color(255, 32, 32, 32)   : Gdiplus::Color(255, 243, 243, 243);
    Gdiplus::Color borderColor = isDark ? Gdiplus::Color(255, 58, 58, 58)   : Gdiplus::Color(255, 218, 218, 218);
    Gdiplus::Color textColor   = isDark ? Gdiplus::Color(255, 238, 238, 238): Gdiplus::Color(255, 30, 30, 30);

    g.Clear(bgColor);
    Gdiplus::Pen borderPen(borderColor, 1.0f);
    g.DrawLine(&borderPen, 0, 0, w, 0);

    // 优先使用微软雅黑 UI 字体，确保中文与数字清晰无乱码
    Gdiplus::FontFamily fontFamily(L"Microsoft YaHei UI");
    Gdiplus::Font titleFont(&fontFamily, 9.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
    Gdiplus::Font segFont(&fontFamily, 8.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPoint);
    Gdiplus::SolidBrush textBrush(textColor);
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));

    Gdiplus::StringFormat sf;
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    const auto& snap = g_app.uiSnap;
    std::wstring leftLabel;
    if (snap.queryState == 1) {
        leftLabel = L"正在极速扫描 NTFS 索引...";
    } else if (snap.queryState == 0) {
        if (g_app.hoveredIdx >= 0 && g_app.hoveredIdx < static_cast<int>(g_app.segments.size())) {
            const auto& seg = g_app.segments[static_cast<size_t>(g_app.hoveredIdx)];
            std::wostringstream oss;
            oss << seg.name << L" · " << FormatBytes(seg.size)
                << L" (" << std::fixed << std::setprecision(1) << (seg.ratio * 100.0f) << L"%)";
            leftLabel = oss.str();
        } else {
            leftLabel = L"当前目录总计: " + FormatBytes(snap.dirTotalSize);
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

void ApplySnapshotOnUiThread(HWND hwnd) {
    {
        std::lock_guard lock(g_app.snapMutex);
        g_app.uiSnap = g_app.sharedSnap;
    }

    if (!g_app.uiSnap.visible) {
        if (g_app.lastVisible) {
            ShowWindow(hwnd, SW_HIDE);
            g_app.lastVisible = false;
        }
        return;
    }

    const RECT& r = g_app.uiSnap.dockRect;
    bool rectChanged = !g_app.lastVisible ||
                       r.left != g_app.lastAppliedRect.left ||
                       r.top != g_app.lastAppliedRect.top ||
                       r.right != g_app.lastAppliedRect.right ||
                       r.bottom != g_app.lastAppliedRect.bottom;

    if (rectChanged) {
        SetWindowPos(
            hwnd, HWND_TOPMOST,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            SWP_NOACTIVATE | SWP_SHOWWINDOW
        );
        g_app.lastAppliedRect = r;
        g_app.lastVisible = true;
    }

    InvalidateRect(hwnd, nullptr, FALSE);
}

LRESULT CALLBACK BarWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_APP_SYNC_UI:
            ApplySnapshotOnUiThread(hwnd);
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
            } else if (LOWORD(wParam) == kMenuExit) {
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_DESTROY:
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

    g_app.volumes.StartAll();
    g_app.running.store(true);
    g_app.pollThread = std::thread(BackgroundPollLoop);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app.running.store(false);
    if (g_app.pollThread.joinable()) g_app.pollThread.join();
    g_app.volumes.StopAll();

    Gdiplus::GdiplusShutdown(gdipToken);
    if (hMutex) CloseHandle(hMutex);
    return 0;
}