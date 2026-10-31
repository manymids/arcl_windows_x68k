/*	$Id: mem_wrap.c,v 1.2 2003/12/05 18:07:19 nonaka Exp $	*/

#include "common.h"
#include <string.h>
#include <stdlib.h>
#include "../m68000/m68000.h"
#include "winx68k.h"
#include "x68kmemory.h"

#include "adpcm.h"
#include "bg.h"
#include "crtc.h"
#include "dmac.h"
#include "fdc.h"
#include "gvram.h"
#include "mercury.h"
#include "mfp.h"
#include "midi.h"
#include "ioc.h"
#include "pia.h"
#include "rtc.h"
#include "sasi.h"
#include "scc.h"
#include "scsi.h"
#include "sram.h"
#include "sysport.h"
#include "tvram.h"

#include "../libretro/prop.h"

#if defined(PX68K_DUAL_CPU) || defined(HAVE_MUSASHI)
#include "../m68000/musashi/m68kcpu.h"
#else
#define MODE_READ  0x10
#define MODE_WRITE 0
#endif

#include "fmg_wrap.h"

#ifdef ARCL_WATCHPOINT
/* ARCL (windows/arcl_watchpoint.c): memory watchpoint hook, added for the
 * Windows ARCL frontend's L2 debug layer. See x68k_mcp.md 0.1.1 for why
 * this exists and the constraints it was written under (minimal diff,
 * behavior/codegen unchanged when ARCL_WATCHPOINT is undefined). */
#include "arcl_watchpoint.h"
#endif

#define WATCH_CPU(addr, size, is_write, value) ((void)0)
#define WATCH_DMA(addr, size, is_write, value) ((void)0)

#ifndef MEM_MAX_SIZE
#define MEM_MAX_SIZE 0x00c00000
#endif

uint8_t *IPL;
uint8_t *MEM;
static uint8_t *OP_ROM;
uint8_t *FONT;
uint8_t *EXTMEM;
uint8_t *LOCALMEM;
static uint32_t g_localmem_size;
static uint32_t g_extmem_size;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
uint32_t px68k_supervisor_boundary=0x2000;
extern int (*m68ki_030_board_check)(uint32_t,unsigned,unsigned,unsigned);
static int px68k_030_board_allowed(uint32_t physical,unsigned fc,unsigned size,unsigned write)
{
	unsigned i;
	for (i=0;i<size;i++) {
		uint32_t a=physical+i, low;
		if (px68k_extmem_active() && a>=PX68K_EXTMEM_BASE && a-PX68K_EXTMEM_BASE<g_extmem_size)
			continue;
		low=a&0x00ffffffu;
		if (!(fc&4u) && fc!=7 && (low<px68k_supervisor_boundary || low>=0x00c00000u))
			return 0;
		/* X68030 8-bit I/O peripherals reject byte cycles on the upper
		 * lane. Aligned word/long cycles address the lower lane instead. */
		if (size==1 && !(low&1u) &&
		    ((low>=0x00e88000u && low<0x00e8c000u) ||
		     (low>=0x00e90000u && low<0x00e9e000u))) return 0;
		if (low>=0x00e86000u && low<0x00e88000u &&
		    (!write || (size==1 && !(low&1u)))) return 0;
	}
	return 1;
}
static int px68k_030_svs_address(uint32_t addr)
{
	if ((Config.XVIMode&3)!=3) return 0;
	if (px68k_extmem_active() && addr>=PX68K_EXTMEM_BASE && addr-PX68K_EXTMEM_BASE<g_extmem_size) return 0;
	addr &= 0x00ffffffu;
	return addr>=0x00e86000u && addr<0x00e88000u;
}
static void px68k_030_svs_set(uint8_t value)
{
	px68k_supervisor_boundary=((uint32_t)value+1u)<<13;
}
#endif
static int g_extmem_in_dma;

int px68k_extmem_active(void)
{
	return Config.ExtMem030 && (Config.XVIMode & 3) == 3 && EXTMEM != NULL;
}

uint32_t px68k_extmem_size(void) { return g_extmem_size; }

int px68k_extmem_alloc(int mode)
{
	uint32_t size = mode == 2 ? PX68K_EXTMEM_SIZE : PX68K_EXTMEM_TS_SIZE;
	if (EXTMEM && g_extmem_size != size)
		px68k_extmem_free();
	if (!EXTMEM)
	{
		EXTMEM = (uint8_t *)calloc(1, size);
		if (EXTMEM)
		{
			g_extmem_size = size;
		}
	}
	return EXTMEM != NULL;
}

void px68k_extmem_free(void)
{
	if (EXTMEM)
	{
		free(EXTMEM);
		EXTMEM = NULL;
	}
	g_extmem_size = 0;
}

static int px68k_extmem_hit(uint32_t addr)
{
	return px68k_extmem_active() &&
	       addr >= PX68K_EXTMEM_BASE && addr - PX68K_EXTMEM_BASE < g_extmem_size;
}

static int px68k_localmem_normalize_mb(int mb)
{
	if (mb <= 16)
		return 16;
	if (mb <= 32)
		return 32;
	if (mb <= 64)
		return 64;
	return 128;
}

int px68k_localmem_alloc(int mb)
{
	uint32_t bytes;

	mb = px68k_localmem_normalize_mb(mb);
	bytes = (uint32_t)mb * 1024u * 1024u;
	if (LOCALMEM && g_localmem_size == bytes)
		return 1;
	px68k_localmem_free();
	LOCALMEM = (uint8_t *)calloc(1, bytes);
	if (!LOCALMEM) {
		g_localmem_size = 0;
		return 0;
	}
	g_localmem_size = bytes;
	return 1;
}

void px68k_localmem_free(void)
{
	if (LOCALMEM) {
		free(LOCALMEM);
		LOCALMEM = NULL;
	}
	g_localmem_size = 0;
}

int px68k_localmem_active(void)
{
	return Config.Accel060turbo && LOCALMEM != NULL && g_localmem_size > 0;
}

int px68k_localmem_in_range(uint32_t addr)
{
	return px68k_localmem_active() &&
	       addr >= PX68K_LOCALMEM_BASE &&
	       (addr - PX68K_LOCALMEM_BASE) < g_localmem_size;
}

int px68k_localmem_hit(uint32_t addr)
{
	return !g_extmem_in_dma && px68k_localmem_in_range(addr);
}

uint32_t px68k_localmem_size(void)
{
	return g_localmem_size;
}

uint32_t px68k_localmem_mb(void)
{
	return g_localmem_size >> 20;
}

static inline uint32_t px68k_localmem_off(uint32_t addr)
{
	return addr - PX68K_LOCALMEM_BASE;
}

/* Expansion-window access trace (see x68kmemory.h). */
static px68k_extmem_site g_extmem_sites[PX68K_EXTMEM_TRACE_SITES];
static unsigned g_extmem_site_count;
static int      g_extmem_trace_armed = 1;
static uint64_t g_extmem_total_in_window;
static uint64_t g_extmem_total_above;

void px68k_extmem_trace_reset(void)
{
	memset(g_extmem_sites, 0, sizeof(g_extmem_sites));
	g_extmem_site_count = 0;
	g_extmem_trace_armed = 1;
	g_extmem_total_in_window = 0;
	g_extmem_total_above = 0;
}

unsigned px68k_extmem_trace_sites(void)
{
	return g_extmem_site_count;
}

const px68k_extmem_site *px68k_extmem_trace_site(unsigned i)
{
	return i < g_extmem_site_count ? &g_extmem_sites[i] : NULL;
}

void px68k_extmem_trace_totals(uint64_t *in_window, uint64_t *above)
{
	if (in_window)
		*in_window = g_extmem_total_in_window;
	if (above)
		*above = g_extmem_total_above;
}

static uint32_t px68k_extmem_issuer_pc(void)
{
#if defined(PX68K_DUAL_CPU) || defined(HAVE_MUSASHI)
	return m68k_get_reg(NULL, M68K_REG_PPC);
#else
	return m68000_get_reg(M68K_PC);
#endif
}

/*
 * Called for every access that reaches the $01000000+ decode.  `above` marks
 * the ones past the end of the window, which the widened address mask turns
 * into bus errors where the 24-bit mask used to wrap them into the normal map.
 */
static void px68k_extmem_trace(uint32_t addr, int is_write, int above)
{
	px68k_extmem_site *s;
	uint32_t pc;
	unsigned i;

	if (above)
		g_extmem_total_above++;
	else
		g_extmem_total_in_window++;

	if (!g_extmem_trace_armed)
		return;

	pc = px68k_extmem_issuer_pc();
	for (i = 0; i < g_extmem_site_count; i++)
	{
		if (g_extmem_sites[i].pc == pc)
		{
			s = &g_extmem_sites[i];
			goto record;
		}
	}

	if (g_extmem_site_count >= PX68K_EXTMEM_TRACE_SITES)
	{
		/* Full: stop scanning so a program legitimately hammering the
		 * window does not pay for the lookup on every byte. */
		g_extmem_trace_armed = 0;
		return;
	}
	s = &g_extmem_sites[g_extmem_site_count++];
	s->pc = pc;
	s->first_addr = addr;

record:
	s->last_addr = addr;
	if (is_write)
		s->writes++;
	else
		s->reads++;
	if (above)
		s->above++;
	if (g_extmem_in_dma)
		s->dma++;
}

uint32_t BusErrFlag       = 0;
uint32_t BusErrHandling   = 0;
static uint32_t BusErrAdr = 0;

static int g_px68k_aerr_pending = 0;
static unsigned g_px68k_aerr_mode = MODE_WRITE;
static int g_px68k_berr_pending = 0;
static unsigned g_px68k_berr_mode = MODE_WRITE;


static int px68k_mem_cpu_faults_enabled(void)
{
	return (Config.XVIMode & 3) == 3;
}

/*
 * X68030 TVRAM bus is closed until CRTC reg $2B bits 4-7 (plane enables).
 * Address errors during cbc=$10 hw-init (IPL $FF1742 TVRAM clear); pre-$10
 * accesses behave like legacy px68k (silent ignore / read 0).
 */
static int px68k_tvram_gate_aerr(void)
{
	uint32_t ppc;

	if ((Config.XVIMode & 3) != 3)
		return 0;
	if (TVRAM_CpuBusOpen())
		return 0;
#if defined(PX68K_DUAL_CPU) || defined(HAVE_MUSASHI)
	ppc = m68k_get_reg(NULL, M68K_REG_PPC) & 0x00ffffffu;
#else
	ppc = m68000_get_reg(M68K_PC) & 0x00ffffffu;
#endif
	if (ppc >= 0x00ff1740u && ppc <= 0x00ff1750u)
		return 1;
	return (cpu_readmem24(0x00000cbc) & 0xff) == 0x10;
}

static void px68k_mem_schedule_aerr(uint32_t addr, unsigned mode)
{
	BusErrAdr = addr;
	if (px68k_mem_cpu_faults_enabled())
	{
		g_px68k_aerr_mode = mode;
		g_px68k_aerr_pending = 1;
	}
}

static int px68k_mem_is_ram_hole_buserr(uint32_t addr)
{
	uint32_t ram_end = (uint32_t)Config.ram_size;

	addr &= 0x00ffffffu;
	if (ram_end > MEM_MAX_SIZE)
		ram_end = MEM_MAX_SIZE;
	return addr >= ram_end && addr < MEM_MAX_SIZE;
}

static void px68k_mem_schedule_buserr(uint32_t addr, unsigned mode)
{
	BusErrAdr = addr;
	/* Phase B1: only RAM sizing holes (MAME emptyram) reach the CPU; expansion/ROM
	 * bus errors still set BusErrFlag for legacy paths until later phases. */
	if (px68k_mem_cpu_faults_enabled() && px68k_mem_is_ram_hole_buserr(addr))
	{
		g_px68k_berr_mode = mode;
		g_px68k_berr_pending = 1;
	}
}

static void px68k_mem_commit_aerr_if_pending(void)
{
#if defined(PX68K_DUAL_CPU) || defined(HAVE_MUSASHI)
	if (!g_px68k_aerr_pending)
		return;
	g_px68k_aerr_pending = 0;
	px68k_cpu_pulse_address_error_from_mem_mode(BusErrAdr & 0xffffffu, g_px68k_aerr_mode);
#else
	g_px68k_aerr_pending = 0;
#endif
}

static void px68k_mem_commit_buserr_if_pending(void)
{
#if defined(PX68K_DUAL_CPU) || defined(HAVE_MUSASHI)
	if (!g_px68k_berr_pending)
		return;
	g_px68k_berr_pending = 0;
	px68k_cpu_pulse_bus_error_from_mem_mode(BusErrAdr & 0xffffffu, g_px68k_berr_mode);
#else
	g_px68k_berr_pending = 0;
#endif
}

static void px68k_mem_commit_faults_if_pending(void)
{
	px68k_mem_commit_aerr_if_pending();
	px68k_mem_commit_buserr_if_pending();
}

/* forward declarations */
static void wm_opm(uint32_t addr, uint8_t val);
static void wm_buserr(uint32_t addr, uint8_t val);
static void wm_tvram(uint32_t addr, uint8_t val);
static uint8_t rm_opm(uint32_t addr);
static uint8_t rm_ipl(uint32_t addr);
static uint8_t rm_buserr(uint32_t addr);
static uint8_t rm_tvram(uint32_t addr);
static uint8_t rm_font(uint32_t addr);
static uint8_t rm_font_or_ipl(uint32_t addr);
static int rm_ipl_is_fa_mirror(uint32_t addr);
static uint32_t rm_ipl_map_addr(uint32_t addr);
static uint8_t rm_nop(uint32_t addr) { return 0; }
static void wm_nop(uint32_t addr, uint8_t val) { }

static int px68k_is_x68030_scsi_port(uint32_t addr)
{
	return (Config.XVIMode & 3) == 3 &&
	       addr >= 0x00e96000u && addr <= 0x00e9603fu;
}

uint8_t (*MemReadTable[])(uint32_t) = {
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram, rm_tvram,
	CRTC_Read, VCtrl_Read, DMA_Read, rm_nop, MFP_Read, RTC_Read, rm_nop, SysPort_Read,
	rm_opm, ADPCM_Read, FDC_Read, SASI_Read, SCC_Read, PIA_Read, IOC_Read, rm_nop,
	SCSI_Read, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, MIDI_Read,
	BG_Read, BG_Read, BG_Read, BG_Read, BG_Read, BG_Read, BG_Read, BG_Read,
#ifndef	NO_MERCURY
	rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, Mcry_Read, rm_buserr,
#else
	rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr,
#endif
	SRAM_Read, SRAM_Read, SRAM_Read, SRAM_Read, SRAM_Read, SRAM_Read, SRAM_Read, SRAM_Read,
	rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr,
	rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr, rm_buserr,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl, rm_font_or_ipl,
	rm_font, rm_font, rm_font, rm_font, rm_font, rm_font, rm_font, rm_font,
	rm_font, rm_font, rm_font, rm_font, rm_font, rm_font, rm_font, rm_font,
	rm_font, rm_font, rm_font, rm_font, rm_font, rm_font, rm_font, rm_font,
	/* In the case of SCSI, will it be rm_buserr? */
	rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl,
	rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl,
	rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl,
	rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl, rm_ipl,
};

void (*MemWriteTable[])(uint32_t, uint8_t) = {
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram, wm_tvram,
	CRTC_Write, VCtrl_Write, DMA_Write, wm_nop, MFP_Write, RTC_Write, wm_nop, SysPort_Write,
	wm_opm, ADPCM_Write, FDC_Write, SASI_Write, SCC_Write, PIA_Write, IOC_Write, wm_nop,
	SCSI_Write, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, MIDI_Write,
	BG_Write, BG_Write, BG_Write, BG_Write, BG_Write, BG_Write, BG_Write, BG_Write,
#ifndef	NO_MERCURY
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, Mcry_Write, wm_buserr,
#else
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
#endif
	SRAM_Write, SRAM_Write, SRAM_Write, SRAM_Write, SRAM_Write, SRAM_Write, SRAM_Write, SRAM_Write,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	/* Any write to the ROM area results in a bus error */
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
	wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr, wm_buserr,
};


static void wm_buserr(uint32_t addr, uint8_t val)
{
	BusErrFlag = 2;
	BusErrAdr = addr;
	px68k_mem_schedule_buserr(addr, MODE_WRITE);
	(void)val;
}

static void wm_tvram(uint32_t addr, uint8_t val)
{
	if (!TVRAM_CpuBusOpen())
	{
		if (px68k_tvram_gate_aerr())
		{
			BusErrFlag = 1;
			px68k_mem_schedule_aerr(addr, MODE_WRITE);
			return;
		}
		/* Bus closed, pre-cbc=$10: silent ignore (legacy px68k). */
		return;
	}
	TVRAM_Write(addr, val);
}

static uint8_t rm_tvram(uint32_t addr)
{
	if (!TVRAM_CpuBusOpen())
	{
		if (px68k_tvram_gate_aerr())
		{
			BusErrFlag = 1;
			px68k_mem_schedule_aerr(addr, MODE_READ);
			return 0;
		}
		return 0;
	}
	return TVRAM_Read(addr);
}

static int px68k_is_ipl_rom_addr(uint32_t addr);
static void wm_ipl(uint32_t addr, uint8_t val);

static void wm_cnt(uint32_t addr, uint8_t val)
{
	uint32_t ram_end;
#ifdef ARCL_WATCHPOINT
	arcl_watchpoint_on_write(addr & 0x00ffffffu, val);
#endif
	if (px68k_localmem_in_range(addr))
	{
		if (g_extmem_in_dma)
		{
			wm_buserr(addr, val);
			return;
		}
		LOCALMEM[px68k_localmem_off(addr) ^ 1u] = val;
		return;
	}
	if (addr >= PX68K_EXTMEM_BASE && px68k_extmem_active())
	{
		int in_window = px68k_extmem_hit(addr);
		px68k_extmem_trace(addr, 1, !in_window);
		if (in_window) {
			EXTMEM[(addr - PX68K_EXTMEM_BASE) ^ 1] = val;
			return;
		}
		if (Config.ExtMem030 == 2) {
			wm_buserr(addr, val);
			return;
		}
	}
	addr &= 0x00ffffff;
	ram_end = (uint32_t)Config.ram_size;
	if (ram_end > MEM_MAX_SIZE)
		ram_end = MEM_MAX_SIZE;
	if (addr < ram_end)
	{
#ifdef MSB_FIRST
		MEM[addr    ] = val;
#else
		MEM[addr ^ 1] = val;
#endif
	}
	else if (addr < MEM_MAX_SIZE)
		wm_buserr(addr, val);
	else if (addr < 0x00e00000)
		GVRAM_Write(addr, val);
#ifndef NO_MERCURY
	/*
	 * Mercury lives at 0x00ecc000..; (addr>>13)&0xff aliases with 0x000cc000
	 * (RAM), so it must not go through MemWriteTable[TVRAM].
	 */
	else if (addr >= 0x00ecc000 && addr < 0x00ecd000)
		Mcry_Write(addr, val);
#endif
	else if (px68k_is_x68030_scsi_port(addr))
		SASI_Write(addr, val);
	else if (px68k_is_ipl_rom_addr(addr))
		wm_ipl(addr, val);
	else
		MemWriteTable[(addr >> 13) & 0xff](addr, val);
}


static void wm_main(uint32_t addr, uint8_t val) 
{
	if ((BusErrFlag & 7) == 0)
		wm_cnt(addr, val);
}

static void wm_opm(uint32_t addr, uint8_t val)
{
	uint8_t t = addr & 3;
	if (t == 1)
		OPM_Write(0, val);
	else if (t == 3)
		OPM_Write(1, val);
}

static uint8_t rm_main_inner(uint32_t addr)
{
	uint32_t ram_end;
	if (px68k_localmem_in_range(addr))
	{
		if (g_extmem_in_dma)
			return rm_buserr(addr);
		return LOCALMEM[px68k_localmem_off(addr) ^ 1u];
	}
	if (addr >= PX68K_EXTMEM_BASE && px68k_extmem_active())
	{
		int in_window = px68k_extmem_hit(addr);
		px68k_extmem_trace(addr, 0, !in_window);
		if (in_window)
			return EXTMEM[(addr - PX68K_EXTMEM_BASE) ^ 1];
		if (Config.ExtMem030 == 2)
			return rm_buserr(addr);
	}
	addr &= 0x00ffffff;
	ram_end = (uint32_t)Config.ram_size;
	if (ram_end > MEM_MAX_SIZE)
		ram_end = MEM_MAX_SIZE;
	if (addr < ram_end)
		return MEM[addr ^ 1];
	else if (addr < MEM_MAX_SIZE)
		return rm_buserr(addr);
	else if (addr < 0x00e00000)
		return GVRAM_Read(addr);
#ifndef NO_MERCURY
	else if (addr >= 0x00ecc000 && addr < 0x00ecd000)
		return Mcry_Read(addr);
#endif
	else if (px68k_is_x68030_scsi_port(addr))
		return SASI_Read(addr);
	else if (px68k_is_ipl_rom_addr(addr))
		return rm_ipl(addr);
	else if (rm_ipl_is_fa_mirror(addr))
		return rm_ipl(addr);
	return MemReadTable[(addr >> 13) & 0xff](addr);
}

static uint8_t rm_main(uint32_t addr)
{
	uint8_t v = rm_main_inner(addr);
#ifdef ARCL_WATCHPOINT
	arcl_watchpoint_on_read(addr & 0x00ffffffu, v);
#endif
	return v;
}

static uint8_t rm_font(uint32_t addr)
{
	return FONT[addr & 0xfffff];
}

static uint8_t rm_font_or_ipl(uint32_t addr)
{
	if (rm_ipl_is_fa_mirror(addr))
		return rm_ipl(addr);
	return rm_font(addr);
}

/* iplrom30 is at $FF0000; IOCS/FLOAT helpers use the $FA0000 64KB mirror on X68030. */
static int rm_ipl_is_fa_mirror(uint32_t addr)
{
	return addr >= 0x00fa0000u && addr < 0x00fb0000u;
}

static uint32_t rm_ipl_map_addr(uint32_t addr)
{
	if (rm_ipl_is_fa_mirror(addr))
		return (addr + 0x50000u) & 0x00ffffffu;
	return addr;
}

static uint8_t rm_ipl(uint32_t addr)
{
	return IPL[(rm_ipl_map_addr(addr) & 0x3ffffu) ^ 1u];
}

static void wm_ipl(uint32_t addr, uint8_t val)
{
	IPL[(rm_ipl_map_addr(addr) & 0x3ffffu) ^ 1u] = val;
}

static int px68k_is_ipl_rom_addr(uint32_t addr)
{
	return addr >= 0x00fc0000u && addr <= 0x00ffffffu;
}

static uint8_t rm_opm(uint32_t addr)
{
	if ((addr & 3) == 3)
		return OPM_Read();
	return 0;
}

static uint8_t rm_buserr(uint32_t addr)
{
	BusErrFlag = 1;
	BusErrAdr = addr;
	px68k_mem_schedule_buserr(addr, MODE_READ);

	return 0;
}

static void cpu_setOPbase24(uint32_t addr)
{
	switch ((addr >> 20) & 0xf)
   {
      case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7:
      case 8: case 9: case 0xa: case 0xb:
         OP_ROM = MEM;
         break;

      case 0xc:
      case 0xd:
         OP_ROM = GVRAM + (addr - 0x00c00000);
         break;

      case 0xe:
         if (addr < 0x00e80000)
            OP_ROM = TVRAM + (addr - 0x00e00000);
         else if ((addr >= 0x00ea0000) && (addr < 0x00ea2000) &&
                  (Config.XVIMode & 3) != 3)
            /* X68030 has no external SCSI ROM at $EA0000 (see SCSI_Read). */
            OP_ROM = SCSIIPL + (addr - 0x00ea0000);
         else if ((addr >= 0x00ed0000) && (addr < 0x00ed4000))
            OP_ROM = SRAM + (addr - 0x00ed0000);
         else
         {
            BusErrFlag = 3;
            BusErrAdr = addr;
            BusErrHandling = 1;
         }
         break;

      case 0xf:
         if ((addr >= 0x00fc0000) && (addr < 0x01000000))
            OP_ROM = IPL + (addr - 0x00fc0000);
         else if (rm_ipl_is_fa_mirror(addr))
            OP_ROM = IPL + (rm_ipl_map_addr(addr) - 0x00fc0000);
         else
         {
            BusErrFlag     = 3;
            BusErrAdr      = addr;
            BusErrHandling = 1;
         }
         break;
   }
}

/*
 * CPU access fast paths: main RAM and IPL ROM are flat byte-swapped (addr^1)
 * arrays, so on a little-endian host an even-address big-endian word is one
 * native 16-bit load/store and a dword is a 32-bit access rotated by 16.
 * Musashi funnels every opcode fetch and operand access through cpu_readmem24*,
 * so skipping the per-byte dispatch chain here is the main X68030 speed win.
 * Anything not fully inside RAM / ROM (I/O, TVRAM, GVRAM, RAM sizing holes,
 * mirrors above 24 bit, expansion RAM) still takes the dispatch chain, and the
 * fast paths stand aside while a DMA-scheduled fault is pending so commit
 * ordering is unchanged.
 */
#ifndef MSB_FIRST
static inline uint32_t px68k_ram_limit(void)
{
	uint32_t ram_end = (uint32_t)Config.ram_size;
	if (ram_end > MEM_MAX_SIZE)
		ram_end = MEM_MAX_SIZE;
	return ram_end;
}

uint32_t px68k_ram_limit_pub(void)
{
	return px68k_ram_limit();
}

static inline int px68k_fast_path_ok(void)
{
#ifdef ARCL_WATCHPOINT
	if (arcl_watchpoint_is_active())
		return 0;
#endif
	return !(g_px68k_aerr_pending | g_px68k_berr_pending);
}

static inline int px68k_ipl_rom_range(uint32_t addr, uint32_t len)
{
	return addr >= 0x00fc0000u && addr < 0x01000000u && len <= 0x01000000u - addr;
}
#endif

/*
 * write function
 */
/* The sprite attribute and pattern/text RAM buses latch both byte lanes on a
 * byte transaction. Word/long transactions must keep their distinct bytes;
 * apply this only at the byte-wide entry points, never in wm_cnt/BG_Write. */
static int px68k_sprite_word_latched_byte(uint32_t addr, uint8_t val)
{
	if (px68k_extmem_active() && Config.ExtMem030 == 1 && !px68k_extmem_hit(addr))
		addr &= 0x00ffffffu;
	if (!((addr >= 0x00eb0000u && addr < 0x00eb0400u) ||
	      (addr >= 0x00eb8000u && addr < 0x00ec0000u)))
		return 0;
	BG_Write(addr & ~1u, val);
	BG_Write(addr | 1u, val);
	return 1;
}

void dma_writemem24(uint32_t addr, uint8_t val)
{
	WATCH_DMA(addr, 1, 1, val);
	g_extmem_in_dma = 1;
	if ((BusErrFlag & 7) == 0 && !px68k_sprite_word_latched_byte(addr, val))
		wm_main(addr, val);
	g_extmem_in_dma = 0;
}

void dma_writemem24_word(uint32_t addr, uint16_t val)
{
	if (addr & 1)
   {
		BusErrFlag |= 4;
		return;
	}

	WATCH_DMA(addr, 2, 1, val);
	g_extmem_in_dma = 1;
	wm_main(addr, (val >> 8) & 0xff);
	wm_main(addr + 1, val & 0xff);
	g_extmem_in_dma = 0;
}

void dma_writemem24_dword(uint32_t addr, uint32_t val)
{
	if (addr & 1)
   {
      BusErrFlag |= 4;
      return;
   }

	WATCH_DMA(addr, 4, 1, val);
	g_extmem_in_dma = 1;
	wm_main(addr, (val >> 24) & 0xff);
	wm_main(addr + 1, (val >> 16) & 0xff);
	wm_main(addr + 2, (val >> 8) & 0xff);
	wm_main(addr + 3, val & 0xff);
	g_extmem_in_dma = 0;
}

void cpu_writemem24(uint32_t addr, uint32_t val)
{
	WATCH_CPU(addr, 1, 1, val & 0xff);
#ifndef MSB_FIRST
	if (px68k_fast_path_ok() && addr < px68k_ram_limit())
	{
		BusErrFlag = 0;
		MEM[addr ^ 1] = (uint8_t)val;
		return;
	}
	if (px68k_fast_path_ok() && px68k_localmem_hit(addr))
	{
		BusErrFlag = 0;
		LOCALMEM[px68k_localmem_off(addr) ^ 1u] = (uint8_t)val;
		return;
	}
#endif
	BusErrFlag = 0;

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (px68k_030_svs_address(addr) && (addr&1u)) { px68k_030_svs_set((uint8_t)val); return; }
#endif

	if (!px68k_sprite_word_latched_byte(addr, (uint8_t)val))
		wm_cnt(addr, val & 0xff);
	px68k_mem_commit_faults_if_pending();
}

void cpu_writemem24_word(uint32_t addr, uint32_t val)
{

	if (addr & 1)
		return;
	WATCH_CPU(addr, 2, 1, val & 0xffff);

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (px68k_030_svs_address(addr)) { BusErrFlag=0; px68k_030_svs_set((uint8_t)val); return; }
#endif

#ifndef MSB_FIRST
	if (px68k_fast_path_ok() && addr < px68k_ram_limit() && px68k_ram_limit() - addr >= 2u)
	{
		BusErrFlag = 0;
		*(uint16_t *)(void *)(MEM + addr) = (uint16_t)val;
		return;
	}
	if (px68k_fast_path_ok() && px68k_localmem_hit(addr) &&
	    px68k_localmem_in_range(addr + 1u))
	{
		BusErrFlag = 0;
		*(uint16_t *)(void *)(LOCALMEM + px68k_localmem_off(addr)) =
			(uint16_t)val;
		return;
	}
#endif

	BusErrFlag = 0;

	wm_cnt(addr, (val >> 8) & 0xff);
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return;
	}
	wm_main(addr + 1, val & 0xff);
	px68k_mem_commit_faults_if_pending();
}

void cpu_writemem24_dword(uint32_t addr, uint32_t val)
{
	if (addr & 1)
		return;
	WATCH_CPU(addr, 4, 1, val);

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (px68k_030_svs_address(addr)) { BusErrFlag=0; px68k_030_svs_set((uint8_t)val); return; }
#endif
#ifndef MSB_FIRST
	if (px68k_fast_path_ok() && addr < px68k_ram_limit() && px68k_ram_limit() - addr >= 4u)
	{
		BusErrFlag = 0;
		*(uint32_t *)(void *)(MEM + addr) = (val << 16) | (val >> 16);
		return;
	}
	if (px68k_fast_path_ok() && px68k_localmem_hit(addr) &&
	    px68k_localmem_in_range(addr + 3u))
	{
		BusErrFlag = 0;
		*(uint32_t *)(void *)(LOCALMEM + px68k_localmem_off(addr)) =
			(val << 16) | (val >> 16);
		return;
	}
#endif

	BusErrFlag = 0;

	wm_cnt(addr, (val >> 24) & 0xff);
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return;
	}
	wm_main(addr + 1, (val >> 16) & 0xff);
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return;
	}
	wm_main(addr + 2, (val >> 8) & 0xff);
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return;
	}
	wm_main(addr + 3, val & 0xff);
	px68k_mem_commit_faults_if_pending();
}

/*
 * read function
 */
uint8_t dma_readmem24(uint32_t addr)
{
	uint8_t v;

	WATCH_DMA(addr, 1, 0, 0);
	g_extmem_in_dma = 1;
	v = rm_main(addr);
	g_extmem_in_dma = 0;
	return v;
}

uint16_t dma_readmem24_word(uint32_t addr)
{
	uint16_t v;

	if (addr & 1) {
		BusErrFlag = 3;
		return 0;
	}

	WATCH_DMA(addr, 2, 0, 0);
	g_extmem_in_dma = 1;
	v = rm_main(addr++) << 8;
	v |= rm_main(addr);
	g_extmem_in_dma = 0;
	return v;
}

uint32_t
dma_readmem24_dword(uint32_t addr)
{
	uint32_t v;

	if (addr & 1) {
		BusErrFlag = 3;
		return 0;
	}

	WATCH_DMA(addr, 4, 0, 0);
	g_extmem_in_dma = 1;
	v = rm_main(addr++) << 24;
	v |= rm_main(addr++) << 16;
	v |= rm_main(addr++) << 8;
	v |= rm_main(addr);
	g_extmem_in_dma = 0;
	return v;
}

uint32_t
cpu_readmem24(uint32_t addr)
{
	WATCH_CPU(addr, 1, 0, 0);
#ifndef MSB_FIRST
	if (px68k_fast_path_ok())
	{
		if (addr < px68k_ram_limit())
			return MEM[addr ^ 1];
		if (px68k_localmem_hit(addr))
			return LOCALMEM[px68k_localmem_off(addr) ^ 1u];
		if (px68k_ipl_rom_range(addr, 1))
			return IPL[(addr & 0x3ffffu) ^ 1u];
	}
#endif
	{
		uint8_t v = rm_main(addr);
		px68k_mem_commit_faults_if_pending();
		return (uint32_t) v;
	}
}

uint32_t
cpu_readmem24_word(uint32_t addr)
{
	uint16_t v;

	if (addr & 1)
		return 0;

	WATCH_CPU(addr, 2, 0, 0);
#ifndef MSB_FIRST
	if (px68k_fast_path_ok())
	{
		if (addr < px68k_ram_limit() && px68k_ram_limit() - addr >= 2u)
		{
			BusErrFlag = 0;
			return *(const uint16_t *)(const void *)(MEM + addr);
		}
		if (px68k_localmem_hit(addr) && px68k_localmem_in_range(addr + 1u))
		{
			BusErrFlag = 0;
			return *(const uint16_t *)(const void *)(LOCALMEM + px68k_localmem_off(addr));
		}
		if (px68k_ipl_rom_range(addr, 2))
		{
			BusErrFlag = 0;
			return *(const uint16_t *)(const void *)(IPL + (addr & 0x3ffffu));
		}
	}
#endif

	BusErrFlag = 0;

	v = rm_main(addr++) << 8;
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return 0;
	}
	v |= rm_main(addr);
	px68k_mem_commit_faults_if_pending();
	return (uint32_t) v;
}

uint32_t
cpu_readmem24_dword(uint32_t addr)
{
	uint32_t v;

	if (addr & 1)
   {
		BusErrFlag = 3;
		return 0;
	}

	WATCH_CPU(addr, 4, 0, 0);
#ifndef MSB_FIRST
	if (px68k_fast_path_ok())
	{
		if (addr < px68k_ram_limit() && px68k_ram_limit() - addr >= 4u)
		{
			v = *(const uint32_t *)(const void *)(MEM + addr);
			BusErrFlag = 0;
			return (v << 16) | (v >> 16);
		}
		if (px68k_localmem_hit(addr) && px68k_localmem_in_range(addr + 3u))
		{
			v = *(const uint32_t *)(const void *)(LOCALMEM + px68k_localmem_off(addr));
			BusErrFlag = 0;
			return (v << 16) | (v >> 16);
		}
		if (px68k_ipl_rom_range(addr, 4))
		{
			v = *(const uint32_t *)(const void *)(IPL + (addr & 0x3ffffu));
			BusErrFlag = 0;
			return (v << 16) | (v >> 16);
		}
	}
#endif

	BusErrFlag = 0;

	v = rm_main(addr++) << 24;
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return 0;
	}
	v |= rm_main(addr++) << 16;
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return 0;
	}
	v |= rm_main(addr++) << 8;
	if (g_px68k_aerr_pending || g_px68k_berr_pending)
	{
		px68k_mem_commit_faults_if_pending();
		return 0;
	}
	v |= rm_main(addr);
	px68k_mem_commit_faults_if_pending();
	return v;
}

/*
 * Memory misc
 */
void Memory_Init(void)
{
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	px68k_supervisor_boundary=0x2000u;
	m68ki_030_board_check=px68k_030_board_allowed;
#endif
#if defined (HAVE_CYCLONE)
	cpu_setOPbase24((uint32_t)m68000_get_reg(M68K_PC));
#elif defined (HAVE_C68K)
	cpu_setOPbase24((uint32_t)C68k_Get_PC(&C68K));
#elif defined(PX68K_DUAL_CPU)
	cpu_setOPbase24((uint32_t)m68000_get_reg(M68K_PC));
#elif defined (HAVE_MUSASHI)
	cpu_setOPbase24((uint32_t)m68k_get_reg(NULL, M68K_REG_PC));
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}

void 
Memory_SetSCSIMode(void)
{
	int i;
	for (i = 0xe0; i < 0xf0; i++)
		MemReadTable[i] = rm_buserr;
}
