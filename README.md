# PicoDeck

[![CI](https://github.com/martinsuii/Picodeck/actions/workflows/ci.yml/badge.svg)](https://github.com/martinsuii/Picodeck/actions/workflows/ci.yml)

PicoDeck is a custom launcher and app platform for the
[Pajenicko PicoPad](https://picopad.eu), an RP2040 handheld. It runs on the
PicoPad Arcade (Pico W for native WiFi) and turns the device into a game
launcher, tool box and small app computer.

> **Derived from the PicoPad Arcade Launcher by MakerClassCZ.**
> The base launcher, the UF2 flashing/update tooling, the MakeCode Arcade
> display patching and the palette/CF2 work all come from
> <https://github.com/MakerClassCZ/picopad-arcade-launcher>.
> PicoDeck adds native WiFi, custom apps, the app store, the always-on
> companion and the recovery/snapshot work on top of that base.

## What it does

- Boots first and shows a launcher menu: **PLAY / LOAD / TOOLS / FUN / APPS /
  SETTINGS**.
- Flashes MakeCode Arcade `.uf2` games from the SD card and patches them at
  flash time so they run on the PicoPad's ST7789 display.
- Runs the Pico W's own WiFi radio on core 1 while the menu stays on core 0.
- Runs custom SD-card apps with a small app API.
- Serves an always-on USB companion protocol, so the desktop/Android app works
  without opening a special screen on the PicoPad.
- Keeps a separate recovery image so a broken launcher can still be recovered.

## Documentation

- **[Using PicoDeck](https://msuii.dev/Picodeck/using.html)** — install, update, games, WiFi,
  apps, store, companion, recovery and troubleshooting.
- **[Making apps](https://msuii.dev/Picodeck/apps.html)** — app SDK, API, `.pap` packages,
  examples and limits.
- **[Contributing](https://msuii.dev/Picodeck/contributing.html)** — builds, flash layout, safety rules,
  testing and releases.

## Features

### Games

- MakeCode Arcade UF2 support with signature-based patches that survive
  different MakeCode runtime versions:
  - ST7789 display init replaces the ILI9341 sequence
  - palette stub + 256-byte LUT at `0x10080000`
  - CF2 device config at `0x100FF000`
- **LOAD from SD** picks a `.uf2`, lets you toggle patches, flashes with a
  progress bar and verifies boot2.
- **PLAY** launches the flashed game; a watchdog reset from a game returns to
  it.
- Games and the native WiFi module share the game area, so **PLAY is disabled
  while the WiFi module is installed**.
- Game images are limited to **640 KB** in the current layout because the app
  slot lives above them.

### Recovery and safety

- `boot2` jumps to a separate **8 KB recovery image**, which then chain-loads
  the launcher. A bad launcher never takes recovery down with it.
- Hold **UP + X** at power-on/RESET for the recovery menu. It is a plain black
  console with small monochrome text: *Boot launcher / Reboot to bootloader /
  Reset settings / Wipe boot flags / Recovery info / Restart*. Destructive
  actions ask for confirmation, and Recovery info shows why recovery opened,
  launcher validation, layout and boot flags.
- Launcher updates write the **recovery image first**, then the launcher. A
  power loss leaves recovery intact.
- Game flashes write **boot2 first**, verify it, then write the game.
- **Flasher trasher** never erases sector 0; it invalidates the game vector and
  keeps boot2.
- Full-screen BSODs for the launcher, apps and WiFi module. On launcher/app
  BSODs **Y shows a QR code** linking to a plaintext crash report at
  `pico.msuii.dev/crash`, so it works even with no SD card.

### Native WiFi

- The Pico W radio runs on **core 1** from a separate module image
  (`wifi_module`, currently 1.6.0). The launcher stays on core 0.
- WiFi menu: Scan networks, Connect saved, **Saved networks** (list, connect, forget, reorder), WiFi status, HTTPS setup, Connection test, Companion hotspot, Disconnect.
- **mDNS:** the module answers `picopad.local` with its current station or hotspot IP (UDP 5353); use it from a browser or the companion on the same network.
- **Saved networks manager:** **SETTINGS → WIFI → Saved networks** — **A** connect, **Y** forget, **LEFT/RIGHT** reorder, **X** back. Forgetting the active network clears the link and tries the next saved one.
- **Hotspot mode:** an AP-only SoftAP (defaults `PicoPad` / `picodeck`,
  channel 3, configurable through the hidden hotspot settings screen and
  stored in `/Conf/hotspot.cnf`), at `192.168.4.1`. It runs in the background
  after starting and exposes the companion link on TCP 2323. A captive-portal
  DNS responder and HTTP redirects open the status page automatically after a
  phone/PC joins.
- **Saved networks:** `/wifi_networks.cnf` holds up to 16 networks, newest
  first. Every successful connection is saved automatically; `/wifi.cnf`
  stays as the two-line mirror the ESP32 bridge understands.
- **Auto-install:** open **SETTINGS → WIFI** with no module installed and it
  offers to flash `/wifi_module.uf2` (or `/apps/wifi_module.uf2`) for you. The
  WiFi BSOD also offers a reinstall.
- **Hotspot:** `SETTINGS → WIFI → Companion hotspot`. The phone joins the
  configured SSID (default `PicoPad` / `picodeck`) and the companion connects
  to `192.168.4.1:2323`. The launcher shows a smiley icon next to the WiFi
  icon while the companion host is running.
- The module also serves a small HTTP page at `http://192.168.4.1/` and a
  WebSocket status feed at `/ws`; file uploads still use the companion link.
  Apps can switch the same native server to their own page and game WebSocket
  with `AppHostStart` (module 1.5.1+).
- **HTTPS proxy:** run `tools/picodeck_proxy.py` on a PC on the same LAN; it
  writes `PROXY.PXY`, which **SETTINGS → WIFI → HTTPS setup** installs to
  `/Conf/PROXY.CFG`. Store/theme downloads and `https://` app GETs then go
  through `/T/<token>/https/<host><path>` with real TLS on the PC.
- Raw TCP for apps and a plain HTTP GET client in the module. No TLS in the
  module itself.
- The launcher keeps the module alive while apps run; leaving an app does not
  restart the device.

### Custom apps

- Apps are folders in `/apps` on the SD card:

  ```
  /apps/
    apps.cfg                 installed app ids
    index.txt                optional update index
    hello/
      app.ini                name=Hello
                             bin=app.bin
                             version=1.0
                             open=txt            (optional file types)
      app.bin                compiled app
      config.ini             per-app settings
      pubdata/               per-app files (the only writable folder)
  ```

- **APPS → App Store → From SD card** installs folders or single-file `.pap`
  packages.
- **APPS → App Store → From internet** downloads from
  `http://pico.msuii.dev/assets/apps/` as 3 KB chunks (plain HTTP; the
  desktop companion can proxy HTTPS if needed).
- **APPS** lists installed apps and launches them; **Y** opens the app manager:
  Launch, Reinstall, Edit config, Clear data, Remove.
- Apps can use the PicoLibSDK display/input/SD APIs plus:
  - system: exit, reboot, recovery, BOOTSEL, custom BSOD (Y shows crash QR)
  - config: `AppConfigRead/Write`, `AppDataPath`
  - WiFi: status, scan, connect, disconnect, `AppHttpGet`
  - raw TCP: `AppNetOpen/Send/Recv/Close` (module 1.2.18+)
  - ESP32 control link: `AppEsp32*` over UART0 GP0/GP1 to a classic ESP32
    running `martinsuii/esp32-ctrl` (commands, GPIO/I2C/SPI/UART, ESP32 WiFi)
  - theme: `AppTheme(...)`, `AppThemeName()`
  - files: `AppArgPath()` when opened from the file manager
  - peripherals: PWM sound, RTC/calendar, random, USB device (CDC/HID)
  - USB host: mass storage on an OTG adapter (`AppUsbHostInit`, `AppUsbMsc*`)
  - flash: `AppFlashErase/Write` for the game/WiFi area
  - permissions: `AppPermission(...)` prompts for network, flash, USB,
    BOOTSEL and recovery; grants are remembered per app
- **Permission prompts are consent UI, not a sandbox.** The RP2040 has no MPU;
  an app can still call the SDK directly. Install only apps you trust.
- **Leaving an app returns to the menu without rebooting.** The launcher
  snapshots its RAM to a reserved flash area before launching and the app's
  `AppExit()` restores it. The WiFi module keeps running.
- Apps are built with `apps_sdk/`; see [`apps_sdk/README.md`](apps_sdk/README.md).

### Companion

- Desktop (Linux/Windows) and Android companion:
  - choose **This computer** or **PicoPad** as the SD source
  - upload games/themes/files straight to the SD card over USB or hotspot,
    no card reader needed
  - browse/upload/rename/delete files on the SD card
  - **Prepare SD** (wipe + create `Apps`, `Arcade`, `Backups`, `Conf`,
    `Themes` and the first-boot marker)
  - theme editor with a 320×240 preview
  - UF2 inspection, staging updates
  - device status, app launching, **Companion Link**
- The PicoPad boots as USB CDC and runs the companion command service in the
  background, so no Companion Link screen is needed on the PicoPad.
- The Windows companion is a portable `.exe`; Linux is an AppImage; Android is
  an APK. See [`companion/README.md`](companion/README.md).

### First boot and SD card

- If no SD card is present, the launcher shows a clear warning and keeps
  WiFi/tools usable.
- The companion's **Prepare SD** creates:

  ```
  /Apps       custom apps
  /Arcade     MakeCode Arcade .uf2 games
  /Backups    game/flash backups
  /Conf       updates and configuration
  /Themes     .thm themes
  /FRESH.TXT  first-boot marker (8.3-safe)
  /.fresh     same marker for PCs
  ```

- `FRESH.TXT` / `.fresh` is created for compatibility; the first-boot tour is
  omitted from the release build to stay inside the 116 KB launcher region.
- The built-in SD File Manager hides `/Conf` and blocks changes inside it by
  default; allow access with the `/Conf` flag in the hidden developer menu.
- Log mode keeps events in a RAM ring and appends them to `/log.log` whenever
  the SD card is mounted.
- The **Docs** app (`apps_sdk/examples/docs`) is a pager that starts empty and
  downloads a self-extracting docs pack from `<storefront>/assets/docs/`; the
  **Developer codes** page is included in the downloaded pack (not bundled
  offline). Build the pack with
  `python3 docs_src/pack_docs.py --out <assets/docs>` and publish that folder
  with the storefront assets.

### Themes and tools

- Themes from `.thm` files on the SD card: colours, boot splash, screensaver,
  menu layout, text and shapes. See [`themes/README.md`](themes/README.md).
- **SETTINGS → Themes → Install from internet** downloads reviewed themes from
  `http://pico.msuii.dev/assets/themes/` and selects them.
- TOOLS: GPIO control, Rubber Ducky, SD file manager, image viewer, WiFi,
  Button Test, UF2 Inspector, Mount SD, and the debug shell in development
  builds. The companion service runs in the background; start
  the hotspot from **SETTINGS → WIFI → Companion hotspot**.
- FUN: Snake, USB gamepad, mouse jiggler, media remote, keyboard pranks, Paint,
  Calculator, Stopwatch, Timer, MIDI pad.

### Store and developer accounts

- **APPS → App Store → From internet** pulls apps from the configured
  storefront (default `http://pico.msuii.dev`) `/assets/apps/`; themes and the
  Docs app use the same chunked download. Self-hosters can change the
  storefront URL in the developer menu (`/Conf/store.cnf` is mirrored for the
  Docs app).
- <https://pico.msuii.dev> is the catalogue: browse and download without an
  account, upload with one.
- Registration needs a one-time token from a PicoPad. Enter `(35)789789` in
  **FUN → Calculator** to toggle Credential manager visibility (writes
  `/Conf/credman.txt`), then **SETTINGS → Credential manager** to generate a
  token.
- Uploads wait in a moderation queue. Approving publishes the chunks and
  `index.txt` that the device reads.
- The site and moderation server source lives in `storefront/`; it is built
  and deployed separately from the firmware. It also exposes a JSON API at
  `/api/v1` for catalogue browsing, search, uploads and moderation (see
  `storefront/README.md`).

### Version note

PicoDeck **1.0.0** was a version reset after the earlier 1.x builds. The
updater compares versions, so applying 1.0.0 over 1.6.0 shows
`version is not newer (A: force)` — press **A** once.

**1.0.1** moves the store to `pico.msuii.dev/assets/`, adds
**Themes → Install from internet**, the calculator developer code, and the
credential manager for developer accounts.

**1.0.2** adds HMAC-signed device tokens (the server now rejects random or
hand-typed tokens before any lookup) and closes a race that could create two
accounts from one token.

**1.0.3** adds the native hotspot, automatic multi-network WiFi saving,
SD uploads over the USB/WiFi companion link, the PicoPad SD source in the
companion, and the background companion smiley icon.

**1.0.4** fixes HTTP downloads with keep-alive servers (app store), adds
8.3 filename handling and wrap/clip for long app text, adds the module HTTP
page/WebSocket status server, and polls the companion service from more
screens.

**1.0.5** adds **TOOLS → Mount SD** (USB mass storage), removes the old
dev-only SD reader, and shrinks the app slot to 248 KB to make room for the
MSC class. Existing apps under 248 KB keep working.

**1.0.7** adds the plain-HTTP **online updater** (storefront mirrors the newest GitHub release under `/assets/updates/`), the **USB host mass-storage driver + USB File Manager** app, and the storefront versioned JSON API.

**1.0.6** is the previous update after 1.0.5. It hardens SD writes and
overwrite handling, adds the saved-network manager and mDNS
`picopad.local` (WiFi module 1.6.0), `AppToast`/`AppFilePicker`, theme schema
`version=1` validation with rich metadata, the app theme palette v2, crash QR
reports served as plaintext on `pico.msuii.dev/crash`, companion update
checks (companion 1.2.1), safer WiFi-module detection, and a module UF2 whose
boot2 preserves the recovery chain.

## Flash layout (1 MB default)

```
0x10000000  boot2 (256 B)              -> recovery
0x10000100  game / WiFi module area     up to 0x100A0000 (640 KB)
0x10050000  launcher RAM snapshot      0x37800, used only while an app runs
0x100A0000  custom app slot             248 KB
0x100DE000  app install record          4 KB
0x100DF000  launcher main               112 KB
0x100FB000  old-recovery stub           256 B
0x100FB100  launcher late code          3.75 KB
0x100FC000  recovery                    8 KB
0x100FE000  settings                    4 KB
0x100FF000  CF2 config                  4 KB
```

The launcher image also carries a 24-byte trampoline at the old recovery
address `0x100FB000`; older boot2 images and WiFi-module UF2s still reach the
new recovery at `0x100FC000`.

The second 1 MB of flash is left untouched (CIRCUITPY-safe) in the default
layout. A 2 MB layout is available with `-DLAUNCHER_2MB=1` (launcher/stub/late
at `0x101DF000` / `0x101FB000` / `0x101FB100`, recovery at `0x101FC000`).

## Hidden calculator codes

Enter these codes in **FUN → Calculator**, including the brackets:

| Code | Action |
| --- | --- |
| `(35)789789` | Toggle **Credential manager** visibility in SETTINGS (`/Conf/credman.txt`). |
| `(35)471471` | Open **hotspot settings** (SSID, password, channel 1–13; saved to `/Conf/hotspot.cnf`). |
| `(35)108108` | Toggle **log mode** (RAM ring flushed to `/log.log` when SD is mounted). |
| `(35)888222` | Open **developer menu**: backlight, log mode, `/Conf` access, storefront URL, raw settings flags (skip boot splash, no screensaver, no WiFi autostart, no app snapshot, plus raw 0x00-0xFF value), reset defaults. |
| `(35)888999` | Open **companion protocol console** (whitelisted query commands). |

## Build

### Launcher and recovery

```bash
source setup_env.sh
cd launcher
EXTRA_CFLAGS="-DLAUNCHER_RELEASE" ./c.sh
```

Outputs in `launcher/`:

- `PICODECK_install.uf2` — boot2 + launcher + recovery (BOOTSEL install)
- `PICODECK_update_<version>.uf2` — launcher + recovery (SD update; the
  version comes from `launcher/src/main.h`)
- `PICODECK_update.uf2` — convenience copy
- `recovery/RECOVERY.uf2` — recovery image alone

### WiFi module

```bash
cd wifi_module
./build.sh
```

Output: `wifi_module/dist/PICODECK_wifimod_1.6.0.uf2`. Copy it to the SD as
`wifi_module.uf2` for the in-launcher installer.

### Apps

```bash
cd apps_sdk
./build.sh examples/hello       # builds examples/hello/app.bin
python3 pack.py examples/hello  # builds examples/hello/hello.pap
```

### Companion

```bash
cd companion
node server.js                  # web UI + API on http://localhost:8787
node desktop/build.js           # Linux Electron folder + tarball
node android/build.js           # Android APK (needs an Android SDK)
```

Release builds use electron-builder for the Windows portable `.exe` and the
Linux AppImage; the config lives in `companion/package.json`.

### Prerequisites

- ARM GNU Toolchain 12.x or newer (`arm-none-eabi-gcc`)
- GNU Make and Python 3.8+
- Node.js 18+ for the companion; Node.js 22.13+ (24 LTS recommended) for the
  storefront, which uses the built-in `node:sqlite`
- Android SDK (build-tools 34, platform android-34) for the APK
- Electron (or electron-builder) for the desktop builds

### CI and tests

`.github/workflows/ci.yml` builds the launcher (release and dev), every
`apps_sdk` example and the WiFi module, and runs the host tests. The test
suites cover the `.pap` packer, UF2 tooling, flash-layout invariants, the
storefront package validator and the companion UF2/theme parsers. They do not
replace the on-hardware checklist in the
[contributing guide](https://msuii.dev/Picodeck/contributing.html).

Run the same checks locally:

```bash
scripts/test.sh          # host tests + docs drift check
scripts/clean.sh         # remove generated build output
```

## Usage

1. **New device:** flash `PICODECK_install.uf2` in BOOTSEL mode (drag it onto
   the `RPI-RP2` drive).
2. **Existing PicoDeck:** with WiFi connected use **SETTINGS → Update
   launcher** to download the newest release, or copy the update to the SD as
   `update.uf2` and use the same menu item offline.
3. Copy the WiFi asset to the SD as `wifi_module.uf2`; open
   **SETTINGS → WIFI** and accept the install prompt.
4. Put MakeCode Arcade games in `/Arcade` and load them with **LOAD from SD**.
5. Put apps in `/Apps`; install them from **APPS → App Store → From SD card**.
6. If the launcher breaks, hold **UP + X** at power-on for recovery, or flash
   the install image via BOOTSEL.

## Repository layout

```
├── launcher/            launcher firmware, recovery, UF2 tooling
├── wifi_module/         native WiFi module (core 1)
├── wifi_link/           standalone WiFi test app (not built by default)
├── esp32/               legacy ESP32 bridge firmware (no longer built)
├── apps_sdk/            app API, linker script, packer and examples
├── companion/           desktop/Android companion, server, web UI
├── storefront/          pico.msuii.dev catalogue and moderation server
├── themes/              example themes and theme format docs
├── docs/                static HTML docs site
├── docs_src/            markdown docs source + build.py
├── scripts/             clean, flash-budget and test helpers
├── tests/               host-side Python tests
├── .github/             CI workflow and issue/PR templates
├── picolibsdk/          vendored, pruned PicoLibSDK (picopad10)
└── setup_env.sh/.bat    PICO_ROOT_PATH setup
```

## Credits

PicoDeck would not exist without these projects:

- **[MakerClassCZ/picopad-arcade-launcher](https://github.com/MakerClassCZ/picopad-arcade-launcher)**
  — the base PicoPad Arcade launcher, UF2 flashing/update tooling and the
  MakeCode Arcade display/palette patching. PicoDeck is derived from it.
- [Panda381/PicoLibSDK](https://github.com/Panda381/PicoLibSDK) — the alternative
  RP2040/RP2350 SDK used by the launcher and apps.
- [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk) and the
  CYW43 driver — used by the native WiFi module.
- [Pajenicko PicoPad](https://github.com/pajenicko/picopad) — the hardware.
- [microsoft/uf2](https://github.com/microsoft/uf2) — UF2 format and tools.
- [microsoft/pxt-arcade](https://github.com/microsoft/pxt-arcade) — MakeCode
  Arcade runtime and games.

## Limits and honest notes

- **No app sandbox.** The RP2040 has no MPU. A malicious app can write flash and
  brick boot2. Only install apps you trust; BOOTSEL is the last recovery.
- **No TLS in the WiFi module.** The direct app store is plain HTTP; the
  desktop companion can fetch HTTPS and proxy packages.
- **No companion authentication.** The hotspot uses WPA2, but anyone who joins
  it can upload files. Change the default password in the hidden hotspot
  settings if you use the hotspot in public.
- **App snapshot flash writes.** Returning from an app without a reboot saves
  ~227 KB to flash on launch, which costs a second or two and some flash wear.
- **Windows companion** does not bundle the native `serialport` module in this
  release; use the PicoPad's WiFi TCP link on Windows.
- The legacy ESP32 WiFi/Bluetooth tools are no longer part of the launcher.
