// ****************************************************************************
//
//                  PicoDeck — recovery image
//
//   Tiny monochrome recovery console. boot2 jumps here first; it either
//   chain-loads the launcher or shows the recovery menu when UP+X are held,
//   an app requested recovery, or the launcher image fails validation.
//
// ****************************************************************************

#include "../include.h"
#include "../../../app_shared.h"
#include "rec_font.h"

extern "C" void RuntimeTerm(void);

#define LAUNCHER_BASE   LAUNCHER_FLASH_BASE
#define RECOVERY_BASE   RECOVERY_FLASH_BASE
#define SETTINGS_ADDR   RECOVERY_FLASH_END
#define SETTINGS_MAGIC  0x53455431u   // "SET1"

#define RAM_LO          0x20000000u
#define RAM_HI          0x20042000u
#define PPAD_MAGIC      0x44415050u   // "PPAD" at launcher offset 0xC0

// ---------------------------------------------------------------------------
// Launcher image validation
// ---------------------------------------------------------------------------

static Bool LauncherValid(void)
{
    volatile const u32* vt = (volatile const u32*)LAUNCHER_BASE;
    u32 sp = vt[0];
    u32 ep = vt[1];

    if (sp < RAM_LO || sp > RAM_HI) return False;
    if (ep < LAUNCHER_BASE || ep >= RECOVERY_BASE) return False;
    if ((ep & 1u) == 0) return False;
    if (*(volatile const u32*)(LAUNCHER_BASE + 0xC0) != PPAD_MAGIC) return False;
    return True;
}

// ---------------------------------------------------------------------------
// Boot flags
// ---------------------------------------------------------------------------

static void ClearBootFlags(void)
{
    WATCHDOG_SCRATCH[0] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_EXIT] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_RECOVERY] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_SNAPSHOT] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_RESUME] = 0;
}

// ---------------------------------------------------------------------------
// Chain-load the launcher
// ---------------------------------------------------------------------------

static void RunLauncher(void)
{
    volatile const u32* vt = (volatile const u32*)LAUNCHER_BASE;
    u32 sp    = vt[0];
    u32 entry = vt[1];

    // Preserve WATCHDOG_SCRATCH[0]: the launcher uses it to auto-relaunch the
    // flashed game after a watchdog reset from a running game (e.g. a MakeCode
    // Arcade game restarting on game over). Only app/recovery handoff flags
    // are cleared here; normal power-on/RESET clears the watchdog block anyway.
    WATCHDOG_SCRATCH[APP_SCRATCH_EXIT] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_RECOVERY] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_SNAPSHOT] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_RESUME] = 0;
    RuntimeTerm();

    __asm volatile ("cpsid i" ::: "memory");

    *(volatile u32*)0xE000E180u = 0xFFFFFFFFu;  // NVIC_ICER0
    *(volatile u32*)0xE000E280u = 0xFFFFFFFFu;  // NVIC_ICPR0
    *(volatile u32*)0xE000E010u = 0;            // SYST_CSR
    *(volatile u32*)0xE000E014u = 0;            // SYST_RVR
    *(volatile u32*)0xE000E018u = 0;            // SYST_CVR

    *(volatile u32*)0xE000ED08u = LAUNCHER_BASE;

    __asm volatile ("dsb; isb" ::: "memory");
    __asm volatile ("cpsie i" ::: "memory");

    __asm volatile (
        "msr msp, %0\n"
        "bx  %1\n"
        :: "r"(sp), "r"(entry) : "memory"
    );

    while (1) {}
}

// ---------------------------------------------------------------------------
// Reboot / BOOTSEL
// ---------------------------------------------------------------------------

void RebootToBootsel(void)
{
    reset_usb_boot(0, 0);
    while (1) {}
}

static void Reboot(void)
{
    ClearBootFlags();
    RuntimeTerm();
    WatchdogSetup(0, False);
    while (1) {}
}

// ---------------------------------------------------------------------------
// Tiny monochrome text UI (plain black, small top-left text)
// ---------------------------------------------------------------------------

static void RClear(void)
{
    for (u32 i = 0; i < FRAMESIZE; i++) FrameBuf[i] = 0;
}

static const u8* RGlyph(u8 c)
{
    for (int i = 0; RChars[i]; i++)
        if ((u8)RChars[i] == c) return RFont[i];
    return RFont[0];
}

static void RTxt(int x, int y, const char* s, u16 col)
{
    while (*s)
    {
        const u8* g = RGlyph((u8)*s++);
        for (int cx = 0; cx < 5; cx++)
        {
            u8 b = g[cx];
            FRAMETYPE* d = FrameBuf + y * WIDTH + x + cx;
            while (b)
            {
                if (b & 1) *d = col;
                b >>= 1;
                d += WIDTH;
            }
        }
        x += 6;
    }
}

static void RHeader(void)
{
    RClear();
    RTxt(4, 4, "PicoDeck recovery", COL_WHITE);
    RTxt(4, 14, "-----------------", COL_GRAY);
}

static void RMsg(const char* line)
{
    RHeader();
    RTxt(4, 34, line, COL_WHITE);
    RTxt(4, 226, "A/X: back", COL_GRAY);
    DispUpdateAll();
    for (;;)
    {
        u8 k = KeyGet();
        if (k == KEY_A || k == KEY_X) return;
        WaitMs(20);
    }
}

static Bool RConfirm(const char* line)
{
    RHeader();
    RTxt(4, 34, line, COL_WHITE);
    RTxt(4, 226, "A: yes  X: no", COL_GRAY);
    DispUpdateAll();
    for (;;)
    {
        u8 k = KeyGet();
        if (k == KEY_X) return False;
        if (k == KEY_A) return True;
        WaitMs(20);
    }
}

static Bool g_launcher_ok;

static void RHex(u8* out, u32 v)
{
    static const char H[] = "0123456789ABCDEF";
    for (int i = 0; i < 8; i++)
        out[i] = (u8)H[(v >> ((7 - i) * 4)) & 15];
    out[8] = 0;
}

static void RInfo(const char* why)
{
    RHeader();
    int y = 28;
    RTxt(4, y, g_launcher_ok ? "launcher: OK" : "launcher: INVALID", COL_WHITE);
    y += 10;
    RTxt(4, y, "opened:", COL_GRAY);
    RTxt(4 + 7 * 6, y, why, COL_WHITE);
    y += 10;
#if RECOVERY_2MB
    RTxt(4, y, "layout: 2 MB", COL_WHITE);
#else
    RTxt(4, y, "layout: 1 MB", COL_WHITE);
#endif
    y += 10;
    Bool sd_ok = (*(volatile const u32*)SETTINGS_ADDR == SETTINGS_MAGIC);
    RTxt(4, y, sd_ok ? "settings: OK" : "settings: empty", COL_WHITE);
    y += 12;

    char b[40];
    RTxt(4, y, "boot flags:", COL_GRAY); y += 10;
    RTxt(4, y, "w0:", COL_GRAY); RHex((u8*)b, WATCHDOG_SCRATCH[0]); RTxt(22, y, b, COL_WHITE); y += 10;
    RTxt(4, y, "exit:", COL_GRAY); RHex((u8*)b, WATCHDOG_SCRATCH[APP_SCRATCH_EXIT]); RTxt(34, y, b, COL_WHITE); y += 10;
    RTxt(4, y, "rec:", COL_GRAY); RHex((u8*)b, WATCHDOG_SCRATCH[APP_SCRATCH_RECOVERY]); RTxt(28, y, b, COL_WHITE); y += 10;
    RTxt(4, y, "snap:", COL_GRAY); RHex((u8*)b, WATCHDOG_SCRATCH[APP_SCRATCH_SNAPSHOT]); RTxt(34, y, b, COL_WHITE); y += 10;
    RTxt(4, y, "resume:", COL_GRAY); RHex((u8*)b, WATCHDOG_SCRATCH[APP_SCRATCH_RESUME]); RTxt(46, y, b, COL_WHITE);

    RTxt(4, 226, "X: back", COL_GRAY);
    DispUpdateAll();
    for (;;)
    {
        u8 k = KeyGet();
        if (k == KEY_X || k == KEY_A) return;
        WaitMs(20);
    }
}

// ---------------------------------------------------------------------------
// Recovery menu
// ---------------------------------------------------------------------------

enum {
    REC_BOOT,
    REC_BOOTSEL,
    REC_RESET,
    REC_WIPE,
    REC_INFO,
    REC_RESTART,
    REC_COUNT
};

static const char* const RecLabels[] = {
    "Boot launcher",
    "Reboot to bootloader",
    "Reset settings",
    "Wipe boot flags",
    "Recovery info",
    "Restart",
};

static Bool RecEnabled(int i)
{
    return i != REC_BOOT || g_launcher_ok;
}

static void RecoveryMenu(const char* why)
{
    DispBacklight(255);

    int selected = g_launcher_ok ? REC_BOOT : REC_BOOTSEL;
    Bool need_redraw = True;

    // Wait until the raw buttons are released, let key scan settle, then
    // flush repeat/release events queued while the buttons were held so the
    // menu cannot replay them as an auto-move or auto-select.
    while (GPIO_In(BTN_UP_PIN) == 0 || GPIO_In(BTN_X_PIN) == 0) WaitMs(20);
    WaitMs(50);
    KeyFlush();
    while (KeyGet() != NOKEY) {}

    for (;;)
    {
        if (need_redraw)
        {
            RHeader();
            int y = 28;
            RTxt(4, y, g_launcher_ok ? "Launcher: OK" : "Launcher: INVALID",
                 g_launcher_ok ? COL_WHITE : COL_LTGRAY);
            y += 14;
            for (int i = 0; i < REC_COUNT; i++)
            {
                Bool sel = (i == selected);
                Bool en = RecEnabled(i);
                u16 col = en ? (sel ? COL_WHITE : COL_LTGRAY) : COL_DKGRAY;
                RTxt(4, y, sel ? ">" : " ", COL_WHITE);
                RTxt(14, y, RecLabels[i], col);
                y += 10;
            }
            RTxt(4, 226, "D-pad: move  A: run  X: restart", COL_GRAY);
            DispUpdateAll();
            need_redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }

        if (k == KEY_UP)
        {
            do { selected = (selected + REC_COUNT - 1) % REC_COUNT; }
            while (!RecEnabled(selected));
            need_redraw = True;
        }
        else if (k == KEY_DOWN)
        {
            do { selected = (selected + 1) % REC_COUNT; }
            while (!RecEnabled(selected));
            need_redraw = True;
        }
        else if (k == KEY_X)
        {
            Reboot();
        }
        else if (k == KEY_A)
        {
            if (selected == REC_BOOT)
            {
                if (g_launcher_ok) RunLauncher();
            }
            else if (selected == REC_BOOTSEL)
            {
                RebootToBootsel();
            }
            else if (selected == REC_RESET)
            {
                if (RConfirm("Reset settings?"))
                {
                    FlashErase(SETTINGS_ADDR - 0x10000000u, 4096u);
                    RMsg("Settings reset.");
                }
                need_redraw = True;
            }
            else if (selected == REC_WIPE)
            {
                if (RConfirm("Wipe boot flags?"))
                {
                    ClearBootFlags();
                    RMsg("Boot flags cleared.");
                }
                need_redraw = True;
            }
            else if (selected == REC_INFO)
            {
                RInfo(why);
                need_redraw = True;
            }
            else if (selected == REC_RESTART)
            {
                Reboot();
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

int main()
{
    Bool combo = (GPIO_In(BTN_UP_PIN) == 0 && GPIO_In(BTN_X_PIN) == 0);
    Bool launcher_ok = LauncherValid();
    Bool app_recovery = (WATCHDOG_SCRATCH[APP_SCRATCH_RECOVERY] == APP_RECOVERY_MAGIC);

    if (!combo && !app_recovery && launcher_ok)
        RunLauncher();

    // Entering the recovery menu is an explicit boot-to-menu path: clear all
    // boot flags (including the game auto-launch magic) so choosing "Boot
    // launcher" shows the menu instead of relaunching a game.
    ClearBootFlags();

    g_launcher_ok = launcher_ok;
    RecoveryMenu(combo ? "buttons held" : app_recovery ? "app request" : "invalid launcher");
    return 0;
}
