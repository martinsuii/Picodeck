// ****************************************************************************
//
//                  PicoDeck — hidden developer screens
//
//   Calculator codes:
//     789789  Credential manager visibility
//     471471  Hotspot settings (/Conf/hotspot.cnf)
//     108108  Log mode
//     888222  Developer menu (settings + raw flags)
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

// ---------------------------------------------------------------------------
// Hotspot settings (471471)
// ---------------------------------------------------------------------------

static void HotspotMenuRun(void)
{
    if (!DiskAutoMount()) { DevToast("SD not found."); return; }

    HotspotCfg cfg;
    HotspotCfgLoad(&cfg);
    int sel = 0;
    const char* note = NULL;
    Bool redraw = True;

    while (1)
    {
        if (redraw)
        {
            DevHeader("HOTSPOT SETTINGS", "UD LR A:edit Y:save X:back");
            char v[40];
            for (int i = 0; i < 3; i++)
            {
                int y = 52 + i * 24;
                if (i == 0) DevClip(v, cfg.ssid, 32);
                else if (i == 1) strcpy(v, cfg.pass[0] ? "********" : "(open)");
                else
                {
                    DecNum(v, cfg.channel, 0);
                    if (!NativeWifiHotspotChannelSupported()) strcat(v, " (update module)");
                }
                Bool cur = (i == sel);
                if (cur) DrawRect(8, y - 3, WIDTH - 16, 20, g_theme.menu_hl);
                DrawText(i == 0 ? "SSID" : i == 1 ? "Password" : "Channel 1-13",
                         14, y, cur ? g_theme.menu_sel : g_theme.menu_dim);
                DrawText(v, 14, y + 9, cur ? g_theme.menu_sel : g_theme.menu_text);
            }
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
                else note = sel == 0 ? "Invalid SSID." : "Password 8-63.";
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
// Developer menu (888222)
// ---------------------------------------------------------------------------

enum {
    DV_LOG = 0, DV_CONF, DV_BOOT, DV_SAVER, DV_WIFI, DV_SNAP,
    DV_URL, DV_RAW, DV_COUNT
};

static const char DvLabels[] =
    "Log mode\0Allow /Conf\0Skip boot\0No saver\0"
    "No WiFi auto\0No app snap\0Store URL\0Raw flags";
static const u8 DvOff[] = { 0, 9, 21, 31, 40, 53, 65, 75 };
static const u8 DvMasks[] = {
    SETTINGS_FLAG_LOG, SETTINGS_FLAG_ALLOW_CONF, SETTINGS_FLAG_NO_BOOT,
    SETTINGS_FLAG_NO_SAVER, SETTINGS_FLAG_NO_WIFI, SETTINGS_FLAG_NO_SNAPSHOT,
};

static void Hex2(char* out, u8 v)
{
    static const char h[] = "0123456789ABCDEF";
    out[0] = '0'; out[1] = 'x';
    out[2] = h[v >> 4]; out[3] = h[v & 15]; out[4] = 0;
}

static void SettingsEditorRun(void)
{
    int sel = 0;
    Bool redraw = True;

    while (1)
    {
        if (redraw)
        {
            u8 flags = SettingsFlags();
            DevHeader("DEVELOPER MENU", "UD LR A:edit X:back");
            for (int i = 0; i < DV_COUNT; i++)
            {
                int y = 44 + i * 15;
                char v[36];
                if (i >= DV_LOG && i <= DV_SNAP)
                    strcpy(v, (flags & DvMasks[i - DV_LOG]) ? "ON" : "OFF");
                else if (i == DV_URL) DevClip(v, SettingsStoreBase(), 22);
                else Hex2(v, flags);
                Bool cur = (i == sel);
                if (cur) DrawRect(8, y - 2, WIDTH - 16, FONTH + 2, g_theme.menu_hl);
                u16 lc = cur ? g_theme.menu_sel : g_theme.menu_text;
                u16 vc = cur ? g_theme.menu_sel : g_theme.menu_dim;
                DrawText(DvLabels + DvOff[i], 12, y, lc);
                if (v[0]) DrawText(v, WIDTH - 12 - (int)StrLen(v) * FONTW, y, vc);
            }
            DispUpdate();
            redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        if (k == KEY_UP) { sel = (sel + DV_COUNT - 1) % DV_COUNT; redraw = True; }
        else if (k == KEY_DOWN) { sel = (sel + 1) % DV_COUNT; redraw = True; }
        else if (k == KEY_X) return;
        else if ((k == KEY_LEFT || k == KEY_RIGHT) && sel == DV_RAW)
        {
            u8 f = SettingsFlags();
            f = (u8)(f + ((k == KEY_RIGHT) ? 1 : -1));
            SettingsSaveFlags(SettingsBacklight(), f);
            redraw = True;
        }
        else if (k == KEY_A)
        {
            if (sel >= DV_LOG && sel <= DV_SNAP)
            {
                u8 f = SettingsFlags();
                SettingsSaveFlags(SettingsBacklight(), f ^ DvMasks[sel - DV_LOG]);
                redraw = True;
            }
            else if (sel == DV_URL)
            {
                char tmp[STORE_BASE_MAX];
                strcpy(tmp, SettingsStoreBase());
                if (KeyboardInput("Storefront URL", tmp, sizeof(tmp)))
                {
                    if (SettingsStoreBaseValid(tmp)) SettingsSetStoreBase(tmp);
                    else DevToast("Bad URL");
                }
                redraw = True;
            }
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
    if (StrComp(code, "(35)789789") == 0)
    {
        Bool on = False;
        if (CredModeToggle(&on)) DevToast(on ? "Credential mgr ON" : "Credential mgr OFF");
        else DevToast("SD not found.");
        return True;
    }
    if (StrComp(code, "(35)471471") == 0) { HotspotMenuRun(); return True; }
    if (StrComp(code, "(35)108108") == 0)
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
    if (StrComp(code, "(35)888222") == 0) { SettingsEditorRun(); return True; }
#if LAUNCHER_HAS_COMPANION
    if (StrComp(code, "(35)888999") == 0) { CompanionConsoleRun(); return True; }
#endif
    return False;
}
