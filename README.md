# FolderSizeBar 独立桌面版（普通用户双击即用）

## 零环境一键生成 FolderSizeBar.exe（推荐，无需安装 Visual Studio）
1. 在 GitHub 新建一个仓库（私有即可），将本压缩包内全部文件上传到仓库根目录。
2. 打开仓库顶部的 **Actions** 页面，点击 **Build FolderSizeBar.exe (Windows x64)** -> **Run workflow**。
3. 等待约 1 分钟，在页面下方 **Artifacts** 中下载 `FolderSizeBar-Windows-x64`，解压得到 `FolderSizeBar.exe`。
4. 直接双击 `FolderSizeBar.exe`（自动弹出 UAC 提权确认），打开任意本地 NTFS 文件夹即可在资源管理器底部看到实时彩色空间占比条。

## 本机编译（如已安装 Visual Studio 2022）
在 `x64 Native Tools Command Prompt for VS 2022` 中运行 `build_consumer.bat` 即可生成 `FolderSizeBar.exe`。
