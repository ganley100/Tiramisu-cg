@echo off
rem Builds Chris Game Library for Windows (out\desktop\ChrisGameLibrary.exe)
rem on a Windows PC or the ROG Xbox Ally itself.
rem
rem Needs, once:
rem   - Git for Windows (to get the code)
rem   - Visual Studio 2022 Build Tools (free) with the "Desktop development
rem     with C++" workload and its "C++ Clang tools for Windows" option
rem
rem Then, in the folder you cloned:   tools\build-windows.cmd
rem To package and install it as the full screen home app afterwards:
rem   powershell -ExecutionPolicy Bypass -File tools\install-windows.ps1
setlocal
cd /d "%~dp0.."

where clang-cl >nul 2>nul
if not errorlevel 1 goto have_tools
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto no_vs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
where clang-cl >nul 2>nul
if errorlevel 1 goto no_clang

:have_tools
if not exist out\desktop mkdir out\desktop
echo Building the C libraries...
clang-cl /nologo /c /O2 /MT -Wno-everything src\host\vendor\qrcodegen.c ^
  src\host\vendor\miniz.c src\host\vendor\miniz_tdef.c src\host\vendor\miniz_tinfl.c ^
  src\host\vendor\miniz_zip.c third_party\zstddeclib.c /Foout\desktop\
if errorlevel 1 goto failed
echo Building ChrisGameLibrary.exe (a few minutes)...
clang-cl /nologo /std:c++20 /EHsc /O2 /MT /DUNICODE /D_UNICODE /DNOMINMAX ^
  /D_CRT_SECURE_NO_WARNINGS /D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH /DTIRAMISU_DESKTOP=1 -Wno-everything ^
  src\desktop\main_win32.cpp src\desktop\desktop_stubs.cpp ^
  src\host\ui.cpp src\host\cover_art.cpp src\host\exe_icon.cpp src\host\settings.cpp ^
  src\host\host_log.cpp src\host\audio.cpp src\host\boot_anim.cpp ^
  src\host\steam_client.cpp src\host\steam_install.cpp src\trt\steam_auth.cpp src\trt\steam_library.cpp ^
  src\host\webxfer.cpp src\host\gog_client.cpp src\host\disc_copy.cpp src\host\crash_report.cpp ^
  out\desktop\qrcodegen.obj out\desktop\miniz.obj out\desktop\miniz_tdef.obj ^
  out\desktop\miniz_tinfl.obj out\desktop\miniz_zip.obj out\desktop\zstddeclib.obj ^
  /Foout\desktop\ /Feout\desktop\ChrisGameLibrary.exe ^
  /link /subsystem:windows d3d11.lib dxgi.lib d2d1.lib dwrite.lib shell32.lib ole32.lib ^
  oleaut32.lib advapi32.lib user32.lib windowsapp.lib shcore.lib bcrypt.lib ws2_32.lib gdi32.lib
if errorlevel 1 goto failed
echo.
echo Built out\desktop\ChrisGameLibrary.exe
exit /b 0

:no_vs
echo Visual Studio 2022 Build Tools with "Desktop development with C++" is not installed.
echo Get it free from https://visualstudio.microsoft.com/downloads/ (Tools for Visual Studio).
exit /b 1
:no_clang
echo Visual Studio is installed, but not its "C++ Clang tools for Windows" option.
echo Open the Visual Studio Installer, Modify, and tick it under Desktop development with C++.
exit /b 1
:failed
echo.
echo The build failed - send the messages above to Claude.
exit /b 1
