// ****************************************************************************
//
//                         USB Mass Storage Class (host)
//
// ****************************************************************************
// Based on TinyUSB's msc_host, adapted to PicoLibSDK's host API.
// Bulk-Only Transport, LUN 0 only, SCSI READ(10)/WRITE(10)/READ CAPACITY(10).

#if USE_USB && USE_USB_HOST && USE_USB_HOST_MSC

#ifndef _SDK_USB_MSCH_H
#define _SDK_USB_MSCH_H

#include "sdk_usb_def.h"

#ifdef __cplusplus
extern "C" {
#endif

// class driver callbacks (installed in UsbHostDrv[])
void MschInit(void);
void MschTerm(void);
u16  MschOpen(u8 dev_addr, const sUsbDescItf* itf, u16 max_len);
Bool MschCfg(u8 dev_addr, u8 itf_num);
Bool MschComp(u8 dev_addr, u8 dev_epinx, u8 xres, u16 len);
void MschClose(u8 dev_addr);

// state
Bool MschMounted(u8 dev_addr);
Bool MschBusy(u8 dev_addr);
u32  MschBlockCount(u8 dev_addr);
u32  MschBlockSize(u8 dev_addr);
int  MschError(u8 dev_addr);

// start a retry of READ CAPACITY when a device is configured but not mounted
void MschRetry(u8 dev_addr);

// block I/O. Buffer must stay valid until MschBusy() is false.
// Returns False if a command is already in progress or the device is not ready.
Bool MschRead(u8 dev_addr, u32 lba, u16 count, void* buf);
Bool MschWrite(u8 dev_addr, u32 lba, u16 count, const void* buf);

#ifdef __cplusplus
}
#endif

#endif // _SDK_USB_MSCH_H
#endif // USE_USB && USE_USB_HOST && USE_USB_HOST_MSC
