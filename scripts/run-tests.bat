@echo off
setlocal

set "ROOT=%~dp0.."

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

if not exist "%ROOT%\build" mkdir "%ROOT%\build"

echo [AgentPulse] Compiling parser tests...
cl /nologo /std:c++20 /O2 /MT /EHsc /W3 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /utf-8 ^
   /Fo"%ROOT%\build\\" ^
   "%ROOT%\src\types.cpp" ^
   "%ROOT%\tests\test_parsers.cpp" ^
   /Fe"%ROOT%\build\test_parsers.exe" ^
   /link /SUBSYSTEM:CONSOLE user32.lib shell32.lib ole32.lib

if errorlevel 1 (
    echo [ERROR] Test compilation failed!
    exit /b 1
)

echo [AgentPulse] Running parser tests...
"%ROOT%\build\test_parsers.exe"
if errorlevel 1 (
    echo [ERROR] Parser tests failed!
    exit /b 1
)

endlocal
