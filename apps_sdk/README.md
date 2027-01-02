# PicoPad custom apps

Apps are normal PicoLibSDK programs that live on the SD card and are launched
from the launcher's **APPS** menu. They run while the native WiFi module keeps
running on core 1.

## Package layout

```
/apps/
  apps.cfg                  installed ids (managed by the launcher)
  hello/
    app.ini                 name=Hello
                            bin=app.bin
                            version=1.0
    app.bin                 built by ./build.sh
    config.ini              created on install, use AppConfig*
    pubdata/                optional, your files/saves (only writable folder)
```

The launcher copies `app.bin` into a 248 KB flash strip when you launch it.
If the SD file has not changed, the copy is skipped.

## Build

From the repo root:

```bash
source setup_env.sh          # sets PICO_ROOT_PATH
cd apps_sdk
./build.sh examples/hello
```

`./build.sh` compiles every `.c` / `.cpp` in the app folder, links it at
`0x100A0000` with `app.ld`, and writes `<folder>/app.bin`.

Copy the whole app folder to `/apps` on the SD card, then on the PicoPad:

**APPS -> App Store -> From SD card -> <app> -> Install**

## Writing an app

```c
#include "include.h"     // PicoLibSDK + app API

void AppMain(void)
{
    DrawClear();
    DrawText2("Hello", 10, 10, COL_YELLOW);
    DrawText(AppWifiIp(), 12, 50, COL_WHITE);
    DispUpdate();

    while (1) {
        if (KeyGet() == KEY_X) return;   // return = back to the launcher
        WaitMs(30);
    }
}
```

Everything the built-in tools use is available: `DrawText`, `DrawRect`,
`DispUpdate`, `KeyGet`, PWM sound, RTC/calendar, random, the USB device stack,
`FileOpen`/`FindOpen`, `WaitMs`, ...

### Permissions

Some calls ask the user first. The dialog uses **A: allow (remember)**,
**B: allow once**, **X: deny**. Remembered grants are stored in the app's
`config.ini` under `permissions=`. The dialog draws over the current screen;
redraw afterwards.

Flags: `APP_PERM_NETWORK`, `APP_PERM_FLASH`, `APP_PERM_USB`,
`APP_PERM_BOOTSEL`, `APP_PERM_RECOVERY`, `APP_PERM_ESP32`.

```c
if (AppPermission(APP_PERM_NETWORK, "fetch the weather"))
    AppHttpGet("http://example.com/", buf, sizeof(buf));
```

`AppPermission`/`AppHasPermission` are public so an app can ask up front.
These prompts are **consent UI, not a sandbox** — see the rules below.

### API

System:
- `AppExit()` - back to the launcher menu
- `AppReboot()` - restart
- `AppRecovery()` - reboot into the recovery menu (requires approval)
- `AppBootsel()` - reboot to the `RPI-RP2` USB drive (requires approval)
- `AppBsod(title, line1, line2, code)` - themed crash screen; **Y** shows a crash QR
- `AppBatteryMv()`, `AppId()`

Config / data:
- `AppConfigRead(key, buf, max)` / `AppConfigWrite(key, value)`
- `AppDataPath()` -> `/apps/<id>/pubdata` (the only writable folder)

USB and flash:
- `AppUsbInit(setup_desc)` - take over USB as a device (requires approval)
- `AppUsbHostInit()` - switch the port to host mode (requires approval)
- `AppUsbMscPresent()` - USB mass-storage stick ready (LUN 0)
- `AppUsbMscBlockCount()`, `AppUsbMscBlockSize()`
- `AppUsbMscRead(lba, buf, count)`, `AppUsbMscWrite(lba, buf, count)`
- `AppUsbHostExit()` - leave host mode
- `AppFlashErase(addr, size)` - erase game/WiFi flash (requires approval)
- `AppFlashWrite(addr, data, size)` - program game/WiFi flash (requires approval)

The `examples/usbfm` app is a dual-pane SD ↔ USB file manager built on these
calls plus FatFs. It is the reference for USB host + mass storage.

USB host notes:
- The OTG adapter must supply VBUS; many micro-USB ports only accept power.
- Bulk-Only Transport, LUN 0 only. FAT12/16/32; no exFAT.
- The port cannot be a device and a host at the same time. Switching resets
  the USB peripheral; returning to the launcher tears host mode down.

WiFi (native module on core 1):
- `AppWifiPresent()`, `AppWifiReady()`, `AppWifiLinkUp()`
- `AppWifiIp()`, `AppWifiRssi()`, `AppWifiSsid()`
- `AppWifiScan()`, `AppWifiConnect()`, `AppWifiDisconnect()`
- `AppHttpGet(url, buf, max)` - plain HTTP, or `https://` through the installed SD proxy (requires approval)
- `AppNetOpen/Send/Recv/State/Close` - raw TCP (requires approval)
- `AppHotspotStart/Stop`, `AppHotspotState/Clients/Ip/Ssid` - AP-only SoftAP
  (module 1.4.0+, requires the network permission)
- `AppHostStart/Stop/Features/State/Clients/Ip/Ssid/Kick/Broadcast/Synced/PollEvent/ReadInput`
  - app-owned HTTP page + game WebSocket host over the hotspot (module 1.5.0+)

ESP32 control link (martinsuii/esp32-ctrl over UART0 GP0/GP1, 115200):
- `AppEsp32Init()`, `AppEsp32Ping(timeout_ms)`
- `AppEsp32Command(cmd, response, max, timeout_ms)` - send any esp32-ctrl
  command and get the raw JSON reply (requires `APP_PERM_ESP32`)
- `AppEsp32Ok(response)`, `AppEsp32JsonInt/Str/Bool`, `AppEsp32LastError()`
- `AppEsp32SetEventHandler(cb)`, `AppEsp32PollEvent(out, max, timeout_ms)` -
  asynchronous events such as `gpio.irq`, `wifi.pkt`, `ble.notify`
- GPIO: `AppEsp32GpioMode/Write/Read/Toggle/Pwm/PwmStop/Adc/Dac/Touch/Pulse/IrqWatch/IrqUnwatch`
- I2C: `AppEsp32I2cInit/Scan/Read/Write/RawRead/RawWrite`
- SPI: `AppEsp32SpiInit/Cs/Transfer/Write`
- ESP32 UART1/2: `AppEsp32UartInit/Write/Read/End`
- Peripherals: `AppEsp32Rgb/Tone/ToneStop/Servo/ServoStop`
- ESP32 WiFi: `AppEsp32WifiGetStatus/Scan/Connect/Disconnect/Mode`
- ESP32 monitor + sniffer (esp32-ctrl 1.1.1+): `AppEsp32MonStart/Stop/StatsGet`,
  `AppEsp32MonArm/Disarm/Decode`, `AppEsp32MonAps`, `AppEsp32MonClients`,
  `AppEsp32MonClear`, `AppEsp32MonDeauth`, and
  `AppEsp32MonBeaconStart/Stop/StatusGet`. Raw `wifi.mgmt`/`wifi.pkt` events
  arrive through the event handler or `AppEsp32PollEvent`; parse their fields
  with `AppEsp32JsonStr/Int`. Active TX (`deauth`, beacon simulation) needs
  `AppEsp32MonArm()` in the current session and authorized networks only.
- ESP32 TLS (esp32-ctrl 1.1.2+): `AppEsp32TlsGetStatus`,
  `AppEsp32TlsSetCa(path, &bytes)`, `AppEsp32TlsClear`,
  `AppEsp32TlsSetInsecure(on)` configure verification for HTTPS, OTA, TCP and
  MQTT TLS. Verification is on by default and needs a CA PEM on LittleFS;
  insecure mode is for testing/self-signed setups. Issue the actual
  `net http*`, `sys ota`, `net tcp ... tls` and `net mqtt ... tls` commands
  with `AppEsp32Command()`.
- ESP32 mDNS (esp32-ctrl 1.1.0+): `AppEsp32MdnsStart/Stop/Reset/SetInstance/GetStatus/ServiceAdd/ServiceTxt/Query/Resolve`
- Credits (esp32-ctrl 1.1.0+): `AppEsp32CreditsGet`; full `built_with` and
  `credits` text via `AppEsp32Command("credits", ...)`
- BLE, ESP-NOW, TWAI/CAN, net/TCP/UDP/HTTP/MQTT, LittleFS, NVS, monitor
  hop/filter/stream/CSI/inject, OTA: use `AppEsp32Command()` with the syntax
  from esp32-ctrl `docs.md`.
- See `examples/esp32ctl/` and `docs_src/making-apps.md` for wiring and an
  example. The API owns UART0/GP0/GP1 once initialized.

Theme palette:
- `AppTheme(idx)` / `AppThemeName()` / `AppThemeVersion()` / `AppThemeCount()`

UI helpers:
- `AppToast(text, duration_ms)` - themed notification overlay; blocks for the
  duration (0 = ~1.6 s, max 5 s), then redraw
- `AppFilePicker(start_dir, ext, mode, suggested_name, out_path, out_size)` -
  SD open/save dialog. `APP_FILE_OPEN` selects a file; `APP_FILE_SAVE` picks a
  folder and appends `suggested_name` without creating it. Returns 1 success,
  0 cancel, negative error.

## Rules for apps

- **Filesystem guard (not an MPU sandbox).** The SDK wraps the SD file APIs:
  apps can read normal SD files, but `/Conf`, `/Apps` (except their own
  `/apps/<id>/pubdata/`) and root `/wifi*` credential files are hidden, and all
  creates/writes/deletes are limited to `/apps/<id>/pubdata/`. Native PicoLibSDK
  programs can still bypass SDK wrappers; only install apps you trust.
- HTTPS through the installed proxy is transparent: `AppHttpGet("https://...")`
  works, but the proxy IP and token are never exposed to the app.
- **Consent prompts only** cover the API wrappers; an app can call trusted SDK
  functions directly. Only install apps you trust.
- **Do not reset peripherals, change clocks, or touch core 1.** The WiFi
  module owns the radio and its PIO/SPI setup. The ESP32 API owns UART0 on
  GP0/GP1; do not use those pins or UART0 directly while using it. The SDK runtime in this folder
  already skips `RuntimeInit`/`DeviceInit` for that reason.
- **Do not read the battery ADC (GP29).** It is the CYW43 SPI clock. Use
  `AppBatteryMv()` (last launcher reading).
- Do not call PicoLibSDK `RuntimeInit()`, `DeviceInit()`, `BatInit()`, or
  `RuntimeTerm()`.
- Use `AppFlashErase`/`AppFlashWrite` instead of raw `FlashErase`/`FlashProgram`:
  the wrappers park core 1, ask the user, and restrict writes to
  `0x10000100..0x100A0000` (game/WiFi area). Raw calls can corrupt the running
  WiFi module.
- A hard fault shows the app BSOD; **Y** shows a QR code that opens the plaintext crash report without an SD card. A hang needs a RESET press.

## How the flash strip is protected

- The strip is at `0x100A0000..0x100DE000`, the launcher starts at `0x100DF000`.
- Games/modules flashed through **LOAD** are capped below `0x100A0000`, so
  installed app code survives a game or WiFi module flash.
- Installing an app pauses core 1, erases only the sectors it needs, verifies
  the write, and resumes.
- boot2, recovery, the launcher and the WiFi module are never touched.

## Single-file packages (.pap)

The PicoPad's FAT layer only understands 8.3 names, so packages use the
3-character `.pap` extension (the container magic is `PAPP`). Pack an app
folder after building it:

```bash
python3 pack.py examples/hello
```

Copy `hello.pap` to `/apps` on the SD, then install it from
**APPS -> App Store -> From SD card**. The package is extracted to
`/apps/<NAME>/` and registered like a folder app.

Rules:
- The package filename base must be 8 chars or less (`WIFISCAN.PAP`).
- Files inside must be 8.3 (`APP.BIN`, `APP.INI`, `ICON.BMP`, ...).
- `config.ini` and `pubdata/` (and legacy `data/`) are never packed.

## Open with app

Add a comma-separated extension list to `app.ini`:

```
open=txt,md
```

Now selecting a matching file in the file manager shows an **Open with**
chooser. The full path is passed to the app:

```c
const char* path = AppArgPath();
```

## Theme colours

Apps can match the active launcher theme:

```c
u16 bg   = AppTheme(APP_TH_BG);
u16 text = AppTheme(APP_TH_TEXT);
const char* name = AppThemeName();
```

Available indices (v1): `APP_TH_BG`, `APP_TH_PANEL`, `APP_TH_TITLE`,
`APP_TH_TEXT`, `APP_TH_DIM`, `APP_TH_ACCENT`, `APP_TH_OK`, `APP_TH_WARN`,
`APP_TH_ERR`, `APP_TH_SEL`, `APP_TH_HL`.

Extended palette (theme API v2): `APP_TH_INPUT_BG`, `APP_TH_BORDER`,
`APP_TH_DISABLED`, `APP_TH_DIALOG_BG`, `APP_TH_TOAST_BG`, `APP_TH_SCROLLBAR`,
`APP_TH_SHADOW`, `APP_TH_SELECTED_TEXT`, `APP_TH_ICON`.

Use `AppThemeVersion()` and `AppThemeCount()` to degrade cleanly on older
launchers: v1 launchers report `1` / `11`, v2 report `2` / `20`. `AppTheme()`
returns safe defaults for tokens the launcher did not publish.

## Raw TCP

Requires WiFi module 1.2.18 or newer. Two stop-and-wait sockets, 1 KB RX and
1 KB TX each. Do not use HTTP and sockets at the same time.

```c
int s = AppNetOpen("example.com", 80);
while (AppNetState(s) == 1 || AppNetState(s) == 2) WaitMs(20);
if (AppNetState(s) == 3) {
    AppNetSend(s, "hello", 5);
    char buf[256];
    int n = AppNetRecv(s, buf, sizeof(buf));
}
AppNetClose(s);
```

`AppNetRecv` returns 0 when nothing is available and drops bytes beyond
`max`. `AppNetFeatures()` returns the module feature bits.

## Update index

Put `/apps/index.txt` on the SD:

```
# id|version|size|url|name
hello|1.1|9394|hello.pap|Hello
```

The APPS list appends ` (update)` when the index version is newer than the
installed `app.ini` version.

## Online store (companion)

The PicoPad has no TLS. The companion fetches HTTPS and streams packages over
USB:

1. Start the demo catalogue: `companion/store/serve.sh`
2. Start the companion with the local URL:
   `STORE_URL=http://127.0.0.1:8811/index.txt node companion/server.js`
3. On the PicoPad: **APPS -> App Store -> From internet -> A**.

The default `STORE_URL` is `https://assets.msuii.dev/picopadapps/index.txt`.
Use an HTTP mirror or set `STORE_URL` to a working HTTPS endpoint.
