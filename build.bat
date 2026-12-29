@echo off
setlocal

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VSDIR=%%i"
    )
)

if not defined VSDIR (
    for %%p in (
        "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools"
        "%ProgramFiles%\Microsoft Visual Studio\2022\Community"
        "%ProgramFiles%\Microsoft Visual Studio\2022\Professional"
        "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise"
        "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"
    ) do (
        if not defined VSDIR if exist "%%~p\VC\Auxiliary\Build\vcvars64.bat" set "VSDIR=%%~p"
    )
)

if not defined VSDIR (
    echo [ERROR] Could not locate Visual Studio 2022 Build Tools. Please install VS 2022 with C++ Desktop workload.
    exit /b 1
)

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Failed to initialize MSVC x64 environment from: %VSDIR%
    exit /b 1
)

if not exist "%~dp0bin" mkdir "%~dp0bin"
if not exist "%~dp0build" mkdir "%~dp0build"

echo [AgentPulse] Compiling Win32 Resources (App Icon + Version Info)...
rc /nologo /fo"%~dp0build\app.res" "%~dp0resources\app.rc"
if errorlevel 1 (
    echo [ERROR] Resource compilation failed!
    exit /b 1
)

echo [AgentPulse] Compiling Release x64...
cl /nologo /std:c++20 /O2 /GL /Gy /MT /EHsc /W3 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /utf-8 ^
   /Fo"%~dp0build\\" ^
   "%~dp0src\types.cpp" ^
   "%~dp0src\process_win.cpp" ^
   "%~dp0src\tracker.cpp" ^
   "%~dp0src\updater.cpp" ^
   "%~dp0src\hud_window.cpp" ^
   "%~dp0src\main.cpp" ^
   "%~dp0build\app.res" ^
   /Fe"%~dp0bin\AgentPulse.exe" ^
   /link /SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF user32.lib gdi32.lib d2d1.lib dwrite.lib windowscodecs.lib psapi.lib shell32.lib advapi32.lib ole32.lib oleaut32.lib uuid.lib winhttp.lib

if errorlevel 1 (
    echo [ERROR] Build failed!
    exit /b 1
)

echo [AgentPulse] Build succeeded: %~dp0bin\AgentPulse.exe
endlocal
