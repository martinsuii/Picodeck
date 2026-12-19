# USB File Manager

Dual-pane file manager for the SD card and a USB mass-storage stick:

- left pane: SD card (`0:`)
- right pane: USB stick (`1:`)

## Controls

| Key | Action |
| --- | --- |
| UP / DOWN | move selection |
| LEFT / RIGHT | switch pane |
| B | switch pane |
| A | open directory |
| B | copy selected file to the other pane |
| Y | delete selected file/directory (asks) |
| X | parent directory; at the root, exit |

Only files are copied. Directories, recursive copy, rename and mkdir are not
implemented yet. The destination must not already exist.

## Build

```bash
source setup_env.sh
cd apps_sdk
./build.sh examples/usbfm
python3 pack.py examples/usbfm
```

Copy `usbfm.pap` (or the folder) to `/apps` on the SD card.

## Hardware

- Use an OTG adapter/hub that supplies **5 V on VBUS**. A plain micro-USB OTG
  adapter only rewires ID and does not power the stick.
- USB host and USB device modes are exclusive. The app resets the USB
  peripheral when it starts; `AppExit()` tears host mode down.
- The stick must be FAT12/FAT16/FAT32. exFAT and NTFS are not supported.
- Bulk-Only Transport, LUN 0 only.

## Implementation

- `AppUsbHostInit()` / `AppUsbMsc*()` in the app API.
- PicoLibSDK USB host stack + `MSC` class driver (`sdk_usb_host_msc.c`).
- FatFs R0.15 by ChaN (see the headers in `ff.c`/`ff.h`), with:
  - `FF_VOLUMES 2`, `FF_USE_LFN 1`, `FF_CODE_PAGE 437`, `FF_FS_TINY 1`
  - drive 0 = SD via `SDReadSect`/`SDWriteSect`
  - drive 1 = USB via `AppUsbMscRead`/`AppUsbMscWrite`
