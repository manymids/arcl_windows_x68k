/*
 *  MFP.C - MFP (Multi-Function Peripheral)
 */

#include "mfp.h"
#include "irqh.h"
#include "crtc.h"
#include "m68000.h"
#include "winx68k.h"
#include "keyboard.h"
#include "x68kmemory.h"
#include "prop.h"
#if defined(PX68K_STANDALONE_FRONTEND)
#include "px68k_diag.h"
#endif
#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
#include "../m68000/musashi/m68k.h"
#endif
#if defined(HAVE_C68K) || defined(PX68K_DUAL_CPU)
#include "../m68000/c68k/c68k.h"
#endif
#if defined(PX68K_DUAL_CPU)
#include "px68k_frontend_cpu.h"
#endif

uint8_t LastKey = 0;

uint8_t MFP[24];
static uint8_t Timer_Reload[4]      = {0, 0, 0, 0};
static int32_t Timer_Tick[4]        = {0, 0, 0, 0};
static const int Timer_Prescaler[8] = {1, 10, 25, 40, 125, 160, 250, 500};

uint32_t FASTCALL MFP_IntCallback(uint8_t irq);

static uint8_t mfp_vector_for_irq(int irq)
{
	if (irq < 8)
		return (uint8_t)((MFP[MFP_VR] & 0xf0) | (15 - irq));
	return (uint8_t)((MFP[MFP_VR] & 0xf0) | (7 - (irq - 8)));
}

static uint32_t mfp_vector_base(void)
{
#if defined(PX68K_DUAL_CPU)
	if (px68k_musashi_wants_030())
		return m68k_get_reg(NULL, M68K_REG_VBR) & 0x00ffffffu;
	return 0;
#elif defined(HAVE_MUSASHI)
	return m68k_get_reg(NULL, M68K_REG_VBR) & 0x00ffffffu;
#elif defined(HAVE_C68K)
	/* 68000 X68k: VBR stays 0 until OS relocates vectors. */
	return 0;
#else
	return 0;
#endif
}

static uint32_t mfp_read_vector_target(uint8_t vect)
{
	uint32_t base = mfp_vector_base() + ((uint32_t)(vect & 0xff) << 2);
	uint32_t target = cpu_readmem24_dword(base);
	uint32_t aligned = target & 0x00fffffeu;

	/* MIDDRV may store handler+1 (e.g. $02170E0D for code at $02170E0C).
	 * Do NOT rewrite the vector table: cpu_writemem24_dword byte0 uses wm_cnt
	 * while reads use rm_main, which strips the $02 bank byte on X68k.
	 * Interrupt delivery evenizes PC in the CPU core instead. */
	if ((target & 1) && aligned >= 0x00000400u && aligned != 0x00fffffeu)
	{
#if defined(PX68K_STANDALONE_FRONTEND)
		if (px68k_diag_enabled && log_cb)
		{
			static uint32_t last_odd_log = 0xffffffffu;
			if (last_odd_log != target)
			{
				last_odd_log = target;
				log_cb(RETRO_LOG_WARN,
				       "[PX68K] MFP vector %02x odd PC %08x -> %08x (delivery, table unchanged)\n",
				       vect & 0xff, target, aligned);
			}
		}
#endif
		return aligned;
	}
	return target;
}

static int mfp_vector_is_boot_garbage(uint32_t target)
{
	uint32_t aligned = target & 0x00fffffeu;

	if (aligned == 0 || aligned == 0x00fffffeu)
		return 0;
	if (aligned >= 0x00fc0000u && aligned < 0x01000000u)
		return 0;
	if ((aligned & 0x00ffffffu) == 0x00ff0770u)
		return 1;
	if ((aligned & 0x0000ffffu) == 0x0000e008u && (aligned >> 16) < 0x00f0u)
		return 1;
	if ((aligned >> 16) == 0x03ffu || (aligned >> 16) == 0x1effu ||
	    (aligned >> 16) == 0x2700u)
		return 1;
	if ((aligned & 0x0000fff0u) == 0x00002000u && (aligned >> 16) != 0u &&
	    (aligned >> 16) < 0x010000u)
		return 1;
	if ((aligned & 0x0000fff0u) == 0x00002700u && (aligned >> 16) != 0u &&
	    (aligned >> 16) < 0x010000u)
		return 1;
	if ((aligned & 0x00ff0000u) == 0x000b0000u ||
	    (aligned & 0x00ff0000u) == 0x000f0000u)
		return 1;
	if (aligned >= 0x000bff00u && aligned < 0x000c0000u)
		return 1;
	if (aligned >= 0x00ff2000u && aligned < 0x00ff2100u)
		return 1;
	if ((aligned & 0x0000ffffu) == 0x0000e008u && aligned != 0x00fce008u)
		return 1;
	if ((aligned & 0x0000fff0u) == 0x00002000u && (aligned >> 16) != 0u)
		return 1;
	return 0;
}

static int mfp_vector_target_is_plausible(uint32_t target)
{
	uint32_t aligned = target & 0x00fffffeu;
	uint32_t ram_end = (uint32_t)Config.ram_size;

	if (aligned == 0 || aligned == 0x00fffffeu)
		return 0;
	if (mfp_vector_is_boot_garbage(aligned))
		return 0;
	if (aligned < 0x00000400u)
		return 0;
	if (aligned < ram_end)
		return 1;
	if (aligned >= 0x00fc0000u && aligned < 0x01000000u)
		return 1;
	if (aligned >= 0x00ed0000u && aligned < 0x00ed4000u)
		return 1;
	return 0;
}

static int mfp_vector_target_has_code(uint32_t target)
{
	uint32_t aligned = target & 0x00fffffeu;
	uint16_t op0;

	if (aligned >= 0x00f00000u && aligned < 0x01000000u)
		return 1; /* ROM area: accept as-is */

	op0 = (uint16_t)(((uint16_t)cpu_readmem24(aligned) << 8) |
	                 (uint16_t)cpu_readmem24(aligned + 1));
	if (op0 == 0x0000u || op0 == 0xffffu)
		return 0;

	return 1;
}

static int mfp_vector_target_is_usable(uint8_t vect, uint32_t *target_out)
{
	uint32_t target = mfp_read_vector_target(vect);
	if (target_out)
		*target_out = target;
	if (!mfp_vector_target_is_plausible(target))
		return 0;
	return mfp_vector_target_has_code(target);
}

/*
 * Plan B MFP scaffolding removed: X68030 now boots natively (VBR=0, Human68k
 * owns its own vector table).  The former mfp_defer_rom_irq_during_human68k_boot,
 * mfp_planb_hold_irq_until_hw_init and mfp_patch_ipl_timer_stub (vector-slot
 * rewriting / IRQ hold gates) suppressed the keyboard IRQ (irq=3 vector=$4c)
 * after boot.  IRQ delivery now uses only the generic mfp_vector_target_is_usable()
 * check, identical to the 68000 path.
 */

static int mfp_irq6_chain = 0;

static int mfp_raise_irq6_if_vector_ready(int irq, uint8_t flag, int offset)
{
	uint8_t vect = mfp_vector_for_irq(irq);
	uint32_t target_pc = 0;
	static uint8_t defer_log_irq = 0xff;
	static uint8_t defer_log_vect = 0;
	static uint32_t raised_log_count = 0;
	static uint8_t raised_log_irq = 0xff;
	static uint8_t raised_log_vect = 0;
	static uint32_t raised_log_target = 0;

	(void)flag;
	(void)offset;

	if (!mfp_vector_target_is_usable(vect, &target_pc))
	{
#if defined(PX68K_STANDALONE_FRONTEND)
		if (px68k_diag_enabled && log_cb && (defer_log_irq != irq || defer_log_vect != vect))
		{
			defer_log_irq = irq;
			defer_log_vect = vect;
			log_cb(RETRO_LOG_WARN,
			       "[PX68K] MFP IRQ6 deferred: irq=%d vector=%02x target=%08x (handler not ready)\n",
			       irq, vect, target_pc);
		}
#endif
		return 0;
	}

#if defined(PX68K_STANDALONE_FRONTEND)
	if (px68k_diag_enabled && log_cb)
	{
		int log_it = 0;
		if (raised_log_count < 12)
			log_it = 1;
		else if (irq != raised_log_irq || vect != raised_log_vect || target_pc != raised_log_target)
			log_it = 1;
		else if ((raised_log_count % 600) == 0)
			log_it = 1;
		if (log_it)
			log_cb(RETRO_LOG_INFO,
			       "[PX68K] MFP IRQ6 raised: irq=%d vector=%02x target=%08x (#%u)\n",
			       irq, vect, target_pc, raised_log_count + 1);
		raised_log_irq = irq;
		raised_log_vect = vect;
		raised_log_target = target_pc;
		raised_log_count++;
	}
#endif

	defer_log_irq = 0xff;
	defer_log_vect = 0;
	IRQH_Int(6, &MFP_IntCallback);
	return 1;
}

static int mfp_irq_pending(int irq, uint8_t *flag_out, int *offset_out)
{
	uint8_t flag;
	int offset = 0;

	if (irq < 8)
	{
		flag = (uint8_t)(0x80 >> irq);
		if ((MFP[MFP_IPRA] & flag) && (MFP[MFP_IMRA] & flag) && (!(MFP[MFP_ISRA] & flag)))
		{
			if (flag_out)
				*flag_out = flag;
			if (offset_out)
				*offset_out = offset;
			return 1;
		}
		return 0;
	}

	irq -= 8;
	flag = (uint8_t)(0x80 >> irq);
	offset = 1;
	if ((MFP[MFP_IPRB] & flag) && (MFP[MFP_IMRB] & flag) && (!(MFP[MFP_ISRB] & flag)))
	{
		if (flag_out)
			*flag_out = flag;
		if (offset_out)
			*offset_out = offset;
		return 1;
	}
	return 0;
}

static int mfp_any_irq_pending(void)
{
	int i;
	for (i = 0; i < 16; i++)
	{
		uint8_t flag;
		int offset;
		if (mfp_irq_pending(i, &flag, &offset))
			return 1;
	}
	return 0;
}

int MFP_StateAction(StateMem *sm, int load, int data_only)
{
	SFORMAT StateRegs[] = 
	{
		SFARRAY(MFP, 24),
	   SFVAR(LastKey),
	   SFARRAY(Timer_Reload, 4),
	   SFARRAY32(Timer_Tick, 4),

		SFEND
	};

	int ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "X68K_MFP", false);

	return ret;
}


uint32_t FASTCALL MFP_IntCallback(uint8_t irq)
{
   uint8_t flag;
   uint32_t vect;
   uint32_t target_pc;
   int offset = 0;
   IRQH_IRQCallBack(irq);
   if (irq!=6) return (uint32_t)-1;
   for (flag=0x80, vect=15; flag; flag>>=1, vect--)
   {
      if ((MFP[MFP_IPRA]&flag)&&(MFP[MFP_IMRA]&flag)&&(!(MFP[MFP_ISRA]&flag)))
         break;
   }
   if (!flag)
   {
      offset = 1;
      for (flag=0x80, vect=7; flag; flag>>=1, vect--)
      {
         if ((MFP[MFP_IPRB]&flag)&&(MFP[MFP_IMRB]&flag)&&(!(MFP[MFP_ISRB]&flag)))
            break;
      }
   }
   if (!flag)
   {
#if defined(PX68K_STANDALONE_FRONTEND)
      if (px68k_diag_enabled && log_cb)
         log_cb(RETRO_LOG_WARN, "[PX68K] MFP Int w/o Request. Returning SPURIOUS vector.\n");
#endif
#if defined(PX68K_DUAL_CPU)
      if (px68k_musashi_wants_030())
         return (uint32_t)M68K_INT_ACK_SPURIOUS;
      return (uint32_t)-1;
#elif defined(HAVE_MUSASHI)
      return (uint32_t)M68K_INT_ACK_SPURIOUS;
#else
      return (uint32_t)-1;
#endif
   }

   MFP[MFP_IPRA+offset] &= (~flag);
   if (MFP[MFP_VR]&8)
      MFP[MFP_ISRA+offset] |= flag;
   vect |= (MFP[MFP_VR]&0xf0);

   /*
    * Guard against invalid vector entries during early boot.
    * Odd handler addresses (e.g. $02170E0D) are patched to even in
    * mfp_read_vector_target() before delivery.
    */
   target_pc = mfp_read_vector_target((uint8_t)(vect & 0xff));
   if (!mfp_vector_target_is_usable((uint8_t)(vect & 0xff), &target_pc))
   {
#if defined(PX68K_STANDALONE_FRONTEND)
      if (px68k_diag_enabled && log_cb)
         log_cb(RETRO_LOG_WARN,
                "[PX68K] MFP IRQ6 deferred: vector=%02x target=%08x (handler not ready)\n",
                vect & 0xff, target_pc);
#endif
      MFP[MFP_ISRA+offset] &= (~flag);
      MFP[MFP_IPRA+offset] |= flag;
#if defined(PX68K_DUAL_CPU)
      if (px68k_musashi_wants_030())
         return (uint32_t)M68K_INT_ACK_SPURIOUS;
      return (uint32_t)C68K_INT_ACK_AUTOVECTOR;
#elif defined(HAVE_MUSASHI)
      return (uint32_t)M68K_INT_ACK_SPURIOUS;
#else
      return (uint32_t)C68K_INT_ACK_AUTOVECTOR;
#endif
   }

   if (mfp_any_irq_pending())
      mfp_irq6_chain = 1;
   return vect;
}

void MFP_RecheckInt(void)
{
   uint8_t flag;
   int pending_irq;
   int offset;
   IRQH_IRQCallBack(6);
   for (pending_irq = 0; pending_irq < 16; pending_irq++)
   {
      if (!mfp_irq_pending(pending_irq, &flag, &offset))
         continue;
      if (mfp_raise_irq6_if_vector_ready(pending_irq, flag, offset))
         return;
   }
}

void MFP_Int(int irq)
{
	uint8_t flag = 0x80;
	if (irq<8)
	{
		flag >>= irq;
		if (MFP[MFP_IERA]&flag)
		{
			MFP[MFP_IPRA] |= flag;
			if ((MFP[MFP_IMRA]&flag)&&(!(MFP[MFP_ISRA]&flag)))
			{
				mfp_raise_irq6_if_vector_ready(irq, flag, 0);
			}
		}
	}
	else
	{
		irq -= 8;
		flag >>= irq;
		if (MFP[MFP_IERB]&flag)
		{
			MFP[MFP_IPRB] |= flag;
			if ((MFP[MFP_IMRB]&flag)&&(!(MFP[MFP_ISRB]&flag)))
			{
				mfp_raise_irq6_if_vector_ready(irq + 8, flag, 1);
			}
		}
	}
}

void MFP_Init(void)
{
	int i;
	static const uint8_t initregs[24] = {
		0x7b, 0x06, 0x00, 0x18, 0x3e, 0x00, 0x00, 0x00,
		0x00, 0x18, 0x3e, 0x40, 0x08, 0x01, 0x77, 0x01,
		0x0d, 0xc8, 0x14, 0x00, 0x88, 0x01, 0x81, 0x00
	};
	memcpy(MFP, initregs, 24);
	for (i=0; i<4; i++)
      Timer_Tick[i] = 0;
}

static uint8_t GetGPIP(void)
{
	uint8_t ret = 0x20; /* bit 5 is always 1 */
	int hpos    = (int)(ICount % HSYNC_CLK);

	if ((vline >= CRTC_VSTART) && (vline < CRTC_VEND))
		ret     |= 0x13;
	else
		ret     |= 0x03;

	if (CRTC_Regs[0x01] != 0 &&
	    (hpos >= ((int)CRTC_Regs[0x05] * HSYNC_CLK / CRTC_Regs[0x01])) &&
	    (hpos < ((int)CRTC_Regs[0x07] * HSYNC_CLK / CRTC_Regs[0x01])))
		ret     &= 0x7f;
	else
		ret     |= 0x80;

	if (vline != CRTC_IntLine)
		ret     |= 0x40;
	return ret;
}

uint8_t FASTCALL MFP_Read(uint32_t adr)
{
   if (adr > 0xe8802f)
      return 0;

   if (adr&1)
   {
      uint8_t reg = (uint8_t)((adr&0x3f)>>1);

      switch(reg)
      {
         case MFP_GPIP:
            return GetGPIP();
         case MFP_UDR:
               KeyIntFlag = 0;
               return LastKey;
         case MFP_RSR:
               if (KeyBufRP != KeyBufWP)
                  return MFP[reg] & 0x7f;
               return MFP[reg] | 0x80;
         default:
               break;
      }
      return MFP[reg];
   }
   return 0xff;
}

void FASTCALL MFP_Write(uint32_t adr, uint8_t data)
{
   if (adr>0xe8802f)
      return;

   if ((adr & 1) != 0)
   {
      uint8_t reg = (uint8_t)((adr&0x3f)>>1);

      switch(reg)
      {
         case MFP_IERA:
         case MFP_IERB:
            MFP[reg]    = data;
            MFP[reg+2] &= data;  /* Prohibited items drop IPRA/B */
            MFP_RecheckInt();
            break;
         case MFP_IPRA:
         case MFP_IPRB:
         case MFP_ISRA:
         case MFP_ISRB:
            MFP[reg] &= data;
            MFP_RecheckInt();
            break;
         case MFP_IMRA:
         case MFP_IMRB:
            MFP[reg] = data;
            MFP_RecheckInt();
            break;
         case MFP_TADR:
            Timer_Reload[0] = MFP[reg] = data;
            break;
         case MFP_TBDR:
            Timer_Reload[1] = MFP[reg] = data;
            break;
         case MFP_TCDR:
            Timer_Reload[2] = MFP[reg] = data;
            break;
         case MFP_TDDR:
            Timer_Reload[3] = MFP[reg] = data;
            break;
         case MFP_TSR:
            MFP[reg] = data | 0x80; /* Tx is always enabled */
            break;
         case MFP_UDR:
            break;
         case MFP_TACR:
         case MFP_TBCR:
         case MFP_TCDCR:
         default:
            MFP[reg] = data;
            break;
      }
   }
}

void FASTCALL MFP_Timer(int32_t clock)
{
   static const int TimerInt[4] = { 2, 7, 10, 11 };
   int chan;

   if (mfp_irq6_chain)
   {
      mfp_irq6_chain = 0;
      MFP_RecheckInt();
   }

   for (chan = 0; chan < 4; chan++)
   {
      int mode;

      switch (chan)
      {
         case 2:
            mode = MFP[MFP_TCDCR] >> 4;
            break;

         case 3:
            mode = MFP[MFP_TCDCR];
            break;

         default:
            mode = MFP[MFP_TACR + chan];
            break;
      }

      if (!((chan == 0) && (mode & 8)) && (mode & 7))
      {
         int             t = Timer_Prescaler[mode & 7];
         Timer_Tick[chan] += clock;

         while (Timer_Tick[chan] >= t)
         {
            Timer_Tick[chan] -= t;
            MFP[MFP_TADR + chan]--;
            if (MFP[MFP_TADR + chan] == 0)
            {
               MFP[MFP_TADR + chan] = Timer_Reload[chan];
               MFP_Int(TimerInt[chan]);
            }
         }
      }
   }
}

void FASTCALL MFP_TimerA(void)
{
	if ((MFP[MFP_TACR] & 15) == 8)
   {
      if (MFP[MFP_AER] & 0x10)
      {
         if (vline == CRTC_VSTART)
            MFP[MFP_TADR]--;
      }
      else
      {
         if (CRTC_VEND >= VLINE_TOTAL)
         {
            if ((long)vline == (VLINE_TOTAL - 1))
               MFP[MFP_TADR]--;
         }
         else
         {
            if (vline == CRTC_VEND)
               MFP[MFP_TADR]--;
         }
      }
      if (!MFP[MFP_TADR])
      {
         MFP[MFP_TADR] = Timer_Reload[0];
         MFP_Int(2);
      }
   }
}
