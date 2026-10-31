/*
 * Windows standalone: machine mode and dual-CPU selection.
 */

#include "px68k_frontend_cpu.h"

#include "x68k/sysport.h"
#include "libretro/prop.h"

#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
#include "musashi/m68k.h"
#endif

static int g_cpu_core = 0;
void px68k_frontend_set_cpu_core(int core) { g_cpu_core = core; }
int px68k_frontend_get_cpu_core(void) { return g_cpu_core; }

static int g_machine_68030 = 0;
static int g_mpu_68040 = 0;
static int g_mpu_68060 = 0;
static int g_accel_060turbo = 0;
static int g_local_ram_mb = 16;

int px68k_musashi_wants_030(void)
{
    /* X68030 machine profile (SysPort/ROM/address). UAE 060 also uses this. */
    return g_machine_68030 ? 1 : 0;
}

int px68k_cpu_use_uae060(void)
{
#if defined(PX68K_HAVE_UAE060)
    return (g_machine_68030 && g_mpu_68060 && g_cpu_core != 2) ? 1 : 0;
#else
    return 0;
#endif
}

void px68k_frontend_set_machine_68030(int on)
{
    g_machine_68030 = on ? 1 : 0;
    if (!g_machine_68030) {
        g_mpu_68040 = 0;
        g_mpu_68060 = 0;
        g_accel_060turbo = 0;
    }
}

int px68k_frontend_get_machine_68030(void)
{
    return g_machine_68030;
}

void px68k_frontend_set_mpu_68040(int on)
{
    g_mpu_68040 = (g_machine_68030 && on) ? 1 : 0;
    if (g_mpu_68040)
        g_mpu_68060 = 0;
}

int px68k_frontend_get_mpu_68040(void)
{
    return (g_machine_68030 && g_mpu_68040) ? 1 : 0;
}

void px68k_frontend_set_mpu_68060(int on)
{
    g_mpu_68060 = (g_machine_68030 && on) ? 1 : 0;
    if (g_mpu_68060)
        g_mpu_68040 = 0;
}

int px68k_frontend_get_mpu_68060(void)
{
    return g_machine_68030 && g_mpu_68060;
}

void px68k_frontend_set_accel_060turbo(int on)
{
    if (on) {
        px68k_frontend_set_machine_68030(1);
        px68k_frontend_set_mpu_68060(1);
        g_accel_060turbo = 1;
    } else {
        g_accel_060turbo = 0;
    }
}

int px68k_frontend_get_accel_060turbo(void)
{
    return (px68k_frontend_get_mpu_68060() && g_accel_060turbo) ? 1 : 0;
}

void px68k_frontend_set_local_ram_mb(int mb)
{
    if (mb <= 16)
        g_local_ram_mb = 16;
    else if (mb <= 32)
        g_local_ram_mb = 32;
    else if (mb <= 64)
        g_local_ram_mb = 64;
    else
        g_local_ram_mb = 128;
}

int px68k_frontend_get_local_ram_mb(void)
{
    return g_local_ram_mb;
}

unsigned px68k_frontend_musashi_cpu_type(void)
{
#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
    if (px68k_frontend_get_mpu_68060())
        return M68K_CPU_TYPE_68060;
    if (px68k_frontend_get_mpu_68040())
        return M68K_CPU_TYPE_68040;
    return M68K_CPU_TYPE_68030;
#else
    return 0;
#endif
}

unsigned px68k_frontend_active_musashi_cpu_type(void)
{
#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
    if (px68k_musashi_wants_030() && !px68k_cpu_use_uae060())
        return m68k_get_reg(NULL, M68K_REG_CPU_TYPE);
#endif
    return 0;
}

const char *px68k_frontend_cpu_emulator_name(void)
{
#if defined(PX68K_DUAL_CPU)
    if (!px68k_musashi_wants_030())
        return "C68K (68000)";
    if (px68k_cpu_use_uae060())
        return px68k_frontend_get_accel_060turbo()
            ? "Hatari/UAE (060turbo)" : "Hatari/UAE (68060)";
    if (px68k_frontend_get_mpu_68060())
        return px68k_frontend_get_accel_060turbo()
            ? "Musashi (060turbo experimental, FPU/MMU)"
            : "Musashi (68060 experimental, no FPU/MMU)";
    return px68k_frontend_get_mpu_68040() ? "Musashi (68040)" : "Musashi (68030)";
#elif defined(HAVE_MUSASHI)
    return "Musashi";
#elif defined(HAVE_C68K)
    return "C68K";
#else
    return "unknown";
#endif
}

const char *px68k_frontend_cpu_type_id(void)
{
    if (!px68k_musashi_wants_030())
        return "68000";
    if (px68k_frontend_get_accel_060turbo())
        return "060turbo";
    if (px68k_frontend_get_mpu_68060())
        return "68060";
    if (px68k_frontend_get_mpu_68040())
        return "68040";
    return "68030";
}

const char *px68k_frontend_cpu_core_id(void)
{
#if defined(PX68K_DUAL_CPU)
    if (!px68k_musashi_wants_030())
        return "C68K";
    if (px68k_cpu_use_uae060())
        return "Hatari/UAE";
    return "Musashi";
#elif defined(HAVE_MUSASHI)
    return "Musashi";
#elif defined(HAVE_C68K)
    return "C68K";
#else
    return "unknown";
#endif
}

int px68k_cpu_can_break_now(void)
{
#if defined(PX68K_DUAL_CPU)
    /* Musashi timeslice break only; UAE 060 has no equivalent yet. */
    return px68k_musashi_wants_030() && !px68k_cpu_use_uae060();
#elif defined(HAVE_MUSASHI)
    return 1;
#else
    return 0;
#endif
}

void px68k_cpu_break_now(void)
{
#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
    if (px68k_cpu_can_break_now())
        m68k_end_timeslice();
#endif
}

void px68k_frontend_apply_machine(void)
{
    Config.XVIMode = g_machine_68030 ? 3 : 0;
    Config.Accel060turbo = px68k_frontend_get_accel_060turbo();
    SysPort_Init();
}
