// FatFs disk I/O for the USB file manager.
//   drive 0 = SD card (PicoLibSDK SD sector API)
//   drive 1 = USB mass storage (AppUsbMsc*)

#include "include.h"
#include "ff.h"
#include "diskio.h"

#define DRV_SD  0
#define DRV_USB 1

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv == DRV_SD)
        return DiskValid() ? 0 : (STA_NOINIT | STA_NODISK);

    if (pdrv == DRV_USB)
        return AppUsbMscPresent() ? 0 : (STA_NOINIT | STA_NODISK);

    return STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv == DRV_SD)
    {
        SDInit();
        return DiskValid() ? 0 : (STA_NOINIT | STA_NODISK);
    }

    if (pdrv == DRV_USB)
        return AppUsbMscPresent() ? 0 : (STA_NOINIT | STA_NODISK);

    return STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE* buff, LBA_t sector, UINT count)
{
    if (!buff || count == 0) return RES_PARERR;

    if (pdrv == DRV_SD)
    {
        for (UINT i = 0; i < count; i++)
            if (!SDReadSect((u32)sector + i, buff + i * 512u)) return RES_ERROR;
        return RES_OK;
    }

    if (pdrv == DRV_USB)
        return (AppUsbMscRead((u32)sector, buff, count) == 0) ? RES_OK : RES_ERROR;

    return RES_PARERR;
}

DRESULT disk_write(BYTE pdrv, const BYTE* buff, LBA_t sector, UINT count)
{
    if (!buff || count == 0) return RES_PARERR;

    if (pdrv == DRV_SD)
    {
        for (UINT i = 0; i < count; i++)
            if (!SDWriteSect((u32)sector + i, buff + i * 512u)) return RES_ERROR;
        return RES_OK;
    }

    if (pdrv == DRV_USB)
        return (AppUsbMscWrite((u32)sector, buff, count) == 0) ? RES_OK : RES_ERROR;

    return RES_PARERR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void* buff)
{
    switch (cmd)
    {
    case CTRL_SYNC:
        return RES_OK;

    case GET_SECTOR_COUNT:
        if (!buff) return RES_PARERR;
        *(DWORD*)buff = (pdrv == DRV_SD) ? SDMediaSize() : AppUsbMscBlockCount();
        return RES_OK;

    case GET_SECTOR_SIZE:
        if (!buff) return RES_PARERR;
        *(WORD*)buff = 512;
        return RES_OK;

    case GET_BLOCK_SIZE:
        if (!buff) return RES_PARERR;
        *(DWORD*)buff = 1;
        return RES_OK;

    default:
        return RES_PARERR;
    }
}
