/******************************************************************************

	m68000.c

	M68000 CPUインタフェース関数

******************************************************************************/

#include "m68000.h"

#if defined (HAVE_CYCLONE)
struct Cyclone m68k;
#elif defined (HAVE_C68K)
#include "c68k/c68k.h"
#elif defined (HAVE_MUSASHI)
#include "musashi/m68k.h"
#include "musashi/m68kcpu.h"
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
#include "musashi/m68k030_atc.h"
extern m68k030_atc *m68ki_030_test_atc_state(void);
#endif
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */

#include "../x68k/x68kmemory.h"
#include "../libretro/prop.h"
#if defined(PX68K_STANDALONE_FRONTEND)
#include "px68k_frontend_cpu.h"
#endif

#if !defined(PX68K_DUAL_CPU)
int m68000_ICountBk;
int ICount;
#endif

int m68000_StateAction(StateMem *sm, int load, int data_only)
{
#ifdef HAVE_C68K
	int ret = 0;
	uint32_t pc = 0;
	SFORMAT StateRegs[] = 
	{
		SFVARN(C68K.D[0], "D0"),
		SFVARN(C68K.D[1], "D1"),
		SFVARN(C68K.D[2], "D2"),
		SFVARN(C68K.D[3], "D3"),
		SFVARN(C68K.D[4], "D4"),
		SFVARN(C68K.D[5], "D5"),
		SFVARN(C68K.D[6], "D6"),
		SFVARN(C68K.D[7], "D7"),

		SFVARN(C68K.A[0], "A0"),
		SFVARN(C68K.A[1], "A1"),
		SFVARN(C68K.A[2], "A2"),
		SFVARN(C68K.A[3], "A3"),
		SFVARN(C68K.A[4], "A4"),
		SFVARN(C68K.A[5], "A5"),
		SFVARN(C68K.A[6], "A6"),
		SFVARN(C68K.A[7], "A7"),

		SFVARN(C68K.flag_C, "flag_C"),
		SFVARN(C68K.flag_V, "flag_V"),
		SFVARN(C68K.flag_notZ, "flag_notZ"),
		SFVARN(C68K.flag_X, "flag_X"),
		SFVARN(C68K.flag_I, "flag_I"),
		SFVARN(C68K.flag_S, "flag_S"),

		SFVARN(C68K.USP, "USP"),

		SFVARN(pc, "PC"),

		SFVARN(C68K.Status, "status"),
		SFVARN(C68K.IRQLine, "IRQLine"),

		SFVARN(C68K.CycleToDo, "CycleToDo"),
		SFVARN(C68K.CycleIO, "CycleIO"),
		SFVARN(C68K.CycleSup, "CycleSup"),
		SFVARN(C68K.dirty1, "dirtyflag"),

		SFEND
	};

	if (!load)
		pc = m68000_get_reg(M68K_PC);

	ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "X68K_CPU", false);

	if (load)
		m68000_set_reg(M68K_PC, pc);

	return ret;
#endif
#ifdef HAVE_MUSASHI
	int ret = 0;
	uint32_t tmp32[20];

	SFORMAT StateRegs[] =
	{
		SFVARN(tmp32[0], "M68K_REG_D0"),
		SFVARN(tmp32[1], "M68K_REG_D1"),
		SFVARN(tmp32[2], "M68K_REG_D2"),
		SFVARN(tmp32[3], "M68K_REG_D3"),
		SFVARN(tmp32[4], "M68K_REG_D4"),
		SFVARN(tmp32[5], "M68K_REG_D5"),
		SFVARN(tmp32[6], "M68K_REG_D6"),
		SFVARN(tmp32[7], "M68K_REG_D7"),
		SFVARN(tmp32[8], "M68K_REG_A0"),
		SFVARN(tmp32[9], "M68K_REG_A1"),
		SFVARN(tmp32[10], "M68K_REG_A2"),
		SFVARN(tmp32[11], "M68K_REG_A3"),
		SFVARN(tmp32[12], "M68K_REG_A4"),
		SFVARN(tmp32[13], "M68K_REG_A5"),
		SFVARN(tmp32[14], "M68K_REG_A6"),
		SFVARN(tmp32[15], "M68K_REG_A7"),
		SFVARN(tmp32[16], "M68K_REG_PC"),
		SFVARN(tmp32[17], "M68K_REG_SR"),
		SFVARN(tmp32[18], "M68K_REG_USP"),
		SFVARN(tmp32[19], "M68K_REG_ISP"),

		SFVAR(m68ki_cpu.c_flag),
		SFVAR(m68ki_cpu.v_flag),
		SFVAR(m68ki_cpu.not_z_flag),
		SFVAR(m68ki_cpu.n_flag),
		SFVAR(m68ki_cpu.x_flag),
		SFVAR(m68ki_cpu.m_flag),
		SFVAR(m68ki_cpu.s_flag),
		
		SFVAR(m68ki_cpu.int_level),
		SFVAR(m68ki_cpu.stopped),
		SFVAR(m68ki_remaining_cycles),

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		SFVAR(m68ki_cpu.vbr),
		SFVAR(m68ki_cpu.sfc),
		SFVAR(m68ki_cpu.dfc),
		SFVAR(m68ki_cpu.mmu_tc),
		SFVAR(m68ki_cpu.mmu_crp_aptr),
		SFVAR(m68ki_cpu.mmu_crp_limit),
		SFVAR(m68ki_cpu.mmu_srp_aptr),
		SFVAR(m68ki_cpu.mmu_srp_limit),
		SFVAR(m68ki_cpu.mmu030_tt0),
		SFVAR(m68ki_cpu.mmu030_tt1),
		SFVAR(m68ki_cpu.mmu_sr),
		SFVAR(m68ki_cpu.pmmu_enabled),
		SFVAR(m68ki_cpu.mmu030_resume_pc),
		SFVAR(m68ki_cpu.mmu030_resume_address),
		SFVAR(m68ki_cpu.mmu030_resume_value),
		SFVAR(m68ki_cpu.mmu030_resume_meta),
		SFVAR(m68ki_cpu.mmu030_replay_address),
		SFVAR(m68ki_cpu.mmu030_replay_value),
		SFVAR(m68ki_cpu.mmu030_replay_meta),
		SFVAR(m68ki_cpu.mmu030_replay2_address),
		SFVAR(m68ki_cpu.mmu030_replay2_value),
		SFVAR(m68ki_cpu.mmu030_replay2_meta),
		SFVAR(m68ki_cpu.mmu030_replay_run_base),
		SFVAR(m68ki_cpu.mmu030_replay_run_meta),
		SFVAR(m68ki_cpu.mmu030_replay_run_count),
		SFVAR(m68ki_cpu.mmu030_replay_run_index),
		SFARRAYN(m68ki_cpu.mmu030_replay_run_values, sizeof(m68ki_cpu.mmu030_replay_run_values), "MMU030_REPLAY_RUN"),
		SFARRAYN(m68ki_cpu.mmu030_restart_pool, sizeof(m68ki_cpu.mmu030_restart_pool), "MMU030_RESTART_POOL"),
		SFVAR(m68ki_cpu.mmu030_restart_generation),
		SFARRAYN(m68ki_cpu.mmu030_suspended, sizeof(m68ki_cpu.mmu030_suspended), "MMU030_SUSPENDED"),
		SFARRAYN(m68ki_cpu.mmu030_deferred_trace, sizeof(m68ki_cpu.mmu030_deferred_trace), "MMU030_DEFERRED_TRACE"),
		SFVAR(m68ki_cpu.mmu030_replay_journal_count),
		SFVAR(m68ki_cpu.mmu030_replay_journal_index),
		SFVAR(m68ki_cpu.mmu030_manual_pc),
		SFVAR(m68ki_cpu.mmu030_manual_address),
		SFVAR(m68ki_cpu.mmu030_manual_value),
		SFVAR(m68ki_cpu.mmu030_manual_meta),
		SFVAR(m68ki_cpu.mmu030_manual_fetch_pc),
		SFVAR(m68ki_cpu.mmu030_manual_fetch_address),
		SFVAR(m68ki_cpu.mmu030_manual_fetch_value),
		SFVAR(m68ki_cpu.mmu030_manual_fetch_valid),
		SFARRAYN(m68ki_cpu.mmu030_replay_journal, sizeof(m68ki_cpu.mmu030_replay_journal), "MMU030_REPLAY_JOURNAL"),
		SFARRAYN(m68ki_030_test_atc_state(), sizeof(m68k030_atc), "MMU030_ATC"),
#endif

		SFEND
	};

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	/* Older named state chunks lack MMU fields; default them before loading. */
	if (load) {
		m68ki_cpu.vbr=m68ki_cpu.sfc=m68ki_cpu.dfc=0;
		m68ki_cpu.mmu_tc=m68ki_cpu.mmu_crp_aptr=m68ki_cpu.mmu_crp_limit=0;
		m68ki_cpu.mmu_srp_aptr=m68ki_cpu.mmu_srp_limit=0;
		m68ki_cpu.mmu030_tt0=m68ki_cpu.mmu030_tt1=0;
		m68ki_cpu.mmu_sr=0; m68ki_cpu.pmmu_enabled=0;
		m68ki_cpu.mmu030_split_meta=m68ki_cpu.mmu030_resume_meta=0;
		m68ki_cpu.mmu030_resume_pc=m68ki_cpu.mmu030_resume_address=m68ki_cpu.mmu030_resume_value=0;
		m68ki_cpu.mmu030_read_count=m68ki_cpu.mmu030_replay_address=m68ki_cpu.mmu030_replay_value=m68ki_cpu.mmu030_replay_meta=0;
		m68ki_cpu.mmu030_replay2_address=m68ki_cpu.mmu030_replay2_value=m68ki_cpu.mmu030_replay2_meta=0;
		m68ki_cpu.mmu030_replay_run_count=m68ki_cpu.mmu030_replay_run_index=0;
		m68ki_cpu.mmu030_restart_generation=0;
		m68ki_cpu.mmu030_interrupt_token=0;
		m68ki_cpu.mmu030_journal_count=m68ki_cpu.mmu030_replay_journal_count=m68ki_cpu.mmu030_replay_journal_index=0;
		m68ki_cpu.mmu030_manual_pc=m68ki_cpu.mmu030_manual_address=m68ki_cpu.mmu030_manual_value=m68ki_cpu.mmu030_manual_meta=0;
		m68ki_cpu.mmu030_manual_fetch_pc=m68ki_cpu.mmu030_manual_fetch_address=m68ki_cpu.mmu030_manual_fetch_value=m68ki_cpu.mmu030_manual_fetch_valid=0;
		memset(m68ki_cpu.mmu030_restart_pool,0,sizeof(m68ki_cpu.mmu030_restart_pool));
		memset(m68ki_cpu.mmu030_suspended,0,sizeof(m68ki_cpu.mmu030_suspended));
		memset(m68ki_cpu.mmu030_deferred_trace,0,sizeof(m68ki_cpu.mmu030_deferred_trace));
		memset(m68ki_030_test_atc_state(),0,sizeof(m68k030_atc));
	}
#endif

	if (!load)
	{
		tmp32[0] = m68k_get_reg(NULL, M68K_REG_D0);
		tmp32[1] = m68k_get_reg(NULL, M68K_REG_D1);
		tmp32[2] = m68k_get_reg(NULL, M68K_REG_D2);
		tmp32[3] = m68k_get_reg(NULL, M68K_REG_D3);
		tmp32[4] = m68k_get_reg(NULL, M68K_REG_D4);
		tmp32[5] = m68k_get_reg(NULL, M68K_REG_D5);
		tmp32[6] = m68k_get_reg(NULL, M68K_REG_D6);
		tmp32[7] = m68k_get_reg(NULL, M68K_REG_D7);
		tmp32[8] = m68k_get_reg(NULL, M68K_REG_A0);
		tmp32[9] = m68k_get_reg(NULL, M68K_REG_A1);
		tmp32[10] = m68k_get_reg(NULL, M68K_REG_A2);
		tmp32[11] = m68k_get_reg(NULL, M68K_REG_A3);
		tmp32[12] = m68k_get_reg(NULL, M68K_REG_A4);
		tmp32[13] = m68k_get_reg(NULL, M68K_REG_A5);
		tmp32[14] = m68k_get_reg(NULL, M68K_REG_A6);
		tmp32[15] = m68k_get_reg(NULL, M68K_REG_A7);
		tmp32[16] = m68k_get_reg(NULL, M68K_REG_PC);
		tmp32[17] = m68k_get_reg(NULL, M68K_REG_SR);
		tmp32[18] = m68k_get_reg(NULL, M68K_REG_USP);
		tmp32[19] = m68k_get_reg(NULL, M68K_REG_ISP);
	}

	ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "MUSASHI_CPU", false);

	if (load)
	{
		m68k_set_reg(M68K_REG_D0, tmp32[0]);
		m68k_set_reg(M68K_REG_D1, tmp32[1]);
		m68k_set_reg(M68K_REG_D2, tmp32[2]);
		m68k_set_reg(M68K_REG_D3, tmp32[3]);
		m68k_set_reg(M68K_REG_D4, tmp32[4]);
		m68k_set_reg(M68K_REG_D5, tmp32[5]);
		m68k_set_reg(M68K_REG_D6, tmp32[6]);
		m68k_set_reg(M68K_REG_D7, tmp32[7]);
		m68k_set_reg(M68K_REG_A0, tmp32[8]);
		m68k_set_reg(M68K_REG_A1, tmp32[9]);
		m68k_set_reg(M68K_REG_A2, tmp32[10]);
		m68k_set_reg(M68K_REG_A3, tmp32[11]);
		m68k_set_reg(M68K_REG_A4, tmp32[12]);
		m68k_set_reg(M68K_REG_A5, tmp32[13]);
		m68k_set_reg(M68K_REG_A6, tmp32[14]);
		m68k_set_reg(M68K_REG_A7, tmp32[15]);
		m68k_set_reg(M68K_REG_PC, tmp32[16]);
		m68k_set_reg(M68K_REG_SR, tmp32[17]);
		m68k_set_reg(M68K_REG_USP, tmp32[18]);
		m68k_set_reg(M68K_REG_ISP, tmp32[19]);
	};

	return ret;
#endif
}

#if defined (HAVE_CYCLONE)

unsigned int read8(unsigned int a) {
	return (unsigned int) cpu_readmem24(a);
}

unsigned int read16(unsigned int a) {
	return (unsigned int) cpu_readmem24_word(a);
}

unsigned int MyCheckPc(unsigned int pc)
{
  pc-= m68k.membase; /* Get the real program counter */
  if (pc <= 0xbfffff) 			       					{ m68k.membase=(int) MEM; return m68k.membase+pc; }
  if ((pc >= 0xfc0000) && (pc <= 0xffffff))	{ m68k.membase=(int) IPL - 0xfc0000; return m68k.membase+pc; }
  if ((pc >= 0xc00000) && (pc <= 0xc7ffff)) m68k.membase=(int) GVRAM - 0xc00000;
  if ((pc >= 0xe00000) && (pc <= 0xe7ffff))	m68k.membase=(int) TVRAM - 0xe00000;
  if ((pc >= 0xea0000) && (pc <= 0xea1fff))	m68k.membase=(int) SCSIIPL - 0xea0000;
  if ((pc >= 0xed0000) && (pc <= 0xed3fff))	m68k.membase=(int) SRAM - 0xed0000;
  if ((pc >= 0xf00000) && (pc <= 0xfbffff))	m68k.membase=(int) FONT - 0xf00000;
  return m68k.membase+pc; /* New program counter */
}

#elif defined (HAVE_MUSASHI)
#if M68K_EMULATE_060
/* The shared X68000 word/long accessors reject odd addresses before memory
 * or watchpoint dispatch. A 060 permits unaligned ordinary data: use ordered
 * byte accesses, applying the machine bus mask to each beat. MMU/fault restart
 * semantics remain outside this frontend bridge (P4). */
static uint32_t musashi060_read_unaligned(uint32_t address, unsigned size)
{
	uint32_t value = 0;
	unsigned i;
	for (i = 0; i < size; ++i)
		value = (value << 8) | cpu_readmem24((address + i) & m68ki_cpu.address_mask);
	return value;
}

static void musashi060_write_unaligned(uint32_t address, uint32_t value, unsigned size)
{
	unsigned i;
	for (i = 0; i < size; ++i)
		cpu_writemem24((address + i) & m68ki_cpu.address_mask,
		                (value >> (8 * (size - 1 - i))) & 0xff);
}
#endif
#if M68K_EMULATE_060_FPU
#include "../x68k/fpu060_bus_map.h"
static void musashi_fp_bus_halted(const m68k_fpu060_bus_diagnostic *d) {
    if(log_cb) log_cb(RETRO_LOG_ERROR,
        "[060 FPU] CPU halted: unsafe bus replay pc=%08x logical=%08x fslw=%08x physical=%08x known=%u kind=%u width=%u write=%u attempts=%u completed=%u unsafe=%u/%u\n",
        d->instruction_pc,d->fault_address,d->fslw,d->physical_address,d->physical_known,
        d->bus_kind,d->width,d->write,d->attempts,d->completed,d->unsafe_attempts,d->unsafe_completed);
}
static void musashi_fp_bus_begin(uint32_t a,unsigned n,unsigned wr) {
    unsigned kind;
    uint32_t ram;
    /* begin/end are no-ops while observation is inactive. Keep actual guest
     * accesses unchanged; opword (2) and FPU (1) still observe every transfer. */
    if(!m68ki_cpu.fpu060_bus_tracking) return;
    ram=MEM ? (uint32_t)Config.ram_size : 0;
    if(px68k_fpu060_bus_main_ram(a,n,ram)) kind=M68K_FPU060_BUS_RAM;
    else kind=px68k_fpu060_bus_classify(a,n,ram,
        px68k_extmem_active(),px68k_localmem_active() ? px68k_localmem_size() : 0);
    m68k_fpu060_bus_begin(a,n,wr,kind);
}
#define MUSASHI_FP_BUS_BEGIN(a,n,w) musashi_fp_bus_begin(a,n,w)
#define MUSASHI_FP_BUS_END() do { if(m68ki_cpu.fpu060_bus_tracking) m68k_fpu060_bus_end(); } while(0)
#else
#define MUSASHI_FP_BUS_BEGIN(a,n,w) ((void)0)
#define MUSASHI_FP_BUS_END() ((void)0)
#endif
uint32_t m68k_read_memory_8(uint32_t address) {
    uint32_t value;
    MUSASHI_FP_BUS_BEGIN(address,1,0);
    value=(uint32_t)cpu_readmem24(address);
    MUSASHI_FP_BUS_END();return value;
}
void m68k_write_memory_8(uint32_t address,uint32_t data) {
    MUSASHI_FP_BUS_BEGIN(address,1,1);
    cpu_writemem24(address,data);
    MUSASHI_FP_BUS_END();
}
uint32_t m68k_read_memory_16(uint32_t address) {
    uint32_t value;
    MUSASHI_FP_BUS_BEGIN(address,2,0);
#if M68K_EMULATE_060
    if((address&1) && CPU_TYPE_IS_060(CPU_TYPE)) value=musashi060_read_unaligned(address,2);
    else
#endif
    value=(uint32_t)cpu_readmem24_word(address);
    MUSASHI_FP_BUS_END();return value;
}
void m68k_write_memory_16(uint32_t address,uint32_t data) {
    MUSASHI_FP_BUS_BEGIN(address,2,1);
#if M68K_EMULATE_060
    if((address&1) && CPU_TYPE_IS_060(CPU_TYPE)) musashi060_write_unaligned(address,data,2);
    else
#endif
    cpu_writemem24_word(address,data);
    MUSASHI_FP_BUS_END();
}
uint32_t m68k_read_memory_32(uint32_t address) {
    uint32_t value;
    MUSASHI_FP_BUS_BEGIN(address,4,0);
#if M68K_EMULATE_060
    if((address&1) && CPU_TYPE_IS_060(CPU_TYPE)) value=musashi060_read_unaligned(address,4);
    else
#endif
    value=(uint32_t)cpu_readmem24_dword(address);
    MUSASHI_FP_BUS_END();return value;
}
void m68k_write_memory_32(uint32_t address,uint32_t data) {
    MUSASHI_FP_BUS_BEGIN(address,4,1);
#if M68K_EMULATE_060
    if((address&1) && CPU_TYPE_IS_060(CPU_TYPE)) musashi060_write_unaligned(address,data,4);
    else
#endif
    cpu_writemem24_dword(address,data);
    MUSASHI_FP_BUS_END();
}

#endif /* HAVE_CYCLONE */ /* HAVE_MUSASHI */


/******************************************************************************
	M68000インタフェース関数
******************************************************************************/

/*--------------------------------------------------------
	CPU初期化
--------------------------------------------------------*/
#if !defined (HAVE_MUSASHI)
int32_t my_irqh_callback(int32_t level);
#endif

void m68000_init(void)
{
#if defined (HAVE_CYCLONE)

	m68k.read8  = read8;
	m68k.read16 = read16;
	m68k.read32 = cpu_readmem24_dword;

	m68k.fetch8  = read8;
	m68k.fetch16 = read16;
	m68k.fetch32 = cpu_readmem24_dword;

	m68k.write8  = cpu_writemem24;
	m68k.write16 = cpu_writemem24_word;
	m68k.write32 = cpu_writemem24_dword;

	m68k.checkpc = MyCheckPc;

	m68k.IrqCallback = my_irqh_callback;

	CycloneInit();

#elif defined (HAVE_C68K)
    C68k_Init(&C68K, my_irqh_callback);
#if defined(PX68K_STANDALONE_FRONTEND) && !defined(PX68K_DUAL_CPU)
    px68k_frontend_apply_machine();
#endif
    C68k_Set_ReadB(&C68K, cpu_readmem24);
    C68k_Set_ReadW(&C68K, cpu_readmem24_word);
    C68k_Set_WriteB(&C68K, cpu_writemem24);
    C68k_Set_WriteW(&C68K, cpu_writemem24_word);
	C68k_Set_Fetch(&C68K, 0x000000, 0xbfffff, (uintptr_t)MEM);
    C68k_Set_Fetch(&C68K, 0xc00000, 0xc7ffff, (uintptr_t)GVRAM);
    C68k_Set_Fetch(&C68K, 0xe00000, 0xe7ffff, (uintptr_t)TVRAM);
    C68k_Set_Fetch(&C68K, 0xea0000, 0xea1fff, (uintptr_t)SCSIIPL);
    C68k_Set_Fetch(&C68K, 0xed0000, 0xed3fff, (uintptr_t)SRAM);
    C68k_Set_Fetch(&C68K, 0xf00000, 0xfbffff, (uintptr_t)FONT);
    C68k_Set_Fetch(&C68K, 0xfc0000, 0xffffff, (uintptr_t)IPL);
#elif defined (HAVE_MUSASHI)
    m68k_init();
#if M68K_EMULATE_060_FPU
    m68k_set_fpu060_bus_halt_callback(musashi_fp_bus_halted);
#endif
#if defined(PX68K_DUAL_CPU)
    if ((Config.XVIMode & 3) == 3)
        m68k_set_cpu_type(M68K_CPU_TYPE_68030);
    else
        m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68ki_cpu.address_mask = 0x00ffffffu;
#else
    /* Boot with model that matches machine mode to avoid runtime switching. */
    if ((Config.XVIMode & 3) == 3)
        m68k_set_cpu_type(M68K_CPU_TYPE_68030);
    else
        m68k_set_cpu_type(M68K_CPU_TYPE_68000);
#endif
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}


/*--------------------------------------------------------
	CPUリセット
--------------------------------------------------------*/

void m68000_reset(void)
{
#if defined (HAVE_CYCLONE)
	CycloneReset(&m68k);
	m68k.state_flags = 0; /* Go to default state (not stopped, halted, etc.) */
	m68k.srh = 0x27; /* Set supervisor mode */
#elif defined (HAVE_C68K)
	C68k_Reset(&C68K);
#elif defined (HAVE_MUSASHI)
	m68k_pulse_reset();
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}


/*--------------------------------------------------------
	CPU停止
--------------------------------------------------------*/

void m68000_exit(void)
{
}


/*--------------------------------------------------------
	CPU実行
--------------------------------------------------------*/

int m68000_execute(int cycles)
{	
#if defined (HAVE_CYCLONE)
	m68k.cycles = cycles;
	CycloneRun(&m68k);
	return m68k.cycles ;
#elif defined (HAVE_C68K)
	return C68k_Exec(&C68K, cycles);
#elif defined (HAVE_MUSASHI)
        return m68k_execute(cycles);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}



/*--------------------------------------------------------
	割り込み処理
--------------------------------------------------------*/

void m68000_set_irq_line(int irqline, int state)
{
#if defined (HAVE_CYCLONE)
	m68k.irq = irqline;
#elif defined (HAVE_C68K)
	C68k_Set_IRQ(&C68K, irqline);
#elif defined (HAVE_MUSASHI)
	m68k_set_irq(irqline);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}

/*--------------------------------------------------------
	レジスタ取得
--------------------------------------------------------*/

uint32_t m68000_get_reg(int regnum)
{
#if defined (HAVE_CYCLONE)
	switch (regnum)
	{
		case M68K_PC: return m68k.pc - m68k.membase;
		case M68K_SR: return CycloneGetSr(&m68k);
		case M68K_D0: return m68k.d[0];
		case M68K_D1: return m68k.d[1];
		case M68K_D2: return m68k.d[2];
		case M68K_D3: return m68k.d[3];
		case M68K_D4: return m68k.d[4];
		case M68K_D5: return m68k.d[5];
		case M68K_D6: return m68k.d[6];
		case M68K_D7: return m68k.d[7];
		case M68K_A0: return m68k.a[0];
		case M68K_A1: return m68k.a[1];
		case M68K_A2: return m68k.a[2];
		case M68K_A3: return m68k.a[3];
		case M68K_A4: return m68k.a[4];
		case M68K_A5: return m68k.a[5];
		case M68K_A6: return m68k.a[6];
		case M68K_A7: return m68k.a[7];
		default:
			break;
	}
	return 0x0BADC0DE;
#elif defined (HAVE_C68K)
	switch (regnum)
	{
	case M68K_PC:  return C68k_Get_PC(&C68K);
	case M68K_USP: return C68k_Get_USP(&C68K);
	case M68K_MSP: return C68k_Get_MSP(&C68K);
	case M68K_SR:  return C68k_Get_SR(&C68K);
	case M68K_D0:  return C68k_Get_DReg(&C68K, 0);
	case M68K_D1:  return C68k_Get_DReg(&C68K, 1);
	case M68K_D2:  return C68k_Get_DReg(&C68K, 2);
	case M68K_D3:  return C68k_Get_DReg(&C68K, 3);
	case M68K_D4:  return C68k_Get_DReg(&C68K, 4);
	case M68K_D5:  return C68k_Get_DReg(&C68K, 5);
	case M68K_D6:  return C68k_Get_DReg(&C68K, 6);
	case M68K_D7:  return C68k_Get_DReg(&C68K, 7);
	case M68K_A0:  return C68k_Get_AReg(&C68K, 0);
	case M68K_A1:  return C68k_Get_AReg(&C68K, 1);
	case M68K_A2:  return C68k_Get_AReg(&C68K, 2);
	case M68K_A3:  return C68k_Get_AReg(&C68K, 3);
	case M68K_A4:  return C68k_Get_AReg(&C68K, 4);
	case M68K_A5:  return C68k_Get_AReg(&C68K, 5);
	case M68K_A6:  return C68k_Get_AReg(&C68K, 6);
	case M68K_A7:  return C68k_Get_AReg(&C68K, 7);

	default: return 0;
	}
#elif defined (HAVE_MUSASHI)
	switch (regnum)
	{
#if M68K_EMULATE_060
    case M68K_TC: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_MMU_TC : 0;
    case M68K_URP: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_URP : 0;
    case M68K_SRP: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_SRP040 : 0;
    case M68K_ITT0: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_ITT0 : 0;
    case M68K_ITT1: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_ITT1 : 0;
    case M68K_DTT0: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_DTT0 : 0;
    case M68K_DTT1: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_DTT1 : 0;
    case M68K_PCR: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_PCR : 0;
    case M68K_FPCR: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_FPCR : 0;
    case M68K_FPSR: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_FPSR : 0;
    case M68K_FPIAR: return CPU_TYPE_IS_060(CPU_TYPE) ? REG_FPIAR : 0;
#endif
	case M68K_PC:  return m68k_get_reg(NULL, M68K_REG_PC);
	case M68K_SP:  return m68k_get_reg(NULL, M68K_REG_SP);
	case M68K_ISP: return m68k_get_reg(NULL, M68K_REG_ISP);
	case M68K_VBR: return m68k_get_reg(NULL, M68K_REG_VBR);
	case M68K_SFC: return m68k_get_reg(NULL, M68K_REG_SFC);
	case M68K_DFC: return m68k_get_reg(NULL, M68K_REG_DFC);
	case M68K_CACR: return m68k_get_reg(NULL, M68K_REG_CACR);
	case M68K_CAAR: return m68k_get_reg(NULL, M68K_REG_CAAR);
	case M68K_PREF_ADDR: return m68k_get_reg(NULL, M68K_REG_PREF_ADDR);
	case M68K_PREF_DATA: return m68k_get_reg(NULL, M68K_REG_PREF_DATA);
	case M68K_USP: return m68k_get_reg(NULL, M68K_REG_USP);
	case M68K_MSP: return m68k_get_reg(NULL, M68K_REG_MSP);
	case M68K_SR:  return m68k_get_reg(NULL, M68K_REG_SR);
	case M68K_D0:  return m68k_get_reg(NULL, M68K_REG_D0);
	case M68K_D1:  return m68k_get_reg(NULL, M68K_REG_D1);
	case M68K_D2:  return m68k_get_reg(NULL, M68K_REG_D2);
	case M68K_D3:  return m68k_get_reg(NULL, M68K_REG_D3);
	case M68K_D4:  return m68k_get_reg(NULL, M68K_REG_D4);
	case M68K_D5:  return m68k_get_reg(NULL, M68K_REG_D5);
	case M68K_D6:  return m68k_get_reg(NULL, M68K_REG_D6);
	case M68K_D7:  return m68k_get_reg(NULL, M68K_REG_D7);
	case M68K_A0:  return m68k_get_reg(NULL, M68K_REG_A0);
	case M68K_A1:  return m68k_get_reg(NULL, M68K_REG_A1);
	case M68K_A2:  return m68k_get_reg(NULL, M68K_REG_A2);
	case M68K_A3:  return m68k_get_reg(NULL, M68K_REG_A3);
	case M68K_A4:  return m68k_get_reg(NULL, M68K_REG_A4);
	case M68K_A5:  return m68k_get_reg(NULL, M68K_REG_A5);
	case M68K_A6:  return m68k_get_reg(NULL, M68K_REG_A6);
	case M68K_A7:  return m68k_get_reg(NULL, M68K_REG_A7);

	default: return 0;
	}
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}


/*--------------------------------------------------------
	レジスタ設定
--------------------------------------------------------*/

void m68000_set_reg(int regnum, uint32_t val)
{
#if defined (HAVE_CYCLONE)
	switch (regnum)
	{
		case M68K_PC:
		  	m68k.pc = m68k.checkpc(val+m68k.membase);
			break;
		case M68K_SR:
		  	CycloneSetSr(&m68k, val);
			break;
		case M68K_D0: m68k.d[0] = val; break;
		case M68K_D1: m68k.d[1] = val; break;
		case M68K_D2: m68k.d[2] = val; break;
		case M68K_D3: m68k.d[3] = val; break;
		case M68K_D4: m68k.d[4] = val; break;
		case M68K_D5: m68k.d[5] = val; break;
		case M68K_D6: m68k.d[6] = val; break;
		case M68K_D7: m68k.d[7] = val; break;
		case M68K_A0: m68k.a[0] = val; break;
		case M68K_A1: m68k.a[1] = val; break;
		case M68K_A2: m68k.a[2] = val; break;
		case M68K_A3: m68k.a[3] = val; break;
		case M68K_A4: m68k.a[4] = val; break;
		case M68K_A5: m68k.a[5] = val; break;
		case M68K_A6: m68k.a[6] = val; break;
		case M68K_A7: m68k.a[7] = val; break;

		
		default: break;
	}	
#elif defined (HAVE_C68K)
	switch (regnum)
	{
	case M68K_PC:  C68k_Set_PC(&C68K, val); break;
	case M68K_USP: C68k_Set_USP(&C68K, val); break;
	case M68K_MSP: C68k_Set_MSP(&C68K, val); break;
	case M68K_SR:  C68k_Set_SR(&C68K, val); break;
	case M68K_D0:  C68k_Set_DReg(&C68K, 0, val); break;
	case M68K_D1:  C68k_Set_DReg(&C68K, 1, val); break;
	case M68K_D2:  C68k_Set_DReg(&C68K, 2, val); break;
	case M68K_D3:  C68k_Set_DReg(&C68K, 3, val); break;
	case M68K_D4:  C68k_Set_DReg(&C68K, 4, val); break;
	case M68K_D5:  C68k_Set_DReg(&C68K, 5, val); break;
	case M68K_D6:  C68k_Set_DReg(&C68K, 6, val); break;
	case M68K_D7:  C68k_Set_DReg(&C68K, 7, val); break;
	case M68K_A0:  C68k_Set_AReg(&C68K, 0, val); break;
	case M68K_A1:  C68k_Set_AReg(&C68K, 1, val); break;
	case M68K_A2:  C68k_Set_AReg(&C68K, 2, val); break;
	case M68K_A3:  C68k_Set_AReg(&C68K, 3, val); break;
	case M68K_A4:  C68k_Set_AReg(&C68K, 4, val); break;
	case M68K_A5:  C68k_Set_AReg(&C68K, 5, val); break;
	case M68K_A6:  C68k_Set_AReg(&C68K, 6, val); break;
	case M68K_A7:  C68k_Set_AReg(&C68K, 7, val); break;
	default: break;
	}
#elif defined (HAVE_MUSASHI)
	switch (regnum)
	{
	case M68K_PC:  m68k_set_reg(M68K_REG_PC, val); break;
	case M68K_SP:  m68k_set_reg(M68K_REG_SP, val); break;
	case M68K_ISP: m68k_set_reg(M68K_REG_ISP, val); break;
	case M68K_VBR: m68k_set_reg(M68K_REG_VBR, val); break;
	case M68K_SFC: m68k_set_reg(M68K_REG_SFC, val); break;
	case M68K_DFC: m68k_set_reg(M68K_REG_DFC, val); break;
	case M68K_CACR: m68k_set_reg(M68K_REG_CACR, val); break;
	case M68K_CAAR: m68k_set_reg(M68K_REG_CAAR, val); break;
	case M68K_PREF_ADDR: m68k_set_reg(M68K_REG_PREF_ADDR, val); break;
	case M68K_PREF_DATA: m68k_set_reg(M68K_REG_PREF_DATA, val); break;
	case M68K_USP: m68k_set_reg(M68K_REG_USP, val); break;
	case M68K_MSP: m68k_set_reg(M68K_REG_MSP, val); break;
	case M68K_SR:  m68k_set_reg(M68K_REG_SR, val); break;
	case M68K_D0:  m68k_set_reg(M68K_REG_D0, val); break;
	case M68K_D1:  m68k_set_reg(M68K_REG_D1, val); break;
	case M68K_D2:  m68k_set_reg(M68K_REG_D2, val); break;
	case M68K_D3:  m68k_set_reg(M68K_REG_D3, val); break;
	case M68K_D4:  m68k_set_reg(M68K_REG_D4, val); break;
	case M68K_D5:  m68k_set_reg(M68K_REG_D5, val); break;
	case M68K_D6:  m68k_set_reg(M68K_REG_D6, val); break;
	case M68K_D7:  m68k_set_reg(M68K_REG_D7, val); break;
	case M68K_A0:  m68k_set_reg(M68K_REG_A0, val); break;
	case M68K_A1:  m68k_set_reg(M68K_REG_A1, val); break;
	case M68K_A2:  m68k_set_reg(M68K_REG_A2, val); break;
	case M68K_A3:  m68k_set_reg(M68K_REG_A3, val); break;
	case M68K_A4:  m68k_set_reg(M68K_REG_A4, val); break;
	case M68K_A5:  m68k_set_reg(M68K_REG_A5, val); break;
	case M68K_A6:  m68k_set_reg(M68K_REG_A6, val); break;
	case M68K_A7:  m68k_set_reg(M68K_REG_A7, val); break;
	default: break;
	}

#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
}


/*------------------------------------------------------
	セーブ/ロード ステート
------------------------------------------------------*/

#ifdef SAVE_STATE

STATE_SAVE( m68000 )
{
#if defined (HAVE_CYCLONE)
/* empty */
#elif defined (HAVE_C68K)
	int i;
	uint32_t pc = C68k_Get_Reg(&C68K, C68K_PC);

	for (i = 0; i < 8; i++)
		state_save_long(&C68K.D[i], 1);
	for (i = 0; i < 8; i++)
		state_save_long(&C68K.A[i], 1);

	state_save_long(&C68K.flag_C, 1);
	state_save_long(&C68K.flag_V, 1);
	state_save_long(&C68K.flag_Z, 1);
	state_save_long(&C68K.flag_N, 1);
	state_save_long(&C68K.flag_X, 1);
	state_save_long(&C68K.flag_I, 1);
	state_save_long(&C68K.flag_S, 1);
	state_save_long(&C68K.USP, 1);
	state_save_long(&pc, 1);
	state_save_long(&C68K.HaltState, 1);
	state_save_long(&C68K.IRQLine, 1);
	state_save_long(&C68K.IRQState, 1);
#endif /* HAVE_C68K */
}

STATE_LOAD( m68000 )
{
#if defined (HAVE_CYCLONE)
/* empty */
#elif defined (HAVE_C68K)
	int i;
	uint32_t pc;

	for (i = 0; i < 8; i++)
		state_load_long(&C68K.D[i], 1);
	for (i = 0; i < 8; i++)
		state_load_long(&C68K.A[i], 1);

	state_load_long(&C68K.flag_C, 1);
	state_load_long(&C68K.flag_V, 1);
	state_load_long(&C68K.flag_Z, 1);
	state_load_long(&C68K.flag_N, 1);
	state_load_long(&C68K.flag_X, 1);
	state_load_long(&C68K.flag_I, 1);
	state_load_long(&C68K.flag_S, 1);
	state_load_long(&C68K.USP, 1);
	state_load_long(&pc, 1);
	state_load_long(&C68K.HaltState, 1);
	state_load_long(&C68K.IRQLine, 1);
	state_load_long(&C68K.IRQState, 1);

	C68k_Set_Reg(&C68K, C68K_PC, pc);
#endif /* HAVE_C68K */
}

#endif /* SAVE_STATE */
