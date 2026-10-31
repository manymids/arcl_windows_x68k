#ifndef PX68K_FRONTEND_API_H
#define PX68K_FRONTEND_API_H

/*
 * Standalone frontend hooks implemented in libretro.c (#ifdef PX68K_FRONTEND).
 * Formerly named px68k_android_*; Android is no longer a supported target.
 */

#ifdef __cplusplus
extern "C" {
#endif

void px68k_frontend_set_content_path(const char *path);
void px68k_frontend_set_roms_dir(const char *path);
void px68k_frontend_run_core_init(void);
int  px68k_frontend_ensure_launch_disk_mounted(void);
void px68k_frontend_sync_machine(void);
void px68k_frontend_sync_machine_and_reset(void);
void px68k_reload_media_from_path(const char *path);
void px68k_attach_system_hdd_for_fdd(const char *fdd_path);

#ifdef __cplusplus
}
#endif

#endif /* PX68K_FRONTEND_API_H */
