@echo off
setlocal EnableExtensions
rem Keep a double-clicked window open so the result stays visible.
if not defined GTA4_KEEP_OPEN (
  set "GTA4_KEEP_OPEN=1"
  "%ComSpec%" /d /k call "%~f0" %*
  exit /b
)
title GTA IV VR for Quest - Reset VR settings
powershell.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0tools\pc\reset-vr-settings.ps1" %*
set "GTA4_EXIT=%ERRORLEVEL%"
echo.
if "%GTA4_EXIT%"=="0" (echo DONE. You can close this window.) else (echo FAILED. Read the error above.)
exit /b %GTA4_EXIT%
