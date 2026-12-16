// ****************************************************************************
//
//                  PicoDeck — hidden developer screens
//
//   Calculator codes:
//     789789  Credential manager visibility
//     471471  Hotspot settings (/Conf/hotspot.cnf)
//     108108  Log mode
//     888222  Settings editor
//     888999  Companion protocol console
//
// ****************************************************************************

#include "../include.h"
#include "devtools.h"
#include "cred_mode.h"
#include "hotspot_cfg.h"
#include "settings.h"
#include "native_wifi.h"
#include "keyboard.h"
#include "log.h"
#include "theme.h"
#include "companion.h"

static void DevHeader(const char* title, const char* footer)
{
    DrawClearCol(g_theme.menu_bg);
    DrawText2(title, (WIDTH - (int)StrLen(title) * FONTW * 2) / 2, 12,
              g_theme.menu_title);
    DrawRect(10, 38, WIDTH - 20, 1, g_theme.menu_dim);
    if (footer) DrawText(footer, 10, 226, g_theme.menu_dim);
}

static void DevAlert(const char* title, const char* msg)
{
    DevHeader(title, "X: back");
    DrawText(msg, 14, 110, g_theme.menu_text);
    DispUpdate();
    while (KeyGet() != KEY_X) WaitMs(30);
}

static Bool DevConfirm(const char* title, const char* msg)
{
    DevHeader(title, "A: yes   X: no");
    DrawText(msg, 14, 110, g_theme.menu_text);
    DispUpdate();
    while (1)
    {
        u8 k = KeyGet();
        if (k == KEY_A) return True;
        if (k == KEY_X) return False;
        WaitMs(30);
    }
}

static void DevToast(const char* msg)
{
    DrawClearCol(g_theme.menu_bg);
    DrawText2("PICODeck", (WIDTH - 7 * FONTW * 2) / 2, 30, g_theme.menu_title);
    DrawRect(10, 58, WIDTH - 20, 1, g_theme.menu_dim);
    DrawText(msg, 20, 110, g_theme.menu_text);
    DispUpdate();
    WaitMs(900);
}

static void DevClip(char* dst, const char* src, int clip)
{
    int n = 0;
    if (clip < 5) clip = 5;
    while (src[n] && n < clip) { dst[n] = src[n]; n++; }
    if (src[n])
    {
        dst[clip - 2] = '.';
        dst[clip - 1] = '.';
        n = clip;
    }
    dst[n] = 0;
}

static void DevField(int y, const char* label, const char* val, Bool sel)
{
    if (sel) DrawFrame(8, y - 3, WIDTH - 16, 25, COL_YELLOW);
    DrawText(label, 14, y, sel ? COL_YELLOW : g_theme.menu_dim);
    if (val && val[0])
    {
        char buf[40];
        DevClip(buf, val, 34);
        DrawText(buf, 14, y + 11, COL_WHITE);
    }
}

// ---------------------------------------------------------------------------
// Hotspot settings (471471)
// ---------------------------------------------------------------------------

static void HotspotMenuRun(void)
{
    if (!DiskAutoMount()) { DevAlert("HOTSPOT SETTINGS", "SD card not found."); return; }

    HotspotCfg cfg;
    HotspotCfgLoad(&cfg);
    int sel = 0;
    const char* note = NULL;
    Bool redraw = True;

    while (1)
    {
        if (redraw)
        {
            DevHeader("HOTSPOT SETTINGS", "UD:sel A:edit LR:ch Y:save X:back");
            char v[40];
            DevField(48, "SSID", cfg.ssid, sel == 0);
            DevField(90, "Password", cfg.pass[0] ? "********" : "(open)", sel == 1);
            DecNum(v, cfg.channel, 0);
            if (!NativeWifiHotspotChannelSupported()) strcat(v, " (update module)");
            DevField(132, "Channel (1-13)", v, sel == 2);
            if (note) DrawText(note, 14, 190, g_theme.menu_text);
            DispUpdate();
            redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        if (k == KEY_UP) { sel = (sel + 2) % 3; redraw = True; }
        else if (k == KEY_DOWN) { sel = (sel + 1) % 3; redraw = True; }
        else if ((k == KEY_LEFT || k == KEY_RIGHT) && sel == 2)
        {
            int ch = cfg.channel + ((k == KEY_RIGHT) ? 1 : -1);
            if (ch < 1) ch = 13;
            if (ch > 13) ch = 1;
            cfg.channel = (u8)ch;
            note = NULL;
            redraw = True;
        }
        else if (k == KEY_A && (sel == 0 || sel == 1))
        {
            char tmp[64];
            strcpy(tmp, sel == 0 ? cfg.ssid : cfg.pass);
            if (KeyboardInput(sel == 0 ? "Hotspot SSID" : "Hotspot password",
                              tmp, sel == 0 ? 33 : 64))
            {
                HotspotCfg cand = cfg;
                if (sel == 0) strcpy(cand.ssid, tmp);
                else strcpy(cand.pass, tmp);
                if (HotspotCfgValid(&cand)) { cfg = cand; note = NULL; }
                else note = sel == 0 ? "Invalid SSID." : "Password 8-63 chars.";
            }
            redraw = True;
        }
        else if (k == KEY_Y)
        {
            if (HotspotCfgSave(&cfg))
            {
                if (NativeWifiHotspotUp())
                {
                    NativeWifiHotspotStop();
                    WaitMs(100);
                    NativeWifiHotspotStart(cfg.ssid, cfg.pass, cfg.channel);
                }
                note = "Saved.";
            }
            else note = "Save failed.";
            redraw = True;
        }
        else if (k == KEY_X) return;
    }
}

// ---------------------------------------------------------------------------
// Settings editor (888222)
// ---------------------------------------------------------------------------

static void SettingsEditorRun(void)
{
    u8 bl = SettingsBacklight();
    Bool log_on = SettingsLogEnabled();
    Bool conf = SettingsAllowConfAccess();
    char store[STORE_BASE_MAX];
    strcpy(store, SettingsStoreBase());
    int sel = 0;
    const char* note = NULL;
    Bool redraw = True;

    while (1)
    {
        if (redraw)
        {
            DevHeader("SETTINGS EDITOR", "UD:sel LR:adj A:edit Y:save X:back");
            char v[40];
            DecNum(v, bl, 0); strcat(v, " / 255");
            DevField(48, "Backlight", v, sel == 0);
            DevField(78, "Log mode", log_on ? "ON" : "OFF", sel == 1);
            DevField(108, "Allow /Conf access", conf ? "ON" : "OFF", sel == 2);
            DevField(138, "Storefront URL", store, sel == 3);
            DevField(172, "Reset defaults", NULL, sel == 4);
            if (note) DrawText(note, 14, 206, g_theme.menu_text);
            DispUpdate();
            redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        if (k == KEY_UP) { sel = (sel + 4) % 5; redraw = True; }
        else if (k == KEY_DOWN) { sel = (sel + 1) % 5; redraw = True; }
        else if ((k == KEY_LEFT || k == KEY_RIGHT) && sel == 0)
        {
            int x = (int)bl + ((k == KEY_RIGHT) ? 8 : -8);
            if (x < 8) x = 8;
            if (x > 255) x = 255;
            bl = (u8)x;
            DispBacklight(bl);
            note = NULL;
            redraw = True;
        }
        else if (k == KEY_A)
        {
            if (sel == 1) { log_on = !log_on; note = NULL; redraw = True; }
            else if (sel == 2) { conf = !conf; note = NULL; redraw = True; }
            else if (sel == 3)
            {
                char tmp[STORE_BASE_MAX];
                strcpy(tmp, store);
                if (KeyboardInput("Storefront URL", tmp, sizeof(tmp)))
                {
                    if (SettingsStoreBaseValid(tmp))
                    {
                        strcpy(store, tmp);
                        int n = (int)StrLen(store);
                        while (n > 0 && store[n - 1] == '/') store[--n] = 0;
                        note = NULL;
                    }
                    else note = "Use http://host";
                }
                redraw = True;
            }
            else if (sel == 4 &&
                     DevConfirm("SETTINGS EDITOR", "Reset all settings?"))
            {
                SettingsResetDefaults();
                bl = SettingsBacklight();
                log_on = SettingsLogEnabled();
                conf = SettingsAllowConfAccess();
                strcpy(store, SettingsStoreBase());
                note = "Defaults restored.";
                redraw = True;
            }
        }
        else if (k == KEY_Y)
        {
            SettingsSaveAll(bl, log_on, conf);
            Bool ok = SettingsSetStoreBase(store);
            if (SettingsLogEnabled()) LogEvent("SETTINGS", "saved");
            note = ok ? "Saved." : "Store URL needs SD";
            redraw = True;
        }
        else if (k == KEY_X)
        {
            DispBacklight(SettingsBacklight());
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// Companion console (888999)
// ---------------------------------------------------------------------------

#if LAUNCHER_HAS_COMPANION
static char g_con_out[512];

static void CompanionConsoleRun(void)
{
    static const char* const presets[] = {
        "PING", "INFO", "STATUS", "HELP",
        "APPS", "THEMES", "FS LS /", "FS LS /Conf"
    };
    const int np = (int)(sizeof(presets) / sizeof(presets[0]));
    int sel = 0;
    g_con_out[0] = 0;
    Bool redraw = True;

    while (1)
    {
        if (redraw)
        {
            DevHeader("COMPANION CONSOLE", "A:run Y:type X:back");
            for (int i = 0; i < np; i++)
            {
                int y = 44 + i * 10;
                Bool cur = (i == sel);
                if (cur) DrawRect(8, y - 1, 136, 10, RGBTO16(40, 40, 0));
                DrawText(presets[i], 12, y, cur ? COL_YELLOW : COL_WHITE);
            }
            DrawRect(10, 130, WIDTH - 20, 1, g_theme.menu_dim);
            int x = 12, y = 140, col = 0;
            for (const char* q = g_con_out; *q && y < 220; q++)
            {
                char ch = *q;
                if (ch == '\r') continue;
                if (ch == '\n' || col >= 38)
                {
                    y += 8;
                    x = 12;
                    col = 0;
                    if (ch == '\n') continue;
                }
                DrawChar(ch, x, y, g_theme.menu_text);
                x += FONTW;
                col++;
            }
            DispUpdate();
            redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        if (k == KEY_UP) { sel = (sel + np - 1) % np; redraw = True; }
        else if (k == KEY_DOWN) { sel = (sel + 1) % np; redraw = True; }
        else if (k == KEY_A || k == KEY_Y)
        {
            char cmd[72];
            if (k == KEY_A) strcpy(cmd, presets[sel]);
            else
            {
                cmd[0] = 0;
                if (!KeyboardInput("Companion command", cmd, sizeof(cmd))) continue;
            }
            if (cmd[0])
            {
                LogEvent("CONSOLE", cmd);
                CompanionConsoleExec(cmd, g_con_out, sizeof(g_con_out));
                redraw = True;
            }
        }
        else if (k == KEY_X) return;
    }
}
#endif

Bool DevCodeRun(const char* code)
{
    if (!code || !code[0]) return False;
    if (StrComp(code, "35789789") == 0)
    {
        Bool on = False;
        if (CredModeToggle(&on)) DevToast(on ? "Credential manager ON" : "Credential manager OFF");
        else DevAlert("CREDENTIAL MANAGER", "SD card not found.");
        return True;
    }
    if (StrComp(code, "35471471") == 0) { HotspotMenuRun(); return True; }
    if (StrComp(code, "35108108") == 0)
    {
        if (SettingsLogEnabled())
        {
            LogFlush();
            SettingsSetLogEnabled(False);
            DevToast("Log mode OFF");
        }
        else
        {
            SettingsSetLogEnabled(True);
            LogEvent("LOG", "enabled");
            LogFlush();
            DevToast("Log mode ON");
        }
        return True;
    }
    if (StrComp(code, "35888222") == 0) { SettingsEditorRun(); return True; }
#if LAUNCHER_HAS_COMPANION
    if (StrComp(code, "35888999") == 0) { CompanionConsoleRun(); return True; }
#endif
    return False;
}
