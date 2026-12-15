// ****************************************************************************
//
//                  PicoDeck — crash QR helpers
//
//   Builds a compact URL for https://pico.msuii.dev/crash?d=<base64url> from
//   a crash frame and draws the QR code directly on the ST7789 (works even
//   when the SD card is missing or the filesystem is unusable).
//
//   Payload format (little-endian, base64url without padding):
//     'L' launcher: version major/minor/patch, IRQ u16, then 11 u32:
//                   PC CFSR HFSR R0 R1 R2 R3 R12 LR xPSR SP
//     'W' WiFi:     stage u16
//
// ****************************************************************************

#ifndef _CRASHLOG_H
#define _CRASHLOG_H

#include "../include.h"

#ifdef __cplusplus
extern "C" {
#endif

// Build URLs. Return False if the buffer is too small.
Bool CrashQrLauncherUrl(const sFatalFrame* f, char* url, int max);
Bool CrashQrWifiUrl(u32 stage, char* url, int max);

// Encode text as a QR code and draw it centred with a white quiet zone.
// Uses direct SPI display writes (safe in a fault handler with IRQs off).
Bool CrashQrDraw(const char* text);

#ifdef __cplusplus
}
#endif

#endif // _CRASHLOG_H
