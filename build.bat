@echo off
rem Double-click, or: build [quick / install / trace / pc]     see tools\build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build.ps1" %*
set RC=%ERRORLEVEL%
echo "%cmdcmdline:"=%" | "%SystemRoot%\System32\find.exe" /i "%~nx0" >nul && pause
exit /b %RC%
