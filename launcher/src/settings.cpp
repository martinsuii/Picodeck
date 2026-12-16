// ****************************************************************************
//
//                  PicoDeck — persistent settings
//
// ****************************************************************************

#include "../include.h"
#include "native_wifi.h"
#include "settings.h"

static Settings g_settings;
static char g_store_base[STORE_BASE_MAX];
static Bool g_store_loaded;

static void SettingsDefaults(void)
{
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.magic = SETTINGS_MAGIC;
    g_settings.version = SETTINGS_VERSION;
    g_settings.backlight = 255;
    g_settings.flags = 0;
}

Bool SettingsStoreBaseValid(const char* s)
{
    if (!s || !s[0]) return False;
    int n = (int)StrLen(s);
    if (n < 8 || n >= STORE_BASE_MAX) return False;
    if (s[0] != 'h' || s[1] != 't' || s[2] != 't' || s[3] != 'p' ||
        s[4] != ':' || s[5] != '/' || s[6] != '/') return False;
    if (!s[7]) return False;
    for (int i = 7; i < n; i++)
    {
        u8 c = (u8)s[i];
        if (c <= 32 || c >= 127) return False;
        if (c == '"' || c == '<' || c == '>' || c == '\\') return False;
    }
    return True;
}

static void StoreBaseClean(char* out, int max, const char* in)
{
    int n = 0;
    if (!in) in = "";
    while (in[n] && n < max - 1) { out[n] = in[n]; n++; }
    while (n > 0 && out[n - 1] == '/') n--;
    out[n] = 0;
}

void SettingsLoad(void)
{
    SettingsDefaults();
    const Settings* s = (const Settings*)SETTINGS_FLASH_ADDR;
    if (s->magic != SETTINGS_MAGIC) return;

    if (s->backlight >= 8 && s->backlight <= 255)
        g_settings.backlight = s->backlight;

    if (s->version == SETTINGS_VERSION)
        g_settings.flags = s->flags & (SETTINGS_FLAG_LOG | SETTINGS_FLAG_ALLOW_CONF);
}

u8 SettingsBacklight(void) { return g_settings.backlight; }

void SettingsSave(void)
{
    static u8 buf[256];
    memset(buf, 0xFF, sizeof(buf));
    memcpy(buf, &g_settings, sizeof(g_settings));
    NativeWifiPause();
    FlashErase(SETTINGS_FLASH_ADDR - 0x10000000u, SETTINGS_SECTOR_SIZE);
    FlashProgram(SETTINGS_FLASH_ADDR - 0x10000000u, buf, sizeof(buf));
    NativeWifiResume();
}

void SettingsSetBacklight(u8 v)
{
    if (v < 8)  v = 8;
    if (v > 255) v = 255;
    g_settings.backlight = v;
    SettingsSave();
    DispBacklight(v);
}

Bool SettingsLogEnabled(void)
{
    return (g_settings.flags & SETTINGS_FLAG_LOG) != 0;
}

void SettingsSetLogEnabled(Bool on)
{
    if (on) g_settings.flags |= SETTINGS_FLAG_LOG;
    else    g_settings.flags &= (u8)~SETTINGS_FLAG_LOG;
    SettingsSave();
}

Bool SettingsAllowConfAccess(void)
{
    return (g_settings.flags & SETTINGS_FLAG_ALLOW_CONF) != 0;
}

void SettingsSetAllowConfAccess(Bool on)
{
    if (on) g_settings.flags |= SETTINGS_FLAG_ALLOW_CONF;
    else    g_settings.flags &= (u8)~SETTINGS_FLAG_ALLOW_CONF;
    SettingsSave();
}

const char* SettingsStoreBase(void)
{
    if (!g_store_loaded)
    {
        g_store_loaded = True;
        strcpy(g_store_base, STORE_BASE_DEFAULT);
        if (DiskValid() || DiskAutoMount())
        {
            sFile f;
            FileInit(&f);
            if (FileOpen(&f, "/Conf/store.cnf"))
            {
                char buf[STORE_BASE_MAX + 2];
                u32 n = FileRead(&f, buf, sizeof(buf) - 1);
                FileClose(&f);
                while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n')) n--;
                buf[n] = 0;
                if (SettingsStoreBaseValid(buf))
                    StoreBaseClean(g_store_base, sizeof(g_store_base), buf);
            }
        }
    }
    return g_store_base;
}

Bool SettingsSetStoreBase(const char* s)
{
    if (!SettingsStoreBaseValid(s)) return False;
    StoreBaseClean(g_store_base, sizeof(g_store_base), s);
    g_store_loaded = True;
    if (!DiskValid() && !DiskAutoMount()) return False;
    DirCreate("/Conf");
    FileDelete("/Conf/store.cnf");
    sFile f;
    FileInit(&f);
    if (!FileCreate(&f, "/Conf/store.cnf")) return False;
    Bool ok = FileWrite(&f, g_store_base, (u32)StrLen(g_store_base)) ==
              (u32)StrLen(g_store_base);
    if (ok) ok = FileWrite(&f, "\n", 1) == 1;
    FileClose(&f);
    return ok;
}

void SettingsSaveAll(u8 backlight, Bool log_on, Bool allow_conf)
{
    if (backlight < 8) backlight = 8;
    g_settings.backlight = backlight;
    g_settings.flags = 0;
    if (log_on)     g_settings.flags |= SETTINGS_FLAG_LOG;
    if (allow_conf) g_settings.flags |= SETTINGS_FLAG_ALLOW_CONF;
    SettingsSave();
    DispBacklight(g_settings.backlight);
}

void SettingsResetDefaults(void)
{
    SettingsDefaults();
    SettingsSave();
    DispBacklight(g_settings.backlight);
    strcpy(g_store_base, STORE_BASE_DEFAULT);
    g_store_loaded = True;
    if (DiskValid()) SettingsSetStoreBase(STORE_BASE_DEFAULT);
}

// ---------------------------------------------------------------------------
// Settings → Backlight screen
// ---------------------------------------------------------------------------

void BacklightRun(void)
{
    u8 v = SettingsBacklight();
    Bool need_redraw = True;

    while (1)
    {
        if (need_redraw)
        {
            DrawClear();
            DrawText("backlight", 8, 8, COL_WHITE);
            DrawRect(8, 22, WIDTH - 16, 1, COL_GRAY);

            DrawFrame(20, 90, WIDTH - 40, 20, COL_GRAY);
            int fill = (WIDTH - 44) * v / 255;
            if (fill > 0) DrawRect(22, 92, fill, 16, COL_WHITE);

            char b[16];
            DecNum(b, v, 0); strcat(b, " / 255");
            DrawText(b, 20, 122, COL_WHITE);

            DrawText("up/dn: adjust  a: save  x: back", 8, HEIGHT - 14, COL_GRAY);
            DispUpdate();
            need_redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }

        if (k == KEY_UP)
        {
            if (v < 247) v += 8; else v = 255;
            DispBacklight(v);
            need_redraw = True;
        }
        else if (k == KEY_DOWN)
        {
            if (v > 8) v -= 8; else v = 8;
            DispBacklight(v);
            need_redraw = True;
        }
        else if (k == KEY_A)
        {
            SettingsSetBacklight(v);
            need_redraw = True;
        }
        else if (k == KEY_X)
        {
            DispBacklight(SettingsBacklight());
            return;
        }
    }
}
