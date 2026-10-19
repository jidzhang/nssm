@echo off
rem Build-only VS2008 check (Release|Win32, devenv.com).
rem Unlike verify_vs2008.bat this installs no service and needs no admin;
rem use it for a quick C++03/VS2008 compatibility compile check.
cd /d "%~dp0"

if not defined VS90COMNTOOLS (
    echo [ERROR] VS90COMNTOOLS not set. Is VS2008 installed?
    exit /b 1
)
set "DEVENV=%VS90COMNTOOLS%\..\IDE\devenv.com"
if not exist "%DEVENV%" echo [ERROR] devenv.com not found: "%DEVENV%" & exit /b 1

"%DEVENV%" nssm90.sln /rebuild "Release|Win32"
if errorlevel 1 (
    echo [FAILED] build
    exit /b 1
)
echo [OK] build
exit /b 0
