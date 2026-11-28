@echo off
setlocal
set "PSModulePath="
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-Tapioca.ps1" %*
set "result=%errorlevel%"
echo.
if not "%result%"=="0" echo Installation failed. See the message above.
pause
exit /b %result%
