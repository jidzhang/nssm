@echo off
rem Rebuild both VS2008 release binaries (Win32 + x64) with one command.
rem Thin wrapper: devenv.com discovery, the /rebuild invocation and the
rem artifact check live in build_vs2008.bat so there is a single source of
rem truth for the toolchain.
rem Usage: build_vs2008_all.bat
setlocal
cd /d "%~dp0"

rem Invoke by absolute path: environments such as Git Bash set
rem NoDefaultCurrentDirectoryInExePath, which stops cmd from resolving
rem a bare filename in the current directory.
call "%~dp0build_vs2008.bat" both
if errorlevel 1 exit /b 1

echo.
echo [OK] both binaries rebuilt:
echo   out\Release\win32\nssm.exe
echo   out\Release\win64\nssm.exe
endlocal
exit /b 0
