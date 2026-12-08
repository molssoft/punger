@echo off
setlocal
set "VSCMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake"
set "PATH=%VSCMAKE%\CMake\bin;%VSCMAKE%\Ninja;%PATH%"
cd /d "%~dp0"

if not exist build\build.ninja (
    cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug || exit /b 1
)

rem Show ninja output only when it did something or failed.
set "LOG=build\ninja-output.log"
cmake --build build > "%LOG%" 2>&1
if errorlevel 1 (
    type "%LOG%"
    exit /b 1
)
findstr /c:"no work to do" "%LOG%" >nul || type "%LOG%"
