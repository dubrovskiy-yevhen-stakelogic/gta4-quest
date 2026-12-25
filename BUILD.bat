@echo off
setlocal
cd /d "%~dp0"
set "BASH_EXE=%ProgramFiles%\Git\bin\bash.exe"
if not exist "%BASH_EXE%" (
  echo Install Git for Windows or run bash BUILD.sh from Git Bash.
  exit /b 1
)
"%BASH_EXE%" BUILD.sh %*
exit /b %errorlevel%
