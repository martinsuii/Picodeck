# PicoDeck agent rules

This file is for coding agents working in this repository. It mirrors
[`docs_src/contributing.md`](docs_src/contributing.md) with extra rules learned
from the project's flash, boot-chain and CI constraints.

## Ground rules

- Work on branch **`beta`** unless the user asks otherwise. `main` is protected
  and only accepts pull requests with all required CI checks passing.
- **Do not bump version numbers on every commit or update.** Bump launcher,
  module, companion or app versions only when preparing a release or when the
  user explicitly asks. `beta` normally carries the next release version
  (currently launcher **1.0.6**).
- Never delete or overwrite unrelated user changes. Check `git status` before
  editing and preserve existing behavior unless asked.
- Do not commit build outputs (`build/`, UF2/BIN/ELF/MAP, `*.pap`,
  `node_modules`, `companion/dist`, runtime data). Use `scripts/clean.sh`
  instead of `git clean -Xdf`.
- Commit messages are short imperative summaries (`wifi: fix scan completion`,
  `apps: add clear data`). Push/PR only when appropriate for the request.
- Keep responses focused; report build/test results and any hardware limits.

## Repository map

```
launcher/        launcher firmware, recovery image, UF2 tooling
wifi_module/     native WiFi module (core 1, Pico SDK)
apps_sdk/        app API, linker script, packer, examples
companion/       Node server + web UI, desktop Electron, Android
storefront/      pico.msuii.dev catalogue + moderation server
scripts/         clean.sh, check_flash_budget.sh, test.sh
tools/           picodeck_proxy.py local HTTPS proxy + proxy.ini example
tests/           host-side Python tests (UF2, pack, flash layout)
themes/          example themes and theme format
esp32/           legacy ESP32 firmware (not built by the launcher)
wifi_link/       standalone WiFi test app (not part of launcher build)
picolibsdk/      vendored, pruned PicoLibSDK for picopad10
docs_src/        markdown docs; docs/ is generated
.github/         CI workflow, issue templates, PR template
```

## Build and test commands

Launcher (release — always use this to check final size):

```bash
source setup_env.sh
cd launcher
EXTRA_CFLAGS="-DLAUNCHER_RELEASE" ./c.sh
```

Outputs: `PICODECK_install.uf2`, `PICODECK_update_<version>.uf2`,
`PICODECK_update.uf2`, `recovery/RECOVERY.uf2`. Development builds (without
`-DLAUNCHER_RELEASE`) enable the USB CDC debug shell and may overflow the
launcher region.

WiFi module:

```bash
cd wifi_module
PICO_SDK_PATH=/home/martin/pico-sdk ./build.sh
```

Output: `dist/PICODECK_wifimod_<version>.uf2`. The build script patches the
UF2 boot2 to point at PicoDeck recovery (1 MB layout) so BOOTSEL drag-and-drop
does not break the boot chain.

Apps:

```bash
cd apps_sdk
./build.sh examples/hello
python3 pack.py examples/hello
```

Companion:

```bash
cd companion
node server.js                 # http://localhost:8787
node desktop/build.js          # Linux Electron folder + tarball
node android/build.js          # Android APK
```

Android build:

```bash
cd companion
PATH=/home/martin/toolchain/jdk-21.0.13.1+2/bin:$PATH \
ANDROID_HOME=/home/martin/toolchain/android-sdk \
JAVA_HOME=/home/martin/toolchain/jdk-21.0.13.1+2 \
node android/build.js
```

Host checks and docs drift:

```bash
./scripts/test.sh
# If markdown is not installed system-wide, set PYTHONPATH or use the path
# from the environment; docs are generated into docs/ and must match docs_src/.
```

`scripts/test.sh` runs JS syntax checks, storefront/companion node tests,
Python tests, docs build/drift check and the flash budget check. Add tests for
format parsers/validators and host-side logic when changing them.

## Flash layout and safety invariants

1 MB layout:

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

Files older than the 8 KB recovery layout jump to `0x100FB000`; the 24-byte
stub there forwards to `__recovery_base + 4` (`0x100FC000` on 1 MB).

Never break these:

- **boot2 is the only path to recovery.** Never erase sector 0 in the trasher.
- **Game flashing writes boot2 first, verifies it, then writes the game.**
- **Launcher updates write recovery first, then the launcher.**
- **App installs only touch the app slot and record.** Never boot2, recovery,
  launcher, module or CF2.
- **Games/modules must not erase above `GAME_ERASE_HI` (the app slot).**
- **The launcher snapshot must stay outside the app slot and module area.**
- Flash/launcher/recovery addresses are shared across `launcher/config.h`,
  `launcher/*.ld`, `launcher/recovery/config.h`, `launcher/c.sh`,
  `launcher/merge_install_bin.py`, `app_shared.h`, `apps_sdk/app.ld` and
  `wifi_module/patch_boot2_uf2.py`. Changing one requires updating all.
- **Never flash an unpatched WiFi-module UF2 through BOOTSEL** (its standard
  Pico SDK boot2 points at the module and bypasses recovery). Use the UF2
  produced by `wifi_module/build.sh` (patched boot2) or flash from the launcher.
- A fresh install UF2 overwrites the first 4 KB sector with `0xFF`; launcher
  module detection must validate the module vector table before jumping to it.

### Flash/RAM budget

The launcher has a hard 116 KB region (112 KB main + 256 B stub + 3.75 KB late code) and tight RAM.

- **CI uses GCC 13.2.1; local GCC 16 produces roughly 1 KB smaller code.** Do
  not rely on local headroom alone. Keep at least ~1 KB of local launcher
  headroom when adding code, and always run the release launcher build.
- Every build runs `scripts/check_flash_budget.sh`; run it directly after
  manual builds if needed.
- Avoid `printf`/`malloc` in the launcher where static buffers work. Check
  `arm-none-eabi-size` and BSS as well as flash.
- Do not add large UI text or duplicate helpers if avoidable. Main-region
  headroom is tight under CI GCC 13; late code lives in `LAUNCHER_HI`.

## App API compatibility

`app_shared.h` is the launcher/app contract.

- `app_info_t` is **append-only**; new fields go at the end and old apps must
  keep working. Check `ext_magic` before using extended fields.
- `APP_API_VERSION` is checked by `Info()`. Bump only with a migration plan.
- Fixed addresses (`APP_INFO_ADDR`, `APP_SLOT_*`, `APP_NET_BUF_ADDR`,
  `LAUNCHER_SNAPSHOT_*`) require rebuilding every app and updating
  `apps_sdk/app.ld` — avoid changes.
- Keep `app_info_t` out of app RAM (app heap ends at `0x20037800`).
- Do not call `RuntimeInit`/`DeviceInit`/`BatInit`/`DispInit` or touch core 1 /
  radio pins from an app. Use `AppBatteryMv()`, `AppFlash*`, etc.
- Runtime rules: permission prompts are consent UI only; app SDK file wrappers
  block `/Conf`, `/Apps` (except own `pubdata`) and root `/wifi*`, and allow
  writes only under `/apps/<id>/pubdata/`. No app may see proxy IP/token.
- `wifi_module` holds proxy config only in module BSS; `AppHttpGet` sends the
  URL to the module, which rewrites with the token.
- `apps_sdk/app_esp32.c` owns UART0 on GP0/GP1 when an app uses the
  `AppEsp32*` esp32-ctrl API; keep its JSON helpers (`app_esp32_proto.c`)
  host-testable and do not add large static buffers without checking app RAM.

## Coding style and UI

- Match surrounding code: 4 spaces, C++ for launcher, C for app SDK/module.
- Use theme colours (`g_theme.*`, `AppTheme(...)`) instead of hard-coded UI
  colours where appropriate.
- Keys: don't assume B works; use A/X/UP/DOWN/Y.
- Any flash operation must pause core 1 first and resume after (unless the
  module is being replaced).
- Theme parsing is live in `launcher/src/theme.cpp`, `companion/lib/theme.js`,
  and `storefront/lib/validate.js`; keep validation/metadata behavior in sync.
- Theme files are capped at 4095 bytes (launcher), 24 elements each, 16 colour
  variables; examples carry `version=1` plus metadata.
- Network code is plain HTTP to the module; no TLS in firmware. Local HTTPS
  uses `tools/picodeck_proxy.py` + `/Conf/PROXY.CFG` (single line
  `host|port|token`, installed from root `PROXY.PXY` via WIFI > HTTPS setup).
  The site serves `/crash?d=<base64url>` as plaintext and echoes other params.

## Testing and releases

- Before finishing: run `scripts/test.sh`, build the release launcher, build
  the WiFi module when touched, build the Android APK when companion web/Java
  changes, and build an app using changed SDK APIs.
- Hardware testing is unavailable in this environment; state that clearly for
  flash/boot/display/radio changes. Use the checklist in
  `docs_src/contributing.md` before a real release.
- CI expects all six jobs: **Launcher firmware**, **WiFi module**,
  **Host tests and docs**, **App SDK example (hello)**, **(nettest)**,
  **(wifiscan)**. The launcher job uses GCC 13.2.1; verify the size effect.
- Releases: bump versions only at release time, build launcher/module/apps,
  Android APK, Linux/Windows Electron builds, generate `SHA256SUMS`, tag
  `vX.Y.Z`, and create the GitHub release with assets. Update `README.md` and
  docs/ as needed; regenerate `docs/` from `docs_src/`.
- Storefront: `pico.msuii.dev` serves `/assets/` statically via nginx; package
  chunks are 3 KB. Bump app `app.ini` version and index version together.
- Issue templates and PR template live in `.github/`; include crash QR details
  and never paste `/wifi.cnf` secrets.

## Known backlog

- Launcher predates full bounds checking (~300 `strcpy`/`strcat` calls);
  prefer `snprintf`/bounded copies in touched files, don't mass-rewrite
  without hardware testing.
- Keep `docs/` in sync with `docs_src/`; docs build is part of host checks.

## Credits

- MakerClassCZ/picopad-arcade-launcher — base launcher, UF2 tooling, MakeCode
  Arcade patching
- Panda381/PicoLibSDK
- Raspberry Pi Pico SDK
- Pajenicko PicoPad
- microsoft/uf2 and microsoft/pxt-arcade
