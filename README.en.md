# CapSwitch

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

## Run and upgrade

1. Run the previous version with `/stop` and wait for both processes to exit. Back up the EXE.
2. Replace the file in its permanent folder and double-click it. If the path or file name changed, update the shortcut in `shell:startup`.
3. Use one shortcut for automatic startup. Run `/install` to create it for the current user. Skip this step if a shortcut already exists.

The worker has a dedicated keyboard hook thread. Its other thread handles layout changes, system notifications and logging. The supervisor receives a heartbeat every 2 seconds only after both threads respond. If it exits or misses 12 seconds of heartbeats, the supervisor restarts it with a delay of 1 to 30 seconds. If the supervisor exits, Windows closes the worker too. In that case, start the EXE again.

Windows can remove a keyboard hook silently. CapSwitch renews it about once a minute, on a status check and on session change or resume notifications. It does not simulate typing for health checks. If a Caps Lock release is missed, a gap of more than 2 seconds between key-down events counts as a new press.

## Tests

Run `./test.ps1` from the repository root in PowerShell 7 with Zig 0.13.0 on `PATH`. The script builds the release EXE, checks its version and runs `/test`. A separate test build passes keystrokes through and uses isolated synchronization objects, log files and a test shortcut. Tests cover locked logs, hook recovery, concurrent startup and shutdown, process failures and stalls in either thread. [GitHub Actions](.github/workflows/windows.yml) runs the suite on Windows.

[version.h](src/version.h) defines the version used by both the executable metadata and commands.

## Commands

In PowerShell, open the folder containing the EXE. Replace `/status` with another command as needed.

```powershell
$p = Start-Process .\CapSwitch2-x86.exe -ArgumentList /status -PassThru
$p.WaitForExit()
$p.ExitCode
```

| Command | Action |
| --- | --- |
| `/status` | Request a hook refresh and wait up to 2.5 seconds for a response. This does not test physical keys. |
| `/stop` | Request shutdown and wait up to 6 seconds for both processes to exit. |
| `/restart` | Restart the utility or start it if stopped. |
| `/install`, `/uninstall` | Add or remove a Startup shortcut for this EXE. Neither command removes program files. |
| `/test` | Test key handling and layout switching in a test window. |
| `/version` | Print the version to standard output or display it in a dialog when no output handle is available. |
| `/help`, `/?` | Show help. |

To remove CapSwitch, run `/stop` and `/uninstall`, then delete any manual shortcuts and the EXE. Avoid running two versions together.

### Exit and diagnostic codes

| Code | Meaning |
| --- | --- |
| 0 | Success or duplicate launch. |
| 1, 2 | 1 — worker did not confirm readiness. 2 — no instance found to stop. |
| 3, 4 | 3 — missing control signals. 4 — keyboard mutex busy or inaccessible. |
| 5, 6 | 5 — hook error. 6 — window, message loop or wait error. |
| 7, 8 | 7 — supervisor mutex error. 8 — event creation or reset failed. |
| 9, 10 | 9 — control error or shutdown timeout. 10 — invalid arguments or executable path. |
| 11, 12 | Caps Lock (11) or Shift (12) self-test failed. |
| 13, 14 | Test window or request failed (13). Layout change or restoration failed (14). |
| 15, 16, 17 | 15 — process launch or job setup failed. 16 — worker timeout. 17 — shortcut error, including a conflicting target. |

## Logging and privacy

`%LOCALAPPDATA%\CapSwitch2\events.log` records operational events and error codes. Depending on the event, `code` can be a Windows system error. At 1 MiB the file rolls over to `events.log.1`, replacing the previous archive. If a reader prevents renaming, logging continues up to 2 MiB. Each new entry retries rotation. Entries include UTC time with milliseconds, session ID, PID and process role. CapSwitch does not record keystrokes or typed text and sends no data over the network.

## Compatibility and limitations

The x86 build targets Intel and AMD processors with SSE2 on 32-bit and 64-bit Windows. Testing on Intel with Windows 11 x64 included a layout change in a separate 64-bit test window. AMD hardware and 32-bit Windows remain untested.

Install at least two layouts to switch languages. Applications can decline layout requests. Elevated windows may restrict input handling. The self-test does not verify physical key presses in your applications.

Windows 10 version 1607 or later with the Universal CRT is recommended. Long executable paths also depend on Windows settings, the shell and the launching program. Use a shorter path if the shell returns shortcut error 17.

Both Shift keys work without a time limit, even with other keys in between. CapSwitch passes events marked `LLKHF_INJECTED` through unchanged. This may affect on-screen keyboards, macros and remote control software. If a window rejects a layout request, the physical Caps Lock key still does not toggle uppercase mode.
