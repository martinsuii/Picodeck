// PicoDeck — USB file manager
// Browse the SD card and a USB mass-storage stick side by side.
// Drives: 0 = SD, 1 = USB. Uses FatFs for both.

#include "include.h"
#include "ff.h"
#include <string.h>

#define MAX_ENTRIES 96
#define ROWS        16
#define ROW_H       10
#define PANE_W      156
#define LEFT_X      2
#define RIGHT_X     162
#define LIST_Y      48

typedef struct {
    char name[64];
    u8   attr;
    u32  size;
} Entry;

static FATFS  g_fs[2];
static DIR    g_dir[2];
static FILINFO g_fno;
static Entry  g_ent[2][MAX_ENTRIES];
static int    g_count[2];
static int    g_cursor[2];
static int    g_top[2];
static char   g_cwd[2][192];
static int    g_active;
static u8     g_copy_buf[4096];

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static Bool IsRoot(const char* p)
{
    return (p[0] && p[1] == ':' && p[2] == '/' && p[3] == 0);
}

static void NumStr(char* out, u32 v)
{
    char rev[12];
    int n = 0;
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    while (v && n < (int)sizeof(rev)) { rev[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    int o = 0;
    while (n > 0) out[o++] = rev[--n];
    out[o] = 0;
}

static void PushText(const char* s, int x, int y, int max_chars, u16 col)
{
    char line[64];
    int n = 0;
    if (max_chars > (int)sizeof(line) - 1) max_chars = (int)sizeof(line) - 1;
    while (s[n] && n < max_chars) { line[n] = s[n]; n++; }
    line[n] = 0;
    DrawText(line, x, y, col);
}

static void PathUp(char* p)
{
    int n = (int)strlen(p);
    while (n > 3 && p[n - 1] != '/') n--;
    if (n > 3) p[n - 1] = 0;
    else p[3] = 0;
}

static void PathJoin(char* out, int max, const char* dir, const char* name)
{
    int n = (int)strlen(dir);
    if (n > 0 && dir[n - 1] == '/') n--; // root "0:/" -> "0:"
    int o = 0;
    while (o < n && o < max - 1) { out[o] = dir[o]; o++; }
    if (o < max - 1) out[o++] = '/';
    for (int i = 0; name[i] && o < max - 1; i++) out[o++] = name[i];
    out[o] = 0;
}

static void Message(const char* l1, const char* l2, u32 ms)
{
    u16 panel = AppTheme(APP_TH_PANEL);
    u16 border = AppTheme(APP_TH_ACCENT);
    u16 text = AppTheme(APP_TH_TEXT);

    DrawRect(24, 82, WIDTH - 48, 76, border);
    DrawRect(26, 84, WIDTH - 52, 72, panel);
    PushText(l1, 36, 98, 34, text);
    if (l2) PushText(l2, 36, 114, 34, text);
    DispUpdate();

    u32 start = Time();
    while ((Time() - start) < ms * 1000u)
    {
        if (KeyGet() != NOKEY) break;
        WaitMs(20);
    }
}

// ---------------------------------------------------------------------------
// Directory loading / drawing
// ---------------------------------------------------------------------------

static void LoadDir(int p)
{
    g_count[p] = 0;
    g_cursor[p] = 0;
    g_top[p] = 0;

    if (!IsRoot(g_cwd[p]))
    {
        strcpy(g_ent[p][0].name, "..");
        g_ent[p][0].attr = ATTR_DIR;
        g_ent[p][0].size = 0;
        g_count[p] = 1;
    }

    if (f_opendir(&g_dir[p], g_cwd[p]) != FR_OK) return;

    while (g_count[p] < MAX_ENTRIES)
    {
        if (f_readdir(&g_dir[p], &g_fno) != FR_OK) break;
        if (g_fno.fname[0] == 0) break;
        if (!strcmp(g_fno.fname, ".") || !strcmp(g_fno.fname, "..")) continue;

        Entry* e = &g_ent[p][g_count[p]];
        strncpy(e->name, g_fno.fname, sizeof(e->name) - 1);
        e->name[sizeof(e->name) - 1] = 0;
        e->attr = g_fno.fattrib;
        e->size = (u32)g_fno.fsize;
        g_count[p]++;
    }
    f_closedir(&g_dir[p]);

    // directories first, then name
    for (int i = 1; i < g_count[p]; i++)
    {
        Entry t = g_ent[p][i];
        int j = i - 1;
        while (j >= 0)
        {
            Bool tdir = (t.attr & ATTR_DIR) != 0;
            Bool jdir = (g_ent[p][j].attr & ATTR_DIR) != 0;
            if ((tdir && !jdir) ||
                (tdir == jdir && strcmp(t.name, g_ent[p][j].name) < 0))
            {
                g_ent[p][j + 1] = g_ent[p][j];
                j--;
            }
            else break;
        }
        g_ent[p][j + 1] = t;
    }
}

static void DrawPane(int p)
{
    int x = (p == 0) ? LEFT_X : RIGHT_X;
    u16 panel = AppTheme(APP_TH_PANEL);
    u16 title = AppTheme(APP_TH_TITLE);
    u16 text = AppTheme(APP_TH_TEXT);
    u16 dim = AppTheme(APP_TH_DIM);
    u16 sel = AppTheme(APP_TH_SEL);
    u16 bg = AppTheme(APP_TH_BG);

    DrawRect(x, 28, PANE_W, 196, panel);
    DrawRect(x, 28, PANE_W, 1, (p == g_active) ? AppTheme(APP_TH_ACCENT) : dim);

    DrawText((p == 0) ? "SD" : "USB", x + 4, 32, (p == g_active) ? title : dim);

    // path, right-aligned-ish
    PushText(g_cwd[p], x + 4, 40, 18, dim);

    int y = LIST_Y;
    for (int i = g_top[p]; i < g_count[p] && i < g_top[p] + ROWS; i++)
    {
        Bool selected = (i == g_cursor[p]);
        if (selected) DrawRect(x + 1, y - 1, PANE_W - 2, ROW_H, sel);

        const Entry* e = &g_ent[p][i];
        char name[20];
        int n = 0;
        int max = 18;
        const char* s = e->name;
        int len = (int)strlen(s);
        if (len > max) s = s + (len - max);
        while (s[n] && n < max) { name[n] = s[n]; n++; }
        name[n] = 0;

        u16 col = selected ? bg : text;
        DrawText(name, x + 4, y, col);
        if (e->attr & ATTR_DIR)
            DrawText("/", x + 4 + (int)strlen(name) * FONTW, y, selected ? bg : AppTheme(APP_TH_ACCENT));
        y += ROW_H;
    }

    if (g_count[p] == 0)
        DrawText("(empty)", x + 6, LIST_Y, dim);
}

static void DrawUI(void)
{
    DrawClearCol(AppTheme(APP_TH_BG));
    DrawText2("USB FILE MANAGER", (WIDTH - 16 * FONTW * 2) / 2, 4,
              AppTheme(APP_TH_TITLE));

    DrawPane(0);
    DrawPane(1);

    DrawText("A:open  B:copy  Y:del  X:up/exit", 6, 226, AppTheme(APP_TH_DIM));
    DispUpdate();
}

// ---------------------------------------------------------------------------
// Operations
// ---------------------------------------------------------------------------

static Bool SelectedPath(int p, char* out, int max, Bool allow_parent)
{
    if (g_count[p] == 0) return False;
    const Entry* e = &g_ent[p][g_cursor[p]];
    if (!allow_parent && !strcmp(e->name, "..")) return False;
    PathJoin(out, max, g_cwd[p], e->name);
    return True;
}

static void GoUp(void)
{
    int p = g_active;
    if (IsRoot(g_cwd[p])) { AppExit(); return; }
    PathUp(g_cwd[p]);
    LoadDir(p);
}

static Bool Confirm(const char* what)
{
    u16 panel = AppTheme(APP_TH_PANEL);
    u16 border = AppTheme(APP_TH_ERR);
    u16 text = AppTheme(APP_TH_TEXT);

    DrawRect(28, 92, WIDTH - 56, 64, border);
    DrawRect(30, 94, WIDTH - 60, 60, panel);
    PushText(what, 40, 106, 34, text);
    DrawText("A: yes    X: no", 40, 132, AppTheme(APP_TH_DIM));
    DispUpdate();

    while (1)
    {
        u8 k = KeyGet();
        if (k == KEY_A) return True;
        if (k == KEY_X) return False;
        WaitMs(20);
    }
}

static void DeleteSelected(void)
{
    int p = g_active;
    if (g_count[p] == 0) return;

    const Entry* e = &g_ent[p][g_cursor[p]];
    if (!strcmp(e->name, "..")) return;

    char path[192];
    PathJoin(path, sizeof(path), g_cwd[p], e->name);

    char q[64];
    strcpy(q, "Delete?");
    strncat(q, e->name, sizeof(q) - strlen(q) - 1);
    if (!Confirm(q)) return;

    FRESULT fr = f_unlink(path);
    if (fr == FR_OK) { LoadDir(p); return; }

    char msg[32];
    strcpy(msg, "Delete failed: ");
    NumStr(msg + 15, (u32)fr);
    Message(msg, NULL, 1800);
}

static void CopySelected(void)
{
    int sp = g_active;
    int dp = 1 - g_active;
    if (!SelectedPath(sp, g_cwd[sp], 192, False)) return;

    const Entry* e = &g_ent[sp][g_cursor[sp]];
    if (e->attr & ATTR_DIR) { Message("Directories are not copied.", NULL, 1500); return; }

    char src[192];
    char dst[192];
    PathJoin(src, sizeof(src), g_cwd[sp], e->name);
    PathJoin(dst, sizeof(dst), g_cwd[dp], e->name);

    FILINFO fi;
    if (f_stat(dst, &fi) == FR_OK) { Message("Destination exists.", NULL, 1500); return; }

    static FIL fs, fd;
    FRESULT fr = f_open(&fs, src, FA_READ);
    if (fr != FR_OK) { Message("Open source failed.", NULL, 1800); return; }
    fr = f_open(&fd, dst, FA_WRITE | FA_CREATE_NEW);
    if (fr != FR_OK) { f_close(&fs); Message("Create destination failed.", NULL, 1800); return; }

    u32 total = f_size(&fs);
    u32 done = 0;
    Bool ok = True;

    while (1)
    {
        UINT br = 0;
        fr = f_read(&fs, g_copy_buf, sizeof(g_copy_buf), &br);
        if (fr != FR_OK || br == 0) break;

        UINT bw = 0;
        fr = f_write(&fd, g_copy_buf, br, &bw);
        if (fr != FR_OK || bw != br) { ok = False; break; }

        done += br;

        // progress
        DrawRect(40, 108, WIDTH - 80, 34, AppTheme(APP_TH_PANEL));
        DrawText("Copying...", 48, 112, AppTheme(APP_TH_TEXT));
        u32 pct = total ? (done * 100u / total) : 100u;
        char ps[8];
        NumStr(ps, pct);
        strcat(ps, "%");
        DrawText(ps, WIDTH - 60, 112, AppTheme(APP_TH_OK));
        DrawRect(48, 126, (WIDTH - 96) * (int)pct / 100, 6, AppTheme(APP_TH_OK));
        DispUpdate();

        if (KeyGet() == KEY_X) { ok = False; break; }
    }

    f_close(&fs);
    f_close(&fd);

    if (!ok || fr != FR_OK || done != total)
    {
        f_unlink(dst);
        Message("Copy failed.", NULL, 1800);
    }
    else
    {
        LoadDir(dp);
        Message("Copied.", NULL, 600);
    }
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

static Bool WaitUsb(void)
{
    DrawClearCol(AppTheme(APP_TH_BG));
    DrawText2("USB FILE MANAGER", (WIDTH - 16 * FONTW * 2) / 2, 70,
              AppTheme(APP_TH_TITLE));
    DrawText("Waiting for USB drive...", 60, 120, AppTheme(APP_TH_TEXT));
    DrawText("Use an OTG adapter with VBUS.", 40, 140, AppTheme(APP_TH_DIM));
    DrawText("X: cancel", 120, 190, AppTheme(APP_TH_DIM));
    DispUpdate();

    u32 start = Time();
    while ((Time() - start) < 15000000u)
    {
        if (AppUsbMscPresent()) return True;
        if (KeyGet() == KEY_X) return False;
        WaitMs(200);
    }
    return False;
}

void AppMain(void)
{
    g_active = 0;
    strcpy(g_cwd[0], "0:/");
    strcpy(g_cwd[1], "1:/");

    SelFont8x8();

    if (AppUsbHostInit() != 0)
    {
        Message("USB host permission denied.", NULL, 2000);
        return;
    }

    if (!WaitUsb())
    {
        Message("No USB drive / not ready.", NULL, 2000);
        AppUsbHostExit();
        return;
    }

    // Give the capacity probe a moment, then mount both volumes.
    WaitMs(300);

    FRESULT fr0 = f_mount(&g_fs[0], "0:", 1);
    FRESULT fr1 = f_mount(&g_fs[1], "1:", 1);

    if (fr0 != FR_OK || fr1 != FR_OK)
    {
        char msg[32];
        strcpy(msg, "Mount failed: ");
        NumStr(msg + 14, (u32)((fr0 != FR_OK) ? fr0 : fr1));
        Message(msg, "USB stick must be FAT12/16/32.", 3000);
        AppUsbHostExit();
        return;
    }

    LoadDir(0);
    LoadDir(1);
    DrawUI();

    while (1)
    {
        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }

        int p = g_active;

        if (k == KEY_UP)
        {
            if (g_cursor[p] > 0) g_cursor[p]--;
            if (g_cursor[p] < g_top[p]) g_top[p] = g_cursor[p];
        }
        else if (k == KEY_DOWN)
        {
            if (g_cursor[p] + 1 < g_count[p]) g_cursor[p]++;
            if (g_cursor[p] >= g_top[p] + ROWS) g_top[p] = g_cursor[p] - ROWS + 1;
        }
        else if (k == KEY_LEFT) { g_active = 0; }
        else if (k == KEY_RIGHT) { g_active = 1; }
        else if (k == KEY_B) { g_active = 1 - g_active; }
        else if (k == KEY_A)
        {
            if (g_count[p] == 0) continue;
            Entry* e = &g_ent[p][g_cursor[p]];
            if (!strcmp(e->name, "..")) { GoUp(); }
            else if (e->attr & ATTR_DIR)
            {
                PathJoin(g_cwd[p], sizeof(g_cwd[p]), g_cwd[p], e->name);
                LoadDir(p);
            }
            else
            {
                Message("File selected. B copies to the other side.", NULL, 1200);
            }
        }
        else if (k == KEY_Y) { DeleteSelected(); }
        else if (k == KEY_X) { GoUp(); }

        DrawUI();
    }
}
