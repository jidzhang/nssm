@echo off
REM Compile-check a production source file (no link) with the project's settings.
REM Usage: compile_check.bat <file.cpp>

setlocal
cd /d "%~dp0\.."

set VCVARS=
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "delims=" %%i in ('"%VSWHERE%" -latest -property installationPath') do (
        if exist "%%i\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvarsall.bat"
    )
)
call "%VCVARS%" x64 >nul 2>&1

cl -nologo -c -W3 -utf-8 -EHsc -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0500 -D_CRT_SECURE_NO_WARNINGS %1
