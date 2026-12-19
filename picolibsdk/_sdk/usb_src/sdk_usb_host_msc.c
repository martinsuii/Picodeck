// ****************************************************************************
//
//                         USB Mass Storage Class (host)
//
// ****************************************************************************
// Bulk-Only Transport + SCSI transparent command set, LUN 0 only.
// Based on TinyUSB's msc_host.c (MIT), adapted to PicoLibSDK's async host API.

#include "../../global.h"

#if USE_USB && USE_USB_HOST && USE_USB_HOST_MSC

#include "../usb_inc/sdk_usb_host.h"
#include "../usb_inc/sdk_usb_host_msc.h"

// ---------------------------------------------------------------------------
// Protocol structures
// ---------------------------------------------------------------------------

#define MSC_CBW_SIGNATURE 0x43425355u   // "USBC"
#define MSC_CSW_SIGNATURE 0x53425355u   // "USBS"
#define MSC_CBW_LEN 31
#define MSC_CSW_LEN 13

#define SCSI_CMD_TEST_UNIT_READY 0x00
#define SCSI_CMD_REQUEST_SENSE   0x03
#define SCSI_CMD_INQUIRY         0x12
#define SCSI_CMD_READ_CAPACITY10 0x25
#define SCSI_CMD_READ10          0x28
#define SCSI_CMD_WRITE10         0x2A

#define SCSI_DIR_IN  0x80u
#define SCSI_DIR_OUT 0x00u

#define MSC_MAX_XFER 0xFFFFu
#define MSC_MAX_BLOCKS 64u

typedef struct __attribute__((packed)) {
	u32 signature;
	u32 tag;
	u32 data_len;
	u8  flags;
	u8  lun;
	u8  cb_len;
	u8  cb[16];
} sMscCbw;

typedef struct __attribute__((packed)) {
	u32 signature;
	u32 tag;
	u32 residue;
	u8  status;
} sMscCsw;

typedef struct __attribute__((packed)) {
	u32 last_lba;
	u32 block_size;
} sMscCapacity;

// command stages
enum {
	MSC_IDLE = 0,
	MSC_CMD,
	MSC_DATA,
	MSC_STATUS,
};

// operation
enum {
	MSC_OP_NONE = 0,
	MSC_OP_TUR,
	MSC_OP_CAPACITY,
	MSC_OP_READ,
	MSC_OP_WRITE,
};

typedef struct {
	Bool used;
	Bool configured;
	Bool mounted;

	u8 dev_addr;
	u8 itf_num;
	u8 ep_in;
	u8 ep_out;

	u8 stage;
	u8 op;
	int error;

	u32 block_count;
	u32 block_size;

	sMscCbw cbw;
	sMscCsw csw;
	u8 cap_raw[8];

	void* buffer;
	u32 data_len;
} sMscDev;

static sMscDev MscDev[USE_USB_HOST_DEVNUM];

static sMscDev* MscGet(u8 dev_addr)
{
	if (dev_addr >= USE_USB_HOST_DEVNUM) return NULL;
	sMscDev* m = &MscDev[dev_addr];
	return m->used ? m : NULL;
}

static void MscSetError(sMscDev* m, int err)
{
	m->error = err;
	m->stage = MSC_IDLE;
	m->op = MSC_OP_NONE;
}

static void MscCbwInit(sMscDev* m, u8 lun)
{
	memset(&m->cbw, 0, sizeof(m->cbw));
	m->cbw.signature = MSC_CBW_SIGNATURE;
	m->cbw.tag = 0x54555342u; // "TUSB"
	m->cbw.lun = lun;
}

static Bool MscStart(sMscDev* m)
{
	if (!m->used || !m->configured) return False;
	if (m->stage != MSC_IDLE) return False;
	if (UsbHostIsBusy(m->dev_addr, m->ep_out)) return False;

	m->stage = MSC_CMD;
	m->error = 0;
	UsbHostXferStart(m->dev_addr, m->ep_out, (u8*)&m->cbw, sizeof(m->cbw), False);
	return True;
}

// ---------------------------------------------------------------------------
// Class driver
// ---------------------------------------------------------------------------

void MschInit(void)
{
	memset(MscDev, 0, sizeof(MscDev));
}

void MschTerm(void)
{
	memset(MscDev, 0, sizeof(MscDev));
}

u16 MschOpen(u8 dev_addr, const sUsbDescItf* itf, u16 max_len)
{
	if (MscGet(dev_addr) != NULL) return 0;
	if (dev_addr >= USE_USB_HOST_DEVNUM) return 0;

	// SCSI transparent command set, Bulk-Only Transport
	if (itf->itf_class != USB_CLASS_MSC) return 0;
	if ((itf->itf_subclass != 6) || (itf->itf_protocol != 0x50)) return 0;
	if (itf->num_ep < 2) return 0;

	u16 need = sizeof(sUsbDescItf) + 2 * sizeof(sUsbDescEp);
	if (need > max_len) return 0;

	const u8* p_desc = USB_DESC_NEXT(itf);
	u8 ep_out = 0;
	u8 ep_in = 0;
	u16 out_max = 0;
	u16 in_max = 0;

	if (!UsbHostOpenEpPair(dev_addr, p_desc, 2, &ep_out, &ep_in, &out_max, &in_max))
		return 0;

	sMscDev* m = &MscDev[dev_addr];
	memset(m, 0, sizeof(*m));
	m->used = True;
	m->dev_addr = dev_addr;
	m->itf_num = itf->itf_num;
	m->ep_in = ep_in;
	m->ep_out = ep_out;
	m->block_size = 512;

	return need;
}

Bool MschCfg(u8 dev_addr, u8 itf_num)
{
	sMscDev* m = MscGet(dev_addr);
	if (!m || (m->itf_num != itf_num)) return False;

	m->configured = True;

	// finish enumeration first, then probe capacity in the background
	UsbHostCfgComp(dev_addr, itf_num);
	MschRetry(dev_addr);
	return True;
}

void MschRetry(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	if (!m || !m->configured || m->mounted || (m->stage != MSC_IDLE)) return;

	// Spin-up sticks often fail READ CAPACITY until TEST UNIT READY succeeds.
	MscCbwInit(m, 0);
	m->cbw.data_len = 0;
	m->cbw.flags = SCSI_DIR_OUT;
	m->cbw.cb_len = 6;
	m->cbw.cb[0] = SCSI_CMD_TEST_UNIT_READY;
	m->buffer = NULL;
	m->data_len = 0;
	m->op = MSC_OP_TUR;
	if (!MscStart(m)) m->op = MSC_OP_NONE;
}

static void MscStartCapacity(sMscDev* m)
{
	MscCbwInit(m, 0);
	m->cbw.data_len = sizeof(m->cap_raw);
	m->cbw.flags = SCSI_DIR_IN;
	m->cbw.cb_len = 10;
	m->cbw.cb[0] = SCSI_CMD_READ_CAPACITY10;
	m->buffer = m->cap_raw;
	m->data_len = sizeof(m->cap_raw);
	m->op = MSC_OP_CAPACITY;
	if (!MscStart(m)) m->op = MSC_OP_NONE;
}

Bool MschComp(u8 dev_addr, u8 dev_epinx, u8 xres, u16 len)
{
	sMscDev* m = MscGet(dev_addr);
	if (!m) return False;

	if (xres != USB_XRES_OK)
	{
		MscSetError(m, -(int)(xres ? xres : 1));
		return True;
	}

	switch (m->stage)
	{
	case MSC_CMD:
		if (m->data_len != 0)
		{
			m->stage = MSC_DATA;
			u8 ep = (m->cbw.flags & SCSI_DIR_IN) ? m->ep_in : m->ep_out;
			UsbHostXferStart(dev_addr, ep, (u8*)m->buffer, (u16)m->data_len, False);
			break;
		}
		// fall through to status
	case MSC_DATA:
		m->stage = MSC_STATUS;
		UsbHostXferStart(dev_addr, m->ep_in, (u8*)&m->csw, sizeof(m->csw), False);
		break;

	case MSC_STATUS:
		{
			m->stage = MSC_IDLE;
			if ((m->csw.signature != MSC_CSW_SIGNATURE) || (m->csw.status != 0))
			{
				m->error = -2;
				m->op = MSC_OP_NONE;
				break;
			}

			if (m->op == MSC_OP_TUR)
			{
				MscStartCapacity(m);
				break;
			}

			if (m->op == MSC_OP_CAPACITY)
			{
				sMscCapacity* cap = (sMscCapacity*)m->cap_raw;
				u32 last = (cap->last_lba >> 24) | ((cap->last_lba >> 8) & 0xFF00u)
					| ((cap->last_lba << 8) & 0xFF0000u) | (cap->last_lba << 24);
				u32 bsz = (cap->block_size >> 24) | ((cap->block_size >> 8) & 0xFF00u)
					| ((cap->block_size << 8) & 0xFF0000u) | (cap->block_size << 24);
				if ((bsz != 512) && (bsz != 1024) && (bsz != 2048) && (bsz != 4096))
					bsz = 512;
				m->block_size = bsz;
				m->block_count = last + 1;
				m->mounted = True;
			}
			m->op = MSC_OP_NONE;
			break;
		}

	default:
		break;
	}

	(void)dev_epinx;
	(void)len;
	return True;
}

void MschClose(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	if (m) memset(m, 0, sizeof(*m));
}

Bool MschMounted(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	return m && m->mounted;
}

Bool MschBusy(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	return !m || (m->stage != MSC_IDLE);
}

u32 MschBlockCount(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	return m ? m->block_count : 0;
}

u32 MschBlockSize(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	return m ? m->block_size : 0;
}

int MschError(u8 dev_addr)
{
	sMscDev* m = MscGet(dev_addr);
	return m ? m->error : -1;
}

static Bool MscReadWrite(u8 dev_addr, u32 lba, u16 count, void* buf, Bool write)
{
	sMscDev* m = MscGet(dev_addr);
	if (!m || !m->mounted || (m->stage != MSC_IDLE)) return False;
	if ((count == 0) || (count > MSC_MAX_BLOCKS)) return False;
	if (UsbHostIsBusy(dev_addr, m->ep_out) || UsbHostIsBusy(dev_addr, m->ep_in)) return False;

	u32 bytes = (u32)count * m->block_size;
	if (bytes > MSC_MAX_XFER) return False;

	MscCbwInit(m, 0);
	m->cbw.data_len = bytes;
	m->cbw.flags = write ? SCSI_DIR_OUT : SCSI_DIR_IN;
	m->cbw.cb_len = 10;
	m->cbw.cb[0] = write ? SCSI_CMD_WRITE10 : SCSI_CMD_READ10;
	m->cbw.cb[2] = (u8)(lba >> 24);
	m->cbw.cb[3] = (u8)(lba >> 16);
	m->cbw.cb[4] = (u8)(lba >> 8);
	m->cbw.cb[5] = (u8)lba;
	m->cbw.cb[7] = (u8)(count >> 8);
	m->cbw.cb[8] = (u8)count;

	m->buffer = buf;
	m->data_len = bytes;
	m->op = write ? MSC_OP_WRITE : MSC_OP_READ;
	if (!MscStart(m)) { m->op = MSC_OP_NONE; return False; }
	return True;
}

Bool MschRead(u8 dev_addr, u32 lba, u16 count, void* buf)
{
	return MscReadWrite(dev_addr, lba, count, buf, False);
}

Bool MschWrite(u8 dev_addr, u32 lba, u16 count, const void* buf)
{
	return MscReadWrite(dev_addr, lba, count, (void*)buf, True);
}

#endif // USE_USB && USE_USB_HOST && USE_USB_HOST_MSC
