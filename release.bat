@echo off
rem Build the release binaries with VS2008 and publish them as a GitHub release.
rem Usage: release.bat <tag> [notes-file]
rem   e.g. release.bat v3.0.2 out\v3.0.2-notes.md
rem
rem The VS2008 build (nssm90.sln, static CRT, no runtime dependency) is the
rem distribution build so the exe runs on XP/Win7 and up.  The tag must already
rem exist and point at the current HEAD: version.cmd stamps the exe from
rem `git describe`, so building off-tag would ship a prerelease version and
rem the script aborts.

setlocal
cd /d "%~dp0"

set TAG=%~1
set NOTES=%~2
if "%TAG%"=="" (
    echo Usage: release.bat ^<tag^> [notes-file]
    echo Example: release.bat v3.0.2 release-notes.md
    exit /b 1
)
set VER=%TAG:v=%

where git >nul 2>&1 || (echo [ERROR] git not found & exit /b 1)
where gh >nul 2>&1 || (echo [ERROR] gh not found. Install the GitHub CLI. & exit /b 1)
if not defined VS90COMNTOOLS (
    echo [ERROR] VS90COMNTOOLS not set. Is VS2008 installed?
    exit /b 1
)
set "DEVENV=%VS90COMNTOOLS%\..\IDE\devenv.com"
if not exist "%DEVENV%" echo [ERROR] devenv.com not found: "%DEVENV%" & exit /b 1

rem Refuse to build from a dirty tree.
set DIRTY=
for /f %%i in ('git status --porcelain') do set DIRTY=1
if defined DIRTY (
    echo [ERROR] Working tree is not clean. Commit or stash first.
    exit /b 1
)

rem The tag must point exactly at HEAD.
for /f %%i in ('git rev-parse HEAD') do set HEAD=%%i
for /f %%i in ('git rev-list -1 %TAG%') do set TAGCOMMIT=%%i
if not "%HEAD%"=="%TAGCOMMIT%" (
    echo [ERROR] %TAG% must exist and point at HEAD. Tag the release commit first.
    exit /b 1
)

rem Full rebuild of both platforms; version.cmd regenerates version.h from the tag.
echo Building VS2008 Release Win32 ...
"%DEVENV%" nssm90.sln /rebuild "Release|Win32" >nul
if errorlevel 1 (echo [FAILED] Release Win32 build & exit /b 1)
echo Building VS2008 Release x64 ...
"%DEVENV%" nssm90.sln /rebuild "Release|win64" >nul
if errorlevel 1 (echo [FAILED] Release win64 build & exit /b 1)

rem Verify the stamped version matches the tag (a prerelease suffix would
rem mean the binaries were not built at the tag).
for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Item 'out\Release\win64\nssm.exe').VersionInfo.FileVersion"`) do set FILEVER64=%%v
for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Item 'out\Release\win32\nssm.exe').VersionInfo.FileVersion"`) do set FILEVER32=%%v
if not "%FILEVER64%"=="%VER%" (
    echo [ERROR] x64 FileVersion is "%FILEVER64%", expected "%VER%". Not publishing a prerelease.
    exit /b 1
)
if not "%FILEVER32%"=="%VER%" (
    echo [ERROR] Win32 FileVersion is "%FILEVER32%", expected "%VER%". Not publishing a prerelease.
    exit /b 1
)

set EXE32=out\nssm-%VER%.exe
set EXE64=out\nssm-%VER%-64.exe
copy /y out\Release\win32\nssm.exe %EXE32% || exit /b 1
copy /y out\Release\win64\nssm.exe %EXE64% || exit /b 1

set /p CONFIRM=Publish GitHub release %TAG% with nssm-%VER%.exe and nssm-%VER%-64.exe? [y/N]
if /i not "%CONFIRM%"=="y" (
    echo Aborted. Binaries are in out\.
    exit /b 1
)

if "%NOTES%"=="" (
    gh release create %TAG% "%EXE32%" "%EXE64%" --title "NSSM %VER%" --generate-notes
) else (
    gh release create %TAG% "%EXE32%" "%EXE64%" --title "NSSM %VER%" --notes-file "%NOTES%"
)
if errorlevel 1 (
    echo [FAILED] gh release create
    exit /b 1
)
echo [OK] Published %TAG%
exit /b 0
