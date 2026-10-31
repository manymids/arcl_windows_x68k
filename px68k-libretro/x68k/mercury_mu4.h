#ifndef MERCURY_MU4_H
#define MERCURY_MU4_H

#include <stdint.h>

/*
 * Mercury-Unit V4 command/status model (from XEiJ MercuryUnit.java).
 * Phase-1: register merge + EXPCL/EXREQ output enable (ACKIG/M256) for DMAC CH2.
 * Phase-2: mode (M256/OUT/IN), data sampling Hz, OUT-side sequence tables (no ticker yet).
 */

void MercuryMU4_Init(void);
void MercuryMU4_Reset(void);

/* 16-bit command = (high<<8)|low ; mirrors 0xfc20-style access via ecc090/ecc091 */
void MercuryMU4_WriteCommandHigh(uint8_t d);
void MercuryMU4_WriteCommandLow(uint8_t d);

uint8_t MercuryMU4_GetCommandHigh(void);
uint8_t MercuryMU4_GetCommandLow(void);

/* true when DMAC may see peripheral requests (MKMU.R / ACKIG path) */
int MercuryMU4_GetEnablePclReq(void);
/* true after any write to command high (ecc090); before that, legacy CH2 pacing */
int MercuryMU4_SawHighByteWrite(void);

/* After a command low-byte change: 16000..48000 (XEiJ mu4DataRate); 0 before first apply. */
int MercuryMU4_GetDataRateHz(void);
/* 0 = MU4_MODE_M256, 1 = OUT, 2 = IN (XEiJ) */
int MercuryMU4_GetMode(void);

uint16_t MercuryMU4_DebugGetPortUpper(void);
uint16_t MercuryMU4_DebugGetPortCommand(void);

/* Phase-3: advance MU4 time base (~XEiJ mpu cycles per slice); drive OUT EXPCL/EXREQ sequence */
void MercuryMU4_AdvanceCpuCycles(uint32_t m68k_cycles);
/* OUT EXREQ assert window (telemetry / 将来の厳密 CH2 ゲート用; PCM8++経路では未使用) */
int MercuryMU4_GetCh2DmaWindow(void);

#endif
