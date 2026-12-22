// ****************************************************************************
//
//                  PicoDeck — persistent settings
//
//   Stored in the reserved state sector at the top of the launcher region:
//   0x100FE000 (1 MB layout) or 0x101FE000 (2 MB layout).
//
// ****************************************************************************

#ifndef _SETTINGS_H
#define _SETTINGS_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SETTINGS_FLASH_ADDR   LAUNCHER_STATE_ADDR
#define SETTINGS_SECTOR_SIZE  4096u
#define SETTINGS_MAGIC        0x53455431u   // "SET1"
#define SETTINGS_VERSION      2u

#define SETTINGS_FLAG_LOG          0x01u
#define SETTINGS_FLAG_ALLOW_CONF   0x02u
#define SETTINGS_FLAG_NO_BOOT     0x04u
#define SETTINGS_FLAG_NO_SAVER    0x08u
#define SETTINGS_FLAG_NO_WIFI     0x10u
#define SETTINGS_FLAG_NO_SNAPSHOT 0x20u

#define STORE_BASE_MAX     64
#define STORE_BASE_DEFAULT "http://pico.msuii.dev"

typedef struct {
    u32 magic;
    u8  backlight;              // 0..255
    u8  version;                // SETTINGS_VERSION; 0 = legacy
    u8  flags;                  // SETTINGS_FLAG_*
    u8  _pad;
} Settings;

// Load settings from flash (or defaults), apply nothing by itself.
void SettingsLoad(void);
// Save settings to flash.
void SettingsSave(void);

u8   SettingsBacklight(void);
void SettingsSetBacklight(u8 v);

Bool SettingsLogEnabled(void);
void SettingsSetLogEnabled(Bool on);

Bool SettingsAllowConfAccess(void);
void SettingsSetAllowConfAccess(Bool on);

Bool SettingsFlag(u8 mask);
u8   SettingsFlags(void);

const char* SettingsStoreBase(void);
Bool SettingsStoreBaseValid(const char* s);
Bool SettingsSetStoreBase(const char* s);

// Update internal settings fields and save once.
void SettingsSaveFlags(u8 backlight, u8 flags);
void SettingsResetDefaults(void);

// Settings → Backlight screen.
void BacklightRun(void);

#ifdef __cplusplus
}
#endif

#endif // _SETTINGS_H
