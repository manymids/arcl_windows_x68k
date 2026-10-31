#ifndef PX68K_FRONTEND_CPU_H
#define PX68K_FRONTEND_CPU_H

#include <stdint.h>
#include "px68k_frontend_api.h"

/* Machine / CPU profile for the Windows standalone frontend. */
int  px68k_musashi_wants_030(void);
void px68k_frontend_set_cpu_core(int core);
int px68k_frontend_get_cpu_core(void);
void px68k_musashi_apply_machine(void);
void px68k_frontend_set_machine_68030(int on);
int  px68k_frontend_get_machine_68030(void);
void px68k_frontend_set_mpu_68040(int on);
int  px68k_frontend_get_mpu_68040(void);
void px68k_frontend_set_mpu_68060(int on);
int  px68k_frontend_get_mpu_68060(void);
/* 060turbo board profile (local SIMM + MMU + FPU + iplrom60). Implies 68060. */
void px68k_frontend_set_accel_060turbo(int on);
int  px68k_frontend_get_accel_060turbo(void);
void px68k_frontend_set_local_ram_mb(int mb);
int  px68k_frontend_get_local_ram_mb(void);
/* True when the Hatari/UAE 68060 backend is active. */
int  px68k_cpu_use_uae060(void);
/* Musashi M68K_CPU_TYPE_* for the active 030 / 040 / 060 profile. */
unsigned px68k_frontend_musashi_cpu_type(void);
/* Actual initialized model; zero when Musashi is inactive. */
unsigned px68k_frontend_active_musashi_cpu_type(void);
void px68k_frontend_apply_machine(void);
const char *px68k_frontend_cpu_emulator_name(void);
/* Short ids for MCP `arcl_status`: cpu="68000"|"68030"|"68040"|"68060"|"060turbo",
 * cpu_core="C68K"|"Musashi"|"Hatari/UAE". */
const char *px68k_frontend_cpu_type_id(void);
const char *px68k_frontend_cpu_core_id(void);

/* X68030 expansion RAM ($01000000-$10FFFFFF) address decoding. */
uint32_t px68k_cpu_address_mask(void);
void px68k_cpu_apply_address_mask(void);

/*
 * Abandon the current execution timeslice, from inside the per-instruction
 * hook.  The instruction being hooked still completes -- the hook runs before
 * it, and the loop condition after -- so execution stops one instruction
 * later, rather than at the end of the frame.
 *
 * Only the Musashi backend (68030 / 68040 / experimental 68060) can do this; C68K and the
 * Hatari/UAE 68060 core offer no equivalent.
 * px68k_cpu_can_break_now() reports which case applies.
 */
int  px68k_cpu_can_break_now(void);
void px68k_cpu_break_now(void);

#endif
