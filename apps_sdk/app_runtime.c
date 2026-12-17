// ****************************************************************************
//
//                PicoPad custom app — radio-safe runtime init
//
//   The stock PicoLibSDK RuntimeInit() resets every peripheral and DeviceInit()
//   calls BatInit(), which reconfigures GP29. On a Pico W GP29 is the CYW43
//   SPI clock, so either one would kill the native WiFi module running on
//   core 1. This replacement initializes only what an app needs.
//
// ****************************************************************************

#include "include.h"

extern void (*__init_array_start)();
extern void (*__init_array_end)();

// The app starts after the launcher has already configured the clocks. Do not
// call ClockInit() here (it resets/reconfigures peripherals and would disturb
// the WiFi module on core 1), but the app's freshly zeroed BSS leaves
// CurrentFreq[] empty. Clock-dependent SDK helpers (UART, I2C, SPI, PWM)
// divide by CurrentFreq entries, so seed the same PicoDeck clock tree the
// launcher uses. UART in particular would otherwise run at ~3 Mbaud instead
// of 115200.
static void SeedCurrentFreq(void)
{
    CurrentFreq[CLK_ROSC] = ROSC_MHZ * MHZ;
    CurrentFreq[CLK_XOSC] = XOSC_MHZ * MHZ;
    CurrentFreq[CLK_PLL_SYS] = PLL_KHZ * 1000u;
#if RP2040
    CurrentFreq[CLK_PLL_USB] = 2u * 48u * MHZ;
#else
    CurrentFreq[CLK_PLL_USB] = 3u * 48u * MHZ;
#endif
    CurrentFreq[CLK_REF] = CurrentFreq[CLK_XOSC];
    CurrentFreq[CLK_SYS] = CurrentFreq[CLK_PLL_SYS];
    // ClockInit() routes CLK_PERI directly from PLL_USB (undivided): 96 MHz
    // on RP2040, not 48 MHz. USB/ADC are divided down to 48 MHz separately.
    CurrentFreq[CLK_PERI] = CurrentFreq[CLK_PLL_USB];
    CurrentFreq[CLK_USB] = 48u * MHZ;
    CurrentFreq[CLK_ADC] = 48u * MHZ;
#if RP2040
    CurrentFreq[CLK_RTC] = 46875u;
#endif
}

// PicoLibSDK's SetHandler() writes into the current vector table. VTOR starts
// out pointing at our flash table, and a store to XIP flash bus-faults. Keep
// a RAM copy like the stock RuntimeInit does, so SysTick/Key/SD handlers can
// be installed safely.
u32 __attribute__((section(".ram_vector_table")))
    __attribute__((aligned(256))) RamVectorTable[VECTOR_TABLE_SIZE];

void RuntimeInit(void)
{
    // ROM helpers first (the SDK's memcpy/memset wrappers need them).
    RomFncInit();

    // Move the vector table to RAM and point VTOR at it. Must happen before
    // SysTickInit / AlarmInit / KeyInit / SDInit, all of which may install
    // handlers through SetHandler().
    memcpy(RamVectorTable, (u32*)GetVTOR(), sizeof(RamVectorTable));
    SetVTOR((irq_handler_t*)RamVectorTable);
    NVIC_IRQPrioDef();

    // Seed the clock-frequency table in our BSS (no hardware changes).
    // Must happen before any driver computes baud/frequency.
    SeedCurrentFreq();

    // Core 0 services. Do NOT touch the other peripherals: PIO0/SPI are
    // shared with the WiFi module's core-1 loop.
    SysTickInit();
    AlarmInit();
    MemInit();

    for (void (**p)() = &__init_array_start; p < &__init_array_end; p++)
        (*p)();

    // Display / keys / SD (all already wired up by the launcher; re-init the
    // driver state that lives in our freshly zeroed BSS).
    // The launcher already initialised the display hardware (SPI/ST7789/
    // backlight). Re-running DispInit here resets SPI and was the source of
    // the app RuntimeInit hard fault. Only restore the driver state that
    // lives in our zeroed BSS.
    DispBacklight(255);
    SelFont8x8();
    DispDirtyAll();
    KeyInit();
    SDInit();
    DiskAutoMount();
}

// Some SDK code may reference this. Apps are expected to use AppExit().
void RuntimeTerm(void) {}

void _exit(int status)
{
    (void)status;
    AppExit();
}

void exit(int status)
{
    _exit(status);
}

int main(void)
{
    AppMain();
    AppExit();
    return 0;
}
