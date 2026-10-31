/*
 * X68030 F-line / coprocessor trap absorption for Musashi (no FLOAT ROM).
 * Advances PC past the full instruction so BIOS never dispatches to $FCE000.
 * F-line illegals are absorbed via m68k_set_illg_instr_callback; $FCE008 RTE
 * stub is a fallback for any remaining illegal traps.
 */
#if defined(PX68K_DUAL_CPU)

#include "px68k_m68030_fline.h"
#include "prop.h"

#include "musashi/m68k.h"
#include "musashi/m68kcpu.h"

static void px68k_m68030_skip_ea(unsigned ea_spec)
{
	unsigned mode = (ea_spec >> 3) & 7u;
	unsigned reg  = ea_spec & 7u;

	if (mode == 5)
		(void)m68ki_read_imm_16();
	else if (mode == 6)
	{
		uint16_t ext = m68ki_read_imm_16();

		if (CPU_TYPE_IS_010_LESS(CPU_TYPE))
			return;

		if (!BIT_8(ext))
			return;

		if (BIT_5(ext))
		{
			if (BIT_4(ext))
				(void)m68ki_read_imm_32();
			else
				(void)m68ki_read_imm_16();
		}

		if ((ext & 7) && BIT_1(ext))
		{
			if (BIT_0(ext))
				(void)m68ki_read_imm_32();
			else
				(void)m68ki_read_imm_16();
		}
	}
	else if (mode == 7)
	{
		switch (reg)
		{
		case 0:
		case 2:
			(void)m68ki_read_imm_16();
			break;
		case 1:
		case 3:
			(void)m68ki_read_imm_32();
			break;
		case 4:
			(void)m68ki_read_imm_16();
			break;
		default:
			break;
		}
	}
}

static void px68k_m68030_absorb_fpu(uint16_t op0)
{
	uint16_t w2;

	switch ((op0 >> 6) & 3)
	{
	case 0:
		w2 = m68ki_read_imm_16();
		px68k_m68030_skip_ea(w2 & 0x3fu);
		break;
	case 1:
		(void)m68ki_read_imm_16();
		break;
	case 2:
		(void)m68ki_read_imm_16();
		(void)m68ki_read_imm_16();
		break;
	case 3:
		(void)m68ki_read_imm_16();
		(void)m68ki_read_imm_32();
		break;
	}
}

void px68k_m68030_absorb_fline(void)
{
	uint16_t op0 = REG_IR;

	if ((op0 & 0xff00) == 0xf200 || (op0 & 0xff00) == 0xf300)
	{
		px68k_m68030_absorb_fpu(op0);
		m68ki_pc_changed(REG_PC);
		return;
	}

	if ((op0 & 0xf180) == 0xf080)
	{
		(void)m68ki_read_imm_16();
		(void)m68ki_read_imm_16();
		m68ki_pc_changed(REG_PC);
		return;
	}

	if ((op0 & 0xf1c0) == 0xf040)
	{
		px68k_m68030_skip_ea(m68ki_read_imm_16() & 0x3fu);
		m68ki_pc_changed(REG_PC);
		return;
	}

	if ((op0 & 0xf1c0) == 0xf000)
	{
		px68k_m68030_skip_ea(m68ki_read_imm_16() & 0x3fu);
		m68ki_pc_changed(REG_PC);
		return;
	}

	(void)m68ki_read_imm_16();
	m68ki_pc_changed(REG_PC);
}

/*
 * NOTE: the former px68k_m68030_illg_handler() (installed via
 * m68k_set_illg_instr_callback) used to swallow *all* illegal instructions.
 * That broke the iplrom30 CPU-capability probe ($06D1 CALLM / movec URP), so
 * native boot no longer installs it.  F-line/FPU absorption for a 68030 without
 * FPU is handled directly in m68kops.c (m68k_op_040fpu*) via
 * px68k_m68030_absorb_fline() above.
 */

#endif
