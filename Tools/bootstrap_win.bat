@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0bootstrap_win.ps1" %*
exit /b %ERRORLEVEL%
