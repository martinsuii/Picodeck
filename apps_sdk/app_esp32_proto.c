// ****************************************************************************
//
//          PicoDeck custom app — esp32-ctrl protocol helpers
//
// ****************************************************************************

#define APP_API_NO_USB_DESC
#include "app_api.h"
#include "app_esp32_proto.h"

static int PStrLen(const char* s)
{
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static int PEqN(const char* a, const char* b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int PHex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char PHexDigit(int v)
{
    return (char)(v < 10 ? ('0' + v) : ('a' + v - 10));
}

int AppEsp32ProtoBuildRequest(const char* cmd, uint32_t id, char* out, int max)
{
    if (!cmd || !out || max <= 1) return -1;

    int cmdlen = PStrLen(cmd);
    int esc = 0;
    for (int i = 0; i < cmdlen; i++)
    {
        unsigned char c = (unsigned char)cmd[i];
        if (c == '"' || c == '\\' || c == '\b' || c == '\f' ||
            c == '\n' || c == '\r' || c == '\t') esc += 2;
        else if (c < 0x20) esc += 6;
        else esc += 1;
    }

    int idlen = 0;
    char idbuf[12];
    if (id == 0) idbuf[idlen++] = '0';
    else
    {
        uint32_t v = id;
        char rev[12];
        int r = 0;
        while (v && r < 10)
        {
            rev[r++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
        while (r > 0) idbuf[idlen++] = rev[--r];
    }

    // {"id":"<id>","cmd":"<cmd>"}\n
    const int overhead = 7 + idlen + 9 + 3;
    if (esc > max - 1 - overhead) return -1;

    int o = 0;
    const char* pre = "{\"id\":\"";
    while (*pre) out[o++] = *pre++;
    for (int i = 0; i < idlen; i++) out[o++] = idbuf[i];
    const char* mid = "\",\"cmd\":\"";
    while (*mid) out[o++] = *mid++;

    for (int i = 0; i < cmdlen; i++)
    {
        unsigned char c = (unsigned char)cmd[i];
        switch (c)
        {
            case '"':  out[o++] = '\\'; out[o++] = '"'; break;
            case '\\': out[o++] = '\\'; out[o++] = '\\'; break;
            case '\b': out[o++] = '\\'; out[o++] = 'b'; break;
            case '\f': out[o++] = '\\'; out[o++] = 'f'; break;
            case '\n': out[o++] = '\\'; out[o++] = 'n'; break;
            case '\r': out[o++] = '\\'; out[o++] = 'r'; break;
            case '\t': out[o++] = '\\'; out[o++] = 't'; break;
            default:
                if (c < 0x20)
                {
                    out[o++] = '\\';
                    out[o++] = 'u';
                    out[o++] = '0';
                    out[o++] = '0';
                    out[o++] = PHexDigit((c >> 4) & 15);
                    out[o++] = PHexDigit(c & 15);
                }
                else out[o++] = (char)c;
                break;
        }
    }

    out[o++] = '"';
    out[o++] = '}';
    out[o++] = '\n';
    out[o] = 0;
    return o;
}

int AppEsp32ProtoIsEvent(const char* line)
{
    if (!line) return 0;
    const char* pre = "{\"event\":";
    for (int i = 0; pre[i]; i++)
        if (line[i] != pre[i]) return 0;
    return 1;
}

int AppEsp32ProtoMatchesId(const char* line, uint32_t id)
{
    if (!line) return 0;
    const char* pre = "{\"id\":\"";
    int i = 0;
    while (pre[i])
    {
        if (line[i] != pre[i]) return 0;
        i++;
    }

    char idbuf[12];
    int n = 0;
    if (id == 0) idbuf[n++] = '0';
    else
    {
        char rev[12];
        int r = 0;
        uint32_t v = id;
        while (v && r < 10)
        {
            rev[r++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
        while (r > 0) idbuf[n++] = rev[--r];
    }
    for (int k = 0; k < n; k++)
    {
        if (line[i] != idbuf[k]) return 0;
        i++;
    }
    return line[i] == '"' && line[i + 1] == ',';
}

static const char* PSkipWs(const char* p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char* PSkipString(const char* p)
{
    if (!p || *p != '"') return p;
    p++;
    while (*p)
    {
        if (*p == '\\')
        {
            p++;
            if (*p) p++;
        }
        else if (*p == '"') return p + 1;
        else p++;
    }
    return p;
}

const char* AppEsp32ProtoSkipValue(const char* p)
{
    p = PSkipWs(p);
    if (!p || !*p) return p;
    if (*p == '"') return PSkipString(p);
    if (*p == '{' || *p == '[')
    {
        char close = (*p == '{') ? '}' : ']';
        p++;
        while (*p)
        {
            p = PSkipWs(p);
            if (*p == '"') { p = PSkipString(p); continue; }
            if (*p == '{' || *p == '[') { p = AppEsp32ProtoSkipValue(p); continue; }
            if (*p == close) return p + 1;
            p++;
        }
        return p;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

const char* AppEsp32ProtoFind(const char* json, const char* key)
{
    if (!json || !key) return 0;
    const char* p = PSkipWs(json);
    if (*p != '{') return 0;
    p++;
    int klen = PStrLen(key);

    while (*p)
    {
        p = PSkipWs(p);
        if (*p == '}') return 0;
        if (*p == ',') { p++; continue; }
        if (*p != '"') return 0;

        const char* k = p + 1;
        const char* ke = PSkipString(p);
        if (ke == p + 1 || ke <= k) return 0;
        int rawlen = (int)(ke - k) - 1;
        p = PSkipWs(ke);
        if (*p != ':') return 0;
        p++;
        const char* val = PSkipWs(p);
        if (rawlen == klen && PEqN(k, key, klen)) return val;
        p = AppEsp32ProtoSkipValue(val);
    }
    return 0;
}

int AppEsp32ProtoParseInt(const char* value, int* out)
{
    if (!value || !out) return 0;
    const char* p = PSkipWs(value);
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    if (*p < '0' || *p > '9') return 0;

    uint32_t v = 0;
    uint32_t limit = neg ? 2147483648u : 2147483647u;
    int digits = 0;
    while (*p >= '0' && *p <= '9')
    {
        uint32_t d = (uint32_t)(*p - '0');
        if (v > (limit - d) / 10u) return 0;
        v = v * 10u + d;
        digits++;
        p++;
    }
    if (!digits) return 0;
    if (neg) *out = (v >= 2147483648u) ? (-2147483647 - 1) : -(int)v;
    else *out = (int)v;
    return 1;
}

int AppEsp32ProtoParseBool(const char* value, int* out)
{
    if (!value || !out) return 0;
    const char* p = PSkipWs(value);
    if (p[0] == 't' && p[1] == 'r' && p[2] == 'u' && p[3] == 'e')
    {
        *out = 1;
        return 1;
    }
    if (p[0] == 'f' && p[1] == 'a' && p[2] == 'l' && p[3] == 's' && p[4] == 'e')
    {
        *out = 0;
        return 1;
    }
    return 0;
}

static int PUtf8(char* out, int max, int pos, uint32_t cp)
{
    if (cp <= 0x7F)
    {
        if (pos >= max - 1) return -1;
        out[pos++] = (char)cp;
    }
    else if (cp <= 0x7FF)
    {
        if (pos + 2 > max - 1) return -1;
        out[pos++] = (char)(0xC0 | (cp >> 6));
        out[pos++] = (char)(0x80 | (cp & 0x3F));
    }
    else
    {
        if (pos + 3 > max - 1) return -1;
        out[pos++] = (char)(0xE0 | (cp >> 12));
        out[pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[pos++] = (char)(0x80 | (cp & 0x3F));
    }
    return pos;
}

int AppEsp32ProtoParseString(const char* value, char* out, int max)
{
    if (!value || !out || max <= 0) return -1;
    const char* p = PSkipWs(value);
    if (*p != '"') return 0;
    p++;
    int o = 0;

    while (*p)
    {
        if (*p == '"')
        {
            out[o] = 0;
            return 1;
        }
        if (*p == '\\')
        {
            p++;
            char c = *p;
            if (!c) break;
            p++;
            switch (c)
            {
                case '"': case '\\': case '/':
                    if (o >= max - 1) return -1;
                    out[o++] = c;
                    break;
                case 'b':
                    if (o >= max - 1) return -1;
                    out[o++] = '\b';
                    break;
                case 'f':
                    if (o >= max - 1) return -1;
                    out[o++] = '\f';
                    break;
                case 'n':
                    if (o >= max - 1) return -1;
                    out[o++] = '\n';
                    break;
                case 'r':
                    if (o >= max - 1) return -1;
                    out[o++] = '\r';
                    break;
                case 't':
                    if (o >= max - 1) return -1;
                    out[o++] = '\t';
                    break;
                case 'u':
                {
                    uint32_t cp = 0;
                    for (int i = 0; i < 4; i++)
                    {
                        int h = PHex(p[i]);
                        if (h < 0) return 0;
                        cp = (cp << 4) | (uint32_t)h;
                    }
                    p += 4;
                    // Minimal surrogate pair handling.
                    if (cp >= 0xD800 && cp <= 0xDBFF &&
                        p[0] == '\\' && p[1] == 'u')
                    {
                        uint32_t lo = 0;
                        int ok = 1;
                        for (int i = 0; i < 4; i++)
                        {
                            int h = PHex(p[2 + i]);
                            if (h < 0) { ok = 0; break; }
                            lo = (lo << 4) | (uint32_t)h;
                        }
                        if (ok && lo >= 0xDC00 && lo <= 0xDFFF)
                        {
                            cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                            p += 6;
                            if (cp <= 0xFFFFu) cp = '?';
                            else
                            {
                                if (o + 4 > max - 1) return -1;
                                out[o++] = (char)(0xF0 | (cp >> 18));
                                out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                                out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                                out[o++] = (char)(0x80 | (cp & 0x3F));
                                continue;
                            }
                        }
                    }
                    if (cp >= 0xD800 && cp <= 0xDFFF) cp = '?';
                    o = PUtf8(out, max, o, cp);
                    if (o < 0) return -1;
                    break;
                }
                default:
                    return 0;
            }
        }
        else
        {
            if (o >= max - 1) return -1;
            out[o++] = *p++;
        }
    }
    return 0;
}

int AppEsp32ProtoParseHex(const char* value, uint8_t* out, int max)
{
    if (!value || !out || max < 0) return -1;
    const char* p = PSkipWs(value);
    if (*p != '"') return 0;
    p++;
    int n = 0;
    while (*p && *p != '"')
    {
        int hi = PHex(*p++);
        if (hi < 0 || !*p) return -1;
        int lo = PHex(*p++);
        if (lo < 0) return -1;
        if (n >= max) return -1;
        out[n++] = (uint8_t)((hi << 4) | lo);
    }
    if (*p != '"') return -1;
    return n;
}

int AppEsp32ProtoParseIntArray(const char* value, int* out, int max)
{
    if (!value) return -1;
    const char* p = PSkipWs(value);
    if (*p != '[') return 0;
    p++;
    int n = 0;
    while (*p)
    {
        p = PSkipWs(p);
        if (*p == ']') return n;
        if (*p == ',') { p++; continue; }
        int v = 0;
        if (!AppEsp32ProtoParseInt(p, &v)) return -1;
        if (n < max) out[n++] = v;
        // Advance past the number.
        if (*p == '-') p++;
        while (*p >= '0' && *p <= '9') p++;
    }
    return -1;
}

static void PCopy(char* out, int max, const char* s)
{
    if (!out || max <= 0) return;
    int i = 0;
    if (s)
        for (; s[i] && i < max - 1; i++) out[i] = s[i];
    out[i] = 0;
}

int AppEsp32JsonInt(const char* json, const char* key, int* out)
{
    const char* v = AppEsp32ProtoFind(json, key);
    if (!v) return 0;
    return AppEsp32ProtoParseInt(v, out);
}

int AppEsp32JsonBool(const char* json, const char* key, int* out)
{
    const char* v = AppEsp32ProtoFind(json, key);
    if (!v) return 0;
    return AppEsp32ProtoParseBool(v, out);
}

int AppEsp32JsonStr(const char* json, const char* key, char* out, int max)
{
    if (!out || max <= 0) return -1;
    const char* v = AppEsp32ProtoFind(json, key);
    if (!v)
    {
        PCopy(out, max, "");
        return 0;
    }
    int r = AppEsp32ProtoParseString(v, out, max);
    if (r != 1) out[0] = 0;
    return r;
}

int AppEsp32Ok(const char* response)
{
    int ok = 0;
    if (!AppEsp32JsonBool(response, "ok", &ok)) return 0;
    return ok ? 1 : 0;
}
