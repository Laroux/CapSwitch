@echo off
setlocal
cd /d "%~dp0"
where zig.exe >nul 2>nul || (
    echo Zig 0.13.0 is required on PATH.
    exit /b 1
)
if not exist build mkdir build
set "opts="
set "target=build\CapSwitch2-x86.exe"
if /i "%~1"=="test" (
    set "opts=-DCAPS_TEST"
    set "target=build\CapSwitchChecks.exe"
)
zig.exe rc /fo build\version.res src\CapSwitch2.rc
if errorlevel 1 exit /b 1
zig.exe cc %opts% -target x86-windows-gnu -march=pentium4 -Os -Wall -Wextra -Werror ^
  -fno-exceptions -fno-rtti -fno-stack-protector -static -s -Wl,--subsystem,windows ^
  -lkernel32 -luser32 -lwtsapi32 -lshell32 -lole32 -luuid src\CapSwitch2.cpp build\version.res -o "%target%"
if errorlevel 1 exit /b 1
echo Built %target%
