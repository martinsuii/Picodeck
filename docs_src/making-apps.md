# Making PicoDeck apps

PicoDeck apps are ordinary PicoLibSDK programs that live on the SD card. They
get the same display, keys, sound and SD functions as the built-in tools, plus
a small API for WiFi, config, themes and system actions.

Apps run while the native WiFi module keeps running on core 1. Leaving an app
returns to the launcher without rebooting.

## Quick start

```bash
cd apps_sdk
cp -r examples/hello examples/myapp
# edit examples/myapp/main.c and examples/myapp/app.ini
./build.sh examples/myapp
python3 pack.py examples/myapp
```

Copy `examples/myapp` (or `myapp.pap`) to `/Apps` on the SD card. On the
PicoPad: **APPS → App Store → From SD card → myapp → Install**.

## App folder

```
/apps/myapp/
  app.ini
  app.bin
  config.ini      (created on install)
  pubdata/        (your files/saves; the only writable folder)
```

`app.ini`:

```ini
name=My App
bin=app.bin
version=1.0
author=you
open=txt,md
```

- `name` — shown in APPS.
- `bin` — the compiled binary (default `app.bin`).
- `version` — used by the update index.
- `open` — optional comma-separated extensions the app can open from the file
  manager.
- `author` — optional, free text.

Keep the folder name and file names **8.3-safe**. The PicoPad's FAT layer does
not support long names. The `.pap` packer enforces this.

## Code

```c
#include "include.h"   // PicoLibSDK + App API

void AppMain(void)
{
    int frames = 0;

    while (1)
    {
        DrawClear();
        DrawText2("My App", 10, 10, AppTheme(APP_TH_TITLE));
        DrawText(AppWifiIp(), 12, 48, AppTheme(APP_TH_TEXT));
        DrawText("A: action   X: exit", 12, 210, AppTheme(APP_TH_DIM));

        DrawRect(12 + (frames % 120), 90, 12, 12, AppTheme(APP_TH_ACCENT));
        frames++;
        DispUpdate();

        u8 k = KeyGet();
        if (k == KEY_X) return;             // returns to the launcher
        if (k == KEY_A) { /* ... */ }

        WaitMs(30);
    }
}
```

The SDK provides `main()` and the runtime; define `void AppMain(void)`. Return
from it (or call `AppExit()`) to go back to the launcher.

## What you can use

PicoLibSDK's normal API is available, including:

- `DrawText`, `DrawText2`, `DrawRect`, `DrawFrame`, `DrawCircle`, `DrawClear`,
  `DispUpdate`, `DispDirtyAll`, `SelFont8x8`
- `KeyGet`, `KeyPressed`, `KEY_*`
- `WaitMs`, `Time`
- `FileOpen/FileRead/FileWrite/FileCreate/FileDelete`, `FindOpen/FindNext`
- PWM sound (`PWMSndInit`), RTC/calendar, random, and the USB device stack

### Runtime rules (important)

The launcher already initialised the display, keys, SD and the WiFi module.
The app SDK handles this with a custom runtime. **Do not** call:

- `RuntimeInit()`
- `DeviceInit()`
- `BatInit()`
- `DispInit()` — re-running it resets SPI and can hard-fault
- `RuntimeTerm()`

If you need to refresh the display state, use `DispDirtyAll()` after drawing.
Do not touch core 1 or the radio pins (GP23/24/25/29); the module owns them.
Use `AppBatteryMv()` instead of reading the battery ADC. If you use the ESP32
API, let it own UART0 on GP0/GP1.

## App API

### Permissions

Some API calls ask the user before running. The prompt uses **A: allow
(remember)**, **B: allow once**, **X: deny**. Remembered grants live in the
app's `config.ini` as `permissions=`. The prompt draws over the current
screen, so redraw afterwards.

```c
if (AppPermission(APP_PERM_NETWORK, "fetch a page"))
    AppHttpGet("http://example.com/", body, sizeof(body));

if (AppHasPermission(APP_PERM_FLASH)) { /* already approved */ }
```

Flags: `APP_PERM_NETWORK`, `APP_PERM_FLASH`, `APP_PERM_USB`,
`APP_PERM_BOOTSEL`, `APP_PERM_RECOVERY`, `APP_PERM_ESP32`.

**This is consent UI, not a sandbox.** Apps are ordinary PicoLibSDK programs
and can call the SDK directly. Only install apps you trust.

### Entry and system

| Function | Purpose |
| --- | --- |
| `void AppMain(void)` | your app entry point |
| `AppExit()` | back to the launcher (no reboot) |
| `AppReboot()` | full restart |
| `AppRecovery()` | reboot into recovery (asks first) |
| `AppBootsel()` | reboot to the `RPI-RP2` USB drive (asks first) |
| `AppBsod(title, line1, line2, code)` | themed crash screen (Y shows a crash QR) |
| `AppBatteryMv()` | last battery reading from the launcher |
| `AppId()` | app folder id |
| `AppApiVersion()` | API version (1) |

### USB, host mode and flash

```c
AppUsbInit(&my_setup_desc);          // asks before taking over USB as a device
AppFlashErase(0x10020000, 4096);     // asks; 4 KB aligned
AppFlashWrite(0x10020000, buf, 256); // asks; 256 B aligned, data in RAM
```

Flash is restricted to `0x10000100..0x100A0000` (game/WiFi area). The wrapper
parks core 1 while erasing/programming so the WiFi module does not execute
from flash mid-operation. Do not call `FlashErase`/`FlashProgram` directly.

USB host mode (OTG adapter + storage stick):

```c
AppUsbHostInit();                    // asks; switches the port to host
while (!AppUsbMscPresent()) WaitMs(200);
char buf[512];
AppUsbMscRead(0, buf, 1);            // LBA 0
AppUsbHostExit();
```

- VBUS must be supplied by the OTG adapter/hub. A plain adapter does not
  generate 5 V.
- Bulk-Only Transport, LUN 0 only, FAT12/16/32 (no exFAT).
- Host and device modes are exclusive; the peripheral is reset when switching.
- `examples/usbfm` is the reference: FatFs on SD (`0:`) and USB (`1:`) with a
dual-pane browser, copy and delete.


### Config and data

```c
char value[48];
if (AppConfigRead("host", value, sizeof(value)) > 0) { /* ... */ }
AppConfigWrite("host", "example.com");   // 0 = ok
const char* data = AppDataPath();        // /apps/<id>/pubdata
```

`config.ini` is per app and survives reinstall. `Clear data` in the app
manager deletes it and the contents of `pubdata/` (and legacy `data/`).

Filesystem rules enforced by the SDK file wrappers: `/Conf`, `/Apps` (except
your own `/apps/<id>/pubdata/`) and root `/wifi*` credential files are blocked;
all writes/creates/deletes/renames are restricted to `/apps/<id>/pubdata/`.
Read-only access to normal SD files remains available (for open dialogs and
`AppArgPath`). The wraps cover the standard PicoLibSDK file API; native apps
can still bypass them, so only install trusted apps.

### Theme

```c
u16 bg    = AppTheme(APP_TH_BG);
u16 text  = AppTheme(APP_TH_TEXT);
u16 acc   = AppTheme(APP_TH_ACCENT);
const char* name = AppThemeName();
```

Indices (v1): `APP_TH_BG`, `APP_TH_PANEL`, `APP_TH_TITLE`, `APP_TH_TEXT`,
`APP_TH_DIM`, `APP_TH_ACCENT`, `APP_TH_OK`, `APP_TH_WARN`, `APP_TH_ERR`,
`APP_TH_SEL`, `APP_TH_HL`.

Extended tokens (theme API v2): `APP_TH_INPUT_BG`, `APP_TH_BORDER`,
`APP_TH_DISABLED`, `APP_TH_DIALOG_BG`, `APP_TH_TOAST_BG`, `APP_TH_SCROLLBAR`,
`APP_TH_SHADOW`, `APP_TH_SELECTED_TEXT`, `APP_TH_ICON`.

The launcher passes its active theme colours in the app handoff. Check
`AppThemeVersion()` / `AppThemeCount()` to degrade cleanly on older launchers
(v1 = 11 tokens, v2 = 20 tokens); `AppTheme()` returns safe defaults for any
token the launcher did not publish.

### Open with app

Declare the extensions in `app.ini`:

```ini
open=txt,md
```

When the user selects a matching file in the file manager, a chooser appears.
The full path is available as:

```c
const char* path = AppArgPath();   // "" when launched normally
```

### WiFi

```c
if (AppWifiLinkUp())
{
    DrawText(AppWifiIp(), 10, 10, COL_WHITE);
    DrawText(AppWifiSsid(), 10, 26, COL_WHITE);

    AppWifiNet nets[16];
    int n = AppWifiScan(nets, 16, 10000);
    for (int i = 0; i < n; i++)
        DrawText(nets[i].ssid, 10, 44 + i * 12, COL_WHITE);
}
```

- `AppWifiPresent()` — module installed
- `AppWifiReady()` — module running
- `AppWifiLinkUp()` — connected with an IP
- `AppWifiIp()`, `AppWifiRssi()`, `AppWifiSsid()`
- `AppWifiScan(out, max, timeout_ms)` — returns count, -1 not ready, -2 timeout
- `AppWifiConnect(ssid, pass)`, `AppWifiDisconnect()`

### Hotspot

```c
if (AppHotspotStart("MyPad", "secret123") == 0)
{
    // poll AppHotspotState() until 2 (up)
    DrawText(AppHotspotIp(), 10, 10, COL_WHITE);   // 192.168.4.1
    DrawText(AppHotspotSsid(), 10, 26, COL_WHITE);
}
AppHotspotStop();
```

- `AppHotspotStart(ssid, pass)` — AP-only SoftAP; requires the network permission
- `AppHotspotStop()`
- `AppHotspotState()` — 0 off, 1 starting, 2 up, 3 error
- `AppHotspotClients()`, `AppHotspotIp()`, `AppHotspotSsid()`

The station link is dropped while the hotspot runs. Stopping it lets the
launcher reconnect a saved network.

### Notifications and file picker

```c
AppToast("Saved", 1200);              // blocks, then redraw your screen

char path[128];
if (AppFilePicker("/", "BMP", APP_FILE_OPEN, NULL, path, sizeof(path)) > 0) {
    // load path
}
if (AppFilePicker("/", "BMP", APP_FILE_SAVE, "PIC.BMP", path, sizeof(path)) > 0) {
    // create/write path
}
```

- `AppToast(text, duration_ms)` draws a themed, wrapped toast near the bottom
  and blocks for the duration (0 = ~1.6 s, capped at 5 s). Redraw afterwards.
- `AppFilePicker(start_dir, ext, mode, suggested_name, out_path, out_size)`
  shows an SD file dialog with **D-pad** navigation and **A** select / **X**
  cancel. `ext` filters files by a 1-3 character extension (`NULL` for any).
  - `APP_FILE_OPEN` selects an existing file.
  - `APP_FILE_SAVE` chooses a folder and appends `suggested_name`; it does not
    create the file.
  - Returns `1` on success, `0` on cancel, negative on error.

### HTTP GET / HTTPS via proxy

```c
char body[1024];
int n = AppHttpGet("https://pico.msuii.dev/", body, sizeof(body));
if (n > 0)
{
    // n includes HTTP headers; find the blank line if you need the body
    char* p = strstr(body, "\r\n\r\n");
    if (p) { p += 4; /* use p */ }
}
```

- `http://` goes direct. `https://` works only when an HTTPS proxy is installed
  (**SETTINGS → WIFI → HTTPS setup**); it is fetched through the PC proxy.
- The proxy IP and token are never exposed to apps: `AppHttpGet("https://...")`
  goes to the module, which parses the request and adds them itself.
- The first use asks for `APP_PERM_NETWORK` approval.
- The response is capped at the module's 4 KB network buffer.
- Do not use HTTP and raw TCP at the same time; they share the buffer.
- The URL must fit in the module's 160-character command line.

### ESP32 control link (`esp32-ctrl`)

Apps can control a classic ESP32 running
[`martinsuii/esp32-ctrl`](https://github.com/martinsuii/esp32-ctrl) over
UART0 at 115200 8N1. Wire:

- PicoPad **GP0** (TX) → ESP32 **GPIO3 / RX0**
- PicoPad **GP1** (RX) ← ESP32 **GPIO1 / TX0**
- common **GND**

On ESP32 dev boards whose UART0 is shared with the USB-serial bridge, free
that bridge or use a bare module. The API owns UART0/GP0/GP1; do not use those
pins directly at the same time. The first call asks for `APP_PERM_ESP32`.

```c
if (AppEsp32Init() == APP_ESP32_OK && AppEsp32Ping(2000))
{
    char resp[512];
    if (AppEsp32Command("sys info", resp, sizeof(resp), 3000) > 0 &&
        AppEsp32Ok(resp))
    {
        char model[24];
        int heap = 0;
        AppEsp32JsonStr(resp, "model", model, sizeof(model));
        AppEsp32JsonInt(resp, "free_heap", &heap);
    }

    uint8_t addr[16];
    int n = AppEsp32I2cScan(addr, sizeof(addr));   // default SDA 21 / SCL 22

    AppEsp32WifiNet nets[8];
    int nets_n = AppEsp32WifiScan(nets, 8, 0);     // 0 = 15 s timeout
}
```

- **Any command:** `AppEsp32Command("cmd ...", response, max, timeout_ms)` sends
  a normal esp32-ctrl text command wrapped in a JSON request with an id, and
  returns the matching JSON reply line. `timeout_ms = 0` uses 1.5 s. A remote
  `ok:false` still returns the response length; check `AppEsp32Ok()` and
  `AppEsp32LastError()`. BLE, ESP-NOW, TWAI, TCP/UDP/MQTT, LittleFS, NVS,
  monitor hop/filter/stream/CSI/inject and OTA are all available this way (see
  esp32-ctrl `docs.md`).
- **JSON fields:** `AppEsp32JsonInt(json, key, &v)`,
  `AppEsp32JsonBool(json, key, &v)`,
  `AppEsp32JsonStr(json, key, buf, max)` inspect top-level response fields.
- **Events:** asynchronous lines (`gpio.irq`, `wifi.pkt`, `wifi.csi`,
  `wifi.mgmt`, `ble.notify`, `espnow.recv`, `net.mqtt.message`, ...) are passed to the
  callback from `AppEsp32SetEventHandler()` while a command waits. Outside
  commands, call `AppEsp32PollEvent(buf, max, timeout_ms)` (0 = do not wait
  for a first byte; an in-progress line still completes). `timeout_ms` values
  are uint32 milliseconds.
- **GPIO:** `AppEsp32GpioMode/Write/Read/Toggle/Pwm/PwmStop/Adc/Dac/Touch/Pulse/IrqWatch/IrqUnwatch`.
- **I2C:** `AppEsp32I2cInit(sda, scl, freq_hz)`, `AppEsp32I2cScan`,
  `AppEsp32I2cRead/Write`, `AppEsp32I2cRawRead/RawWrite` (1–256 bytes).
- **SPI:** `AppEsp32SpiInit(sck, miso, mosi, cs, freq_hz, mode, lsb)`,
  `AppEsp32SpiCs`, `AppEsp32SpiTransfer`, `AppEsp32SpiWrite` (1–512 bytes).
- **ESP32 UART1/2:** `AppEsp32UartInit(port, tx, rx, baud, rxbuf)`,
  `AppEsp32UartWrite/Read/End` (up to 512 bytes per call; binary safe).
- **Peripherals:** `AppEsp32Rgb`, `AppEsp32Tone/ToneStop`, `AppEsp32Servo/ServoStop`.
- **ESP32 WiFi** (separate from PicoDeck's native WiFi module):
  `AppEsp32WifiGetStatus(&st)`, `AppEsp32WifiScan(nets, max, timeout_ms)`,
  `AppEsp32WifiConnect(ssid, pass, timeout_ms)` (0 connected, 1 accepted but
  not connected, negative error), `AppEsp32WifiDisconnect()`,
  `AppEsp32WifiMode("sta"|"ap"|"apsta"|"off")`.
- **ESP32 WiFi monitor + sniffer** (esp32-ctrl 1.1.1+):
  `AppEsp32MonStart(channel)`, `AppEsp32MonStop()`, `AppEsp32MonStatsGet(&st)`.
  Monitor mode needs the ESP32 STA disconnected and no AP clients; it conflicts
  with WiFi/BLE radio use. Sniffer tables always update while monitoring:
  `AppEsp32MonAps(aps, max)` (up to 64 APs), `AppEsp32MonClients(bssid, cls, max)`
  (up to 128 clients, `bssid` NULL/empty for all), `AppEsp32MonClear()`.
  `AppEsp32MonDecode(1)` additionally emits decoded `wifi.mgmt` events (type,
  subtype, src, dst, bssid, ssid, channel, rssi, seq, optional reason); parse
  them with `AppEsp32JsonStr/Int`. Active TX needs `AppEsp32MonArm()` each
  monitor session (cleared by `AppEsp32MonStop()`/`Disarm()` and reboot):
  `AppEsp32MonDeauth(bssid, client, count, reason, interval_ms, channel, &res)`
  and `AppEsp32MonBeaconStart(ssid, bssid, interval_ms, count, &st)`,
  `AppEsp32MonBeaconStop(&sent)`, `AppEsp32MonBeaconStatusGet(&st)`. Use
  deauth/beacon/inject only on networks you own or are explicitly authorized
  to test.
- **ESP32 mDNS** (esp32-ctrl 1.1.0+; needs a WiFi IP):
  `AppEsp32MdnsStart(hostname)`, `AppEsp32MdnsStop()`,
  `AppEsp32MdnsReset(hostname)`, `AppEsp32MdnsSetInstance(name)`,
  `AppEsp32MdnsGetStatus(&st)`, `AppEsp32MdnsServiceAdd(service, proto, port)`,
  `AppEsp32MdnsServiceTxt(service, proto, key, value)`,
  `AppEsp32MdnsQuery(service, proto, results, max)` (returns count),
  `AppEsp32MdnsResolve(hostname, timeout_ms, ip, sizeof(ip))`. Services are not
  removed individually; use `Reset` to clear all advertised services/TXT.
- **ESP32 TLS** (esp32-ctrl 1.1.2+): HTTPS (`net http get/post`), `sys ota`,
  `net tcp connect ... tls` and `net mqtt connect ... tls` use
  `WiFiClientSecure`. `AppEsp32TlsGetStatus(&st)` reports `insecure`, `mode`
  (`ca`/`insecure`/`unconfigured`/`ca_error`/`error`), `ca_path`, `ca_loaded`
  and `ca_error`; `AppEsp32TlsSetCa(path, &bytes)` validates and saves a PEM CA
  already written to LittleFS (NULL/empty/`"-"` clears),
  `AppEsp32TlsClear()` clears the saved path, and
  `AppEsp32TlsSetInsecure(1)` disables verification (testing/self-signed
  only; `0` re-enables). Verification is on by default and requires a CA.
  Settings persist in NVS; DTLS is not supported.
- **Credits** (esp32-ctrl 1.1.0+): `AppEsp32CreditsGet(&credits)` fills
  `name`, `version`, `author` and `repo`; use `AppEsp32Command("credits", ...)`
  for the full `built_with`/`credits` text.
- Return values: typed helpers return `APP_ESP32_OK` (or a byte count) or a
  negative `APP_ESP32_ERR_*`: `DENIED`, `TIMEOUT`, `BUFFER` (response larger
  than the buffer), `TOOLONG`, `REMOTE` (firmware replied `ok:false`, see
  `AppEsp32LastError()`), `PARSE`.
- The typed helpers use an internal 4 KB response buffer and a 1.2 KB command
  buffer; use `AppEsp32Command()` directly when you need a larger response.
- Example: `apps_sdk/examples/esp32ctl/`.

### Raw TCP

```c
int s = AppNetOpen("example.com", 80);
while (AppNetState(s) == 1 || AppNetState(s) == 2) WaitMs(20);

if (AppNetState(s) == 3)
{
    AppNetSend(s, "GET / HTTP/1.0\r\nHost: example.com\r\n\r\n", 38);

    char buf[512];
    for (int i = 0; i < 100; i++)
    {
        int n = AppNetRecv(s, buf, sizeof(buf));
        if (n > 0) { /* use buf[0..n-1] */ }
        if (AppNetState(s) == 4) break;
        WaitMs(20);
    }
}
AppNetClose(s);
```

- 2 sockets, 1 KB RX + 1 KB TX each, stop-and-wait.
- `AppNetState`: 0 idle, 1 DNS, 2 connecting, 3 open, 4 closed, 5 error.
- `AppNetRecv` returns 0 when nothing is available and drops bytes above `max`.
- `AppNetSend` returns 0 on success, negative on error.
- `AppNetFeatures()` reports module support.

## Build

`apps_sdk/build.sh` compiles every `.c`/`.cpp` in the app folder, links it at
`0x100A0000` with `app.ld`, and writes `<folder>/app.bin`.

```bash
./build.sh examples/hello
```

The app image is limited to **248 KB**. App RAM ends at `0x20037800`; the
launcher handoff and the module's 4 KB network buffer sit above it.

### Package (`.pap`)

```bash
python3 pack.py examples/hello
```

- Container magic `PAPP`, uncompressed.
- Files must be 8.3 (`APP.BIN`, `APP.INI`, assets).
- The package file extension is `.pap` (3 characters) because the PicoPad's FAT
  cannot handle 4-character extensions.
- `config.ini` and `pubdata/`/`data/` are not packed.

## Crashes and debugging

- A hard fault or unhandled IRQ shows a full-screen BSOD with IRQ, PC, CFSR,
  HFSR and registers.
- Press **Y** to show a QR code with the crash report URL (works without an SD
  card); scanning it opens plaintext on `pico.msuii.dev/crash`.
- Press **A** to return to the launcher, **X** to restart.
- The BSOD uses direct display writes, so it works even if the app's runtime is
  broken.

For normal debugging, draw state on screen or write a file to the SD card.
There is no serial console in apps.

## Examples

- [`examples/hello`](../apps_sdk/examples/hello) — drawing, WiFi status, scan.
- [`examples/wifiscan`](../apps_sdk/examples/wifiscan) — status, scan, connect.
- [`examples/nettest`](../apps_sdk/examples/nettest) — raw TCP, HTTP-style GET.
- [`examples/usbfm`](../apps_sdk/examples/usbfm) — USB host mass storage + FatFs,
dual-pane SD ↔ USB file manager.

## Distribution

For a local app, copy the folder to `/Apps`. For a single file, copy the
`.pap`. To publish in the online store, host the `.pap` and add it to the
catalogue index; see [Contributing → App store](contributing.md#app-store).

## Limits

- 248 KB code, 8.3 file names, 640 KB shared game/WiFi area.
- No TLS, no raw sockets beyond 2, 4 KB shared network buffer.
- No MPU/sandbox. A bad app can write flash; recovery and BOOTSEL are the
  safety net. Permission prompts only cover the documented API wrappers.
- The launcher snapshot for no-reboot exit writes ~227 KB to flash per launch.
