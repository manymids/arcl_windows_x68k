#include "common.h"
#include "dswin.h"
#include "fmg_wrap.h"
#include "dmac.h"
#include "m68000.h"
#include "irqh.h"
#include "mercury.h"
#ifndef NO_MERCURY
#include "mercury_mu4.h"
#endif
#include <math.h>

#define MCRY_IRQ 4
#define Mcry_BufSize		48000*2

static int32_t	Mcry_WrPtr         = 0;
static int32_t	Mcry_RdPtr         = 0;
static int32_t	Mcry_SampleRate    = 44100;
static int32_t	Mcry_ClockRate     = 44100;
static int32_t	Mcry_Count         = 0;
static uint8_t	Mcry_Status     = 0;
uint8_t	Mcry_LRTiming         = 0;
static int16_t	Mcry_OutDataL   = 0;
static int16_t	Mcry_OutDataR   = 0;
static int16_t	Mcry_BufL[Mcry_BufSize];
static int16_t	Mcry_BufR[Mcry_BufSize];
static int32_t	Mcry_PreCounter    = 0;

static int16_t	Mcry_OldR, Mcry_OldL;
static int	Mcry_DMABytes      = 0;
static double Mcry_VolumeShift = 65536;
static int Mcry_SampleCnt      = 0;
static uint8_t Mcry_Vector     = 255;

extern uint32_t BusErrFlag;

uint32_t FASTCALL Mcry_IntCB(uint8_t irq)
{
	IRQH_IRQCallBack(irq);
	if ( irq==MCRY_IRQ )
		return (uint32_t)Mcry_Vector;
	return 0xffffffff;
}

void FASTCALL Mcry_Int(void)
{
	IRQH_Int(MCRY_IRQ, &Mcry_IntCB);
}

int Mcry_IsReady(void)
{
	return (Mcry_SampleCnt > 0);
}

/*
 * CH2: PCM8++ 等は M256 側で DMA→ecc080 のバイト流しが主で、OUT+EXREQ の細かい
 * 窓まで再現するとむしろ詰まりやすい。ecc090 後も ACKIG|M256 が無い OUT だけ止める。
 * （mu4 の EXPCL/EXREQ ティッカーはポート読み取り用に mercury_mu4 で動かす）
 */
int Mercury_CH2_IsReady(void)
{
	/*
	 * PCM8++ waits on CH2 progress while installing.  The older sample-clock
	 * gate can leave the driver spinning with no visible bus error, so keep
	 * Mercury DMA serviceable and let Mcry_Write buffer/drop only at audio mix.
	 */
	return 1;
}

/* Store data in the buffer for the amount of MPU clock time elapsed */
void FASTCALL Mcry_PreUpdate(uint32_t clock)
{
	Mcry_PreCounter += (Mcry_ClockRate*clock);
	while(Mcry_PreCounter>=10000000L)
	{
		Mcry_SampleCnt++;
		Mcry_PreCounter -= 10000000L;
	}
	M288_Timer(clock);
}

#ifndef NO_MERCURY
void FASTCALL Mcry_MU4AdvanceCpuCycles(uint32_t m68k_cycles)
{
	MercuryMU4_AdvanceCpuCycles(m68k_cycles);
}
#endif

/* Fill the buffer as requested by DSound */
void FASTCALL Mcry_Update(int16_t *buffer, size_t length)
{
	int data;

	if (!length) return;

	M288_Update(buffer, length);
	while (length)
	{
		if ( Mcry_WrPtr==Mcry_RdPtr ) {
			Mcry_SampleCnt = 1;
			DMA_Exec(2); DMA_Exec(2);
		}

		if (Mcry_WrPtr!=Mcry_RdPtr)
		{
			Mcry_OldL = Mcry_BufL[Mcry_RdPtr];
			Mcry_OldR = Mcry_BufR[Mcry_RdPtr];
			Mcry_RdPtr++;
			if (Mcry_RdPtr>=Mcry_BufSize) Mcry_RdPtr=0;
		}

		data = *buffer;
		data += Mcry_OldL;
		if (data>32767) data = 32767;
		else if (data<(-32768)) data = -32768;
		*(buffer++) = (int16_t)data;

		data = *buffer;
		data += Mcry_OldR;
		if (data>32767) data = 32767;
		else if (data<(-32768)) data = -32768;
		*(buffer++) = (int16_t)data;

		length--;
	}
}

/* Write one chunk of data (1word x 2ch) to the buffer */
static INLINE void Mcry_WriteOne(void)
{
	while (Mcry_Count<Mcry_SampleRate)
	{
		Mcry_BufL[Mcry_WrPtr] = (int16_t)(Mcry_OutDataL/Mcry_VolumeShift);
		Mcry_BufR[Mcry_WrPtr] = (int16_t)(Mcry_OutDataR/Mcry_VolumeShift);
		Mcry_Count += Mcry_ClockRate;
		Mcry_WrPtr++;
		if (Mcry_WrPtr>=Mcry_BufSize) Mcry_WrPtr=0;
	}
	Mcry_Count -= Mcry_SampleRate;
	if (Mcry_SampleCnt > 0)
		Mcry_SampleCnt--;
}

void FASTCALL Mcry_Write(uint32_t adr, uint8_t data)
{
	if ((adr == 0xecc080)||(adr == 0xecc081)||(adr == 0xecc000)||(adr == 0xecc001))	/* Data Port */
	{
		/* Driver/DMA may write faster than audio pacing; never drop bytes */
		if (Mcry_SampleCnt < 1)
			Mcry_SampleCnt = 1;
		if ( Mcry_Status&2 )
      {
         /* Stereo */
         if (Mcry_LRTiming)		/* Right */
         {
            if (!(Mcry_Status&8)) data=0;	/* R Mute */
            if (adr&1)			/* Low Byte */
            {
               Mcry_OutDataR = (Mcry_OutDataR&0xff00)|data;
               Mcry_LRTiming ^= 1;
               Mcry_WriteOne();
            }
            else /* High Byte */
               Mcry_OutDataR = (Mcry_OutDataR&0x00ff)|((uint16_t)data<<8);
         }
         else				/* Left */
         {
            if (!(Mcry_Status&4)) data=0;	/* L Mute */
            if (adr&1)			/* Low Byte */
            {
               Mcry_OutDataL = (Mcry_OutDataL&0xff00)|data;
               Mcry_LRTiming ^= 1;
            }
            else				/* High Byte */
               Mcry_OutDataL = (Mcry_OutDataL&0x00ff)|((uint16_t)data<<8);
         }
      }
      else
      {
         /* Mono */
			if (adr&1) /* Low Byte */
			{
				Mcry_OutDataR  = ((Mcry_Status&8)?((Mcry_OutDataR&0xff00)|data):0);
				Mcry_OutDataL  = ((Mcry_Status&4)?((Mcry_OutDataL&0xff00)|data):0);
				Mcry_LRTiming ^= 1;
				Mcry_WriteOne();
			}
			else /* High Byte */
			{
				Mcry_OutDataR = ((Mcry_Status&8)?((Mcry_OutDataR&0x00ff)|((uint16_t)data<<8)):0);
				Mcry_OutDataL = ((Mcry_Status&4)?((Mcry_OutDataL&0x00ff)|((uint16_t)data<<8)):0);
			}
		}
	}
	else if (adr == 0xecc090 || adr == 0xecc010)
	{
#ifndef NO_MERCURY
		MercuryMU4_WriteCommandHigh(data);
#endif
		Mcry_SetClock();
	}
	else if ((adr == 0xecc091)||(adr == 0xecc011))
	{
#ifndef NO_MERCURY
		MercuryMU4_WriteCommandLow(data);
#endif
		if (Mcry_Status != data)
			Mcry_Status = data;
		Mcry_SetClock();
	}
	else if ( adr== 0xecc0b1 ) /* Int Vector */
		Mcry_Vector = data;
	else if ( (adr>=0xecc0c0)&&(adr<=0xecc0c7)&&(adr&1) ) /* Full-bloom version of Mercury OPN */
		M288_Write((uint8_t)((adr>>1)&3), data);
}

uint8_t FASTCALL Mcry_Read(uint32_t adr)
{
	uint8_t ret = 0;
	if ((adr == 0xecc080)||(adr == 0xecc081)||(adr == 0xecc000)||(adr == 0xecc001))
		ret = 0xff; /* poll read: pretend FIFO non-empty / idle */
	else if ((adr == 0xecc0a1)||(adr == 0xecc021))	/* Status Port */
		ret = (uint8_t)((Mcry_Status & 0xf0) | 0x0f); /* bits3-0: look idle/ready */
	else if ((adr == 0xecc091)||(adr == 0xecc011)) {
#ifndef NO_MERCURY
		if (MercuryMU4_SawHighByteWrite())
			ret = (uint8_t)((MercuryMU4_DebugGetPortUpper() | MercuryMU4_DebugGetPortCommand()) & 0xff);
#endif
	}
	else if ((adr == 0xecc090)||(adr == 0xecc010))
	{
		ret = (Mcry_LRTiming<<3);
		Mcry_LRTiming ^= 1;
	}
	else if ( adr== 0xecc0b1 ) /* Int Vector */
		ret = Mcry_Vector;
	else if ( (adr>=0xecc0c0)&&(adr<=0xecc0c7)&&(adr&1) ) /* Full-bloom version of Mercury OPN */
		ret = M288_Read((uint8_t)((adr>>1)&3));
	else
		ret = 0xff;
	return ret;
}

/* Regenerated Clock Settings */
void Mcry_SetClock(void)
{
	int32_t newrate = 0;
	int got = 0;
#ifndef NO_MERCURY
	if (MercuryMU4_SawHighByteWrite()) {
		int hz = MercuryMU4_GetDataRateHz();
		if (hz > 0) {
			newrate = (int32_t)hz;
			got = 1;
		}
	}
#endif
	if (!got) {
		static int32_t Mcry_Clocks[8] = { 22050, 16000, 22050, 24000 };
		newrate = Mcry_Clocks[(Mcry_Status>>4)&3];
		if (Mcry_Status&0x80)
			newrate *= 2;
	}
	if (newrate != Mcry_ClockRate) {
		Mcry_ClockRate = newrate;
		Mcry_Count      = 0;
		Mcry_PreCounter = 0;
	}
}

/*
 *   Volume setting
 */
void Mcry_SetVolume(uint8_t vol)
{
	if (vol>16)
		vol=16;

	if (vol)
		Mcry_VolumeShift = pow(1.189207115, (16-vol));
	else
		Mcry_VolumeShift = 65536; /* Mute */
	M288_SetVolume(vol);
}

/*
 *   Initialization~
 */
void Mcry_Init(const char* path)
{
	memset(Mcry_BufL, 0, Mcry_BufSize*2);
	memset(Mcry_BufR, 0, Mcry_BufSize*2);

	Mcry_WrPtr = 0;
	Mcry_RdPtr = 0;
	Mcry_OutDataL = 0;
	Mcry_OutDataR = 0;
	Mcry_Status = 0;
	Mcry_SampleRate = (int32_t)44100;
	Mcry_LRTiming = 0;
	Mcry_PreCounter = 0;

	M288_Init(8000000, path);
#ifndef NO_MERCURY
	MercuryMU4_Init();
	MercuryMU4_Reset();
#endif
	Mcry_SetClock();
	Mcry_SampleCnt = 1;
}

void Mcry_Cleanup(void)
{
	M288_Cleanup();
}
