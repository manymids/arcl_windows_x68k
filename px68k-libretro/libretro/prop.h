#ifndef _WINX68K_CONFIG_H
#define _WINX68K_CONFIG_H

#include <stdint.h>
#include "common.h"

#if defined(PX68K_DUAL_CPU)
/* Set after X68030 ROM load: 1 when rom30.dat provides FLOAT ROM at $FCE000. */
extern int px68k_x68030_has_float_rom;
void px68k_m68030_absorb_fline(void);
#endif

typedef struct
{
	uint32_t BufferSize;
	int OPM_VOL;
	int PCM_VOL;
	int MCR_VOL;
	int WindowFDDStat;
	int MIDI_SW;
	int MIDI_Type;
	int MIDI_Reset;
	char HDImage[16][MAX_PATH];
	int ToneMap;
	char ToneMapFile[MAX_PATH];
	int XVIMode;
	/* X68030: enable 256 MiB expansion RAM at $01000000-$10FFFFFF */
	int ExtMem030;
	/* 060turbo board profile: local SIMM at $10000000 + UAE MMU/FPU */
	int Accel060turbo;
	/* Local SIMM size in MiB (16/32/64/128). 0 = default 16 when accel on. */
	int LocalMemMB;
	int Sound_LPF;
	int SoundROMEO;
	int MIDIDelay;
	int MIDIAutoDelay;
	char FDDImage[2][MAX_PATH];
	int VbtnSwap;
	int JoyOrMouse;
	int NoWaitMode;
	uint8_t FrameRate;
	int FastDrawMode;      /* Skip WinDraw_DrawLine() calls when line is clean */
	int NullVideoOnSkip;   /* Send NULL video frames when frame-skipping */
	int AdjustFrameRates;
	int AudioDesyncHack;
	int MenuFontSize; /* font size of menu, 0 = normal, 1 = large */
	int joy1_select_mapping; /* used for keyboard to joypad map for P1 Select */
	int save_fdd_path;
	int save_hdd_path;
	/* Cpu clock in MHz */
	int clockmhz;
	/* RAM Size = size * 1024 * 1024 */
	int ram_size;
	/* Set controller type for each player to use
	 * 0 = Standard 2-buttons gamepad
	 * 1 = CPSF-MD (8 Buttons
	 * 2 = CPSF-SFC (8 Buttons) */
	int JOY_TYPE[2];
} Win68Conf;

extern Win68Conf Config;

void LoadConfig(void);
void SaveConfig(void);
void PropPage_Init(void);

#endif /* _WINX68K_CONFIG_H */
