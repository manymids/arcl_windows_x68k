/*
 *  SYSPORT.C - X68k System Port
 */

#include "common.h"
#include "prop.h"
#include "sram.h"
#include "sysport.h"
#include "palette.h"
#include "x68kmemory.h"
#ifdef __LIBRETRO__
#if defined(PX68K_STANDALONE_FRONTEND)
#include <libretro.h>
#include "px68k_diag.h"
extern retro_log_printf_t log_cb;
#endif
#endif

typedef struct
{
	uint8_t contrast;
	uint8_t monitor;
	uint8_t keyctrl;
	uint8_t waitctrl; /* X68030: $00E8E009 ROM/RAM wait control */
	uint8_t cputype;
} SYSPORT;

static SYSPORT sysport;

int SysPort_StateAction(StateMem *sm, int load, int data_only)
{
	SFORMAT StateRegs[] = 
	{
		SFVAR(sysport.contrast),
		SFVAR(sysport.monitor),
		SFVAR(sysport.keyctrl),
		SFVAR(sysport.waitctrl),
		SFVAR(sysport.cputype),

		SFEND
	};

	int ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "X68K_SysPort", false);

	return ret;
}

void SysPort_Init(void)
{
	static uint8_t cputype[] = {
		0xff, /* 68000, 10Mhz */
		0xfe,
		0xfe, /* 68020, 16Mgz */
		0xdc  /* 68030, 25Mhz */
	};

	sysport.contrast = 0;
	sysport.monitor = 0;
	sysport.waitctrl = 0;
	sysport.cputype = cputype[Config.XVIMode & 3];
	/* Scope B (--cpu 68040): keep 0xDC. Accelerator boards leave SysPort as
	 * X68030; software uses MOVEC/CALLM probes, not this port, for MPU type. */
	/* Match XEIJ default: start with visible contrast. */
	sysport.contrast = 15;
	Pal_ChangeContrast(sysport.contrast);
}

uint8_t FASTCALL SysPort_Read(uint32_t adr)
{
	if (adr & 1)
	{
		adr &= 0x0f;
		adr >>= 1;

		switch (adr)
		{
		case 0: /* contrast */
			return (0xf0 | sysport.contrast);
		case 1: /* b3: TV status(1=OFF), b1-b0: 3D scope shutter */
			/* XEIJの挙動に合わせ、上位固定ビット+TV statusを返す。 */
			return (0xf8 | (sysport.monitor & 0x03));
		case 3: /* b3: keyboard connected, b2 fixed=1, b1: HRL, b0 fixed=0 */
			/*
			 * XEIJ behavior:
			 *   0b11110100 | (keyboard_connected ? 0x08 : 0x00) | (HRL << 1)
			 * Emulation always assumes keyboard connected.
			 */
			return (uint8_t)(0xfc | (sysport.keyctrl & 0x02));
		case 4: /* X68030 wait control port ($00E8E009), write-oriented */
			/* XEIJ returns 0xff for reads here. */
			return 0xff;
		case 5:
			// X68030/X68000判定はXEIJ側仕様に合わせて上位ビット付与しない。
			// $00E8E00B byte read では X68030=0xDC を返す必要がある。
			return sysport.cputype;
		default:
			/* unimplemented registers returns 0xff */
			return 0xff;
		}
	}

	return 0xff;
}

void FASTCALL SysPort_Write(uint32_t adr, uint8_t data)
{
	if (adr & 1)
	{
		adr &= 0x0f;
		adr >>= 1;

		switch (adr)
		{
		case 0:
			data &= 0x0f;
			if (sysport.contrast != data)
			{
				sysport.contrast = data;
				Pal_ChangeContrast(data);
			}
			break;
		case 1:
			data &= 0x0b;
			sysport.monitor = data;
			break;
		case 3:
			/* Keep only HRL bit (b1). b3 keyboard-connected is read-only in emulation. */
			sysport.keyctrl = (uint8_t)(data & 0x02);
			break;
		case 4:
			/* X68030のみ有効: ROM/RAM wait 設定をラッチする。 */
			if ((Config.XVIMode & 3) == 3)
			{
				sysport.waitctrl = data;
#if defined(PX68K_STANDALONE_FRONTEND)
				if (px68k_diag_enabled && log_cb)
				{
					static int waitctrl_log_count = 0;
					if (waitctrl_log_count < 8)
					{
						waitctrl_log_count++;
						log_cb(RETRO_LOG_INFO,
								"[PX68K] SysPort_Write waitctrl: 0x%02x (ROMwait=%u RAMwait=%u)\n",
								sysport.waitctrl,
								(sysport.waitctrl >> 4) & 0x0f,
								sysport.waitctrl & 0x0f);
					}
				}
#endif
			}
			break;
		case 6:
			/* SRAM write-enable port. Read側は未定義扱いで0xffを返す。 */
			if (data == 0x31)
				SRAM_WriteEnable(1);
			else
				SRAM_WriteEnable(0);
			break;
		default:
			break;
		}
	}
}

uint8_t SysPort_GetContrast(void)
{
	return sysport.contrast;
}

