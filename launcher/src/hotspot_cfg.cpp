// ****************************************************************************
//
//                  PicoDeck — hotspot configuration (/Conf/hotspot.cnf)
//
// ****************************************************************************

#include "../include.h"
#include "hotspot_cfg.h"

static Bool HsCharOk(char c)
{
    if (c == '|' || c == '\r' || c == '\n') return False;
    return (u8)c >= 32;
}

void HotspotCfgDefaults(HotspotCfg* c)
{
    strcpy(c->ssid, HOTSPOT_DEFAULT_SSID);
    strcpy(c->pass, HOTSPOT_DEFAULT_PASS);
    c->channel = HOTSPOT_DEFAULT_CHANNEL;
}

Bool HotspotCfgValid(const HotspotCfg* c)
{
    int sl = (int)StrLen(c->ssid);
    int pl = (int)StrLen(c->pass);
    if (sl < 1 || sl > 32) return False;
    if (pl != 0 && (pl < 8 || pl > 63)) return False;
    if (c->channel < 1 || c->channel > 13) return False;
    for (int i = 0; i < sl; i++) if (!HsCharOk(c->ssid[i])) return False;
    for (int i = 0; i < pl; i++) if (!HsCharOk(c->pass[i])) return False;
    return True;
}

Bool HotspotCfgLoad(HotspotCfg* c)
{
    HotspotCfgDefaults(c);
    if (!DiskValid() && !DiskAutoMount()) return False;

    sFile f;
    FileInit(&f);
    if (!FileOpen(&f, HOTSPOT_CFG_PATH)) return False;
    char buf[256];
    u32 n = FileRead(&f, buf, sizeof(buf) - 1);
    FileClose(&f);
    if (n == 0) return False;
    buf[n] = 0;

    HotspotCfg t;
    HotspotCfgDefaults(&t);
    for (char* p = buf; *p; )
    {
        char* line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') *p++ = 0;
        int ll = (int)StrLen(line);
        while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' '))
            line[--ll] = 0;
        char* eq = line;
        while (*eq && *eq != '=')
        {
            if (*eq >= 'A' && *eq <= 'Z') *eq = (char)(*eq + 32);
            eq++;
        }
        if (*eq != '=') continue;
        *eq++ = 0;
        if (StrComp(line, "ssid") == 0)
        {
            if (StrLen(eq) > 32) return False;
            strcpy(t.ssid, eq);
        }
        else if (StrComp(line, "pass") == 0)
        {
            if (StrLen(eq) > 63) return False;
            strcpy(t.pass, eq);
        }
        else if (StrComp(line, "channel") == 0)
        {
            int v = 0;
            if (!*eq) return False;
            for (const char* q = eq; *q; q++)
            {
                if (*q < '0' || *q > '9') return False;
                v = v * 10 + (*q - '0');
                if (v > 99) return False;
            }
            t.channel = (u8)v;
        }
    }
    if (!HotspotCfgValid(&t)) return False;
    *c = t;
    return True;
}

Bool HotspotCfgSave(const HotspotCfg* c)
{
    if (!HotspotCfgValid(c)) return False;
    if (!DiskValid() && !DiskAutoMount()) return False;
    DirCreate("/Conf");
    sFile f;
    FileInit(&f);
    FileDelete(HOTSPOT_CFG_PATH);
    if (!FileCreate(&f, HOTSPOT_CFG_PATH)) return False;
    char buf[128], num[8];
    strcpy(buf, "ssid="); strcat(buf, c->ssid);
    strcat(buf, "\npass="); strcat(buf, c->pass);
    strcat(buf, "\nchannel=");
    DecNum(num, c->channel, 0); strcat(buf, num); strcat(buf, "\n");
    u32 n = (u32)StrLen(buf);
    Bool ok = FileWrite(&f, buf, n) == n;
    FileClose(&f);
    return ok;
}
