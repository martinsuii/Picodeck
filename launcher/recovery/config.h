// ****************************************************************************
//
//          PicoPad Recovery — minimal SDK configuration
//
// ****************************************************************************

#ifndef _RECOVERY_CONFIG_H
#define _RECOVERY_CONFIG_H

// Recovery runs from its own 8 KB partition in the tail of the launcher
// region. Keep it small: no USB stack, no sound, no SD/FAT, no random,
// no calendar, no config/malloc/alarm init (slim recovery runtime).
#define USE_USBPAD          0
#define USE_SCREENSHOT      0
#define USE_PWMSND          0
#define USE_RAND            0
#define USE_SD              0
#define USE_FAT             0
// No fatal-error screen — it pulls in the 8x16 font (4 KB of flash) that the
// recovery image never otherwise uses.
#define USE_FATALERROR      0
#define USE_RTC             0
#define USE_CALENDAR        0
#define USE_CALENDAR64      0
// Slim recovery runtime skips config/malloc/alarm/spinlock/draw-stdio init.
#define USE_CONFIG          0
#define USE_ALARM           0
#define USE_SPINLOCK        0
#define USE_DRAW_STDIO      0

// Recovery UI uses its own tiny packed 5x8 font (src/rec_font.h); the SDK
// font is not linked.
#define FONT                FontBold8x8
#define FONTH               8

// No USB device — BOOTSEL is entered through the ROM reset_usb_boot() API.
#define USE_USB             0
#define USE_USB_DEV         0
#define USE_USB_DEV_CDC     0
#define USE_USB_DEV_MSC     0
#define USE_USB_DEV_HID     0

// Flash layout mirrors the launcher with the recovery image in the tail.
#ifndef RECOVERY_2MB
  #define RECOVERY_2MB 0
#endif

#if RECOVERY_2MB
  #define RECOVERY_FLASH_BASE  0x101FC000u
  #define RECOVERY_FLASH_END   0x101FE000u
  #define LAUNCHER_FLASH_BASE  0x101DF000u
#else
  #define RECOVERY_FLASH_BASE  0x100FC000u
  #define RECOVERY_FLASH_END   0x100FE000u
  #define LAUNCHER_FLASH_BASE  0x100DF000u
#endif

// Watchdog scratch slot used by the launcher for game auto-launch.
#define LAUNCHER_BOOT_MAGIC  0x4C41554Eu   // "LAUN"

#include CONFIG_DEF_H

#endif // _RECOVERY_CONFIG_H
