# Using PicoDeck

PicoDeck is the menu that starts on a PicoPad Arcade. From here you can play
MakeCode Arcade games, use the built-in tools, connect WiFi, install and run
custom apps, and manage the SD card.

## What you need

- A PicoPad Arcade. Native WiFi needs the **Pico W** version.
- A microSD card (FAT32/exFAT; the PicoPad reads 8.3 names).
- A USB cable for flashing and for the desktop companion.

## Install

For a new PicoPad or a device whose boot is broken:

1. Hold **BOOTSEL** while plugging the PicoPad into the computer.
2. A drive called `RPI-RP2` appears.
3. Drag `PicoDeck-1.0.7-install.uf2` onto it.
4. The PicoPad reboots into PicoDeck.

The install image contains boot2, the launcher and the recovery image. It
**replaces any flashed game**.

## Update

**Online:** with WiFi connected, open **SETTINGS → Update launcher**. If there
is no `update.uf2` on the SD card, the launcher fetches the newest release
from `http://pico.msuii.dev/assets/updates/` (a plain-HTTP mirror of the GitHub
release), asks for confirmation, downloads it and flashes it.

**Offline:**

1. Copy the update file to the SD card as `update.uf2`.
2. On the PicoPad: **SETTINGS → Update launcher**.
3. Select the file and confirm.

Updates write the **recovery image first**, then the launcher, so a power loss
still leaves a working recovery menu.

> **Version reset:** 1.0.0 is lower than the earlier 1.6.0 build. The updater
> shows `version is not newer (A: force)` — press **A** once.

## First boot

The first-boot tour is omitted from the release build to fit the launcher
region. The folders are: **Apps**, **Arcade**, **Themes**, **Backups** and
**Conf**.

If no SD card is inserted, the launcher shows a warning and carries on. WiFi
and the built-in tools still work, but games, themes and apps need the card.

## SD card layout

```
/Apps/                 custom apps
/Arcade/               MakeCode Arcade .uf2 games
/Backups/              game/flash backups
/Conf/                 updates and configuration
/Conf/credman.txt      credential manager visibility marker (hidden)
/Conf/cred.txt         developer registration token (hidden)
/Conf/hotspot.cnf      hotspot SSID, password and channel (optional)
/Conf/store.cnf        storefront base URL for self-hosters (optional)
/log.log               log mode output (appended when SD is mounted)
/Themes/               .thm themes
/apps.cfg              installed app ids (created by PicoDeck)
/index.txt             optional app update index
/FRESH.TXT, /.fresh    first-boot marker (compatibility)
/wifi.cnf              newest WiFi network (two lines, ESP32-compatible)
/wifi_networks.cnf     up to 16 saved WiFi networks, newest first
/wifi_module.uf2       native WiFi module for auto-install
```

Case does not matter to the PicoPad's FAT layer, but keep names 8.3-safe when
possible. The companion's **Prepare SD** creates this structure for you.

## Main menu

```
PLAY
LOAD from SD
TOOLS
FUN
APPS
SETTINGS
```

- **PLAY** launches the flashed game. It is disabled when the native WiFi
  module is installed, because the module and games share the same flash area.
- **LOAD from SD** flashes a `.uf2` game (or the WiFi module).
- **TOOLS / FUN** contain the built-in apps.
- **APPS** is the custom app list and the App Store.
- **SETTINGS** has WiFi, themes, backlight, system info, flash tools and SD
  update.

## Games

PicoDeck patches MakeCode Arcade images for the PicoPad's ST7789 display and
palette. The patches are found by signature, so most MakeCode runtime versions
work.

1. Copy `.uf2` games to `/Arcade` (any folder works with LOAD).
2. **LOAD from SD**, pick the game.
3. Confirm the patch options (the defaults are right for PicoPad).
4. Wait for the flash, then the PicoPad reboots into the game.

A watchdog reset from a running game returns to the game. The hardware RESET
button returns to the launcher.

**Limits**

- Game images must fit below the app slot: **640 KB** in the current layout.
- Loading a game replaces the native WiFi module. Reinstall the module from
  **SETTINGS → WIFI** when you want WiFi back.
- A power loss during the 256-byte boot2 write is the only case that needs
  BOOTSEL recovery; boot2 is written first and verified to make that window as
  small as possible.

## WiFi

Native WiFi runs the Pico W radio on core 1 while the menu runs on core 0.

### Install / reinstall

- Open **SETTINGS → WIFI** with no module installed. PicoDeck offers to flash
  the module.
- Put `wifi_module.uf2` in the card root or `/apps` first.
- The prompt warns that the module replaces a flashed game.
- If the module is installed but failed, the blue WiFi BSOD offers
  **A: reinstall** too.
- You can still use **LOAD from SD** to flash the module manually.

### Connect

- **SETTINGS → WIFI → Scan networks** lists nearby SSIDs (duplicate SSIDs are merged to
  the strongest RSSI).
- **Connect saved** cycles through `/wifi_networks.cnf`.
- **Saved networks** lists the saved networks (`*` marks the active one):
  **A** connect, **Y** forget, **LEFT/RIGHT** move the network up/down, **X**
  back. Forgetting the active network clears the link and tries the next saved
  network.
- Every successful connection is saved automatically, newest first, up to 16
  networks. The newest is mirrored to `/wifi.cnf` for the ESP32 bridge.
- **mDNS:** when connected, `picopad.local` resolves to the PicoPad's current
  address (home network IP or `192.168.4.1` in hotspot mode). Use it in the
  companion's WiFi host field or a browser on the same network.
- **Companion hotspot** starts an AP-only hotspot at `192.168.4.1` using
  `/Conf/hotspot.cnf` (default `PicoPad` / `picodeck`, channel 3). It stays on
  in the background after you leave the menu. The hotspot runs a captive
  portal (wildcard DNS, DHCP option 114 and HTTP redirect), so phones and PCs
  open `http://192.168.4.1/` automatically after joining.
- While WiFi is running, `http://192.168.4.1/` serves a small status page and
  `/ws` provides a WebSocket status feed.

### Companion uploads without a card reader

Install the companion app on a phone/PC, connect it over USB or the hotspot,
then choose **PicoPad** as the SD source. The SD tab can list folders and
upload files straight to the card. This uses the `FS` commands over the
companion link; no SAF folder or card reader is needed. Long names are
shortened to 8.3, and the saved name is shown after the upload.

### HTTPS proxy

The PicoPad has no TLS stack. A small proxy script on a PC/phone on the same
network provides HTTPS for the launcher stores and custom apps.

1. Run the script:
   ```bash
   python3 tools/picodeck_proxy.py --sd /media/you/SDCARD
   # or: python3 tools/picodeck_proxy.py --output /some/folder
   ```
   It listens on port 8788, detects the LAN IP, generates a token, and writes
   `PROXY.PXY` (single line: `host|port|token`) to the current directory,
   `--output`/`--sd`, or the `output=` path in `proxy.ini`. Copy
   `tools/proxy.ini.example` to `proxy.ini` to configure `allow_all` vs
   `allow=` allowlist, host, port, token and output. `--allow-all` allows any
   public HTTPS host; localhost/private targets stay blocked unless
   `--allow-private` is set.
2. Put the SD card in the PicoPad and connect WiFi.
3. **SETTINGS → WIFI → HTTPS setup** finds `PROXY.PXY`, validates it, pings
   `/T/<token>/ping`, asks to install, writes `/Conf/PROXY.CFG`, verifies it,
   and deletes the root `PROXY.PXY`. In HTTPS setup: **A** install, **Y**
   runs the HTTP/HTTPS connection test, **LEFT** removes an installed proxy,
   **X** back. The main WIFI menu also has **Connection test** (asks `pico.msuii.dev`
   over HTTP and HTTPS and shows both results) and **WiFi status** (connected
   network, IP, subnet mask, and proxy state: **CONNECTED** when the installed
   proxy answers, **CONFIGURED** when installed but unreachable, **OFF** when
   no proxy is configured).
4. While active, `http://pico.msuii.dev/...` requests and app `https://` GETs
   are sent through the proxy. The script's console shows connected devices
   (IP, request count, bytes, last URL), and `GET /T/<token>/status` returns
   the same table. Disable periodic updates with `status_interval=0`.

The LAN hop from PicoPad to PC is plain HTTP (the token authenticates it); the
PC-to-internet hop is verified HTTPS. The proxy must stay running on a machine
reachable from the PicoPad.

### Notes

- The launcher keeps the module running when you launch an app.
- **PLAY is disabled** while the module is installed.
- No TLS: apps and the store can use plain HTTP only. The desktop companion
  can proxy HTTPS.
- If WiFi fails, use **SETTINGS → WIFI → WiFi status** and the WiFi BSOD stage
  to diagnose. A missing or half-flashed module is the usual cause.

## Apps

Custom apps live on the SD card.

### Install from SD

1. Copy an app folder to `/Apps` (it needs `app.ini` + `app.bin`), or copy a
   single `.pap` package there.
2. **APPS → App Store → From SD card**.
3. Pick the app and press **A** to install.
4. **X** returns; the app appears in the APPS list.

Already-installed apps are dimmed in the SD list. A `.pap` package is hidden
when an app folder with the same id already exists, so the same app is not
listed twice under different names.

### Install from the internet

**APPS → App Store → From internet** downloads from
`http://pico.msuii.dev/assets/apps/` in 3 KB chunks. It needs WiFi connected.
The online list checks what is already installed: matching versions are marked
**installed** (dimmed), newer store versions are marked **update** and can be
installed with **A**. The temporary `.pap` download is removed after install,
so it does not show up in **From SD card**.

Every package in the store is reviewed before it is published. The desktop
companion can proxy HTTPS if you run a different store.

### Run and manage

- The APPS list has **App Store** first, then installed apps.
- **A** launches the selected app.
- **Y** opens the app manager:
  - **Launch**
  - **Reinstall** (force the app back into the flash slot)
  - **Edit config** (key/value editor for `config.ini`)
  - **Clear data** (delete config + pubdata, keep the app)
  - **Remove** (remove from the list, keep the files)
- Leaving an app returns to the menu **without rebooting**. The launcher
  snapshots its RAM before the app starts and restores it on exit.
- Apps with `open=txt,bmp,...` in `app.ini` appear in the file manager's
  **Open with** chooser.

### Packages

A `.pap` is a single-file app package. Pack one from the app folder:

```sh
cd apps_sdk
python3 pack.py examples/hello
```

Copy the `.pap` to `/Apps`. The launcher extracts it, verifies `app.ini` and
`app.bin`, and registers it. See [Making apps](making-apps.md).

### Update index

`/apps/index.txt` can mark installed apps as out of date:

```
# id|version|size|url|name
hello|1.0|14014|hello.pap|Hello
```

If the index version is newer than the app's `app.ini` version, APPS shows
`(update)`.

## Themes

A theme is a `.thm` text file in `/Themes`. It can restyle the boot screen,
the screensaver and the menu colours and layout. See
[themes/README.md](https://github.com/martinsuii/Picodeck/blob/main/themes/README.md)
for the file format.

### Pick a theme

**SETTINGS → Themes** lists `Default` plus every `.thm` file on the card
(deduplicated when `/themes` and `/Themes` are the same FAT folder).
**A** applies the highlighted theme, **X** goes back. The active theme is
marked with `*`. Theme validation issues are reported with line numbers by the
companion theme studio and storefront. Theme metadata (`name=`, `author=`,
`description=`, `tags=`, `min_launcher=`, `preview=`, `version=1`) is shown in
the companion theme list and used by the theme store.

### Install from the internet

1. Connect WiFi first (**SETTINGS → WIFI**).
2. **SETTINGS → Themes → + Install from internet**.
3. The list marks themes already on the card as **installed** (dimmed).
   Pick a theme and press **A**. It downloads in 3 KB chunks into `/Themes`
   and becomes the active theme.
4. Press **X** to go back; the new theme is already selected.

## Developer accounts

The store at <https://pico.msuii.dev> accepts uploads from registered
developers. Registration needs a token from a PicoPad, so accounts are tied to
a device.

### Enable Credential manager

1. Open **FUN → Calculator** and type the credential manager code from the
   README's **Hidden calculator codes** section, including the brackets.
2. The code toggles `/Conf/credman.txt` directly and shows a short ON/OFF
   message.
3. While `credman.txt` exists, **SETTINGS** shows an extra entry:
   **Credential manager**.

### Generate a token

1. **SETTINGS → Credential manager**.
2. Press **A** to generate a token, e.g.
   `PICO-DEV-4F2A91C0-7B3E55D8-11223344-55667788`. It contains 8 random bytes
   plus a keyed checksum, so the server can tell a real device token from a
   typed random string.
3. It is saved to `/Conf/cred.txt` and shown as text and as a QR code that
   points at the registration form.
4. Press **A** again to replace the token (asks first). A token that is
   already registered cannot be used again.

### Register and upload

1. Open <https://pico.msuii.dev/register> and enter the token, a username and
   a password.
2. Upload `.pap` app packages or `.thm` themes at `/upload`.
3. Uploads wait in the moderation queue. **My uploads** shows `pending`,
   `approved` or `rejected` with a reason.
4. Once approved the package is published and appears in the store, in the
   device's **App Store → From internet** and in
   **Themes → Install from internet**.

To hide it again, run the same calculator code; the Credential manager
disappears from SETTINGS and the token file stays on the card until you
replace it.

> The visibility toggle is a speed bump, not a security boundary. Anyone who
> can read the SD card can read the token, and the calculator code is in the
> source. The server enforces one account per token and reviews every package
> before it is published.

### File Manager, settings and logs

- The built-in SD File Manager hides `/Conf` and blocks changes inside it by
  default. The developer menu can allow `/Conf` access again.
- The developer menu (`(35)888222` in the calculator) holds backlight, log
  mode, `/Conf` access, the storefront URL (default `http://pico.msuii.dev`)
  and the raw settings flags: skip boot splash, no screensaver, no WiFi
  autostart, no app snapshot, plus a direct 0x00-0xFF raw flags value. The URL
  is mirrored to `/Conf/store.cnf` for the Docs app; self-hosters can point it
  at their own HTTP storefront.
- Log mode writes a RAM log and appends pending lines to `/log.log` whenever
  the SD card is mounted. If the card is removed, logging continues in RAM.
- The **Docs** app (`APPS → App Store → From internet` or the `.pap` built
  from `apps_sdk/examples/docs`) is a pager for PicoDeck tutorials. It starts
  empty and downloads a self-extracting docs pack from
  `<storefront>/assets/docs/` into its `pubdata` folder. The downloaded pack
  includes a **Developer codes** page at the bottom; nothing is bundled
  offline.

## Companion app

The desktop and Android companion can:

- browse, upload, rename and delete files on the SD card
- **Prepare SD** — wipe the card and create `Apps`, `Arcade`, `Backups`,
  `Conf`, `Themes` and the first-boot marker
- edit themes with a live 320×240 preview
- inspect UF2 files and stage updates
- check the installed version and look for a newer companion release
  (**Help → Companion → Check for updates**)
- show device status, launch apps, switch themes, reboot, enter BOOTSEL

The PicoPad exposes **USB CDC at boot** and runs the companion service in the
background. You do **not** need to open the Companion Link screen.

- Linux: AppImage or `node companion/server.js`
- Windows: portable `.exe` (use WiFi TCP for the device connection)
- Android: APK

> **Prepare SD deletes everything on the card.** Back it up first. It only
> works when the card is mounted on the computer, not while it is inside the
> PicoPad.

## Recovery

- Hold **UP + X** at power-on / RESET to open the recovery menu.
- Recovery lives in its own 8 KB flash partition and is started by boot2
  before the launcher. A broken launcher cannot take it down.
- Recovery is a plain black console with small monochrome text: **Boot launcher**,
  **Reboot to bootloader**, **Reset settings**, **Wipe boot flags**,
  **Recovery info**, **Restart**. Reset settings and Wipe boot flags ask for
  confirmation; Recovery info shows the recovery reason, launcher status,
  layout and boot flags.
- Launcher updates write the recovery image first, then the launcher. Older
  boot2 images still reach the new recovery through a tiny stub at the old
  recovery address, so updates stay safe during migration.
- If recovery itself is broken, use **BOOTSEL** and flash the install image.

## Crash QR reports

On a launcher or app BSOD press **Y** to show a QR code. Scan it with a phone
to open a plaintext crash report at `https://pico.msuii.dev/crash`:

- Launcher: version, IRQ, PC, CFSR, HFSR, R0–R3, R12, LR, xPSR and SP
- App: app id, custom crash lines/code, and full fault registers on hard faults

Press **Y** again to return to the BSOD, or **A/X** to restart. No SD card is
needed. The site simply decodes the report from the URL query parameter and
returns it as `text/plain`; `/crash?text=hello` echoes any plain query text.

## Troubleshooting

| Problem | Try |
| --- | --- |
| "No SD card" on boot | reinsert the card; run `fsck.vfat -a /dev/sdX` on a PC if it was removed while writing |
| app install fails / SD write error | card is read-only/full or the FAT is damaged; backup, `fsck`, retry |
| WiFi scan times out | check **SETTINGS → WIFI → WiFi status**, reinstall the module, check the BSOD |
| WiFi says wrong password / no network | verify `/wifi.cnf`, 2.4 GHz network, WPA2 |
| app crashes | press **Y** and scan the crash QR code |
| device won't boot | **UP + X** for recovery, or **BOOTSEL** + install UF2 |
| app shows `(update)` forever | bump `version=` in the app's `app.ini` and the index together |

## Limits

- No app sandbox (no MPU). Only install apps you trust.
- Native WiFi and games share the flash area; PLAY is disabled with the module.
- Game images: 640 KB max in the 1 MB layout.
- Apps: 248 KB max, and the launcher flash is nearly full.
- No TLS in the WiFi module; the direct store uses HTTP.
- Exiting an app writes a 227 KB launcher snapshot to flash, so app launch is a
  little slower and uses flash endurance.
- The Windows companion does not bundle the native serial module in this
  release; use WiFi TCP.
