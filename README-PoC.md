# FreeDRPBB10 PoC

This project is a Core Native OpenGL ES 2.0 proof of concept for a BB10 RDP
client backed by FreeRDP.

The app now has:

- A native in-app connection form for server, port, user, domain, password, and
  desktop size/scale. Server/user/password start empty; port, desktop size, and
  desktop scale have safe defaults. Server and user are required before a
  connection attempt.
- A `Remember` checkbox that stores one connection profile under shared
  `misc/Free` storage, allowing the same host/user/size/scale settings to load
  after app restart or BAR reinstall.
- The form font uses a fixed UI size instead of the raw device DPI so BB10
  high-DPI screens do not render oversized input text.
- BB10 virtual keyboard support for touch-only devices.
- Connection-form Backspace/Delete/Enter/Tab handling accepts BB10 keycodes as
  well as plain ASCII control characters from the virtual keyboard.
- A connection/status screen.
- A FreeRDP integration layer in `rdp_client.c`.
- An OpenGL texture path for presenting the FreeRDP GDI framebuffer.
- Touch/trackpad press/release left-click, one-finger relative pointer movement,
  `SYM`-held touch/trackpad left drag, printable keyboard forwarding with an ASCII
  scancode-first path, and scancode forwarding for Return, Tab,
  Backspace, Escape, Insert/Delete,
  Home/End, Page Up/Page Down, arrows, F1-F12, and basic Ctrl/Alt/Shift
  press/release events.
- ALT+ENTER in a connected RDP session sends the Windows Korean/English toggle
  key (`VK_HANGUL`). The app clears the local BlackBerry Alt latch after the
  toggle, ignores stale OS Alt modifiers until a fresh Alt key press, and sends
  alphabetic keys as PC keyboard scancodes before the Unicode text path so the
  remote Windows Korean IME can compose Hangul.
- BlackBerry hardware-keyboard Alt combinations use the OS alternate symbol, so
  Alt+number/symbol input behaves like normal BlackBerry text entry instead of
  being forwarded as a remote Windows Alt shortcut.
- BlackBerry-style one-shot Alt and Shift: tapping Alt or Shift once latches it
  for the next text key, while Enter, Sym, Backspace/Delete, navigation, and
  other non-text special keys clear that latch and still perform normally.
- The BB10 `SYM` key is tracked as a local down/one-shot latch. `SYM`+Backspace
  is treated like the physical Back key before Backspace is forwarded to RDP,
  so it can trigger the existing toast/disconnect flow. Regular text input and
  ALT+ENTER consume the SYM latch to avoid stale-latch disconnects.
- One-shot Alt uses cached `SCREEN_PROPERTY_KEY_ALTERNATE_SYM` values from held
  Alt input when available, with a Q20/Classical QWERTY keycap fallback for the
  common number/symbol keys.
- Space, digits, punctuation, and one-shot Alt symbols are sent as keyboard
  scancodes before the Unicode fallback so the remote Windows Korean IME can
  commit active Hangul composition on Space.
- A drop-down-like Scale selector supports 100, 125, 150, 175, 200, 225, 250,
  275, and 300 percent desktop scale values for high-DPI RDP sessions.
- A clean connected RDP view without the old in-app Back button or bottom-left
  connection status overlay. The app handles `NAVIGATOR_BACK`,
  `NAVIGATOR_SYSKEY_PRESS` for `NAVIGATOR_SYSKEY_BACK`, and common BB10
  physical Back/Escape Screen key symbols. Press Back once to show a compact
  3-second disconnect toast with a countdown, then press Back again before it
  expires to stop the session and return to the connection form.
- Input queue protection so pointer move bursts are coalesced before important
  button/key events are dropped.
- Basic BB10 runtime guards for keyboard event filtering, frame pacing, desktop
  size clamping, framebuffer-size checks, GL texture-size limits, and GL upload
  errors.
- TCP-only first-connection behavior: FreeRDP network autodetect and
  multitransport are disabled to avoid optional UDP paths on BB10/QNX.
- Windows 10 Pro compatibility settings keep NLA/TLS negotiation enabled, turn
  off gateway/AAD/RDSTLS paths, auto-accept the server certificate for this PoC,
  and allow TLS 1.0+ for the BB10 OpenSSL runtime.
- The packaged FreeRDP TLS path skips SNI for IP-literal server names and the
  app sets an OpenSSL 1.0.1-compatible cipher list, which is important when the
  connection form is given a Windows PC IP address instead of a DNS hostname.
- Device-Debug builds write app-side connection/input/Back/TLS diagnosis logs
  to both `/accounts/1000/shared/misc/Free` and app sandbox `logs/`.
  `FreeDRPBB10-debug.log` records app-side state/settings/callbacks,
  RemoteApp/RAIL setup, Screen key symbols, alternate symbols, Back routing
  decisions, Unicode/scancode input enqueue decisions, and the OpenSSL error
  queue. `FreeDRPBB10-freerdp-wlog.log` records FreeRDP/WinPR WLog including
  TLS handshake details into sandbox `logs/` so `blackberry-deploy -getFile`
  can retrieve it even when device SSH is unavailable. Device-Debug clears
  these debug/WLog files at app startup so each run starts with fresh
  diagnostics. Device-Release builds do not compile the app-side file logging
  helpers.
- TCP connect timeout is set to 10 seconds and TCP ack timeout to 9 seconds so
  unreachable-server tests fail back to the UI more quickly.
- Port input is rejected unless it is in the `1..65535` range. Desktop width
  and height are still clamped to safe GL/PoC limits with a visible status
  message before connecting.
- Stop/back handling avoids calling FreeRDP abort while holding the shared
  status/frame mutex, drains queued input once before disconnect, and returns to
  the form without blocking on `pthread_join`; cleanup finishes after the RDP
  thread exits or immediately if no worker thread was started. FreeRDP instance
  cleanup drops the shared instance pointer before freeing the context so UI
  stop requests are less likely to wait on heavy cleanup work.
- Password data is best-effort zeroed from the form after a connection attempt
  and from copied RDP client configs after start failure, stop, destroy, or RDP
  worker-thread exit.

The repository vendors a BB10/QNX ARM FreeRDP install prefix at:

```text
vendor/freerdp-bb10-prefix
```

Build the app after cloning with:

```sh
make QCONFIG=C:/bbndk_api/target_10_3_1_995/qnx6/usr/include/qconfig.mk
```

Or rerun the same clean build and BAR packaging flow from PowerShell with:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\build-bb10-freerdp.ps1
```

`build-bb10-freerdp.ps1` defaults to the vendored prefix and writes BAR files to
the repo-local `outputs/` directory. Override `-FreerdpInstall` only when testing
a different BB10/QNX FreeRDP build.

The packaging helper checks native command exit codes, ELF RELRO/BIND_NOW,
runtime dependency closure against the BBNDK ARM sysroot, and BlackBerry
`barchecker` before printing final BAR hashes.

`USE_FREERDP` now defaults to `1` for this PoC. That intentionally limits the
build to ARM because the FreeRDP libraries in this prefix are ARM `armle-v7`
binaries, not x86 simulator libraries. Use `USE_FREERDP=0` only if you
explicitly want the old UI-only stub behavior.

Packaged runtime libraries:

```text
native/lib/libfreerdp-client3.so.3
native/lib/libfreerdp3.so.3
native/lib/libwinpr3.so.3
```

`build-bb10-freerdp.ps1` copies these libraries from
`vendor/freerdp-bb10-prefix/lib` into `native/lib` immediately before packaging,
so the BAR contents follow the vendored FreeRDP client/Core/WinPR build.

The BAR descriptor includes `access_internet` and `access_shared`; the descriptor
already sets `LD_LIBRARY_PATH=app/native/lib`. The packaging helper passes
`-platformVersion 10.3.1.995`, so the BAR manifest requires
`BlackBerry 10/10.3.1.0`.

BAR outputs created in `outputs/`:

```text
FreeDRPBB10-freerdp-device-release.bar
FreeDRPBB10-freerdp-device-debug-devmode.bar
```

The current BAR package/application version is `1.0.0.83`.

Use one of the two `freerdp` BARs above. `FreeDRPBB10-device-debug.bar` is an
older stub package and is not the current FreeRDP build.

Verified locally on 2026-06-18:

- Clean ARM app rebuild with `USE_FREERDP=1` succeeds for Device-Release and
  Device-Debug.
- Both BARs contain `native/FreeDRPBB10`,
  `native/lib/libfreerdp-client3.so.3`, `native/lib/libfreerdp3.so.3`, and
  `native/lib/libwinpr3.so.3`.
- The BAR manifest entry point is
  `LD_LIBRARY_PATH=app/native/lib app/native/FreeDRPBB10`.
- The BAR descriptor includes `access_shared`, which is required for the debug
  BAR to write logs under shared `misc/Free`.
- The connection form supports physical-trackpad selection, click-to-edit or
  activate, and trackpad navigation/selection inside the Scale list while
  preserving the existing touch behavior.
- Text fields show a bright insertion cursor only after the selected field is
  activated for editing, so trackpad selection-only focus is visually distinct.
- The connection form can load `.rdp` files from
  `/accounts/1000/shared/misc/Free` through the compact `RDP File` selector.
  Supported settings fill the normal form fields, `alternate shell` plus shell
  working directory are passed to FreeRDP when present, and RemoteApp
  `remoteapplication*` entries are sent through FreeRDP's client RAIL channel.
- The `RDP File` selector can now be reached by physical-trackpad navigation,
  and the lower form controls have extra spacing so `RDP File`, `Remember`, and
  `Connect` do not collide.
- When `Remember` restores a saved `.rdp` file name, the selected file is
  reloaded at startup and before connecting if it has not been parsed yet. This
  prevents the UI from showing an `.rdp` selection while connecting with
  `remote_app=no`.
- RemoteApp setup direct-loads FreeRDP's compiled-in static `rail` and
  `drdynvc` `VirtualChannelEntryEx` entries, then registers `rdpgfx` as the
  requested dynamic virtual channel. This bypasses the general addin loader
  path that is unsafe on BB10. Debug builds log static-entry lookup, direct
  load, and channel-loading begin/end lines around the RAIL startup path.
- Debug builds also run a short post-failure TCP probe when FreeRDP reports
  `0x00020006` before protocol negotiation, logging `tcp_diag_*` entries so
  socket-level failures can be separated from TLS/NLA/authentication failures.
  The probe logs local interfaces, resolved addrinfo entries, nonblocking
  connect attempts, pending errno values, and final socket errors.
- Network Auto Detect is enabled so Windows continuous RTT autodetect requests
  after RemoteApp/RDPGFX activation are answered instead of failing the active
  session. Debug builds include `network_auto_detect=true` in the
  `rdp_session` log line.
- RemoteApp compatibility now enables HiDef RemoteApp and RDPEGFX for RemoteApp
  windows, while keeping RemoteFX/H.264/AVC/AV1 disabled and preferring simpler
  GFX paths such as small-cache/planar. If a RemoteApp `.rdp` file does not
  provide `alternate shell`, the app now defaults the effective FreeRDP
  alternate shell to `rdpinit.exe`, and it advertises the FreeRDP RAIL support
  mask used by this PoC for shell integration, minimized-app hiding, window
  cloaking, and handshake-ex support. Debug builds log this as
  `rdp_remoteapp_shell`. If Windows returns
  `RAIL_EXEC_E_HOOK_NOT_LOADED` while the RemoteApp hook is still coming up,
  the client keeps the session connected, retries quickly for the first 30
  attempts, then continues at a slower retry interval instead of switching to
  the stopped/error screen. If Windows first reports reconnect session
  selection for old disconnected sessions, the client aborts that RemoteApp
  attempt and shows `RemoteApp blocked: log off old sessions` because the
  server is trying to reconnect to an old desktop session instead of starting a
  clean RemoteApp session. If Windows reports active-console handoff with
  `LOGON_MSG_BUMP_OPTIONS`, the client allows that handoff because Windows 10
  can use it for same-user console takeover, then keeps retrying RemoteApp
  launch while the RAIL hook loads. That active-handoff retry is bounded and
  eventually reports `RemoteApp launch timed out` instead of hanging
  indefinitely on `RAIL_EXEC_E_HOOK_NOT_LOADED`. Debug builds log
  `remoteapp_active_session_handoff`, `rdp_remoteapp_caps`,
  `rail_execute_retry_scheduled`, `rail_execute_retry_firing`, and
  `rdp_graphics`.
- RemoteApp RDPGFX rendering filters very small helper-window surfaces before
  adopting them as the visible frame. This prevents IME/language-bar surfaces
  such as the 192x64 Korean input toolbar from being scaled to the full app
  viewport. Debug builds log these as `rdpgfx_window_surface filtered_aux`.
- RemoteApp server-side close/disconnect now returns the UI to the connection
  form after the completed RDP worker is joined and destroyed. Debug builds log
  `rdp_loop_exit`, `rdp_session_finished`, `navigator_exit_request`, and
  `app_shutdown` lifecycle lines, and FreeRDP auto-reconnect is explicitly
  disabled for this PoC path.
- RemoteApp startup logs RAIL handshake callbacks and prefers monitored desktop
  `WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED` before sending the FreeRDP RAIL
  start command. If Windows reconnects to an existing session and never sends
  ARC completion, the first non-helper RDPGFX window surface marks startup ready
  and launches through `rdpgfx_surface_fallback`. Debug builds log handshake
  callbacks as `waiting_for_remoteapp_ready=true`, ARC launch as
  `rail_monitored_desktop arc_completed`, and fallback readiness as
  `rail_surface_fallback_ready`.
- Logon notice callbacks are decoded in the debug log and no longer switch an
  already connected session back to the connecting screen.
- Form trackpad movement uses a less sensitive navigation threshold plus a
  short per-step cooldown, and the Scale list trackpad direction matches the
  visual list.
- `readelf` shows the app needs `libfreerdp-client3.so.3`,
  `libfreerdp3.so.3`, and `libwinpr3.so.3`, and the packaged libraries expose
  matching SONAME values.
- `readelf` shows the packaged app and FreeRDP client/Core/WinPR libraries have
  RELRO and BIND_NOW hardening; BlackBerry `barchecker` passes with
  `-Wpie -Wrelro`.
- The previous OpenSSL 1.1-only unresolved symbol risks were rechecked against
  the packaged libraries and were not present as undefined symbols.
- The app was rebuilt after adding keyboard flag filtering, input queue
  coalescing, RDP-mode touch-move coalescing by touch ID, GL upload checks,
  render pacing, desktop-size clamping,
  framebuffer-size checks, TCP-only FreeRDP transport settings, two-step system
  Back disconnect handling, nonblocking Back cleanup, one-shot Alt/Shift input,
  Shift+Enter line-break input, `SYM`-held touch/trackpad drag that stays held
  until `SYM` is released,
  separated tap-click pointer events, paced touch-event rendering, two-finger
  vertical/horizontal wheel scrolling with smaller on-device scroll steps, 600
  ms long-press right click,
  one-finger relative pointer movement, physical trackpad pointer movement,
  SYM-key Backspace disconnect routing, physical pointer-event diagnostics, and
  shared-storage connection profile persistence.

Suggested device test order:

1. Install `FreeDRPBB10-freerdp-device-debug-devmode.bar` first on a BB10 device
   in development mode.
2. Enter server host/IP, port, user, optional domain, password, desktop size,
   and scale. Enable `Remember` before connecting if the profile should be
   reused after restart or reinstall.
3. Tap Connect or press Enter on the Scale field.
4. Expect a Connecting screen, then the remote framebuffer once FreeRDP receives
   the first GDI frame.
5. Basic input currently covers touch tap/release left-click, 600 ms still
   long-press right-click, one-finger relative pointer movement, `SYM`-held
   touch/trackpad left-button drag, and physical trackpad click/right-click,
   two-finger vertical/horizontal scrolling, printable ASCII/Unicode text,
   common navigation/function keys, Enter, Shift+Enter, Tab, Backspace, and
   basic Ctrl/Alt/Shift press/release events. Use ALT+ENTER to toggle the
   remote Windows Korean IME path.
6. If the connection still fails, copy
   `/accounts/1000/shared/misc/Free/FreeDRPBB10-debug.log` and
   `/accounts/1000/shared/misc/Free/FreeDRPBB10-freerdp-wlog.log` for TLS
   analysis.

The desktop size is clamped to the device's GL texture limit, no more than
1920 pixels per side, and no more than roughly 1920x1080 pixels total. The
default 720x720 at 100% scale is the safest first test value for BB10
square-screen devices.

The generated packages are test/dev packages from the local SDK. Installing on a
real BB10 device may still require the device to be in development mode and/or a
valid BlackBerry signing/debug-token setup.

Security note: the PoC accepts the server certificate for the current session so
that first-connection testing works without a certificate UI. That should be
replaced with a known-host or certificate confirmation flow before production
use.
