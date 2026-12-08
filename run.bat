@echo off
setlocal
cd /d "%~dp0"
if not exist build\punger.exe call build.bat || exit /b 1
build\punger.exe %*
