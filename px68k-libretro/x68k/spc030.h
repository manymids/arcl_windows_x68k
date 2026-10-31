#ifndef _WINX68K_SPC030_H
#define _WINX68K_SPC030_H

#include <stdint.h>

void SPC030_Init(void);
uint8_t FASTCALL SPC030_Read(uint32_t adr);
void FASTCALL SPC030_Write(uint32_t adr, uint8_t data);
int SPC030_IsActive(void);
int SPC030_DMA_IsReady(void);

#endif /* _WINX68K_SPC030_H */
