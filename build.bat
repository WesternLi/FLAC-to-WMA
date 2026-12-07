@echo off
rem ==========================================================================
rem  FLAC to WMA Lossless converter - build script (MSVC)
rem  Usage:
rem    build.bat        build GUI app and command line tool
rem    build.bat cli    build command line tool only
rem    build.bat gui    build GUI app only
rem ==========================================================================
setlocal enabledelayedexpansion
pushd "%~dp0"

rem ---- set up MSVC environment (vcvars64.bat) ----
set "VCVARS="

rem (1) manual override
if defined MSVC_VCVARS if exist "%MSVC_VCVARS%" set "VCVARS=%MSVC_VCVARS%"

rem (2) vswhere: works for any VS edition (Community/Professional/Enterprise/BuildTools)
if not defined VCVARS (
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq tokens=*" %%i in (`call "!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
    )
    if defined VSDIR if exist "!VSDIR!\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=!VSDIR!\VC\Auxiliary\Build\vcvars64.bat"
)

rem (3) hardcoded fallbacks
if not defined VCVARS if exist "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "D:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=D:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"

rem if cl already on PATH (e.g. dev prompt or CI preconfigured env), skip calling vcvars
where cl >nul 2>&1
if not errorlevel 1 goto :env_ready
if not defined VCVARS (
    echo [ERROR] Visual Studio C++ toolset not found ^(vcvars64.bat^).
    echo         Install the "Desktop development with C++" workload,
    echo         or set MSVC_VCVARS to the full path of vcvars64.bat.
    popd
    exit /b 1
)
call "%VCVARS%" >nul
:env_ready

if not exist build mkdir build

set "COMMON=/nologo /std:c++17 /utf-8 /EHsc /W3 /O2 /MD /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /Isrc /Fo"build\\""
set "LIBS=comctl32.lib comdlg32.lib shell32.lib shlwapi.lib ole32.lib oleaut32.lib windowscodecs.lib wmvcore.lib mfplat.lib mfreadwrite.lib mf.lib mfuuid.lib user32.lib gdi32.lib advapi32.lib uuid.lib"

set "TARGET=%~1"
if /i "%TARGET%"=="cli" goto :cli

:gui
echo [GUI] compiling build\flac2wma.exe ...
cl %COMMON% /Fe"build\flac2wma.exe" src\util.cpp src\flac_meta.cpp src\pcm_decode.cpp src\wma_write.cpp src\convert.cpp src\gui.cpp /link /SUBSYSTEM:WINDOWS %LIBS%
if errorlevel 1 (
    echo [ERROR] GUI build failed
    popd
    exit /b 1
)
if /i "%TARGET%"=="gui" goto :done

:cli
echo [CLI] compiling build\flac2wma_cli.exe ...
cl %COMMON% /Fe"build\flac2wma_cli.exe" src\util.cpp src\flac_meta.cpp src\pcm_decode.cpp src\wma_write.cpp src\convert.cpp tools\flac2wma_cli.cpp /link /SUBSYSTEM:CONSOLE %LIBS%
if errorlevel 1 (
    echo [ERROR] CLI build failed
    popd
    exit /b 1
)

:done
echo.
echo Build complete. See the build\ folder.
popd
endlocal
