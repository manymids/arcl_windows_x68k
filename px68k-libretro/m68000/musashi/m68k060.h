/* Experimental normal-68060 control-register overlay.
 * Behavior cross-checked against the vendored GPL Hatari newcpu_common.c
 * (Bernd Schmidt/Toni Wilen and contributors); preserve upstream notices.
 * This overlay is distributed under the repository's GPL-2.0-or-later terms.
 * Experimental translation requires an attached bus and, for CPU fetch/data,
 * an explicit access flag. Product profiles leave these unset.
 */
#if M68K_EMULATE_060
#include "m68k060_fpu.h"
/* MC68060UM 8.4: validate before changing the context; only SR/PC/format
 * participate in restart. The extra address/FSLW words are discarded. */
static void m68ki_060_rte(void)
{
    uint format, sr, pc, size;
    if(!FLAG_S) { m68ki_exception_privilege_violation(); return; }
    m68ki_rte_callback();
    for(;;)
    {
        sr = m68ki_read_16(REG_SP);
        pc = m68ki_read_32(REG_SP + 2);
        format = m68ki_read_16(REG_SP + 6) >> 12;
        switch(format)
        {
            case 0: size = 8; break;
            case 1: /* Compatibility throwaway frame, as accepted by Hatari. */
                REG_SP += 8;
                m68ki_set_sr_noint(sr);
                continue;
            case 2: case 3: size = 12; break;
            case 4: size = 16; break;
            default:
                sr = m68ki_init_exception();
                m68ki_stack_frame_0000(REG_PPC, sr, EXCEPTION_FORMAT_ERROR);
                m68ki_jump_vector(EXCEPTION_FORMAT_ERROR);
                USE_CYCLES(CYC_EXCEPTION[EXCEPTION_FORMAT_ERROR] - CYC_INSTRUCTION[REG_IR]);
                return;
        }
        if(pc & 1)
        {
            uint old_sr = m68ki_init_exception();
            /* Format 2: failed RTE PC and aligned branch target address. */
            m68ki_push_32(pc & ~1u);
            m68ki_push_16(0x2000 | (EXCEPTION_ADDRESS_ERROR << 2));
            m68ki_push_32(REG_PPC);
            m68ki_push_16(old_sr);
            m68ki_jump_vector(EXCEPTION_ADDRESS_ERROR);
            USE_CYCLES(CYC_EXCEPTION[EXCEPTION_ADDRESS_ERROR] - CYC_INSTRUCTION[REG_IR]);
            return;
        }
        REG_SP += size;
        m68ki_jump(pc);
        m68ki_set_sr(sr);
        CPU_INSTR_MODE = INSTRUCTION_YES;
        CPU_RUN_MODE = RUN_MODE_NORMAL;
        return;
    }
}

/* Shared format-4 entry. PLPA commits no register changes on failure; the
 * scalar access bridge restores its snapshot before calling this entry. */
void m68ki_060_mmu_access_fault(uint address,uint fslw)
{
#if M68K_EMULATE_060_FPU
    m68ki_060_fp_trap_fault(address,fslw,2);
#endif
    uint sr=m68ki_init_exception();
    uint target;
    m68ki_cpu.mmu060_frame_active=1;
    CPU_RUN_MODE=RUN_MODE_BERR_AERR_RESET_WSF;
    target=m68ki_read_data_32(REG_VBR+(EXCEPTION_BUS_ERROR<<2));
    m68ki_push_32(fslw);
    m68ki_push_32(address);
    m68ki_push_16(0x4000|(EXCEPTION_BUS_ERROR<<2));
    m68ki_push_32(REG_PPC);
    m68ki_push_16(sr);
    m68ki_jump(target);
    m68ki_cpu.mmu060_frame_active=0;
    CPU_RUN_MODE=RUN_MODE_NORMAL;
    USE_CYCLES(CYC_EXCEPTION[EXCEPTION_BUS_ERROR]);
    longjmp(m68ki_bus_error_jmp_buf,1);
}

static void m68ki_060_plpa(void)
{
    m68k060_mmu_config config;
    m68k060_mmu_request request={0};
    m68k060_mmu_result result;
    if(!m68ki_cpu.mmu060_bus.read32 || !m68ki_cpu.mmu060_bus.write32) return;
    /* MC68060UM D-23: TC.E=0 uses default transparent translation. The pinned
     * Hatari PLPA forces a walk here; that is a documented expected divergence. */
    config.tc=REG_MMU_TC;
    config.urp=REG_URP; config.srp=REG_SRP040;
    config.itt[0]=REG_ITT0; config.itt[1]=REG_ITT1;
    config.dtt[0]=REG_DTT0; config.dtt[1]=REG_DTT1;
    request.logical=REG_A[REG_IR&7];
    request.supervisor=!!(REG_DFC&4);
    request.instruction=(REG_DFC&3)==2;
    request.write=!(REG_IR&0x40);
    /* Pinned cpummu PLPA passes sz_word and runs after opword fetch. */
    request.size=2; request.extension=1;
    result=m68k060_mmu_translate(&m68ki_cpu.atc060,&config,&request,&m68ki_cpu.mmu060_bus);
    if(result.fault) m68ki_060_mmu_access_fault(request.instruction ? REG_PPC : request.logical,result.fslw);
    else REG_A[REG_IR&7]=result.physical;
}

static void m68ki_060_movec(int to_control)
{
    uint extension = OPER_I_16();
    uint number = extension & 0xfff;
    uint *data = &REG_DA[(extension >> 12) & 15];
    uint value;
    if (!(number <= 8 || number == 0x800 || number == 0x801 ||
          number == 0x806 || number == 0x807 || number == 0x808)) {
        m68ki_exception_illegal();
        return;
    }
    if (!FLAG_S) {
        m68ki_exception_privilege_violation();
        return;
    }
    if (to_control) {
        value = *data;
        switch (number) {
        case 0: REG_SFC = value & 7; break;
        case 1: REG_DFC = value & 7; break;
        case 2: REG_CACR = value & 0xf8e0e000u; break;
        case 3:
            REG_MMU_TC = value & 0xfffeu;
            /* Match mmu_set_tc: every TC write invalidates global entries too. */
            m68k060_atc_flush_all(&m68ki_cpu.atc060,1);
            break;
        case 4: REG_ITT0 = value & 0xffffe364u; break;
        case 5: REG_ITT1 = value & 0xffffe364u; break;
        case 6: REG_DTT0 = value & 0xffffe364u; break;
        case 7: REG_DTT1 = value & 0xffffe364u; break;
        case 8: REG_BUSCR = (REG_BUSCR & 0x50000000u) | (value & 0xa0000000u); break;
        case 0x800: REG_USP = value; break;
        case 0x801: REG_VBR = value; break;
        case 0x806: REG_URP = value & 0xfffffe00u; break;
        case 0x807: REG_SRP040 = value & 0xfffffe00u; break;
        case 0x808: REG_PCR = (REG_PCR & ~0x43u) | (value & 0x43u) | ((REG_PCR & 0x10000u) ? 2u : 0u); break;
        }
    } else {
        value = 0;
        switch (number) {
        case 0: value = REG_SFC; break;
        case 1: value = REG_DFC; break;
        case 2: value = REG_CACR & 0xf880e000u; break;
        case 3: value = REG_MMU_TC; break;
        case 4: value = REG_ITT0; break;
        case 5: value = REG_ITT1; break;
        case 6: value = REG_DTT0; break;
        case 7: value = REG_DTT1; break;
        case 8: value = REG_BUSCR; break;
        case 0x800: value = REG_USP; break;
        case 0x801: value = REG_VBR; break;
        case 0x806: value = REG_URP; break;
        case 0x807: value = REG_SRP040; break;
        case 0x808: value = REG_PCR; break;
        }
        *data = value;
    }
}
#endif
