@echo off
setlocal
set "VSCMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake"
set "PATH=%VSCMAKE%\CMake\bin;%VSCMAKE%\Ninja;%PATH%"
cd /d "%~dp0"

if not exist build\build.ninja (
    cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug || exit /b 1
)
cmake --build build > builduild.log 2>&1
if errorlevel 1 (
    type builduild.log
    exit /b 1
)
findstr /c:"no work to do" builduild.log >nul || type builduild.log
