// PicoDeck Docs — offline tutorial pager with self-extracting docs pack.
// Pack URL: <storefront>/assets/docs/index.txt (storefront from /Conf/store.cnf
// or default http://pico.msuii.dev).
#include "include.h"

#define MAX_PAGES      64
#define PAGE_BUF_SIZE  7500
#define HTTP_BUF_SIZE  3900
#define PAGE_VISIBLE   22
#define PAGE_LINE_H    9
#define PAGE_CHUNK     3072u

typedef struct {
    char title[45];
    char file[13];
} DocPage;

static char g_dir[64];
static DocPage g_pages[MAX_PAGES];
static int g_count;
static char g_http[HTTP_BUF_SIZE];
static char g_page_buf[PAGE_BUF_SIZE + 1];
static u16  g_line_off[600];
static int  g_line_count;
static char g_tmp[96];

static const char* const g_builtin[] = {
    "Developer codes",
    "",
    "Enter these codes in Calculator:",
    "(35)789789  Credential manager toggle",
    "(35)471471  Hotspot settings",
    "(35)108108  Log mode",
    "(35)888222  Settings editor",
    "(35)888999  Companion console",
};

static void DataPath(char* out, const char* name)
{
    strcpy(out, g_dir);
    strcat(out, "/");
    strcat(out, name);
}

static Bool TitleEq(const char* a, const char* b)
{
    return StrComp(a, b) == 0;
}

static void AddPage(const char* title, const char* file)
{
    if (g_count >= MAX_PAGES) return;
    int i = 0;
    if (title) for (; title[i] && i < 44; i++) g_pages[g_count].title[i] = title[i];
    g_pages[g_count].title[i] = 0;
    i = 0;
    if (file) for (; file[i] && i < 12; i++) g_pages[g_count].file[i] = file[i];
    g_pages[g_count].file[i] = 0;
    g_count++;
}

static void LoadIndex(void)
{
    g_count = 0;
    char path[96];
    DataPath(path, "INDEX.TXT");
    sFile f;
    FileInit(&f);
    if (FileOpen(&f, path))
    {
        char buf[1024];
        u32 n = FileRead(&f, buf, sizeof(buf) - 1);
        FileClose(&f);
        buf[n] = 0;
        char* p = buf;
        while (*p && g_count < MAX_PAGES - 1)
        {
            char* line = p;
            while (*p && *p != '\n') p++;
            if (*p == '\n') *p++ = 0;
            int ll = (int)StrLen(line);
            while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == ' '))
                line[--ll] = 0;
            if (!line[0]) continue;
            char* bar = line;
            while (*bar && *bar != '|') bar++;
            if (*bar != '|') continue;
            *bar++ = 0;
            AddPage(line, bar);
        }
    }
    Bool have_codes = False;
    for (int i = 0; i < g_count; i++)
        if (TitleEq(g_pages[i].title, "Developer codes")) have_codes = True;
    if (!have_codes) AddPage("Developer codes", "");
}

static Bool LoadPage(const DocPage* pg)
{
    if (!pg->file[0])
    {
        int n = 0;
        for (int i = 0; i < (int)(sizeof(g_builtin) / sizeof(g_builtin[0])); i++)
        {
            int l = (int)StrLen(g_builtin[i]);
            if (n + l + 1 > PAGE_BUF_SIZE) break;
            memcpy(g_page_buf + n, g_builtin[i], l);
            n += l;
            g_page_buf[n++] = '\n';
        }
        g_page_buf[n] = 0;
    }
    else
    {
        char path[96];
        DataPath(path, pg->file);
        sFile f;
        FileInit(&f);
        if (!FileOpen(&f, path)) return False;
        u32 n = FileRead(&f, g_page_buf, PAGE_BUF_SIZE);
        FileClose(&f);
        g_page_buf[n] = 0;
    }

    g_line_count = 0;
    int n = (int)StrLen(g_page_buf);
    int start = 0;
    for (int i = 0; i <= n; i++)
    {
        if (i == n || g_page_buf[i] == '\n')
        {
            if (g_line_count < 600) g_line_off[g_line_count++] = (u16)start;
            if (i < n) g_page_buf[i] = 0;
            start = i + 1;
        }
        else if (g_page_buf[i] == '\r')
        {
            g_page_buf[i] = 0;
        }
    }
    return True;
}

static void DrawIndex(int sel, int top, const char* note)
{
    DrawClearCol(AppTheme(APP_TH_BG));
    DrawText2("PicoDeck Docs", 10, 6, AppTheme(APP_TH_TITLE));
    DrawRect(8, 26, WIDTH - 16, 1, AppTheme(APP_TH_DIM));
    int rows = 19;
    if (sel < top) top = sel;
    if (sel >= top + rows) top = sel - rows + 1;
    for (int i = 0; i < rows; i++)
    {
        int idx = top + i;
        if (idx >= g_count) break;
        int y = 32 + i * 9;
        Bool cur = (idx == sel);
        if (cur) DrawRect(6, y - 1, WIDTH - 12, 10, AppTheme(APP_TH_HL));
        char t[46];
        int k = 0;
        for (; g_pages[idx].title[k] && k < 45; k++) t[k] = g_pages[idx].title[k];
        t[k] = 0;
        DrawText(cur ? ">" : " ", 8, y, AppTheme(APP_TH_SEL));
        DrawText(t, 18, y, cur ? AppTheme(APP_TH_SEL) : AppTheme(APP_TH_TEXT));
    }
    DrawText(note ? note : (g_count > 1 ? "A:open Y:refresh X:exit" : "Y:download docs X:exit"),
             10, 224, AppTheme(APP_TH_DIM));
    DispUpdate();
}

static void ViewPage(const DocPage* pg, int* sel_ref)
{
    if (!LoadPage(pg))
    {
        DrawClearCol(AppTheme(APP_TH_BG));
        DrawText2("Docs", 10, 6, AppTheme(APP_TH_TITLE));
        DrawText("Page not available", 12, 80, AppTheme(APP_TH_ERR));
        DrawText("Y: refresh docs  X: back", 12, 208, AppTheme(APP_TH_DIM));
        DispUpdate();
        while (1)
        {
            u8 k = KeyGet();
            if (k == KEY_X) return;
            if (k == KEY_Y) { *sel_ref = -1; return; }
            WaitMs(30);
        }
    }
    int top = 0;
    int max_top = g_line_count - PAGE_VISIBLE;
    if (max_top < 0) max_top = 0;
    Bool redraw = True;
    while (1)
    {
        if (redraw)
        {
            DrawClearCol(AppTheme(APP_TH_BG));
            DrawText(pg->title, 8, 4, AppTheme(APP_TH_TITLE));
            DrawRect(8, 14, WIDTH - 16, 1, AppTheme(APP_TH_DIM));
            for (int i = 0; i < PAGE_VISIBLE; i++)
            {
                int li = top + i;
                if (li >= g_line_count) break;
                DrawText(&g_page_buf[g_line_off[li]], 8, 18 + i * PAGE_LINE_H,
                         AppTheme(APP_TH_TEXT));
            }
            DrawText("UD:scroll A:page X:back", 10, 226, AppTheme(APP_TH_DIM));
            DispUpdate();
            redraw = False;
        }
        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        if (k == KEY_UP) { if (top > 0) { top--; redraw = True; } }
        else if (k == KEY_DOWN) { if (top < max_top) { top++; redraw = True; } }
        else if (k == KEY_LEFT) { top -= PAGE_VISIBLE; if (top < 0) top = 0; redraw = True; }
        else if (k == KEY_RIGHT || k == KEY_A)
        {
            top += PAGE_VISIBLE;
            if (top > max_top) top = max_top;
            redraw = True;
        }
        else if (k == KEY_X) return;
    }
}

static int HttpBody(int len, const char** body)
{
    if (len <= 0 || len > HTTP_BUF_SIZE) return -1;
    for (int i = 0; i + 3 < len; i++)
    {
        if (g_http[i] == '\r' && g_http[i + 1] == '\n' &&
            g_http[i + 2] == '\r' && g_http[i + 3] == '\n')
        {
            if (i < 12 || memcmp(g_http, "HTTP/", 5) != 0) return -1;
            int code = (g_http[9] - '0') * 100 + (g_http[10] - '0') * 10 +
                       (g_http[11] - '0');
            if (code != 200) return -2;
            *body = g_http + i + 4;
            return len - i - 4;
        }
    }
    return -1;
}

static void StoreBase(char* base, int max)
{
    strcpy(base, "http://pico.msuii.dev");
    sFile f;
    FileInit(&f);
    if (!FileOpen(&f, "/Conf/store.cnf")) return;
    char buf[80];
    u32 n = FileRead(&f, buf, sizeof(buf) - 1);
    FileClose(&f);
    while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == ' ')) n--;
    buf[n] = 0;
    if (n > 7 && !strncmp(buf, "http://", 7))
    {
        int i = 0;
        for (; buf[i] && i < max - 1; i++) base[i] = buf[i];
        base[i] = 0;
    }
}

static Bool DownloadDocs(const char* base)
{
    char url[180];
    strcpy(url, base);
    strcat(url, "/assets/docs/index.txt");
    int n = AppHttpGet(url, g_http, HTTP_BUF_SIZE - 1);
    const char* body = NULL;
    int blen = HttpBody(n, &body);
    if (blen <= 0) return False;

    char item_url[64];
    item_url[0] = 0;
    u32 total = 0;
    int i = 0;
    while (i < blen)
    {
        int e = i;
        while (e < blen && body[e] != '\n' && body[e] != '\r') e++;
        if (e > i && body[i] != '#')
        {
            char fields[5][48];
            int fi = 0, p = i;
            while (fi < 5 && p < e)
            {
                int k = 0;
                while (p < e && body[p] != '|' && k < 47) fields[fi][k++] = body[p++];
                fields[fi][k] = 0;
                fi++;
                if (p < e && body[p] == '|') p++;
            }
            if (fi >= 4)
            {
                total = 0;
                for (const char* q = fields[2]; *q >= '0' && *q <= '9'; q++)
                    total = total * 10u + (u32)(*q - '0');
                strcpy(item_url, fields[3]);
                break;
            }
        }
        i = e;
        while (i < blen && (body[i] == '\n' || body[i] == '\r')) i++;
    }
    if (total == 0 || total > 200000u || !item_url[0]) return False;

    DataPath(g_tmp, "DOCS.PAK");
    FileDelete(g_tmp);
    sFile f;
    FileInit(&f);
    if (!FileCreate(&f, g_tmp)) return False;

    u32 done = 0;
    u32 chunk = 0;
    while (done < total)
    {
        u32 expect = total - done;
        if (expect > PAGE_CHUNK) expect = PAGE_CHUNK;
        strcpy(url, base);
        strcat(url, "/assets/docs/");
        strcat(url, item_url);
        strcat(url, ".");
        char num[4];
        num[0] = (char)('0' + (chunk / 100) % 10);
        num[1] = (char)('0' + (chunk / 10) % 10);
        num[2] = (char)('0' + chunk % 10);
        num[3] = 0;
        strcat(url, num);
        int rn = AppHttpGet(url, g_http, HTTP_BUF_SIZE - 1);
        const char* b = NULL;
        int rlen = HttpBody(rn, &b);
        if (rlen < (int)expect) { FileClose(&f); FileDelete(g_tmp); return False; }
        if (FileWrite(&f, b, expect) != expect) { FileClose(&f); FileDelete(g_tmp); return False; }
        done += expect;
        chunk++;
    }
    FileClose(&f);

    // Extract the self-extracting pack into pubdata.
    if (!FileOpen(&f, g_tmp)) { FileDelete(g_tmp); return False; }
    u8 hdr[8];
    if (FileRead(&f, hdr, 8) != 8 || memcmp(hdr, "PDOC", 4) != 0)
    {
        FileClose(&f); FileDelete(g_tmp); return False;
    }
    int count = hdr[6] | (hdr[7] << 8);
    if (count <= 0 || count > MAX_PAGES)
    {
        FileClose(&f); FileDelete(g_tmp); return False;
    }
    static char names[MAX_PAGES][12];
    static u32 sizes[MAX_PAGES];
    for (int j = 0; j < count; j++)
    {
        u8 rec[16];
        if (FileRead(&f, rec, 16) != 16)
        {
            FileClose(&f); FileDelete(g_tmp); return False;
        }
        memcpy(names[j], rec, 12);
        names[j][11] = 0;
        sizes[j] = (u32)rec[12] | ((u32)rec[13] << 8) |
                   ((u32)rec[14] << 16) | ((u32)rec[15] << 24);
    }
    u8 io[256];
    Bool ok = True;
    for (int j = 0; j < count && ok; j++)
    {
        char dst[96];
        DataPath(dst, names[j]);
        FileDelete(dst);
        sFile out;
        FileInit(&out);
        if (!FileCreate(&out, dst)) { ok = False; break; }
        u32 rem = sizes[j];
        while (rem > 0)
        {
            u32 want = rem > sizeof(io) ? sizeof(io) : rem;
            if (FileRead(&f, io, want) != want ||
                FileWrite(&out, io, want) != want) { ok = False; break; }
            rem -= want;
        }
        FileClose(&out);
    }
    FileClose(&f);
    FileDelete(g_tmp);
    return ok;
}

void AppMain(void)
{
    SelFont6x8();
    strcpy(g_dir, AppDataPath());
    if (!g_dir[0]) strcpy(g_dir, "/apps/docs/pubdata");
    DirCreate(g_dir);
    LoadIndex();

    int sel = 0;
    Bool redraw = True;
    char note[64];
    note[0] = 0;

    while (1)
    {
        if (redraw)
        {
            int top = 0;
            if (sel > 18) top = sel - 15;
            DrawIndex(sel, top, note[0] ? note : NULL);
            redraw = False;
        }
        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }
        note[0] = 0;
        if (k == KEY_UP) { sel = (sel + g_count - 1) % g_count; redraw = True; }
        else if (k == KEY_DOWN) { sel = (sel + 1) % g_count; redraw = True; }
        else if (k == KEY_A)
        {
            int page_sel = sel;
            ViewPage(&g_pages[sel], &page_sel);
            if (page_sel == -1)
            {
                char base[80];
                StoreBase(base, sizeof(base));
                if (DownloadDocs(base)) LoadIndex();
                redraw = True;
            }
            else redraw = True;
        }
        else if (k == KEY_Y)
        {
            DrawClearCol(AppTheme(APP_TH_BG));
            DrawText2("PicoDeck Docs", 10, 40, AppTheme(APP_TH_TITLE));
            DrawText("Downloading docs...", 12, 100, AppTheme(APP_TH_TEXT));
            DrawText("Keep WiFi and power on", 12, 120, AppTheme(APP_TH_DIM));
            DispUpdate();
            char base[80];
            StoreBase(base, sizeof(base));
            Bool ok = DownloadDocs(base);
            if (ok)
            {
                LoadIndex();
                sel = 0;
            }
            else
            {
                DrawClearCol(AppTheme(APP_TH_BG));
                DrawText2("Download failed", 10, 60, AppTheme(APP_TH_ERR));
                DrawText("Check WiFi and store URL", 12, 100, AppTheme(APP_TH_TEXT));
                DrawText("X: back", 12, 208, AppTheme(APP_TH_DIM));
                DispUpdate();
                while (KeyGet() != KEY_X) WaitMs(30);
            }
            redraw = True;
        }
        else if (k == KEY_X) return;
    }
}
