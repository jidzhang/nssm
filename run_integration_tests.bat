@echo off
rem Integration tests only. ADMIN required (installs/removes real services).
rem Usage: run_integration_tests.bat [args]  (e.g. -SkipBuild, -Tests Lifecycle)
call "%~dp0tests\integration\run_tests.bat" %*
exit /b %errorlevel%
