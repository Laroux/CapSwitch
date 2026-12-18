@echo off
setlocal
cd /d "%~dp0"
where zig.exe >nul 2>nul || (
    echo Zig 0.13.0 is required on PATH.
    exit /b 1
)
if not exist build mkdir build
zig.exe cc -target x86-windows-gnu -march=pentium4 -Os -Wall -Wextra -Werror ^
  -fno-exceptions -fno-rtti -fno-stack-protector -static -s -Wl,--subsystem,windows ^
  -lkernel32 -luser32 -lwtsapi32 -lshell32 -lole32 -luuid src\CapSwitch2.cpp -o build\CapSwitch2-x86.exe
if errorlevel 1 exit /b 1
echo Built build\CapSwitch2-x86.exe
