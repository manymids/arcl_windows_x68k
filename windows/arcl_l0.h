#ifndef PX68K_ARCL_L0_H
#define PX68K_ARCL_L0_H

#include <stddef.h>

#include "arcl_control.h"

typedef struct arcl_l0 arcl_l0_t;

int arcl_l0_init(arcl_l0_t **out_l0, arcl_control_t *control);
void arcl_l0_shutdown(arcl_l0_t *l0);
int arcl_l0_call(const char *name, const char *request_json, void *userdata,
                  char *result_json, size_t result_size,
                  char *error_message, size_t error_size);

/* arcl_input_macro runs its steps through the same dispatcher tools/call
 * uses (12.7: a step is {"tool": name, "args": {...}}). main.c registers
 * `check` (is this tool allowed as a step, with these argument types?) and
 * `call` (run it). Without them, macros are refused (unsupported). */
typedef int (*arcl_l0_step_check_fn)(void *userdata, const char *tool, const char *args_json,
                                     char *error_message, size_t error_size);
typedef int (*arcl_l0_step_call_fn)(const char *tool, const char *args_json, void *userdata,
                                    char *result_json, size_t result_size,
                                    char *error_message, size_t error_size);
void arcl_l0_set_step_handlers(arcl_l0_t *l0, arcl_l0_step_check_fn check, arcl_l0_step_call_fn call,
                               void *userdata);

/* 1 if every character of `text` has a key on this keyboard (what arcl_type
 * would type without dropping any); else 0 with the first bad index. */
int arcl_l0_text_typeable(const char *text, size_t *bad_index);

#endif /* PX68K_ARCL_L0_H */
