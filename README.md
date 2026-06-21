# FreeDRPBB10

FreeDRPBB10 is a BlackBerry 10 Core Native proof-of-concept RDP client backed
by FreeRDP. It uses a native OpenGL ES 2.0 rendering path for the remote desktop
framebuffer and a small in-app connection form for BB10 devices such as the Q20.

The repository is intended to be buildable after clone without rebuilding
FreeRDP. A known-good BB10/QNX ARM FreeRDP install prefix is vendored under
`vendor/freerdp-bb10-prefix`.

## Features

- BB10 Core Native / OpenGL ES 2.0 frontend.
- FreeRDP 3 client integration for real RDP sessions.
- Server, port, username, domain, password, resolution, and desktop scale input.
- One saved profile stored under shared `misc/Free` storage.
- Touch and physical trackpad pointer control.
- SYM-held drag, left click, long-press/right-click style pointer handling.
- Two-finger vertical and horizontal scrolling.
- BlackBerry hardware-keyboard handling for Alt, Shift, SYM, Korean IME toggle,
  Shift+Enter, and common special keys.
- Debug builds write app and FreeRDP logs under shared `misc/Free`.

See [README-PoC.md](README-PoC.md) for the longer implementation notes and
device testing details.

## Requirements

- BlackBerry Native SDK / BBNDK 10.3.1.
- Default local SDK paths expected by the build helper:
  - `C:\bbndk_api\host_10_3_1_12\win32\x86`
  - `C:\bbndk_api\target_10_3_1_995\qnx6`
- PowerShell on Windows.
- A BB10 device for installing the generated BAR.

The vendored FreeRDP libraries are BB10/QNX ARM `armle-v7` binaries. The normal
FreeRDP build is therefore device-only, not an x86 simulator build.

## Build

Clone the repository and run the packaging helper:

```powershell
git clone https://github.com/zerowoosik/FreeDRPBB10.git
cd FreeDRPBB10
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\build-bb10-freerdp.ps1
```

The helper performs a clean ARM build, copies the required FreeRDP runtime
libraries into `native/lib`, packages both BAR variants, runs `barchecker`, and
prints SHA256 hashes.

Generated BARs are written to `outputs/`:

```text
outputs/FreeDRPBB10-freerdp-device-release.bar
outputs/FreeDRPBB10-freerdp-device-debug-devmode.bar
```

You can override SDK or FreeRDP paths when needed:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\build-bb10-freerdp.ps1 `
  -QnxHost C:\bbndk_api\host_10_3_1_12\win32\x86 `
  -QnxTarget C:\bbndk_api\target_10_3_1_995\qnx6 `
  -FreerdpInstall .\vendor\freerdp-bb10-prefix
```

## Install

For development-mode testing, install the debug/devmode BAR first:

```powershell
blackberry-deploy -installApp -device <device-ip> -password <password> `
  -package outputs\FreeDRPBB10-freerdp-device-debug-devmode.bar
```

Use the release BAR for normal release-style packaging tests:

```powershell
blackberry-deploy -installApp -device <device-ip> -password <password> `
  -package outputs\FreeDRPBB10-freerdp-device-release.bar
```

## Debug Logs

Device-Debug builds write logs to:

```text
/accounts/1000/shared/misc/Free/FreeDRPBB10-debug.log
/accounts/1000/shared/misc/Free/FreeDRPBB10-freerdp-wlog.log
```

Device-Release builds do not compile the app-side file logging helpers.

## Third-party Code

FreeRDP, FreeRDP-Client, WinPR, and WinPR-tools headers and shared libraries are
vendored in `vendor/freerdp-bb10-prefix`. They are distributed under the Apache
License 2.0. See [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Status

This is still a BB10-native proof of concept. It is useful for testing a real
FreeRDP-backed RDP session on BB10 hardware, but it is not a polished production
client.
