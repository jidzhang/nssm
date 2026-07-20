@echo off
REM Run the already-built unit test exe. Self-contained cwd. Rebuild first.
REM Usage: run_tests.bat [x64|x86] [catch args/tags...]

cd /d "%~dp0\.."

set ARCH=%~1
if "%ARCH%"=="" set ARCH=x64

set VCVARS=
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "delims=" %%i in ('"%VSWHERE%" -latest -property installationPath') do (
        if exist "%%i\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvarsall.bat"
    )
)
call "%VCVARS%" %ARCH% >nul 2>&1

call tests\build_test.bat %ARCH%
if errorlevel 1 exit /b 1

cd /d "%~dp0\.."
echo Running tests\test_nssm_%ARCH%.exe ...
if not exist "tests\test_nssm_%ARCH%.exe" (
    echo [ERROR] tests\test_nssm_%ARCH%.exe not found in %CD%
    exit /b 1
)
tests\test_nssm_%ARCH%.exe --reporter compact %2 %3 %4 %5 %6 %7 %8 %9
