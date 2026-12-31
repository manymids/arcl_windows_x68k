#ifndef PX68K_ARCL_PATHS_H
#define PX68K_ARCL_PATHS_H

#include <stddef.h>

/* Host file access for the MCP tools (arcl_common_spec.md 5.4 / 12.9).
 *
 * - The state folder (--arcl-state-dir, default "arcl-state" beside the
 *   exe) holds named save slots as <slot>.x68s files.
 * - Every other host path an MCP client passes (arcl_host_dir, arcl_mount,
 *   the `path` of arcl_screenshot / arcl_audio_record / arcl_save_state /
 *   arcl_load_state) must lie inside one of the --arcl-allow-root folders.
 *   A relative path is taken relative to the first allow root. With no
 *   allow root configured, all of them are refused (path_denied).
 *
 * Not thread-safe to configure; set everything up before serving. */

void arcl_paths_set_state_dir(const char *dir);
const char *arcl_paths_state_dir(void);
/* Returns 0 if the folder does not exist or the list is full. */
int arcl_paths_add_allow_root(const char *dir);
int arcl_paths_allow_root_count(void);
const char *arcl_paths_allow_root(int index);

/* 1 if `name` matches [A-Za-z0-9_-]{1,64} (12.9). */
int arcl_paths_valid_slot_name(const char *name);
/* <state dir>/<slot>.x68s, creating the state folder when `create_dir`. */
int arcl_paths_slot_file(const char *slot, int create_dir, char *out, size_t out_size,
                         char *error_message, size_t error_size);

/* Resolves a client-supplied path against the allow roots. for_write: the
 * file may not exist yet (its folder must). must_be_dir: the path must be
 * an existing folder. On success writes the absolute path to out and
 * returns 1; otherwise returns 0 with "path_denied: ..." or
 * "not_found: ..." in error_message. */
int arcl_paths_resolve(const char *requested, int for_write, int must_be_dir,
                       char *out, size_t out_size, char *error_message, size_t error_size);

#endif /* PX68K_ARCL_PATHS_H */
