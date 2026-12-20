# FolderSizeBar — Real-Time Disk Space Bar for Windows File Explorer

**English** | [简体中文](#简体中文)

**FolderSizeBar** is a lightweight, single-file native Windows 10 / 11 desktop utility that attaches a real-time, Fluent-style disk space breakdown bar directly to the bottom of your active File Explorer window. Instantly spot large folders and space-hogging files as you browse — no heavy third-party disk scanners required.

Built with native **C++20 / Win32 / Direct2D**, zero external runtime dependencies, and **6-language live UI switching (no restart required)**.

## Key Features

### 1. Instant NTFS `$Mft` + USN Engine & Ultra-Low Footprint
- **Millisecond Directory Analysis**: Reads the NTFS Master File Table (`$Mft`) into a compact 32-byte-per-node in-memory index and tracks live file changes incrementally via the USN Journal.
- **Zero Idle CPU**: Automatically sleeps when no File Explorer window is active and throttles rapid UI events.
- **Windows 11 Multi-Tab Native Support**: Detects the active `ShellTabWindowClass` tab and updates the space bar immediately as you switch tabs.
- **Non-NTFS & Network Drive Fallback**: Displays a clear indicator for exFAT, FAT32, or network shares, with on-demand single-level scanning by clicking the left label.

### 2. External / USB Drive Friendly & Safe Eject
- **Zero Persistent Volume Locks**: Skips external and removable drives at startup so Windows "Safely Remove Hardware" is never blocked.
- **Lag-Free Browsing**: Single-clicking an external drive in *This PC* does not trigger a scan. When you open an external drive, FolderSizeBar yields 450 ms to File Explorer and builds a snapshot at Windows' lowest disk I/O priority (`THREAD_MODE_BACKGROUND_BEGIN`), closing the volume handle immediately upon completion.
- **Hot-Plug Aware & One-Click Refresh**: Listens to `WM_DEVICECHANGE` for instant handle release, and provides a one-click **Refresh Current Drive Index** action in both the tray menu and left-label menu.

### 3. 6-Language UI with Restart-Free Live Switching
- Launches in **English** by default and supports **6 international languages** out of the box:
  - **English** (Default)
  - **简体中文** (Simplified Chinese)
  - **繁體中文** (Traditional Chinese)
  - **日本語** (Japanese)
  - **한국어** (Korean)
  - **Español** (Spanish)
- Switch languages anytime in **Settings → Behavior & Filter → Display Language** — the bar, tooltips, context menus, tray menu, 4-view popup, and Settings window all update **instantly without restarting**.

### 4. Four-View Breakdown Popup & Keyboard Navigation
Click the left label (or trigger via your custom mouse binding) to open the interactive breakdown popup with clickable breadcrumb navigation:
- **Subitems**: Visual bar chart of the largest subfolders and files in the current directory.
- **Recursive Top Files**: Surfaces the largest files buried across all nested subdirectories.
- **By File Category**: Groups space usage into Video, Images, Audio, Archives & Images, Apps & System, Documents, Code & Config, and Other.
- **By File Extension**: Ranks exact extensions such as `.mp4`, `.zip`, `.iso`, `.mkv`, etc.
- **Shortcuts**: `1`–`4` switch views, `Backspace` navigates to parent folder, `F5` refreshes the drive index, `Esc` closes the popup, and `Alt+Shift+S` globally shows/hides the bar.

### 5. Single-Click Selected Item Property Bar
- Single-click any file or folder in File Explorer to temporarily display its detailed metadata right in the bar (size, item counts, file type, modified/created dates, attributes, extension, etc.).
- Customize which fields appear and drag to reorder them in **Settings → Property Bar**.

### 6. Deep Customization, Full Dark Mode & Per-Monitor DPI v2
- **Visual Styles & Palettes**: 4 bar styles (Flat, Gradient, Pill, Wireframe), 5 color palettes, customizable height, opacity, corner radius, segment gap, border toggle, and segment label display (Percentage / Size / Both / None).
- **Rich Font Picker**: Pinned CJK and English fonts plus automatic enumeration of all fonts installed on your Windows system.
- **Custom Mouse Actions**: Independently configure Left-Click, Middle-Click, and Right-Click on bar segments (Open folder, Open in new window, Select in Explorer, Copy path, Open breakdown popup, Show quick menu, Show native Windows context menu, or None).
- **Directory Ignore Rules & Presets**: One-click presets for common noise folders (`node_modules` / `.git`, build outputs, Windows system caches, temp/recycle folders, media caches) plus toggles to ignore Hidden and System items.
- **Consistent Light & Dark Settings UI**: Full dark-mode styling across tabs, buttons, dropdowns, and inputs, with real-time preview, auto-hide when switching to other apps, and `.ini` configuration import/export.
- **Per-Monitor DPI v2**: Crisp rendering across multi-monitor setups with different scaling factors.

### 7. Non-Intrusive Z-Order & Reliability
- **Never Covers Context Menus**: Positioned directly above its anchor Explorer window (never using global `WS_EX_TOPMOST`), ensuring right-click menus and dialogs in File Explorer always stay on top.
- **4 KB Shared-Memory Crash Guardian**: Lightweight `--crash-monitor` watchdog writes diagnostic reports only if an unexpected crash occurs.
- **Elevated Autostart**: Optional Windows Task Scheduler registration for seamless startup with UAC-free NTFS `$Mft` access.

## Quick Start & Build

### Download via GitHub Actions (Recommended)
1. Fork or clone this repository on GitHub.
2. Push to `main` or manually run the **Build FolderSizeBar (Windows x64)** workflow under the **Actions** tab.
3. Download the compiled `FolderSizeBar.exe` from the workflow Artifacts and run it (run as Administrator for NTFS `$Mft` speed).

### Build Locally (Windows MSVC x64)
Open **x64 Native Tools Command Prompt for VS 2022** and run:
```bat
build_consumer.bat
```
Or compile directly:
```bat
cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX FolderSizeBar_App.cpp /Fe:FolderSizeBar.exe /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib comctl32.lib comdlg32.lib dwmapi.lib uxtheme.lib shlwapi.lib d2d1.lib dwrite.lib windowscodecs.lib advapi32.lib
```

## File Structure
- `FolderSizeBar_App.cpp` — Complete Win32/Direct2D UI, 6-language i18n engine, Settings window, 4-view popup, tray icon, and crash guardian.
- `mft_volume_engine.h` — Header-only NTFS `$Mft` + USN Journal real-time indexing engine.
- `FolderSizeBar.manifest` — Windows 10/11 Per-Monitor DPI v2 & Common Controls v6 manifest.
- `build_consumer.bat` — Local one-click MSVC x64 build script.
- `.github/workflows/build-windows-exe.yml` — Hardened GitHub Actions CI workflow with concurrency control and timeouts.

---

<a id="简体中文"></a>

# 简体中文

**FolderSizeBar** 是一款专为 Windows 10 / 11 文件资源管理器打造的轻量级单文件桌面工具。它会在当前活动资源管理器底部实时显示各子文件夹与大文件的磁盘空间占比，帮助你一眼定位占用空间的目录与文件，无需再打开笨重的第三方磁盘扫描软件。

单文件原生 **C++20 / Win32 / Direct2D** 编写，零外部运行时依赖，支持 **6 国语言免重启实时切换**，双击即用。

## 核心功能与特性

### 1. 极速 NTFS `$Mft` + USN 引擎与极致低占用
- **毫秒级目录分析**：直接读取 NTFS 主文件表并在内存中维护 32 字节紧凑索引，切换目录毫秒级响应，后台通过 USN 日志增量同步文件变化。
- **零空闲 CPU 占用**：无资源管理器处于前台时后台线程自动休眠，高频界面事件自动节流合并。
- **Windows 11 多标签页适配**：自动识别当前激活的资源管理器标签页，切换标签即刻同步空间分布。
- **非 NTFS 卷与网盘轻量兜底**：遇到 exFAT、FAT32 或网络共享路径时给出明确提示，点击左侧标签可按需执行单层快速统计。

### 2. 外接移动硬盘友好与安全弹出
- **零常驻锁定**：启动时跳过外接/可移动磁盘，不会持续占用卷句柄导致“无法安全弹出硬件”。
- **不卡顿打开移动硬盘**：在「此电脑」中单击选中移动硬盘不触发扫描；双击进入目录后先让出 450ms 给资源管理器完成加载，再以 Windows 内核最低磁盘 I/O 优先级（`THREAD_MODE_BACKGROUND_BEGIN`）静默建立快照，扫描完毕立即释放句柄。
- **热插拔感知与一键刷新**：监听系统 `WM_DEVICECHANGE` 硬件移除通知，随时安全弹出；右键左侧标签或托盘菜单可随时「刷新当前盘索引」。

### 3. 六国语言免重启实时切换
- 程序启动默认显示 **English**，内置 **6 种常用国际语言**：
  - **English**（默认）
  - **简体中文**
  - **繁體中文**
  - **日本語**
  - **한국어**
  - **Español**
- 在 **设置 → 交互与过滤 → 显示语言** 中随时切换，空间条、提示气泡、右键菜单、托盘菜单、四视图占比弹窗及设置窗口均**即时生效，无需重启程序**。

### 4. 四视图目录占比弹窗与键盘导航
点击左侧标签或通过自定义鼠标键呼出可视化占比弹窗，支持面包屑快速跳转上级目录：
- **子项空间排行**：直观条形图展示当前目录 Top 子文件夹与文件。
- **递归 Top 大文件**：跨多层子目录直接揪出体积最大的文件。
- **按文件大类分布**：自动汇总视频、图片、音频、压缩与镜像、程序与系统、文档、代码与配置、其他类别占比。
- **按扩展名分布**：精确统计 `.mp4`、`.zip`、`.iso` 等后缀的空间占用。
- **快捷操作**：`1`–`4` 切换视图，`Backspace` 返回上级，`F5` 刷新当前盘索引，`Esc` 关闭弹窗，`Alt+Shift+S` 全局显隐空间条。

### 5. 单击选中文件/文件夹属性栏
- 在资源管理器中单击任意文件或文件夹时，空间条可自动切换为详情模式，直观展示大小、子项数量、类型、修改/创建时间、属性、扩展名等信息。
- 支持在 **设置 → 选中属性栏** 中勾选字段并拖拽调整显示顺序。

### 6. 深度个性化、全深色模式与多显示器 DPI v2
- **外观与字体**：支持 4 种条形样式（扁平 / 渐变 / 胶囊 / 线框）、5 套配色方案、自定义高度/透明度/圆角/间距/边框，以及分段内文字显示方式（占比 / 大小 / 占比+大小 / 不显示）；内置常见中英文字体并自动读取系统全部已安装字体。
- **自定义鼠标交互**：左键、中键、右键均可独立绑定操作（进入目录、新窗口打开、定位选中、复制路径、打开占比弹窗、显示快捷菜单、调用系统原生右键菜单、无操作）。
- **目录忽略规则与快捷预设**：内置 5 组一键预设规则（开发依赖、构建产物、系统缓存、临时与回收站、媒体缓存），支持独立开关忽略隐藏项与系统项。
- **深浅色主题统一与配置导入导出**：设置窗口全面适配浅色/深色主题（含按钮、选项卡、下拉框与输入框），支持实时预览、切换其他应用自动隐藏，以及 `.ini` 配置文件导入/导出。
- **多显示器独立 DPI 适配**：完整支持 Per-Monitor DPI v2，在不同缩放比例的屏幕间移动清晰无模糊。

### 7. 不遮挡菜单与高可靠守护
- **不遮挡资源管理器右键菜单**：空间条不再使用全局置顶（`WS_EX_TOPMOST`），而是精确附着于目标资源管理器窗口之上，右键菜单始终正常浮于最前。
- **4 KB 共享内存崩溃守护**：内置轻量 `--crash-monitor` 守护进程，异常退出时自动生成诊断报告。
- **高权限开机自启**：支持通过 Windows 任务计划程序静默开机自启，免去每次手动确认 UAC。

## 快速构建与使用

1. 将仓库中的文件上传至 GitHub，进入 **Actions** 页面运行 **Build FolderSizeBar (Windows x64)** 工作流即可自动编译出 `FolderSizeBar.exe`（工作流已内置防卡死超时与并发自动取消机制）。
2. 如需本地编译，在 **x64 Native Tools Command Prompt for VS 2022** 中运行 `build_consumer.bat` 即可。
3. 首次运行建议右键以管理员身份启动，以启用极速 NTFS `$Mft` 索引能力；可在托盘右键菜单开启「开机自动启动」与打开「个性化设置」。