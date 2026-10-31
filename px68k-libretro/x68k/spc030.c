/*
 * X68030 internal SCSI (MB89352 SPC @ $E96020) + virtual SCSI hard disks.
 *
 * Register/interrupt semantics follow MAME's mb87030.cpp (mb89352_device),
 * collapsed to a synchronous model: the target responds instantly, so REQ/ACK
 * handshakes complete inside each register access instead of on a timer.
 *
 * Disk backend: raw .HDS images (X68SCSI1 header in LBA0, flat 512-byte
 * sectors) served from Config.HDImage[id] for SCSI IDs 0-7.  The X68030
 * internal SPC has an always-enabled level-1 interrupt with fixed vector $6c;
 * it is distinct from the IOC-controlled SASI/HDC interrupt.
 */

#include "common.h"
#include "../libretro/dosio.h"
#include "prop.h"
#include "ioc.h"
#include "irqh.h"
#include "spc030.h"
#include <stdlib.h>
#include <string.h>

#ifdef __LIBRETRO__
#include <libretro.h>
extern retro_log_printf_t log_cb;
#endif

#define SPC030_BASE 0x00e96020u

/* Register indexes (offset/2 from base; registers live on odd addresses). */
#define SPC_REG_BDID 0
#define SPC_REG_SCTL 1
#define SPC_REG_SCMD 2
#define SPC_REG_INTS 4
#define SPC_REG_PSNS 5	/* write = SDGC */
#define SPC_REG_SSTS 6
#define SPC_REG_SERR 7
#define SPC_REG_PCTL 8
#define SPC_REG_MBC  9
#define SPC_REG_DREG 10
#define SPC_REG_TEMP 11
#define SPC_REG_TCH  12
#define SPC_REG_TCM  13
#define SPC_REG_TCL  14

/* SCTL */
#define SCTL_INT_ENABLE        0x01
#define SCTL_RESET_AND_DISABLE 0x80

/* SCMD */
#define SCMD_TERM_MODE     0x01
#define SCMD_PRG_XFER      0x04
#define SCMD_RST_OUT       0x10
#define SCMD_CMD_MASK      0xe0
#define SCMD_CMD_BUS_RELEASE   0x00
#define SCMD_CMD_SELECT        0x20
#define SCMD_CMD_RESET_ATN     0x40
#define SCMD_CMD_SET_ATN       0x60
#define SCMD_CMD_TRANSFER      0x80
#define SCMD_CMD_TRANSFER_PAUSE 0xa0
#define SCMD_CMD_RESET_ACK_REQ 0xc0
#define SCMD_CMD_SET_ACK_REQ   0xe0

/* INTS */
#define INTS_RESET_CONDITION  0x01
#define INTS_SPC_HARD_ERR     0x02
#define INTS_SPC_TIMEOUT      0x04
#define INTS_SERVICE_REQUIRED 0x08
#define INTS_COMMAND_COMPLETE 0x10
#define INTS_DISCONNECTED     0x20

/* PSNS */
#define PSNS_IO  0x01
#define PSNS_CD  0x02
#define PSNS_MSG 0x04
#define PSNS_BSY 0x08
#define PSNS_SEL 0x10
#define PSNS_ATN 0x20
#define PSNS_ACK 0x40
#define PSNS_REQ 0x80

/* SSTS */
#define SSTS_DREQ_EMPTY       0x01
#define SSTS_DREQ_FULL        0x02
#define SSTS_TC_ZERO          0x04
#define SSTS_XFER_IN_PROGRESS 0x10
#define SSTS_SPC_BUSY         0x20
#define SSTS_INIT_CONNECTED   0x80

/* SERR / SDGC (MB89351/2 interrupt-driven program transfer) */
#define SERR_XFER_OUT    0x20
#define SDGC_XFER_ENABLE 0x20

/* PCTL */
#define PCTL_PHASE_MASK   0x07
#define PCTL_BUS_FREE_IE  0x80

/* SCSI bus phases as MSG/CD/IO bits. */
#define PHASE_DATA_OUT 0x00
#define PHASE_DATA_IN  0x01
#define PHASE_COMMAND  0x02
#define PHASE_STATUS   0x03
#define PHASE_MSG_OUT  0x06
#define PHASE_MSG_IN   0x07

#define SPC030_SECTOR_SIZE 512u
#define SPC030_MAX_XFER    0x1000000u	/* 16MB clamp for a single command */

static const uint8_t spc_cdb_len[8] = { 6, 10, 10, 6, 16, 12, 6, 6 };

/* ---- virtual SCSI target (direct-access device on Config.HDImage[id]) ---- */

static struct {
	int connected;		/* BSY: a target is connected to the initiator */
	int id;			/* selected SCSI ID */
	int phase;		/* current bus phase while connected */
	int req;		/* target asserts REQ (byte ready / byte wanted) */
	int disc_after_ack;	/* disconnect once the last MSG IN byte is acked */

	uint8_t cdb[16];
	int cdb_len;
	int cdb_pos;

	uint8_t *buf;		/* data phase buffer (grown on demand) */
	uint32_t buf_size;
	uint32_t buf_len;	/* valid bytes (in) / expected bytes (out) */
	uint32_t buf_pos;

	uint8_t status;
	uint8_t message;
	uint8_t sense[18];

	/* pending disk write (executed when data-out completes) */
	int write_pending;
	uint32_t write_lba;
	uint32_t write_bytes;
} tgt;

/* ---- SPC (initiator side) registers ---- */

static struct {
	uint8_t bdid;		/* own SCSI ID (0-7) */
	uint8_t sctl;
	uint8_t scmd;
	uint8_t ints;
	uint8_t sdgc;
	uint8_t serr;
	uint8_t pctl;
	uint8_t dreg;
	uint8_t temp;
	uint32_t tc;

	int xfer_active;	/* Transfer command in progress */
	int xfer_dma;		/* 0 = program transfer, 1 = DMA/manual */
	int ack;		/* initiator ACK (manual Set/Reset ACK) */
	int sel_failed;		/* selection timed out; SSTS keeps INIT_CONNECTED
				 * until the CPU clears INTS_SPC_TIMEOUT (real chip
				 * stays on the bus until the command is aborted) */
	int irq_line;
} spc;

static int spc030_ready;

#ifdef __LIBRETRO__
static unsigned spc030_log_errs;
#endif

int SPC030_IsActive(void)
{
	return (Config.XVIMode & 3) == 3;
}

/* ---------------------------------------------------------------- disk I/O */

static int spc030_hd_present(int id)
{
	if (id < 0 || id > 7)
		return 0;
	return Config.HDImage[id][0] != '\0';
}

static uint32_t spc030_hd_blocks(int id)
{
	void *fp;
	int32_t sz;

	if (!spc030_hd_present(id))
		return 0;
	fp = file_open(Config.HDImage[id]);
	if (!fp)
		return 0;
	sz = file_seek(fp, 0, FSEEK_END);
	file_close(fp);
	if (sz <= 0)
		return 0;
	return (uint32_t)sz / SPC030_SECTOR_SIZE;
}

static int spc030_hd_read(int id, uint32_t lba, uint8_t *buf, uint32_t nbytes)
{
	void *fp;
	int32_t off = (int32_t)(lba * SPC030_SECTOR_SIZE);
	size_t n;

	if (!spc030_hd_present(id))
		return -1;
	fp = file_open(Config.HDImage[id]);
	if (!fp)
		return -1;
	if (file_seek(fp, off, FSEEK_SET) != off)
	{
		file_close(fp);
		return -1;
	}
	n = file_lread(fp, buf, (size_t)nbytes);
	file_close(fp);
	if (n < nbytes)
	{
		/* Allow short reads at end of image: zero-fill the tail. */
		memset(buf + n, 0, nbytes - n);
	}
	return 0;
}

static int spc030_hd_write(int id, uint32_t lba, const uint8_t *buf, uint32_t nbytes)
{
	void *fp;
	int32_t off = (int32_t)(lba * SPC030_SECTOR_SIZE);
	size_t n;

	if (!spc030_hd_present(id))
		return -1;
	fp = file_open(Config.HDImage[id]);
	if (!fp)
		return -1;
	if (file_seek(fp, off, FSEEK_SET) != off)
	{
		file_close(fp);
		return -1;
	}
	n = file_lwrite(fp, (void *)buf, (size_t)nbytes);
	file_close(fp);
	return (n == nbytes) ? 0 : -1;
}

/* ------------------------------------------------------------ target logic */

static int spc030_buf_reserve(uint32_t size)
{
	uint8_t *p;

	if (size <= tgt.buf_size)
		return 0;
	p = (uint8_t *)realloc(tgt.buf, size);
	if (!p)
		return -1;
	tgt.buf = p;
	tgt.buf_size = size;
	return 0;
}

static void spc030_set_sense(uint8_t key, uint8_t asc)
{
	memset(tgt.sense, 0, sizeof(tgt.sense));
	tgt.sense[0] = 0x70;	/* current error, fixed format */
	tgt.sense[2] = key;
	tgt.sense[7] = 10;	/* additional sense length */
	tgt.sense[12] = asc;
}

static void spc030_check_condition(uint8_t key, uint8_t asc)
{
	tgt.status = 0x02;
	spc030_set_sense(key, asc);
}

static void spc030_enter_status_phase(void)
{
	tgt.phase = PHASE_STATUS;
	spc.temp = tgt.status;
	tgt.req = 1;
}

static void spc030_enter_data_in(uint32_t len)
{
	tgt.buf_len = len;
	tgt.buf_pos = 0;
	tgt.phase = PHASE_DATA_IN;
	tgt.req = 1;
}

static void spc030_enter_data_out(uint32_t len)
{
	tgt.buf_len = len;
	tgt.buf_pos = 0;
	tgt.phase = PHASE_DATA_OUT;
	tgt.req = 1;
}

static void spc030_exec_cmd(void)
{
	const uint8_t *cdb = tgt.cdb;
	int lun = (cdb[1] >> 5) & 7;
	uint32_t lba, blocks, bytes;

	tgt.status = 0x00;
	tgt.message = 0x00;
	tgt.write_pending = 0;

	if (lun != 0 && cdb[0] != 0x12 && cdb[0] != 0x03)
	{
		spc030_check_condition(0x05, 0x25);	/* LUN not supported */
		spc030_enter_status_phase();
		return;
	}

	switch (cdb[0])
	{
	case 0x00:	/* TEST UNIT READY */
	case 0x01:	/* REZERO UNIT */
	case 0x0b:	/* SEEK(6) */
	case 0x1b:	/* START STOP UNIT */
	case 0x1e:	/* PREVENT/ALLOW MEDIUM REMOVAL */
	case 0x2f:	/* VERIFY(10) (no data compare) */
	case 0x35:	/* SYNCHRONIZE CACHE */
		spc030_enter_status_phase();
		break;

	case 0x03:	/* REQUEST SENSE */
		{
			uint32_t n = cdb[4];
			if (n == 0)
				n = 4;
			if (n > sizeof(tgt.sense))
				n = sizeof(tgt.sense);
			if (spc030_buf_reserve(n))
			{
				spc030_check_condition(0x04, 0x00);
				spc030_enter_status_phase();
				break;
			}
			memcpy(tgt.buf, tgt.sense, n);
			memset(tgt.sense, 0, sizeof(tgt.sense));
			spc030_enter_data_in(n);
		}
		break;

	case 0x04:	/* FORMAT UNIT */
		/* Some formatters send a parameter list; accept it as data-out. */
		if (cdb[1] & 0x10)
		{
			bytes = ((uint32_t)cdb[3] << 8) | cdb[4];
			if (bytes && spc030_buf_reserve(bytes) == 0)
			{
				spc030_enter_data_out(bytes);
				break;
			}
		}
		spc030_enter_status_phase();
		break;

	case 0x08:	/* READ(6) */
	case 0x28:	/* READ(10) */
		if (cdb[0] == 0x08)
		{
			lba = (((uint32_t)cdb[1] & 0x1f) << 16) |
			      ((uint32_t)cdb[2] << 8) | cdb[3];
			blocks = cdb[4] ? cdb[4] : 256;
		}
		else
		{
			lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) |
			      ((uint32_t)cdb[4] << 8) | cdb[5];
			blocks = ((uint32_t)cdb[7] << 8) | cdb[8];
			if (blocks == 0)
			{
				spc030_enter_status_phase();
				break;
			}
		}
		bytes = blocks * SPC030_SECTOR_SIZE;
		if (bytes > SPC030_MAX_XFER || spc030_buf_reserve(bytes))
		{
			spc030_check_condition(0x05, 0x24);	/* invalid field in CDB */
			spc030_enter_status_phase();
			break;
		}
		if (spc030_hd_read(tgt.id, lba, tgt.buf, bytes))
		{
			spc030_check_condition(0x03, 0x11);	/* unrecovered read error */
			spc030_enter_status_phase();
			break;
		}
		spc030_enter_data_in(bytes);
		break;

	case 0x0a:	/* WRITE(6) */
	case 0x2a:	/* WRITE(10) */
		if (cdb[0] == 0x0a)
		{
			lba = (((uint32_t)cdb[1] & 0x1f) << 16) |
			      ((uint32_t)cdb[2] << 8) | cdb[3];
			blocks = cdb[4] ? cdb[4] : 256;
		}
		else
		{
			lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) |
			      ((uint32_t)cdb[4] << 8) | cdb[5];
			blocks = ((uint32_t)cdb[7] << 8) | cdb[8];
			if (blocks == 0)
			{
				spc030_enter_status_phase();
				break;
			}
		}
		bytes = blocks * SPC030_SECTOR_SIZE;
		if (bytes > SPC030_MAX_XFER || spc030_buf_reserve(bytes))
		{
			spc030_check_condition(0x05, 0x24);
			spc030_enter_status_phase();
			break;
		}
		tgt.write_pending = 1;
		tgt.write_lba = lba;
		tgt.write_bytes = bytes;
		spc030_enter_data_out(bytes);
		break;

	case 0x12:	/* INQUIRY */
		{
			uint32_t n = cdb[4];
			if (n == 0)
				n = 36;
			if (n > 56)
				n = 56;
			if (spc030_buf_reserve(56))
			{
				spc030_check_condition(0x04, 0x00);
				spc030_enter_status_phase();
				break;
			}
			memset(tgt.buf, 0, 56);
			tgt.buf[0] = (lun == 0) ? 0x00 : 0x7f;	/* direct access */
			tgt.buf[1] = 0x00;			/* not removable */
			tgt.buf[2] = 0x01;			/* SCSI-1/CCS */
			tgt.buf[3] = 0x01;			/* CCS response format */
			tgt.buf[4] = 51;			/* additional length */
			memset(tgt.buf + 8, ' ', 28);
			memcpy(tgt.buf + 8, "PX68K", 5);
			memcpy(tgt.buf + 16, "SCSI HD IMAGE", 13);
			memcpy(tgt.buf + 32, "1.0", 3);
			spc030_enter_data_in(n);
		}
		break;

	case 0x15:	/* MODE SELECT(6): swallow the parameter list */
		bytes = cdb[4];
		if (bytes && spc030_buf_reserve(bytes) == 0)
			spc030_enter_data_out(bytes);
		else
			spc030_enter_status_phase();
		break;

	case 0x1a:	/* MODE SENSE(6) */
		{
			uint32_t n = cdb[4];
			uint32_t blocks_total = spc030_hd_blocks(tgt.id);
			uint32_t pos = 0;

			if (spc030_buf_reserve(32))
			{
				spc030_check_condition(0x04, 0x00);
				spc030_enter_status_phase();
				break;
			}
			memset(tgt.buf, 0, 32);
			pos = 4;
			if ((cdb[1] & 0x08) == 0)
			{
				/* block descriptor */
				tgt.buf[3] = 8;
				tgt.buf[pos++] = 0x00;
				tgt.buf[pos++] = (uint8_t)(blocks_total >> 16);
				tgt.buf[pos++] = (uint8_t)(blocks_total >> 8);
				tgt.buf[pos++] = (uint8_t)blocks_total;
				tgt.buf[pos++] = 0x00;
				tgt.buf[pos++] = (uint8_t)(SPC030_SECTOR_SIZE >> 16);
				tgt.buf[pos++] = (uint8_t)(SPC030_SECTOR_SIZE >> 8);
				tgt.buf[pos++] = (uint8_t)SPC030_SECTOR_SIZE;
			}
			tgt.buf[0] = (uint8_t)(pos - 1);	/* mode data length */
			if (n == 0)
				n = 4;
			if (n > pos)
				n = pos;
			spc030_enter_data_in(n);
		}
		break;

	case 0x25:	/* READ CAPACITY */
		{
			uint32_t blocks_total = spc030_hd_blocks(tgt.id);
			uint32_t last = blocks_total ? blocks_total - 1 : 0;

			if (spc030_buf_reserve(8))
			{
				spc030_check_condition(0x04, 0x00);
				spc030_enter_status_phase();
				break;
			}
			tgt.buf[0] = (uint8_t)(last >> 24);
			tgt.buf[1] = (uint8_t)(last >> 16);
			tgt.buf[2] = (uint8_t)(last >> 8);
			tgt.buf[3] = (uint8_t)last;
			tgt.buf[4] = 0;
			tgt.buf[5] = (uint8_t)(SPC030_SECTOR_SIZE >> 16);
			tgt.buf[6] = (uint8_t)(SPC030_SECTOR_SIZE >> 8);
			tgt.buf[7] = (uint8_t)SPC030_SECTOR_SIZE;
			spc030_enter_data_in(8);
		}
		break;

	default:
#ifdef __LIBRETRO__
		if (log_cb && spc030_log_errs < 16)
		{
			spc030_log_errs++;
			log_cb(RETRO_LOG_WARN,
			       "[PX68K] SPC030: unsupported CDB 0x%02x\n", cdb[0]);
		}
#endif
		spc030_check_condition(0x05, 0x20);	/* invalid command op code */
		spc030_enter_status_phase();
		break;
	}
}

static void spc030_finish_data_out(void)
{
	if (tgt.write_pending)
	{
		tgt.write_pending = 0;
		if (spc030_hd_write(tgt.id, tgt.write_lba, tgt.buf, tgt.write_bytes))
			spc030_check_condition(0x03, 0x0c);	/* write error */
	}
	spc030_enter_status_phase();
}

static void spc030_bus_free(void);

/*
 * Feed one byte from the initiator to the target (OUT phases).
 * Returns 0 on success, -1 if the target is not requesting a byte.
 */
static int spc030_target_put_byte(uint8_t data)
{
	if (!tgt.connected || !tgt.req)
		return -1;

	switch (tgt.phase)
	{
	case PHASE_COMMAND:
		if (tgt.cdb_pos < (int)sizeof(tgt.cdb))
			tgt.cdb[tgt.cdb_pos++] = data;
		if (tgt.cdb_pos == 1)
			tgt.cdb_len = spc_cdb_len[(tgt.cdb[0] >> 5) & 7];
		if (tgt.cdb_pos >= tgt.cdb_len)
			spc030_exec_cmd();
		return 0;

	case PHASE_DATA_OUT:
		if (tgt.buf_pos < tgt.buf_len)
			tgt.buf[tgt.buf_pos++] = data;
		if (tgt.buf_pos >= tgt.buf_len)
			spc030_finish_data_out();
		return 0;

	case PHASE_MSG_OUT:
		/* IDENTIFY and friends: acknowledge and move to command phase. */
		tgt.phase = PHASE_COMMAND;
		tgt.cdb_pos = 0;
		tgt.cdb_len = 0;
		return 0;

	default:
		return -1;
	}
}

/*
 * Fetch one byte from the target (IN phases) and advance its state.
 * Returns -1 if no byte is available.
 */
static int spc030_target_get_byte(uint8_t *out)
{
	if (!tgt.connected || !tgt.req)
		return -1;

	switch (tgt.phase)
	{
	case PHASE_DATA_IN:
		if (tgt.buf_pos < tgt.buf_len)
		{
			*out = tgt.buf[tgt.buf_pos++];
			if (tgt.buf_pos >= tgt.buf_len)
				spc030_enter_status_phase();
			return 0;
		}
		return -1;

	case PHASE_STATUS:
		*out = tgt.status;
		tgt.phase = PHASE_MSG_IN;
		spc.temp = tgt.message;
		tgt.req = 1;
		return 0;

	case PHASE_MSG_IN:
		*out = tgt.message;
		/* Bus goes free after the message is acknowledged. */
		tgt.disc_after_ack = 1;
		tgt.req = 0;
		return 0;

	default:
		return -1;
	}
}

static int spc030_phase_is_in(int phase)
{
	return (phase & PSNS_IO) != 0;
}

/* --------------------------------------------------------------- SPC logic */

static uint32_t FASTCALL SPC030_IntCB(uint8_t irq)
{
	IRQH_IRQCallBack(irq);
	if (irq == 1)
		return 0x6c;
	return 0xffffffff;
}

static void spc030_update_irq(void)
{
	int line = (spc.sctl & SCTL_INT_ENABLE) &&
	           (spc.ints || (spc.serr & SERR_XFER_OUT));

	if (line && !spc.irq_line)
	{
		spc.irq_line = 1;
		IRQH_Int(1, &SPC030_IntCB);
	}
	else if (!line && spc.irq_line)
	{
		spc.irq_line = 0;
	}
}

static void spc030_bus_free(void)
{
	tgt.connected = 0;
	tgt.req = 0;
	tgt.disc_after_ack = 0;
	spc.ack = 0;
	spc.xfer_active = 0;
	spc.sel_failed = 0;
}

/*
 * MAME's scsi_disconnect assigns INTS; we OR so a Command Complete raised in
 * the same synchronous step (final MSG IN byte) is not lost before the CPU
 * reads INTS.
 */
static void spc030_disconnect(void)
{
	spc030_bus_free();
	spc.ints |= INTS_DISCONNECTED;
	spc030_update_irq();
}

static void spc030_command_complete(void)
{
	spc.ints |= INTS_COMMAND_COMPLETE;
	spc.xfer_active = 0;
	spc030_update_irq();
}

static void spc030_service_required(void)
{
	spc.ints |= INTS_SERVICE_REQUIRED;
	spc.xfer_active = 0;
	spc030_update_irq();
}

/* Number of bytes immediately available/acceptable in the current phase. */
static uint32_t spc030_target_avail(void)
{
	if (!tgt.connected || !tgt.req)
		return 0;
	switch (tgt.phase)
	{
	case PHASE_DATA_IN:
		return tgt.buf_len - tgt.buf_pos;
	case PHASE_STATUS:
	case PHASE_MSG_IN:
		return 1;
	default:
		return 0;
	}
}

/* Handle bus-free after the final MSG IN byte handshake completes. */
static void spc030_ack_released(void)
{
	if (tgt.disc_after_ack)
	{
		int ie = (spc.pctl & PCTL_BUS_FREE_IE) != 0;

		spc030_bus_free();
		if (ie)
			spc030_disconnect();
		else
			spc030_update_irq();
	}
}

/*
 * One byte moved through DREG while a Transfer command is active.
 * Applies MAME's completion rules: TC==0 -> Command Complete; target phase
 * departing from PCTL's phase with TC left -> Service Required.
 */
static void spc030_xfer_byte_done(void)
{
	if (spc.tc)
		spc.tc--;

	if (spc.tc == 0)
	{
		spc030_command_complete();
		/* Program/DMA transfer auto-releases ACK; MSG IN may disconnect. */
		spc030_ack_released();
		return;
	}

	if (tgt.connected &&
	    (!tgt.req || (tgt.phase != (spc.pctl & PCTL_PHASE_MASK))))
		spc030_service_required();
}

static void spc030_start_transfer(void)
{
	if (!tgt.connected)
		return;

	spc.xfer_dma = !(spc.scmd & SCMD_PRG_XFER);
	spc.xfer_active = 1;

	/* Phase mismatch right at transfer start. */
	if (!tgt.req || tgt.phase != (spc.pctl & PCTL_PHASE_MASK))
	{
		spc030_service_required();
		return;
	}

	/* Zero-length transfer only verifies the phase. */
	if (spc.tc == 0 && !(spc.scmd & SCMD_TERM_MODE))
	{
		spc030_command_complete();
		return;
	}
}

/*
 * Selection of an absent target.  The real chip drives the bus (SSTS shows
 * INIT_CONNECTED) while TC counts the timeout down to zero, then raises
 * INTS_SPC_TIMEOUT; it stays connected until the CPU clears the TIMEOUT bit.
 * scsiinrom's S_SELECT loops on SSTS bit7 before it even looks at INTS, so
 * all three pieces (TC=0, TIMEOUT, lingering INIT_CONNECTED) are required.
 */
static void spc030_select_timeout(void)
{
	spc.tc = 0;
	spc.sel_failed = 1;
	spc.ints |= INTS_SPC_TIMEOUT;
	spc030_update_irq();
}

static void spc030_select(void)
{
	uint8_t sel = spc.temp & (uint8_t)~(1u << (spc.bdid & 7));
	int id = 0;

	spc.sel_failed = 0;
	if (!sel)
	{
		spc030_select_timeout();
		return;
	}
	while (id < 8 && ((sel >> id) & 1) == 0)
		id++;

	if (id >= 8 || !spc030_hd_present(id))
	{
		spc030_select_timeout();
		return;
	}

	memset(&tgt.cdb, 0, sizeof(tgt.cdb));
	tgt.connected = 1;
	tgt.id = id;
	tgt.cdb_pos = 0;
	tgt.cdb_len = 0;
	tgt.buf_len = 0;
	tgt.buf_pos = 0;
	tgt.write_pending = 0;
	tgt.disc_after_ack = 0;
	tgt.phase = PHASE_COMMAND;
	tgt.req = 1;

	spc030_command_complete();
}

static void spc030_reset_all(void)
{
	uint8_t *buf = tgt.buf;
	uint32_t buf_size = tgt.buf_size;

	memset(&tgt, 0, sizeof(tgt));
	tgt.buf = buf;
	tgt.buf_size = buf_size;

	memset(&spc, 0, sizeof(spc));
	spc.bdid = 7;
	spc030_ready = 1;
}

void SPC030_Init(void)
{
	spc030_reset_all();
}

static void spc030_ensure_init(void)
{
	if (!spc030_ready)
		SPC030_Init();
}

int SPC030_DMA_IsReady(void)
{
	if (!SPC030_IsActive())
		return 0;

	spc030_ensure_init();

	if (!spc.xfer_active || !spc.xfer_dma || spc.tc == 0)
		return 0;
	if (spc030_phase_is_in(spc.pctl & PCTL_PHASE_MASK))
		return spc030_target_avail() > 0;
	return tgt.connected && tgt.req;
}

static uint8_t spc030_read_psns(void)
{
	uint8_t v = 0;

	if (tgt.connected)
	{
		v |= PSNS_BSY;
		v |= (uint8_t)(tgt.phase & 7);
		if (tgt.req && !spc.ack)
			v |= PSNS_REQ;
	}
	if (spc.ack)
		v |= PSNS_ACK;
	return v;
}

static uint8_t spc030_read_ssts(void)
{
	uint8_t v = 0;
	uint32_t avail;

	if (tgt.connected || spc.sel_failed)
		v |= SSTS_INIT_CONNECTED;
	if (spc.xfer_active)
		v |= SSTS_XFER_IN_PROGRESS | SSTS_SPC_BUSY;
	if (spc.tc == 0)
		v |= SSTS_TC_ZERO;

	/* DREG FIFO status: model an 8-deep FIFO fed instantly by the target. */
	if (spc.xfer_active && spc030_phase_is_in(spc.pctl & PCTL_PHASE_MASK))
	{
		avail = spc030_target_avail();
		if (avail == 0)
			v |= SSTS_DREQ_EMPTY;
		else if (avail >= 8)
			v |= SSTS_DREQ_FULL;
	}
	else
		v |= SSTS_DREQ_EMPTY;

	return v;
}

/* SERR_XFER_OUT: MB89352 interrupt-driven program transfer (SDGC bit5). */
static void spc030_update_serr_xfer(void)
{
	int ready = 0;

	if (spc.xfer_active && !spc.xfer_dma && (spc.sdgc & SDGC_XFER_ENABLE) &&
	    spc.tc != 0 && tgt.connected && tgt.req &&
	    tgt.phase == (spc.pctl & PCTL_PHASE_MASK))
		ready = 1;

	if (ready)
		spc.serr |= SERR_XFER_OUT;
	else
		spc.serr &= (uint8_t)~SERR_XFER_OUT;
	spc030_update_irq();
}

static int spc030_reg(uint32_t adr)
{
	return (int)(((adr - SPC030_BASE) >> 1) & 15);
}

static uint8_t spc030_read_internal(uint32_t adr)
{
	uint8_t b;

	switch (spc030_reg(adr))
	{
	case SPC_REG_BDID:
		return (uint8_t)(1u << (spc.bdid & 7));
	case SPC_REG_SCTL:
		return spc.sctl;
	case SPC_REG_SCMD:
		return spc.scmd;
	case SPC_REG_INTS:
		return spc.ints;
	case SPC_REG_PSNS:
		return spc030_read_psns();
	case SPC_REG_SSTS:
		return spc030_read_ssts();
	case SPC_REG_SERR:
		return spc.serr;
	case SPC_REG_PCTL:
		return spc.pctl;
	case SPC_REG_MBC:
		return 0;
	case SPC_REG_DREG:
		if (spc.xfer_active && spc.tc != 0 &&
		    spc030_phase_is_in(spc.pctl & PCTL_PHASE_MASK))
		{
			if (spc030_target_get_byte(&b) == 0)
			{
				spc.dreg = b;
				spc030_xfer_byte_done();
			}
			spc030_update_serr_xfer();
		}
		return spc.dreg;
	case SPC_REG_TEMP:
		return spc.temp;
	case SPC_REG_TCH:
		return (uint8_t)(spc.tc >> 16);
	case SPC_REG_TCM:
		return (uint8_t)(spc.tc >> 8);
	case SPC_REG_TCL:
		return (uint8_t)spc.tc;
	default:
		return 0;
	}
}

uint8_t FASTCALL SPC030_Read(uint32_t adr)
{
	spc030_ensure_init();

	/* Registers sit on odd addresses only (umask32 0x00ff00ff in MAME). */
	if (!(adr & 1))
		return 0;

	return spc030_read_internal(adr);
}

void FASTCALL SPC030_Write(uint32_t adr, uint8_t data)
{
	spc030_ensure_init();

	if (!(adr & 1))
		return;

	switch (spc030_reg(adr))
	{
	case SPC_REG_BDID:
		spc.bdid = data & 7;
		break;

	case SPC_REG_SCTL:
		spc.sctl = data;
		if (data & SCTL_RESET_AND_DISABLE)
		{
			uint8_t sctl = spc.sctl;
			uint8_t *buf = tgt.buf;
			uint32_t buf_size = tgt.buf_size;

			memset(&tgt, 0, sizeof(tgt));
			tgt.buf = buf;
			tgt.buf_size = buf_size;
			memset(&spc, 0, sizeof(spc));
			spc.bdid = 7;
			spc.sctl = sctl;
		}
		spc030_update_irq();
		break;

	case SPC_REG_SCMD:
		spc.scmd = data;

		if (data & SCMD_RST_OUT)
		{
			/* SCSI bus reset: drop the connection, keep register file. */
			spc030_bus_free();
			spc030_update_irq();
			return;
		}

		switch (data & SCMD_CMD_MASK)
		{
		case SCMD_CMD_BUS_RELEASE:
			spc030_bus_free();
			spc030_update_irq();
			break;

		case SCMD_CMD_SELECT:
			spc030_select();
			break;

		case SCMD_CMD_RESET_ATN:
		case SCMD_CMD_SET_ATN:
			/* ATN handshakes are not needed by the built-in target. */
			break;

		case SCMD_CMD_TRANSFER:
			spc030_start_transfer();
			spc030_update_serr_xfer();
			break;

		case SCMD_CMD_TRANSFER_PAUSE:
			break;

		case SCMD_CMD_RESET_ACK_REQ:
			if (spc.ack)
			{
				spc.ack = 0;
				spc030_ack_released();
			}
			break;

		case SCMD_CMD_SET_ACK_REQ:
			if (tgt.connected && !spc.ack)
			{
				uint8_t b;

				spc.ack = 1;
				if (spc030_phase_is_in(tgt.phase))
				{
					int old_phase = tgt.phase;
					if (spc030_target_get_byte(&b) == 0 && tgt.phase == old_phase)
						spc.temp = b;
				}
				else
					spc030_target_put_byte(spc.temp);
			}
			break;
		}
		break;

	case SPC_REG_INTS:
		/* MB89352 / MAME ints_w: clearing TIMEOUT during a pending
		 * selection terminates it when TC==0, but RESTARTS it (with the
		 * current TEMP/TC) when TC!=0.  scsiinrom aborts a probe by
		 * writing TEMP=0/TC=600, clearing TIMEOUT and waiting for the
		 * timeout of that restarted no-target selection. */
		if ((data & INTS_SPC_TIMEOUT) && spc.sel_failed)
		{
			spc.ints &= (uint8_t)~data;
			if (spc.tc == 0)
				spc.sel_failed = 0;
			else
				spc030_select();
			spc030_update_irq();
			break;
		}
		spc.ints &= (uint8_t)~data;
		spc030_update_irq();
		break;

	case SPC_REG_PSNS:	/* SDGC */
		spc.sdgc = data;
		spc030_update_serr_xfer();
		break;

	case SPC_REG_PCTL:
		spc.pctl = data;
		/* Bus-free interrupt fires immediately when enabled on a free bus. */
		if ((data & PCTL_BUS_FREE_IE) && !tgt.connected)
			spc030_disconnect();
		spc030_update_serr_xfer();
		break;

	case SPC_REG_DREG:
		if (spc.xfer_active && spc.tc != 0 &&
		    !spc030_phase_is_in(spc.pctl & PCTL_PHASE_MASK))
		{
			if (spc030_target_put_byte(data) == 0)
				spc030_xfer_byte_done();
			spc030_update_serr_xfer();
		}
		spc.dreg = data;
		break;

	case SPC_REG_TEMP:
		spc.temp = data;
		break;

	case SPC_REG_TCH:
		spc.tc = (spc.tc & 0x00ffffu) | ((uint32_t)data << 16);
		break;
	case SPC_REG_TCM:
		spc.tc = (spc.tc & 0xff00ffu) | ((uint32_t)data << 8);
		break;
	case SPC_REG_TCL:
		spc.tc = (spc.tc & 0xffff00u) | data;
		break;

	default:
		break;
	}
}
