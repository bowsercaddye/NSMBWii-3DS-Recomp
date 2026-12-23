@echo off
rem Double-click, or: push what you changed     see tools\push.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\push.ps1" %*
set RC=%ERRORLEVEL%
echo "%cmdcmdline:"=%" | "%SystemRoot%\System32\find.exe" /i "%~nx0" >nul && pause
exit /b %RC%
