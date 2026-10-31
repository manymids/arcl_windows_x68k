#ifndef _WINX68K_MEMORY_H
#define _WINX68K_MEMORY_H

#include <stdint.h>
#include "../libretro/common.h"

extern	uint8_t*	IPL;
extern	uint8_t*  	MEM;
extern	uint8_t*	FONT;
extern	uint8_t*	EXTMEM;
extern	uint8_t*	LOCALMEM;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
extern uint32_t px68k_supervisor_boundary;
#endif

/* X68030 256 MiB expansion RAM window ($01000000-$10FFFFFF). */
#define PX68K_EXTMEM_BASE 0x01000000u
#define PX68K_EXTMEM_SIZE 0x10000000u
#define PX68K_EXTMEM_TS_SIZE 0x01000000u
#define PX68K_EXTMEM_END  (PX68K_EXTMEM_BASE + PX68K_EXTMEM_SIZE)

/* 060turbo local SIMM (physical $10000000). DMAC cannot reach this bank. */
#define PX68K_LOCALMEM_BASE 0x10000000u
#define PX68K_LOCALMEM_MAX  (128u * 1024u * 1024u)

int  px68k_extmem_alloc(int mode);
uint32_t px68k_extmem_size(void);
void px68k_extmem_free(void);
int  px68k_extmem_active(void);

int  px68k_localmem_alloc(int mb);
void px68k_localmem_free(void);
int  px68k_localmem_active(void);
int  px68k_localmem_hit(uint32_t addr);
int  px68k_localmem_in_range(uint32_t addr);
uint32_t px68k_localmem_size(void);
uint32_t px68k_localmem_mb(void);

/*
 * Expansion-window access trace.
 *
 * Mode 1 exposes 16 MiB and mirrors the motherboard elsewhere. Mode 2
 * exposes the old experimental 256 MiB window and faults outside it.
 *
 * One entry per issuing PC, so a byte-at-a-time longword access folds into a
 * single site.  Recording stops once the table is full; the totals keep
 * counting.  Reset re-arms it.
 */
#define PX68K_EXTMEM_TRACE_SITES 64

typedef struct {
	uint32_t pc;         /* PC of the instruction that issued the access */
	uint32_t first_addr; /* address of the first access from this PC */
	uint32_t last_addr;
	uint32_t reads;
	uint32_t writes;
	uint32_t above;      /* accesses >= $11000000, i.e. bus errors */
	uint32_t dma;        /* accesses issued by the DMAC, not the CPU */
} px68k_extmem_site;

void px68k_extmem_trace_reset(void);
unsigned px68k_extmem_trace_sites(void);
const px68k_extmem_site *px68k_extmem_trace_site(unsigned i);
void px68k_extmem_trace_totals(uint64_t *in_window, uint64_t *above);
extern  uint8_t    SCSIIPL[0x2000];
extern  uint8_t    SRAM[0x4000];
extern  uint8_t    GVRAM[0x80000];
extern  uint8_t   TVRAM[0x80000];

extern	uint32_t	BusErrFlag;

void Memory_Init(void);

uint32_t cpu_readmem24(uint32_t adr);
uint32_t cpu_readmem24_word(uint32_t adr);
uint32_t cpu_readmem24_dword(uint32_t adr);
uint32_t px68k_ram_limit_pub(void);

void cpu_writemem24(uint32_t adr, uint32_t data);
void cpu_writemem24_word(uint32_t adr, uint32_t data);
void cpu_writemem24_dword(uint32_t adr, uint32_t data);

uint8_t dma_readmem24(uint32_t adr);
uint16_t dma_readmem24_word(uint32_t adr);
uint32_t dma_readmem24_dword(uint32_t adr);

void dma_writemem24(uint32_t adr, uint8_t data);
void dma_writemem24_word(uint32_t adr, uint16_t data);
void dma_writemem24_dword(uint32_t adr, uint32_t data);

void Memory_SetSCSIMode(void);

#endif
