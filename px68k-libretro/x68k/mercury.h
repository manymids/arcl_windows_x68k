#ifndef _WINX68K_MERCURY_H
#define _WINX68K_MERCURY_H

#include <stdint.h>

extern uint8_t Mcry_LRTiming;

void FASTCALL Mcry_Update(int16_t *buffer, size_t length);
void FASTCALL Mcry_PreUpdate(uint32_t clock);
#ifndef NO_MERCURY
void FASTCALL Mcry_MU4AdvanceCpuCycles(uint32_t m68k_cycles);
#endif

void FASTCALL Mcry_Write(uint32_t adr, uint8_t data);
uint8_t FASTCALL Mcry_Read(uint32_t adr);

void Mcry_SetClock(void);
void Mcry_SetVolume(uint8_t vol);

void Mcry_Init(const char* path);
void Mcry_Cleanup(void);
int Mcry_IsReady(void);
/* DMAC CH2: MU4 + Mcry_SampleCnt (PCM8++向け、mercury.c / mercury_mu4.c 参照) */
int Mercury_CH2_IsReady(void);

void FASTCALL Mcry_Int(void);

#endif /* _WINX68K_MERCURY_H */
