# Contributing to PicoDeck

Thanks for helping. PicoDeck is a PicoPad launcher plus a module, an app SDK
and a companion. This page covers the builds, the flash layout rules, the app
API compatibility rules and the test checklist.

PicoDeck is derived from the PicoPad Arcade Launcher by MakerClassCZ
(<https://github.com/MakerClassCZ/picopad-arcade-launcher>). The base launcher,
UF2 tooling and MakeCode Arcade patching come from there.

## Repository map

```
launcher/        launcher firmware, recovery image, UF2 tooling
wifi_module/     native WiFi module (core 1, Pico SDK)
apps_sdk/        app API, linker script, packer, examples
companion/       Node server + web UI, desktop Electron, Android
storefront/      pico.msuii.dev catalogue + moderation server
scripts/         clean.sh, check_flash_budget.sh, test.sh
tools/           picodeck_proxy.py local HTTPS proxy
tests/           host-side Python tests (UF2, pack, flash layout)
themes/          example themes and theme format
esp32/           legacy ESP32 firmware (not built by the launcher)
wifi_link/       standalone WiFi test app (not part of the launcher build)
picolibsdk/      vendored, pruned PicoLibSDK for picopad10
docs/            user and developer docs
.github/         CI workflow, issue templates and PR template
```

## Prerequisites

- ARM GNU Toolchain **12.x or newer** (`arm-none-eabi-gcc`)
- GNU Make, Python 3.8+ (`python3`; set `PYTHON` to override)
- Node.js 18+ for the companion; Node.js 22.13+ (24 LTS recommended) for the
  storefront, which uses the built-in `node:sqlite`
- Android SDK (build-tools 34, platform android-34) for the APK
- Electron and/or electron-builder for the desktop builds

You need a **Pico W** PicoPad for native WiFi. The launcher still boots on a
non-W PicoPad with WiFi disabled.

## Build

### Launcher and recovery

```bash
source setup_env.sh
cd launcher
EXTRA_CFLAGS="-DLAUNCHER_RELEASE" ./c.sh
```

Outputs:

- `PICODECK_install.uf2` — boot2 + launcher + recovery
- `PICODECK_update_<version>.uf2` — launcher + recovery (and
  `PICODECK_update.uf2`); `<version>` comes from `launcher/src/main.h`
- `recovery/RECOVERY.uf2`

Development builds (omit `-DLAUNCHER_RELEASE`) add the USB CDC debug shell.
USB MSC (Mount SD) is part of the release build. A development build with the
debug shell may overflow the launcher region; use a release build for the
final image.

### WiFi module

```bash
cd wifi_module
./build.sh
```

Uses the Pico SDK (`PICO_SDK_PATH`, default `/usr/share/pico-sdk`) and board
`pico_w`. Output: `dist/PICODECK_wifimod_1.6.0.uf2`.

### Apps

```bash
cd apps_sdk
./build.sh examples/hello
python3 pack.py examples/hello
# Docs app + docs pack for the storefront:
./build.sh examples/docs
python3 pack.py examples/docs
python3 ../docs_src/pack_docs.py --out ../build/docs-assets
```

### Companion

```bash
cd companion
node server.js                 # http://localhost:8787
node desktop/build.js          # Linux Electron folder + tarball
node android/build.js          # Android APK
```

Release desktop builds use electron-builder (config in
`companion/package.json`):

```bash
cd companion
npx electron-builder --linux AppImage --win portable --x64
```

The Windows build skips native module rebuilds; the `serialport` optional
dependency is not bundled there.

## Flash layout (1 MB default)

```
0x10000000  boot2
0x10000100  game / WiFi module area      up to 0x100A0000 (640 KB)
0x10050000  launcher RAM snapshot        0x37800 (while an app runs)
0x100A0000  custom app slot              248 KB
0x100DE000  app install record           4 KB
0x100DF000  launcher main                112 KB
0x100FB000  old-recovery stub            256 B
0x100FB100  launcher late code           3.75 KB
0x100FC000  recovery                     8 KB
0x100FE000  settings                     4 KB
0x100FF000  CF2                          4 KB
```

The 2 MB layout (`-DLAUNCHER_2MB=1`) moves the launcher main/stub/late to
`0x101DF000` / `0x101FB000` / `0x101FB100` and recovery to `0x101FC000`; the
app SDK currently targets the 1 MB layout.

The stub at `0x100FB000` exists for compatibility with older boot2 images and
older WiFi-module UF2s that still jump to the old recovery address. It forwards
to the new recovery reset handler at `0x100FC000` (or `0x101FC000` on 2 MB).

### Invariants — do not break these

- **boot2 is the only path to recovery.** Never erase sector 0 in the trasher.
- **Game flashing writes boot2 first, verifies it, then writes the game.**
- **Launcher updates write recovery first, then the launcher.** The update
  image carries the stub and late code too, so both old and new boot2 chains
  keep working.
- **App installs only touch the app slot and record.** Never boot2, recovery,
  launcher, module or CF2.
- **Games/modules must not erase above `GAME_ERASE_HI` (the app slot).**
- **The launcher snapshot must be outside the app slot and the module area.**
- The launcher and recovery addresses are shared across `launcher/config.h`,
  `launcher/*.ld`, `launcher/recovery/config.h`, `launcher/c.sh`,
  `launcher/merge_install_bin.py`, `app_shared.h` and `apps_sdk/app.ld`.
  Changing one without the others bricks the chain.

## App API compatibility

`app_shared.h` is the contract between the launcher and apps.

- `app_info_t` is **append-only**. New fields go at the end, and old apps must
  still work.
- `APP_API_VERSION` is checked by `Info()`. Bump it only with a migration plan.
- Extended fields are gated by `APP_INFO_EXT_MAGIC`; old launchers don't write
  them and new apps fall back to defaults.
- `APP_INFO_ADDR`, `APP_SLOT_BASE`, `APP_SLOT_SIZE`, `APP_RECORD_ADDR`,
  `APP_NET_BUF_ADDR` and `LAUNCHER_SNAPSHOT_*` are fixed addresses. Changing
  them requires rebuilding every app and updating `apps_sdk/app.ld`.
- Keep `app_info_t` out of app RAM: the app heap ends at `0x20037800`.

## Coding style

- Match the surrounding file: 4 spaces, C++ for the launcher, C for the app SDK
  and the module.
- Avoid `printf`/`malloc` in the launcher where a static buffer works. RAM is
  tight; check `arm-none-eabi-size`.
- Use the theme colours (`g_theme.*`, `AppTheme(...)`) rather than hard-coded
  colours in UI.
- Keys: no assumptions about B; it may be broken. Use A/X/UP/DOWN/Y.
- Any flash operation must pause core 1 first and resume after (unless the
  module is being replaced).
- Never call `RuntimeInit`/`DeviceInit`/`BatInit`/`DispInit` from an app.
- Keep new launcher code within the flash budget. The release image currently
  uses about 116.5 KB of the 118,784 B (116 KB) launcher budget, with separate
  linker limits of 112 KB for main and 3.75 KB for late code. Local GCC builds
  leave about 2.2 KB total headroom; CI GCC 13 builds roughly 1 KB larger, so
  keep at least ~1 KB of local headroom. Every build runs
  `scripts/check_flash_budget.sh`, which fails if the launcher, recovery, app
  slot or WiFi area overflows. Run it directly after a manual build:

  ```bash
  scripts/check_flash_budget.sh launcher launcher/PICODECK.siz
  scripts/check_flash_budget.sh recovery launcher/recovery/RECOVERY.siz
  scripts/check_flash_budget.sh app apps_sdk/app.siz
  scripts/check_flash_budget.sh wifi wifi_module/build/wifi_module.elf
  ```

## Test checklist

CI (`.github/workflows/ci.yml`) builds the launcher release image, all
`apps_sdk` examples and the WiFi module, then runs the host tests. It cannot
test hardware, flash writes or USB/WiFi behaviour; use the checklist below on
a real PicoPad before a release.

Run the host checks locally with:

```bash
scripts/test.sh        # JS syntax, node:test, unittest, docs drift, shellcheck
scripts/clean.sh       # remove generated build output
```

The host suites live in `tests/python/`, `storefront/test/` and
`companion/test/`. They cover the `.pap` packer, UF2 conversion/merging, the
flash-layout constants, the storefront package validator and the companion
UF2/theme parsers. Add a test there when you change those formats.

> **Known constraint:** a development build with the USB CDC debug shell may
> overflow the launcher region. CI builds the release image, which includes
> Mount SD. To work on the launcher itself, use a release build.

Before a release, on real hardware:

- [ ] Install UF2 on a blank device via BOOTSEL.
- [ ] Update launcher from SD and online; recovery still boots.
- [ ] Boot with no SD → warning; insert card → normal.
- [ ] First boot with `FRESH.TXT` → tutorial; marker deleted.
- [ ] Game flash from SD; PLAY works; watchdog reset relaunches.
- [ ] WiFi module install prompt; scan; connect; status stages; link up.
- [ ] Flash a game over the module; PLAY works; reinstall module; WiFi returns.
- [ ] App install from SD folder and `.pap`; launch; exit without reboot.
- [ ] App manager: reinstall, edit config, clear data, remove.
- [ ] App store online (HTTP) install/update.
- [ ] Crash QR: force a BSOD, Y shows a QR that opens a plaintext report on `/crash`.
- [ ] Companion connects without the Companion Link screen; Prepare SD on a
  spare card.
- [ ] Recovery: UP+X at power-on; BOOTSEL.
- [ ] Power loss during update and during a game flash (expected: recovery).

## App store

The catalogue is served at <https://pico.msuii.dev>. The package tree lives at
`http://pico.msuii.dev/assets/apps/` and `.../assets/themes/`.

- The site and moderation server source lives in `storefront/`; it is
  deployed separately from the firmware. The service writes `index.txt` and
  the chunk files, and nginx serves that tree directly.
- `index.txt` format: `id|version|size|url|name`.
- The PicoPad fetches over **plain HTTP**; package files are split into 3 KB
  chunks (`hello.pap.000`, `.001`, ...) because the module's HTTP buffer is
  4 KB. Theme packages use the same chunking.
- `assets.msuii.dev/picopadapps/` is kept as an alias for firmware 1.0.0,
  which hardcodes that host. It must stay an alias, not a redirect: the
  firmware only parses `200 OK`.
- Bump the app's `app.ini` `version=` and the index version together.
- Apps are native ARM code, so review the package contents before approving.
  Themes cannot execute anything.

## Known memory-safety backlog

The launcher does not have an MPU and predates a full bounds-checking pass.
There are still many `strcpy`/`strcat` calls (about 300) in `launcher/src/`,
mostly into fixed-size UI buffers. The two URL-building sites in
`esp32_bridge.cpp` that concatenate an IP address are bounded with `snprintf`,
but the rest is a known backlog. When touching a file, prefer
`snprintf(buf, sizeof(buf), ...)` and keep new code bounded. Do not attempt a
mechanical rewrite without hardware testing.

## Git and releases

- AI/coding agents must follow [`AGENTS.md`](../AGENTS.md).
- **Do not bump version numbers on every commit or update.** Launcher
  (`launcher/src/main.h`), module (`wifi_module/wifi_shared.h` + `build.sh`),
  companion (`companion/package.json` + manifest/build versionCode) and app
  versions are bumped when preparing a release (or when the user explicitly
  asks). Beta normally carries the next release version.
- `main` only accepts pull requests whose required CI checks all pass. Work
  on `beta` and open/merge a PR when the user asks.
- Don't commit build outputs. The repo `.gitignore` covers `build/`, UF2/BIN/
  ELF/MAP, `*.pap`, `node_modules`, `companion/dist`. Use `scripts/clean.sh`
  (or `scripts/clean.sh --all`) instead of `git clean -Xdf`, which would also
  remove local runtime data that is intentionally ignored.
- Commit messages: short imperative summary (`wifi: fix scan completion`,
  `apps: add clear data`).
- Releases: build launcher/module/apps, run `android/build.js`, build the
  AppImage and Windows EXE with electron-builder, generate `SHA256SUMS`, then
  `gh release create vX.Y.Z --notes-file ...` with the assets.
- Issue and PR templates live in `.github/`.

## Reporting issues

Use the GitHub issue templates:

- **Bug report** — launcher/game/WiFi/companion problems.
- **App or store issue** — a custom app or the app catalogue.
- **Feature request** — ideas.

Include the PicoDeck version, module version, hardware (Pico W?), SD size and
the crash QR report when there is one. Please don't paste secrets from `/wifi.cnf`.

## Credits

- [MakerClassCZ/picopad-arcade-launcher](https://github.com/MakerClassCZ/picopad-arcade-launcher) — base launcher, UF2 tooling, MakeCode Arcade patching
- [Panda381/PicoLibSDK](https://github.com/Panda381/PicoLibSDK)
- [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk)
- [Pajenicko PicoPad](https://github.com/pajenicko/picopad)
- [microsoft/uf2](https://github.com/microsoft/uf2)
- [microsoft/pxt-arcade](https://github.com/microsoft/pxt-arcade)
