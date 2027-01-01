/* L0 tools: arcl_screenshot, arcl_key, arcl_clear_input, arcl_type,
 * arcl_mouse, arcl_joypad, arcl_input_state, arcl_input_macro,
 * arcl_audio_record (arcl_common_spec.md 12.5-12.8).
 *
 * arcl_key/arcl_clear_input write into frontend_core's held-key state,
 * which core_input_state() (frontend_core.c) exposes to the emulated
 * keyboard. arcl_screenshot reads the framebuffer frontend_core keeps
 * (px68k_frontend_get_frame()) and crops/scales/grids it before handing it
 * to png_write.c; the PNG goes out as an MCP image block.
 */
#include "arcl_l0.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#include "arcl_direct_keys.h" /* PX68K_DIRECT_KEY, X68000 keys with no libretro key */
#include "arcl_paths.h"
#include "base64.h"
#include "frontend_core.h"
#include "libretro.h" /* RETROK_* */
#include "mcp_json.h"
#include "mcp_server.h" /* mcp_server_attach_content */
#include "png_write.h"
#include "wav_write.h"

/* Below this peak sample magnitude (out of 32767), a captured clip counts
 * as "silent" for arcl_audio_record's `silent` field - real digital
 * silence is exactly 0, but a tiny noise floor is normal even with
 * nothing intentionally playing. */
#define PX68K_AUDIO_SILENCE_PEAK 256
/* The capture buffer holds PX68K_AUDIO_CAP_SECONDS; at the X68000's
 * slowest common rate (~55.46 fps) this many frames still fit. */
#define PX68K_AUDIO_MAX_FRAMES 3300

#define PX68K_MAGENTA565 0xF81Fu
#define PX68K_MAX_SCALE 16u
/* A full 800x600 frame at scale=1 (this core's max resolution, libretro.c:129)
 * must always fit, so the cap can't go below that. It's set right at that
 * boundary rather than higher: crop+scale is meant to zoom into a *smaller*
 * region, not blow the whole screen up past its own pixel count. This also
 * bounds the worst-case inline base64 PNG payload mcp_server.c has to hold. */
#define PX68K_MAX_SCALED_PIXELS 480000u
#define PX68K_MAX_TAP_FRAMES 3600
#define PX68K_MAX_TYPE_CHARS 256
#define PX68K_MAX_MACRO_STEPS 16
#define PX68K_MAX_MACRO_TOTAL_FRAMES 10000
/* A step's reply is collected whole into the macro's reply; screenshots go
 * out as image blocks, so a step reply is small. */
#define PX68K_MACRO_STEP_RESULT_MAX (256 * 1024)

struct arcl_l0 {
    arcl_control_t *control;
    arcl_l0_step_check_fn step_check;
    arcl_l0_step_call_fn step_call;
    void *step_userdata;
};

/* Key names (12.6). Lookups are case-insensitive. `canonical` entries are
 * the names replies use (arcl_input_state's `keys`); the others are aliases
 * of the canonical entry with the same code. Codes are RETROK_* values the
 * core's handle_retrok() (px68k-libretro/libretro.c, KeyTable) turns into
 * X68000 scancodes - a name is only listed if that table reaches it - or
 * PX68K_DIRECT_KEY(x68k code) for the keys that have no libretro key: the
 * core sends that X68000 code itself (libretro/arcl_direct_keys.h). */
typedef struct {
    const char *name;
    unsigned code;
    int canonical;
    int blocked; /* core-internal side effect if pressed via MCP; see x68k_mcp.md 6.1 */
} key_entry_t;

static const key_entry_t KEY_TABLE[] = {
    { "a", RETROK_a, 1, 0 }, { "b", RETROK_b, 1, 0 }, { "c", RETROK_c, 1, 0 }, { "d", RETROK_d, 1, 0 },
    { "e", RETROK_e, 1, 0 }, { "f", RETROK_f, 1, 0 }, { "g", RETROK_g, 1, 0 }, { "h", RETROK_h, 1, 0 },
    { "i", RETROK_i, 1, 0 }, { "j", RETROK_j, 1, 0 }, { "k", RETROK_k, 1, 0 }, { "l", RETROK_l, 1, 0 },
    { "m", RETROK_m, 1, 0 }, { "n", RETROK_n, 1, 0 }, { "o", RETROK_o, 1, 0 }, { "p", RETROK_p, 1, 0 },
    { "q", RETROK_q, 1, 0 }, { "r", RETROK_r, 1, 0 }, { "s", RETROK_s, 1, 0 }, { "t", RETROK_t, 1, 0 },
    { "u", RETROK_u, 1, 0 }, { "v", RETROK_v, 1, 0 }, { "w", RETROK_w, 1, 0 }, { "x", RETROK_x, 1, 0 },
    { "y", RETROK_y, 1, 0 }, { "z", RETROK_z, 1, 0 },
    { "0", RETROK_0, 1, 0 }, { "1", RETROK_1, 1, 0 }, { "2", RETROK_2, 1, 0 }, { "3", RETROK_3, 1, 0 },
    { "4", RETROK_4, 1, 0 }, { "5", RETROK_5, 1, 0 }, { "6", RETROK_6, 1, 0 }, { "7", RETROK_7, 1, 0 },
    { "8", RETROK_8, 1, 0 }, { "9", RETROK_9, 1, 0 },
    { "return", RETROK_RETURN, 1, 0 }, { "space", RETROK_SPACE, 1, 0 }, { "escape", RETROK_ESCAPE, 1, 0 },
    { "backspace", RETROK_BACKSPACE, 1, 0 }, { "tab", RETROK_TAB, 1, 0 },
    { "shift", RETROK_LSHIFT, 1, 0 }, { "ctrl", RETROK_LCTRL, 1, 0 },
    { "up", RETROK_UP, 1, 0 }, { "down", RETROK_DOWN, 1, 0 }, { "left", RETROK_LEFT, 1, 0 },
    { "right", RETROK_RIGHT, 1, 0 }, { "home", RETROK_HOME, 1, 0 }, { "insert", RETROK_INSERT, 1, 0 },
    { "delete", RETROK_DELETE, 1, 0 },
    { "f1", RETROK_F1, 1, 0 }, { "f2", RETROK_F2, 1, 0 }, { "f3", RETROK_F3, 1, 0 }, { "f4", RETROK_F4, 1, 0 },
    { "f5", RETROK_F5, 1, 0 }, { "f6", RETROK_F6, 1, 0 }, { "f7", RETROK_F7, 1, 0 }, { "f8", RETROK_F8, 1, 0 },
    { "f9", RETROK_F9, 1, 0 }, { "f10", RETROK_F10, 1, 0 },
    /* Symbol keys of the X68000 JIS keyboard, by the character on the key. */
    { "minus", RETROK_MINUS, 1, 0 },          /* - = */
    { "caret", RETROK_CARET, 1, 0 },          /* ^ ~ (the key right of minus) */
    { "backslash", RETROK_BACKSLASH, 1, 0 },  /* yen | */
    { "at", RETROK_BACKQUOTE, 1, 0 },         /* @ ` */
    { "leftbracket", RETROK_LEFTBRACKET, 1, 0 },
    { "semicolon", RETROK_SEMICOLON, 1, 0 },  /* ; + */
    { "colon", RETROK_COLON, 1, 0 },          /* : * */
    { "rightbracket", RETROK_RIGHTBRACKET, 1, 0 },
    { "comma", RETROK_COMMA, 1, 0 }, { "period", RETROK_PERIOD, 1, 0 }, { "slash", RETROK_SLASH, 1, 0 },
    { "underscore", RETROK_UNDERSCORE, 1, 0 }, /* _ (the RO key) */
    /* X68000-only keys. */
    { "rollup", RETROK_PAGEDOWN, 1, 0 }, { "rolldown", RETROK_PAGEUP, 1, 0 }, { "undo", RETROK_END, 1, 0 },
    { "help", RETROK_F11, 1, 0 }, { "clr", RETROK_CLEAR, 1, 0 }, { "capslock", RETROK_CAPSLOCK, 1, 0 },
    { "kigou", RETROK_PRINT, 1, 0 }, { "break", RETROK_BREAK, 1, 0 },
    { "opt1", RETROK_LALT, 1, 0 }, { "opt2", RETROK_RALT, 1, 0 },
    { "kp0", RETROK_KP0, 1, 0 }, { "kp1", RETROK_KP1, 1, 0 }, { "kp2", RETROK_KP2, 1, 0 }, { "kp3", RETROK_KP3, 1, 0 },
    { "kp4", RETROK_KP4, 1, 0 }, { "kp5", RETROK_KP5, 1, 0 }, { "kp6", RETROK_KP6, 1, 0 }, { "kp7", RETROK_KP7, 1, 0 },
    { "kp8", RETROK_KP8, 1, 0 }, { "kp9", RETROK_KP9, 1, 0 }, { "kp_period", RETROK_KP_PERIOD, 1, 0 },
    { "kp_enter", RETROK_KP_ENTER, 1, 0 }, { "kp_plus", RETROK_KP_PLUS, 1, 0 }, { "kp_minus", RETROK_KP_MINUS, 1, 0 },
    { "kp_multiply", RETROK_KP_MULTIPLY, 1, 0 }, { "kp_divide", RETROK_KP_DIVIDE, 1, 0 },
    { "kp_equals", RETROK_KP_EQUALS, 1, 0 },
    /* X68000-only keys with no libretro key: sent as the X68000 code itself. */
    { "xf1", PX68K_DIRECT_KEY(PX68K_X68K_KEY_XF1), 1, 0 }, { "xf2", PX68K_DIRECT_KEY(PX68K_X68K_KEY_XF2), 1, 0 },
    { "xf3", PX68K_DIRECT_KEY(PX68K_X68K_KEY_XF3), 1, 0 }, { "xf4", PX68K_DIRECT_KEY(PX68K_X68K_KEY_XF4), 1, 0 },
    { "xf5", PX68K_DIRECT_KEY(PX68K_X68K_KEY_XF5), 1, 0 },
    { "kana", PX68K_DIRECT_KEY(PX68K_X68K_KEY_KANA), 1, 0 },
    { "romaji", PX68K_DIRECT_KEY(PX68K_X68K_KEY_ROMAJI), 1, 0 },
    { "code", PX68K_DIRECT_KEY(PX68K_X68K_KEY_CODE), 1, 0 },
    { "hiragana", PX68K_DIRECT_KEY(PX68K_X68K_KEY_HIRAGANA), 1, 0 },
    { "zenkaku", PX68K_DIRECT_KEY(PX68K_X68K_KEY_ZENKAKU), 1, 0 },
    { "copy", PX68K_DIRECT_KEY(PX68K_X68K_KEY_COPY), 1, 0 },
    { "touroku", PX68K_DIRECT_KEY(PX68K_X68K_KEY_TOUROKU), 1, 0 },
    { "kp_comma", PX68K_DIRECT_KEY(PX68K_X68K_KEY_KP_COMMA), 1, 0 },
    /* Refused: the core reacts to it itself. */
    { "f12", RETROK_F12, 1, 1 },             /* opens the built-in menu (WinUI_Menu) */
    /* Aliases. */
    { "enter", RETROK_RETURN, 0, 0 }, { "esc", RETROK_ESCAPE, 0, 0 }, { "bs", RETROK_BACKSPACE, 0, 0 },
    { "ins", RETROK_INSERT, 0, 0 }, { "del", RETROK_DELETE, 0, 0 },
    { "lshift", RETROK_LSHIFT, 0, 0 }, { "rshift", RETROK_LSHIFT, 0, 0 },
    { "lctrl", RETROK_LCTRL, 0, 0 }, { "rctrl", RETROK_LCTRL, 0, 0 },
    { "equal", RETROK_CARET, 0, 0 }, { "equals", RETROK_CARET, 0, 0 }, { "tilde", RETROK_CARET, 0, 0 },
    { "quote", RETROK_COLON, 0, 0 }, { "asterisk", RETROK_COLON, 0, 0 }, { "backquote", RETROK_BACKQUOTE, 0, 0 },
    { "pagedown", RETROK_PAGEDOWN, 0, 0 }, { "pageup", RETROK_PAGEUP, 0, 0 }, { "end", RETROK_END, 0, 0 },
    { "f11", RETROK_F11, 0, 0 }, { "clear", RETROK_CLEAR, 0, 0 }, { "numlock", RETROK_CLEAR, 0, 0 },
    { "print", RETROK_PRINT, 0, 0 }, { "pause", RETROK_BREAK, 0, 0 },
    { "alt", RETROK_LALT, 0, 0 }, { "lalt", RETROK_LALT, 0, 0 }, { "ralt", RETROK_RALT, 0, 0 },
    { "opt.1", RETROK_LALT, 0, 0 }, { "opt.2", RETROK_RALT, 0, 0 },
    { "scrolllock", PX68K_DIRECT_KEY(PX68K_X68K_KEY_TOUROKU), 0, 0 },
};

typedef struct {
    const char *name;
    unsigned id; /* RETRO_DEVICE_ID_JOYPAD_* */
} joypad_entry_t;

static const joypad_entry_t JOYPAD_TABLE[] = {
    { "up", RETRO_DEVICE_ID_JOYPAD_UP }, { "down", RETRO_DEVICE_ID_JOYPAD_DOWN },
    { "left", RETRO_DEVICE_ID_JOYPAD_LEFT }, { "right", RETRO_DEVICE_ID_JOYPAD_RIGHT },
    { "a", RETRO_DEVICE_ID_JOYPAD_A }, { "b", RETRO_DEVICE_ID_JOYPAD_B },
    { "x", RETRO_DEVICE_ID_JOYPAD_X }, { "y", RETRO_DEVICE_ID_JOYPAD_Y },
    { "l", RETRO_DEVICE_ID_JOYPAD_L }, { "r", RETRO_DEVICE_ID_JOYPAD_R },
    { "l2", RETRO_DEVICE_ID_JOYPAD_L2 }, { "r2", RETRO_DEVICE_ID_JOYPAD_R2 },
    { "l3", RETRO_DEVICE_ID_JOYPAD_L3 }, { "r3", RETRO_DEVICE_ID_JOYPAD_R3 },
    { "start", RETRO_DEVICE_ID_JOYPAD_START }, { "select", RETRO_DEVICE_ID_JOYPAD_SELECT },
};

/* ASCII -> (RETROK_* code, needs LSHIFT held) for arcl_type.
 *
 * This table is empirically verified against the running core, not derived
 * from SDL1.2/US-keyboard convention - that convention turned out to be
 * wrong here. libretro/keyboard.c's KeyTable[] maps each RETROK_* code to
 * an X68000 scancode, and several "shifted" keysyms (RETROK_EXCLAIM,
 * RETROK_COLON, ...) share their scancode with an unrelated "unshifted"
 * keysym (RETROK_1, RETROK_SEMICOLON, ...) rather than being independently
 * reachable. Sending the named shifted keysym directly (e.g. RETROK_EXCLAIM
 * alone) does *not* produce the shifted character; sending shift held
 * together with the *unshifted* keysym does (e.g. LSHIFT+RETROK_1 -> '!').
 * This was confirmed character-by-character via arcl_screenshot during
 * implementation (see x68k_mcp.md 6.2/tools/_quick_shift_probe*.py).
 *
 * Also empirically required: shift must be held for one full frame before
 * the base key is pressed, not the same frame - see the comment in
 * handle_type() below.
 *
 * ':' '*' '^' '_' '~' have no confirmed working key combination (pressing
 * their RETROK_* code, shifted or not, produced no visible character in
 * testing) and are intentionally left unmapped rather than guessed. */
static int char_to_retrok(unsigned char c, unsigned *code, int *shift)
{
    if (c >= 'a' && c <= 'z') { *code = RETROK_a + (c - 'a'); *shift = 0; return 1; }
    if (c >= 'A' && c <= 'Z') { *code = RETROK_a + (c - 'A'); *shift = 1; return 1; }
    if (c >= '0' && c <= '9') { *code = RETROK_0 + (c - '0'); *shift = 0; return 1; }
    switch (c)
    {
    case ' ':  *code = RETROK_SPACE;    *shift = 0; return 1;
    case '\t': *code = RETROK_TAB;      *shift = 0; return 1;
    case '\n': case '\r': *code = RETROK_RETURN; *shift = 0; return 1;
    /* digit row, shifted (confirmed for !, ", '; #,$,&,(,) follow the same
     * row and mechanism so are trusted without individual confirmation) */
    case '!':  *code = RETROK_1; *shift = 1; return 1;
    case '"':  *code = RETROK_2; *shift = 1; return 1;
    case '#':  *code = RETROK_3; *shift = 1; return 1;
    case '$':  *code = RETROK_4; *shift = 1; return 1;
    case '%':  *code = RETROK_5; *shift = 1; return 1;
    case '&':  *code = RETROK_6; *shift = 1; return 1;
    case '\'': *code = RETROK_7; *shift = 1; return 1; /* confirmed */
    case '(':  *code = RETROK_8; *shift = 1; return 1;
    case ')':  *code = RETROK_9; *shift = 1; return 1;
    case ',':  *code = RETROK_COMMA;  *shift = 0; return 1; /* confirmed */
    case '<':  *code = RETROK_COMMA;  *shift = 1; return 1; /* confirmed */
    case '-':  *code = RETROK_MINUS;  *shift = 0; return 1; /* confirmed */
    case '=':  *code = RETROK_MINUS;  *shift = 1; return 1; /* confirmed */
    case '.':  *code = RETROK_PERIOD; *shift = 0; return 1; /* confirmed */
    case '>':  *code = RETROK_PERIOD; *shift = 1; return 1; /* confirmed */
    case '/':  *code = RETROK_SLASH;  *shift = 0; return 1; /* confirmed */
    case '?':  *code = RETROK_SLASH;  *shift = 1; return 1; /* confirmed */
    case ';':  *code = RETROK_SEMICOLON; *shift = 0; return 1; /* confirmed */
    case '+':  *code = RETROK_SEMICOLON; *shift = 1; return 1; /* confirmed */
    case ':':  *code = RETROK_COLON;     *shift = 0; return 1;
    case '*':  *code = RETROK_COLON;     *shift = 1; return 1;
    case '@':  *code = RETROK_BACKQUOTE; *shift = 0; return 1; /* confirmed */
    case '`':  *code = RETROK_CARET;     *shift = 1; return 1; /* confirmed (not a typo: see note above) */
    case '[':  *code = RETROK_LEFTBRACKET;  *shift = 0; return 1; /* confirmed */
    case '{':  *code = RETROK_LEFTBRACKET;  *shift = 1; return 1; /* confirmed */
    case '\\': *code = RETROK_BACKSLASH;    *shift = 0; return 1; /* confirmed (renders as \xa5 on this font) */
    case '|':  *code = RETROK_BACKSLASH;    *shift = 1; return 1; /* confirmed */
    case ']':  *code = RETROK_RIGHTBRACKET; *shift = 0; return 1; /* confirmed */
    case '}':  *code = RETROK_RIGHTBRACKET; *shift = 1; return 1; /* confirmed */
    default:   return 0; /* includes '^' '_' '~', see comment above */
    }
}

int arcl_l0_text_typeable(const char *text, size_t *bad_index)
{
    size_t i;
    for (i = 0; text[i]; i++)
    {
        unsigned code;
        int shift;
        if (!char_to_retrok((unsigned char)text[i], &code, &shift))
        {
            if (bad_index)
                *bad_index = i;
            return 0;
        }
    }
    return 1;
}

static void lower_copy(const char *in, char *out, size_t out_size)
{
    size_t i;
    for (i = 0; in[i] && i + 1 < out_size; i++)
        out[i] = (char)tolower((unsigned char)in[i]);
    out[i] = '\0';
}

static int lookup_key(const char *name, const key_entry_t **out)
{
    char lower[64];
    size_t i;
    lower_copy(name, lower, sizeof(lower));
    for (i = 0; i < sizeof(KEY_TABLE) / sizeof(KEY_TABLE[0]); i++)
    {
        if (strcmp(KEY_TABLE[i].name, lower) == 0)
        {
            *out = &KEY_TABLE[i];
            return 1;
        }
    }
    return 0;
}

/* The canonical name for a key code (first canonical entry with it). */
static const char *canonical_key_name(unsigned code)
{
    size_t i;
    for (i = 0; i < sizeof(KEY_TABLE) / sizeof(KEY_TABLE[0]); i++)
        if (KEY_TABLE[i].canonical && KEY_TABLE[i].code == code)
            return KEY_TABLE[i].name;
    return "unknown";
}

static int lookup_joypad(const char *name, const joypad_entry_t **out)
{
    char lower[32];
    size_t i;
    lower_copy(name, lower, sizeof(lower));
    for (i = 0; i < sizeof(JOYPAD_TABLE) / sizeof(JOYPAD_TABLE[0]); i++)
    {
        if (strcmp(JOYPAD_TABLE[i].name, lower) == 0)
        {
            *out = &JOYPAD_TABLE[i];
            return 1;
        }
    }
    return 0;
}

int arcl_l0_init(arcl_l0_t **out_l0, arcl_control_t *control)
{
    arcl_l0_t *l0;
    if (!out_l0 || !control)
        return 0;
    l0 = (arcl_l0_t *)calloc(1, sizeof(*l0));
    if (!l0)
        return 0;
    l0->control = control;
    *out_l0 = l0;
    return 1;
}

void arcl_l0_shutdown(arcl_l0_t *l0)
{
    free(l0);
}

void arcl_l0_set_step_handlers(arcl_l0_t *l0, arcl_l0_step_check_fn check, arcl_l0_step_call_fn call,
                               void *userdata)
{
    if (!l0)
        return;
    l0->step_check = check;
    l0->step_call = call;
    l0->step_userdata = userdata;
}

/* Reads an optional integer argument. Returns 1 with *out set (or left at
 * its default when absent), 0 when present but not an integer (the server
 * type-checks first, so this only matters for direct internal calls). */
static int optional_long(const char *json, const char *key, long *out)
{
    if (!mcp_json_has_key(json, key))
        return 1;
    return mcp_json_get_long_any(json, key, out);
}

static unsigned long long current_frame(arcl_l0_t *l0)
{
    unsigned long long frame = 0;
    arcl_control_get_status(l0->control, &frame, NULL);
    return frame;
}

static int handle_screenshot(arcl_l0_t *l0, const char *request_json,
                              char *result_json, size_t result_size,
                              char *error_message, size_t error_size)
{
    px68k_frame_t frame = px68k_frontend_get_frame();
    long x = 0, y = 0, w = 0, h = 0, scale = 1, grid = 0;
    int have_x = mcp_json_get_long_any(request_json, "x", &x);
    int have_y = mcp_json_get_long_any(request_json, "y", &y);
    int have_w = mcp_json_get_long_any(request_json, "w", &w);
    int have_h = mcp_json_get_long_any(request_json, "h", &h);
    int have_scale = mcp_json_get_long_any(request_json, "scale", &scale);
    int have_grid = mcp_json_get_long_any(request_json, "grid", &grid);
    int grid_on = 0;
    char requested_path[1024];
    char path[1100];
    int have_path = mcp_json_get_string_any(request_json, "path", requested_path, sizeof(requested_path));
    int want_inline = 1;
    mcp_json_get_bool_any(request_json, "inline", &want_inline);
    /* true is a line every 8 dots, false none. */
    if (!have_grid && mcp_json_get_bool_any(request_json, "grid", &grid_on))
    {
        have_grid = 1;
        grid = grid_on ? 8 : 0;
    }

    if (!frame.valid)
    {
        mcp_json_set_error_code(error_message, error_size, "not_found", "no frame available yet; call arcl_run first");
        return 0;
    }
    if ((have_x || have_y || have_w || have_h) && !(have_x && have_y && have_w && have_h))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "specify all of x,y,w,h together, or none for the full frame");
        return 0;
    }
    if (!have_x)
    {
        x = 0; y = 0; w = frame.width; h = frame.height;
    }
    if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
        (unsigned long)x + (unsigned long)w > frame.width ||
        (unsigned long)y + (unsigned long)h > frame.height)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "crop rectangle out of bounds of the current frame");
        return 0;
    }
    if (!have_scale)
        scale = 1;
    if (scale < 1 || (unsigned long)scale > PX68K_MAX_SCALE)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "scale must be between 1 and 16");
        return 0;
    }
    if (have_grid && grid > 0 && scale < 2)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "grid requires scale >= 2");
        return 0;
    }
    if (!have_grid || grid < 0)
        grid = 0;
    if ((unsigned long long)(w * scale) * (unsigned long long)(h * scale) > PX68K_MAX_SCALED_PIXELS)
    {
        mcp_json_set_error_code(error_message, error_size, "limit_exceeded",
            "scaled output above 480000 pixels; crop with x/y/w/h or reduce scale");
        return 0;
    }
    if (have_path && !arcl_paths_resolve(requested_path, 1, 0, path, sizeof(path), error_message, error_size))
        return 0;

    {
        unsigned ow = (unsigned)(w * scale);
        unsigned oh = (unsigned)(h * scale);
        uint16_t *crop = (uint16_t *)malloc((size_t)w * (size_t)h * sizeof(uint16_t));
        uint16_t *buf = (uint16_t *)malloc((size_t)ow * oh * sizeof(uint16_t));
        uint8_t *png_data = NULL;
        size_t png_size = 0;
        size_t used = 0;

        if (!crop || !buf)
        {
            free(crop);
            free(buf);
            mcp_json_set_error_code(error_message, error_size, "internal", "out of memory");
            return 0;
        }
        /* Copies the crop's pixel bytes out while holding the frame lock
         * (frontend_core.c), so a concurrent arcl_resume cannot overwrite
         * them mid-copy, and re-validates the bounds against the frame
         * that is current now. */
        if (!px68k_frontend_copy_frame_rect((unsigned)x, (unsigned)y, (unsigned)w, (unsigned)h, crop))
        {
            free(crop);
            free(buf);
            mcp_json_set_error_code(error_message, error_size, "busy",
                "frame changed size while preparing the screenshot; try again");
            return 0;
        }
        for (unsigned oy = 0; oy < oh; oy++)
        {
            const uint16_t *srow = crop + (size_t)(oy / (unsigned)scale) * (unsigned)w;
            uint16_t *drow = buf + (size_t)oy * ow;
            for (unsigned ox = 0; ox < ow; ox++)
                drow[ox] = srow[ox / (unsigned)scale];
        }
        free(crop);
        if (grid > 0)
        {
            for (long gx = 0; gx <= w; gx += grid)
            {
                unsigned ox = (unsigned)(gx * scale);
                if (ox >= ow) break;
                for (unsigned oy = 0; oy < oh; oy++)
                    buf[(size_t)oy * ow + ox] = (uint16_t)PX68K_MAGENTA565;
            }
            for (long gy = 0; gy <= h; gy += grid)
            {
                unsigned oy = (unsigned)(gy * scale);
                if (oy >= oh) break;
                uint16_t *drow = buf + (size_t)oy * ow;
                for (unsigned ox = 0; ox < ow; ox++)
                    drow[ox] = (uint16_t)PX68K_MAGENTA565;
            }
        }

        if (!px68k_encode_png_rgb565(buf, ow, oh, ow, &png_data, &png_size))
        {
            free(buf);
            mcp_json_set_error_code(error_message, error_size, "internal", "PNG encoding failed");
            return 0;
        }
        free(buf);

        if (have_path)
        {
            FILE *fp = fopen(path, "wb");
            if (!fp || fwrite(png_data, 1, png_size, fp) != png_size)
            {
                if (fp) fclose(fp);
                free(png_data);
                mcp_json_set_error_code(error_message, error_size, "internal", "failed to write PNG to path");
                return 0;
            }
            fclose(fp);
        }

        if (want_inline)
        {
            /* 12.8: the picture is an MCP image block, not a payload field. */
            size_t b64_needed = px68k_base64_encoded_size(png_size);
            char *b64 = (char *)malloc(b64_needed);
            if (!b64 || !px68k_base64_encode(png_data, png_size, b64, b64_needed) ||
                !mcp_server_attach_content("image", "image/png", b64))
            {
                free(b64);
                free(png_data);
                mcp_json_set_error_code(error_message, error_size, "internal", "out of memory for the image block");
                return 0;
            }
            free(b64);
        }
        free(png_data);

        mcp_json_appendf(result_json, result_size, &used,
            "{\"source_width\":%u,\"source_height\":%u,\"x\":%ld,\"y\":%ld,\"w\":%ld,\"h\":%ld,"
            "\"scale\":%ld,\"width\":%u,\"height\":%u,\"inline\":%s",
            frame.width, frame.height, x, y, w, h, scale, ow, oh, want_inline ? "true" : "false");
        if (have_path)
        {
            char *quoted_path = mcp_json_quote_alloc(path);
            mcp_json_appendf(result_json, result_size, &used, ",\"path\":%s", quoted_path ? quoted_path : "\"\"");
            free(quoted_path);
        }
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
}

static int handle_key(arcl_l0_t *l0, const char *request_json,
                       char *result_json, size_t result_size,
                       char *error_message, size_t error_size)
{
    char key_name[64];
    char action[16];
    const key_entry_t *entry;
    long frames = 1;
    size_t used;

    if (!mcp_json_get_string_any(request_json, "key", key_name, sizeof(key_name)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required string field 'key'");
        return 0;
    }
    if (!mcp_json_get_string_any(request_json, "action", action, sizeof(action)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required string field 'action' (press/release/tap)");
        return 0;
    }
    if (!lookup_key(key_name, &entry))
    {
        char msg[160];
        snprintf(msg, sizeof(msg), "no key named '%s' on this machine (see the arcl_key description)", key_name);
        mcp_json_set_error_code(error_message, error_size, "unknown_key", msg);
        return 0;
    }
    if (entry->blocked)
    {
        mcp_json_set_error_code(error_message, error_size, "unsupported",
                     "this key is refused by arcl_key: the core reacts to it itself "
                     "(F12 opens the core's built-in menu)");
        return 0;
    }

    if (strcmp(action, "press") == 0 || strcmp(action, "release") == 0)
    {
        int press = strcmp(action, "press") == 0;
        px68k_frontend_set_key(entry->code, press);
        used = (size_t)snprintf(result_json, result_size, "{\"key\":\"%s\",\"action\":\"%s\"",
                                canonical_key_name(entry->code), action);
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
    if (strcmp(action, "tap") == 0)
    {
        if (!optional_long(request_json, "frames", &frames) || frames < 1 || frames > PX68K_MAX_TAP_FRAMES)
        {
            mcp_json_set_error_code(error_message, error_size, frames > PX68K_MAX_TAP_FRAMES ? "limit_exceeded" : "bad_argument",
            "frames must be between 1 and 3600");
            return 0;
        }
        /* 12.5: held for exactly `frames` frames, released without an extra
         * frame (the release is seen by the guest on the next frame run). */
        px68k_frontend_set_key(entry->code, 1);
        arcl_control_run_frames(l0->control, frames);
        px68k_frontend_set_key(entry->code, 0);
        used = (size_t)snprintf(result_json, result_size, "{\"key\":\"%s\",\"action\":\"tap\",\"stop_reason\":\"frames\"",
                                canonical_key_name(entry->code));
        arcl_control_append_status(l0->control, result_json, result_size, used, frames);
        return 1;
    }
    mcp_json_set_error_code(error_message, error_size, "bad_argument", "action must be press, release, or tap");
    return 0;
}

static int handle_clear_input(arcl_l0_t *l0, char *result_json, size_t result_size)
{
    size_t used;
    px68k_frontend_clear_input();
    used = (size_t)snprintf(result_json, result_size, "{\"cleared\":true");
    arcl_control_append_status(l0->control, result_json, result_size, used, -1);
    return 1;
}

static int handle_type(arcl_l0_t *l0, const char *request_json,
                        char *result_json, size_t result_size,
                        char *error_message, size_t error_size)
{
    char text[PX68K_MAX_TYPE_CHARS + 1];
    long hold_frames = 2;
    size_t i, len;
    size_t used;
    long frames_used = 0;
    size_t typed = 0, dropped = 0;

    if (!mcp_json_get_string_any(request_json, "text", text, sizeof(text)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument",
            "missing required string field 'text' (at most 256 bytes)");
        return 0;
    }
    if (!optional_long(request_json, "frames", &hold_frames) || hold_frames < 1 || hold_frames > PX68K_MAX_TAP_FRAMES)
    {
        mcp_json_set_error_code(error_message, error_size, hold_frames > PX68K_MAX_TAP_FRAMES ? "limit_exceeded" : "bad_argument",
        "frames must be between 1 and 3600");
        return 0;
    }
    len = strlen(text);

    for (i = 0; i < len; i++)
    {
        unsigned code;
        int shift;
        if (!char_to_retrok((unsigned char)text[i], &code, &shift))
        {
            /* 12.5: a character with no key is skipped and counted. A UTF-8
             * sequence counts as one character. */
            if (((unsigned char)text[i] & 0xC0) != 0x80)
                dropped++;
            continue;
        }
        /* Empirically required (verified by screenshot): pressing shift and
         * the base key in the *same* frame snapshot does not produce an
         * uppercase/shifted character - the guest's keyboard driver reads
         * the two key-down events as a sequence within the frame and sees
         * the base key before it has registered the shift. Holding shift
         * alone for a full frame first, then pressing the base key while
         * still holding shift, matches how a physical keyboard actually
         * presents this to guest software and is what works here. */
        if (shift)
        {
            px68k_frontend_set_key(RETROK_LSHIFT, 1);
            arcl_control_run_frames(l0->control, 1);
            frames_used += 1;
        }
        px68k_frontend_set_key(code, 1);
        arcl_control_run_frames(l0->control, hold_frames);
        frames_used += hold_frames;
        px68k_frontend_set_key(code, 0);
        if (shift)
            px68k_frontend_set_key(RETROK_LSHIFT, 0);
        arcl_control_run_frames(l0->control, 1); /* gap frame: guarantees a clean up-then-down for repeats */
        frames_used += 1;
        typed++;
    }

    used = (size_t)snprintf(result_json, result_size,
                            "{\"typed\":%zu,\"dropped\":%zu,\"chars_typed\":%zu,\"stop_reason\":\"frames\"",
                            typed, dropped, typed);
    arcl_control_append_status(l0->control, result_json, result_size, used, frames_used);
    return 1;
}

static int set_mouse_button(const char *button, int pressed)
{
    if (strcmp(button, "left") == 0)
        px68k_frontend_set_mouse_left(pressed);
    else if (strcmp(button, "right") == 0)
        px68k_frontend_set_mouse_right(pressed);
    else
        return 0;
    return 1;
}

static int handle_mouse(arcl_l0_t *l0, const char *request_json,
                         char *result_json, size_t result_size,
                         char *error_message, size_t error_size)
{
    char action[16];
    size_t used;

    if (!mcp_json_get_string_any(request_json, "action", action, sizeof(action)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required string field 'action' (move/press/release/tap)");
        return 0;
    }

    if (strcmp(action, "move") == 0)
    {
        long dx = 0, dy = 0;
        if (!optional_long(request_json, "dx", &dx) || !optional_long(request_json, "dy", &dy) ||
            dx < -32768 || dx > 32767 || dy < -32768 || dy > 32767)
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument", "dx and dy must be integers in -32768..32767");
            return 0;
        }
        px68k_frontend_move_mouse((int)dx, (int)dy);
        used = (size_t)snprintf(result_json, result_size, "{\"action\":\"move\",\"dx\":%ld,\"dy\":%ld", dx, dy);
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
    if (strcmp(action, "press") == 0 || strcmp(action, "release") == 0 || strcmp(action, "tap") == 0)
    {
        char button[16];
        long frames = 1;
        if (!mcp_json_get_string_any(request_json, "button", button, sizeof(button)))
            snprintf(button, sizeof(button), "left");
        {
            char lower[16];
            lower_copy(button, lower, sizeof(lower));
            snprintf(button, sizeof(button), "%s", lower);
        }
        if (strcmp(button, "left") != 0 && strcmp(button, "right") != 0)
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument", "button must be left or right");
            return 0;
        }
        if (strcmp(action, "tap") == 0)
        {
            if (!optional_long(request_json, "frames", &frames) || frames < 1 || frames > PX68K_MAX_TAP_FRAMES)
            {
                mcp_json_set_error_code(error_message, error_size, frames > PX68K_MAX_TAP_FRAMES ? "limit_exceeded" : "bad_argument",
                "frames must be between 1 and 3600");
                return 0;
            }
            set_mouse_button(button, 1);
            arcl_control_run_frames(l0->control, frames);
            set_mouse_button(button, 0);
            used = (size_t)snprintf(result_json, result_size, "{\"action\":\"tap\",\"button\":\"%s\",\"stop_reason\":\"frames\"", button);
            arcl_control_append_status(l0->control, result_json, result_size, used, frames);
            return 1;
        }
        set_mouse_button(button, strcmp(action, "press") == 0);
        used = (size_t)snprintf(result_json, result_size, "{\"action\":\"%s\",\"button\":\"%s\"", action, button);
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
    mcp_json_set_error_code(error_message, error_size, "bad_argument", "action must be move, press, release, or tap");
    return 0;
}

static int handle_joypad(arcl_l0_t *l0, const char *request_json,
                          char *result_json, size_t result_size,
                          char *error_message, size_t error_size)
{
    char button_name[16];
    char action[16];
    long port = 0;
    long frames = 1;
    const joypad_entry_t *entry;
    size_t used;

    if (!mcp_json_get_string_any(request_json, "button", button_name, sizeof(button_name)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required string field 'button'");
        return 0;
    }
    if (!mcp_json_get_string_any(request_json, "action", action, sizeof(action)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required string field 'action' (press/release/tap)");
        return 0;
    }
    if (!optional_long(request_json, "port", &port) || (port != 0 && port != 1))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "port must be 0 or 1 (0-based)");
        return 0;
    }
    if (!lookup_joypad(button_name, &entry))
    {
        char msg[160];
        snprintf(msg, sizeof(msg), "no joypad button named '%s' (up down left right a b x y l r l2 r2 l3 r3 start select)", button_name);
        mcp_json_set_error_code(error_message, error_size, "unknown_key", msg);
        return 0;
    }

    if (strcmp(action, "press") == 0 || strcmp(action, "release") == 0)
    {
        px68k_frontend_set_joypad((unsigned)port, entry->id, strcmp(action, "press") == 0);
        used = (size_t)snprintf(result_json, result_size, "{\"port\":%ld,\"button\":\"%s\",\"action\":\"%s\"",
                                port, entry->name, action);
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
    if (strcmp(action, "tap") == 0)
    {
        if (!optional_long(request_json, "frames", &frames) || frames < 1 || frames > PX68K_MAX_TAP_FRAMES)
        {
            mcp_json_set_error_code(error_message, error_size, frames > PX68K_MAX_TAP_FRAMES ? "limit_exceeded" : "bad_argument",
            "frames must be between 1 and 3600");
            return 0;
        }
        px68k_frontend_set_joypad((unsigned)port, entry->id, 1);
        arcl_control_run_frames(l0->control, frames);
        px68k_frontend_set_joypad((unsigned)port, entry->id, 0);
        used = (size_t)snprintf(result_json, result_size,
                                "{\"port\":%ld,\"button\":\"%s\",\"action\":\"tap\",\"stop_reason\":\"frames\"",
                                port, entry->name);
        arcl_control_append_status(l0->control, result_json, result_size, used, frames);
        return 1;
    }
    mcp_json_set_error_code(error_message, error_size, "bad_argument", "action must be press, release, or tap");
    return 0;
}

static int handle_input_state(arcl_l0_t *l0, char *result_json, size_t result_size)
{
    size_t used = 0;
    size_t i;
    int first;
    int left, right, pending_dx, pending_dy;

    mcp_json_appendf(result_json, result_size, &used, "{\"keys\":[");
    first = 1;
    for (i = 0; i < sizeof(KEY_TABLE) / sizeof(KEY_TABLE[0]); i++)
    {
        if (KEY_TABLE[i].canonical && px68k_frontend_is_key_pressed(KEY_TABLE[i].code))
        {
            mcp_json_appendf(result_json, result_size, &used, "%s\"%s\"", first ? "" : ",", KEY_TABLE[i].name);
            first = 0;
        }
    }
    mcp_json_appendf(result_json, result_size, &used, "],\"joypad\":[");
    for (int port = 0; port < 2; port++)
    {
        mcp_json_appendf(result_json, result_size, &used, "%s{\"port\":%d,\"buttons\":[", port ? "," : "", port);
        first = 1;
        for (i = 0; i < sizeof(JOYPAD_TABLE) / sizeof(JOYPAD_TABLE[0]); i++)
        {
            if (px68k_frontend_get_joypad((unsigned)port, JOYPAD_TABLE[i].id))
            {
                mcp_json_appendf(result_json, result_size, &used, "%s\"%s\"", first ? "" : ",", JOYPAD_TABLE[i].name);
                first = 0;
            }
        }
        mcp_json_appendf(result_json, result_size, &used, "]}");
    }
    px68k_frontend_get_mouse_state(&left, &right, &pending_dx, &pending_dy);
    mcp_json_appendf(result_json, result_size, &used,
        "],\"mouse\":{\"left\":%s,\"right\":%s,\"pending_dx\":%d,\"pending_dy\":%d}",
        left ? "true" : "false", right ? "true" : "false", pending_dx, pending_dy);

    arcl_control_append_status(l0->control, result_json, result_size, used, -1);
    return 1;
}

/* ---- arcl_input_macro (12.7) ------------------------------------------ */

typedef struct {
    char tool[64];
    char *args; /* malloc'd JSON object */
} macro_step_t;

/* Old step forms: {"op":"key", ...flat args} and {"tool":"arcl_key", ...flat
 * args}. The canonical form is {"tool":"arcl_key","args":{...}}. */
static int parse_step(const char *step_json, macro_step_t *step, char *error_message, size_t error_size)
{
    char name[48];
    step->args = NULL;
    if (mcp_json_value_type(step_json) != MCP_JSON_OBJECT)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "a step must be an object {\"tool\":..., \"args\":{...}}");
        return 0;
    }
    if (mcp_json_get_string_any(step_json, "tool", name, sizeof(name)))
        snprintf(step->tool, sizeof(step->tool), "%s", name);
    else if (mcp_json_get_string_any(step_json, "op", name, sizeof(name)))
        snprintf(step->tool, sizeof(step->tool), "arcl_%s", name);
    else
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "a step needs \"tool\" (a tool name) and \"args\"");
        return 0;
    }
    if (mcp_json_has_key(step_json, "args"))
    {
        const char *v = mcp_json_find(step_json, "args");
        if (mcp_json_value_type(v) != MCP_JSON_OBJECT)
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument", "a step's \"args\" must be an object");
            return 0;
        }
        step->args = mcp_json_dup_value(step_json, "args");
    }
    else
    {
        /* Flat form: the step object minus "tool"/"op" is the arguments. */
        const char *p = step_json;
        size_t cap = strlen(step_json) + 3, used = 0;
        const char *cursor;
        step->args = (char *)malloc(cap);
        if (step->args)
        {
            mcp_json_appendf(step->args, cap, &used, "{");
            cursor = strchr(p, '{') + 1;
            for (;;)
            {
                const char *key_start, *key_end, *val, *val_end;
                while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r' || *cursor == ',')
                    cursor++;
                if (*cursor != '"')
                    break;
                key_start = cursor;
                key_end = mcp_json_skip_value(key_start);
                if (!key_end)
                    break;
                val = key_end;
                while (*val == ' ' || *val == ':' || *val == '\t' || *val == '\n' || *val == '\r')
                    val++;
                val_end = mcp_json_skip_value(val);
                if (!val_end)
                    break;
                if (!((key_end - key_start == 6 && strncmp(key_start, "\"tool\"", 6) == 0) ||
                      (key_end - key_start == 4 && strncmp(key_start, "\"op\"", 4) == 0)))
                {
                    if (used > 1)
                        mcp_json_appendf(step->args, cap, &used, ",");
                    mcp_json_appendf(step->args, cap, &used, "%.*s:%.*s", (int)(key_end - key_start), key_start,
                                     (int)(val_end - val), val);
                }
                cursor = val_end;
            }
            mcp_json_appendf(step->args, cap, &used, "}");
        }
    }
    if (!step->args)
    {
        mcp_json_set_error_code(error_message, error_size, "internal", "out of memory");
        return 0;
    }
    return 1;
}

/* Frames a step will advance, for the macro's frame budget (checked before
 * anything runs). */
static long step_frames(const macro_step_t *step)
{
    long frames = 1;
    char action[16];
    if (strcmp(step->tool, "arcl_run") == 0)
    {
        mcp_json_get_long_any(step->args, "frames", &frames);
        return frames;
    }
    if (strcmp(step->tool, "arcl_type") == 0)
    {
        char text[PX68K_MAX_TYPE_CHARS + 1];
        long hold = 2;
        mcp_json_get_long_any(step->args, "frames", &hold);
        if (!mcp_json_get_string_any(step->args, "text", text, sizeof(text)))
            return 0;
        return (long)strlen(text) * (hold + 2);
    }
    if ((strcmp(step->tool, "arcl_key") == 0 || strcmp(step->tool, "arcl_joypad") == 0 ||
         strcmp(step->tool, "arcl_mouse") == 0) &&
        mcp_json_get_string_any(step->args, "action", action, sizeof(action)) && strcmp(action, "tap") == 0)
    {
        mcp_json_get_long_any(step->args, "frames", &frames);
        return frames;
    }
    return 0;
}

static int handle_macro(arcl_l0_t *l0, const char *request_json,
                         char *result_json, size_t result_size,
                         char *error_message, size_t error_size)
{
    macro_step_t steps[PX68K_MAX_MACRO_STEPS];
    size_t step_count = 0;
    const char *cursor = mcp_json_find(request_json, "steps");
    const char *elem;
    size_t elem_len;
    int r;
    long budget = 0;
    size_t i;
    size_t used = 0;
    unsigned long long frame_before, frame_after;
    char step_error[1024];
    long failed_step = -1;
    size_t completed = 0;
    char *sub_result = NULL;
    int ok = 1;

    if (!cursor || mcp_json_value_type(cursor) != MCP_JSON_ARRAY)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required array field 'steps'");
        return 0;
    }
    if (!l0->step_call || !l0->step_check)
    {
        mcp_json_set_error_code(error_message, error_size, "unsupported", "macros are not available in this mode");
        return 0;
    }

    /* Validate every step before running any (12.7): structure, tool,
     * argument types, step count and the frame budget. */
    step_error[0] = '\0';
    while ((r = mcp_json_array_next(&cursor, &elem, &elem_len)) == 1)
    {
        char *one;
        if (step_count >= PX68K_MAX_MACRO_STEPS)
        {
            failed_step = (long)step_count;
            mcp_json_set_error_code(step_error, sizeof(step_error), "limit_exceeded", "too many steps; at most 16 per arcl_input_macro call");
            break;
        }
        one = (char *)malloc(elem_len + 1);
        if (!one)
        {
            failed_step = (long)step_count;
            mcp_json_set_error_code(step_error, sizeof(step_error), "internal", "out of memory");
            break;
        }
        memcpy(one, elem, elem_len);
        one[elem_len] = '\0';
        if (!parse_step(one, &steps[step_count], step_error, sizeof(step_error)))
        {
            free(one);
            failed_step = (long)step_count;
            break;
        }
        free(one);
        step_count++;
        if (!l0->step_check(l0->step_userdata, steps[step_count - 1].tool, steps[step_count - 1].args,
                            step_error, sizeof(step_error)))
        {
            failed_step = (long)step_count - 1;
            break;
        }
        budget += step_frames(&steps[step_count - 1]);
        if (budget > PX68K_MAX_MACRO_TOTAL_FRAMES)
        {
            failed_step = (long)step_count - 1;
            mcp_json_set_error_code(step_error, sizeof(step_error), "limit_exceeded",
                "the steps would advance more than 10000 frames in total");
            break;
        }
    }
    if (r < 0 && failed_step < 0)
    {
        failed_step = (long)step_count;
        mcp_json_set_error_code(step_error, sizeof(step_error), "bad_argument", "malformed steps array");
    }

    frame_before = current_frame(l0);
    mcp_json_appendf(result_json, result_size, &used, "{\"results\":[");
    if (failed_step < 0)
    {
        sub_result = (char *)malloc(PX68K_MACRO_STEP_RESULT_MAX);
        if (!sub_result)
        {
            failed_step = 0;
            mcp_json_set_error_code(step_error, sizeof(step_error), "internal", "out of memory");
        }
    }
    if (failed_step < 0)
    {
        for (i = 0; i < step_count; i++)
        {
            char sub_error[1024];
            sub_error[0] = '\0';
            sub_result[0] = '\0';
            if (!l0->step_call(steps[i].tool, steps[i].args, l0->step_userdata,
                               sub_result, PX68K_MACRO_STEP_RESULT_MAX, sub_error, sizeof(sub_error)))
            {
                failed_step = (long)i;
                snprintf(step_error, sizeof(step_error), "%s", sub_error[0] ? sub_error : "internal: step failed");
                break;
            }
            if (!mcp_json_validate(sub_result))
            {
                failed_step = (long)i;
                mcp_json_set_error_code(step_error, sizeof(step_error), "internal", "a step produced an invalid reply");
                break;
            }
            mcp_json_appendf(result_json, result_size, &used, "%s%s", completed ? "," : "", sub_result);
            completed++;
        }
    }
    free(sub_result);
    for (i = 0; i < step_count; i++)
        free(steps[i].args);

    frame_after = current_frame(l0);
    mcp_json_appendf(result_json, result_size, &used, "],\"steps_completed\":%zu,\"frames_used\":%llu",
                     completed, frame_after - frame_before);
    if (failed_step >= 0)
    {
        char code[32];
        const char *msg = mcp_json_split_error(step_error, code, sizeof(code), "bad_argument");
        char *quoted = mcp_json_quote_alloc(msg);
        mcp_json_appendf(result_json, result_size, &used,
                         ",\"failed_step\":%ld,\"error\":{\"code\":\"%s\",\"message\":%s}",
                         failed_step, code, quoted ? quoted : "\"\"");
        free(quoted);
        mcp_json_set_error_code(error_message, error_size, code, msg);
        ok = 0;
    }
    if (used >= result_size)
    {
        /* Should not happen with the sizes above; never emit truncated JSON. */
        result_json[0] = '\0';
        mcp_json_set_error_code(error_message, error_size, "limit_exceeded", "the macro's reply is too large");
        return 0;
    }
    arcl_control_append_status(l0->control, result_json, result_size, used, -1);
    return ok;
}

/* ---- arcl_audio_record (12.8) ----------------------------------------- */

typedef struct {
    long peak;
    double rms;
    int silent;
    long long first_sound; /* sample frame index, -1 when silent */
} audio_stats_t;

static void audio_stats(const int16_t *data, size_t frames, audio_stats_t *st)
{
    size_t i;
    double sum_sq = 0.0;
    st->peak = 0;
    st->first_sound = -1;
    for (i = 0; i < frames * 2; i++)
    {
        long v = data ? data[i] : 0;
        long a = v < 0 ? -v : v;
        if (a > st->peak) st->peak = a;
        if (st->first_sound < 0 && a >= PX68K_AUDIO_SILENCE_PEAK)
            st->first_sound = (long long)(i / 2);
        sum_sq += (double)v * (double)v;
    }
    st->rms = frames > 0 ? sqrt(sum_sq / (double)(frames * 2)) : 0.0;
    st->silent = st->peak < PX68K_AUDIO_SILENCE_PEAK;
}

/* Writes the WAV to `path` (already resolved) and/or attaches it as an MCP
 * audio block. */
static int audio_outputs(const int16_t *data, size_t frames, const char *path, int want_inline,
                         char *error_message, size_t error_size)
{
    uint8_t *wav_data = NULL;
    size_t wav_size = 0;
    if (!path && !want_inline)
        return 1;
    if (!data || frames == 0 ||
        !px68k_encode_wav_s16_stereo(data, frames, PX68K_AUDIO_SAMPLE_RATE, &wav_data, &wav_size))
    {
        if (!path)
            return 1; /* nothing recorded: no audio block */
        mcp_json_set_error_code(error_message, error_size, "internal", "failed to encode WAV (nothing recorded?)");
        return 0;
    }
    if (path)
    {
        FILE *fp = fopen(path, "wb");
        if (!fp || fwrite(wav_data, 1, wav_size, fp) != wav_size)
        {
            if (fp) fclose(fp);
            free(wav_data);
            mcp_json_set_error_code(error_message, error_size, "internal", "failed to write WAV to path");
            return 0;
        }
        fclose(fp);
    }
    if (want_inline)
    {
        size_t b64_needed = px68k_base64_encoded_size(wav_size);
        char *b64 = (char *)malloc(b64_needed);
        if (!b64 || !px68k_base64_encode(wav_data, wav_size, b64, b64_needed) ||
            !mcp_server_attach_content("audio", "audio/wav", b64))
        {
            free(b64);
            free(wav_data);
            mcp_json_set_error_code(error_message, error_size, "internal", "out of memory for the audio block");
            return 0;
        }
        free(b64);
    }
    free(wav_data);
    return 1;
}

static int handle_audio_record(arcl_l0_t *l0, const char *request_json,
                                char *result_json, size_t result_size,
                                char *error_message, size_t error_size)
{
    char action[16];
    size_t used = 0;
    char requested_path[1024];
    char path[1100];
    int have_path = mcp_json_get_string_any(request_json, "path", requested_path, sizeof(requested_path));
    int want_inline = 0;
    int have_action = mcp_json_get_string_any(request_json, "action", action, sizeof(action));
    int have_frames = mcp_json_has_key(request_json, "frames");

    mcp_json_get_bool_any(request_json, "inline", &want_inline);
    if (have_action && have_frames)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "give frames (record while advancing) or the old action, not both");
        return 0;
    }
    if (!have_action && !have_frames)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required integer field 'frames'");
        return 0;
    }
    if (have_path && (have_frames || strcmp(action, "stop") == 0) &&
        !arcl_paths_resolve(requested_path, 1, 0, path, sizeof(path), error_message, error_size))
        return 0;

    if (have_frames)
    {
        long frames = 0;
        int16_t *data = NULL;
        size_t sample_frames = 0;
        int truncated = 0;
        audio_stats_t st;
        if (!mcp_json_get_long_any(request_json, "frames", &frames) || frames < 1 || frames > PX68K_AUDIO_MAX_FRAMES)
        {
            mcp_json_set_error_code(error_message, error_size, frames > PX68K_AUDIO_MAX_FRAMES ? "limit_exceeded" : "bad_argument",
            "frames must be between 1 and 3300 (60 seconds of audio)");
            return 0;
        }
        px68k_frontend_audio_capture_start();
        arcl_control_run_frames(l0->control, frames);
        px68k_frontend_audio_capture_stop(&data, &sample_frames, &truncated);
        audio_stats(data, sample_frames, &st);
        if (!audio_outputs(data, sample_frames, have_path ? path : NULL, want_inline, error_message, error_size))
        {
            free(data);
            return 0;
        }
        free(data);
        mcp_json_appendf(result_json, result_size, &used,
            "{\"stop_reason\":\"frames\",\"peak\":%ld,\"rms\":%.2f,\"silent\":%s,", st.peak, st.rms, st.silent ? "true" : "false");
        if (st.first_sound >= 0)
            mcp_json_appendf(result_json, result_size, &used, "\"first_sound_sample\":%lld,", st.first_sound);
        else
            mcp_json_appendf(result_json, result_size, &used, "\"first_sound_sample\":null,");
        mcp_json_appendf(result_json, result_size, &used, "\"rate\":%d,\"channels\":2,\"samples\":%zu,\"truncated\":%s",
                         PX68K_AUDIO_SAMPLE_RATE, sample_frames, truncated ? "true" : "false");
        if (have_path)
        {
            char *quoted_path = mcp_json_quote_alloc(path);
            mcp_json_appendf(result_json, result_size, &used, ",\"path\":%s", quoted_path ? quoted_path : "\"\"");
            free(quoted_path);
        }
        arcl_control_append_status(l0->control, result_json, result_size, used, frames);
        return 1;
    }

    /* Deprecated start/stop/status form (does not advance the machine). */
    if (strcmp(action, "start") == 0)
    {
        px68k_frontend_audio_capture_start();
        used = (size_t)snprintf(result_json, result_size,
                                 "{\"action\":\"start\",\"rate\":%d,\"cap_seconds\":%d",
                                 PX68K_AUDIO_SAMPLE_RATE, PX68K_AUDIO_CAP_SECONDS);
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
    if (strcmp(action, "status") == 0)
    {
        int active, truncated;
        size_t frames;
        px68k_frontend_audio_capture_status(&active, &frames, &truncated);
        used = (size_t)snprintf(result_json, result_size,
            "{\"action\":\"status\",\"active\":%s,\"samples\":%zu,\"seconds\":%.3f,\"truncated\":%s",
            active ? "true" : "false", frames, (double)frames / PX68K_AUDIO_SAMPLE_RATE,
            truncated ? "true" : "false");
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }
    if (strcmp(action, "stop") == 0)
    {
        int16_t *data = NULL;
        size_t frames = 0;
        int truncated = 0;
        audio_stats_t st;
        px68k_frontend_audio_capture_stop(&data, &frames, &truncated);
        audio_stats(data, frames, &st);
        if (!audio_outputs(data, frames, have_path ? path : NULL, want_inline, error_message, error_size))
        {
            free(data);
            return 0;
        }
        free(data);
        mcp_json_appendf(result_json, result_size, &used,
            "{\"action\":\"stop\",\"samples\":%zu,\"seconds\":%.3f,\"truncated\":%s,\"rate\":%d,"
            "\"peak\":%ld,\"rms\":%.2f,\"silent\":%s",
            frames, (double)frames / PX68K_AUDIO_SAMPLE_RATE, truncated ? "true" : "false",
            PX68K_AUDIO_SAMPLE_RATE, st.peak, st.rms, st.silent ? "true" : "false");
        if (st.first_sound >= 0)
            mcp_json_appendf(result_json, result_size, &used, ",\"first_sound_sample\":%lld", st.first_sound);
        else
            mcp_json_appendf(result_json, result_size, &used, ",\"first_sound_sample\":null");
        if (have_path)
        {
            char *quoted_path = mcp_json_quote_alloc(path);
            mcp_json_appendf(result_json, result_size, &used, ",\"path\":%s", quoted_path ? quoted_path : "\"\"");
            free(quoted_path);
        }
        arcl_control_append_status(l0->control, result_json, result_size, used, -1);
        return 1;
    }

    mcp_json_set_error_code(error_message, error_size, "bad_argument", "action must be start, stop, or status");
    return 0;
}

int arcl_l0_call(const char *name, const char *request_json, void *userdata,
                  char *result_json, size_t result_size,
                  char *error_message, size_t error_size)
{
    arcl_l0_t *l0 = (arcl_l0_t *)userdata;
    if (!l0 || !name || !result_json || !error_message)
        return 0;
    error_message[0] = '\0';

    if (strcmp(name, "arcl_screenshot") == 0)
        return handle_screenshot(l0, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_key") == 0)
        return handle_key(l0, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_clear_input") == 0)
        return handle_clear_input(l0, result_json, result_size);
    if (strcmp(name, "arcl_type") == 0)
        return handle_type(l0, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_mouse") == 0)
        return handle_mouse(l0, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_joypad") == 0)
        return handle_joypad(l0, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_input_state") == 0)
        return handle_input_state(l0, result_json, result_size);
    if (strcmp(name, "arcl_input_macro") == 0)
        return handle_macro(l0, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_audio_record") == 0)
        return handle_audio_record(l0, request_json, result_json, result_size, error_message, error_size);

    mcp_json_set_error_code(error_message, error_size, "unsupported", "unknown L0 tool");
    return 0;
}
