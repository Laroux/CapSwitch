# CapSwitch 2.0

[Русский](README.md) · **English**

**[Download the latest version for Windows](https://github.com/Laroux/CapSwitch/releases/latest/download/CapSwitch2-x86.exe)** · `CapSwitch2-x86.exe`

Switch keyboard layouts in Windows with one key. Press both Shift keys to toggle Caps Lock. CapSwitch runs in the background without a window or tray icon.

| Keys | Action |
| --- | --- |
| `Caps Lock` | Request the next layout in the active window. Holding the key does not repeat the request. |
| `Left Shift` + `Right Shift` | Toggle Caps Lock. Either key can go first. |
| Either `Shift` alone | Keep the usual Shift behavior. |

For example, tap Caps Lock to switch from Russian to English. To type an acronym, hold either Shift, press the other, then release both. Repeat the chord to turn Caps Lock off.

## Why Windows only?

CapSwitch is available only for Windows because macOS and Linux already offer built-in options for switching layouts and typing in uppercase.

- **macOS.** In [Input Sources settings](https://support.apple.com/en-gb/guide/mac-help/mchl84525d76/mac), you can set `Caps Lock` to switch between a Latin and a non-Latin layout, such as English and Russian. To enable uppercase typing, hold `Caps Lock` until the indicator appears.
- **Linux.** On systems using [XKB](https://manpages.debian.org/bookworm/xkb-data/xkeyboard-config.7.en.html), `grp:caps_toggle` switches layouts with `Caps Lock`, and `shift:both_capslock` lets you enable Caps Lock by pressing both Shift keys together. How you set these options depends on your desktop environment.

## Build

The repository contains the [C++ source](src/CapSwitch2.cpp). To build on Windows, add the folder containing [Zig 0.13.0](https://ziglang.org/download/#release-0.13.0) to `PATH`. Open PowerShell in the repository root and run

```powershell
.\build.cmd
```

The output is `build\CapSwitch2-x86.exe`. Running the utility does not require Zig.

## Run at sign-in

1. Stop any previous version of CapSwitch and remove it from Startup. Keep a backup.
2. Copy `CapSwitch2-x86.exe` to a permanent folder and double-click it.
3. To start it when you sign in, press `Win + R`, enter `shell:startup` and place a shortcut to the EXE in that folder.

Task Manager shows two processes. One handles keyboard events. The other restarts the worker if it exits unexpectedly. A worker that hangs without exiting will not restart automatically.

## Check and stop

Open PowerShell in the folder containing the EXE. Each command prints its exit code.

```powershell
(Start-Process .\CapSwitch2-x86.exe -ArgumentList /test -Wait -PassThru).ExitCode
(Start-Process .\CapSwitch2-x86.exe -ArgumentList /status -Wait -PassThru).ExitCode
(Start-Process .\CapSwitch2-x86.exe -ArgumentList /stop -Wait -PassThru).ExitCode
```

| Command | Result |
| --- | --- |
| `/test` | 0 means the self-test passed. 11–12 indicate a key handling error. 13–14 indicate a layout test failure in the test window. |
| `/status` | 0 means the ready signal is set. 1 means it is missing or inaccessible. |
| `/stop` | Requests shutdown of both processes. Check that they have exited before deleting the executable. |

To uninstall, run `/stop`, remove the Startup shortcut and delete the EXE.

## Logging and privacy

The local log at `%LOCALAPPDATA%\CapSwitch2\events.log` records startup, shutdown, retries and error codes with timestamps. The utility receives keyboard events but does not log keystrokes or typed text. It sends no data over the network.

## Compatibility and limitations

The x86 build targets Intel and AMD processors with SSE2 on 32-bit and 64-bit Windows. Testing on Intel with Windows 11 x64 included a layout change in a separate 64-bit test window. AMD hardware and 32-bit Windows remain untested.

Install at least two layouts to switch languages. Applications can decline layout requests. Elevated windows may restrict input handling. The self-test does not verify physical key presses in your applications.
