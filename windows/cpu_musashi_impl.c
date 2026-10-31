/*
 * Compile m68000.c with Musashi backend under prefixed symbol names.
 */
#define HAVE_MUSASHI
#define PX68K_DUAL_CPU

#define m68000_init         px68k_impl_musashi_init
#define m68000_reset        px68k_impl_musashi_reset
#define m68000_exit         px68k_impl_musashi_exit
#define m68000_execute      px68k_impl_musashi_execute
#define m68000_set_irq_line px68k_impl_musashi_set_irq_line
#define m68000_get_reg      px68k_impl_musashi_get_reg
#define m68000_set_reg      px68k_impl_musashi_set_reg
#define m68000_StateAction  px68k_impl_musashi_StateAction

extern int ICount;
extern int m68000_ICountBk;

#include "m68000.c"
