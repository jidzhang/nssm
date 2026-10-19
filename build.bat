@echo off
rem Production build with the VS2019+ toolchain (located via vswhere).
rem Usage: build.bat [Release|Debug] [x64|Win32]

setlocal
cd /d "%~dp0"

set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release
set PLATFORM=%~2
if "%PLATFORM%"=="" set PLATFORM=x64

set VCVARS=
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "delims=" %%i in ('"%VSWHERE%" -latest -property installationPath') do (
        if exist "%%i\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvarsall.bat"
    )
)
if not defined VCVARS (
    echo [ERROR] vcvarsall.bat not found. Install VS2019+ with the C++ workload.
    exit /b 1
)
call "%VCVARS%" x64 >nul 2>&1

msbuild nssm.vcxproj /p:Configuration=%CONFIG% /p:Platform=%PLATFORM% /v:minimal /m /nologo
if errorlevel 1 (
    echo [FAILED] %CONFIG% %PLATFORM% build
    exit /b 1
)
echo [OK] %CONFIG% %PLATFORM%
exit /b 0
