@echo off
REM Full production build to verify all changed sources compile AND link.
REM Usage: build_prod.bat [Release|Debug] [x64|Win32]

setlocal
cd /d "%~dp0\.."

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
call "%VCVARS%" x64 >nul 2>&1

msbuild nssm.vcxproj /p:Configuration=%CONFIG% /p:Platform=%PLATFORM% /v:minimal /m /nologo
