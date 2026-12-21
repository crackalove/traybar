@echo off
setlocal EnableExtensions

rem Direct MSVC x64 build without CMake. Output: build\traybar.exe
rem Usage: build.bat [debug]
for %%I in ("%~dp0.") do set "ROOT=%%~fI"
set "OUT=%ROOT%\build"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSINSTALL="

if exist "%VSWHERE%" for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"

if defined VSINSTALL (
    call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
    if errorlevel 1 (
        echo [traybar] Failed to initialize the x64 MSVC environment.
        exit /b 1
    )
    where cl >nul 2>nul
    if errorlevel 1 (
        echo [traybar] Failed to initialize the x64 MSVC environment.
        exit /b 1
    )
) else (
    where cl >nul 2>nul
    if errorlevel 1 (
        echo [traybar] MSVC x64 build tools not found. Install Visual Studio 2022 with "Desktop development with C++".
        exit /b 1
    )
)

set "CFG_FLAGS=/O2 /MT /DNDEBUG"
if /i "%~1"=="debug" set "CFG_FLAGS=/Od /Zi /MTd /D_DEBUG"

if not exist "%OUT%" mkdir "%OUT%"

cl /nologo /std:c++20 /EHsc /W4 /permissive- /utf-8 %CFG_FLAGS% ^
    /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    "%ROOT%\traybar.cpp" /Fo:"%OUT%\traybar.obj" /Fe:"%OUT%\traybar.exe" ^
    /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib kernel32.lib iphlpapi.lib

if errorlevel 1 (
    echo [traybar] Build failed.
    exit /b 1
)

echo [traybar] Built "%OUT%\traybar.exe"
exit /b 0
