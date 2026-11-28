@echo off
setlocal
set "PSModulePath="
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-Tapioca.ps1" -Uninstall %*
set "result=%errorlevel%"
echo.
if not "%result%"=="0" echo Uninstall failed. See the message above.
pause
exit /b %result%
