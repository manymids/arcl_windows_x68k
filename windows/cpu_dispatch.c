/*
 * Runtime CPU dispatch: C68K (68000), Musashi (68030/040).
 */
#include "m68000/m68000.h"
#include "cpu_dual.h"
#include "px68k_frontend_cpu.h"

#include "c68k/c68k.h"
#include "musashi/m68k.h"
#include "musashi/m68kcpu.h"
#include "x68k/sysport.h"
#include "libretro/prop.h"
#include "x68k/x68kmemory.h"

#include <libretro.h>

extern retro_log_printf_t log_cb;

int ICount;
int m68000_ICountBk;
static int g_cpu_initialized;

void px68k_impl_c68k_init(void);
void px68k_impl_c68k_reset(void);
void px68k_impl_c68k_exit(void);
int  px68k_impl_c68k_execute(int cycles);
void px68k_impl_c68k_set_irq_line(int irqline, int state);
uint32_t px68k_impl_c68k_get_reg(int regnum);
void px68k_impl_c68k_set_reg(int regnum, uint32_t val);
int  px68k_impl_c68k_StateAction(StateMem *sm, int load, int data_only);

void px68k_impl_musashi_init(void);
void px68k_impl_musashi_reset(void);
void px68k_impl_musashi_exit(void);
int  px68k_impl_musashi_execute(int cycles);
void px68k_impl_musashi_set_irq_line(int irqline, int state);
uint32_t px68k_impl_musashi_get_reg(int regnum);
void px68k_impl_musashi_set_reg(int regnum, uint32_t val);
int  px68k_impl_musashi_StateAction(StateMem *sm, int load, int data_only);

static int cpu_use_musashi(void)
{
    return px68k_musashi_wants_030();
}

uint32_t px68k_cpu_address_mask(void)
{
    /* TS-6BE16 mode passes all address bits to the bus decoder, which maps
     * the board first and mirrors motherboard devices elsewhere. */
    if (px68k_musashi_wants_030() && Config.ExtMem030 == 1)
        return 0xffffffffu;
    if (px68k_musashi_wants_030() && (Config.ExtMem030 == 2 || Config.Accel060turbo))
        return 0x1fffffffu;
    return 0x00ffffffu;
}

void px68k_cpu_apply_address_mask(void)
{
    m68ki_cpu.address_mask = px68k_cpu_address_mask();
}

static int px68k_pc_in_ipl_rom(uint32_t pc)
{
    pc &= 0x00ffffffu;
    return (pc >= 0x00fc0000u && pc <= 0x00ffffffu);
}

static uint32_t px68k_ipl_vector32(size_t off)
{
    return ((uint32_t)IPL[off + 1] << 24) | ((uint32_t)IPL[off + 0] << 16) |
           ((uint32_t)IPL[off + 3] << 8) | (uint32_t)IPL[off + 2];
}

static void px68k_pick_musashi_boot(uint32_t *boot_sp, uint32_t *boot_pc, uint32_t *chosen_tag)
{
    uint32_t sp_ff, pc_ff, sp_fc = 0, pc_fc = 0, sp_mid = 0, pc_mid = 0;
    uint32_t tag = 0;

    sp_ff = px68k_ipl_vector32(0x30000);
    pc_ff = px68k_ipl_vector32(0x30004);

    *boot_sp = sp_ff;
    *boot_pc = pc_ff;

    if ((Config.XVIMode & 3) == 3) {
        sp_fc  = px68k_ipl_vector32(0x00000);
        pc_fc  = px68k_ipl_vector32(0x00004);
        sp_mid = px68k_ipl_vector32(0x20000);
        pc_mid = px68k_ipl_vector32(0x20004);

        if (!px68k_pc_in_ipl_rom(pc_ff)) {
            if (px68k_pc_in_ipl_rom(pc_fc)) {
                *boot_sp = sp_fc;
                *boot_pc = pc_fc;
                tag = 1;
            } else if (px68k_pc_in_ipl_rom(pc_mid)) {
                *boot_sp = sp_mid;
                *boot_pc = pc_mid;
                tag = 2;
            }
        }
    }

    if (chosen_tag)
        *chosen_tag = tag;
}

void px68k_musashi_apply_machine(void)
{
    if (px68k_musashi_wants_030()) {
        /* X68030 machine: SysPort/ROM stay 030; MPU may be 68030/040/060. */
        if (g_cpu_initialized) {
            m68k_set_cpu_type(px68k_frontend_musashi_cpu_type());
            m68ki_cpu.address_mask = px68k_cpu_address_mask();
        }
        Config.XVIMode = 3;
        Config.Accel060turbo = px68k_frontend_get_accel_060turbo();
        if (Config.Accel060turbo) {
            Config.ExtMem030 = 0;
            Config.LocalMemMB = px68k_frontend_get_local_ram_mb();
            px68k_localmem_alloc(Config.LocalMemMB);
        }
    } else {
        if (g_cpu_initialized) {
            m68k_set_cpu_type(M68K_CPU_TYPE_68000);
            m68ki_cpu.address_mask = 0x00ffffffu;
        }
        Config.XVIMode = 0;
    }
    SysPort_Init();
}

void m68000_init(void)
{
    /* Initialize dispatch tables before selecting the model. The shared
     * Musashi init selects 030/000, so apply the requested MPU afterwards. */
    px68k_impl_c68k_init();
    px68k_impl_musashi_init();
    g_cpu_initialized = 1;
    if (cpu_use_musashi())
        px68k_musashi_apply_machine();
    else
        px68k_frontend_apply_machine();
}

void m68000_reset(void)
{
    if (cpu_use_musashi())
        px68k_impl_musashi_reset();
    else
        px68k_impl_c68k_reset();
}

void m68000_exit(void)
{
    g_cpu_initialized = 0;
    px68k_impl_c68k_exit();
    px68k_impl_musashi_exit();
}

int m68000_execute(int cycles)
{
    if (cpu_use_musashi())
        return px68k_impl_musashi_execute(cycles);
    return px68k_impl_c68k_execute(cycles);
}

void m68000_set_irq_line(int irqline, int state)
{
    if (cpu_use_musashi())
        px68k_impl_musashi_set_irq_line(irqline, state);
    else
        px68k_impl_c68k_set_irq_line(irqline, state);
}

uint32_t m68000_get_reg(int regnum)
{
    if (cpu_use_musashi())
        return px68k_impl_musashi_get_reg(regnum);
    return px68k_impl_c68k_get_reg(regnum);
}

void m68000_set_reg(int regnum, uint32_t val)
{
    if (cpu_use_musashi())
        px68k_impl_musashi_set_reg(regnum, val);
    else
        px68k_impl_c68k_set_reg(regnum, val);
}

int m68000_StateAction(StateMem *sm, int load, int data_only)
{
    if (px68k_frontend_get_mpu_68060())
        return 0;
    if (cpu_use_musashi())
        return px68k_impl_musashi_StateAction(sm, load, data_only);
    return px68k_impl_c68k_StateAction(sm, load, data_only);
}

void px68k_cpu_reset_boot(void)
{
    if (cpu_use_musashi()) {
        uint32_t boot_sp;
        uint32_t boot_pc;
        uint32_t chosen_tag = 0;
        uint32_t alt_sp_fc = 0, alt_pc_fc = 0;
        uint32_t alt_sp_mid = 0, alt_pc_mid = 0;

        m68k_set_cpu_type(px68k_frontend_musashi_cpu_type());
        m68ki_cpu.address_mask = px68k_cpu_address_mask();
        m68k_pulse_reset();

        if ((Config.XVIMode & 3) == 3) {
            alt_sp_fc  = px68k_ipl_vector32(0x00000);
            alt_pc_fc  = px68k_ipl_vector32(0x00004);
            alt_sp_mid = px68k_ipl_vector32(0x20000);
            alt_pc_mid = px68k_ipl_vector32(0x20004);
        }

        px68k_pick_musashi_boot(&boot_sp, &boot_pc, &chosen_tag);

        m68k_set_reg(M68K_REG_A7, boot_sp);
        m68k_set_reg(M68K_REG_PC, boot_pc);
        if (log_cb)
            log_cb(RETRO_LOG_INFO,
                   "[PX68K] Reset vectors musashi: choose=%u sp=%08x pc=%08x "
                   "ff=%08x/%08x fc=%08x/%08x mid=%08x/%08x\n",
                   chosen_tag, boot_sp, boot_pc,
                   px68k_ipl_vector32(0x30000), px68k_ipl_vector32(0x30004),
                   alt_sp_fc, alt_pc_fc, alt_sp_mid, alt_pc_mid);

        m68k_set_reg(M68K_REG_VBR, 0);
    } else {
        C68k_Reset(&C68K);
        C68k_Set_AReg(&C68K, 7,
                      (IPL[0x30001] << 24) | (IPL[0x30000] << 16) |
                      (IPL[0x30003] << 8) | IPL[0x30002]);
        C68k_Set_PC(&C68K,
                    (IPL[0x30005] << 24) | (IPL[0x30004] << 16) |
                    (IPL[0x30007] << 8) | IPL[0x30006]);
    }
}
