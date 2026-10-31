/*
 * Compile m68000.c with C68K backend under prefixed symbol names.
 */
#define HAVE_C68K
#define C68K_NO_JUMP_TABLE
#define PX68K_DUAL_CPU

#define m68000_init         px68k_impl_c68k_init
#define m68000_reset        px68k_impl_c68k_reset
#define m68000_exit         px68k_impl_c68k_exit
#define m68000_execute      px68k_impl_c68k_execute
#define m68000_set_irq_line px68k_impl_c68k_set_irq_line
#define m68000_get_reg      px68k_impl_c68k_get_reg
#define m68000_set_reg      px68k_impl_c68k_set_reg
#define m68000_StateAction  px68k_impl_c68k_StateAction

extern int ICount;
extern int m68000_ICountBk;

#include "m68000.c"
