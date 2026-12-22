# WiFi module (native, launcher-integrated)

This is the native WiFi build that runs **inside the launcher**. It is not a
separate mode: the launcher keeps running on core 0 while this module runs on
core 1, always on.

```
core 0: launcher        menu, SD, USB, display, Companion Link
core 1: WiFi module     CYW43439 driver, lwIP, TCP server on 2323
```

The launcher detects the module in the game flash region at boot, starts it on
core 1, and reads its status from a fixed shared RAM page. There is no PLAY
step and no separate app.

## Files

- `wifi_module.c` — radio + lwIP + Companion Link protocol; entry point
  `wifi_module_entry()`.
- `wifi_shared.h` — shared status block, credential slot and command/reply
  rings (included by both the module and the launcher).
- `wifi_ap.c/.h` — AP-only SoftAP + DHCP server.
- `wifi_web.c/.h` — native HTTP + WebSocket server on port 80: status page, `/api/status`, `/ws`; switches to the app game host on request.
- `dhcpserver.c/.h` — MicroPython DHCP server used by the hotspot (advertises the captive portal URL as DHCP option 114).
- `wifi_dns.c/.h` — captive-portal DNS responder on UDP 53 while the hotspot is up.
- `lwipopts.h` — trimmed lwIP configuration.
- `CMakeLists.txt`, `build.sh` — Pico SDK build. The RAM window is relocated
  with linker `--defsym` options so the module's BSS cannot collide with the
  launcher.

The launcher side lives in `launcher/src/native_wifi.cpp`.

## Memory layout

| Region | Address | Use |
| --- | --- | --- |
| Launcher RAM | `0x20000000..0x20039000` | launcher BSS + heap |
| Shared page | `0x20039000..0x20039FFF` | status + rings |
| Module RAM | `0x2003A000..0x20040000` | module `.data` + `.bss` (24 KiB) |

The launcher's RAM region was reduced from 256 KiB to 228 KiB to make room.
The hole is filled by trimming three buffers: the ESP32 web server page
(16 KiB → 4 KiB), the Rubber Ducky script (16 KiB → 4 KiB) and the text editor
(16 KiB → 8 KiB).

## Flash it

1. Flash the launcher update first (`update.uf2`, 1.2.5 or newer). The new
   launcher knows how to detect and start the module.
2. Copy `wifi_module.uf2` to the SD card root.
3. On the PicoPad: **LOAD** from SD → `wifi_module.uf2`.
4. In the flash dialog press **Y** (raw preset), then **A** on FLASH.

The module replaces whatever game was in the game area. Flashing a game later
erases it; flash the module again to get WiFi back. The launcher's PLAY option
detects the module and refuses to jump into it.

The generated module UF2 now also patches its bundled boot2 to jump to
PicoDeck recovery (1 MB layout), so flashing it directly through BOOTSEL/RPI-RP2
is safe too — never use an older unpatched module UF2 there, because its
standard boot2 overwrites the launcher's recovery boot chain.

## WiFi credentials

The launcher reads `/wifi.cfg` from the SD card at boot and sends it to the
module:

```
ssid=MyNetwork
pass=MyPassword
```

Over USB you can also send (Companion Link console, target PicoPad):

```
WIFI CONNECT MyNetwork|MyPassword
WIFI STATUS
WIFI SCAN
```

Credentials are kept in RAM. The SD file is the persistent source of truth;
there is no internal flash write from this module, so it can never stall the
launcher.

## Settings > WIFI

The launcher's **SETTINGS → WIFI** menu drives this module when installed:

- **Scan networks** — live scan, pick a network, enter the password
- **Connect saved** — cycles through `/wifi_networks.cnf`
- **Saved networks** — list saved networks, **A** connect, **Y** forget,
  **LEFT/RIGHT** reorder, **X** back
- **Companion hotspot** — AP-only SoftAP (defaults `PicoPad` / `picodeck`, channel 3, 192.168.4.1; configured in `/Conf/hotspot.cnf`)
- **Disconnect** — leaves the network or stops the hotspot

Every successful station connection is saved automatically. The launcher keeps
up to 16 networks in `/wifi_networks.cnf`, newest first, and mirrors the newest
to `/wifi.cnf` for the ESP32 bridge. `/wifi.cfg` is imported once on upgrade.

## Hotspot

```
HOTSPOT START MyPicoPad|MyPassword
HOTSPOT START MyPicoPad|MyPassword|6      (optional channel 1-13)
HOTSPOT STATUS   -> HOTSPOT 2 0 192.168.4.1 MyPicoPad
HOTSPOT STOP
```

The launcher checks the `ap_features` capability bit before sending the
channel field, so older launcher/module combinations keep working. The
launcher stores hotspot settings in `/Conf/hotspot.cnf`.

The hotspot is AP-only: starting it drops the station link, stopping it
re-enables station mode and reconnects the last saved network. DHCP is built
in. TCP 2323 is reachable at `192.168.4.1`; the companion's FS commands are
forwarded to core 0 over the shared rings.

### Captive portal

While the hotspot is up, the module runs a wildcard DNS responder on UDP 53
that resolves every A query to `192.168.4.1`, DHCP advertises the portal URL
(option 114), and the port-80 server redirects unknown paths/host names to
`http://192.168.4.1/`. Phones and PCs therefore open the hotspot status page
automatically after joining. In game-host mode the same redirect lands on the
app's page. The DNS responder ignores queries while the hotspot is off.

## mDNS (module 1.6.0)

The module runs a small mDNS responder on UDP 5353 / multicast
`224.0.0.251`. It answers A queries for `picopad.local` with the current
station address, or `192.168.4.1` while the hotspot is up. The responder is
started/stopped with the module and joins/leaves the multicast group as STA or
AP interfaces come up. Use it directly (`http://picopad.local/`,
`picopad.local:2323`) or in the companion's WiFi host field.

## Game host (module 1.5.1+)

```
HOST SET <page> <page_len> <snap> <stride> <max> <conns> <conns_len>
HOST START MyPicoPad|MyPassword
HOST KICK 1
HOST STOP
HOST STATUS   -> HOST 2 0 192.168.4.1
```

The native port-80 server is reused: when idle it serves the status page and
`/api/status`; the HOST commands switch it to the app's page and a three-slot
game WebSocket. `HOST START` reuses an already-running hotspot (the launcher's
companion AP) and only starts one with the supplied SSID/password when none is
up. The app provides the HTML page and the snapshot/connection tables in app
RAM; the module reads the page from flash and broadcasts the newest snapshot
to three WebSocket slots. See `wifi_web.h`.

If the module is not installed, the menu falls back to the old ESP32 bridge
screens.

## What works

- Launcher and WiFi at the same time; menu stays responsive.
- TCP 2323 with `PING`, `INFO`, `STATUS`, `WIFI STATUS/SCAN/CONNECT/CLEAR`,
  `LINK STATUS`, `HELP`.
- The launcher's WiFi icon turns on when the link is up.
- `STATUS` over the launcher's USB Companion Link reports the WiFi link.
- USB Companion Link keeps working; `WIFI ...` commands are forwarded to the
  module and replies are relayed back.
- Hotspot mode serves the companion protocol on `192.168.4.1:2323`.
- The native HTTP server on port 80 serves `http://192.168.4.1/` (status page),
  `/api/status` and a WebSocket status feed on `/ws`. While the hotspot is up,
  other paths redirect to `/` so the OS captive-portal check opens the page.
- SD listings and uploads over WiFi (`FS LS`, `FS PUT`) are forwarded to the
  launcher and answered through the RPC rings. Uploaded long names are
  shortened to 8.3 and the saved path is returned.

## Current limits

- `APPS` / `THEMES` / `THEME ...` / `FS ...` over the module's TCP connection
  are forwarded to core 0. While an app is running, core 0 does not service
  them; a transfer pauses until the menu returns.
- The module has no SD/FAT, so it cannot read `/wifi.cfg` itself.
- Internal flash writes (settings save, game flash, launcher update) park
  core 1 in a RAM loop; WiFi pauses for the duration and resumes afterwards
  where applicable.
- Battery: GP29 is the radio's SPI clock while the module runs. The launcher
  samples the battery once before starting the module, caches it, and every UI
  battery read uses that cache. The module publishes the cached value in
  `STATUS`. It is not a live reading.

## Build

```sh
cd wifi_module
PICO_SDK_PATH=/usr/share/pico-sdk ./build.sh
```

Output: `dist/PICODECK_wifimod_<version>.uf2` (~570 KB).
