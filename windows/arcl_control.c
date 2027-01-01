#include "arcl_control.h"

#include "arcl_paths.h"
#include "arcl_watchpoint.h"
#include "frontend_core.h"
#include "mcp_json.h"
#include "mcp_server.h" /* MCP_LAYER_* */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#define ARCL_MAX_RUN_FRAMES 36000
#define ARCL_REWIND_MAX_DEPTH 8
#define ARCL_REWIND_MIN_INTERVAL 10

/* Save-state file (arcl_save_state / arcl_load_state, 12.9): an 8-byte
 * magic, a format version, the ARCL frame counter and the core's
 * retro_serialize blob. Little-endian. The picture on screen may follow
 * (magic, width, height, packed RGB565), and then the input that was held
 * (magic, key count, the keys, the two joypads, the mouse, and the same as
 * the core saw it last: px68k_core_input_t); files without
 * them still load. */
#define ARCL_STATE_MAGIC "ARCLX68S"
#define ARCL_STATE_VERSION 1u
#define ARCL_STATE_HEADER_BYTES 32u
#define ARCL_STATE_PICTURE_MAGIC "PICT"
#define ARCL_STATE_PICTURE_HEADER_BYTES 12u
#define ARCL_STATE_HELD_MAGIC "HELD"
#define ARCL_STATE_HELD_BYTES (8u + PX68K_HELD_KEY_COUNT + 32u + 2u + 8u + PX68K_CORE_KEY_COUNT + 2u + 12u)

/* arcl_rewind (L4, x68k_mcp.md 6.5/Phase4): a small fixed-depth ring of
 * full-state snapshots, auto-captured every `interval` frames by
 * advance_frame() below - the single place every frame-advancing tool in
 * this file (arcl_run, arcl_control_run_frames, resume_worker) already
 * funnels through, so enabling rewind covers all of them uniformly rather
 * than requiring three separate hooks. */
typedef struct {
    unsigned char *data;
    size_t size;
    unsigned long long frame;
    px68k_held_input_t held;
} arcl_rewind_slot_t;

struct arcl_control {
    CRITICAL_SECTION lock;
    HANDLE resume_thread;
    int resuming;
    unsigned long long frame;
    arcl_control_info_t info;
    arcl_console_match_fn console_match;
    void *console_match_userdata;

    arcl_frame_hint_fn frame_hint_fn;
    void *frame_hint_userdata;

    int rewind_enabled;
    long rewind_interval;
    arcl_rewind_slot_t rewind_ring[ARCL_REWIND_MAX_DEPTH];
    int rewind_count;  /* how many ring slots are populated (<= depth) */
    int rewind_next;   /* next ring slot to write (wraps) */

    ULONGLONG speed_start_tick;
    unsigned long long speed_start_frame;
    /* arcl_speed's "just-ended" case (x68k_mcp.md/tool description): captured
     * by pause_and_join() below whenever a resume session actually stops,
     * so arcl_control_get_speed() can keep reporting it after `resuming`
     * goes back to 0 instead of collapsing to the same all-zero response as
     * "never resumed at all". */
    int have_last_speed;
    double last_speed_fps;
    double last_speed_percent;

    /* 12.3: a breakpoint/watchpoint hit while free running (arcl_resume)
     * stops the machine like a debugger. The hit is kept here and reported
     * as `break` by arcl_status and arcl_pause until the machine is next
     * advanced, reset or loaded. */
    int have_stop_break;
    arcl_watch_hit_t stop_break;
};

/* Appends `,"break":{...}` (12.10 shape) for *hit. */
static void append_break_json(char *out, size_t out_size, size_t *used, const arcl_watch_hit_t *hit)
{
    static const char *const type_names[4] = { "exec", "read", "write", "access" };
    char description[200];
    if (hit->type == ARCL_WATCH_EXEC)
        snprintf(description, sizeof(description),
                 "execution reached 0x%06x (exec breakpoint %d; seen at the next bus access, frame-granular stop)",
                 (unsigned)hit->address, hit->id);
    else
        snprintf(description, sizeof(description),
                 "%s of 0x%02x (1 byte) %s 0x%06x by the instruction at 0x%06x (watchpoint %d)",
                 hit->is_write ? "write" : "read", (unsigned)hit->value, hit->is_write ? "to" : "from",
                 (unsigned)hit->address, (unsigned)hit->pc, hit->id);
    mcp_json_appendf(out, out_size, used,
        ",\"break\":{\"id\":%d,\"type\":\"%s\",\"pc\":\"0x%06x\",\"address\":\"0x%06x\",\"size\":%u,"
        "\"value\":\"0x%02x\",\"is_write\":%s,\"description\":\"%s\"}",
        hit->id, type_names[hit->type & 3], (unsigned)hit->pc, (unsigned)hit->address, (unsigned)hit->size,
        (unsigned)hit->value, hit->is_write ? "true" : "false", description);
}

/* Lock held. Records the real-time speed of the resume session that is
 * ending now, while speed_start_tick/_frame still describe it -
 * arcl_control_get_speed() has no other way to recover it once `resuming`
 * flips back to 0. */
static void snapshot_speed_locked(arcl_control_t *control)
{
    ULONGLONG now = GetTickCount64();
    double elapsed = (double)(now - control->speed_start_tick) / 1000.0;
    unsigned long long frames = control->frame - control->speed_start_frame;
    double nominal = px68k_frontend_get_fps();
    control->last_speed_fps = elapsed > 0.05 ? (double)frames / elapsed : 0.0;
    control->last_speed_percent = nominal > 0.0 ? control->last_speed_fps / nominal * 100.0 : 0.0;
    control->have_last_speed = 1;
}

/* Writes the 12.2 common fields (no braces) at out. Lock held. */
static int write_common_locked(arcl_control_t *control, char *out, size_t out_size)
{
    return snprintf(out, out_size, "\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s",
                    control->frame, control->resuming ? "running" : "paused",
                    control->resuming ? "true" : "false");
}

static void write_state(arcl_control_t *control, char *out, size_t out_size, long frames_used)
{
    size_t used = 0;
    mcp_json_appendf(out, out_size, &used, "{");
    if (used < out_size)
    {
        int n = write_common_locked(control, out + used, out_size - used);
        if (n > 0)
            used = (size_t)n + used >= out_size ? out_size : used + (size_t)n;
    }
    if (frames_used >= 0)
        mcp_json_appendf(out, out_size, &used, ",\"frames_used\":%ld", frames_used);
    if (control->have_stop_break)
        append_break_json(out, out_size, &used, &control->stop_break);
    mcp_json_appendf(out, out_size, &used, "}");
}

/* Must be called with control->lock held. Runs one frame, advances the
 * frame counter, and - if rewind is enabled - periodically snapshots into
 * the rewind ring (struct arcl_control above). This is the single place
 * every frame-advancing tool in this file (arcl_run, resume_worker,
 * arcl_control_run_frames) funnels through, so rewind capture and any
 * future per-frame bookkeeping only needs to live here once. */
static void advance_frame(arcl_control_t *control)
{
    if (control->frame_hint_fn)
        control->frame_hint_fn(control->frame_hint_userdata, control->frame + 1);
    px68k_frontend_run_frame();
    control->frame++;

    if (control->rewind_enabled && (control->frame % (unsigned long long)control->rewind_interval) == 0)
    {
        size_t size = px68k_frontend_serialize_size();
        if (size > 0)
        {
            arcl_rewind_slot_t *slot = &control->rewind_ring[control->rewind_next];
            if (slot->size != size)
            {
                unsigned char *nd = (unsigned char *)realloc(slot->data, size);
                if (nd)
                {
                    slot->data = nd;
                    slot->size = size;
                }
            }
            if (slot->size == size && px68k_frontend_serialize(slot->data, slot->size))
            {
                slot->frame = control->frame;
                px68k_frontend_get_held(&slot->held);
                control->rewind_next = (control->rewind_next + 1) % ARCL_REWIND_MAX_DEPTH;
                if (control->rewind_count < ARCL_REWIND_MAX_DEPTH)
                    control->rewind_count++;
            }
        }
    }
}

static DWORD WINAPI resume_worker(LPVOID opaque)
{
    arcl_control_t *control = (arcl_control_t *)opaque;
    for (;;)
    {
        arcl_watch_hit_t hit;
        EnterCriticalSection(&control->lock);
        if (!control->resuming)
        {
            LeaveCriticalSection(&control->lock);
            break;
        }
        /* Only a hit made by the guest during this frame counts: a tool
         * call between frames (e.g. arcl_read_mem of a watched byte) may
         * have recorded one, and that must not stop the machine. */
        arcl_watchpoint_discard_hit();
        advance_frame(control);
        if (arcl_watchpoint_poll_hit(&hit))
        {
            /* 12.3: a hit while free running stops the machine like a
             * debugger (frame-granular: the frame that hit is completed). */
            control->stop_break = hit;
            control->have_stop_break = 1;
            snapshot_speed_locked(control);
            control->resuming = 0;
            LeaveCriticalSection(&control->lock);
            break;
        }
        LeaveCriticalSection(&control->lock);
        Sleep(1); /* Keep a control request responsive while running. */
    }
    return 0;
}

static void pause_and_join(arcl_control_t *control)
{
    HANDLE thread;
    EnterCriticalSection(&control->lock);
    if (control->resuming)
        snapshot_speed_locked(control);
    control->resuming = 0;
    thread = control->resume_thread;
    control->resume_thread = NULL;
    LeaveCriticalSection(&control->lock);
    if (thread)
    {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
}

int arcl_control_init(arcl_control_t **out_control)
{
    arcl_control_t *control;
    if (!out_control)
        return 0;
    control = (arcl_control_t *)calloc(1, sizeof(*control));
    if (!control)
        return 0;
    InitializeCriticalSection(&control->lock);
    *out_control = control;
    return 1;
}

void arcl_control_shutdown(arcl_control_t *control)
{
    int i;
    if (!control)
        return;
    pause_and_join(control);
    for (i = 0; i < ARCL_REWIND_MAX_DEPTH; i++)
        free(control->rewind_ring[i].data);
    DeleteCriticalSection(&control->lock);
    free(control);
}

void arcl_control_get_speed(arcl_control_t *control, double *out_fps, double *out_percent, int *out_running)
{
    EnterCriticalSection(&control->lock);
    if (control->resuming)
    {
        ULONGLONG now = GetTickCount64();
        double elapsed = (double)(now - control->speed_start_tick) / 1000.0;
        unsigned long long frames = control->frame - control->speed_start_frame;
        double fps = elapsed > 0.05 ? (double)frames / elapsed : 0.0;
        if (out_fps) *out_fps = fps;
        if (out_percent) *out_percent = px68k_frontend_get_fps() > 0.0 ? fps / px68k_frontend_get_fps() * 100.0 : 0.0;
        if (out_running) *out_running = 1;
    }
    else if (control->have_last_speed)
    {
        /* Just-ended session (paused after having been resumed at least
         * once) - the tool description promises this, not the same
         * all-zero response as "never resumed". */
        if (out_fps) *out_fps = control->last_speed_fps;
        if (out_percent) *out_percent = control->last_speed_percent;
        if (out_running) *out_running = 0;
    }
    else
    {
        if (out_fps) *out_fps = 0.0;
        if (out_percent) *out_percent = 0.0;
        if (out_running) *out_running = 0;
    }
    LeaveCriticalSection(&control->lock);
}

int arcl_control_rewind_call(arcl_control_t *control, const char *request_json,
                              char *result_json, size_t result_size,
                              char *error_message, size_t error_size)
{
    char action[16];
    size_t used;

    if (!mcp_json_get_string_any(request_json, "action", action, sizeof(action)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "missing required string field 'action' (enable/disable/status/rewind)");
        return 0;
    }

    if (strcmp(action, "enable") == 0)
    {
        long interval;
        if (!mcp_json_get_long_any(request_json, "interval", &interval))
            interval = 60;
        if (interval < ARCL_REWIND_MIN_INTERVAL || interval > ARCL_MAX_RUN_FRAMES)
        {
            mcp_json_set_error(error_message, error_size, "interval must be between 10 and 36000");
            return 0;
        }
        EnterCriticalSection(&control->lock);
        control->rewind_enabled = 1;
        control->rewind_interval = interval;
        control->rewind_count = 0;
        control->rewind_next = 0;
        used = (size_t)snprintf(result_json, result_size,
                                 "{\"action\":\"enable\",\"interval\":%ld,\"depth\":%d",
                                 interval, ARCL_REWIND_MAX_DEPTH);
        used += (size_t)snprintf(result_json + used, result_size - used,
                 ",\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s}",
                 control->frame, control->resuming ? "running" : "paused", control->resuming ? "true" : "false");
        LeaveCriticalSection(&control->lock);
        return 1;
    }

    if (strcmp(action, "disable") == 0)
    {
        int i;
        EnterCriticalSection(&control->lock);
        control->rewind_enabled = 0;
        for (i = 0; i < ARCL_REWIND_MAX_DEPTH; i++)
        {
            free(control->rewind_ring[i].data);
            control->rewind_ring[i].data = NULL;
            control->rewind_ring[i].size = 0;
        }
        control->rewind_count = 0;
        control->rewind_next = 0;
        used = (size_t)snprintf(result_json, result_size, "{\"action\":\"disable\"");
        used += (size_t)snprintf(result_json + used, result_size - used,
                 ",\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s}",
                 control->frame, control->resuming ? "running" : "paused", control->resuming ? "true" : "false");
        LeaveCriticalSection(&control->lock);
        return 1;
    }

    if (strcmp(action, "status") == 0)
    {
        size_t i, total = 0;
        EnterCriticalSection(&control->lock);
        for (i = 0; i < ARCL_REWIND_MAX_DEPTH; i++)
            total += control->rewind_ring[i].size;
        used = (size_t)snprintf(result_json, result_size,
            "{\"action\":\"status\",\"enabled\":%s,\"interval\":%ld,\"depth\":%d,\"entries\":%d,\"total_bytes\":%zu",
            control->rewind_enabled ? "true" : "false", control->rewind_interval,
            ARCL_REWIND_MAX_DEPTH, control->rewind_count, total);
        used += (size_t)snprintf(result_json + used, result_size - used,
                 ",\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s}",
                 control->frame, control->resuming ? "running" : "paused", control->resuming ? "true" : "false");
        LeaveCriticalSection(&control->lock);
        return 1;
    }

    if (strcmp(action, "rewind") == 0)
    {
        long steps;
        int idx;
        if (!mcp_json_get_long_any(request_json, "steps", &steps))
            steps = 1;
        pause_and_join(control);
        EnterCriticalSection(&control->lock);
        if (steps < 1 || steps > control->rewind_count)
        {
            LeaveCriticalSection(&control->lock);
            mcp_json_set_error_code(error_message, error_size, "not_found", "not enough rewind history for that many steps");
            return 0;
        }
        /* rewind_next is the slot the *next* capture will overwrite, i.e.
         * one past the most recent entry; walk back `steps` from there. */
        idx = (control->rewind_next - (int)steps + ARCL_REWIND_MAX_DEPTH) % ARCL_REWIND_MAX_DEPTH;
        if (!px68k_frontend_unserialize(control->rewind_ring[idx].data, control->rewind_ring[idx].size))
        {
            LeaveCriticalSection(&control->lock);
            mcp_json_set_error_code(error_message, error_size, "internal", "core failed to restore rewind snapshot");
            return 0;
        }
        px68k_frontend_set_held(&control->rewind_ring[idx].held);
        control->frame = control->rewind_ring[idx].frame;
        control->have_stop_break = 0;
        /* Restoring to an older point invalidates anything captured after
         * it (their `frame` values would otherwise be >= the one we just
         * restored to, which is nonsensical for a rewind history). */
        control->rewind_count -= (int)steps;
        control->rewind_next = idx;
        used = (size_t)snprintf(result_json, result_size, "{\"action\":\"rewind\",\"steps\":%ld", steps);
        used += (size_t)snprintf(result_json + used, result_size - used,
                 ",\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s}",
                 control->frame, control->resuming ? "running" : "paused", control->resuming ? "true" : "false");
        LeaveCriticalSection(&control->lock);
        return 1;
    }

    mcp_json_set_error(error_message, error_size, "action must be enable, disable, status, or rewind");
    return 0;
}

unsigned long long arcl_control_run_frames(arcl_control_t *control, long frames)
{
    unsigned long long result;
    pause_and_join(control);
    EnterCriticalSection(&control->lock);
    if (frames > 0)
        control->have_stop_break = 0; /* the machine moves on from the stop */
    for (long i = 0; i < frames; i++)
        advance_frame(control);
    result = control->frame;
    LeaveCriticalSection(&control->lock);
    return result;
}

void arcl_control_get_status(arcl_control_t *control, unsigned long long *frame, int *running)
{
    EnterCriticalSection(&control->lock);
    if (frame)
        *frame = control->frame;
    if (running)
        *running = control->resuming;
    LeaveCriticalSection(&control->lock);
}

void arcl_control_set_frame(arcl_control_t *control, unsigned long long frame)
{
    EnterCriticalSection(&control->lock);
    control->frame = frame;
    control->have_stop_break = 0; /* a restored state leaves the stop behind */
    LeaveCriticalSection(&control->lock);
}

void arcl_control_set_console_matcher(arcl_control_t *control, arcl_console_match_fn fn, void *userdata)
{
    control->console_match = fn;
    control->console_match_userdata = userdata;
}

void arcl_control_set_frame_hint_sink(arcl_control_t *control, arcl_frame_hint_fn fn, void *userdata)
{
    control->frame_hint_fn = fn;
    control->frame_hint_userdata = userdata;
}

void arcl_control_lock(arcl_control_t *control)
{
    EnterCriticalSection(&control->lock);
}

void arcl_control_unlock(arcl_control_t *control)
{
    LeaveCriticalSection(&control->lock);
}

void arcl_control_append_status(arcl_control_t *control, char *out, size_t out_size,
                                 size_t used, long frames_used)
{
    unsigned long long frame;
    int running;
    if (used > out_size)
        used = out_size; /* defensive: a caller's own `used` bookkeeping could
                           * have overshot via a truncated snprintf upstream;
                           * clamp rather than let out_size-used underflow
                           * into a huge size_t and hand snprintf a bogus
                           * bounds pair. */
    arcl_control_get_status(control, &frame, &running);
    if (frames_used >= 0)
        snprintf(out + used, out_size - used,
                 ",\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s,\"frames_used\":%ld}",
                 frame, running ? "running" : "paused", running ? "true" : "false", frames_used);
    else
        snprintf(out + used, out_size - used,
                 ",\"machine\":\"x68k\",\"frame\":%llu,\"state\":\"%s\",\"running\":%s}",
                 frame, running ? "running" : "paused", running ? "true" : "false");
}

void arcl_control_set_info(arcl_control_t *control, const arcl_control_info_t *info)
{
    if (control && info)
        control->info = *info;
}

unsigned arcl_control_layers(arcl_control_t *control)
{
    return control ? control->info.layers : 0;
}

void arcl_control_status_fields(void *userdata, char *machine, size_t machine_size,
                                unsigned long long *frame, int *running)
{
    arcl_control_t *control = (arcl_control_t *)userdata;
    if (machine && machine_size)
        snprintf(machine, machine_size, "x68k");
    if (control)
        arcl_control_get_status(control, frame, running);
}

/* ---- arcl_save_state / arcl_load_state (12.9) ------------------------- */

static void put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

static void put_u64(unsigned char *p, unsigned long long v)
{
    put_u32(p, (uint32_t)v);
    put_u32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t get_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static unsigned long long get_u64(const unsigned char *p)
{
    return (unsigned long long)get_u32(p) | ((unsigned long long)get_u32(p + 4) << 32);
}

/* Reads `slot` (a name, or an integer 0-9 taken as the name "0".."9") or
 * `path` from the arguments and gives the file to use. slot_out is "" when
 * a path was given. Neither given: slot "0" (the v0.5 default). */
static int resolve_state_target(const char *request_json, int for_write,
                                char *slot_out, size_t slot_size, char *file_out, size_t file_size,
                                char *error_message, size_t error_size)
{
    int have_slot = mcp_json_has_key(request_json, "slot");
    int have_path = mcp_json_has_key(request_json, "path");
    long slot_num;

    slot_out[0] = '\0';
    if (have_slot && have_path)
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "give either slot or path, not both");
        return 0;
    }
    if (have_path)
    {
        char path[1024];
        if (!mcp_json_get_string_any(request_json, "path", path, sizeof(path)))
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument", "path must be a string");
            return 0;
        }
        return arcl_paths_resolve(path, for_write, 0, file_out, file_size, error_message, error_size);
    }
    if (!have_slot)
        snprintf(slot_out, slot_size, "0");
    else if (mcp_json_get_long_any(request_json, "slot", &slot_num))
    {
        if (slot_num < 0 || slot_num > 9)
        {
            mcp_json_set_error_code(error_message, error_size, "bad_argument",
                "an integer slot must be 0-9 (it names the slot \"0\"..\"9\"); use a name for anything else");
            return 0;
        }
        snprintf(slot_out, slot_size, "%ld", slot_num);
    }
    else if (!mcp_json_get_string_any(request_json, "slot", slot_out, slot_size))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument",
            "slot must be a name of 1-64 characters from A-Z a-z 0-9 _ - (or an integer 0-9)");
        return 0;
    }
    return arcl_paths_slot_file(slot_out, for_write, file_out, file_size, error_message, error_size);
}

static void write_target_fields(char *out, size_t out_size, size_t *used, const char *slot, const char *file)
{
    char *quoted_file = mcp_json_quote_alloc(file);
    if (slot[0])
        mcp_json_appendf(out, out_size, used, "\"slot\":\"%s\",", slot);
    mcp_json_appendf(out, out_size, used, "\"path\":%s", quoted_file ? quoted_file : "\"\"");
    free(quoted_file);
}

/* No picture yet (nothing has run) is fine: the state is saved without one. */
static int write_state_picture(FILE *fp)
{
    unsigned char head[ARCL_STATE_PICTURE_HEADER_BYTES];
    px68k_frame_t frame = px68k_frontend_get_frame();
    size_t count = (size_t)frame.width * frame.height;
    uint16_t *pixels;
    int ok;

    if (!frame.valid || count == 0)
        return 1;
    pixels = (uint16_t *)malloc(count * sizeof(*pixels));
    if (!pixels)
        return 0;
    memcpy(head, ARCL_STATE_PICTURE_MAGIC, 4);
    put_u32(head + 4, frame.width);
    put_u32(head + 8, frame.height);
    ok = px68k_frontend_copy_frame_rect(0, 0, frame.width, frame.height, pixels) &&
         fwrite(head, 1, sizeof(head), fp) == sizeof(head) &&
         fwrite(pixels, sizeof(*pixels), count, fp) == count;
    free(pixels);
    return ok;
}

/* The picture after the state blob; NULL when the file has none. */
static uint16_t *read_state_picture(FILE *fp, unsigned *width, unsigned *height)
{
    unsigned char head[ARCL_STATE_PICTURE_HEADER_BYTES];
    uint16_t *pixels;
    size_t count;

    if (fread(head, 1, sizeof(head), fp) != sizeof(head) || memcmp(head, ARCL_STATE_PICTURE_MAGIC, 4) != 0)
        return NULL;
    *width = get_u32(head + 4);
    *height = get_u32(head + 8);
    if (!*width || !*height || *width > PX68K_FRAME_MAX_WIDTH || *height > PX68K_FRAME_MAX_HEIGHT)
        return NULL;
    count = (size_t)*width * *height;
    pixels = (uint16_t *)malloc(count * sizeof(*pixels));
    if (pixels && fread(pixels, sizeof(*pixels), count, fp) != count)
    {
        free(pixels);
        return NULL;
    }
    return pixels;
}

static int write_state_held(FILE *fp)
{
    unsigned char out[ARCL_STATE_HELD_BYTES];
    unsigned char *at = out + 8;
    px68k_held_input_t held;

    px68k_frontend_get_held(&held);
    memcpy(out, ARCL_STATE_HELD_MAGIC, 4);
    put_u32(out + 4, PX68K_HELD_KEY_COUNT);
    memcpy(at, held.keys, sizeof(held.keys));
    at += sizeof(held.keys);
    memcpy(at, held.joypad, sizeof(held.joypad));
    at += sizeof(held.joypad);
    *at++ = held.mouse_left;
    *at++ = held.mouse_right;
    put_u32(at, (unsigned)held.pending_dx);
    put_u32(at + 4, (unsigned)held.pending_dy);
    at += 8;
    memcpy(at, held.core.keys, sizeof(held.core.keys));
    at += sizeof(held.core.keys);
    *at++ = held.core.mouse_left;
    *at++ = held.core.mouse_right;
    put_u32(at, (unsigned)held.core.mouse_dx);
    put_u32(at + 4, (unsigned)held.core.mouse_dy);
    put_u32(at + 8, (unsigned)held.core.mouse_buttons);
    return fwrite(out, 1, sizeof(out), fp) == sizeof(out);
}

/* The held input at the file's position; 0 when the file has none. */
static int read_state_held(FILE *fp, px68k_held_input_t *held)
{
    unsigned char in[ARCL_STATE_HELD_BYTES];
    const unsigned char *at = in + 8;

    if (fread(in, 1, sizeof(in), fp) != sizeof(in) || memcmp(in, ARCL_STATE_HELD_MAGIC, 4) != 0 ||
        get_u32(in + 4) != PX68K_HELD_KEY_COUNT)
        return 0;
    memcpy(held->keys, at, sizeof(held->keys));
    at += sizeof(held->keys);
    memcpy(held->joypad, at, sizeof(held->joypad));
    at += sizeof(held->joypad);
    held->mouse_left = *at++;
    held->mouse_right = *at++;
    held->pending_dx = (int32_t)get_u32(at);
    held->pending_dy = (int32_t)get_u32(at + 4);
    at += 8;
    memcpy(held->core.keys, at, sizeof(held->core.keys));
    at += sizeof(held->core.keys);
    held->core.mouse_left = *at++;
    held->core.mouse_right = *at++;
    held->core.mouse_dx = (int32_t)get_u32(at);
    held->core.mouse_dy = (int32_t)get_u32(at + 4);
    held->core.mouse_buttons = (int32_t)get_u32(at + 8);
    return 1;
}

static int save_state_to_file(arcl_control_t *control, const char *request_json,
                              char *result_json, size_t result_size,
                              char *error_message, size_t error_size)
{
    char slot[80];
    char file[1100];
    char tmp[1110];
    size_t size;
    unsigned char *buf;
    FILE *fp;
    size_t used = 0;
    int ok;

    if (!resolve_state_target(request_json, 1, slot, sizeof(slot), file, sizeof(file), error_message, error_size))
        return 0;
    pause_and_join(control);
    EnterCriticalSection(&control->lock);
    size = px68k_frontend_serialize_size();
    buf = size ? (unsigned char *)malloc(ARCL_STATE_HEADER_BYTES + size) : NULL;
    if (!buf)
    {
        LeaveCriticalSection(&control->lock);
        mcp_json_set_error_code(error_message, error_size, "internal", "failed to allocate the save-state buffer");
        return 0;
    }
    memset(buf, 0, ARCL_STATE_HEADER_BYTES);
    memcpy(buf, ARCL_STATE_MAGIC, 8);
    put_u32(buf + 8, ARCL_STATE_VERSION);
    put_u64(buf + 16, control->frame);
    put_u64(buf + 24, (unsigned long long)size);
    if (!px68k_frontend_serialize(buf + ARCL_STATE_HEADER_BYTES, size))
    {
        LeaveCriticalSection(&control->lock);
        free(buf);
        mcp_json_set_error_code(error_message, error_size, "internal", "core failed to serialize state");
        return 0;
    }
    /* Write a temporary file first so a failed write never destroys the
     * previous state under the same name. */
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    fp = fopen(tmp, "wb");
    ok = fp && fwrite(buf, 1, ARCL_STATE_HEADER_BYTES + size, fp) == ARCL_STATE_HEADER_BYTES + size &&
         write_state_picture(fp) && write_state_held(fp);
    if (fp && fclose(fp) != 0)
        ok = 0;
    if (ok)
    {
        remove(file);
        ok = rename(tmp, file) == 0;
    }
    if (!ok)
    {
        remove(tmp);
        LeaveCriticalSection(&control->lock);
        free(buf);
        mcp_json_set_error_code(error_message, error_size, "internal", "failed to write the save-state file");
        return 0;
    }
    free(buf);
    mcp_json_appendf(result_json, result_size, &used, "{");
    write_target_fields(result_json, result_size, &used, slot, file);
    mcp_json_appendf(result_json, result_size, &used, ",\"bytes\":%zu,", size);
    if (used < result_size)
    {
        int n = write_common_locked(control, result_json + used, result_size - used);
        used = (n > 0 && used + (size_t)n < result_size) ? used + (size_t)n : result_size;
    }
    mcp_json_appendf(result_json, result_size, &used, "}");
    LeaveCriticalSection(&control->lock);
    return 1;
}

static int load_state_from_file(arcl_control_t *control, const char *request_json,
                                char *result_json, size_t result_size,
                                char *error_message, size_t error_size)
{
    char slot[80];
    char file[1100];
    unsigned char header[ARCL_STATE_HEADER_BYTES];
    unsigned long long frame, size;
    unsigned char *buf;
    uint16_t *picture;
    unsigned picture_width = 0, picture_height = 0;
    px68k_held_input_t held;
    int have_held;
    FILE *fp;
    size_t used = 0;

    if (!resolve_state_target(request_json, 0, slot, sizeof(slot), file, sizeof(file), error_message, error_size))
        return 0;
    fp = fopen(file, "rb");
    if (!fp)
    {
        char msg[1200];
        snprintf(msg, sizeof(msg), "no saved state %s%s%s", slot[0] ? "in slot \"" : "at ",
                 slot[0] ? slot : file, slot[0] ? "\"" : "");
        mcp_json_set_error_code(error_message, error_size, "not_found", msg);
        return 0;
    }
    if (fread(header, 1, sizeof(header), fp) != sizeof(header) || memcmp(header, ARCL_STATE_MAGIC, 8) != 0 ||
        get_u32(header + 8) != ARCL_STATE_VERSION)
    {
        fclose(fp);
        mcp_json_set_error_code(error_message, error_size, "bad_argument",
            "not a save-state file of this emulator (or of another format version)");
        return 0;
    }
    frame = get_u64(header + 16);
    size = get_u64(header + 24);
    if (size == 0 || size > (512ull << 20) || size != (unsigned long long)px68k_frontend_serialize_size())
    {
        fclose(fp);
        mcp_json_set_error_code(error_message, error_size, "bad_argument",
            "the save-state file does not match this build's state size (other version or settings)");
        return 0;
    }
    buf = (unsigned char *)malloc((size_t)size);
    if (!buf || fread(buf, 1, (size_t)size, fp) != (size_t)size)
    {
        fclose(fp);
        free(buf);
        mcp_json_set_error_code(error_message, error_size, buf ? "bad_argument" : "internal",
            buf ? "the save-state file is truncated" : "out of memory");
        return 0;
    }
    picture = read_state_picture(fp, &picture_width, &picture_height);
    have_held = (picture || fseek(fp, (long)(ARCL_STATE_HEADER_BYTES + size), SEEK_SET) == 0) &&
                read_state_held(fp, &held);
    fclose(fp);
    pause_and_join(control);
    EnterCriticalSection(&control->lock);
    if (!px68k_frontend_unserialize(buf, (size_t)size))
    {
        LeaveCriticalSection(&control->lock);
        free(buf);
        free(picture);
        mcp_json_set_error_code(error_message, error_size, "internal", "the core refused the saved state");
        return 0;
    }
    free(buf);
    px68k_frontend_restore_frame(picture, picture_width, picture_height);
    if (have_held)
        px68k_frontend_set_held(&held);
    free(picture);
    control->frame = frame;
    control->have_stop_break = 0;
    mcp_json_appendf(result_json, result_size, &used, "{");
    write_target_fields(result_json, result_size, &used, slot, file);
    mcp_json_appendf(result_json, result_size, &used, ",");
    if (used < result_size)
    {
        int n = write_common_locked(control, result_json + used, result_size - used);
        used = (n > 0 && used + (size_t)n < result_size) ? used + (size_t)n : result_size;
    }
    mcp_json_appendf(result_json, result_size, &used, "}");
    LeaveCriticalSection(&control->lock);
    return 1;
}

/* ---- arcl_status (12.11) ---------------------------------------------- */

static int write_status(arcl_control_t *control, char *out, size_t out_size)
{
    static const struct { unsigned bit; const char *name; } LAYERS[] = {
        { MCP_LAYER_L0, "l0" }, { MCP_LAYER_L1, "l1" }, { MCP_LAYER_L2, "l2" },
        { MCP_LAYER_L3, "l3" }, { MCP_LAYER_L4, "l4" }
    };
    px68k_frame_t fr = px68k_frontend_get_frame();
    double fps = px68k_frontend_get_fps();
    size_t used = 0, i;
    char *state_dir = mcp_json_quote_alloc(arcl_paths_state_dir());

    if (!(fps > 1.0 && fps < 240.0))
        fps = 55.46; /* X68000 31kHz mode, used until the core reports one */
    mcp_json_appendf(out, out_size, &used, "{\"arcl_spec\":\"0.6\",\"server\":{\"name\":\"%s\",\"version\":\"%s\"},",
                     control->info.server_name ? control->info.server_name : "px68k-arcl",
                     control->info.server_version ? control->info.server_version : "0");
    mcp_json_appendf(out, out_size, &used, "\"layers\":[\"control\"");
    for (i = 0; i < sizeof(LAYERS) / sizeof(LAYERS[0]); i++)
        if (control->info.layers & LAYERS[i].bit)
            mcp_json_appendf(out, out_size, &used, ",\"%s\"", LAYERS[i].name);
    mcp_json_appendf(out, out_size, &used, "],\"fps\":%.4f,\"screen\":{\"width\":%u,\"height\":%u},",
                     fps, fr.valid ? fr.width : 0u, fr.valid ? fr.height : 0u);
    mcp_json_appendf(out, out_size, &used, "\"features\":[\"named_states\",\"audio\",\"watchpoints\",\"rewind\",\"snapshots\"],");
    mcp_json_appendf(out, out_size, &used,
                     "\"config\":{\"cpu\":\"%s\",\"clock_mhz\":%d,\"ram_mb\":%d,\"ext_mem\":\"%s\",\"state_dir\":%s,\"allow_roots\":%d},",
                     control->info.cpu ? control->info.cpu : "68000",
                     control->info.clock_mhz ? control->info.clock_mhz : 10,
                     control->info.ram_mb ? control->info.ram_mb : 2,
                     control->info.ext_mem == 1 ? "ts6be16" : control->info.ext_mem == 2 ? "256mb" : "off",
                     state_dir ? state_dir : "\"\"", arcl_paths_allow_root_count());
    free(state_dir);
    EnterCriticalSection(&control->lock);
    if (used < out_size)
    {
        int n = write_common_locked(control, out + used, out_size - used);
        used = (n > 0 && used + (size_t)n < out_size) ? used + (size_t)n : out_size;
    }
    if (control->have_stop_break)
        append_break_json(out, out_size, &used, &control->stop_break);
    LeaveCriticalSection(&control->lock);
    mcp_json_appendf(out, out_size, &used, "}");
    return 1;
}

/* ---- arcl_run (12.3 / 12.10) ------------------------------------------ */

static int handle_run(arcl_control_t *control, const char *request_json,
                      char *result_json, size_t result_size,
                      char *error_message, size_t error_size)
{
    char text_match[128];
    int have_match;
    char matched_line[256];
    int until_break = 0;
    long frames;
    long i;
    const char *stop_reason = "frames";
    arcl_watch_hit_t hit;
    int baseline = 0;
    size_t used = 0;

    memset(&hit, 0, sizeof(hit));
    if (mcp_json_has_key(request_json, "text_match") &&
        !mcp_json_get_string_any(request_json, "text_match", text_match, sizeof(text_match)))
    {
        mcp_json_set_error_code(error_message, error_size, "bad_argument", "text_match must be a string of at most 127 bytes");
        return 0;
    }
    have_match = mcp_json_get_string_any(request_json, "text_match", text_match, sizeof(text_match)) && text_match[0];
    mcp_json_get_bool_any(request_json, "until_break", &until_break);
    if (!mcp_json_get_long_any(request_json, "frames", &frames))
        frames = 1;
    if (frames < 1 || frames > ARCL_MAX_RUN_FRAMES)
    {
        mcp_json_set_error_code(error_message, error_size, frames < 1 ? "bad_argument" : "limit_exceeded",
            "frames must be between 1 and 36000");
        return 0;
    }
    if (have_match && !(control->info.layers & MCP_LAYER_L1))
    {
        mcp_json_set_error_code(error_message, error_size, "layer_disabled", "text_match needs layer l1 (--mcp-layers)");
        return 0;
    }
    if (until_break && !(control->info.layers & MCP_LAYER_L2))
    {
        mcp_json_set_error_code(error_message, error_size, "layer_disabled", "until_break needs layer l2 (--mcp-layers)");
        return 0;
    }
    if (have_match && !control->console_match)
    {
        mcp_json_set_error_code(error_message, error_size, "unsupported", "no console decoder is available for text_match");
        return 0;
    }

    pause_and_join(control);
    EnterCriticalSection(&control->lock);
    matched_line[0] = '\0';
    /* 12.3: a hit recorded before this call (by a run without until_break,
     * by arcl_resume, or by arcl_read_mem of a watched byte) must not stop
     * this run. */
    arcl_watchpoint_discard_hit();
    control->have_stop_break = 0;
    if (have_match)
    {
        char ignored[8];
        baseline = control->console_match(control->console_match_userdata, text_match, ignored, sizeof(ignored));
    }
    for (i = 0; i < frames; i++)
    {
        advance_frame(control);
        if (arcl_watchpoint_poll_hit(&hit))
        {
            if (until_break)
            {
                i++; /* this frame counts toward frames_used */
                stop_reason = "breakpoint";
                break;
            }
            /* recorded but not asked to stop on (12.3): drop it */
        }
        if (have_match)
        {
            int count = control->console_match(control->console_match_userdata, text_match,
                                               matched_line, sizeof(matched_line));
            if (count > baseline)
            {
                i++;
                stop_reason = "text_match";
                break;
            }
            if (count < baseline)
                baseline = count; /* text scrolled away: a later reappearance is new */
        }
    }

    mcp_json_appendf(result_json, result_size, &used, "{\"frames_used\":%ld,\"stop_reason\":\"%s\"", i, stop_reason);
    if (strcmp(stop_reason, "text_match") == 0)
    {
        char *quoted_line = mcp_json_quote_alloc(matched_line);
        mcp_json_appendf(result_json, result_size, &used, ",\"matched_line\":%s", quoted_line ? quoted_line : "\"\"");
        free(quoted_line);
    }
    else if (strcmp(stop_reason, "breakpoint") == 0)
        append_break_json(result_json, result_size, &used, &hit);
    mcp_json_appendf(result_json, result_size, &used, ",");
    if (used < result_size)
    {
        int n = write_common_locked(control, result_json + used, result_size - used);
        used = (n > 0 && used + (size_t)n < result_size) ? used + (size_t)n : result_size;
    }
    mcp_json_appendf(result_json, result_size, &used, "}");
    LeaveCriticalSection(&control->lock);
    return 1;
}

int arcl_control_call(const char *name, const char *request_json, void *userdata,
                      char *result_json, size_t result_size,
                      char *error_message, size_t error_size)
{
    arcl_control_t *control = (arcl_control_t *)userdata;

    if (!control || !name || !result_json || !error_message)
        return 0;
    error_message[0] = '\0';
    if (strcmp(name, "arcl_status") == 0)
        return write_status(control, result_json, result_size);
    if (strcmp(name, "arcl_pause") == 0)
    {
        pause_and_join(control);
        EnterCriticalSection(&control->lock);
        write_state(control, result_json, result_size, -1);
        LeaveCriticalSection(&control->lock);
        return 1;
    }
    if (strcmp(name, "arcl_resume") == 0)
    {
        EnterCriticalSection(&control->lock);
        if (!control->resuming && control->resume_thread)
        {
            /* The last session stopped by itself on a hit (12.3); its
             * thread has left or is leaving the loop. Join it first. */
            HANDLE old = control->resume_thread;
            control->resume_thread = NULL;
            LeaveCriticalSection(&control->lock);
            WaitForSingleObject(old, INFINITE);
            CloseHandle(old);
            EnterCriticalSection(&control->lock);
        }
        if (!control->resuming)
        {
            control->have_stop_break = 0;
            arcl_watchpoint_discard_hit();
            control->resuming = 1;
            control->speed_start_tick = GetTickCount64();
            control->speed_start_frame = control->frame;
            control->resume_thread = CreateThread(NULL, 0, resume_worker, control, 0, NULL);
            if (!control->resume_thread)
            {
                control->resuming = 0;
                LeaveCriticalSection(&control->lock);
                mcp_json_set_error_code(error_message, error_size, "internal", "failed to start emulator thread");
                return 0;
            }
        }
        write_state(control, result_json, result_size, -1);
        LeaveCriticalSection(&control->lock);
        return 1;
    }
    if (strcmp(name, "arcl_run") == 0)
        return handle_run(control, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_reset") == 0)
    {
        pause_and_join(control);
        EnterCriticalSection(&control->lock);
        px68k_frontend_reset();
        control->frame = 0;
        control->have_stop_break = 0;
        write_state(control, result_json, result_size, -1);
        LeaveCriticalSection(&control->lock);
        return 1;
    }
    if (strcmp(name, "arcl_save_state") == 0)
        return save_state_to_file(control, request_json, result_json, result_size, error_message, error_size);
    if (strcmp(name, "arcl_load_state") == 0)
        return load_state_from_file(control, request_json, result_json, result_size, error_message, error_size);
    mcp_json_set_error_code(error_message, error_size, "unsupported", "unknown control tool");
    return 0;
}
