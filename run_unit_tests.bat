@echo off
rem Quick unit tests for one architecture. No admin needed.
rem Usage: run_unit_tests.bat [x64|x86] [catch2 args, e.g. "[registry]"]
call "%~dp0tests\run_tests.bat" %*
exit /b %errorlevel%
