/******************************************************************************

	m68000.c

	M68000 CPU���󥿥ե������ؿ�

******************************************************************************/

#ifndef M68000_H
#define M68000_H

#include <stdint.h>
#include "common.h"

#if defined (HAVE_CYCLONE)
#include "cyclone.h"
#elif defined(PX68K_DUAL_CPU)
/* Backend headers are private to cpu_*_impl.c */
#elif defined (HAVE_C68K)
#include "c68k/c68k.h"
#elif defined (HAVE_MUSASHI)
#include "musashi/m68k.h"
#include "musashi/m68kcpu.h"
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */

/* MAME�ߴ��Υ쥸�����ֹ� (����̤�б�) */
enum
{
	/* NOTE: M68K_SP fetches the current SP, be it USP, ISP, or MSP */
	M68K_PC=1, M68K_SP, M68K_ISP, M68K_USP, M68K_MSP, M68K_SR, M68K_VBR,
	M68K_SFC, M68K_DFC, M68K_CACR, M68K_CAAR, M68K_PREF_ADDR, M68K_PREF_DATA,
	M68K_D0, M68K_D1, M68K_D2, M68K_D3, M68K_D4, M68K_D5, M68K_D6, M68K_D7,
	M68K_A0, M68K_A1, M68K_A2, M68K_A3, M68K_A4, M68K_A5, M68K_A6, M68K_A7,
	/* Read-only 060 control observations; existing register IDs are unchanged. */
	M68K_TC, M68K_URP, M68K_SRP, M68K_ITT0, M68K_ITT1, M68K_DTT0, M68K_DTT1,
	M68K_PCR, M68K_FPCR, M68K_FPSR, M68K_FPIAR
};

extern	int	m68000_ICountBk;
extern	int	ICount;

void m68000_init(void);
void m68000_reset(void);
void m68000_exit(void);
int  m68000_execute(int cycles);

void m68000_set_irq_line(int irqline, int state);
uint32_t  m68000_get_reg(int regnum);
void m68000_set_reg(int regnum, uint32_t val);
int m68000_StateAction(StateMem *sm, int load, int data_only);

#if defined(PX68K_DUAL_CPU) || defined(HAVE_MUSASHI)
void px68k_cpu_pulse_address_error_from_mem(uint32_t fault_addr);
void px68k_cpu_pulse_address_error_from_mem_mode(uint32_t fault_addr, unsigned mode);
void px68k_cpu_pulse_bus_error_from_mem_mode(uint32_t fault_addr, unsigned mode);
#endif

#ifdef SAVE_STATE
STATE_SAVE( m68000 );
STATE_LOAD( m68000 );
#endif

#endif /* M68000_H */
