#ifndef PX68K_ARCL_DIRECT_KEYS_H
#define PX68K_ARCL_DIRECT_KEYS_H

/* Direct X68000 key codes for the ARCL frontend (windows/).
 *
 * A few X68000 keys have no libretro key of their own: XF1-XF5, KANA,
 * ROMAJI, CODE, HIRAGANA, ZENKAKU and the keypad comma only come through
 * the COMPOSE+F-key combination, and COPY and TOUROKU not at all (TOUROKU
 * shares ScrollLock with the host). When a frontend turns this path on,
 * the core also polls the keyboard ids PX68K_DIRECT_KEY(code) for those
 * X68000 key codes and sends the code itself on each press/release edge,
 * the same way (send_keycode) and at the same point of the frame as the
 * libretro keys. The ids lie above RETROK_LAST, so no libretro frontend
 * ever reports them; with the path off (the default) the core polls
 * nothing new and behaves as before. The normal keyboard table and the
 * COMPOSE menu for human players are not touched.
 *
 * Dependency-free on purpose: included by libretro.c and by the Windows
 * frontend (which must not pull in the core's common.h with <windows.h>). */

#define PX68K_DIRECT_KEY_BASE 384u
#define PX68K_DIRECT_KEY(code) (PX68K_DIRECT_KEY_BASE + (unsigned)(code))

/* X68000 key codes reachable through the direct path. */
#define PX68K_X68K_KEY_KP_COMMA 0x50
#define PX68K_X68K_KEY_TOUROKU  0x53
#define PX68K_X68K_KEY_XF1      0x55
#define PX68K_X68K_KEY_XF2      0x56
#define PX68K_X68K_KEY_XF3      0x57
#define PX68K_X68K_KEY_XF4      0x58
#define PX68K_X68K_KEY_XF5      0x59
#define PX68K_X68K_KEY_KANA     0x5a
#define PX68K_X68K_KEY_ROMAJI   0x5b
#define PX68K_X68K_KEY_CODE     0x5c
#define PX68K_X68K_KEY_HIRAGANA 0x5f
#define PX68K_X68K_KEY_ZENKAKU  0x60
#define PX68K_X68K_KEY_COPY     0x62

#ifdef __cplusplus
extern "C" {
#endif

/* Turns the direct path on (non-zero) or off. Off by default. */
void px68k_set_direct_keys(int enabled);

/* The input as the core saw it in its last frame. retro_serialize() does not
 * hold it, and the core sends the guest what differs from it: a frontend that
 * loads a state puts back the one it took when the state was saved, or the
 * guest gets presses and releases that never happened. */
#define PX68K_CORE_KEY_COUNT 512
typedef struct
{
   unsigned char keys[PX68K_CORE_KEY_COUNT];
   unsigned char mouse_left, mouse_right;
   int mouse_dx, mouse_dy, mouse_buttons; /* not read by the guest yet */
} px68k_core_input_t;
void px68k_get_core_input(px68k_core_input_t *input);
void px68k_set_core_input(const px68k_core_input_t *input);

#ifdef __cplusplus
}
#endif

#endif /* PX68K_ARCL_DIRECT_KEYS_H */
