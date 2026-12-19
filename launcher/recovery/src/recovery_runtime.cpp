// ****************************************************************************
//
//              PicoDeck recovery — minimal runtime startup
//
//   Mirrors the PicoLibSDK runtime init but only brings up what the recovery
//   console uses: clocks, SysTick (key scan), ST7789 display and keys.
//
// ****************************************************************************

#include "../include.h"

extern "C" {

u32 __attribute__((section(".ram_vector_table")))
    __attribute__((aligned(256))) RamVectorTable[VECTOR_TABLE_SIZE];

void RuntimeInit()
{
    ResetPeripheryOnMask(RESET_ALLBITS & ~(BIT(RESET_IO_QSPI) | BIT(RESET_PADS_QSPI) |
        BIT(RESET_PLL_USB) | BIT(RESET_PLL_SYS) | BIT(RESET_USBCTRL) | BIT(RESET_SYSCFG)));
    ResetPeripheryOffWaitMask(RESET_ALLBITS & ~(BIT(RESET_ADC) | BIT(RESET_RTC) |
        BIT(RESET_SPI0) | BIT(RESET_SPI1) | BIT(RESET_UART0) | BIT(RESET_UART1) |
        BIT(RESET_USBCTRL)));

    RomFncInit();
    NVIC_IRQPrioDef();
    ClockInit();
    ResetPeripheryOffWaitMask(RESET_ALLBITS);

    memcpy(RamVectorTable, (u32*)GetVTOR(), sizeof(RamVectorTable));
    SetVTOR((irq_handler_t*)RamVectorTable);

    SysTickInit();
    DispInit(DISP_ROT);
    KeyInit();
}

void RuntimeTerm()
{
    DispTerm();
    KeyTerm();
    SysTickTerm();
}

}
