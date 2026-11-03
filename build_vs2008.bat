@echo off
rem Build-only VS2008 check (devenv.com /rebuild, no service install, no admin).
rem Usage: build_vs2008.bat [Win32|x64|both]   (default: Win32)
rem The single place that knows how to locate devenv.com for VS2008 and rebuild
rem nssm90.sln; verify_vs2008.bat and release.bat call this rather than
rem duplicating the toolchain discovery.
cd /d "%~dp0"

set PLATFORM=%~1
if "%PLATFORM%"=="" set PLATFORM=Win32
if /i "%PLATFORM%"=="x64" set PLATFORM=win64
if /i "%PLATFORM%"=="win32" set PLATFORM=Win32
if /i not "%PLATFORM%"=="Win32" if /i not "%PLATFORM%"=="win64" if /i not "%PLATFORM%"=="both" (
    echo [ERROR] Platform must be Win32, x64 or both.
    exit /b 1
)

if not defined VS90COMNTOOLS (
    echo [ERROR] VS90COMNTOOLS not set. Is VS2008 installed?
    exit /b 1
)
set "DEVENV=%VS90COMNTOOLS%\..\IDE\devenv.com"
if not exist "%DEVENV%" echo [ERROR] devenv.com not found: "%DEVENV%" & exit /b 1

if /i "%PLATFORM%"=="both" (
    call :build_one Win32 || exit /b 1
    call :build_one win64 || exit /b 1
) else (
    call :build_one %PLATFORM% || exit /b 1
)
echo [OK] build
exit /b 0

:build_one
echo Building VS2008 Release %~1 ...
"%DEVENV%" nssm90.sln /rebuild "Release|%~1"
if errorlevel 1 (
    echo [FAILED] build Release^|%~1
    exit /b 1
)
rem devenv.com can exit 0 while a project produced no binary.
set "ARTIFACT=out\Release\%~1\nssm.exe"
if not exist "%ARTIFACT%" (
    echo [ERROR] Missing %ARTIFACT%
    exit /b 1
)
exit /b 0
