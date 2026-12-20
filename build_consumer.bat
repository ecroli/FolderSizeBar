@echo off
where cl >nul 2>&1 || (echo Please run in x64 Native Tools Command Prompt for VS & exit /b 1)
cl /nologo /utf-8 /std:c++20 /O2 /EHsc /W4 /DUNICODE /D_UNICODE FolderSizeBar_App.cpp ^
   user32.lib gdi32.lib gdiplus.lib ole32.lib oleaut32.lib shell32.lib shlwapi.lib advapi32.lib dwmapi.lib ^
   /link /SUBSYSTEM:WINDOWS /OUT:FolderSizeBar.exe
if errorlevel 1 exit /b 1
mt.exe -manifest FolderSizeBar.manifest -outputresource:FolderSizeBar.exe;1
del /Q *.obj >nul 2>&1
echo [SUCCESS] FolderSizeBar.exe is ready! Double-click to run.
