@echo off
setlocal

cd /d "%~dp0"

set ARCH=%~1
if "%ARCH%"=="" set ARCH=x86
if /i not "%ARCH%"=="x86" if /i not "%ARCH%"=="x64" (
    echo [ERROR] Unknown arch: %ARCH%. Use x86 or x64.
    exit /b 1
)
set EXE=test_nssm_%ARCH%.exe

rem messages.h is generated from messages.mc by the nssm build's pre-build
rem step. Generate it if missing so tests build from a clean tree.
if not exist ..\messages.h (
    mc -u -U ..\messages.mc -r .. -h ..
    if errorlevel 1 (
        echo [FAILED] Generating messages.h
        exit /b 1
    )
)

echo Compiling %EXE% (%ARCH%) ...
rem No -I..: it would make nssm.h's <io.h> (CRT header) resolve to the project
rem io.h, breaking the include order. Test files include ../headers explicitly.
cl -nologo -utf-8 -EHsc -W3 -DUNICODE -D_UNICODE -D_CRT_SECURE_NO_WARNINGS test_main.cpp test_basic.cpp test_str.cpp test_quote.cpp test_path.cpp test_priority.cpp test_affinity.cpp test_reparse.cpp test_registry.cpp test_ini.cpp nssm_testable.cpp ../nssm_util.cpp ../registry.cpp ../ini.cpp advapi32.lib shlwapi.lib /Fe:%EXE%
if errorlevel 1 (
    echo [FAILED] Compilation
    exit /b 1
)

echo [OK] Build succeeded: %EXE%
exit /b 0
