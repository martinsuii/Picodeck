// ****************************************************************************
//
//              PicoDeck — fatal BSOD screen
//
//   Full-screen BSOD with stop details. Replaces the SDK's printf-based
//   handler (which pulls in ~5 KB of formatting code). Called from the crt0
//   unhandled-IRQ path. Y shows a QR code with the crash report URL instead
//   of touching the SD card.
//
// ****************************************************************************

#include "../include.h"
#include "crashlog.h"

#define BSOD_BG   RGBTO16(96, 0, 0)
#define BSOD_HDR  RGBTO16(48, 0, 0)
#define BSOD_DIM  RGBTO16(255, 190, 190)

static void BsodFill(u16 bg)
{
    for (int y = 0; y < HEIGHT; y += FONTH)
        DispDrawTextRow("", 0, y, COL_WHITE, bg);
}

static void BsodRow(int y, const char* text, u16 col, u16 bg)
{
    DispDrawTextRow(text, 8, y, col, bg);
}

static void BsodHeader(const char* title)
{
    BsodFill(BSOD_BG);
    for (int y = 0; y < 16; y += FONTH)
        DispDrawTextRow("", 0, y, COL_WHITE, BSOD_HDR);

    BsodRow(0, title, COL_WHITE, BSOD_HDR);
    DispDrawTextRow(":(", WIDTH - 24, 0, COL_WHITE, BSOD_HDR);
}

// Direct GPIO: the SysTick key scan is dead in a fault handler.
static int BsodKey(void)
{
    if (GPIO_In(BTN_UP_PIN) == 0 && GPIO_In(BTN_X_PIN) == 0) return 3;
    if (GPIO_In(BTN_A_PIN) == 0) return 1;
    if (GPIO_In(BTN_X_PIN) == 0) return 2;
    if (GPIO_In(BTN_Y_PIN) == 0) return 4;
    return 0;
}

static __attribute__((noreturn)) void BsodReset(int mode)
{
    WATCHDOG_SCRATCH[0] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_EXIT] = 0;
    WATCHDOG_SCRATCH[APP_SCRATCH_RECOVERY] =
        (mode == 3) ? APP_RECOVERY_MAGIC : 0;

    __asm volatile ("cpsid i" ::: "memory");
    WatchdogSetup(0, False);
    while (1) {}
}

extern "C" void FatalErrorMsg(sFatalFrame* f)
{
    __asm volatile ("cpsid i" ::: "memory");

    SelFont8x8();
    DispBacklight(255);

    u32 irq = f ? (u32)f->irq : 0;
    u32 pc  = f ? f->pc : 0;
    u32 cfsr = *(volatile u32*)0xE000ED28u;
    u32 hfsr = *(volatile u32*)0xE000ED2Cu;

    char url[112];
    Bool have_url = CrashQrLauncherUrl(f, url, sizeof(url));
    Bool qr_mode = False;

    for (;;)
    {
        if (qr_mode)
        {
            BsodHeader("CRASH QR");
            if (!have_url || !CrashQrDraw(url))
                BsodRow(100, "Could not build QR code.", COL_WHITE, BSOD_BG);
            BsodRow(220, "Scan with phone  Y: back  A/X: restart",
                    COL_WHITE, BSOD_BG);
        }
        else
        {
            BsodHeader("LAUNCHER CRASH");

            BsodRow(24, "The launcher hit an unrecoverable error.",
                    COL_WHITE, BSOD_BG);
            BsodRow(40, "Your apps and settings are unchanged.",
                    BSOD_DIM, BSOD_BG);

            char buf[48];

            strcpy(buf, "IRQ ");
            DecHexNum(buf + 4, irq, 2);
            strcat(buf, "   PC ");
            DecHexNum(buf + StrLen(buf), pc, 8);
            BsodRow(64, buf, COL_WHITE, BSOD_BG);

            strcpy(buf, "CFSR ");
            DecHexNum(buf + 5, cfsr, 8);
            BsodRow(80, buf, BSOD_DIM, BSOD_BG);

            strcpy(buf, "HFSR ");
            DecHexNum(buf + 5, hfsr, 8);
            BsodRow(96, buf, BSOD_DIM, BSOD_BG);

            BsodRow(128, "A / X: restart", COL_WHITE, BSOD_BG);
            BsodRow(144, "UP+X: recovery", COL_WHITE, BSOD_BG);
            BsodRow(160, "Y: crash QR code", COL_WHITE, BSOD_BG);
            BsodRow(208, "Press RESET if buttons do nothing", BSOD_DIM, BSOD_BG);
        }

        for (;;)
        {
            int k = BsodKey();
            if (k == 3) BsodReset(3);
            if (k == 1 || k == 2) BsodReset(0);
            if (k == 4) { qr_mode = !qr_mode; break; }
            WaitMs(30);
        }
    }
}
