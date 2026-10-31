/*
 *  IRQH.C - IRQ Handler
 */

#include "common.h"
#include "../m68000/m68000.h"
#include "irqh.h"
#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
#include "../m68000/musashi/m68k.h"
#endif
#if defined(HAVE_C68K) || defined(PX68K_DUAL_CPU)
#include "../m68000/c68k/c68k.h"
#endif
#if defined(PX68K_DUAL_CPU)
#include "px68k_frontend_cpu.h"
#endif

#if defined (HAVE_CYCLONE)
extern struct Cyclone m68k;
typedef int32_t  FASTCALL C68K_INT_CALLBACK(int32_t level);
#elif defined (HAVE_MUSASHI) || defined (HAVE_C68K) || defined(PX68K_DUAL_CPU)
typedef int32_t  FASTCALL C68K_INT_CALLBACK(int32_t level);
#endif /* HAVE_CYCLONE */ /* HAVE_MUSASHI */

static uint8_t	IRQH_IRQ[8];
static void	*IRQH_CallBack[8];

int IRQH_StateAction(StateMem *sm, int load, int data_only)
{
	SFORMAT StateRegs[] = 
	{
		SFARRAY(IRQH_IRQ, 8),

		SFEND
	};

	int ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "X68K_IRQH", false);

	return ret;
}

void IRQH_Init(void)
{
	memset(IRQH_IRQ, 0, 8);
}

static uint32_t FASTCALL IRQH_DefaultVector(uint8_t irq)
{
	IRQH_IRQCallBack(irq);
	return -1;
}


void IRQH_IRQCallBack(uint8_t irq)
{
	IRQH_IRQ[irq&7] = 0;
	int i;

#if defined (HAVE_CYCLONE)
	m68k.irq =0;
#elif defined(PX68K_DUAL_CPU)
	m68000_set_irq_line(0, 0);
#elif defined (HAVE_C68K)
	C68k_Set_IRQ(&C68K, 0);
#elif defined (HAVE_MUSASHI)
	m68k_set_irq(0);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */

	for (i=7; i>0; i--)
	{
		if (IRQH_IRQ[i])
		{
#if defined (HAVE_CYCLONE)
			m68k.irq = i;
#elif defined(PX68K_DUAL_CPU)
			m68000_set_irq_line(i, 1);
#elif defined (HAVE_C68K)
			C68k_Set_IRQ(&C68K, i);
#elif defined (HAVE_MUSASHI)
			m68k_set_irq(i);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
			return;
		}
	}
}

void IRQH_Int(uint8_t irq, void* handler)
{
	int i;
	IRQH_IRQ[irq&7] = 1;
	if (handler==NULL)
		IRQH_CallBack[irq&7] = &IRQH_DefaultVector;
	else
		IRQH_CallBack[irq&7] = handler;
	for (i=7; i>0; i--)
	{
		if (IRQH_IRQ[i])
		{
#if defined (HAVE_CYCLONE)

			m68k.irq = i;
#elif defined(PX68K_DUAL_CPU)
			m68000_set_irq_line(i, 1);
#elif defined (HAVE_C68K)
			C68k_Set_IRQ(&C68K, i);
#elif defined (HAVE_MUSASHI)
			m68k_set_irq(i);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
			return;
		}
	}
}

int32_t my_irqh_callback(int32_t level)
{
   int i;
   C68K_INT_CALLBACK *func = IRQH_CallBack[level&7];
   int vect;

   if (!func)
      vect = -1;
   else
      vect = (func)(level&7);

#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
   if (vect == 0)
      vect = (int)M68K_INT_ACK_SPURIOUS;
#endif

#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
#if defined(PX68K_DUAL_CPU)
   if ((px68k_musashi_wants_030() || px68k_cpu_use_uae060()) &&
#endif
       (level & 7) == 6 && vect == (int)M68K_INT_ACK_AUTOVECTOR)
      vect = (int)M68K_INT_ACK_SPURIOUS;
#endif

   for (i=7; i>0; i--)
   {
      if (IRQH_IRQ[i])
      {
#if defined (HAVE_CYCLONE)
         m68k.irq = i;
#elif defined(PX68K_DUAL_CPU)
         m68000_set_irq_line(i, 1);
#elif defined (HAVE_C68K)
         C68k_Set_IRQ(&C68K, i);
#elif defined (HAVE_MUSASHI)
         m68k_set_irq(i);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
         break;
      }
   }

   return (int32_t)vect;
}
