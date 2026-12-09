@echo off
rem Builds build\ir_samples.dll from tests\ir_samples.c (needs clang on PATH or in Program Files\LLVM).
setlocal
set "PATH=C:\Program Files\LLVM\bin;%PATH%"
cd /d "%~dp0.."
if not exist build mkdir build
clang --target=x86_64-pc-windows-msvc -shared -O1 -g0 -nostdlib -fuse-ld=lld -Wl,/noentry -o build\ir_samples.dll tests\ir_samples.c
