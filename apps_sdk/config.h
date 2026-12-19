// ****************************************************************************
//
//                 PicoPad custom app — PicoLibSDK configuration
//
//   Built-in tools' SDK features are enabled here. The battery ADC is still
//   off-limits because GP29 is the WiFi radio's SPI clock while the module
//   runs; use AppBatteryMv() for the cached launcher reading. App runtime
//   still skips DeviceInit() to avoid reconfiguring the radio.
//
// ****************************************************************************

#ifndef _CONFIG_H
#define _CONFIG_H

// 8x8 system font, matching the launcher UI and stripping FontBold8x16.
#define FONT                FontBold8x8
#define FONTH               8

// Same generic peripherals the built-in apps use. Apps call the matching
// Init function themselves (PWMSndInit, RtcInit, UsbDevInit via AppUsbInit).
#define USE_PWMSND          1
#define USE_RAND            1
#define USE_RTC             1
#define USE_CALENDAR        1
#define USE_CALENDAR64      1

// USB device stack. AppUsbInit() is gated by APP_PERM_USB. The CDC and HID
// class drivers are compiled in (same as the built-in tools); descriptors are
// still the app's responsibility.
#define USE_USB             1
#define USE_USB_DEV         1
#define USE_USB_DEV_CDC     1
#define USE_USB_DEV_HID     2

// USB host + Mass Storage Class. Used by the USB file manager; an app switches
// the port from device to host with AppUsbHostInit().
#define USE_USB_HOST        1
#define USE_USB_HOST_MSC    1
#define USE_RING            1

// Use our compact fatal handler (app_api.c) instead of the SDK printf one.
#define USE_FATALERROR      0

#include CONFIG_DEF_H        // default configuration

#endif // _CONFIG_H
