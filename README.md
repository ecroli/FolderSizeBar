# FolderSizeBar — Real-Time Disk Space Bar for Windows File Explorer

**English** | [简体中文](#简体中文)

**FolderSizeBar** is a lightweight, single-file native Windows 10 / 11 desktop utility that attaches a real-time, Fluent-style disk space breakdown bar directly to the bottom of your active File Explorer window. Instantly spot large folders and space-hogging files as you browse — no heavy third-party disk scanners required.

Built with native **C++20 / Win32 / GDI+**, zero external runtime dependencies, preset **Scarecrow** app & tray icons, **translucent hover guide bubbles**, and **6-language live UI switching (no restart required)**.

## 1-Click Download & Run (No Compilation Needed)

* **Option A — Direct `.exe` Download (Fastest)**: Open the **Releases** page on the right side of this repository and download **`FolderSizeBar.exe`** directly (no GitHub login required).

* **Option B — Download Repository ZIP**: Click the green **`Code` → `Download ZIP`** button, extract the archive, and double-click **`dist/FolderSizeBar.exe`** directly (automatically kept up to date by GitHub Actions on every push).

* **Recommended**: Right-click `FolderSizeBar.exe` → **Run as administrator** on first launch to unlock millisecond NTFS `$Mft` indexing, or enable **Auto-Start** in Settings for UAC-free startup via Windows Task Scheduler.

## Key Features

### 1. Instant NTFS `$Mft` + USN Engine & Ultra-Low Footprint

* **Millisecond Directory Analysis**: Reads the NTFS Master File Table (`$Mft`) into a compact 32-byte-per-node in-memory index and tracks live file changes incrementally via the USN Journal.

* **Zero Idle CPU**: Automatically sleeps when no File Explorer window is active and throttles rapid UI events.

* **Windows 11 Multi-Tab Native Support**: Detects the active `ShellTabWindowClass` tab and updates the space bar immediately as you switch tabs.

* **Non-NTFS & Network Drive Fallback**: Displays a clear indicator for exFAT, FAT32, or network shares, with on-demand single-level scanning by clicking the left label.

### 2. External / USB Drive Friendly & Safe Eject

* **Zero Persistent Volume Locks**: Skips external and removable drives at startup so Windows "Safely Remove Hardware" is never blocked.

* **Lag-Free Browsing**: Single-clicking an external drive in *This PC* does not trigger a scan. When you open an external drive, FolderSizeBar yields 450 ms to File Explorer and builds a snapshot at Windows' lowest disk I/O priority (`THREAD_MODE_BACKGROUND_BEGIN`), closing the volume handle immediately upon completion.

* **Hot-Plug Aware & One-Click Refresh**: Listens to `WM_DEVICECHANGE` for instant handle release, and provides a one-click **Refresh Current Drive Index** action in both the tray menu and left-label menu.

### 3. 6-Language UI with Restart-Free Live Switching

* Launches in **English** by default and supports **6 international languages** out of the box:

  * **English** (Default) · **简体中文** · **繁體中文** · **日本語** · **한국어** · **Español**

* Switch languages anytime in **Settings → Behavior & Filter → Display Language** — the bar, hover guide bubbles, tooltips, context menus, tray menu, 4-view popup, and Settings window all update **instantly without restarting**.

### 4. Translucent Hover Guide Bubbles & Preset Scarecrow Icons

* **Translucent Hover Guide Bubbles**: Hover over different functional areas on the Space Bar, 4-view breakdown popup, or Settings window to pop up a sleek, per-pixel translucent frosted guide bubble explaining how each feature works — never steals focus or blocks clicks. Toggle on/off anytime in **Settings → Behavior & Filter → Hover guide bubbles**.

* **Built-in Scarecrow Icon Suite**: Uses a crisp, high-DPI procedural **Scarecrow** icon by default for the app window, space bar, and all 5 tray states (Active, Indexing, Idle, Property Mode, Error — each with a color-coded status badge). Custom `.ico/.png/.bmp` overrides remain supported in Settings.

### 5. Four-View Breakdown Popup & Keyboard Navigation

Click the left label (or trigger via your custom mouse binding) to open the interactive breakdown popup with clickable breadcrumb navigation:

* **Subitems**: Visual bar chart of the largest subfolders and files in the current directory.

* **Recursive Top Files**: Surfaces the largest files buried across all nested subdirectories.

* **By File Category**: Groups space usage into Video, Images, Audio, Archives & Images, Apps & System, Documents, Code & Config, and Other.

* **By File Extension**: Ranks exact extensions such as `.mp4`, `.zip`, `.iso`, `.mkv`, etc.

* **Shortcuts**: `1`–`4` switch views, `Backspace` navigates to parent folder, `F5` refreshes the drive index, `Esc` closes the popup, and `Alt+Shift+S` globally shows/hides the bar.

### 6. Single-Click Selected Item Property Bar

* Single-click any file or folder in File Explorer to temporarily display its detailed metadata right in the bar (size, item counts, file type, modified/created dates, attributes, path, etc.).

* Customize which fields appear and drag to reorder them in **Settings → Property Bar**.

### 7. Deep Customization, Full Dark Mode & Flicker-Free Tracking

* **Zero-Flicker / Zero-Dim Drag & Switch**: Disables DWM fade transitions (`DWMWA_TRANSITIONS_FORCEDISABLED`), skips cloaked/hidden system windows in Z-order walks, uses `SWP_NOZORDER | SWP_NOREDRAW` during pure dragging, and smooths transient shell focus transitions.

* **Never Covers Context Menus**: Positioned directly above its anchor Explorer window (never global `WS_EX_TOPMOST`), ensuring right-click menus in File Explorer always stay on top.

* **Visual Styles & Palettes**: 4 bar styles (Flat, Gradient, Pill, Wireframe), 5 color palettes, customizable height, opacity, corner radius, segment gap, border toggle, and segment label display.

* **Custom Mouse Actions & Directory Ignore Presets**: Independently configure Left/Middle/Right click on bar segments; one-click presets for common noise folders plus Hidden/System toggles.

* **Consistent Light/Dark Settings UI & Per-Monitor DPI v2**: Full dark-mode styling, live preview, auto-hide on focus loss, `.ini` import/export, 4 KB shared-memory crash guardian, and crisp multi-monitor DPI scaling.

## Build From Source (Optional)

Open **x64 Native Tools Command Prompt for VS 2022** and run `build_consumer.bat`.

<a id="简体中文"></a>

# 简体中文

**FolderSizeBar** 是一款专为 Windows 10 / 11 文件资源管理器打造的轻量级单文件桌面工具。它会在当前活动资源管理器底部实时显示各子文件夹与大文件的磁盘空间占比，帮助你一眼定位占用空间的目录与文件，无需再打开笨重的第三方磁盘扫描软件。

单文件原生 **C++20 / Win32 / GDI+** 编写，零外部运行时依赖，内置 **稻草人** 预设图标、**悬浮半透明功能引导泡泡** 以及 **6 国语言免重启实时切换**，下载即用。

## 零编译一键下载使用

* **方式一（推荐）：在 Releases 页面直接下载**：点击仓库右侧 **Releases**，直接下载最新编译好的 **`FolderSizeBar.exe`**（无需登录 GitHub 账号）。

* **方式二：下载仓库代码压缩包直接用**：点击仓库绿色按钮 **`Code` → `Download ZIP`** 下载压缩包并解压，直接双击里面的 **`dist/FolderSizeBar.exe`** 即可运行（GitHub Actions 每次构建后都会自动更新该文件）。

* **首次运行建议**：右键「以管理员身份运行」以启用毫秒级 NTFS `$Mft` 索引；随后可在设置中勾选「开机自启」，通过系统任务计划程序静默启动。

## 核心功能与特性

### 1. 极速 NTFS `$Mft` + USN 引擎与极致低占用

* **毫秒级目录分析**：直接读取 NTFS 主文件表并在内存中维护 32 字节紧凑索引，切换目录毫秒级响应，后台通过 USN 日志增量同步文件变化。

* **零空闲 CPU 占用**：无资源管理器处于前台时后台线程自动休眠，高频界面事件自动节流合并。

* **Windows 11 多标签页适配**：自动识别当前激活的资源管理器标签页，切换标签即刻同步空间分布。

* **非 NTFS 卷与网盘轻量兜底**：遇到 exFAT、FAT32 或网络共享路径时给出明确提示，点击左侧标签可按需执行单层快速统计。

### 2. 外接移动硬盘友好与安全弹出

* **零常驻锁定**：启动时跳过外接/可移动磁盘，不会持续占用卷句柄导致“无法安全弹出硬件”。

* **不卡顿打开移动硬盘**：在「此电脑」中单击选中移动硬盘不触发扫描；双击进入目录后先让出 450ms 给资源管理器完成加载，再以 Windows 内核最低磁盘 I/O 优先级（`THREAD_MODE_BACKGROUND_BEGIN`）静默建立快照，扫描完毕立即释放句柄。

* **热插拔感知与一键刷新**：监听系统 `WM_DEVICECHANGE` 硬件移除通知，随时安全弹出；右键左侧标签或托盘菜单可随时「刷新当前盘索引」。

### 3. 六国语言免重启实时切换

* 程序启动默认显示 **English**，内置 **6 种常用国际语言**：**English**（默认）、**简体中文**、**繁體中文**、**日本語**、**한국어**、**Español**。

* 在 **设置 → 交互与过滤 → 显示语言** 中随时切换，空间条、引导泡泡、右键菜单、托盘菜单、四视图弹窗及设置窗口均**即时生效，无需重启程序**。

### 4. 悬浮半透明引导泡泡与稻草人预设图标

* **悬浮半透明功能引导泡泡**：鼠标悬停在空间条、四视图占比弹窗或设置窗口的不同功能区域时，自动弹出圆角毛玻璃半透明泡泡，直观说明该功能的作用与用法（不抢焦点、不拦截点击），并可在 **设置 → 交互与过滤 → 悬停功能引导泡泡** 中随时开关。

* **内置稻草人主题图标**：程序窗口、空间条左侧及 5 种托盘状态（活跃、索引中、待机、属性模式、异常）均默认预设矢量抗锯齿**稻草人图标**与彩色状态角标，同时保留自定义 `.ico/.png/.bmp` 替换能力。

### 5. 四视图目录占比弹窗与键盘导航

点击左侧标签或通过自定义鼠标键呼出可视化占比弹窗，支持面包屑快速跳转上级目录：

* **子项空间排行** / **递归 Top 大文件** / **按文件大类分布** / **按扩展名分布**。

* **快捷操作**：`1`–`4` 切换视图，`Backspace` 返回上级，`F5` 刷新当前盘索引，`Esc` 关闭弹窗，`Alt+Shift+S` 全局显隐空间条。

### 6. 单击选中属性栏与丝滑无闪烁跟随

* **选中属性栏**：单击任意文件或文件夹即时展示大小、类型、修改/创建时间、属性等详情，支持在设置中拖拽排序字段。

* **消除拖动/切换变暗与闪烁**：禁用空间条 DWM 淡入淡出过渡动画，过滤隐藏/幽灵窗口避免 Z 序抖动，纯拖动期间采用 `SWP_NOZORDER | SWP_NOREDRAW` 零重绘位移，并平滑处理窗口切换瞬间焦点过渡；始终不遮挡资源管理器右键菜单。

* **深度个性化与高可靠守护**：4 种样式、5 套配色、丰富字体库、左右中键自定义、5 组忽略目录预设、全深浅色设置界面、多显示器 Per-Monitor DPI v2、`.ini` 导入导出及 4 KB 共享内存崩溃守护。