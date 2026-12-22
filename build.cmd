@echo off
rem Builds RemeySnap.exe with the Visual Studio C++ tools.
setlocal
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
set "VS="
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
    echo Visual Studio C++ tools not found.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
rem A running copy keeps the exe locked.
if exist RemeySnap.exe "%~dp0RemeySnap.exe" --quit
rc /nologo /fo build\app.res src\app.rc || exit /b 1
cl /nologo /utf-8 /W4 /O2 /MT /DUNICODE /D_UNICODE /Fobuild\ src\remeysnap.cpp build\app.res /Fe:RemeySnap.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:NO user32.lib gdi32.lib shell32.lib shcore.lib dwmapi.lib secur32.lib advapi32.lib gdiplus.lib || exit /b 1
