@echo off
rem Production build with the VS2019+ toolchain (located via vswhere).
rem Usage: build.bat [Release|Debug] [x64|Win32]

setlocal
cd /d "%~dp0"

rem CONFIG and PLATFORM are prefixed to avoid being clobbered: vcvarsall.bat
rem (called below) exports its own Platform variable into this process.
set NSSM_CONFIG=%~1
if "%NSSM_CONFIG%"=="" set NSSM_CONFIG=Release
set NSSM_PLATFORM=%~2
if "%NSSM_PLATFORM%"=="" set NSSM_PLATFORM=x64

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

msbuild nssm.vcxproj /p:Configuration=%NSSM_CONFIG% /p:Platform=%NSSM_PLATFORM% /v:minimal /m /nologo
if errorlevel 1 (
    echo [FAILED] %NSSM_CONFIG% %NSSM_PLATFORM% build
    exit /b 1
)
echo [OK] %NSSM_CONFIG% %NSSM_PLATFORM%
exit /b 0
