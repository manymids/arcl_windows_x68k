/* ======================================================================== */
/* ========================= LICENSING & COPYRIGHT ======================== */
/* ======================================================================== */
/*
 *                                  MUSASHI
 *                                Version 4.5
 *
 * A portable Motorola M680x0 processor emulation engine.
 * Copyright Karl Stenerud.  All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.

 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */




#ifndef M68KCPU__HEADER
#define M68KCPU__HEADER

#ifdef __cplusplus
extern "C" {
#endif

#include "m68k.h"
#if M68K_EMULATE_060
#include "m68k060_mmu.h"
#endif

#include <limits.h>

#include <setjmp.h>

/* ======================================================================== */
/* ==================== ARCHITECTURE-DEPENDANT DEFINES ==================== */
/* ======================================================================== */

/* Check for > 32bit sizes */
#if UINT_MAX > 0xffffffff
	#define M68K_INT_GT_32_BIT  1
#else
	#define M68K_INT_GT_32_BIT  0
#endif

/* Data types used in this emulation core */
#undef sint8
#undef sint16
#undef sint32
#undef sint64
#undef uint8
#undef uint16
#undef uint32
#undef uint64
#undef sint
#undef uint

typedef signed   char  sint8;  		/* ASG: changed from char to signed char */
typedef signed   short sint16;
typedef signed   int   sint32; 		/* AWJ: changed from long to int */
typedef unsigned char  uint8;
typedef unsigned short uint16;
typedef unsigned int   uint32; 			/* AWJ: changed from long to int */

/* signed and unsigned int must be at least 32 bits wide */
typedef signed   int sint;
typedef unsigned int uint;


#if M68K_USE_64_BIT
typedef signed   long long sint64;
typedef unsigned long long uint64;
#else
typedef sint32 sint64;
typedef uint32 uint64;
#endif /* M68K_USE_64_BIT */

/* U64 and S64 are used to wrap long integer constants. */
#ifdef __GNUC__
#define U64(val) val##ULL
#define S64(val) val##LL
#else
#define U64(val) val
#define S64(val) val
#endif

#include "softfloat/milieu.h"
#include "softfloat/softfloat.h"


/* Allow for architectures that don't have 8-bit sizes */
#if UCHAR_MAX == 0xff
	#define MAKE_INT_8(A) (sint8)(A)
#else
	#undef  sint8
	#define sint8  signed   int
	#undef  uint8
	#define uint8  unsigned int
	static inline sint MAKE_INT_8(uint value)
	{
		return (value & 0x80) ? value | ~0xff : value & 0xff;
	}
#endif /* UCHAR_MAX == 0xff */


/* Allow for architectures that don't have 16-bit sizes */
#if USHRT_MAX == 0xffff
	#define MAKE_INT_16(A) (sint16)(A)
#else
	#undef  sint16
	#define sint16 signed   int
	#undef  uint16
	#define uint16 unsigned int
	static inline sint MAKE_INT_16(uint value)
	{
		return (value & 0x8000) ? value | ~0xffff : value & 0xffff;
	}
#endif /* USHRT_MAX == 0xffff */


/* Allow for architectures that don't have 32-bit sizes */
#if UINT_MAX == 0xffffffff
	#define MAKE_INT_32(A) (sint32)(A)
#else
	#undef  sint32
	#define sint32  signed   int
	#undef  uint32
	#define uint32  unsigned int
	static inline sint MAKE_INT_32(uint value)
	{
		return (value & 0x80000000) ? value | ~0xffffffff : value & 0xffffffff;
	}
#endif /* UINT_MAX == 0xffffffff */




/* ======================================================================== */
/* ============================ GENERAL DEFINES =========================== */
/* ======================================================================== */

/* Exception Vectors handled by emulation */
#define EXCEPTION_RESET                    0
#define EXCEPTION_BUS_ERROR                2 /* This one is not emulated! */
#define EXCEPTION_ADDRESS_ERROR            3 /* This one is partially emulated (doesn't stack a proper frame yet) */
#define EXCEPTION_ILLEGAL_INSTRUCTION      4
#define EXCEPTION_ZERO_DIVIDE              5
#define EXCEPTION_CHK                      6
#define EXCEPTION_TRAPV                    7
#define EXCEPTION_PRIVILEGE_VIOLATION      8
#define EXCEPTION_TRACE                    9
#define EXCEPTION_1010                    10
#define EXCEPTION_1111                    11
#define EXCEPTION_FORMAT_ERROR            14
#define EXCEPTION_UNINITIALIZED_INTERRUPT 15
#define EXCEPTION_SPURIOUS_INTERRUPT      24
#define EXCEPTION_INTERRUPT_AUTOVECTOR    24
#define EXCEPTION_TRAP_BASE               32

/* Function codes set by CPU during data/address bus activity */
#define FUNCTION_CODE_USER_DATA          1
#define FUNCTION_CODE_USER_PROGRAM       2
#define FUNCTION_CODE_SUPERVISOR_DATA    5
#define FUNCTION_CODE_SUPERVISOR_PROGRAM 6
#define FUNCTION_CODE_CPU_SPACE          7

/* CPU types for deciding what to emulate */
#define CPU_TYPE_000	(0x00000001)
#define CPU_TYPE_008    (0x00000002)
#define CPU_TYPE_010    (0x00000004)
#define CPU_TYPE_EC020  (0x00000008)
#define CPU_TYPE_020    (0x00000010)
#define CPU_TYPE_EC030  (0x00000020)
#define CPU_TYPE_030    (0x00000040)
#define CPU_TYPE_EC040  (0x00000080)
#define CPU_TYPE_LC040  (0x00000100)
#define CPU_TYPE_040    (0x00000200)
#define CPU_TYPE_SCC070 (0x00000400)
#define CPU_TYPE_060    (0x00000800)

/* Different ways to stop the CPU */
#define STOP_LEVEL_STOP 1
#define STOP_LEVEL_HALT 2

/* Used for 68000 address error processing */
#define INSTRUCTION_YES 0
#define INSTRUCTION_NO  0x08
#define MODE_READ       0x10
#define MODE_WRITE      0

#define RUN_MODE_NORMAL              0
#define RUN_MODE_BERR_AERR_RESET_WSF 1 /* writing stack frame */
#define RUN_MODE_BERR_AERR_RESET     2 /* stack frame done */

#ifndef NULL
#define NULL ((void*)0)
#endif

/* ======================================================================== */
/* ================================ MACROS ================================ */
/* ======================================================================== */


/* ---------------------------- General Macros ---------------------------- */

/* Bit Isolation Macros */
#define BIT_0(A)  ((A) & 0x00000001)
#define BIT_1(A)  ((A) & 0x00000002)
#define BIT_2(A)  ((A) & 0x00000004)
#define BIT_3(A)  ((A) & 0x00000008)
#define BIT_4(A)  ((A) & 0x00000010)
#define BIT_5(A)  ((A) & 0x00000020)
#define BIT_6(A)  ((A) & 0x00000040)
#define BIT_7(A)  ((A) & 0x00000080)
#define BIT_8(A)  ((A) & 0x00000100)
#define BIT_9(A)  ((A) & 0x00000200)
#define BIT_A(A)  ((A) & 0x00000400)
#define BIT_B(A)  ((A) & 0x00000800)
#define BIT_C(A)  ((A) & 0x00001000)
#define BIT_D(A)  ((A) & 0x00002000)
#define BIT_E(A)  ((A) & 0x00004000)
#define BIT_F(A)  ((A) & 0x00008000)
#define BIT_10(A) ((A) & 0x00010000)
#define BIT_11(A) ((A) & 0x00020000)
#define BIT_12(A) ((A) & 0x00040000)
#define BIT_13(A) ((A) & 0x00080000)
#define BIT_14(A) ((A) & 0x00100000)
#define BIT_15(A) ((A) & 0x00200000)
#define BIT_16(A) ((A) & 0x00400000)
#define BIT_17(A) ((A) & 0x00800000)
#define BIT_18(A) ((A) & 0x01000000)
#define BIT_19(A) ((A) & 0x02000000)
#define BIT_1A(A) ((A) & 0x04000000)
#define BIT_1B(A) ((A) & 0x08000000)
#define BIT_1C(A) ((A) & 0x10000000)
#define BIT_1D(A) ((A) & 0x20000000)
#define BIT_1E(A) ((A) & 0x40000000)
#define BIT_1F(A) ((A) & 0x80000000)

/* Get the most significant bit for specific sizes */
#define GET_MSB_8(A)  ((A) & 0x80)
#define GET_MSB_9(A)  ((A) & 0x100)
#define GET_MSB_16(A) ((A) & 0x8000)
#define GET_MSB_17(A) ((A) & 0x10000)
#define GET_MSB_32(A) ((A) & 0x80000000)
#if M68K_USE_64_BIT
#define GET_MSB_33(A) ((A) & 0x100000000)
#endif /* M68K_USE_64_BIT */

/* Isolate nibbles */
#define LOW_NIBBLE(A)  ((A) & 0x0f)
#define HIGH_NIBBLE(A) ((A) & 0xf0)

/* These are used to isolate 8, 16, and 32 bit sizes */
#define MASK_OUT_ABOVE_2(A)  ((A) & 3)
#define MASK_OUT_ABOVE_8(A)  ((A) & 0xff)
#define MASK_OUT_ABOVE_16(A) ((A) & 0xffff)
#define MASK_OUT_BELOW_2(A)  ((A) & ~3)
#define MASK_OUT_BELOW_8(A)  ((A) & ~0xff)
#define MASK_OUT_BELOW_16(A) ((A) & ~0xffff)

/* No need to mask if we are 32 bit */
#if M68K_INT_GT_32_BIT || M68K_USE_64_BIT
	#define MASK_OUT_ABOVE_32(A) ((A) & 0xffffffff)
	#define MASK_OUT_BELOW_32(A) ((A) & ~0xffffffff)
#else
	#define MASK_OUT_ABOVE_32(A) (A)
	#define MASK_OUT_BELOW_32(A) 0
#endif /* M68K_INT_GT_32_BIT || M68K_USE_64_BIT */

/* Simulate address lines of 68k family */
#define ADDRESS_68K(A) ((A)&CPU_ADDRESS_MASK)


/* Shift & Rotate Macros. */
#define LSL(A, C) ((A) << (C))
#define LSR(A, C) ((A) >> (C))

/* Some > 32-bit optimizations */
#if M68K_INT_GT_32_BIT
	/* Shift left and right */
	#define LSR_32(A, C) ((A) >> (C))
	#define LSL_32(A, C) ((A) << (C))
#else
	/* We have to do this because the morons at ANSI decided that shifts
	 * by >= data size are undefined.
	 */
	#define LSR_32(A, C) ((C) < 32 ? (A) >> (C) : 0)
	#define LSL_32(A, C) ((C) < 32 ? (A) << (C) : 0)
#endif /* M68K_INT_GT_32_BIT */

#if M68K_USE_64_BIT
	#define LSL_32_64(A, C) ((A) << (C))
	#define LSR_32_64(A, C) ((A) >> (C))
	#define ROL_33_64(A, C) (LSL_32_64(A, C) | LSR_32_64(A, 33-(C)))
	#define ROR_33_64(A, C) (LSR_32_64(A, C) | LSL_32_64(A, 33-(C)))
#endif /* M68K_USE_64_BIT */

#define ROL_8(A, C)      MASK_OUT_ABOVE_8(LSL(A, C) | LSR(A, 8-(C)))
#define ROL_9(A, C)                      (LSL(A, C) | LSR(A, 9-(C)))
#define ROL_16(A, C)    MASK_OUT_ABOVE_16(LSL(A, C) | LSR(A, 16-(C)))
#define ROL_17(A, C)                     (LSL(A, C) | LSR(A, 17-(C)))
#define ROL_32(A, C)    MASK_OUT_ABOVE_32(LSL_32(A, C) | LSR_32(A, 32-(C)))
#define ROL_33(A, C)                     (LSL_32(A, C) | LSR_32(A, 33-(C)))

#define ROR_8(A, C)      MASK_OUT_ABOVE_8(LSR(A, C) | LSL(A, 8-(C)))
#define ROR_9(A, C)                      (LSR(A, C) | LSL(A, 9-(C)))
#define ROR_16(A, C)    MASK_OUT_ABOVE_16(LSR(A, C) | LSL(A, 16-(C)))
#define ROR_17(A, C)                     (LSR(A, C) | LSL(A, 17-(C)))
#define ROR_32(A, C)    MASK_OUT_ABOVE_32(LSR_32(A, C) | LSL_32(A, 32-(C)))
#define ROR_33(A, C)                     (LSR_32(A, C) | LSL_32(A, 33-(C)))



/* ------------------------------ CPU Access ------------------------------ */

/* Access the CPU registers */
#define CPU_TYPE         m68ki_cpu.cpu_type

#define REG_DA           m68ki_cpu.dar /* easy access to data and address regs */
#define REG_DA_SAVE           m68ki_cpu.dar_save
#define REG_D            m68ki_cpu.dar
#define REG_A            (m68ki_cpu.dar+8)
#define REG_PPC 		 m68ki_cpu.ppc
#define REG_PC           m68ki_cpu.pc
#define REG_SP_BASE      m68ki_cpu.sp
#define REG_USP          m68ki_cpu.sp[0]
#define REG_ISP          m68ki_cpu.sp[4]
#define REG_MSP          m68ki_cpu.sp[6]
#define REG_SP           m68ki_cpu.dar[15]
#define REG_VBR          m68ki_cpu.vbr
#define REG_SFC          m68ki_cpu.sfc
#define REG_DFC          m68ki_cpu.dfc
#define REG_CACR         m68ki_cpu.cacr
#define REG_CAAR         m68ki_cpu.caar
#define REG_PCR          m68ki_cpu.pcr
#define REG_BUSCR        m68ki_cpu.buscr
#define REG_IR           m68ki_cpu.ir

#define REG_FP           m68ki_cpu.fpr
#define REG_FPCR         m68ki_cpu.fpcr
#define REG_FPSR         m68ki_cpu.fpsr
#define REG_FPIAR        m68ki_cpu.fpiar
#define REG_MMU_TC       m68ki_cpu.mmu_tc
#define REG_MMU_SR       m68ki_cpu.mmu_sr
#define REG_MMU_SR_040   m68ki_cpu.mmu_sr_040
#define REG_URP          m68ki_cpu.mmu_urp_aptr
#define REG_SRP040       m68ki_cpu.mmu_srp040_aptr
#define REG_ITT0         m68ki_cpu.mmu_itt0
#define REG_ITT1         m68ki_cpu.mmu_itt1
#define REG_DTT0         m68ki_cpu.mmu_dtt0
#define REG_DTT1         m68ki_cpu.mmu_dtt1

/* 68040 TTRx enable bit (MAME M68K_MMU_TT_ENABLE) */
#define M68K_MMU_TT_ENABLE       0x8000u
#define M68K_MMU_SR_040_B        0x0800u
#define M68K_MMU_SR_040_W        0x0004u
#define M68K_MMU_SR_040_T        0x0002u
#define M68K_MMU_SR_040_R        0x0001u

#define FLAG_T1          m68ki_cpu.t1_flag
#define FLAG_T0          m68ki_cpu.t0_flag
#define FLAG_S           m68ki_cpu.s_flag
#define FLAG_M           m68ki_cpu.m_flag
#define FLAG_X           m68ki_cpu.x_flag
#define FLAG_N           m68ki_cpu.n_flag
#define FLAG_Z           m68ki_cpu.not_z_flag
#define FLAG_V           m68ki_cpu.v_flag
#define FLAG_C           m68ki_cpu.c_flag
#define FLAG_INT_MASK    m68ki_cpu.int_mask

#define CPU_INT_LEVEL    m68ki_cpu.int_level /* ASG: changed from CPU_INTS_PENDING */
#define CPU_STOPPED      m68ki_cpu.stopped
#define CPU_PREF_ADDR    m68ki_cpu.pref_addr
#define CPU_PREF_DATA    m68ki_cpu.pref_data
#define CPU_ADDRESS_MASK m68ki_cpu.address_mask
#define CPU_SR_MASK      m68ki_cpu.sr_mask
#define CPU_INSTR_MODE   m68ki_cpu.instr_mode
#define CPU_RUN_MODE     m68ki_cpu.run_mode

#define CYC_INSTRUCTION  m68ki_cpu.cyc_instruction
#define CYC_EXCEPTION    m68ki_cpu.cyc_exception
#define CYC_BCC_NOTAKE_B m68ki_cpu.cyc_bcc_notake_b
#define CYC_BCC_NOTAKE_W m68ki_cpu.cyc_bcc_notake_w
#define CYC_DBCC_F_NOEXP m68ki_cpu.cyc_dbcc_f_noexp
#define CYC_DBCC_F_EXP   m68ki_cpu.cyc_dbcc_f_exp
#define CYC_SCC_R_TRUE   m68ki_cpu.cyc_scc_r_true
#define CYC_MOVEM_W      m68ki_cpu.cyc_movem_w
#define CYC_MOVEM_L      m68ki_cpu.cyc_movem_l
#define CYC_SHIFT        m68ki_cpu.cyc_shift
#define CYC_RESET        m68ki_cpu.cyc_reset
#define HAS_PMMU	 m68ki_cpu.has_pmmu
#define PMMU_ENABLED	 m68ki_cpu.pmmu_enabled
#define RESET_CYCLES	 m68ki_cpu.reset_cycles


#define CALLBACK_INT_ACK     m68ki_cpu.int_ack_callback
#define CALLBACK_BKPT_ACK    m68ki_cpu.bkpt_ack_callback
#define CALLBACK_RESET_INSTR m68ki_cpu.reset_instr_callback
#define CALLBACK_CMPILD_INSTR m68ki_cpu.cmpild_instr_callback
#define CALLBACK_RTE_INSTR    m68ki_cpu.rte_instr_callback
#define CALLBACK_TAS_INSTR    m68ki_cpu.tas_instr_callback
#define CALLBACK_ILLG_INSTR    m68ki_cpu.illg_instr_callback
#define CALLBACK_PC_CHANGED  m68ki_cpu.pc_changed_callback
#define CALLBACK_SET_FC      m68ki_cpu.set_fc_callback
#define CALLBACK_INSTR_HOOK  m68ki_cpu.instr_hook_callback



/* ----------------------------- Configuration ---------------------------- */

/* These defines are dependant on the configuration defines in m68kconf.h */

/* Disable certain comparisons if we're not using all CPU types */
#if M68K_EMULATE_060
#define CPU_TYPE_IS_060(A) ((A) & CPU_TYPE_060)
#else
#define CPU_TYPE_IS_060(A) 0
#endif

/* 040_VARIANT selects the old MMU/FPU implementation; PLUS is shared ISA. */
#if M68K_EMULATE_040
#define CPU_TYPE_IS_040_VARIANT(A) ((A) & (CPU_TYPE_040 | CPU_TYPE_EC040 | CPU_TYPE_LC040))
#define CPU_TYPE_IS_040_PLUS(A)    (CPU_TYPE_IS_040_VARIANT(A) || CPU_TYPE_IS_060(A))
	#define CPU_TYPE_IS_040_LESS(A)    (!CPU_TYPE_IS_060(A))
#else
#define CPU_TYPE_IS_040_VARIANT(A) 0
	#define CPU_TYPE_IS_040_PLUS(A)    CPU_TYPE_IS_060(A)
	#define CPU_TYPE_IS_040_LESS(A)    (!CPU_TYPE_IS_060(A))
#endif

#if M68K_EMULATE_030
#define CPU_TYPE_IS_030_PLUS(A)    (((A) & (CPU_TYPE_030 | CPU_TYPE_EC030 | CPU_TYPE_040 | CPU_TYPE_EC040 | CPU_TYPE_LC040)) || CPU_TYPE_IS_060(A))
#define CPU_TYPE_IS_030_LESS(A)    (!CPU_TYPE_IS_060(A))
#else
#define CPU_TYPE_IS_030_PLUS(A)	CPU_TYPE_IS_060(A)
#define CPU_TYPE_IS_030_LESS(A)    (!CPU_TYPE_IS_060(A))
#endif

#if M68K_EMULATE_020
#define CPU_TYPE_IS_020_PLUS(A)    (((A) & (CPU_TYPE_020 | CPU_TYPE_030 | CPU_TYPE_EC030 | CPU_TYPE_040 | CPU_TYPE_EC040 | CPU_TYPE_LC040)) || CPU_TYPE_IS_060(A))
	#define CPU_TYPE_IS_020_LESS(A)    (!CPU_TYPE_IS_060(A))
#else
	#define CPU_TYPE_IS_020_PLUS(A)    CPU_TYPE_IS_060(A)
	#define CPU_TYPE_IS_020_LESS(A)    (!CPU_TYPE_IS_060(A))
#endif

#if M68K_EMULATE_EC020
#define CPU_TYPE_IS_EC020_PLUS(A)  (((A) & (CPU_TYPE_EC020 | CPU_TYPE_020 | CPU_TYPE_030 | CPU_TYPE_EC030 | CPU_TYPE_040 | CPU_TYPE_EC040 | CPU_TYPE_LC040)) || CPU_TYPE_IS_060(A))
	#define CPU_TYPE_IS_EC020_LESS(A)  ((A) & (CPU_TYPE_000 | CPU_TYPE_010 | CPU_TYPE_EC020))
#else
	#define CPU_TYPE_IS_EC020_PLUS(A)  CPU_TYPE_IS_020_PLUS(A)
	#define CPU_TYPE_IS_EC020_LESS(A)  CPU_TYPE_IS_020_LESS(A)
#endif

#if M68K_EMULATE_010
	#define CPU_TYPE_IS_010(A)         ((A) == CPU_TYPE_010)
#define CPU_TYPE_IS_010_PLUS(A)    (((A) & (CPU_TYPE_010 | CPU_TYPE_EC020 | CPU_TYPE_020 | CPU_TYPE_EC030 | CPU_TYPE_030 | CPU_TYPE_040 | CPU_TYPE_EC040 | CPU_TYPE_LC040)) || CPU_TYPE_IS_060(A))
#define CPU_TYPE_IS_010_LESS(A)    ((A) & (CPU_TYPE_000 | CPU_TYPE_008 | CPU_TYPE_010))
#else
	#define CPU_TYPE_IS_010(A)         0
	#define CPU_TYPE_IS_010_PLUS(A)    CPU_TYPE_IS_EC020_PLUS(A)
	#define CPU_TYPE_IS_010_LESS(A)    CPU_TYPE_IS_EC020_LESS(A)
#endif

#if M68K_EMULATE_020 || M68K_EMULATE_EC020
	#define CPU_TYPE_IS_020_VARIANT(A) ((A) & (CPU_TYPE_EC020 | CPU_TYPE_020))
#else
	#define CPU_TYPE_IS_020_VARIANT(A) 0
#endif

#if M68K_EMULATE_060 || M68K_EMULATE_040 || M68K_EMULATE_020 || M68K_EMULATE_EC020 || M68K_EMULATE_010
	#define CPU_TYPE_IS_000(A)         ((A) == CPU_TYPE_000)
#else
	#define CPU_TYPE_IS_000(A)         1
#endif


#if !M68K_SEPARATE_READS
#define m68k_read_immediate_16(A) m68ki_read_program_16(A)
#define m68k_read_immediate_32(A) m68ki_read_program_32(A)

#define m68k_read_pcrelative_8(A) m68ki_read_program_8(A)
#define m68k_read_pcrelative_16(A) m68ki_read_program_16(A)
#define m68k_read_pcrelative_32(A) m68ki_read_program_32(A)
#endif /* M68K_SEPARATE_READS */


/* Enable or disable callback functions */
#if M68K_EMULATE_INT_ACK
	#if M68K_EMULATE_INT_ACK == OPT_SPECIFY_HANDLER
		#define m68ki_int_ack(A) M68K_INT_ACK_CALLBACK(A)
	#else
		#define m68ki_int_ack(A) CALLBACK_INT_ACK(A)
	#endif
#else
	/* Default action is to used autovector mode, which is most common */
	#define m68ki_int_ack(A) M68K_INT_ACK_AUTOVECTOR
#endif /* M68K_EMULATE_INT_ACK */

#define m68ki_bkpt_ack(A)

#define m68ki_output_reset()
#define m68ki_cmpild_callback(v,r)
#define m68ki_rte_callback()
#define m68ki_tas_callback() 1

#if M68K_ILLG_HAS_CALLBACK
	#if M68K_ILLG_HAS_CALLBACK == OPT_SPECIFY_HANDLER
		#define m68ki_illg_callback(opcode) M68K_ILLG_CALLBACK(opcode)
	#else
		#define m68ki_illg_callback(opcode) CALLBACK_ILLG_INSTR(opcode)
	#endif
#else
	#define m68ki_illg_callback(opcode) 0 /* Default is 0 = not handled, exception will occur */
#endif /* M68K_ILLG_HAS_CALLBACK */

#if M68K_INSTRUCTION_HOOK
	#if M68K_INSTRUCTION_HOOK == OPT_SPECIFY_HANDLER
		#define m68ki_instr_hook(pc) M68K_INSTRUCTION_CALLBACK(pc)
	#else
		/* Hook pointer may be NULL (no hook); test before the indirect call
		 * so the common untraced path costs one predictable branch. */
		#define m68ki_instr_hook(pc) do { if(CALLBACK_INSTR_HOOK) CALLBACK_INSTR_HOOK(pc); } while(0)
	#endif
#else
	#define m68ki_instr_hook(pc)
#endif /* M68K_INSTRUCTION_HOOK */

#if M68K_MONITOR_PC
	#if M68K_MONITOR_PC == OPT_SPECIFY_HANDLER
		#define m68ki_pc_changed(A) M68K_SET_PC_CALLBACK(ADDRESS_68K(A))
	#else
		#define m68ki_pc_changed(A) CALLBACK_PC_CHANGED(ADDRESS_68K(A))
	#endif
#else
	#define m68ki_pc_changed(A)
#endif /* M68K_MONITOR_PC */


/* Enable or disable function code emulation */
#if M68K_EMULATE_FC
	#if M68K_EMULATE_FC == OPT_SPECIFY_HANDLER
		#define m68ki_set_fc(A) M68K_SET_FC_CALLBACK(A)
	#else
		#define m68ki_set_fc(A) CALLBACK_SET_FC(A)
	#endif
	#define m68ki_use_data_space() m68ki_address_space = FUNCTION_CODE_USER_DATA
	#define m68ki_use_program_space() m68ki_address_space = FUNCTION_CODE_USER_PROGRAM
	#define m68ki_get_address_space() m68ki_address_space
#else
	#define m68ki_set_fc(A)
	#define m68ki_use_data_space()
	#define m68ki_use_program_space()
	#define m68ki_get_address_space() FUNCTION_CODE_USER_DATA
#endif /* M68K_EMULATE_FC */


/* Enable or disable trace emulation */
#if M68K_EMULATE_060 || (defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK)
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
#define M68KI_TRACE_030 (CPU_TYPE==CPU_TYPE_030)
#else
#define M68KI_TRACE_030 0
#endif
#define m68ki_trace_t1() (m68ki_tracing = M68KI_TRACE_030 ? (FLAG_T1|FLAG_T0) : CPU_TYPE_IS_060(CPU_TYPE) ? FLAG_T1 : 0)
#define m68ki_clear_trace() (m68ki_tracing = 0)
#define m68ki_exception_if_trace() do { if((CPU_TYPE_IS_060(CPU_TYPE) || M68KI_TRACE_030) && (m68ki_tracing&0x8000u)) m68ki_exception_trace(); } while(0)
#else
#define m68ki_trace_t1()
#define m68ki_clear_trace()
#define m68ki_exception_if_trace()
#endif
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
/* Several legacy opcode handlers call trace_t0 even without changing flow.
 * Restrict it to branch/return and whole-SR operations; conditional branch
 * handlers call here only when the branch is actually taken. */
#define m68ki_trace_t0() do { uint op_=REG_IR; if(CPU_TYPE==CPU_TYPE_030 && (m68ki_tracing&0x4000u) && \
    (((op_&0xf000u)==0x6000u) || ((op_&0xf0f8u)==0x50c8u) || \
     ((op_&0xffc0u)==0x4e80u) || ((op_&0xffc0u)==0x4ec0u) || ((op_&0xffc0u)==0x46c0u) || \
     op_==0x007cu || op_==0x027cu || op_==0x0a7cu || \
     op_==0x4e72u || op_==0x4e73u || op_==0x4e74u || op_==0x4e75u || op_==0x4e77u)) \
        m68ki_tracing|=0x8000u; } while(0)
#else
#define m68ki_trace_t0()
#endif

/* Address error */
#if M68K_EMULATE_ADDRESS_ERROR
	#include <setjmp.h>

/* sigjmp() on Mac OS X and *BSD in general saves signal contexts and is super-slow, use sigsetjmp() to tell it not to */
#ifdef _BSD_SETJMP_H
extern sigjmp_buf m68ki_aerr_trap;
#define m68ki_set_address_error_trap(m68k) \
	if(sigsetjmp(m68ki_aerr_trap, 0) != 0) \
	{ \
		m68ki_exception_address_error(m68k); \
		if(CPU_STOPPED) \
		{ \
			if (m68ki_remaining_cycles > 0) \
				m68ki_remaining_cycles = 0; \
			return m68ki_initial_cycles; \
		} \
	}

#define m68ki_check_address_error(ADDR, WRITE_MODE, FC) \
	if((ADDR)&1) \
	{ \
		m68ki_aerr_address = ADDR; \
		m68ki_aerr_write_mode = WRITE_MODE; \
		m68ki_aerr_fc = FC; \
		siglongjmp(m68ki_aerr_trap, 1); \
	}
#else
extern jmp_buf m68ki_aerr_trap;
	#define m68ki_set_address_error_trap() \
		if(setjmp(m68ki_aerr_trap) != 0) \
		{ \
			m68ki_exception_address_error(); \
			if(CPU_STOPPED) \
			{ \
				SET_CYCLES(0); \
				return m68ki_initial_cycles; \
			} \
			/* ensure we don't re-enter execution loop after an
			   address error if there's no more cycles remaining */ \
			if(GET_CYCLES() <= 0) \
			{ \
				/* return how many clocks we used */ \
				return m68ki_initial_cycles - GET_CYCLES(); \
			} \
		}

	#define m68ki_check_address_error(ADDR, WRITE_MODE, FC) \
		if((ADDR)&1) \
		{ \
			m68ki_aerr_address = ADDR; \
			m68ki_aerr_write_mode = WRITE_MODE; \
			m68ki_aerr_fc = FC; \
			longjmp(m68ki_aerr_trap, 1); \
		}
#endif

	#define m68ki_check_address_error_010_less(ADDR, WRITE_MODE, FC) \
		if (CPU_TYPE_IS_010_LESS(CPU_TYPE)) \
		{ \
			m68ki_check_address_error(ADDR, WRITE_MODE, FC) \
		}
#else
	#define m68ki_set_address_error_trap()
	#define m68ki_check_address_error(ADDR, WRITE_MODE, FC)
	#define m68ki_check_address_error_010_less(ADDR, WRITE_MODE, FC)
#endif /* M68K_ADDRESS_ERROR */

/* -------------------------- EA / Operand Access ------------------------- */

/*
 * The general instruction format follows this pattern:
 * .... XXX. .... .YYY
 * where XXX is register X and YYY is register Y
 */
/* Data Register Isolation */
#define DX (REG_D[(REG_IR >> 9) & 7])
#define DY (REG_D[REG_IR & 7])
/* Address Register Isolation */
#define AX (REG_A[(REG_IR >> 9) & 7])
#define AY (REG_A[REG_IR & 7])


/* Effective Address Calculations */
#define EA_AY_AI_8()   AY                                    /* address register indirect */
#define EA_AY_AI_16()  EA_AY_AI_8()
#define EA_AY_AI_32()  EA_AY_AI_8()
#define EA_AY_PI_8()   (AY++)                                /* postincrement (size = byte) */
#define EA_AY_PI_16()  ((AY+=2)-2)                           /* postincrement (size = word) */
#define EA_AY_PI_32()  ((AY+=4)-4)                           /* postincrement (size = long) */
#define EA_AY_PD_8()   (--AY)                                /* predecrement (size = byte) */
#define EA_AY_PD_16()  (AY-=2)                               /* predecrement (size = word) */
#define EA_AY_PD_32()  (AY-=4)                               /* predecrement (size = long) */
#define EA_AY_DI_8()   (AY+MAKE_INT_16(m68ki_read_imm_16())) /* displacement */
#define EA_AY_DI_16()  EA_AY_DI_8()
#define EA_AY_DI_32()  EA_AY_DI_8()
#define EA_AY_IX_8()   m68ki_get_ea_ix(AY)                   /* indirect + index */
#define EA_AY_IX_16()  EA_AY_IX_8()
#define EA_AY_IX_32()  EA_AY_IX_8()

#define EA_AX_AI_8()   AX
#define EA_AX_AI_16()  EA_AX_AI_8()
#define EA_AX_AI_32()  EA_AX_AI_8()
#define EA_AX_PI_8()   (AX++)
#define EA_AX_PI_16()  ((AX+=2)-2)
#define EA_AX_PI_32()  ((AX+=4)-4)
#define EA_AX_PD_8()   (--AX)
#define EA_AX_PD_16()  (AX-=2)
#define EA_AX_PD_32()  (AX-=4)
#define EA_AX_DI_8()   (AX+MAKE_INT_16(m68ki_read_imm_16()))
#define EA_AX_DI_16()  EA_AX_DI_8()
#define EA_AX_DI_32()  EA_AX_DI_8()
#define EA_AX_IX_8()   m68ki_get_ea_ix(AX)
#define EA_AX_IX_16()  EA_AX_IX_8()
#define EA_AX_IX_32()  EA_AX_IX_8()

#define EA_A7_PI_8()   ((REG_A[7]+=2)-2)
#define EA_A7_PD_8()   (REG_A[7]-=2)

#define EA_AW_8()      MAKE_INT_16(m68ki_read_imm_16())      /* absolute word */
#define EA_AW_16()     EA_AW_8()
#define EA_AW_32()     EA_AW_8()
#define EA_AL_8()      m68ki_read_imm_32()                   /* absolute long */
#define EA_AL_16()     EA_AL_8()
#define EA_AL_32()     EA_AL_8()
#define EA_PCDI_8()    m68ki_get_ea_pcdi()                   /* pc indirect + displacement */
#define EA_PCDI_16()   EA_PCDI_8()
#define EA_PCDI_32()   EA_PCDI_8()
#define EA_PCIX_8()    m68ki_get_ea_pcix()                   /* pc indirect + index */
#define EA_PCIX_16()   EA_PCIX_8()
#define EA_PCIX_32()   EA_PCIX_8()


#define OPER_I_8()     m68ki_read_imm_8()
#define OPER_I_16()    m68ki_read_imm_16()
#define OPER_I_32()    m68ki_read_imm_32()



/* --------------------------- Status Register ---------------------------- */

/* Flag Calculation Macros */
#define CFLAG_8(A) (A)
#define CFLAG_16(A) ((A)>>8)

#if M68K_INT_GT_32_BIT
	#define CFLAG_ADD_32(S, D, R) ((R)>>24)
	#define CFLAG_SUB_32(S, D, R) ((R)>>24)
#else
	#define CFLAG_ADD_32(S, D, R) (((S & D) | (~R & (S | D)))>>23)
	#define CFLAG_SUB_32(S, D, R) (((S & R) | (~D & (S | R)))>>23)
#endif /* M68K_INT_GT_32_BIT */

#define VFLAG_ADD_8(S, D, R) ((S^R) & (D^R))
#define VFLAG_ADD_16(S, D, R) (((S^R) & (D^R))>>8)
#define VFLAG_ADD_32(S, D, R) (((S^R) & (D^R))>>24)

#define VFLAG_SUB_8(S, D, R) ((S^D) & (R^D))
#define VFLAG_SUB_16(S, D, R) (((S^D) & (R^D))>>8)
#define VFLAG_SUB_32(S, D, R) (((S^D) & (R^D))>>24)

#define NFLAG_8(A) (A)
#define NFLAG_16(A) ((A)>>8)
#define NFLAG_32(A) ((A)>>24)
#define NFLAG_64(A) ((A)>>56)

#define ZFLAG_8(A) MASK_OUT_ABOVE_8(A)
#define ZFLAG_16(A) MASK_OUT_ABOVE_16(A)
#define ZFLAG_32(A) MASK_OUT_ABOVE_32(A)


/* Flag values */
#define NFLAG_SET   0x80
#define NFLAG_CLEAR 0
#define CFLAG_SET   0x100
#define CFLAG_CLEAR 0
#define XFLAG_SET   0x100
#define XFLAG_CLEAR 0
#define VFLAG_SET   0x80
#define VFLAG_CLEAR 0
#define ZFLAG_SET   0
#define ZFLAG_CLEAR 0xffffffff

#define SFLAG_SET   4
#define SFLAG_CLEAR 0
#define MFLAG_SET   2
#define MFLAG_CLEAR 0

/* Turn flag values into 1 or 0 */
#define XFLAG_AS_1() ((FLAG_X>>8)&1)
#define NFLAG_AS_1() ((FLAG_N>>7)&1)
#define VFLAG_AS_1() ((FLAG_V>>7)&1)
#define ZFLAG_AS_1() (!FLAG_Z)
#define CFLAG_AS_1() ((FLAG_C>>8)&1)


/* Conditions */
#define COND_CS() (FLAG_C&0x100)
#define COND_CC() (!COND_CS())
#define COND_VS() (FLAG_V&0x80)
#define COND_VC() (!COND_VS())
#define COND_NE() FLAG_Z
#define COND_EQ() (!COND_NE())
#define COND_MI() (FLAG_N&0x80)
#define COND_PL() (!COND_MI())
#define COND_LT() ((FLAG_N^FLAG_V)&0x80)
#define COND_GE() (!COND_LT())
#define COND_HI() (COND_CC() && COND_NE())
#define COND_LS() (COND_CS() || COND_EQ())
#define COND_GT() (COND_GE() && COND_NE())
#define COND_LE() (COND_LT() || COND_EQ())

/* Reversed conditions */
#define COND_NOT_CS() COND_CC()
#define COND_NOT_CC() COND_CS()
#define COND_NOT_VS() COND_VC()
#define COND_NOT_VC() COND_VS()
#define COND_NOT_NE() COND_EQ()
#define COND_NOT_EQ() COND_NE()
#define COND_NOT_MI() COND_PL()
#define COND_NOT_PL() COND_MI()
#define COND_NOT_LT() COND_GE()
#define COND_NOT_GE() COND_LT()
#define COND_NOT_HI() COND_LS()
#define COND_NOT_LS() COND_HI()
#define COND_NOT_GT() COND_LE()
#define COND_NOT_LE() COND_GT()

/* Not real conditions, but here for convenience */
#define COND_XS() (FLAG_X&0x100)
#define COND_XC() (!COND_XS)


/* Get the condition code register */
#define m68ki_get_ccr() ((COND_XS() >> 4) | \
						 (COND_MI() >> 4) | \
						 (COND_EQ() << 2) | \
						 (COND_VS() >> 6) | \
						 (COND_CS() >> 8))

/* Get the status register */
#define m68ki_get_sr() ( FLAG_T1              | \
						 FLAG_T0              | \
						(FLAG_S        << 11) | \
						(FLAG_M        << 11) | \
						 FLAG_INT_MASK        | \
						 m68ki_get_ccr())



/* ---------------------------- Cycle Counting ---------------------------- */

#define ADD_CYCLES(A)    m68ki_remaining_cycles += (A)
#define USE_CYCLES(A)    m68ki_remaining_cycles -= (A)
#define SET_CYCLES(A)    m68ki_remaining_cycles = A
#define GET_CYCLES()     m68ki_remaining_cycles
#define USE_ALL_CYCLES() m68ki_remaining_cycles %= CYC_INSTRUCTION[REG_IR]



/* ----------------------------- Read / Write ----------------------------- */

/* Read from the current address space */
#define m68ki_read_8(A)  m68ki_read_8_fc (A, FLAG_S | m68ki_get_address_space())
#define m68ki_read_16(A) m68ki_read_16_fc(A, FLAG_S | m68ki_get_address_space())
#define m68ki_read_32(A) m68ki_read_32_fc(A, FLAG_S | m68ki_get_address_space())

/* Write to the current data space */
#define m68ki_write_8(A, V)  m68ki_write_8_fc (A, FLAG_S | FUNCTION_CODE_USER_DATA, V)
#define m68ki_write_16(A, V) m68ki_write_16_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA, V)
#define m68ki_write_32(A, V) m68ki_write_32_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA, V)

#if M68K_SIMULATE_PD_WRITES
#define m68ki_write_32_pd(A, V) m68ki_write_32_pd_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA, V)
#else
#define m68ki_write_32_pd(A, V) m68ki_write_32_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA, V)
#endif

/* Map PC-relative reads */
#define m68ki_read_pcrel_8(A) m68k_read_pcrelative_8(A)
#define m68ki_read_pcrel_16(A) m68k_read_pcrelative_16(A)
#define m68ki_read_pcrel_32(A) m68k_read_pcrelative_32(A)

/* Read from the program space */
#define m68ki_read_program_8(A) 	m68ki_read_8_fc(A, FLAG_S | FUNCTION_CODE_USER_PROGRAM)
#define m68ki_read_program_16(A) 	m68ki_read_16_fc(A, FLAG_S | FUNCTION_CODE_USER_PROGRAM)
#define m68ki_read_program_32(A) 	m68ki_read_32_fc(A, FLAG_S | FUNCTION_CODE_USER_PROGRAM)

/* Read from the data space */
#define m68ki_read_data_8(A) 	m68ki_read_8_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA)
#define m68ki_read_data_16(A) 	m68ki_read_16_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA)
#define m68ki_read_data_32(A) 	m68ki_read_32_fc(A, FLAG_S | FUNCTION_CODE_USER_DATA)



/* ======================================================================== */
/* =============================== PROTOTYPES ============================= */
/* ======================================================================== */

typedef union
{
	uint64 i;
	double f;
} fp_reg;

typedef struct
{
	uint cpu_type;     /* CPU Type: 68000, 68008, 68010, 68EC020, 68020, 68EC030, 68030, 68EC040, or 68040 */
	uint dar[16];      /* Data and Address Registers */
	uint dar_save[16];  /* Saved Data and Address Registers (pushed onto the
						   stack when a bus error occurs)*/
	uint ppc;		   /* Previous program counter */
	uint pc;           /* Program Counter */
	uint sp[7];        /* User, Interrupt, and Master Stack Pointers */
	uint vbr;          /* Vector Base Register (m68010+) */
	uint sfc;          /* Source Function Code Register (m68010+) */
	uint dfc;          /* Destination Function Code Register (m68010+) */
	uint cacr;         /* Cache Control Register (m68020, unemulated) */
	uint caar;         /* Cache Address Register (m68020, unemulated) */
	uint ir;           /* Instruction Register */
	floatx80 fpr[8];     /* FPU Data Register (m68030/040) */
	uint fpiar;        /* FPU Instruction Address Register (m68040) */
	uint fpsr;         /* FPU Status Register (m68040) */
	uint fpcr;         /* FPU Control Register (m68040) */
#if M68K_EMULATE_060
    m68k060_atc atc060; /* CPU-owned; copied by get/set_context, cleared at reset */
    /* Optional experimental physical table bus. Unset in product profiles
     * until CPU memory translation and restart have passed P4 acceptance. */
    m68k060_mmu_bus mmu060_bus;
    unsigned mmu060_frame_active;
    unsigned mmu060_access_enabled,mmu060_sr_save;
#endif
#if M68K_EMULATE_060_FPU
    uint fpu060_present;
    m68k_fpu060_bus_diagnostic fpu060_bus_log,fpu060_bus_diagnostic;
    uint fpu060_bus_tracking,fpu060_bus_pending_kind,fpu060_bus_opcode_ready;
    uint fpu060_bus_logical,fpu060_bus_width,fpu060_bus_fc;
    void (*fpu060_bus_halt_callback)(const m68k_fpu060_bus_diagnostic*);
    uint64_t fpu060_state[256]; /* private FPU continuation, copied by context API */
#endif
	uint t1_flag;      /* Trace 1 */
	uint t0_flag;      /* Trace 0 */
	uint s_flag;       /* Supervisor */
	uint m_flag;       /* Master/Interrupt state */
	uint x_flag;       /* Extend */
	uint n_flag;       /* Negative */
	uint not_z_flag;   /* Zero, inverted for speedups */
	uint v_flag;       /* Overflow */
	uint c_flag;       /* Carry */
	uint int_mask;     /* I0-I2 */
	uint int_level;    /* State of interrupt pins IPL0-IPL2 -- ASG: changed from ints_pending */
	uint stopped;      /* Stopped state */
	uint pref_addr;    /* Last prefetch address */
	uint pref_data;    /* Data in the prefetch queue */
	uint address_mask; /* Available address pins */
	uint sr_mask;      /* Implemented status register bits */
	uint instr_mode;   /* Stores whether we are in instruction mode or group 0/1 exception mode */
	uint run_mode;     /* Stores whether we are processing a reset, bus error, address error, or something else */
	int    has_pmmu;     /* Indicates if a PMMU available (yes on 030, 040, no on EC030) */
	int    pmmu_enabled; /* Indicates if the PMMU is enabled */
	int    fpu_just_reset; /* Indicates the FPU was just reset */
	uint reset_cycles;

	/* Clocks required for instructions / exceptions */
	uint cyc_bcc_notake_b;
	uint cyc_bcc_notake_w;
	uint cyc_dbcc_f_noexp;
	uint cyc_dbcc_f_exp;
	uint cyc_scc_r_true;
	uint cyc_movem_w;
	uint cyc_movem_l;
	uint cyc_shift;
	uint cyc_reset;

	/* Virtual IRQ lines state */
	uint virq_state;
	uint nmi_pending;

	/* PMMU registers (68030 / 68851 style via PMOVE) */
	uint mmu_crp_aptr, mmu_crp_limit;
	uint mmu_srp_aptr, mmu_srp_limit;
	uint mmu_tc;
	uint16 mmu_sr;
	uint mmu030_tt0, mmu030_tt1;
	uint8 mmu030_access_size, mmu030_fault_size, mmu030_fault_frame, mmu030_fault_reason;
	uint16 mmu030_sr_save;
	uint8 mmu030_fetch_active, mmu030_fault_fetch;
	uint8 mmu030_lrmw_active, mmu030_fault_lrmw;
	uint32 mmu030_interrupt_token; /* transient until the exception frame exists */
	uint32 mmu030_write_value, mmu030_fault_write_value, mmu030_manual_pc, mmu030_manual_address, mmu030_manual_value, mmu030_manual_meta;
	uint32 mmu030_manual_fetch_pc, mmu030_manual_fetch_address, mmu030_manual_fetch_value, mmu030_manual_fetch_valid;
	/* Experimental split-transfer continuation. Full instruction replay is
	 * still required for accesses preceding the split transfer. */
	uint32 mmu030_split_address, mmu030_split_value, mmu030_split_meta;
	uint32 mmu030_resume_pc, mmu030_resume_address, mmu030_resume_value, mmu030_resume_meta;
	uint32 mmu030_read_count, mmu030_read_address, mmu030_read_value, mmu030_read_meta;
	uint32 mmu030_replay_address, mmu030_replay_value, mmu030_replay_meta;
	uint32 mmu030_read2_address, mmu030_read2_value, mmu030_read2_meta;
	uint32 mmu030_replay2_address, mmu030_replay2_value, mmu030_replay2_meta;
	uint32 mmu030_read_run_base, mmu030_read_run_meta, mmu030_read_run_count;
	uint32 mmu030_read_run_values[16];
	uint32 mmu030_replay_run_base, mmu030_replay_run_meta, mmu030_replay_run_count, mmu030_replay_run_index;
	uint32 mmu030_replay_run_values[16];
	/* Overflow of the eight values fitting in a format B frame. Entries remain
	 * reserved until that frame returns; never overwrite a live frame's data. */
	uint32 mmu030_restart_pool[64][138], mmu030_restart_generation, mmu030_suspended[64];
	uint32 mmu030_deferred_trace[64][3]; /* valid, frame SP, trap instruction PC */
	uint32 mmu030_journal_count, mmu030_journal[32][3];
	uint32 mmu030_replay_journal_count, mmu030_replay_journal_index, mmu030_replay_journal[32][3];

	/* 68040 MMU / TT (MOVEC) — aligned with MAME m68kmusashi.
	 * TC bit15 enables translation; URP/SRP/ITTx/DTTx feed the 040 walker. */
	uint mmu_urp_aptr;
	uint mmu_srp040_aptr;
	uint mmu_itt0;
	uint mmu_itt1;
	uint mmu_dtt0;
	uint mmu_dtt1;
	uint mmu_sr_040;	/* 68040 MMUSR (MOVEC / PTEST) */
	uint16 mmu_tmp_fc;	/* FC for current translate */
	uint8 mmu_tmp_rw;	/* 1=read, 0=write */
	uint16 mmu_tmp_sr;	/* scratch status during 040 walk */
    uint exception_instruction_pending; /* 060: 1=entry, 2=executing first handler instruction */
	uint pcr, buscr;   /* Experimental 68060; initial profile has FPU/MMU disabled. */

	const uint8* cyc_instruction;
	const uint8* cyc_exception;

	/* Callbacks to host */
	int  (*int_ack_callback)(int int_line);           /* Interrupt Acknowledge */
	void (*bkpt_ack_callback)(unsigned int data);     /* Breakpoint Acknowledge */
	void (*reset_instr_callback)(void);               /* Called when a RESET instruction is encountered */
 	void (*cmpild_instr_callback)(unsigned int, int); /* Called when a CMPI.L #v, Dn instruction is encountered */
 	void (*rte_instr_callback)(void);                 /* Called when a RTE instruction is encountered */
	int  (*tas_instr_callback)(void);                 /* Called when a TAS instruction is encountered, allows / disallows writeback */
	int  (*illg_instr_callback)(int);                 /* Called when an illegal instruction is encountered, allows handling */
	void (*pc_changed_callback)(unsigned int new_pc); /* Called when the PC changes by a large amount */
	void (*set_fc_callback)(unsigned int new_fc);     /* Called when the CPU function code changes */
	void (*instr_hook_callback)(unsigned int pc);     /* Called every instruction cycle prior to execution */

} m68ki_cpu_core;


extern m68ki_cpu_core m68ki_cpu;
extern sint           m68ki_remaining_cycles;
extern uint           m68ki_tracing;
extern const uint8    m68ki_shift_8_table[];
extern const uint16   m68ki_shift_16_table[];
extern const uint     m68ki_shift_32_table[];
extern const uint8    m68ki_exception_cycle_table[][256];
extern uint           m68ki_address_space;
extern const uint8    m68ki_ea_idx_cycle_table[];

extern uint           m68ki_aerr_address;
extern uint           m68ki_aerr_write_mode;
extern uint           m68ki_aerr_fc;

/* Forward declarations to keep some of the macros happy */
static inline uint m68ki_read_16_fc (uint address, uint fc);
static inline uint m68ki_read_32_fc (uint address, uint fc);
static inline uint m68ki_get_ea_ix(uint An);
static inline void m68ki_check_interrupts(void);            /* ASG: check for interrupts */

/* ======================================================================== */
/* =========================== UTILITY FUNCTIONS ========================== */
/* ======================================================================== */


/* ---------------------------- Read Immediate ---------------------------- */

extern uint pmmu_translate_addr(uint addr_in);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
extern int (*m68ki_030_board_check)(uint32,unsigned,unsigned,unsigned);
extern unsigned m68ki_030_data_active, m68ki_030_data_fc, m68ki_030_data_size;
extern uint32 m68ki_030_data_logical;
static inline void m68ki_030_data_begin(uint32 logical,unsigned fc,unsigned size)
{
    if(CPU_TYPE==CPU_TYPE_030) {
        m68ki_030_data_logical=logical; m68ki_030_data_fc=fc;
        m68ki_030_data_size=size; m68ki_030_data_active=1;
    }
}
static inline void m68ki_030_data_end(void) { m68ki_030_data_active=0; }
static inline void m68ki_030_journal_note(uint32 address,uint32 value,uint32 meta)
{
    unsigned n=m68ki_cpu.mmu030_journal_count++;
    if(n<32) {
        m68ki_cpu.mmu030_journal[n][0]=address;
        m68ki_cpu.mmu030_journal[n][1]=value;
        m68ki_cpu.mmu030_journal[n][2]=meta;
    }
}
static inline void m68ki_030_note_read(uint32 address,unsigned fc,unsigned size,uint32 value)
{
    if(CPU_TYPE!=CPU_TYPE_030 || m68ki_cpu.mmu030_fetch_active) return;
    m68ki_030_journal_note(address,value,(fc<<8)|size);
    unsigned n=m68ki_cpu.mmu030_read_count++;
    if(n==0) {
        m68ki_cpu.mmu030_read_run_base=address;
        m68ki_cpu.mmu030_read_run_meta=(fc<<8)|size;
        m68ki_cpu.mmu030_read_run_count=1;
        m68ki_cpu.mmu030_read_run_values[0]=value;
    } else if(m68ki_cpu.mmu030_read_run_count==n && n<16 &&
              m68ki_cpu.mmu030_read_run_meta==((fc<<8)|size) &&
              address==m68ki_cpu.mmu030_read_run_base+n*size) {
        m68ki_cpu.mmu030_read_run_values[n]=value;
        m68ki_cpu.mmu030_read_run_count=n+1;
    } else m68ki_cpu.mmu030_read_run_count=0;
    if(n == 0) {
        m68ki_cpu.mmu030_read_address=address; m68ki_cpu.mmu030_read_value=value;
        m68ki_cpu.mmu030_read_meta=(fc<<8)|size;
    } else if(n==1) {
        m68ki_cpu.mmu030_read2_address=address; m68ki_cpu.mmu030_read2_value=value;
        m68ki_cpu.mmu030_read2_meta=(fc<<8)|size;
    }
}
static inline void m68ki_030_replay_advance(void)
{
    m68ki_cpu.mmu030_replay_address=m68ki_cpu.mmu030_replay2_address;
    m68ki_cpu.mmu030_replay_value=m68ki_cpu.mmu030_replay2_value;
    m68ki_cpu.mmu030_replay_meta=m68ki_cpu.mmu030_replay2_meta;
    m68ki_cpu.mmu030_replay2_meta=0;
}
static inline int m68ki_030_replay_meta_valid(uint32 meta)
{
    uint32 t=meta&0xffffu, flags=meta&0x00ff0000u, count=meta>>24;
    if ((t & ~0x7ffu) || ((t & 0xffu)!=1 && (t & 0xffu)!=2 && (t & 0xffu)!=4)) return 0;
    if (!flags) return count==0; /* a single read */
    return (flags==0x10000u || flags==0x30000u || flags==0x70000u) && count>=1 && count<=32;
}
extern jmp_buf m68ki_bus_error_jmp_buf;
static inline void m68ki_030_replay_mismatch(void)
{
    /* Repeating an earlier device access is unsafe if a handler changed the
     * replay path or the private restart state is damaged. */
    CPU_STOPPED=STOP_LEVEL_HALT; SET_CYCLES(0);
    longjmp(m68ki_bus_error_jmp_buf,1);
}
static inline int m68ki_030_replay_read(uint32 address,unsigned fc,unsigned size,uint32 *value)
{
    if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_replay_journal_count &&
       m68ki_cpu.mmu030_resume_pc==REG_PPC && !m68ki_cpu.mmu030_fetch_active) {
        unsigned idx=m68ki_cpu.mmu030_replay_journal_index;
        if(idx<m68ki_cpu.mmu030_replay_journal_count && m68ki_cpu.mmu030_replay_journal[idx][0]==address &&
           m68ki_cpu.mmu030_replay_journal[idx][2]==((fc<<8)|size)) {
            *value=m68ki_cpu.mmu030_replay_journal[idx][1];
            if(++m68ki_cpu.mmu030_replay_journal_index==m68ki_cpu.mmu030_replay_journal_count)
                m68ki_cpu.mmu030_replay_journal_count=0;
            m68ki_030_note_read(address,fc,size,*value); return 1;
        }
        m68ki_030_replay_mismatch();
    }
    if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_replay_run_count &&
       m68ki_cpu.mmu030_resume_pc==REG_PPC && !m68ki_cpu.mmu030_fetch_active) {
        unsigned idx=m68ki_cpu.mmu030_replay_run_index;
        if(m68ki_cpu.mmu030_replay_run_meta==((fc<<8)|size) && idx<m68ki_cpu.mmu030_replay_run_count &&
           address==m68ki_cpu.mmu030_replay_run_base+idx*size) {
            *value=m68ki_cpu.mmu030_replay_run_values[idx];
            if(++m68ki_cpu.mmu030_replay_run_index==m68ki_cpu.mmu030_replay_run_count)
                m68ki_cpu.mmu030_replay_run_count=0;
            m68ki_030_note_read(address,fc,size,*value);
            return 1;
        }
        m68ki_030_replay_mismatch();
    }
    if(CPU_TYPE!=CPU_TYPE_030 || !m68ki_cpu.mmu030_replay_meta ||
       m68ki_cpu.mmu030_resume_pc!=REG_PPC || m68ki_cpu.mmu030_fetch_active) return 0;
    if(m68ki_cpu.mmu030_replay_address!=address || m68ki_cpu.mmu030_replay_meta!=((fc<<8)|size)) {
        m68ki_030_replay_mismatch();
    }
    *value=m68ki_cpu.mmu030_replay_value; m68ki_030_replay_advance();
    m68ki_030_note_read(address,fc,size,*value);
    return 1;
}
static inline void m68ki_030_note_write(uint32 address,unsigned fc,unsigned size,uint32 value)
{
    unsigned n;
    uint32 *prior_address, *prior_meta, base=0x10000u|(fc<<8)|size;
    if(CPU_TYPE!=CPU_TYPE_030) return;
    m68ki_030_journal_note(address,value,base);
    m68ki_cpu.mmu030_read_run_count=0;
    n=m68ki_cpu.mmu030_read_count;
    if(n && n<=2) {
        prior_address=n==1 ? &m68ki_cpu.mmu030_read_address : &m68ki_cpu.mmu030_read2_address;
        prior_meta=n==1 ? &m68ki_cpu.mmu030_read_meta : &m68ki_cpu.mmu030_read2_meta;
        if((*prior_meta&0x00f9ffffu)==base && (*prior_meta>>24)<32) {
            unsigned count=*prior_meta>>24;
            int descending=!!(*prior_meta&0x00040000u);
            if(count==1 && address==*prior_address-size) descending=1;
            if(address==(descending ? *prior_address-count*size : *prior_address+count*size)) {
                *prior_meta=(*prior_meta+0x01000000u)|0x00020000u|(descending ? 0x00040000u : 0);
                return;
            }
        }
    }
    m68ki_cpu.mmu030_read_count=n+1;
    if(n == 0) {
        m68ki_cpu.mmu030_read_address=address; m68ki_cpu.mmu030_read_value=value;
        m68ki_cpu.mmu030_read_meta=0x01000000u|base;
    } else if(n==1) {
        m68ki_cpu.mmu030_read2_address=address; m68ki_cpu.mmu030_read2_value=value;
        m68ki_cpu.mmu030_read2_meta=0x01000000u|base;
    }
}
static inline int m68ki_030_replay_write(uint32 address,unsigned fc,unsigned size,uint32 value)
{
    if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_replay_journal_count &&
       m68ki_cpu.mmu030_resume_pc==REG_PPC) {
        unsigned idx=m68ki_cpu.mmu030_replay_journal_index;
        if(idx<m68ki_cpu.mmu030_replay_journal_count && m68ki_cpu.mmu030_replay_journal[idx][0]==address &&
           m68ki_cpu.mmu030_replay_journal[idx][1]==value &&
           m68ki_cpu.mmu030_replay_journal[idx][2]==(0x10000u|(fc<<8)|size)) {
            if(++m68ki_cpu.mmu030_replay_journal_index==m68ki_cpu.mmu030_replay_journal_count)
                m68ki_cpu.mmu030_replay_journal_count=0;
            m68ki_030_note_write(address,fc,size,value); return 1;
        }
        m68ki_030_replay_mismatch();
    }
    if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_replay_run_count &&
       m68ki_cpu.mmu030_resume_pc==REG_PPC)
        m68ki_030_replay_mismatch();
    if(CPU_TYPE!=CPU_TYPE_030 || !m68ki_cpu.mmu030_replay_meta ||
       m68ki_cpu.mmu030_resume_pc!=REG_PPC) return 0;
    if(m68ki_cpu.mmu030_replay_address!=address ||
       (m68ki_cpu.mmu030_replay_meta&0x00f9ffffu)!=(0x10000u|(fc<<8)|size) ||
       (!(m68ki_cpu.mmu030_replay_meta&0x20000u) && m68ki_cpu.mmu030_replay_value!=value)) {
        m68ki_030_replay_mismatch();
    }
    if((m68ki_cpu.mmu030_replay_meta>>24)>1) {
        if(m68ki_cpu.mmu030_replay_meta&0x00040000u) m68ki_cpu.mmu030_replay_address-=size;
        else m68ki_cpu.mmu030_replay_address+=size;
        m68ki_cpu.mmu030_replay_meta-=0x01000000u;
    } else m68ki_030_replay_advance();
    m68ki_030_note_write(address,fc,size,value);
    return 1;
}
static inline int m68ki_030_manual_read(uint32 address,unsigned fc,unsigned size,uint32 *value)
{
    if(CPU_TYPE!=CPU_TYPE_030 || m68ki_cpu.mmu030_fetch_active || m68ki_cpu.mmu030_manual_pc!=REG_PPC ||
       m68ki_cpu.mmu030_manual_address!=address || m68ki_cpu.mmu030_manual_meta!=((fc<<8)|size)) return 0;
    *value=m68ki_cpu.mmu030_manual_value;
    if(size==1) *value&=0xffu; else if(size==2) *value&=0xffffu;
    m68ki_cpu.mmu030_manual_meta=0;
    m68ki_030_note_read(address,fc,size,*value);
    return 1;
}
static inline int m68ki_030_manual_write(uint32 address,unsigned fc,unsigned size,uint32 value)
{
    if(CPU_TYPE!=CPU_TYPE_030 || m68ki_cpu.mmu030_manual_pc!=REG_PPC ||
       m68ki_cpu.mmu030_manual_address!=address || m68ki_cpu.mmu030_manual_meta!=(0x10000u|(fc<<8)|size)) return 0;
    m68ki_cpu.mmu030_manual_meta=0;
    m68ki_030_note_write(address,fc,size,value);
    return 1;
}
void m68ki_030_board_fault(uint32 logical,unsigned fc,unsigned size,unsigned write);
static inline void m68ki_030_check_board(uint32 physical,uint32 logical,unsigned fc,unsigned size,unsigned write)
{
	if (CPU_TYPE==CPU_TYPE_030 && m68ki_030_board_check &&
	    !m68ki_030_board_check(physical,fc,size,write))
		m68ki_030_board_fault(logical,fc,size,write);
}
static inline int m68ki_030_crosses_page(uint address, unsigned size)
{
	unsigned ps=(m68ki_cpu.mmu_tc >> 20) & 15;
	uint32 mask;
	if (CPU_TYPE != CPU_TYPE_030 || size < 2)
		return 0;
	/* The handler may have changed TC or the page size before RTE. */
	if (m68ki_cpu.mmu030_resume_meta && m68ki_cpu.mmu030_resume_pc==REG_PPC &&
	    m68ki_cpu.mmu030_resume_address==address &&
	    ((m68ki_cpu.mmu030_resume_meta>>8)&0xffu)==size) return 1;
	/* The 68030 allows odd-aligned word/long data accesses; the legacy host
	 * word callbacks reject them, so split these into physical bus bytes. */
	if (address & 1u) return 1;
	if (!PMMU_ENABLED || ps < 8) return 0;
	mask=(1u << ps)-1u;
	return (address & mask) > mask-(size-1u);
}
static inline uint m68ki_030_cross_read(uint address, uint fc, unsigned size)
{
	unsigned i=0; uint value=0;
	uint32 meta=(size<<8)|(fc<<16);
	if(m68ki_cpu.mmu030_resume_meta && m68ki_cpu.mmu030_resume_pc==REG_PPC &&
	   m68ki_cpu.mmu030_resume_address==address &&
	   (m68ki_cpu.mmu030_resume_meta & ~0xffu)==meta) {
		i=m68ki_cpu.mmu030_resume_meta&0xffu;
		value=m68ki_cpu.mmu030_resume_value;
		m68ki_cpu.mmu030_resume_meta=0;
	}
	if(m68ki_cpu.mmu030_manual_pc==REG_PPC && m68ki_cpu.mmu030_manual_address==address+i &&
	   m68ki_cpu.mmu030_manual_meta==((fc<<8)|(size-i))) {
		unsigned remaining=size-i;
		uint32 mask=remaining==4 ? 0xffffffffu : (1u<<(8*remaining))-1u;
		value=remaining==4 ? m68ki_cpu.mmu030_manual_value : (value<<(8*remaining))|(m68ki_cpu.mmu030_manual_value&mask);
		m68ki_cpu.mmu030_manual_meta=0; m68ki_cpu.mmu030_split_meta=0;
		return value;
	}
	m68ki_cpu.mmu030_split_address=address;
	m68ki_cpu.mmu030_split_value=value;
	m68ki_cpu.mmu030_split_meta=meta|i;
	while(i<size) {
		unsigned beat=((address+i)&1u) || size-i==1 ? 1u : 2u;
		uint physical;
		m68ki_cpu.mmu_tmp_fc=(uint16)fc; m68ki_cpu.mmu_tmp_rw=1;
		m68ki_cpu.mmu030_access_size=(uint8)(size-i);
		physical=PMMU_ENABLED ? pmmu_translate_addr(address+i) : address+i;
		m68ki_030_check_board(physical,address+i,fc,beat,0);
		m68ki_030_data_begin(address+i,fc,size-i);
		if (beat==1) value=(value<<8)|m68k_read_memory_8(ADDRESS_68K(physical));
		else value=(value<<16)|m68k_read_memory_16(ADDRESS_68K(physical));
		m68ki_030_data_end();
		i+=beat;
		m68ki_cpu.mmu030_split_value=value;
		m68ki_cpu.mmu030_split_meta=meta|i;
	}
	m68ki_cpu.mmu030_split_meta=0;
	return value;
}
static inline void m68ki_030_cross_write(uint address, uint fc, unsigned size, uint value)
{
	unsigned i=0;
	uint32 meta=0x01000000u|(size<<8)|(fc<<16);
	if(m68ki_cpu.mmu030_resume_meta && m68ki_cpu.mmu030_resume_pc==REG_PPC &&
	   m68ki_cpu.mmu030_resume_address==address && m68ki_cpu.mmu030_resume_value==value &&
	   (m68ki_cpu.mmu030_resume_meta & ~0xffu)==meta) {
		i=m68ki_cpu.mmu030_resume_meta&0xffu;
		m68ki_cpu.mmu030_resume_meta=0;
	}
	if(m68ki_cpu.mmu030_manual_pc==REG_PPC && m68ki_cpu.mmu030_manual_address==address+i &&
	   m68ki_cpu.mmu030_manual_meta==(0x10000u|(fc<<8)|(size-i))) {
		m68ki_cpu.mmu030_manual_meta=0; m68ki_cpu.mmu030_split_meta=0; return;
	}
	m68ki_cpu.mmu030_split_address=address;
	m68ki_cpu.mmu030_split_value=value;
	m68ki_cpu.mmu030_split_meta=meta|i;
	while(i<size) {
		unsigned beat=((address+i)&1u) || size-i==1 ? 1u : 2u;
		uint physical;
		m68ki_cpu.mmu_tmp_fc=(uint16)fc; m68ki_cpu.mmu_tmp_rw=0;
		m68ki_cpu.mmu030_access_size=(uint8)(size-i);
		m68ki_cpu.mmu030_write_value=(size-i)==4 ? value : value&((1u<<(8*(size-i)))-1u);
		physical=PMMU_ENABLED ? pmmu_translate_addr(address+i) : address+i;
		m68ki_030_check_board(physical,address+i,fc,beat,1);
		m68ki_030_data_begin(address+i,fc,size-i);
		if (beat==1) m68k_write_memory_8(ADDRESS_68K(physical),value >> (8*(size-i-1)));
		else m68k_write_memory_16(ADDRESS_68K(physical),value >> (8*(size-i-2)));
		m68ki_030_data_end();
		i+=beat;
		m68ki_cpu.mmu030_split_meta=meta|i;
	}
	m68ki_cpu.mmu030_split_meta=0;
}
#endif
#if M68K_EMULATE_060
#define M68KI_060_MMU_ACTIVE (CPU_TYPE_IS_060(CPU_TYPE) && m68ki_cpu.mmu060_access_enabled && m68ki_cpu.mmu060_bus.read32 && m68ki_cpu.mmu060_bus.write32 && m68ki_cpu.mmu060_bus.read_data && m68ki_cpu.mmu060_bus.write_data)
uint m68ki_060_mmu_read(uint address,uint fc,unsigned size,unsigned fetch);
void m68ki_060_mmu_write(uint address,uint fc,unsigned size,uint value);
uint m68ki_060_mmu_read_locked(uint address,uint fc,unsigned size);
void m68ki_060_mmu_write_locked(uint address,uint fc,unsigned size,uint value);
uint m68ki_060_mmu_read_rmw(uint address,uint fc,unsigned size);
uint m68ki_060_mmu_read_moves(uint address,uint fc,unsigned size);
void m68ki_060_mmu_write_moves(uint address,uint fc,unsigned size,uint value);
void m68ki_060_mmu_move16(uint address,uint *words,unsigned write);
void m68ki_060_mmu_use_host_bus(unsigned enabled);
void m68ki_060_mmu_write_rmw(uint address,uint fc,unsigned size,uint value);
void m68ki_060_mmu_access_fault(uint address,uint fslw);
#if M68K_EMULATE_060_FPU
int m68ki_060_fp_trap_fault(uint address,uint fslw,unsigned vector);
#endif
#endif

/* Handles all immediate reads, does address error check, function code setting,
 * and prefetching if they are enabled in m68kconf.h
 */
#if M68K_EMULATE_060_FPU
static inline void m68ki_060_fp_logical_access(uint a,unsigned width,unsigned fc) {
    if(m68ki_cpu.fpu060_bus_tracking) {
        m68ki_cpu.fpu060_bus_logical=a;m68ki_cpu.fpu060_bus_width=width;m68ki_cpu.fpu060_bus_fc=fc;
    }
}
#else
#define m68ki_060_fp_logical_access(a,w,fc) ((void)0)
#endif
static inline uint m68ki_read_imm_16(void)
{
    m68ki_060_fp_logical_access(REG_PC,2,FLAG_S|FUNCTION_CODE_USER_PROGRAM);
	m68ki_set_fc(FLAG_S | FUNCTION_CODE_USER_PROGRAM); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error(REG_PC, MODE_READ, FLAG_S | FUNCTION_CODE_USER_PROGRAM); /* auto-disable (see m68kcpu.h) */
#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) {
        uint address=REG_PC; REG_PC+=2;
        return m68ki_060_mmu_read(address,FLAG_S|FUNCTION_CODE_USER_PROGRAM,2,1);
    }
#endif

#if M68K_SEPARATE_READS
#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 1;
		address = pmmu_translate_addr(address);
	}
#endif
#endif

#if M68K_EMULATE_PREFETCH
{
	uint result;
	if(REG_PC != CPU_PREF_ADDR)
	{
		CPU_PREF_ADDR = REG_PC;
		CPU_PREF_DATA = m68k_read_immediate_16(ADDRESS_68K(CPU_PREF_ADDR));
	}
	result = MASK_OUT_ABOVE_16(CPU_PREF_DATA);
	REG_PC += 2;
	CPU_PREF_ADDR = REG_PC;
	CPU_PREF_DATA = m68k_read_immediate_16(ADDRESS_68K(CPU_PREF_ADDR));
	return result;
}
#else
	REG_PC += 2;
	{
		uint value;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_manual_fetch_valid &&
		   m68ki_cpu.mmu030_manual_fetch_pc==REG_PPC && m68ki_cpu.mmu030_manual_fetch_address==REG_PC-2) {
			m68ki_cpu.mmu030_manual_fetch_valid=0;
			return m68ki_cpu.mmu030_manual_fetch_value & 0xffffu;
		}
		if(CPU_TYPE==CPU_TYPE_030) m68ki_cpu.mmu030_fetch_active=1;
#endif
		value=m68k_read_immediate_16(ADDRESS_68K(REG_PC-2));
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		m68ki_cpu.mmu030_fetch_active=0;
#endif
		return value;
	}
#endif /* M68K_EMULATE_PREFETCH */
}

static inline uint m68ki_read_imm_8(void)
{
	/* map read immediate 8 to read immediate 16 */
	return MASK_OUT_ABOVE_8(m68ki_read_imm_16());
}

static inline uint m68ki_read_imm_32(void)
{
    m68ki_060_fp_logical_access(REG_PC,4,FLAG_S|FUNCTION_CODE_USER_PROGRAM);
#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) {
        uint address=REG_PC;
        m68ki_set_fc(FLAG_S|FUNCTION_CODE_USER_PROGRAM);
        m68ki_check_address_error(address,MODE_READ,FLAG_S|FUNCTION_CODE_USER_PROGRAM);
        REG_PC+=4;
        return m68ki_060_mmu_read(address,FLAG_S|FUNCTION_CODE_USER_PROGRAM,4,1);
    }
#endif
#if M68K_SEPARATE_READS
#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 1;
		address = pmmu_translate_addr(address);
	}
#endif
#endif

#if M68K_EMULATE_PREFETCH
	uint temp_val;

	m68ki_set_fc(FLAG_S | FUNCTION_CODE_USER_PROGRAM); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error(REG_PC, MODE_READ, FLAG_S | FUNCTION_CODE_USER_PROGRAM); /* auto-disable (see m68kcpu.h) */

	if(REG_PC != CPU_PREF_ADDR)
	{
		CPU_PREF_ADDR = REG_PC;
		CPU_PREF_DATA = m68k_read_immediate_16(ADDRESS_68K(CPU_PREF_ADDR));
	}
	temp_val = MASK_OUT_ABOVE_16(CPU_PREF_DATA);
	REG_PC += 2;
	CPU_PREF_ADDR = REG_PC;
	CPU_PREF_DATA = m68k_read_immediate_16(ADDRESS_68K(CPU_PREF_ADDR));

	temp_val = MASK_OUT_ABOVE_32((temp_val << 16) | MASK_OUT_ABOVE_16(CPU_PREF_DATA));
	REG_PC += 2;
	CPU_PREF_ADDR = REG_PC;
	CPU_PREF_DATA = m68k_read_immediate_16(ADDRESS_68K(CPU_PREF_ADDR));

	return temp_val;
#else
	m68ki_set_fc(FLAG_S | FUNCTION_CODE_USER_PROGRAM); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error(REG_PC, MODE_READ, FLAG_S | FUNCTION_CODE_USER_PROGRAM); /* auto-disable (see m68kcpu.h) */
	REG_PC += 4;
	{
		uint value;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_manual_fetch_valid &&
		   m68ki_cpu.mmu030_manual_fetch_pc==REG_PPC &&
		   (m68ki_cpu.mmu030_manual_fetch_address==REG_PC-4 || m68ki_cpu.mmu030_manual_fetch_address==REG_PC-2)) {
			uint32 address=REG_PC-4, high, low;
			uint32 fc=FLAG_S|FUNCTION_CODE_USER_PROGRAM;
			m68ki_cpu.mmu030_fetch_active=1;
			if(m68ki_cpu.mmu030_manual_fetch_address==address) {
				high=m68ki_cpu.mmu030_manual_fetch_value&0xffffu; m68ki_cpu.mmu030_manual_fetch_valid=0;
			} else if(m68ki_cpu.mmu030_resume_pc==REG_PPC && m68ki_cpu.mmu030_resume_address==address &&
			          m68ki_cpu.mmu030_resume_meta==((fc<<16)|(4u<<8)|2u)) {
				high=m68ki_cpu.mmu030_resume_value&0xffffu; m68ki_cpu.mmu030_resume_meta=0;
			} else high=m68ki_read_program_16(ADDRESS_68K(address));
			if(m68ki_cpu.mmu030_manual_fetch_valid && m68ki_cpu.mmu030_manual_fetch_address==address+2) {
				low=m68ki_cpu.mmu030_manual_fetch_value&0xffffu; m68ki_cpu.mmu030_manual_fetch_valid=0;
			} else low=m68ki_read_program_16(ADDRESS_68K(address+2));
			m68ki_cpu.mmu030_fetch_active=0;
			return (high<<16)|low;
		}
		if(CPU_TYPE==CPU_TYPE_030) m68ki_cpu.mmu030_fetch_active=1;
#endif
		value=m68k_read_immediate_32(ADDRESS_68K(REG_PC-4));
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		m68ki_cpu.mmu030_fetch_active=0;
#endif
		return value;
	}
#endif /* M68K_EMULATE_PREFETCH */
}

/* ------------------------- Top level read/write ------------------------- */

/* Handles all memory accesses (except for immediate reads if they are
 * configured to use separate functions in m68kconf.h).
 * All memory accesses must go through these top level functions.
 * These functions will also check for address error and set the function
 * code if they are enabled in m68kconf.h.
 */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
#define M68KI_030_ACCESS_SIZE(n) (m68ki_cpu.mmu030_access_size=(n))
#define M68KI_030_LOGICAL uint32 mmu030_logical=address
#define M68KI_030_CHECK(fc,n,wr) do { m68ki_030_check_board(ADDRESS_68K(address),mmu030_logical,fc,n,wr); m68ki_030_data_begin(mmu030_logical,fc,n); } while(0)
#define M68KI_030_END() m68ki_030_data_end()
#define M68KI_030_REPLAY(fc,n) do { uint32 replay_value; if(m68ki_030_replay_read(address,fc,n,&replay_value) || m68ki_030_manual_read(address,fc,n,&replay_value)) return replay_value; } while(0)
#define M68KI_030_NOTE(fc,n,v) m68ki_030_note_read(mmu030_logical,fc,n,v)
#define M68KI_030_REPLAY_WRITE(fc,n,v) do { if(m68ki_030_replay_write(address,fc,n,v) || m68ki_030_manual_write(address,fc,n,v)) return; } while(0)
#define M68KI_030_NOTE_WRITE(fc,n,v) m68ki_030_note_write(mmu030_logical,fc,n,v)
#define M68KI_030_WRITE_VALUE(v) (m68ki_cpu.mmu030_write_value=(v))
#else
#define M68KI_030_ACCESS_SIZE(n) ((void)0)
#define M68KI_030_LOGICAL ((void)0)
#define M68KI_030_CHECK(fc,n,wr) ((void)0)
#define M68KI_030_END() ((void)0)
#define M68KI_030_REPLAY(fc,n) ((void)0)
#define M68KI_030_NOTE(fc,n,v) ((void)0)
#define M68KI_030_REPLAY_WRITE(fc,n,v) ((void)0)
#define M68KI_030_NOTE_WRITE(fc,n,v) ((void)0)
#define M68KI_030_WRITE_VALUE(v) ((void)0)
#endif
static inline uint m68ki_read_8_fc(uint address, uint fc)
{
	M68KI_030_LOGICAL;
	M68KI_030_ACCESS_SIZE(1);
	M68KI_030_REPLAY(fc,1);
    m68ki_060_fp_logical_access(address,1,fc);
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */

#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) { return m68ki_060_mmu_read(address,fc,1,0); }
#endif

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 1;
		address = pmmu_translate_addr(address);
	}
#endif

	M68KI_030_CHECK(fc,1,0);
	{ uint value=m68k_read_memory_8(ADDRESS_68K(address)); M68KI_030_END(); M68KI_030_NOTE(fc,1,value); return value; }
}
static inline uint m68ki_read_16_fc(uint address, uint fc)
{
	M68KI_030_LOGICAL;
	M68KI_030_ACCESS_SIZE(2);
	M68KI_030_REPLAY(fc,2);
    m68ki_060_fp_logical_access(address,2,fc);
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error_010_less(address, MODE_READ, fc); /* auto-disable (see m68kcpu.h) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (m68ki_030_crosses_page(address,2)) { uint v=m68ki_030_cross_read(address,fc,2); M68KI_030_NOTE(fc,2,v); return v; }
#endif

#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) { return m68ki_060_mmu_read(address,fc,2,0); }
#endif

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 1;
		address = pmmu_translate_addr(address);
	}
#endif

	M68KI_030_CHECK(fc,2,0);
	{ uint value=m68k_read_memory_16(ADDRESS_68K(address)); M68KI_030_END(); M68KI_030_NOTE(fc,2,value); return value; }
}
static inline uint m68ki_read_32_fc(uint address, uint fc)
{
	M68KI_030_LOGICAL;
	M68KI_030_ACCESS_SIZE(4);
	M68KI_030_REPLAY(fc,4);
    m68ki_060_fp_logical_access(address,4,fc);
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error_010_less(address, MODE_READ, fc); /* auto-disable (see m68kcpu.h) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (m68ki_030_crosses_page(address,4)) { uint v=m68ki_030_cross_read(address,fc,4); M68KI_030_NOTE(fc,4,v); return v; }
#endif

#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) { return m68ki_060_mmu_read(address,fc,4,0); }
#endif

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 1;
		address = pmmu_translate_addr(address);
	}
#endif

	M68KI_030_CHECK(fc,4,0);
	{ uint value=m68k_read_memory_32(ADDRESS_68K(address)); M68KI_030_END(); M68KI_030_NOTE(fc,4,value); return value; }
}

static inline void m68ki_write_8_fc(uint address, uint fc, uint value)
{
	M68KI_030_LOGICAL;
	M68KI_030_WRITE_VALUE(value&0xffu);
	M68KI_030_ACCESS_SIZE(1);
	M68KI_030_REPLAY_WRITE(fc,1,value);
    m68ki_060_fp_logical_access(address,1,fc);
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */

#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) { m68ki_060_mmu_write(address,fc,1,value); return; }
#endif

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 0;
		address = pmmu_translate_addr(address);
	}
#endif

	M68KI_030_CHECK(fc,1,1);
	m68k_write_memory_8(ADDRESS_68K(address), value);
	M68KI_030_END();
	M68KI_030_NOTE_WRITE(fc,1,value);
}
static inline void m68ki_write_16_fc(uint address, uint fc, uint value)
{
	M68KI_030_LOGICAL;
	M68KI_030_WRITE_VALUE(value&0xffffu);
	M68KI_030_ACCESS_SIZE(2);
	M68KI_030_REPLAY_WRITE(fc,2,value);
    m68ki_060_fp_logical_access(address,2,fc);
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error_010_less(address, MODE_WRITE, fc); /* auto-disable (see m68kcpu.h) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (m68ki_030_crosses_page(address,2)) { m68ki_030_cross_write(address,fc,2,value); M68KI_030_NOTE_WRITE(fc,2,value); return; }
#endif

#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) { m68ki_060_mmu_write(address,fc,2,value); return; }
#endif

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 0;
		address = pmmu_translate_addr(address);
	}
#endif

	M68KI_030_CHECK(fc,2,1);
	m68k_write_memory_16(ADDRESS_68K(address), value);
	M68KI_030_END();
	M68KI_030_NOTE_WRITE(fc,2,value);
}
static inline void m68ki_write_32_fc(uint address, uint fc, uint value)
{
	M68KI_030_LOGICAL;
	M68KI_030_WRITE_VALUE(value);
	M68KI_030_ACCESS_SIZE(4);
	M68KI_030_REPLAY_WRITE(fc,4,value);
    m68ki_060_fp_logical_access(address,4,fc);
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error_010_less(address, MODE_WRITE, fc); /* auto-disable (see m68kcpu.h) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (m68ki_030_crosses_page(address,4)) { m68ki_030_cross_write(address,fc,4,value); M68KI_030_NOTE_WRITE(fc,4,value); return; }
#endif

#if M68K_EMULATE_060
    if(M68KI_060_MMU_ACTIVE) { m68ki_060_mmu_write(address,fc,4,value); return; }
#endif

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 0;
		address = pmmu_translate_addr(address);
	}
#endif

	M68KI_030_CHECK(fc,4,1);
	m68k_write_memory_32(ADDRESS_68K(address), value);
	M68KI_030_END();
	M68KI_030_NOTE_WRITE(fc,4,value);
}

#if M68K_SIMULATE_PD_WRITES
static inline void m68ki_write_32_pd_fc(uint address, uint fc, uint value)
{
	(void)fc;
	m68ki_set_fc(fc); /* auto-disable (see m68kcpu.h) */
	m68ki_check_address_error_010_less(address, MODE_WRITE, fc); /* auto-disable (see m68kcpu.h) */

#if M68K_EMULATE_PMMU
	/* 68040: always run translator so TTx transparent maps apply even when
	 * TC.E is clear (MAME behaviour). 68030: only when PMMU enabled. */
	if (PMMU_ENABLED || CPU_TYPE_IS_040_VARIANT(CPU_TYPE))
	{
		m68ki_cpu.mmu_tmp_fc = (uint16)fc;
		m68ki_cpu.mmu_tmp_rw = 0;
		address = pmmu_translate_addr(address);
	}
#endif

	m68k_write_memory_32_pd(ADDRESS_68K(address), value);
}
#endif

/* --------------------- Effective Address Calculation -------------------- */

/* The program counter relative addressing modes cause operands to be
 * retrieved from program space, not data space.
 */
static inline uint m68ki_get_ea_pcdi(void)
{
	uint old_pc = REG_PC;
	m68ki_use_program_space(); /* auto-disable */
	return old_pc + MAKE_INT_16(m68ki_read_imm_16());
}


static inline uint m68ki_get_ea_pcix(void)
{
	m68ki_use_program_space(); /* auto-disable */
	return m68ki_get_ea_ix(REG_PC);
}

/* Indexed addressing modes are encoded as follows:
 *
 * Base instruction format:
 * F E D C B A 9 8 7 6 | 5 4 3 | 2 1 0
 * x x x x x x x x x x | 1 1 0 | BASE REGISTER      (An)
 *
 * Base instruction format for destination EA in move instructions:
 * F E D C | B A 9    | 8 7 6 | 5 4 3 2 1 0
 * x x x x | BASE REG | 1 1 0 | X X X X X X       (An)
 *
 * Brief extension format:
 *  F  |  E D C   |  B  |  A 9  | 8 | 7 6 5 4 3 2 1 0
 * D/A | REGISTER | W/L | SCALE | 0 |  DISPLACEMENT
 *
 * Full extension format:
 *  F     E D C      B     A 9    8   7    6    5 4       3   2 1 0
 * D/A | REGISTER | W/L | SCALE | 1 | BS | IS | BD SIZE | 0 | I/IS
 * BASE DISPLACEMENT (0, 16, 32 bit)                (bd)
 * OUTER DISPLACEMENT (0, 16, 32 bit)               (od)
 *
 * D/A:     0 = Dn, 1 = An                          (Xn)
 * W/L:     0 = W (sign extend), 1 = L              (.SIZE)
 * SCALE:   00=1, 01=2, 10=4, 11=8                  (*SCALE)
 * BS:      0=add base reg, 1=suppress base reg     (An suppressed)
 * IS:      0=add index, 1=suppress index           (Xn suppressed)
 * BD SIZE: 00=reserved, 01=NULL, 10=Word, 11=Long  (size of bd)
 *
 * IS I/IS Operation
 * 0  000  No Memory Indirect
 * 0  001  indir prex with null outer
 * 0  010  indir prex with word outer
 * 0  011  indir prex with long outer
 * 0  100  reserved
 * 0  101  indir postx with null outer
 * 0  110  indir postx with word outer
 * 0  111  indir postx with long outer
 * 1  000  no memory indirect
 * 1  001  mem indir with null outer
 * 1  010  mem indir with word outer
 * 1  011  mem indir with long outer
 * 1  100-111  reserved
 */
static inline uint m68ki_get_ea_ix(uint An)
{
	/* An = base register */
	uint extension = m68ki_read_imm_16();
	uint Xn = 0;                        /* Index register */
	uint bd = 0;                        /* Base Displacement */
	uint od = 0;                        /* Outer Displacement */

	if(CPU_TYPE_IS_010_LESS(CPU_TYPE))
	{
		/* Calculate index */
		Xn = REG_DA[extension>>12];     /* Xn */
		if(!BIT_B(extension))           /* W/L */
			Xn = MAKE_INT_16(Xn);

		/* Add base register and displacement and return */
		return An + Xn + MAKE_INT_8(extension);
	}

	/* Brief extension format */
	if(!BIT_8(extension))
	{
		/* Calculate index */
		Xn = REG_DA[extension>>12];     /* Xn */
		if(!BIT_B(extension))           /* W/L */
			Xn = MAKE_INT_16(Xn);
		/* Add scale if proper CPU type */
		if(CPU_TYPE_IS_EC020_PLUS(CPU_TYPE))
			Xn <<= (extension>>9) & 3;  /* SCALE */

		/* Add base register and displacement and return */
		return An + Xn + MAKE_INT_8(extension);
	}

	/* Full extension format */

	USE_CYCLES(m68ki_ea_idx_cycle_table[extension&0x3f]);

	/* Check if base register is present */
	if(BIT_7(extension))                /* BS */
		An = 0;                         /* An */

	/* Check if index is present */
	if(!BIT_6(extension))               /* IS */
	{
		Xn = REG_DA[extension>>12];     /* Xn */
		if(!BIT_B(extension))           /* W/L */
			Xn = MAKE_INT_16(Xn);
		Xn <<= (extension>>9) & 3;      /* SCALE */
	}

	/* Check if base displacement is present */
	if(BIT_5(extension))                /* BD SIZE */
		bd = BIT_4(extension) ? m68ki_read_imm_32() : (uint32)MAKE_INT_16(m68ki_read_imm_16());

	/* If no indirect action, we are done */
	if(!(extension&7))                  /* No Memory Indirect */
		return An + bd + Xn;

	/* Check if outer displacement is present */
	if(BIT_1(extension))                /* I/IS:  od */
		od = BIT_0(extension) ? m68ki_read_imm_32() : (uint32)MAKE_INT_16(m68ki_read_imm_16());

	/* Postindex */
	if(BIT_2(extension))                /* I/IS:  0 = preindex, 1 = postindex */
		return m68ki_read_32(An + bd) + Xn + od;

	/* Preindex */
	return m68ki_read_32(An + bd + Xn) + od;
}


/* Fetch operands */
static inline uint OPER_AY_AI_8(void)  {uint ea = EA_AY_AI_8();  return m68ki_read_8(ea); }
static inline uint OPER_AY_AI_16(void) {uint ea = EA_AY_AI_16(); return m68ki_read_16(ea);}
static inline uint OPER_AY_AI_32(void) {uint ea = EA_AY_AI_32(); return m68ki_read_32(ea);}
static inline uint OPER_AY_PI_8(void)  {uint ea = EA_AY_PI_8();  return m68ki_read_8(ea); }
static inline uint OPER_AY_PI_16(void) {uint ea = EA_AY_PI_16(); return m68ki_read_16(ea);}
static inline uint OPER_AY_PI_32(void) {uint ea = EA_AY_PI_32(); return m68ki_read_32(ea);}
static inline uint OPER_AY_PD_8(void)  {uint ea = EA_AY_PD_8();  return m68ki_read_8(ea); }
static inline uint OPER_AY_PD_16(void) {uint ea = EA_AY_PD_16(); return m68ki_read_16(ea);}
static inline uint OPER_AY_PD_32(void) {uint ea = EA_AY_PD_32(); return m68ki_read_32(ea);}
static inline uint OPER_AY_DI_8(void)  {uint ea = EA_AY_DI_8();  return m68ki_read_8(ea); }
static inline uint OPER_AY_DI_16(void) {uint ea = EA_AY_DI_16(); return m68ki_read_16(ea);}
static inline uint OPER_AY_DI_32(void) {uint ea = EA_AY_DI_32(); return m68ki_read_32(ea);}
static inline uint OPER_AY_IX_8(void)  {uint ea = EA_AY_IX_8();  return m68ki_read_8(ea); }
static inline uint OPER_AY_IX_16(void) {uint ea = EA_AY_IX_16(); return m68ki_read_16(ea);}
static inline uint OPER_AY_IX_32(void) {uint ea = EA_AY_IX_32(); return m68ki_read_32(ea);}

static inline uint OPER_AX_AI_8(void)  {uint ea = EA_AX_AI_8();  return m68ki_read_8(ea); }
static inline uint OPER_AX_AI_16(void) {uint ea = EA_AX_AI_16(); return m68ki_read_16(ea);}
static inline uint OPER_AX_AI_32(void) {uint ea = EA_AX_AI_32(); return m68ki_read_32(ea);}
static inline uint OPER_AX_PI_8(void)  {uint ea = EA_AX_PI_8();  return m68ki_read_8(ea); }
static inline uint OPER_AX_PI_16(void) {uint ea = EA_AX_PI_16(); return m68ki_read_16(ea);}
static inline uint OPER_AX_PI_32(void) {uint ea = EA_AX_PI_32(); return m68ki_read_32(ea);}
static inline uint OPER_AX_PD_8(void)  {uint ea = EA_AX_PD_8();  return m68ki_read_8(ea); }
static inline uint OPER_AX_PD_16(void) {uint ea = EA_AX_PD_16(); return m68ki_read_16(ea);}
static inline uint OPER_AX_PD_32(void) {uint ea = EA_AX_PD_32(); return m68ki_read_32(ea);}
static inline uint OPER_AX_DI_8(void)  {uint ea = EA_AX_DI_8();  return m68ki_read_8(ea); }
static inline uint OPER_AX_DI_16(void) {uint ea = EA_AX_DI_16(); return m68ki_read_16(ea);}
static inline uint OPER_AX_DI_32(void) {uint ea = EA_AX_DI_32(); return m68ki_read_32(ea);}
static inline uint OPER_AX_IX_8(void)  {uint ea = EA_AX_IX_8();  return m68ki_read_8(ea); }
static inline uint OPER_AX_IX_16(void) {uint ea = EA_AX_IX_16(); return m68ki_read_16(ea);}
static inline uint OPER_AX_IX_32(void) {uint ea = EA_AX_IX_32(); return m68ki_read_32(ea);}

static inline uint OPER_A7_PI_8(void)  {uint ea = EA_A7_PI_8();  return m68ki_read_8(ea); }
static inline uint OPER_A7_PD_8(void)  {uint ea = EA_A7_PD_8();  return m68ki_read_8(ea); }

static inline uint OPER_AW_8(void)     {uint ea = EA_AW_8();     return m68ki_read_8(ea); }
static inline uint OPER_AW_16(void)    {uint ea = EA_AW_16();    return m68ki_read_16(ea);}
static inline uint OPER_AW_32(void)    {uint ea = EA_AW_32();    return m68ki_read_32(ea);}
static inline uint OPER_AL_8(void)     {uint ea = EA_AL_8();     return m68ki_read_8(ea); }
static inline uint OPER_AL_16(void)    {uint ea = EA_AL_16();    return m68ki_read_16(ea);}
static inline uint OPER_AL_32(void)    {uint ea = EA_AL_32();    return m68ki_read_32(ea);}
static inline uint OPER_PCDI_8(void)   {uint ea = EA_PCDI_8();   return m68ki_read_pcrel_8(ea); }
static inline uint OPER_PCDI_16(void)  {uint ea = EA_PCDI_16();  return m68ki_read_pcrel_16(ea);}
static inline uint OPER_PCDI_32(void)  {uint ea = EA_PCDI_32();  return m68ki_read_pcrel_32(ea);}
static inline uint OPER_PCIX_8(void)   {uint ea = EA_PCIX_8();   return m68ki_read_pcrel_8(ea); }
static inline uint OPER_PCIX_16(void)  {uint ea = EA_PCIX_16();  return m68ki_read_pcrel_16(ea);}
static inline uint OPER_PCIX_32(void)  {uint ea = EA_PCIX_32();  return m68ki_read_pcrel_32(ea);}



/* ---------------------------- Stack Functions --------------------------- */

/* Push/pull data from the stack */
static inline void m68ki_push_16(uint value)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP - 2);
	m68ki_write_16(REG_SP, value);
}

static inline void m68ki_push_32(uint value)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP - 4);
	m68ki_write_32(REG_SP, value);
}

static inline uint m68ki_pull_16(void)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP + 2);
	return m68ki_read_16(REG_SP-2);
}

static inline uint m68ki_pull_32(void)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP + 4);
	return m68ki_read_32(REG_SP-4);
}


/* Increment/decrement the stack as if doing a push/pull but
 * don't do any memory access.
 */
static inline void m68ki_fake_push_16(void)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP - 2);
}

static inline void m68ki_fake_push_32(void)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP - 4);
}

static inline void m68ki_fake_pull_16(void)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP + 2);
}

static inline void m68ki_fake_pull_32(void)
{
	REG_SP = MASK_OUT_ABOVE_32(REG_SP + 4);
}


/* ----------------------------- Program Flow ----------------------------- */

/* Jump to a new program location or vector.
 * These functions will also call the pc_changed callback if it was enabled
 * in m68kconf.h.
 */
static inline void m68ki_jump(uint new_pc)
{
	REG_PC = new_pc;
	m68ki_pc_changed(REG_PC);
}

static inline void m68ki_jump_vector(uint vector)
{
	uint new_pc;

	REG_PC = (vector<<2) + REG_VBR;
	new_pc = m68ki_read_data_32(REG_PC);
#if defined(PX68K_DUAL_CPU)
	/* X68030 IPL vec3 @ $FF000C; retry when VBR or table read yields low-RAM garbage. */
	if (vector == EXCEPTION_ADDRESS_ERROR &&
	    (CPU_TYPE == CPU_TYPE_030 || CPU_TYPE == CPU_TYPE_EC030) &&
	    new_pc < 0x00fc0000u)
		new_pc = m68ki_read_data_32((vector << 2) + 0x00FF0000u);
#endif
	REG_PC = new_pc;
	m68ki_pc_changed(REG_PC);
}


/* Branch to a new memory location.
 * The 32-bit branch will call pc_changed if it was enabled in m68kconf.h.
 * So far I've found no problems with not calling pc_changed for 8 or 16
 * bit branches.
 */
static inline void m68ki_branch_8(uint offset)
{
	REG_PC += MAKE_INT_8(offset);
}

static inline void m68ki_branch_16(uint offset)
{
	REG_PC += MAKE_INT_16(offset);
}

static inline void m68ki_branch_32(uint offset)
{
	REG_PC += offset;
	m68ki_pc_changed(REG_PC);
}

/* ---------------------------- Status Register --------------------------- */

/* Set the S flag and change the active stack pointer.
 * Note that value MUST be 4 or 0.
 */
static inline void m68ki_set_s_flag(uint value)
{
	if (CPU_TYPE_IS_060(CPU_TYPE)) {
		REG_SP_BASE[FLAG_S] = REG_SP;
		FLAG_S = value;
		REG_SP = REG_SP_BASE[FLAG_S];
		return;
	}
	/* Backup the old stack pointer */
	REG_SP_BASE[FLAG_S | ((FLAG_S>>1) & FLAG_M)] = REG_SP;
	/* Set the S flag */
	FLAG_S = value;
	/* Set the new stack pointer */
	REG_SP = REG_SP_BASE[FLAG_S | ((FLAG_S>>1) & FLAG_M)];
}

/* Set the S and M flags and change the active stack pointer.
 * Note that value MUST be 0, 2, 4, or 6 (bit2 = S, bit1 = M).
 */
static inline void m68ki_set_sm_flag(uint value)
{
	if (CPU_TYPE_IS_060(CPU_TYPE)) {
		REG_SP_BASE[FLAG_S] = REG_SP;
		FLAG_S = value & SFLAG_SET;
		FLAG_M = value & MFLAG_SET;
		REG_SP = REG_SP_BASE[FLAG_S];
		return;
	}
	/* Backup the old stack pointer */
	REG_SP_BASE[FLAG_S | ((FLAG_S>>1) & FLAG_M)] = REG_SP;
	/* Set the S and M flags */
	FLAG_S = value & SFLAG_SET;
	FLAG_M = value & MFLAG_SET;
	/* Set the new stack pointer */
	REG_SP = REG_SP_BASE[FLAG_S | ((FLAG_S>>1) & FLAG_M)];
}

/* Set the S and M flags.  Don't touch the stack pointer. */
static inline void m68ki_set_sm_flag_nosp(uint value)
{
	/* Set the S and M flags */
	FLAG_S = value & SFLAG_SET;
	FLAG_M = value & MFLAG_SET;
}


/* Set the condition code register */
static inline void m68ki_set_ccr(uint value)
{
	FLAG_X = BIT_4(value)  << 4;
	FLAG_N = BIT_3(value)  << 4;
	FLAG_Z = !BIT_2(value);
	FLAG_V = BIT_1(value)  << 6;
	FLAG_C = BIT_0(value)  << 8;
}

/* Set the status register but don't check for interrupts */
static inline void m68ki_set_sr_noint(uint value)
{
	/* Mask out the "unimplemented" bits */
	value &= CPU_SR_MASK;

	/* Now set the status register */
	FLAG_T1 = BIT_F(value);
	FLAG_T0 = BIT_E(value);
	FLAG_INT_MASK = value & 0x0700;
	m68ki_set_ccr(value);
	m68ki_set_sm_flag((value >> 11) & 6);
}

/* Set the status register but don't check for interrupts nor
 * change the stack pointer
 */
static inline void m68ki_set_sr_noint_nosp(uint value)
{
	/* Mask out the "unimplemented" bits */
	value &= CPU_SR_MASK;

	/* Now set the status register */
	FLAG_T1 = BIT_F(value);
	FLAG_T0 = BIT_E(value);
	FLAG_INT_MASK = value & 0x0700;
	m68ki_set_ccr(value);
	m68ki_set_sm_flag_nosp((value >> 11) & 6);
}

/* Set the status register and check for interrupts */
static inline void m68ki_set_sr(uint value)
{
	m68ki_set_sr_noint(value);
    /* 060 evaluates IRQ at the next instruction boundary. Servicing it here
     * would preempt an already pending T1 trace after MOVE-to-SR/STOP/RTE. */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
    if(CPU_TYPE==CPU_TYPE_030 && (m68ki_tracing&0x8000u)) return;
#endif
    if(!CPU_TYPE_IS_060(CPU_TYPE)) m68ki_check_interrupts();
}


/* ------------------------- Exception Processing ------------------------- */

/* Initiate exception processing */
static inline uint m68ki_init_exception(void)
{
	/* Save the old status register */
	uint sr = m68ki_get_sr();
    if(CPU_TYPE_IS_060(CPU_TYPE)) m68ki_cpu.exception_instruction_pending = 1;

	/* Turn off trace flag, clear pending traces */
	FLAG_T1 = FLAG_T0 = 0;
	m68ki_clear_trace();
	/* Enter supervisor mode */
	m68ki_set_s_flag(SFLAG_SET);

	return sr;
}

/* 3 word stack frame (68000 only) */
static inline void m68ki_stack_frame_3word(uint pc, uint sr)
{
	m68ki_push_32(pc);
	m68ki_push_16(sr);
}

/* Format 0 stack frame.
 * This is the standard stack frame for 68010+.
 */
static inline void m68ki_stack_frame_0000(uint pc, uint sr, uint vector)
{
	/* Stack a 3-word frame if we are 68000 */
	if(CPU_TYPE == CPU_TYPE_000)
	{
		m68ki_stack_frame_3word(pc, sr);
		return;
	}
	m68ki_push_16(vector<<2);
	m68ki_push_32(pc);
	m68ki_push_16(sr);
}

/* Format 1 stack frame (68020).
 * For 68020, this is the 4 word throwaway frame.
 */
static inline void m68ki_stack_frame_0001(uint pc, uint sr, uint vector)
{
	m68ki_push_16(0x1000 | (vector<<2));
	m68ki_push_32(pc);
	m68ki_push_16(sr);
}

/* Format 2 stack frame.
 * This is used only by 68020 for trap exceptions.
 */
static inline void m68ki_stack_frame_0010(uint sr, uint vector)
{
	m68ki_push_32(REG_PPC);
	m68ki_push_16(0x2000 | (vector<<2));
	m68ki_push_32(REG_PC);
	m68ki_push_16(sr);
}


/* Bus error stack frame (68000 only).
 */
static inline void m68ki_stack_frame_buserr(uint sr)
{
	m68ki_push_32(REG_PC);
	m68ki_push_16(sr);
	m68ki_push_16(REG_IR);
	m68ki_push_32(m68ki_aerr_address);	/* access address */
	/* 0 0 0 0 0 0 0 0 0 0 0 R/W I/N FC
	 * R/W  0 = write, 1 = read
	 * I/N  0 = instruction, 1 = not
	 * FC   3-bit function code
	 */
	m68ki_push_16(m68ki_aerr_write_mode | CPU_INSTR_MODE | m68ki_aerr_fc);
}

/* Format 8 stack frame (68010).
 * 68010 only.  This is the 29 word bus/address error frame.
 */
static inline void m68ki_stack_frame_1000(uint pc, uint sr, uint vector)
{
	/* VERSION
	 * NUMBER
	 * INTERNAL INFORMATION, 16 WORDS
	 */
	m68ki_fake_push_32();
	m68ki_fake_push_32();
	m68ki_fake_push_32();
	m68ki_fake_push_32();
	m68ki_fake_push_32();
	m68ki_fake_push_32();
	m68ki_fake_push_32();
	m68ki_fake_push_32();

	/* INSTRUCTION INPUT BUFFER */
	m68ki_push_16(0);

	/* UNUSED, RESERVED (not written) */
	m68ki_fake_push_16();

	/* DATA INPUT BUFFER */
	m68ki_push_16(0);

	/* UNUSED, RESERVED (not written) */
	m68ki_fake_push_16();

	/* DATA OUTPUT BUFFER */
	m68ki_push_16(0);

	/* UNUSED, RESERVED (not written) */
	m68ki_fake_push_16();

	/* FAULT ADDRESS */
	m68ki_push_32(0);

	/* SPECIAL STATUS WORD */
	m68ki_push_16(0);

	/* 1000, VECTOR OFFSET */
	m68ki_push_16(0x8000 | (vector<<2));

	/* PROGRAM COUNTER */
	m68ki_push_32(pc);

	/* STATUS REGISTER */
	m68ki_push_16(sr);
}

static inline uint m68ki_aerr_special_status(void)
{
	unsigned rw = (m68ki_aerr_write_mode == MODE_READ) ? 1u : 0u;
	unsigned sz = 2u; /* longword operand default (MOVE.L (An)+ etc.) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if (CPU_TYPE == CPU_TYPE_030 && m68ki_cpu.mmu030_fault_frame)
	{
		if(m68ki_cpu.mmu030_fault_fetch) return 0x5060u | (m68ki_aerr_fc & 7u);
		sz = m68ki_cpu.mmu030_fault_size == 1 ? 1u : m68ki_cpu.mmu030_fault_size == 2 ? 2u : m68ki_cpu.mmu030_fault_size == 3 ? 3u : 0u;
	}
#endif
	return 0x0100u | (m68ki_aerr_fc & 7u) | (rw << 6) | (sz << 4)
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		| ((CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_fault_lrmw) ? 0x0080u : 0u)
#endif
		;
}

/* Format A stack frame (short bus fault).
 * This is used only by 68020 for bus fault and address error
 * if the error happens at an instruction boundary.
 * PC stacked is address of next instruction.
 */
static inline void m68ki_stack_frame_1010(uint sr, uint vector, uint pc)
{
	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* DATA OUTPUT BUFFER (2 words) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	m68ki_push_32(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_fault_frame && !m68ki_cpu.mmu030_fault_fetch && m68ki_aerr_write_mode==MODE_WRITE ? m68ki_cpu.mmu030_fault_write_value : 0);
#else
	m68ki_push_32(0);
#endif

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* DATA CYCLE FAULT ADDRESS (2 words) */
	m68ki_push_32(m68ki_aerr_address);

	/* INSTRUCTION PIPE STAGE B */
	m68ki_push_16(0);

	/* INSTRUCTION PIPE STAGE C */
	m68ki_push_16(0);

	/* SPECIAL STATUS REGISTER */
	m68ki_push_16(m68ki_aerr_special_status());

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* 1010, VECTOR OFFSET */
	m68ki_push_16(0xa000 | (vector<<2));

	/* PROGRAM COUNTER */
	m68ki_push_32(pc);

	/* STATUS REGISTER */
	m68ki_push_16(sr);
}

/* Format B stack frame (long bus fault).
 * This is used only by 68020 for bus fault and address error
 * if the error happens during instruction execution.
 * PC stacked is address of instruction in progress.
 */
static inline void m68ki_stack_frame_1011(uint sr, uint vector, uint pc)
{

	/* INTERNAL REGISTERS (18 words) */
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);
	m68ki_push_32(0);

	/* VERSION# (4 bits), INTERNAL INFORMATION */
	m68ki_push_16(0);

	/* INTERNAL REGISTERS (3 words) */
	m68ki_push_32(0);
	m68ki_push_16(0);

	/* DATA INTPUT BUFFER (2 words) */
	m68ki_push_32(0);

	/* INTERNAL REGISTERS (2 words) */
	m68ki_push_32(0);

	/* STAGE B ADDRESS (2 words) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	m68ki_push_32(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_fault_fetch ? m68ki_aerr_address :
	              CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_fault_lrmw ? REG_PC : 0);
#else
	m68ki_push_32(0);
#endif

	/* INTERNAL REGISTER (4 words) */
	m68ki_push_32(0);
	m68ki_push_32(0);

	/* DATA OUTPUT BUFFER (2 words) */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	m68ki_push_32(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_fault_frame && !m68ki_cpu.mmu030_fault_fetch && m68ki_aerr_write_mode==MODE_WRITE ? m68ki_cpu.mmu030_fault_write_value : 0);
#else
	m68ki_push_32(0);
#endif

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* DATA CYCLE FAULT ADDRESS (2 words) */
	m68ki_push_32(m68ki_aerr_address);

	/* INSTRUCTION PIPE STAGE B */
	m68ki_push_16(0);

	/* INSTRUCTION PIPE STAGE C */
	m68ki_push_16(0);

	/* SPECIAL STATUS REGISTER */
	m68ki_push_16(m68ki_aerr_special_status());

	/* INTERNAL REGISTER */
	m68ki_push_16(0);

	/* 1011, VECTOR OFFSET */
	m68ki_push_16(0xb000 | (vector<<2));

	/* PROGRAM COUNTER */
	m68ki_push_32(pc);

	/* STATUS REGISTER */
	m68ki_push_16(sr);
}


#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
static inline int m68ki_030_defer_trace(uint32 frame_sp,uint32 instruction_pc)
{
	unsigned i;
	for(i=0;i<64 && m68ki_cpu.mmu030_deferred_trace[i][0];i++) {}
	if(i==64) { CPU_STOPPED=STOP_LEVEL_HALT; SET_CYCLES(0); return 0; }
	m68ki_cpu.mmu030_deferred_trace[i][0]=1;
	m68ki_cpu.mmu030_deferred_trace[i][1]=frame_sp;
	m68ki_cpu.mmu030_deferred_trace[i][2]=instruction_pc;
	return 1;
}
static inline void m68ki_030_resume_trace(uint32 frame_sp)
{
	unsigned i;
	if(CPU_TYPE!=CPU_TYPE_030) return;
	for(i=0;i<64;i++) if(m68ki_cpu.mmu030_deferred_trace[i][0] &&
	                         m68ki_cpu.mmu030_deferred_trace[i][1]==frame_sp) {
		REG_PPC=m68ki_cpu.mmu030_deferred_trace[i][2];
		m68ki_tracing|=0x8000u;
		m68ki_cpu.mmu030_deferred_trace[i][0]=0;
		return;
	}
}
#endif

/* Used for Group 2 exceptions.
 * These stack a type 2 frame on the 020.
 */
static inline void m68ki_exception_trap(uint vector)
{
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	unsigned deferred=CPU_TYPE==CPU_TYPE_030 && (m68ki_tracing&0xc000u);
#endif
	uint sr = m68ki_init_exception();

	if(CPU_TYPE_IS_010_LESS(CPU_TYPE))
		m68ki_stack_frame_0000(REG_PC, sr, vector);
	else
		m68ki_stack_frame_0010(sr, vector);

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if(deferred && !m68ki_030_defer_trace(REG_A[7],REG_PPC)) return;
#endif
	m68ki_jump_vector(vector);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[vector] - CYC_INSTRUCTION[REG_IR]);
}

/* Trap#n stacks a 0 frame but behaves like group2 otherwise */
static inline void m68ki_exception_trapN(uint vector)
{
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	unsigned deferred=CPU_TYPE==CPU_TYPE_030 && (m68ki_tracing&0xc000u);
#endif
	uint sr = m68ki_init_exception();
	m68ki_stack_frame_0000(REG_PC, sr, vector);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	if(deferred && !m68ki_030_defer_trace(REG_A[7],REG_PPC)) return;
#endif
	m68ki_jump_vector(vector);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[vector] - CYC_INSTRUCTION[REG_IR]);
}

/* Exception for trace mode */
static inline void m68ki_exception_trace(void)
{
	uint sr = m68ki_init_exception();
#if M68K_EMULATE_060
    uint target=0;
    if(CPU_TYPE_IS_060(CPU_TYPE))
        target=m68ki_read_data_32(REG_VBR+(EXCEPTION_TRACE<<2));
#endif

	if(CPU_TYPE_IS_010_LESS(CPU_TYPE))
	{
		#if M68K_EMULATE_ADDRESS_ERROR == OPT_ON
		if(CPU_TYPE_IS_000(CPU_TYPE))
		{
			CPU_INSTR_MODE = INSTRUCTION_NO;
		}
		#endif /* M68K_EMULATE_ADDRESS_ERROR */
		m68ki_stack_frame_0000(REG_PC, sr, EXCEPTION_TRACE);
	}
	else
		m68ki_stack_frame_0010(sr, EXCEPTION_TRACE);

#if M68K_EMULATE_060
    if(CPU_TYPE_IS_060(CPU_TYPE)) m68ki_jump(target);
    else
#endif
        m68ki_jump_vector(EXCEPTION_TRACE);

	/* Trace nullifies a STOP instruction */
	CPU_STOPPED &= ~STOP_LEVEL_STOP;

	/* Use up some clock cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_TRACE]);
}

/* Exception for privilege violation */
static inline void m68ki_exception_privilege_violation(void)
{
	uint sr = m68ki_init_exception();
#if M68K_EMULATE_060
    uint target=0;
    /* Hatari's 060 exception entry reads the vector before stacking. This is
     * observable with MMIO/faults and must not be deferred to jump_vector. */
    if(CPU_TYPE_IS_060(CPU_TYPE))
        target=m68ki_read_data_32(REG_VBR+(EXCEPTION_PRIVILEGE_VIOLATION<<2));
#endif

	#if M68K_EMULATE_ADDRESS_ERROR == OPT_ON
	if(CPU_TYPE_IS_000(CPU_TYPE))
	{
		CPU_INSTR_MODE = INSTRUCTION_NO;
	}
	#endif /* M68K_EMULATE_ADDRESS_ERROR */

	m68ki_stack_frame_0000(REG_PPC, sr, EXCEPTION_PRIVILEGE_VIOLATION);
#if M68K_EMULATE_060
    if(CPU_TYPE_IS_060(CPU_TYPE)) m68ki_jump(target);
    else
#endif
	m68ki_jump_vector(EXCEPTION_PRIVILEGE_VIOLATION);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_PRIVILEGE_VIOLATION] - CYC_INSTRUCTION[REG_IR]);
}

extern jmp_buf m68ki_bus_error_jmp_buf;

#define m68ki_check_bus_error_trap() setjmp(m68ki_bus_error_jmp_buf)

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
static inline uint32 m68ki_030_restart_allocate(void)
{
	unsigned slot;
	for(slot=0;slot<64 && m68ki_cpu.mmu030_restart_pool[slot][0];slot++) {}
	if(slot==64) { CPU_STOPPED=STOP_LEVEL_HALT; SET_CYCLES(0); longjmp(m68ki_bus_error_jmp_buf,1); }
	m68ki_cpu.mmu030_restart_generation=(m68ki_cpu.mmu030_restart_generation+1)&0x03ffffffu;
	if(!m68ki_cpu.mmu030_restart_generation) m68ki_cpu.mmu030_restart_generation=1;
	m68ki_cpu.mmu030_restart_pool[slot][0]=(m68ki_cpu.mmu030_restart_generation<<6)|slot;
	return m68ki_cpu.mmu030_restart_pool[slot][0];
}
static inline uint32 m68ki_030_suspend_pending(void)
{
	uint32 token,*p; unsigned i;
	if(CPU_TYPE!=CPU_TYPE_030 || !(m68ki_cpu.mmu030_resume_meta || m68ki_cpu.mmu030_replay_meta ||
	   m68ki_cpu.mmu030_replay_run_count || m68ki_cpu.mmu030_replay_journal_count || m68ki_cpu.mmu030_manual_meta || m68ki_cpu.mmu030_manual_fetch_valid)) return 0;
	for(i=0;i<64 && m68ki_cpu.mmu030_restart_pool[i][0];i++) {}
	if(i==64) { CPU_STOPPED=STOP_LEVEL_HALT; SET_CYCLES(0); return 0; }
	token=m68ki_030_restart_allocate(); p=m68ki_cpu.mmu030_restart_pool[token&63];
	p[1]=m68ki_cpu.mmu030_resume_pc; p[2]=m68ki_cpu.mmu030_resume_address;
	p[3]=m68ki_cpu.mmu030_resume_value; p[4]=m68ki_cpu.mmu030_resume_meta;
	p[5]=m68ki_cpu.mmu030_replay_address; p[6]=m68ki_cpu.mmu030_replay_value; p[7]=m68ki_cpu.mmu030_replay_meta;
	p[8]=m68ki_cpu.mmu030_replay2_address; p[9]=m68ki_cpu.mmu030_replay2_value; p[10]=m68ki_cpu.mmu030_replay2_meta;
	p[11]=m68ki_cpu.mmu030_replay_run_base; p[12]=m68ki_cpu.mmu030_replay_run_meta;
	p[13]=m68ki_cpu.mmu030_replay_run_count; p[14]=m68ki_cpu.mmu030_replay_run_index;
	for(i=0;i<16;i++) p[15+i]=m68ki_cpu.mmu030_replay_run_values[i];
	p[31]=m68ki_cpu.mmu030_replay_journal_count; p[32]=m68ki_cpu.mmu030_replay_journal_index;
	for(i=0;i<96;i++) p[33+i]=((uint32*)m68ki_cpu.mmu030_replay_journal)[i];
	p[130]=m68ki_cpu.mmu030_manual_pc; p[131]=m68ki_cpu.mmu030_manual_address;
	p[132]=m68ki_cpu.mmu030_manual_value; p[133]=m68ki_cpu.mmu030_manual_meta;
	p[134]=m68ki_cpu.mmu030_manual_fetch_pc; p[135]=m68ki_cpu.mmu030_manual_fetch_address;
	p[136]=m68ki_cpu.mmu030_manual_fetch_value; p[137]=m68ki_cpu.mmu030_manual_fetch_valid;
	m68ki_cpu.mmu030_resume_meta=m68ki_cpu.mmu030_replay_meta=m68ki_cpu.mmu030_replay2_meta=0;
	m68ki_cpu.mmu030_replay_run_count=m68ki_cpu.mmu030_replay_journal_count=0;
	m68ki_cpu.mmu030_manual_meta=0;
	m68ki_cpu.mmu030_manual_fetch_valid=0;
	return token;
}
static inline void m68ki_030_bind_interrupt(uint32 token,uint32 frame_sp)
{
	if(token) {
		m68ki_cpu.mmu030_restart_pool[token&63][129]=frame_sp;
		m68ki_cpu.mmu030_suspended[token&63]=token;
	}
}
static inline void m68ki_030_restore_interrupt(uint32 frame_sp,uint32 pc)
{
	unsigned slot,i; uint32 token,*p;
	if(CPU_TYPE!=CPU_TYPE_030) return;
	for(slot=0;slot<64;slot++) {
		token=m68ki_cpu.mmu030_suspended[slot]; p=m68ki_cpu.mmu030_restart_pool[slot];
		if(!token || p[0]!=token || p[129]!=frame_sp) continue;
		if(p[1]==pc) {
			m68ki_cpu.mmu030_resume_pc=p[1]; m68ki_cpu.mmu030_resume_address=p[2];
			m68ki_cpu.mmu030_resume_value=p[3]; m68ki_cpu.mmu030_resume_meta=p[4];
			m68ki_cpu.mmu030_replay_address=p[5]; m68ki_cpu.mmu030_replay_value=p[6]; m68ki_cpu.mmu030_replay_meta=p[7];
			m68ki_cpu.mmu030_replay2_address=p[8]; m68ki_cpu.mmu030_replay2_value=p[9]; m68ki_cpu.mmu030_replay2_meta=p[10];
			m68ki_cpu.mmu030_replay_run_base=p[11]; m68ki_cpu.mmu030_replay_run_meta=p[12];
			m68ki_cpu.mmu030_replay_run_count=p[13]; m68ki_cpu.mmu030_replay_run_index=p[14];
			for(i=0;i<16;i++) m68ki_cpu.mmu030_replay_run_values[i]=p[15+i];
			m68ki_cpu.mmu030_replay_journal_count=p[31]; m68ki_cpu.mmu030_replay_journal_index=p[32];
			for(i=0;i<96;i++) ((uint32*)m68ki_cpu.mmu030_replay_journal)[i]=p[33+i];
			m68ki_cpu.mmu030_manual_pc=p[130]; m68ki_cpu.mmu030_manual_address=p[131];
			m68ki_cpu.mmu030_manual_value=p[132]; m68ki_cpu.mmu030_manual_meta=p[133];
			m68ki_cpu.mmu030_manual_fetch_pc=p[134]; m68ki_cpu.mmu030_manual_fetch_address=p[135];
			m68ki_cpu.mmu030_manual_fetch_value=p[136]; m68ki_cpu.mmu030_manual_fetch_valid=p[137];
		}
		m68ki_cpu.mmu030_suspended[slot]=0; p[0]=0; return;
	}
}
#endif

/* Exception for bus error */
static inline void m68ki_exception_bus_error_ex(int from_mem_callback)
{
	int i;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	uint32 split_meta=0, split_address=0, split_value=0, split_pc=0;
	uint32 read_address=0, read_value=0, read_meta=0;
	uint32 read2_address=0, read2_value=0, read2_meta=0;
	uint32 run_count=0, run_base=0, run_meta=0, run_values[16], pool_token=0;
	uint32 journal_count=0;
	static const unsigned run_offsets[8]={28,32,40,48,76,80,84,88};
	static const unsigned journal_offsets[9]={20,28,32,40,48,76,80,84,88};
#endif
#if M68K_EMULATE_060
    if(CPU_TYPE_IS_060(CPU_TYPE) && m68ki_cpu.mmu060_frame_active) {
        /* A vector/stack bus fault during the 060 format-4 entry cannot be
         * restarted by building another frame. Abort to the core's trap. */
        m68ki_cpu.mmu060_frame_active=0;
        CPU_STOPPED=STOP_LEVEL_HALT;
        SET_CYCLES(0);
        longjmp(m68ki_bus_error_jmp_buf,1);
    }
#endif

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	/* A bus error fetching the first opcode of a bus-error handler (or
	 * following reset) is also a double bus fault. */
	if(CPU_TYPE==CPU_TYPE_030 && CPU_RUN_MODE==RUN_MODE_BERR_AERR_RESET &&
	   m68ki_cpu.mmu030_fault_fetch) {
		CPU_STOPPED=STOP_LEVEL_HALT; SET_CYCLES(0); longjmp(m68ki_bus_error_jmp_buf,1);
	}
#endif
	if(CPU_RUN_MODE == RUN_MODE_BERR_AERR_RESET_WSF)
	{
		m68k_read_memory_8(0x00ffff01);
		CPU_STOPPED = STOP_LEVEL_HALT;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
		if(CPU_TYPE==CPU_TYPE_030) { SET_CYCLES(0); longjmp(m68ki_bus_error_jmp_buf,1); }
#endif
		return;
	}
	CPU_RUN_MODE = RUN_MODE_BERR_AERR_RESET_WSF;

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	/* Never silently repeat unrecorded I/O if an unusually complex faulting
	 * instruction exceeds the experimental journal's capacity. */
	if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_read_count>2 &&
	   !m68ki_cpu.mmu030_read_run_count && m68ki_cpu.mmu030_journal_count>32) {
		CPU_STOPPED=STOP_LEVEL_HALT; SET_CYCLES(0); longjmp(m68ki_bus_error_jmp_buf,1);
	}
	if(CPU_TYPE==CPU_TYPE_030 && ((m68ki_cpu.mmu030_fault_frame && !m68ki_cpu.mmu030_fault_fetch) || m68ki_cpu.mmu030_split_meta || (m68ki_cpu.mmu030_read_count && m68ki_cpu.mmu030_read_count<=2) || m68ki_cpu.mmu030_read_run_count>=3 || (m68ki_cpu.mmu030_journal_count>=3 && m68ki_cpu.mmu030_journal_count<=32))) {
		split_meta=m68ki_cpu.mmu030_split_meta;
		if(!split_meta) split_meta=0x02000000u; /* one prior access; no split in progress */
		split_address=m68ki_cpu.mmu030_split_address;
		split_value=m68ki_cpu.mmu030_split_value;
		split_pc=REG_PPC;
		if(m68ki_cpu.mmu030_read_run_count>=3 && m68ki_cpu.mmu030_read_run_count<=16) {
			run_count=m68ki_cpu.mmu030_read_run_count;
			run_base=m68ki_cpu.mmu030_read_run_base;
			run_meta=m68ki_cpu.mmu030_read_run_meta;
			for(i=0;i<(int)run_count;i++) run_values[i]=m68ki_cpu.mmu030_read_run_values[i];
			if(run_count>9) {
				pool_token=m68ki_030_restart_allocate();
				for(i=8;i<(int)run_count;i++) m68ki_cpu.mmu030_restart_pool[pool_token&63][i-7]=run_values[i];
			}
		}
		if(!run_count && m68ki_cpu.mmu030_read_count>2 &&
		   m68ki_cpu.mmu030_journal_count>=3 && m68ki_cpu.mmu030_journal_count<=32) {
			journal_count=m68ki_cpu.mmu030_journal_count;
			if(journal_count>3) {
				pool_token=m68ki_030_restart_allocate();
				for(i=0;i<(int)journal_count*3;i++)
					m68ki_cpu.mmu030_restart_pool[pool_token&63][i+1]=((uint32*)m68ki_cpu.mmu030_journal)[i];
			}
		}
		if(m68ki_cpu.mmu030_read_count && m68ki_cpu.mmu030_read_count<=2) {
			read_address=m68ki_cpu.mmu030_read_address;
			read_value=m68ki_cpu.mmu030_read_value;
			read_meta=m68ki_cpu.mmu030_read_meta;
			if(m68ki_cpu.mmu030_read_count==2) {
				read2_address=m68ki_cpu.mmu030_read2_address;
				read2_value=m68ki_cpu.mmu030_read2_value;
				read2_meta=m68ki_cpu.mmu030_read2_meta;
			}
		}
	}
	m68ki_cpu.mmu030_split_meta=0;
	m68ki_cpu.mmu030_fetch_active=0;
	m68ki_cpu.mmu030_lrmw_active=0;
#endif

	if(!from_mem_callback)
		USE_CYCLES(CYC_EXCEPTION[EXCEPTION_BUS_ERROR] - CYC_INSTRUCTION[REG_IR]);

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	/* Restore the pre-fault stack bank before restoring its saved A7. An
	 * interrupt-vector fault can occur after exception entry switched S. */
	if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_fault_frame)
		m68ki_set_sr_noint(m68ki_cpu.mmu030_sr_save);
#endif
	for (i = 15; i >= 0; i--){
		REG_DA[i] = REG_DA_SAVE[i];
	}

	uint sr = m68ki_init_exception();

	if(CPU_TYPE == CPU_TYPE_030 || CPU_TYPE == CPU_TYPE_EC030)
	{
		if(CPU_INSTR_MODE == INSTRUCTION_YES)
		{
			m68ki_stack_frame_1011(sr, EXCEPTION_BUS_ERROR, REG_PPC);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
			if(split_meta) {
				/* Private restart data occupies otherwise unused internal words.
				 * It travels with the frame, including through nested handlers. */
				m68ki_write_32(REG_A[7]+56,journal_count ? (pool_token ? 0x6e000000u : 0x6f000000u)|(journal_count<<16) : run_count ? (run_count==9 ? 0x70000000u : 0x6d000000u)|(run_count<<16)|run_meta : 0x50303352u);
				m68ki_write_32(REG_A[7]+60,split_address);
				m68ki_write_32(REG_A[7]+64,split_value);
				m68ki_write_32(REG_A[7]+68,split_pc);
				m68ki_write_32(REG_A[7]+72,split_meta);
				if(journal_count) {
					if(pool_token) {
						m68ki_write_16(REG_A[7]+8,pool_token>>16);
						m68ki_write_16(REG_A[7]+52,pool_token);
					} else for(i=0;i<9;i++) m68ki_write_32(REG_A[7]+journal_offsets[i],((uint32*)m68ki_cpu.mmu030_journal)[i]);
				} else if(run_count) {
					m68ki_write_32(REG_A[7]+20,run_base);
					for(i=0;i<(int)run_count && i<8;i++) m68ki_write_32(REG_A[7]+run_offsets[i],run_values[i]);
					if(pool_token) {
						m68ki_write_16(REG_A[7]+8,pool_token>>16);
						m68ki_write_16(REG_A[7]+52,pool_token);
					} else if(run_count==9) {
						m68ki_write_16(REG_A[7]+8,run_values[8]>>16);
						m68ki_write_16(REG_A[7]+52,run_values[8]);
					}
				} else {
					m68ki_write_32(REG_A[7]+76,read_address);
					m68ki_write_32(REG_A[7]+80,read_value);
					m68ki_write_32(REG_A[7]+84,read_meta);
					m68ki_write_32(REG_A[7]+28,read2_address);
					m68ki_write_32(REG_A[7]+32,read2_value);
					m68ki_write_32(REG_A[7]+88,read2_meta);
				}
			}
#endif
		}
		else
			m68ki_stack_frame_1010(sr, EXCEPTION_BUS_ERROR, REG_PC);
	}
	else if(CPU_TYPE_IS_010(CPU_TYPE))
		m68ki_stack_frame_1000(REG_PPC, sr, EXCEPTION_BUS_ERROR);
	else
		m68ki_stack_frame_buserr(sr);

#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	/* A vector fetch can fault after pending replay was suspended, but before
	 * the interrupt frame was built. Attach it to the bus-error frame. */
	if(CPU_TYPE==CPU_TYPE_030 && m68ki_cpu.mmu030_interrupt_token) {
		m68ki_030_bind_interrupt(m68ki_cpu.mmu030_interrupt_token,REG_A[7]);
		m68ki_cpu.mmu030_interrupt_token=0;
	}
#endif
	m68ki_jump_vector(EXCEPTION_BUS_ERROR);

	CPU_RUN_MODE = RUN_MODE_BERR_AERR_RESET;

	if(from_mem_callback)
		USE_CYCLES(CYC_EXCEPTION[EXCEPTION_BUS_ERROR]);
	else
		longjmp(m68ki_bus_error_jmp_buf, 1);
}

static inline void m68ki_exception_bus_error(void)
{
	m68ki_exception_bus_error_ex(0);
}

extern int cpu_log_enabled;

/* Exception for A-Line instructions */
static inline void m68ki_exception_1010(void)
{
	uint sr = m68ki_init_exception();
	m68ki_stack_frame_0000(REG_PPC, sr, EXCEPTION_1010);
	m68ki_jump_vector(EXCEPTION_1010);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_1010] - CYC_INSTRUCTION[REG_IR]);
}

/* Exception for F-Line instructions */
static inline void m68ki_exception_1111(void)
{
	uint sr = m68ki_init_exception();
	m68ki_stack_frame_0000(REG_PPC, sr, EXCEPTION_1111);
	m68ki_jump_vector(EXCEPTION_1111);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_1111] - CYC_INSTRUCTION[REG_IR]);
}

#if M68K_ILLG_HAS_CALLBACK == OPT_SPECIFY_HANDLER
extern int m68ki_illg_callback(int);
#endif

/* Exception for illegal instructions */
static inline void m68ki_exception_illegal(void)
{
	uint sr;
	if (m68ki_illg_callback(REG_IR))
	    return;

	sr = m68ki_init_exception();

	#if M68K_EMULATE_ADDRESS_ERROR == OPT_ON
	if(CPU_TYPE_IS_000(CPU_TYPE))
	{
		CPU_INSTR_MODE = INSTRUCTION_NO;
	}
	#endif /* M68K_EMULATE_ADDRESS_ERROR */

	m68ki_stack_frame_0000(REG_PPC, sr, EXCEPTION_ILLEGAL_INSTRUCTION);
	m68ki_jump_vector(EXCEPTION_ILLEGAL_INSTRUCTION);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_ILLEGAL_INSTRUCTION] - CYC_INSTRUCTION[REG_IR]);
}

/* Exception for format errror in RTE */
static inline void m68ki_exception_format_error(void)
{
	uint sr = m68ki_init_exception();
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	m68ki_stack_frame_0000(CPU_TYPE==CPU_TYPE_030 ? REG_PPC : REG_PC, sr, EXCEPTION_FORMAT_ERROR);
#else
	m68ki_stack_frame_0000(REG_PC, sr, EXCEPTION_FORMAT_ERROR);
#endif
	m68ki_jump_vector(EXCEPTION_FORMAT_ERROR);

	/* Use up some clock cycles and undo the instruction's cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_FORMAT_ERROR] - CYC_INSTRUCTION[REG_IR]);
}

/* Exception for address error */
static inline void m68ki_exception_address_error(void)
{
	uint sr = m68ki_init_exception();

	/* If we were processing a bus error, address error, or reset,
	 * while writing the stack frame, this is a catastrophic failure.
	 * Halt the CPU
	 */
	if(CPU_RUN_MODE == RUN_MODE_BERR_AERR_RESET_WSF)
	{
		m68k_read_memory_8(0x00ffff01);
		CPU_STOPPED = STOP_LEVEL_HALT;
		return;
	}
	CPU_RUN_MODE = RUN_MODE_BERR_AERR_RESET_WSF;

	/* 68030: MAME Musashi と同様 1010/1011。scsiin 本体（PPC@$FC02xx）再突入のみ 0010。 */
	if(CPU_TYPE == CPU_TYPE_030 || CPU_TYPE == CPU_TYPE_EC030)
	{
		if(REG_PPC >= 0x00fc0200u && REG_PPC <= 0x00fc02ffu)
			m68ki_stack_frame_0010(sr, EXCEPTION_ADDRESS_ERROR);
		else if(m68ki_aerr_address == REG_PPC)
			m68ki_stack_frame_1010(sr, EXCEPTION_ADDRESS_ERROR, REG_PPC);
		else
			m68ki_stack_frame_1011(sr, EXCEPTION_ADDRESS_ERROR, REG_PPC);
	}
	else if(CPU_TYPE_IS_020_PLUS(CPU_TYPE))
		m68ki_stack_frame_1010(sr, EXCEPTION_ADDRESS_ERROR, REG_PC);
	else if(CPU_TYPE_IS_010(CPU_TYPE))
		m68ki_stack_frame_1000(REG_PPC, sr, EXCEPTION_ADDRESS_ERROR);
	else
		m68ki_stack_frame_buserr(sr);

	m68ki_jump_vector(EXCEPTION_ADDRESS_ERROR);

	CPU_RUN_MODE = RUN_MODE_BERR_AERR_RESET;

	/* Use up some clock cycles. Note that we don't need to undo the
	instruction's cycles here as we've longjmp:ed directly from the
	instruction handler without passing the part of the excecute loop
	that deducts instruction cycles */
	USE_CYCLES(CYC_EXCEPTION[EXCEPTION_ADDRESS_ERROR]);
}


/* Service an interrupt request and start exception processing */
static inline void m68ki_exception_interrupt(uint int_level)
{
	uint vector;
	uint sr;
	uint new_pc;
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	uint32 suspended_token;
#endif

	#if M68K_EMULATE_ADDRESS_ERROR == OPT_ON
	if(CPU_TYPE_IS_000(CPU_TYPE))
	{
		CPU_INSTR_MODE = INSTRUCTION_NO;
	}
	#endif /* M68K_EMULATE_ADDRESS_ERROR */

	/* Turn off the stopped state */
	CPU_STOPPED &= ~STOP_LEVEL_STOP;

	/* If we are halted, don't do anything */
	if(CPU_STOPPED)
		return;

	/* Acknowledge the interrupt */
	vector = m68ki_int_ack(int_level);

	/* Get the interrupt vector */
	if(vector == M68K_INT_ACK_AUTOVECTOR)
		/* Use the autovectors.  This is the most commonly used implementation */
		vector = EXCEPTION_INTERRUPT_AUTOVECTOR+int_level;
	else if(vector == M68K_INT_ACK_SPURIOUS)
		/* Called if no devices respond to the interrupt acknowledge */
		vector = EXCEPTION_SPURIOUS_INTERRUPT;
	else if(vector > 255)
		return;

	/* Start exception processing */
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	suspended_token=m68ki_030_suspend_pending();
	if(CPU_STOPPED) return;
	m68ki_cpu.mmu030_interrupt_token=suspended_token;
#endif
	sr = m68ki_init_exception();

	/* Set the interrupt mask to the level of the one being serviced */
	FLAG_INT_MASK = int_level<<8;

	/* Get the new PC */
	new_pc = m68ki_read_data_32((vector<<2) + REG_VBR);

#if defined(PX68K_DUAL_CPU)
	/* X68k drivers may store handler+1 in the vector table (MIDDRV). */
	if(new_pc & 1u)
		new_pc &= ~1u;
#endif

	/* If vector is uninitialized, call the uninitialized interrupt vector */
	if(new_pc == 0 && !CPU_TYPE_IS_060(CPU_TYPE))
		new_pc = m68ki_read_data_32((EXCEPTION_UNINITIALIZED_INTERRUPT<<2) + REG_VBR);

	/* Generate a stack frame */
	m68ki_stack_frame_0000(REG_PC, sr, vector);
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
	m68ki_030_bind_interrupt(suspended_token,REG_A[7]);
	m68ki_cpu.mmu030_interrupt_token=0;
#endif
	if(CPU_TYPE_IS_060(CPU_TYPE))
        FLAG_M = 0; /* Single supervisor stack; stacked SR retains the old M. */
	else if(FLAG_M && CPU_TYPE_IS_EC020_PLUS(CPU_TYPE))
	{
		/* Create throwaway frame */
		m68ki_set_sm_flag(FLAG_S);	/* clear M */
		sr |= 0x2000; /* Same as SR in master stack frame except S is forced high */
		m68ki_stack_frame_0001(REG_PC, sr, vector);
	}

	m68ki_jump(new_pc);

	/* Defer cycle counting until later */
	USE_CYCLES(CYC_EXCEPTION[vector]);

#if !M68K_EMULATE_INT_ACK
	/* Automatically clear IRQ if we are not using an acknowledge scheme */
	CPU_INT_LEVEL = 0;
#endif /* M68K_EMULATE_INT_ACK */
}


/* ASG: Check for interrupts */
static inline void m68ki_check_interrupts(void)
{
#if M68K_EMULATE_060_FPU
    if(m68ki_cpu.fpu060_bus_diagnostic.reason) return;
#endif
    /* MC68060UM 11.1.2: execute one handler instruction before any IRQ. */
    if(CPU_TYPE_IS_060(CPU_TYPE) && m68ki_cpu.exception_instruction_pending) return;
	if(m68ki_cpu.nmi_pending)
	{
		m68ki_cpu.nmi_pending = 0;
		m68ki_exception_interrupt(7);
	}
	else if(CPU_INT_LEVEL > FLAG_INT_MASK)
		m68ki_exception_interrupt(CPU_INT_LEVEL>>8);
}



/* ======================================================================== */
/* ============================== END OF FILE ============================= */
/* ======================================================================== */

#ifdef __cplusplus
}
#endif

#endif /* M68KCPU__HEADER */
