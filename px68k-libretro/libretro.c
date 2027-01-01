#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <math.h>
#include <strings.h>
#include <time.h>

#include <libretro.h>
#include <libretro_core_options.h>
#include <string/stdstring.h>
#ifdef USE_LIBRETRO_VFS
#include <streams/file_stream_transforms.h>
#endif

#include "libretro/winx68k.h"
#include "libretro/dosio.h"
#include "libretro/dswin.h"
#include "libretro/windraw.h"
#include "libretro/joystick.h"
#include "libretro/keyboard.h"
#include "libretro/arcl_direct_keys.h"
#include "libretro/prop.h"
#include "libretro/status.h"
#include "libretro/timer.h"
#include "libretro/mouse.h"
#include "libretro/winui.h"
#include "fmgen/fmg_wrap.h"
#include "m68000/m68000.h"
#if defined(PX68K_STANDALONE_FRONTEND)
#define PX68K_FRONTEND 1
#include "px68k_frontend_cpu.h"
#include "px68k_diag.h"
#if defined(PX68K_STANDALONE_FRONTEND)
#include "px68k_trace.h"
#endif
#endif
#if defined(PX68K_DUAL_CPU)
#include "px68k_frontend_cpu.h"
#include "cpu_dual.h"
#include "musashi/m68k.h"
#endif
#include "x68k/adpcm.h"
#include "x68k/fdd.h"
#include "x68k/sram.h"
#include "x68k/fdc.h"
#include "x68k/sysport.h"
#include "x68k/x68kmemory.h"
#ifndef NO_MERCURY
#include "x68k/mercury.h"
#endif
#include "x68k/mfp.h"
#include "x68k/gvram.h"
#include "x68k/tvram.h"
#include "x68k/crtc.h"
#include "x68k/dmac.h"
#include "x68k/irqh.h"
#include "x68k/palette.h"
#include "x68k/bg.h"
#include "x68k/pia.h"
#include "x68k/ioc.h"
#include "x68k/scsi.h"
#include "x68k/sasi.h"
#include "x68k/spc030.h"
#include "x68k/fdc.h"
#include "x68k/rtc.h"
#include "x68k/scc.h"

#ifdef _WIN32
#define SLASH '\\'
#else
#define SLASH '/'
#endif

#define MODE_HIGH_ACTUAL 55.46 /* floor((10*100*1000^2 / VSYNC_HIGH)) / 100 */
#define MODE_NORM_ACTUAL 61.46 /* floor((10*100*1000^2 / VSYNC_NORM)) / 100 */
#define MODE_HIGH_COMPAT 55.5  /* 31.50 kHz - commonly used  */
#define MODE_NORM_COMPAT 59.94 /* 15.98 kHz - actual value should be ~61.46 fps. this is lowered to
                     * reduced the chances of audio stutters due to mismatch
                     * fps when vsync is used since most monitors are only capable
                     * of upto 60Hz refresh rate. */
enum
{
   MODES_ACTUAL,
   MODES_COMPAT,
   MODE_NORM = 0,
   MODE_HIGH,
   MODES
};

const float framerates[2][2] = {
   { MODE_NORM_ACTUAL, MODE_HIGH_ACTUAL },
   { MODE_NORM_COMPAT, MODE_HIGH_COMPAT }
};

char	winx68k_dir[2048];
char	winx68k_ini[2048];

uint16_t	VLINE_TOTAL = 567;
uint32_t	VLINE = 0;
uint32_t	vline = 0;

#define SOUNDRATE 44100.0
#define SNDSZ round(SOUNDRATE / FRAMERATE)

static int firstcall          = 1;

static uint32_t old_ram_size     = 0;
static int old_clkdiv         = 0;

static int oldrw=0,oldrh      = 0;
static char RPATH[4096];
/* Long command lines for .m3u / .cmd (never write into RPATH; it must stay the content path). */
static char M3U_CMDLINE[4096];
static char RETRO_DIR[512];
static const char *retro_save_directory;
static const char *retro_system_directory;
static const char *retro_browse_directory;
const char *retro_content_directory;
char retro_system_conf[512]; /* system directory path */
char retro_browse_conf[512]; /* file browser default path */
char base_dir[MAX_PATH];

static uint8_t Core_Key_State[512];
static uint8_t Core_old_Key_State[512];

static bool joypad1, joypad2;

static bool opt_analog;

static char CMDFILE[4096];

/* Args for experimental_cmdline */
static char ARGUV[64][2048];
static unsigned char ARGUC = 0;

/* Args for Core */
static char XARGV[64][2048];
static const char* xargv_cmd[64];
static int PARAMCOUNT     = 0;

static uint8_t DispFrame  = 0;
static int FrameSkipCount = 0;
static int FrameSkipQueue = 0;
static int ClkUsed        = 0;

uint32_t retrow           = 800;
uint32_t retroh           = 600;
int CHANGEAV              = 0;
int CHANGEAV_TIMING       = 0; /* Separate change of geometry from change of refresh rate */
int VID_MODE              = MODE_NORM; /* what framerate we start in */
static float FRAMERATE;
uint32_t libretro_supports_input_bitmasks = 0;
unsigned int total_usec   = (unsigned int) -1;

static int16_t soundbuf[1024 * 2];
static int soundbuf_size;

uint16_t *videoBuffer;

enum {
   menu_out,
   menu_enter,
   menu_in
};

static int menu_mode = menu_out;

static retro_video_refresh_t video_cb;
static retro_environment_t environ_cb;
static retro_input_poll_t input_poll_cb;
static retro_set_rumble_state_t rumble_cb;
retro_input_state_t input_state_cb;
retro_audio_sample_t audio_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_log_printf_t log_cb;
#ifdef USE_LIBRETRO_VFS
struct retro_vfs_interface_info vfs_iface_info;
#endif

static unsigned no_content;

static bool opt_rumble_enabled = false;

#define MAX_DISKS 10

typedef enum
{
   FDD0 = 0,
   FDD1 = 1
} disk_drive;

/* .dsk swap support */
struct disk_control_interface_t
{
   unsigned dci_version;                        /* disk control interface version, 0 = use old interface */
   unsigned total_images;                       /* total number if disk images */
   unsigned index;                              /* currect disk index */
   disk_drive cur_drive;                        /* current active drive */
   bool inserted[2];                            /* tray state for FDD0/FDD1, 0 = disk ejected, 1 = disk inserted */

   char path[MAX_DISKS][MAX_PATH];              /* disk image paths */
   char label[MAX_DISKS][MAX_PATH];             /* disk image base name w/o extension */

   unsigned g_initial_disc;                     /* initial disk index */
   char g_initial_disc_path[MAX_PATH];          /* initial disk path */
};

static struct disk_control_interface_t disk;
static struct retro_disk_control_callback dskcb;
static struct retro_disk_control_ext_callback dskcb_ext;

static struct retro_input_descriptor input_descs[64];

static struct retro_input_descriptor input_descs_p1[] = {
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "A" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "B" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "X" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Y" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "R" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "L" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "R2 - Touroku" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "L2 - Menu" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3, "R3" },
   { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3, "L3" },
};
static struct retro_input_descriptor input_descs_p2[] = {
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "A" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "B" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "X" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Y" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "R" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "L" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "R2" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "L2" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3, "R3" },
   { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3, "L3" },

};

static struct retro_input_descriptor input_descs_null[] = {
   { 0, 0, 0, 0, NULL }
};

static bool is_path_absolute(const char* path)
{
   if (path[0] == SLASH)
      return true;

#ifdef _WIN32
   if ((path[0] >= 'a' && path[0] <= 'z') ||
      (path[0]  >= 'A' && path[0] <= 'Z'))
   {
      if (path[1] == ':')
         return true;
   }
#endif
   return false;
}

static void extract_basename(char *buf, const char *path, size_t size)
{
   const char *base = strrchr(path, '/');
   if (!base)
      base = strrchr(path, '\\');
   if (!base)
      base = path;

   if (*base == '\\' || *base == '/')
      base++;

   strncpy(buf, base, size - 1);
   buf[size - 1] = '\0';

   char *ext = strrchr(buf, '.');
   if (ext)
      *ext = '\0';
}

static void extract_directory(char *buf, const char *path, size_t size)
{
   char *base = NULL;

   strncpy(buf, path, size - 1);
   buf[size - 1] = '\0';

   base = strrchr(buf, '/');
   if (!base)
      base = strrchr(buf, '\\');

   if (base)
      *base = '\0';
   else
      buf[0] = '\0';
}

/* BEGIN MIDI INTERFACE */
#include "x68k/midi.h"
#include "libretro/mmsystem.h"
static int libretro_supports_midi_output = 0;
static struct retro_midi_interface midi_cb = { 0 };
static bool libretro_supports_option_categories = 0;
#if defined(PX68K_STANDALONE_FRONTEND)
static int g_midi_host_out_log = 0;
#endif

void midi_out_short_msg(size_t msg)
{
   uint8_t status = (uint8_t)(msg & 0xFF);
   uint8_t b1     = (uint8_t)((msg >> 8)  & 0xFF);
   uint8_t b2     = (uint8_t)((msg >> 16) & 0xFF);
   /* Determine the true length of this MIDI short message.
    * Sending a spurious 0x00 third byte for 2-byte messages (Program Change,
    * Channel Pressure) corrupts the running-status stream in the write
    * callback, causing the extra zero to be treated as a data byte. */
   int len = 3;
   uint8_t hi = status & 0xF0;
   if (hi == 0xC0 || hi == 0xD0)
      len = 2; /* Program Change / Channel Pressure: status + 1 data byte */

#if defined(PX68K_STANDALONE_FRONTEND)
   if (px68k_diag_enabled && log_cb && g_midi_host_out_log < 64)
   {
      g_midi_host_out_log++;
      log_cb(RETRO_LOG_INFO,
             "[PX68K] MIDI host out #%d: %02x %02x %02x len=%d (iface=%d enabled=%d)\n",
             g_midi_host_out_log,
             (unsigned)status, (unsigned)b1, (unsigned)b2, len,
             libretro_supports_midi_output,
             (libretro_supports_midi_output && midi_cb.output_enabled())
                ? 1 : 0);
   }
#endif
   if (libretro_supports_midi_output && midi_cb.output_enabled())
   {
      midi_cb.write(status, 0);
      midi_cb.write(b1,     0);
      if (len >= 3)
         midi_cb.write(b2,  0);
   }
}

void midi_out_long_msg(uint8_t *s, size_t len)
{
#if defined(PX68K_STANDALONE_FRONTEND)
   if (px68k_diag_enabled && log_cb && len > 0)
   {
      unsigned i, n = (unsigned)len;
      if (n > 12)
         n = 12;
      log_cb(RETRO_LOG_INFO,
             "[PX68K] MIDI host sysex len=%u: %02x %02x %02x %02x ...\n",
             (unsigned)len,
             s[0], n > 1 ? s[1] : 0, n > 2 ? s[2] : 0, n > 3 ? s[3] : 0);
   }
#endif
   if (libretro_supports_midi_output && midi_cb.output_enabled())
   {
      int i;
      for (i = 0; i < len; i++)
         midi_cb.write(s[i], 0);
   }
}

int midi_out_open(void **phmo)
{
   if (libretro_supports_midi_output && midi_cb.output_enabled())
   {
      *phmo = &midi_cb;
      return 0;
   }
   return 1;
}

static void update_variable_midi_interface(int running)
{
   struct retro_variable var;

#ifdef PX68K_FRONTEND
   /* Standalone: keep emulated MIDI board on; host output is gated by
    * retro_midi_interface::output_enabled() (see midi_win32.c). */
   Config.MIDI_SW = 1;
#else
   var.key = "px68k_midi_output";
   var.value = NULL;

   if (!running && environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.MIDI_SW = 0;
      else if (!strcmp(var.value, "enabled"))
         Config.MIDI_SW = 1;
   }
#endif

   var.key = "px68k_midi_output_type";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "LA"))
         Config.MIDI_Type = 0;
      else if (!strcmp(var.value, "GM"))
         Config.MIDI_Type = 1;
      else if (!strcmp(var.value, "GS"))
         Config.MIDI_Type = 2;
      else if (!strcmp(var.value, "XG"))
         Config.MIDI_Type = 3;
   }
}

static void midi_interface_init(void)
{
   libretro_supports_midi_output = 0;
   if (environ_cb(RETRO_ENVIRONMENT_GET_MIDI_INTERFACE, &midi_cb))
      libretro_supports_midi_output = 1;
#if defined(PX68K_STANDALONE_FRONTEND)
   if (px68k_diag_enabled && log_cb)
      log_cb(RETRO_LOG_INFO,
             "[PX68K] MIDI interface init: supported=%d output_enabled=%d\n",
             libretro_supports_midi_output,
             (libretro_supports_midi_output && midi_cb.output_enabled()) ? 1 : 0);
#endif
}

#if defined(PX68K_STANDALONE_FRONTEND)
/* Called by the standalone frontend after the host MIDI device is opened or
 * closed at runtime (e.g. settings dialog).  Re-queries the environment
 * callback so that libretro_supports_midi_output / midi_cb stay in sync,
 * then re-opens the emulated MIDI board so hOut is valid. */
void retro_midi_reinit(void)
{
   midi_interface_init();
   MIDI_Init();
}
#endif

/* END OF MIDI INTERFACE */

static void update_variable_disk_drive_swap(void)
{
   struct retro_variable var =
   {
      "px68k_disk_drive",
      NULL
   };

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "FDD0") == 0)
         disk.cur_drive = FDD0;
      else
         disk.cur_drive = FDD1;
   }
}

static bool set_eject_state(bool ejected)
{
   if (disk.index == disk.total_images)
      return true; /* Frontend is trying to set "no disk in tray" */

   if (ejected)
   {
      FDD_EjectFD(disk.cur_drive);
      Config.FDDImage[disk.cur_drive][0] = '\0';
   }
   else
   {
      strcpy(Config.FDDImage[disk.cur_drive], disk.path[disk.index]);
      FDD_SetFD(disk.cur_drive, Config.FDDImage[disk.cur_drive], 0);
   }
   disk.inserted[disk.cur_drive] = !ejected;
   return true;
}

static bool get_eject_state(void)
{
   update_variable_disk_drive_swap();
   return !disk.inserted[disk.cur_drive];
}

static unsigned get_image_index(void)
{
   return disk.index;
}

static bool set_image_index(unsigned index)
{
   disk.index = index;
   return true;
}

static unsigned get_num_images(void)
{
   return disk.total_images;
}

static bool add_image_index(void)
{
   if (disk.total_images >= MAX_DISKS)
      return false;

   disk.total_images++;
   return true;
}

static bool replace_image_index(unsigned index, const struct retro_game_info *info)
{
   char image[MAX_PATH];
   strcpy(disk.path[index], info->path);
   extract_basename(image, info->path, sizeof(image));
   snprintf(disk.label[index], sizeof(disk.label), "%s", image);
   return true;
}

static bool disk_set_initial_image(unsigned index, const char *path)
{
   if (string_is_empty(path))
      return false;

   disk.g_initial_disc = index;
   strncpy(disk.g_initial_disc_path, path, sizeof(disk.g_initial_disc_path));

   return true;
}

static bool disk_get_image_path(unsigned index, char *path, size_t len)
{
   if (len < 1)
      return false;

   if (index < disk.total_images)
   {
      if (!string_is_empty(disk.path[index]))
      {
         strncpy(path, disk.path[index], len);
         return true;
      }
   }

   return false;
}

static bool disk_get_image_label(unsigned index, char *label, size_t len)
{
   if (len < 1)
      return false;

   if (index < disk.total_images)
   {
      if (!string_is_empty(disk.label[index]))
      {
         strncpy(label, disk.label[index], len);
         return true;
      }
   }

   return false;
}

static void attach_disk_swap_interface(void)
{
   dskcb.set_eject_state = set_eject_state;
   dskcb.get_eject_state = get_eject_state;
   dskcb.set_image_index = set_image_index;
   dskcb.get_image_index = get_image_index;
   dskcb.get_num_images  = get_num_images;
   dskcb.add_image_index = add_image_index;
   dskcb.replace_image_index = replace_image_index;

   environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &dskcb);
}

void attach_disk_swap_interface_ext(void)
{
   dskcb_ext.set_eject_state = set_eject_state;
   dskcb_ext.get_eject_state = get_eject_state;
   dskcb_ext.set_image_index = set_image_index;
   dskcb_ext.get_image_index = get_image_index;
   dskcb_ext.get_num_images  = get_num_images;
   dskcb_ext.add_image_index = add_image_index;
   dskcb_ext.replace_image_index = replace_image_index;
   dskcb_ext.set_initial_image = NULL;
   dskcb_ext.get_image_path = disk_get_image_path;
   dskcb_ext.get_image_label = disk_get_image_label;

   environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &dskcb_ext);
}

static void disk_swap_interface_init(void)
{
   unsigned i;
   disk.dci_version  = 0;
   disk.total_images = 0;
   disk.index        = 0;
   disk.cur_drive    = FDD1;
   disk.inserted[0]  = false;
   disk.inserted[1]  = false;

   disk.g_initial_disc         = 0;
   disk.g_initial_disc_path[0] = '\0';

   for (i = 0; i < MAX_DISKS; i++)
   {
      disk.path[i][0]  = '\0';
      disk.label[i][0] = '\0';
   }

   if (environ_cb(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &disk.dci_version) && (disk.dci_version >= 1))
      attach_disk_swap_interface_ext();
   else
      attach_disk_swap_interface();
}
/* end .dsk swap support */

void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { audio_cb = cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

static int loadcmdfile(char *argv)
{
   int res  = 0;
   FILE *fp = fopen(argv, "r");

   if (fp)
   {
      if (fgets(CMDFILE, (int)sizeof(CMDFILE), fp) != NULL)
         res = 1;
      fclose(fp);
   }

   return res;
}

static size_t handle_extension(char *path, char *ext)
{
   size_t len = strlen(path);
   if (len >= 4 &&
         path[len - 4] == '.' &&
         path[len - 3] == ext[0] &&
         path[len - 2] == ext[1] &&
         path[len - 1] == ext[2])
      return 1;
   return 0;
}

static void parse_cmdline(const char *argv)
{
   char *p, *p2, *start_of_word;
   int c, c2;
   static char buffer[sizeof(M3U_CMDLINE)];
   enum states { DULL, IN_WORD, IN_STRING } state = DULL;

   strcpy(buffer, argv);
   strcat(buffer, " \0");

   for (p = buffer; *p != '\0'; p++)
   {
      c = (unsigned char) *p; /* convert to unsigned char for is* functions */
      switch (state)
      {
         case DULL: /* not in a word, not in a double quoted string */
            if (isspace(c)) /* still not in a word, so ignore this char */
               continue;
            /* not a space -- if it's a double quote we go to IN_STRING, else to IN_WORD */
            if (c == '"')
            {
               state = IN_STRING;
               start_of_word = p + 1; /* word starts at *next* char, not this one */
               continue;
            }
            state = IN_WORD;
            start_of_word = p; /* word starts here */
            continue;
         case IN_STRING:
            /* we're in a double quoted string, so keep going until we hit a close " */
            if (c == '"')
            {
               /* word goes from start_of_word to p-1
                *... do something with the word ... */
               for (c2 = 0, p2 = start_of_word; p2 < p; p2++, c2++)
                  ARGUV[ARGUC][c2] = (unsigned char) *p2;

               ARGUC++;

               state = DULL; /* back to "not in word, not in string" state */
            }
            continue; /* either still IN_STRING or we handled the end above */
         case IN_WORD:
            /* we're in a word, so keep going until we get to a space */
            if (isspace(c))
            {
               /* word goes from start_of_word to p-1
                *... do something with the word ... */
               for (c2 = 0, p2 = start_of_word; p2 <p; p2++, c2++)
                  ARGUV[ARGUC][c2] = (unsigned char) *p2;

               ARGUC++;

               state = DULL; /* back to "not in word, not in string" state */
            }
            continue; /* either still IN_WORD or we handled the end above */
      }
   }
}


static bool path_suffix_icase(const char *path, const char *suf)
{
   size_t pl, sl;
   if (!path || !suf)
      return false;
   pl = strlen(path);
   sl = strlen(suf);
   if (pl < sl)
      return false;
   return !strcasecmp(path + pl - sl, suf);
}

static bool path_is_readable(const char *path)
{
   FILE *tf = fopen(path, "rb");
   if (!tf)
      return false;
   fclose(tf);
   return true;
}

#ifdef PX68K_FRONTEND
static int g_pmain_done = 0;
static int g_frontend_loaded_rom_xvi = -1;
static int g_frontend_loaded_accel = -1;
static char px68k_frontend_roms_dir[MAX_PATH];
static char px68k_frontend_content_path[4096];
static int WinX68k_LoadROMs(void);
extern char filepath[MAX_PATH];

static void px68k_frontend_clear_saved_media(void);
static void px68k_frontend_prepare_fdd_only_boot(void);
static void px68k_frontend_prepare_hdd_boot(void);

static void px68k_frontend_copy_path(char *dst, size_t dstsz, const char *src)
{
   if (!dst || dstsz == 0)
      return;
   if (!src)
   {
      dst[0] = '\0';
      return;
   }
   strncpy(dst, src, dstsz - 1);
   dst[dstsz - 1] = '\0';
}

void px68k_frontend_set_content_path(const char *path)
{
   if (!path)
   {
      px68k_frontend_content_path[0] = '\0';
      return;
   }
   px68k_frontend_copy_path(px68k_frontend_content_path, sizeof(px68k_frontend_content_path), path);
   px68k_frontend_copy_path(RPATH, sizeof(RPATH), path);
   no_content = 0;
}

static const char *px68k_frontend_launch_path(void)
{
   if (px68k_frontend_content_path[0])
      return px68k_frontend_content_path;
   if (RPATH[0])
      return RPATH;
   return NULL;
}

static int px68k_frontend_is_hdd_path(const char *path)
{
   /* .hdf/.hds only — .hdm / .xdf are floppy formats (see px68k README-JP FD イメージ). */
   return path_suffix_icase(path, ".hdf")
       || path_suffix_icase(path, ".hds")
       || path_suffix_icase(path, ".hd0")
       || path_suffix_icase(path, ".hdi");
}

static void px68k_frontend_apply_content_path(const char *path)
{
   if (!path || !path[0])
      return;

   px68k_frontend_clear_saved_media();

   if (px68k_frontend_is_hdd_path(path))
   {
      px68k_frontend_copy_path(Config.HDImage[0], sizeof(Config.HDImage[0]), path);
      px68k_frontend_prepare_hdd_boot();
      if (log_cb)
         log_cb(RETRO_LOG_INFO, "[PX68K] content: HDD %s (boot=SASI0)\n", path);
   }
   else
   {
      px68k_frontend_copy_path(Config.FDDImage[0], sizeof(Config.FDDImage[0]), path);
      px68k_frontend_prepare_fdd_only_boot();
      if (log_cb)
         log_cb(RETRO_LOG_INFO, "[PX68K] content: FDD0 %s (boot=FDD0)\n", path);
   }

   {
      char dir[MAX_PATH];
      extract_directory(dir, path, sizeof(dir));
      if (dir[0])
         px68k_frontend_copy_path(filepath, sizeof(filepath), dir);
   }
}

static void px68k_frontend_mount_configured_media(void)
{
   if (Config.FDDImage[0][0])
   {
      if (!path_is_readable(Config.FDDImage[0]))
      {
         if (log_cb)
            log_cb(RETRO_LOG_ERROR,
                   "[PX68K] FDD0 image not readable: %s\n", Config.FDDImage[0]);
      }
      FDD_SetFD(0, Config.FDDImage[0], 0);
   }
   if (Config.FDDImage[1][0])
      FDD_SetFD(1, Config.FDDImage[1], 0);
}

int px68k_frontend_ensure_launch_disk_mounted(void)
{
   const char *path = px68k_frontend_launch_path();

   if (!path || !path[0])
   {
      if (log_cb)
         log_cb(RETRO_LOG_WARN, "[PX68K] launch: no content path\n");
      return 0;
   }

   px68k_frontend_apply_content_path(path);

   if (Config.FDDImage[0][0] == '\0' && Config.HDImage[0][0] == '\0')
   {
      if (log_cb)
         log_cb(RETRO_LOG_ERROR,
                "[PX68K] launch: failed to configure media for %s\n", path);
      return 0;
   }

   px68k_frontend_mount_configured_media();

   if (log_cb)
      log_cb(RETRO_LOG_INFO,
             "[PX68K] launch mounted: HD=%s FDD0=%s readable_fdd=%d\n",
             Config.HDImage[0], Config.FDDImage[0],
             Config.FDDImage[0][0] ? path_is_readable(Config.FDDImage[0]) : 0);
   return 1;
}

void px68k_frontend_run_core_init(void)
{
   if (firstcall)
      retro_run();
}

static void px68k_frontend_clear_saved_media(void)
{
   int i;

   for (i = 0; i < 2; i++)
      Config.FDDImage[i][0] = '\0';
   for (i = 0; i < 16; i++)
      Config.HDImage[i][0] = '\0';
}

static void px68k_frontend_prepare_fdd_only_boot(void)
{
   int hi;

   for (hi = 0; hi < 16; hi++)
      Config.HDImage[hi][0] = '\0';
   /* FDD0 boot; override stale SASI/STD left in sram.dat. */
   SRAM_SetBootDevice(0x9070);
}

static void px68k_frontend_prepare_hdd_boot(void)
{
   Config.FDDImage[0][0] = '\0';
   Config.FDDImage[1][0] = '\0';
   /* SCSI (.hds): STD boot so the X68030 ROM scans SCSI IDs itself.
    * SASI (.hdf etc.): unit 0 (XEiJ hd0 => 0x8000); overrides stale FDD boot. */
   if (px68k_frontend_is_hdd_path(px68k_frontend_content_path) &&
       path_suffix_icase(px68k_frontend_content_path, ".hds"))
      SRAM_SetBootDevice(0x0000);
   else
      SRAM_SetBootDevice(0x8000);
}

void px68k_frontend_set_roms_dir(const char *path)
{
   if (!path)
   {
      px68k_frontend_roms_dir[0] = '\0';
      return;
   }
   px68k_frontend_copy_path(px68k_frontend_roms_dir, sizeof(px68k_frontend_roms_dir), path);
}

void px68k_attach_system_hdd_for_fdd(const char *fdd_path)
{
   (void)fdd_path;
   /* Disabled: auto-mounting Human68k HDD forced SASI boot and broke pure FDD boot. */
}

void px68k_frontend_sync_machine(void)
{
   int xvi;

#if defined(PX68K_DUAL_CPU)
   if (px68k_musashi_wants_030())
      px68k_musashi_apply_machine();
   else
      px68k_frontend_apply_machine();
#elif defined(HAVE_MUSASHI)
   px68k_musashi_apply_machine();
#elif defined(PX68K_STANDALONE_FRONTEND)
   px68k_frontend_apply_machine();
#endif

   xvi = Config.XVIMode & 3;

   if (!g_pmain_done)
      return;

   if (IPL && (g_frontend_loaded_rom_xvi != xvi ||
                g_frontend_loaded_accel != (Config.Accel060turbo ? 1 : 0)))
   {
      if (!WinX68k_LoadROMs())
      {
         if (log_cb)
            log_cb(RETRO_LOG_ERROR,
                   "[PX68K] BIOS reload failed for XVIMode=%d accel=%d\n",
                   xvi, Config.Accel060turbo);
         return;
      }
      g_frontend_loaded_rom_xvi = xvi;
      g_frontend_loaded_accel = Config.Accel060turbo ? 1 : 0;
      SRAM_Init();
      if (log_cb)
         log_cb(RETRO_LOG_INFO,
                "[PX68K] Reloaded BIOS for XVIMode=%d\n", xvi);
   }
}

void px68k_frontend_sync_machine_and_reset(void)
{
   px68k_frontend_sync_machine();
   if (g_pmain_done)
      WinX68k_Reset();
}

void px68k_reload_media_from_path(const char *path)
{
   if (!g_pmain_done || !path || !path[0])
      return;

   px68k_frontend_set_content_path(path);
   px68k_frontend_apply_content_path(path);
   px68k_frontend_mount_configured_media();
   px68k_frontend_sync_machine_and_reset();

   if (log_cb)
      log_cb(RETRO_LOG_INFO,
             "[PX68K] reload media: XVIMode=%d HD=%s FDD0=%s\n",
             Config.XVIMode & 3, Config.HDImage[0], Config.FDDImage[0]);
}
#endif

static bool read_m3u(const char *file)
{
   unsigned index = 0;
   char line[4096];
   char name[4096];
   char path_part[4096];
   char opt_label[4096];
   FILE *f = fopen(file, "r");

   if (!f)
      return false;

   while (fgets(line, sizeof(line), f) && index < sizeof(disk.path) / sizeof(disk.path[0]))
   {
      if (line[0] == '#')
         continue;

      char *carriage_return = strchr(line, '\r');
      if (carriage_return)
         *carriage_return = '\0';

      char *newline = strchr(line, '\n');
      if (newline)
         *newline = '\0';

      /* Remove any beginning and ending quotes as these can cause issues when feeding the paths into command line later */
      if (line[0] == '"')
          memmove(line, line + 1, strlen(line));

      if (line[0] != '\0' && line[strlen(line) - 1] == '"')
          line[strlen(line) - 1]  = '\0';

      if (line[0] != '\0')
      {
         char image_label[4096];
         char *pipe_in_line = strchr(line, '|');

         opt_label[0] = '\0';
         if (pipe_in_line)
         {
            size_t plen = (size_t)(pipe_in_line - line);
            if (plen >= sizeof(path_part))
               plen = sizeof(path_part) - 1;
            memcpy(path_part, line, plen);
            path_part[plen] = '\0';
            strncpy(opt_label, pipe_in_line + 1, sizeof(opt_label) - 1);
            opt_label[sizeof(opt_label) - 1] = '\0';
         }
         else
            strncpy(path_part, line, sizeof(path_part) - 1);

         path_part[sizeof(path_part) - 1] = '\0';
         if (path_part[0] == '\0')
            continue;

         /* m3u from Windows may use '\' */
         {
            char *p;
            for (p = path_part; *p; p++)
               if (*p == '\\')
                  *p = '/';
         }

         if (is_path_absolute(path_part))
            strncpy(name, path_part, sizeof(name) - 1);
         else
            snprintf(name, sizeof(name), "%s%c%s", base_dir, SLASH, path_part);
         name[sizeof(name) - 1] = '\0';

         /* Android extractor flattens subdirs to base_dir; try basename if nested path missing */
         if (!is_path_absolute(path_part) && !path_is_readable(name))
         {
            const char *leaf = strrchr(path_part, '/');
            leaf = leaf ? leaf + 1 : path_part;
            snprintf(name, sizeof(name), "%s%c%s", base_dir, SLASH, leaf);
         }

         if (!path_is_readable(name))
         {
            if (log_cb)
               log_cb(RETRO_LOG_WARN,
                     "[libretro] m3u: missing disk image \"%s\" (from entry \"%s\")\n",
                     name, line);
            continue;
         }

         strncpy(disk.path[index], name, sizeof(disk.path[index]));

         if (opt_label[0])
            strncpy(disk.label[index], opt_label, sizeof(disk.label[index]));
         else
         {
            extract_basename(image_label, name, sizeof(image_label));
            strncpy(disk.label[index], image_label, sizeof(disk.label[index]));
         }

         index++;
      }
   }

   disk.total_images = index;
   fclose(f);

   return (disk.total_images != 0);
}

static void Add_Option(const char* option)
{
   static int first = 0;

   if(first == 0)
   {
      PARAMCOUNT = 0;
      first++;
   }

   strcpy(XARGV[PARAMCOUNT++], option);
}

static int retro_load_game_internal(const char *argv)
{
   if (strlen(argv) > strlen("cmd"))
   {
      int res = 0;
      if (handle_extension((char*)argv, "cmd") || handle_extension((char*)argv, "CMD"))
      {
         int i;

         if (!(res = loadcmdfile((char*)argv)))
         {
            if (log_cb)
               log_cb(RETRO_LOG_ERROR, "%s\n", "[libretro]: failed to read cmd file ...");
            return 0;
         }

         parse_cmdline(CMDFILE);

         /* handle relative paths, append content dir if needed */
         for (i = 1; i < ARGUC; i++)
         {
            if (!is_path_absolute(ARGUV[i]))
            {
               char tmp[2048] = { 0 };
               strcpy(tmp, ARGUV[i]);
               ARGUV[i][0] = '\0';
               sprintf(ARGUV[i], "%s%c%s", base_dir, SLASH, tmp);
            }
         }
      }
      else if (handle_extension((char*)argv, "m3u") || handle_extension((char*)argv, "M3U"))
      {
         if (!read_m3u((char*)argv))
         {
            if (log_cb)
               log_cb(RETRO_LOG_ERROR, "%s\n", "[libretro]: failed to read m3u file ...");
            return 0;
         }

         M3U_CMDLINE[0] = '\0';
         if (disk.total_images > 1)
         {
            if (path_suffix_icase(disk.path[0], ".hdf") ||
                path_suffix_icase(disk.path[0], ".hds"))
            {
               /* HDD in image 0 + floppy in drive 0 (image 1) */
               snprintf(M3U_CMDLINE, sizeof(M3U_CMDLINE), "px68k -h \"%s\" \"%s\"",
                     disk.path[0], disk.path[1]);
            }
            else
               snprintf(M3U_CMDLINE, sizeof(M3U_CMDLINE), "px68k \"%s\" \"%s\"",
                     disk.path[0], disk.path[1]);
            disk.inserted[1] = true;
         }
         else if (disk.total_images == 1)
         {
            if (path_suffix_icase(disk.path[0], ".hdf") ||
                path_suffix_icase(disk.path[0], ".hds"))
               snprintf(M3U_CMDLINE, sizeof(M3U_CMDLINE), "px68k -h \"%s\"",
                     disk.path[0]);
            else
               snprintf(M3U_CMDLINE, sizeof(M3U_CMDLINE), "px68k \"%s\"",
                     disk.path[0]);
         }

         disk.inserted[0] = true;
         parse_cmdline(M3U_CMDLINE);
      }
   }

   return 1;
}

#define MEM_SIZE 0xc00000

static int WinX68k_Init(void)
{
	IPL  = (uint8_t*)malloc(0x40000);
	MEM  = (uint8_t*)malloc(MEM_SIZE);
	FONT = (uint8_t*)malloc(0xc0000);

   if (MEM)
		memset(MEM, 0, MEM_SIZE);

	if (MEM && FONT && IPL)
	{
	  	/* m68000_init(); */
		return 1;
	}
	return 0;
}

static void WinX68k_SCSICheck(void)
{
	static const uint8_t SCSIIMG[] = {
		0x00, 0xfc, 0x00, 0x14,				/* $fc0000 SCSI boot entry address */
		0x00, 0xfc, 0x00, 0x16,				/* $fc0004 IOCS vector setting entry
address (always before "Human" 8 bytes) */
		0x00, 0x00, 0x00, 0x00,				/* $fc0008 ? */
		0x48, 0x75, 0x6d, 0x61,				/* $fc000c ↓ */
		0x6e, 0x36, 0x38, 0x6b,				/* $fc0010 ID "Human68k"	(always just
before start-up entry point) */
		0x4e, 0x75,							/* $fc0014 "rts"		(start-up entry point)
*/
		0x23, 0xfc, 0x00, 0xfc, 0x00, 0x2a,	/* $fc0016 ↓		(IOCS vector setting
entry point) */
		0x00, 0x00, 0x07, 0xd4,				/* $fc001c "move.l #$fc002a, $7d4.l" */
		0x74, 0xff,							   /* $fc0020 "moveq #-1, d2" */
		0x4e, 0x75,							   /* $fc0022 "rts" */
		0x44, 0x55, 0x4d, 0x4d, 0x59, 0x20,	/* $fc0024 ID "DUMMY " */
		0x70, 0xff,							/* $fc002a "moveq #-1, d0"	(SCSI IOCS call
entry point) */
		0x4e, 0x75,							/* $fc002c "rts" */
	};

	int i;
	uint16_t *p1, *p2;
	int scsi = 0;
	for (i = 0x30600; i < 0x30c00; i += 2)
   {
		p1 = (uint16_t *)(&IPL[i]);
		p2 = p1 + 1;
		/* xxx: works only for little endian guys */
		if (*p1 == 0xfc00 && *p2 == 0x0000)
      {
			scsi = 1;
			break;
		}
	}

	/* SCSI model time */
	if (scsi)
   {
		memset(IPL, 0, 0x2000);				      /* main is 8kb */
		memset(&IPL[0x2000], 0xff, 0x1e000);	/* remaining is 0xff */
		memcpy(IPL, SCSIIMG, sizeof(SCSIIMG));	/* fake­SCSI BIOS */
	}
   else /* SASI model sees the IPL as it is */
      memcpy(IPL, &IPL[0x20000], 0x20000);
}

#define	NELEMENTS(array)	((int)(sizeof(array) / sizeof(array[0])))

#define SCSIINROM_SIZE 0x2000u
#define ROM30_BANK_SIZE 0x20000u

static size_t WinX68k_read_file_full(void *fp, uint8_t *buf, size_t max_len)
{
	size_t total = 0;
	size_t n;

	while (total < max_len)
	{
		n = file_lread(fp, buf + total, max_len - total);
		if (n == 0)
			break;
		total += n;
	}
	return total;
}

/*
 * XM6-style tiny ROM30 slot image (SCSIINROM only), not a 128KB ROM30 bank.
 * Full rom30.dat images also contain "SCSIIN" in the first 8KB — do not reject those.
 */
static int WinX68k_rom30_is_scsiinrom_package(const uint8_t *data, size_t len)
{
	if (len == 0 || len > SCSIINROM_SIZE)
		return 0;
	(void)data;
	return 1;
}

/*
 * A full rom30.dat carries the machine's own internal SCSI ROM in its first 8KB,
 * identified by "SCSIIN" at $FC0024 followed by a revision word at $FC002A.
 * Newer iplrom30 revisions check that word and halt with "SCSIINROM 16 is
 * required", so a standalone scsiinrom.dat from an older machine must not be
 * overlaid on top of it.  Banks that only keep the signature in otherwise blank
 * space (revision $FFFF or $0000) carry no usable code and still need the
 * overlay.
 */
static int WinX68k_rom30_has_scsiinrom(const uint8_t *data, size_t len)
{
	uint16_t rev;

	if (len < SCSIINROM_SIZE)
		return 0;
	if (memcmp(&data[0x24], "SCSIIN", 6) != 0)
		return 0;
	rev = (uint16_t)(((uint16_t)data[0x2a] << 8) | data[0x2b]);
	return rev != 0xffffu && rev != 0x0000u;
}

static void WinX68k_PatchX68030AfterROM(void);

/*
 * X68030 boots natively (MAME boot.tr analysis, 2026-07): the iplrom30 "FLOAT
 * probe" block ($FF0D64 trapf, $FF005E movec VBR/CACR, $FF0D88 movec URP,
 * $FF0DF4 fbf ...) is really the CPU-type + PMMU + memory-sizing + single-fbf
 * FPU detection.  Musashi implements trapf / movec(VBR,CACR,URP) / pmove /
 * F-line, so we run it unmodified (VBR=0) exactly like MAME.  The old Plan B
 * "destructive FLOAT probe" patches, runtime hooks and vector seeding have been
 * removed (see X68030_BOOT_PLAN_C.md).
 */

#if defined(PX68K_DUAL_CPU)
int px68k_x68030_has_float_rom = 0;

static struct {
	int scsiin_loaded;
	int rom30_full;
	int float_image_detected;
	size_t rom30_len;
	const char *loaded_bios;
} g_x68030_rom = { 0, 0, 0, 0, NULL };
#endif

static int WinX68k_keropi_file_exists(const char *name)
{
	void *fp = file_open_c(name);

	if (fp != 0)
	{
		file_close(fp);
		return 1;
	}
	return 0;
}

static uint16_t WinX68k_ipl_rom_word(size_t off)
{
	return (uint16_t)(((uint16_t)IPL[off + 1] << 8) | IPL[off + 0]);
}

static void WinX68k_ipl_patch_word(size_t off, uint16_t word)
{
	IPL[off]     = (uint8_t)(word & 0xffu);
	IPL[off + 1] = (uint8_t)(word >> 8);
}

static uint32_t WinX68k_ipl_read_vector32(size_t off)
{
	return ((uint32_t)IPL[off + 1] << 24) | ((uint32_t)IPL[off + 0] << 16) |
	       ((uint32_t)IPL[off + 3] << 8) | (uint32_t)IPL[off + 2];
}

static void WinX68k_ipl_patch_vector32(size_t off, uint32_t addr)
{
	IPL[off + 0] = (uint8_t)((addr >> 16) & 0xffu);
	IPL[off + 1] = (uint8_t)((addr >> 24) & 0xffu);
	IPL[off + 2] = (uint8_t)(addr & 0xffu);
	IPL[off + 3] = (uint8_t)((addr >> 8) & 0xffu);
}

static int WinX68k_ipl_word_is_filler(uint16_t op)
{
	return (op == 0xffff || op == 0x0000);
}

/*
 * XM6 / placeholder rom30 images repeat 0x00FC 0x0070 (or 0x00A2) and are not
 * hardware FLOAT ROM dumps.  Detect on raw file bytes (before IPL word-swap).
 */
static int WinX68k_rom30_is_dummy_bank(const uint8_t *data, size_t len)
{
	static const size_t flt_off = 0x00e000u;
	size_t i;

	if (len < 4)
		return 0;

	/*
	 * A rom30s-style bank opens with the internal SCSI ROM's jump table and
	 * leaves the FLOAT slot empty.  That is a real dump rather than a
	 * placeholder, and the SCSIINROM revision it carries is what newer
	 * iplrom30 images demand, so it must not be discarded here.
	 */
	if (WinX68k_rom30_has_scsiinrom(data, len))
		return 0;

	if (data[0] == 0x00 && data[1] == 0xfc && data[2] == 0x00 &&
	    (data[3] == 0x70 || data[3] == 0xa2))
		return 1;

	if (len >= flt_off + 4 &&
	    data[flt_off] == 0x00 && data[flt_off + 1] == 0xfc &&
	    data[flt_off + 2] == 0x00 &&
	    (data[flt_off + 3] == 0x70 || data[flt_off + 3] == 0xa2))
		return 1;

	/* rom30s-style images: FLOAT slot is all zero. */
	if (len >= flt_off + 8)
	{
		for (i = 0; i < 8; i++)
		{
			if (data[flt_off + i] != 0x00)
				break;
		}
		if (i == 8)
			return 1;
	}

	return 0;
}

static int WinX68k_ipl_is_dummy_float_pattern(uint16_t op0, uint16_t op1)
{
	if (op0 == 0x00fc && (op1 == 0x0070 || op1 == 0x00a2 || op1 == 0x00fc))
		return 1;
	return 0;
}

static int WinX68k_m68k_first_word_plausible(uint16_t op)
{
	/* Placeholder / unassigned patterns seen at $FCE000 in dummy rom30.dat. */
	if (op == 0x00fc)
		return 0;
	/* ORI.B #imm,Dn uses D0-D7 only (not 0x00F8-0x00FF). */
	if ((op & 0xFFF8) == 0x00F8)
		return 0;
	return 1;
}

/*
 * FLOAT ROM 2.03 lives at $FCE000 only when a full rom30.dat (128KB) is loaded
 * and the image contains real 68000 code (not XM6 placeholder fill).
 */
static int WinX68k_float_rom_usable(size_t flt_off, int rom30_full)
{
	uint16_t op0;
	uint16_t op1;

	if (!rom30_full || flt_off + 3 >= 0x40000u)
		return 0;

	op0 = WinX68k_ipl_rom_word(flt_off);
	op1 = WinX68k_ipl_rom_word(flt_off + 2);

	if (WinX68k_ipl_word_is_filler(op0) && WinX68k_ipl_word_is_filler(op1))
		return 0;

	/* Previous px68k stubs are not real FLOAT ROM. */
	if ((op0 == 0x4e75 && op1 == 0x4e71) || (op0 == 0x4e73 && op1 == 0x4e71))
		return 0;

	if (WinX68k_ipl_is_dummy_float_pattern(op0, op1))
		return 0;

	if (!WinX68k_m68k_first_word_plausible(op0))
		return 0;

	return 1;
}

static void WinX68k_AuditX68030ROMs(void)
{
#if defined(PX68K_DUAL_CPU)
	size_t flt = 0x00fce000u - 0x00fc0000u;
	int has_ipl30_file = WinX68k_keropi_file_exists("iplrom30.dat") ||
	                     WinX68k_keropi_file_exists("IPLROM30.DAT");
	int has_ipl30_bios = (g_x68030_rom.loaded_bios != NULL) &&
	                     (strstr(g_x68030_rom.loaded_bios, "iplrom30") != NULL ||
	                      strstr(g_x68030_rom.loaded_bios, "IPLROM30") != NULL);
	int has_scsiin_file = WinX68k_keropi_file_exists("scsiinrom.dat") ||
	                      WinX68k_keropi_file_exists("SCSIINROM.DAT");
	int has_rom30_file = WinX68k_keropi_file_exists("rom30.dat") ||
	                     WinX68k_keropi_file_exists("ROM30.DAT");

	if (!log_cb)
		return;

	if (!has_ipl30_file && !has_ipl30_bios)
		log_cb(RETRO_LOG_WARN,
				"[PX68K] X68030: iplrom30.dat missing (using %s) — use IPL 1.3 for X68030.\n",
				g_x68030_rom.loaded_bios ? g_x68030_rom.loaded_bios : "(unknown)");

	if (!g_x68030_rom.scsiin_loaded)
		log_cb(RETRO_LOG_WARN,
				"[PX68K] X68030: scsiinrom.dat not loaded%s\n",
				has_scsiin_file ? " (file present but unreadable)" : " — required for SCSI BIOS at $FC0000");

	if (!g_x68030_rom.rom30_full)
		log_cb(RETRO_LOG_WARN,
				"[PX68K] X68030: rom30.dat missing or incomplete (%u bytes, need %u) — "
				"$FC2000-$FDFFFF empty, no FLOAT ROM at $FCE000%s\n",
				(unsigned)g_x68030_rom.rom30_len, (unsigned)ROM30_BANK_SIZE,
				has_rom30_file ? " (file present but dummy/too small — need hardware dump)" : "");
	else if (g_x68030_rom.float_image_detected)
		log_cb(RETRO_LOG_INFO,
				"[PX68K] X68030: rom30.dat has FLOAT image @ $FCE000 (op=%04x %04x) — "
				"Musashi cannot execute it; using F-line skip + RTS/RTE stubs\n",
				(unsigned)WinX68k_ipl_rom_word(flt),
				(unsigned)WinX68k_ipl_rom_word(flt + 2));
	else
		log_cb(RETRO_LOG_WARN,
				"[PX68K] X68030: rom30.dat loaded but $FCE000 has no valid FLOAT code "
				"(placeholder 00 FC 00 70?) — using RTS stub\n");

	log_cb(RETRO_LOG_WARN,
			"[PX68K] X68030: FLOAT ROM not executed — 040fpu F-line skip, "
			"RTS @ $FCE000, illegal RTE @ $FCE008\n");
#endif
}

/*
 * X68030 ROM layout (matches MAME / XEIJ):
 *   $FC0000-$FC1FFF  scsiinrom.dat (8KB)
 *   $FC2000-$FDFFFF  open / 0xFF (or tail of rom30.dat)
 *   $FE0000-$FFFFFF  iplrom30.dat (loaded before this helper)
 */
static void WinX68k_LoadROMs_X68030(void)
{
	static const char *ROM30FILE[] = {
		"rom30.dat", "ROM30.DAT"
	};
	static const char *SCSIINROMFILE[] = {
		"scsiinrom.dat", "SCSIINROM.DAT"
	};
	void *fp = 0;
	size_t rom30_len = 0;
	size_t scsiin_len = 0;
	int i;
	const char *loaded_rom30 = NULL;
	const char *loaded_scsiin = NULL;

	memset(IPL, 0xff, ROM30_BANK_SIZE);

	for (i = 0; fp == 0 && i < NELEMENTS(ROM30FILE); ++i)
	{
		fp = file_open_c((char *)ROM30FILE[i]);
		if (fp != 0)
			loaded_rom30 = ROM30FILE[i];
	}

	if (fp != 0)
	{
		rom30_len = WinX68k_read_file_full(fp, IPL, 0x40000);
		file_close(fp);
		fp = 0;

		if (rom30_len > 0 && WinX68k_rom30_is_scsiinrom_package(IPL, rom30_len))
		{
			if (log_cb)
				log_cb(RETRO_LOG_INFO,
						"[PX68K] X68030: %s (%u bytes) is SCSIINROM-sized; ignored (use scsiinrom.dat).\n",
						loaded_rom30 ? loaded_rom30 : "(unknown)",
						(unsigned)rom30_len);
			memset(IPL, 0xff, ROM30_BANK_SIZE);
			rom30_len = 0;
		}
		else if (rom30_len > 0 && WinX68k_rom30_is_dummy_bank(IPL, rom30_len))
		{
			if (log_cb)
				log_cb(RETRO_LOG_WARN,
						"[PX68K] X68030: %s (%u bytes) is a placeholder image "
						"(00 FC 00 70 at $FCE000) — ignored; need real rom30.dat dump.\n",
						loaded_rom30 ? loaded_rom30 : "(unknown)",
						(unsigned)rom30_len);
			memset(IPL, 0xff, ROM30_BANK_SIZE);
			rom30_len = 0;
		}
		else if (rom30_len > 0)
		{
			if (log_cb)
				log_cb(RETRO_LOG_INFO,
						"[PX68K] X68030: loaded ROM30 %s (%u bytes) -> $FC0000 area\n",
						loaded_rom30 ? loaded_rom30 : "(unknown)",
						(unsigned)rom30_len);
		}
	}

	/*
	 * $FC0000-$FC1FFF is always scsiinrom on real hardware.  Refresh from
	 * scsiinrom.dat only when rom30.dat does not already supply a matching
	 * image there, since the two revisions are not interchangeable.
	 */
	if (WinX68k_rom30_has_scsiinrom(IPL, rom30_len))
	{
		if (log_cb)
			log_cb(RETRO_LOG_INFO,
					"[PX68K] X68030: rom30.dat supplies SCSIINROM rev $%04X at $FC0000; "
					"keeping it instead of overlaying scsiinrom.dat\n",
					(unsigned)(((unsigned)IPL[0x2a] << 8) | IPL[0x2b]));
		scsiin_len = SCSIINROM_SIZE;
	}
	else
	{
		for (i = 0; fp == 0 && i < NELEMENTS(SCSIINROMFILE); ++i)
		{
			fp = file_open_c((char *)SCSIINROMFILE[i]);
			if (fp != 0)
				loaded_scsiin = SCSIINROMFILE[i];
		}

		if (fp != 0)
		{
			scsiin_len = file_lread(fp, IPL, SCSIINROM_SIZE);
			file_close(fp);
			fp = 0;

			if (scsiin_len > 0)
			{
				if (scsiin_len < SCSIINROM_SIZE)
					memset(IPL + scsiin_len, 0xff, SCSIINROM_SIZE - scsiin_len);

				if (log_cb)
					log_cb(RETRO_LOG_INFO,
							"[PX68K] X68030: overlaid SCSIINROM %s (%u bytes) at $FC0000\n",
							loaded_scsiin ? loaded_scsiin : "(unknown)",
							(unsigned)scsiin_len);
			}
		}
		else if (rom30_len >= ROM30_BANK_SIZE && log_cb)
			log_cb(RETRO_LOG_INFO,
					"[PX68K] X68030: using rom30.dat only (no scsiinrom.dat overlay).\n");
	}

	if (scsiin_len == 0 && rom30_len < ROM30_BANK_SIZE)
	{
		memcpy(IPL, &IPL[0x20000], ROM30_BANK_SIZE);
		if (log_cb)
			log_cb(RETRO_LOG_WARN,
					"[PX68K] X68030: scsiinrom.dat / rom30.dat missing; mirrored IPLROM into $FC0000.\n");
	}

#if defined(PX68K_DUAL_CPU)
	g_x68030_rom.scsiin_loaded = (scsiin_len > 0);
	g_x68030_rom.rom30_full = (rom30_len >= ROM30_BANK_SIZE);
	g_x68030_rom.rom30_len = rom30_len;
#endif
}

static int WinX68k_LoadROMs(void)
{
	static const char *BIOSFILE_DEFAULT[] = {
		"iplrom.dat", "iplrom30.dat", "iplromco.dat", "iplromxv.dat"
	};
	static const char *BIOSFILE_030_FIRST[] = {
		"iplrom30.dat", "iplrom.dat", "iplromco.dat", "iplromxv.dat"
	};
	static const char *ROM30FILE[] = {
		"rom30.dat", "ROM30.DAT"
	};
	static const char *BIOSFILE_060TURBO[] = {
		"iplrom60.dat"
	};
	const char **biosfiles = BIOSFILE_DEFAULT;
	int nfiles = (int)NELEMENTS(BIOSFILE_DEFAULT);
	static const char FONTFILE[] = "cgrom.dat";
	static const char FONTFILETMP[] = "cgrom.tmp";
	void *fp;
	void *fp_rom30 = 0;
	int i;
	const char *loaded_bios = NULL;
	const char *loaded_rom30 = NULL;
	uint8_t tmp;
	uint8_t rom30_tmp[0x20000];
	int rom30_is_dummy = 0;
	int ipl60_full = 0;

	if (Config.Accel060turbo) {
		biosfiles = BIOSFILE_060TURBO;
		nfiles = (int)NELEMENTS(BIOSFILE_060TURBO);
	} else if ((Config.XVIMode & 3) == 3)
		biosfiles = BIOSFILE_030_FIRST;

	for (fp = 0, i = 0; fp == 0 && i < nfiles; ++i) {
		fp = file_open_c((char *)biosfiles[i]);
		if (fp != 0)
			loaded_bios = biosfiles[i];
	}

	if (fp == 0)
	{
		if (log_cb) {
			if (Config.Accel060turbo)
				log_cb(RETRO_LOG_ERROR,
				       "[PX68K] Error: iplrom60.dat is required for 060turbo "
				       "(python tools/make_iplrom60.py). Will not fall back to iplrom30.dat.\n");
			else
				log_cb(RETRO_LOG_ERROR, "[PX68K] Error: BIOS ROM image can't be found.\n");
		}
		return 0;
	}

	if (Config.Accel060turbo) {
		size_t sz = file_seek(fp, 0, FSEEK_END);
		file_seek(fp, 0, FSEEK_SET);
		if (sz >= 0x40000) {
			sz = WinX68k_read_file_full(fp, IPL, 0x40000);
			ipl60_full = 1;
			if (log_cb)
				log_cb(RETRO_LOG_INFO,
				       "[PX68K] Loaded dedicated 060turbo IPL %s (%u bytes) at $FC0000\n",
				       loaded_bios ? loaded_bios : "iplrom60.dat",
				       (unsigned)sz);
		} else {
			file_lread(fp, &IPL[0x20000], 0x20000);
			if (log_cb)
				log_cb(RETRO_LOG_INFO,
				       "[PX68K] Loaded BIOS ROM: %s (060turbo, 128KB at $FE0000; "
				       "SCSI bank from rom30/scsiinrom)\n",
				       loaded_bios ? loaded_bios : "iplrom60.dat");
		}
		file_close(fp);
	} else {
		file_lread(fp, &IPL[0x20000], 0x20000);
		file_close(fp);
		if (log_cb)
			log_cb(RETRO_LOG_INFO, "[PX68K] Loaded BIOS ROM: %s (XVIMode=%d)\n",
					loaded_bios ? loaded_bios : "(unknown)", Config.XVIMode & 3);
	}

#if defined(PX68K_DUAL_CPU)
	if ((Config.XVIMode & 3) == 3)
		g_x68030_rom.loaded_bios = loaded_bios;
#endif

	if ((Config.XVIMode & 3) == 3 && !ipl60_full)
		WinX68k_LoadROMs_X68030();
	else if ((Config.XVIMode & 3) != 3)
	{
	/* Optional ROM30 first-half image for X68000/XVI/Super (not X68030). */
	for (i = 0; fp_rom30 == 0 && i < NELEMENTS(ROM30FILE); ++i) {
		fp_rom30 = file_open_c((char *)ROM30FILE[i]);
		if (fp_rom30 != 0)
			loaded_rom30 = ROM30FILE[i];
	}

	if (fp_rom30 != 0) {
		file_lread(fp_rom30, rom30_tmp, 0x20000);
		file_close(fp_rom30);

		for (i = 0; i + 6 <= 0x20000 && i < 0x200; ++i) {
			if (memcmp(&rom30_tmp[i], "SCSIIN", 6) == 0) {
				rom30_is_dummy = 1;
				break;
			}
		}

		if (!rom30_is_dummy) {
			memcpy(IPL, rom30_tmp, 0x20000);
			if (log_cb)
				log_cb(RETRO_LOG_INFO, "[PX68K] Loaded ROM30 first half: %s\n",
						loaded_rom30 ? loaded_rom30 : "(unknown)");
		}
	}

	if (fp_rom30 == 0 || rom30_is_dummy) {
			WinX68k_SCSICheck();
			if (log_cb)
				log_cb(RETRO_LOG_INFO,
						rom30_is_dummy
						? "[PX68K] ROM30 looks like dummy SCSIINROM. Using synthesized $FC0000 area.\n"
						: "[PX68K] ROM30 first half not found. Using synthesized $FC0000 area.\n");
	}
	}

	/*
	 * Historical px68k layout: keep IPL bytes word-swapped for fetch paths.
	 * (Musashi in this codebase also assumes this memory image.)
	 */
	for (i = 0; i < 0x40000; i += 2) {
		tmp = IPL[i];
		IPL[i] = IPL[i + 1];
		IPL[i + 1] = tmp;
	}

	fp = file_open_c((char *)FONTFILE);
	if (fp == 0)
   {
		/* cgrom.tmp present? */
		fp = file_open_c((char *)FONTFILETMP);
		/* font creation XXX - Font ROM image can't be found */
		if (fp == 0)
			return 0;
	}
	file_lread(fp, FONT, 0xc0000);
	file_close(fp);

	if ((Config.XVIMode & 3) == 3)
		WinX68k_PatchX68030AfterROM();

	return 1;
}

/*
 * Post-load patches for X68030 (after IPL word-swap). Uses the same byte
 * packing as WinX68k_Reset vector reads / cpu_readmem24 on ROM.
 */
static void WinX68k_PatchX68030AfterROM(void)
{
	/* XEIJ map: X68030 FLOAT ROM is at $FCE000, not $FD0000 (XVI/older). */
	size_t flt = 0x00fce000u - 0x00fc0000u;
	size_t mc = 0x00ffffffu - 0x00fc0000u;
	size_t ram = 0x00ff09f8u - 0x00fc0000u;
	uint32_t ram_sz = Config.ram_size;
	int rom30_full = 0;
	int has_float = 0;

#if defined(PX68K_DUAL_CPU)
	rom30_full = g_x68030_rom.rom30_full;
#endif
	has_float = WinX68k_float_rom_usable(flt, rom30_full);
#if defined(PX68K_DUAL_CPU)
	/*
	 * rom30.dat may map real FLOAT ROM bytes at $FCE000, but Musashi 68030 has
	 * no X68030 external-FPU protocol — enabling execution disables F-line
	 * absorb and RTE stubs and causes immediate crashes.
	 */
	g_x68030_rom.float_image_detected = has_float;
	has_float = 0;
	px68k_x68030_has_float_rom = 0;
#endif

	/*
	 * $FCE000: BIOS JSR entry when FLOAT ROM is absent (RTS; NOP).
	 * $FCE008: illegal-instruction vector — advance stacked PC, RTE.
	 * F-line: 040fpu handlers absorb in Musashi.
	 */
	/* $FFFFFF machine type (X68030 = 0xDC, matches SysPort cputype). */
	if (mc + 1 < 0x40000u)
		IPL[mc ^ 1] = 0xdc;

	/* $FF09F8 main RAM size (IPL 1.6+ work area), same packing as reset vectors. */
	if (ram + 3 < 0x40000u)
	{
		IPL[ram + 1] = (uint8_t)((ram_sz >> 24) & 0xff);
		IPL[ram + 0] = (uint8_t)((ram_sz >> 16) & 0xff);
		IPL[ram + 3] = (uint8_t)((ram_sz >> 8) & 0xff);
		IPL[ram + 2] = (uint8_t)(ram_sz & 0xff);
	}

#if defined(PX68K_DUAL_CPU)
	WinX68k_AuditX68030ROMs();
#endif

	if (log_cb)
	{
		log_cb(RETRO_LOG_INFO,
				"[PX68K] X68030: native — machine=0xDC, RAM=%u bytes\n",
				(unsigned)ram_sz);
	}
}

static  void WinX68k_Cleanup(void)
{
	if (IPL)
		free(IPL);
	if (MEM)
		free(MEM);
	if (FONT)
		free(FONT);
	IPL  = NULL;
	MEM  = NULL;
	FONT = NULL;
	px68k_extmem_free();
}

void WinX68k_Reset(void)
{
   OPM_Reset();

#if defined(PX68K_DUAL_CPU)
   px68k_cpu_reset_boot();
#elif defined (HAVE_CYCLONE)
   m68000_reset();
   m68000_set_reg(M68K_A7, (IPL[0x30001]<<24)|(IPL[0x30000]<<16)|(IPL[0x30003]<<8)|IPL[0x30002]);
   m68000_set_reg(M68K_PC, (IPL[0x30005]<<24)|(IPL[0x30004]<<16)|(IPL[0x30007]<<8)|IPL[0x30006]);
#elif defined (HAVE_C68K)
   C68k_Reset(&C68K);
   C68k_Set_AReg(&C68K, 7, (IPL[0x30001]<<24)|(IPL[0x30000]<<16)|(IPL[0x30003]<<8)|IPL[0x30002]);
   C68k_Set_PC(&C68K, (IPL[0x30005]<<24)|(IPL[0x30004]<<16)|(IPL[0x30007]<<8)|IPL[0x30006]);
#elif defined (HAVE_MUSASHI)
   uint32_t boot_sp;
   uint32_t boot_pc;
   uint32_t alt_sp_fc = 0, alt_pc_fc = 0;
   uint32_t alt_sp_mid = 0, alt_pc_mid = 0;
   uint32_t chosen_tag = 0; /* 0=ff, 1=fc, 2=mid */
   m68k_pulse_reset();

   /* Legacy reset vectors from $FF0000 area (swapped IPL layout). */
   boot_sp = (IPL[0x30001]<<24)|(IPL[0x30000]<<16)|(IPL[0x30003]<<8)|IPL[0x30002];
   boot_pc = (IPL[0x30005]<<24)|(IPL[0x30004]<<16)|(IPL[0x30007]<<8)|IPL[0x30006];

   if ((Config.XVIMode & 3) == 3)
   {
      /* Alternative vectors from $FC0000 and $FE0000 regions. */
      alt_sp_fc  = (IPL[0x0001]<<24)|(IPL[0x0000]<<16)|(IPL[0x0003]<<8)|IPL[0x0002];
      alt_pc_fc  = (IPL[0x0005]<<24)|(IPL[0x0004]<<16)|(IPL[0x0007]<<8)|IPL[0x0006];
      alt_sp_mid = (IPL[0x20001]<<24)|(IPL[0x20000]<<16)|(IPL[0x20003]<<8)|IPL[0x20002];
      alt_pc_mid = (IPL[0x20005]<<24)|(IPL[0x20004]<<16)|(IPL[0x20007]<<8)|IPL[0x20006];

      /*
       * Some ROM30 fallback layouts place valid reset vectors outside $FF0000.
       * If the $FF0000 vector does not land in ROM, pick another candidate.
       */
      if (boot_pc < 0x00fc0000u || boot_pc > 0x00ffffffu)
      {
         if (alt_pc_fc >= 0x00fc0000u && alt_pc_fc <= 0x00ffffffu)
         {
            boot_sp = alt_sp_fc;
            boot_pc = alt_pc_fc;
            chosen_tag = 1;
         }
         else if (alt_pc_mid >= 0x00fc0000u && alt_pc_mid <= 0x00ffffffu)
         {
            boot_sp = alt_sp_mid;
            boot_pc = alt_pc_mid;
            chosen_tag = 2;
         }
      }
   }

   m68k_set_reg(M68K_REG_A7, boot_sp);
   m68k_set_reg(M68K_REG_PC, boot_pc);
   if (log_cb)
      log_cb(RETRO_LOG_INFO,
             "[PX68K] Reset vectors musashi: choose=%u sp=%08x pc=%08x ff=%08x/%08x fc=%08x/%08x mid=%08x/%08x\n",
             chosen_tag, boot_sp, boot_pc,
             (IPL[0x30001]<<24)|(IPL[0x30000]<<16)|(IPL[0x30003]<<8)|IPL[0x30002],
             (IPL[0x30005]<<24)|(IPL[0x30004]<<16)|(IPL[0x30007]<<8)|IPL[0x30006],
             alt_sp_fc, alt_pc_fc, alt_sp_mid, alt_pc_mid);
   /*
    * MAME boot.tr: iplrom30 ($FF0066 movec D0,VBR with D0=0) runs the real
    * X68030 with VBR=0 and installs illegal/F-line handlers at absolute $10/$2c.
    */
   m68k_set_reg(M68K_REG_VBR, 0);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */

   Memory_Init();
#if defined(PX68K_DUAL_CPU)
   if ((Config.XVIMode & 3) == 3)
   {
      /* VBR=0 native boot: iplrom30 installs its own vector table; do not seed
       * Plan B stubs into low RAM (they made vec3 point at $FC0200 -> $17b AE). */
   }
#endif
   CRTC_Init();
   DMA_Init();
   MFP_Init();
   FDC_Init();
#if defined(PX68K_DUAL_CPU)
   if ((Config.XVIMode & 3) == 3)
   {
      FDC_SetForceReady(1);
      MFP_RecheckInt();
   }
#endif
   FDD_Reset();
   SASI_Init();
   if ((Config.XVIMode & 3) == 3)
      SPC030_Init();
   SCSI_Init();
   IOC_Init();
   SCC_Init();
   PIA_Init();
   RTC_Init();
   TVRAM_Init();
   GVRAM_Init();
   BG_Init();
   Pal_Init();
   IRQH_Init();
   MIDI_Init();
   Keyboard_Init();

   m68000_ICountBk = 0;
   ICount = 0;

   DSound_Stop();
   SRAM_VirusCheck();
   DSound_Play();
}

extern char filepath[MAX_PATH];
static int pmain(int argc, char *argv[])
{
	strcpy(winx68k_dir, retro_system_conf);
	sprintf(winx68k_ini, "%s%cconfig", retro_system_conf, SLASH);

   file_setcd(winx68k_dir);

   LoadConfig();

#ifdef PX68K_FRONTEND
   /* Ignore stale FDD/HDD paths saved in keropi/config by desktop px68k. */
   px68k_frontend_clear_saved_media();
#endif
#if defined(PX68K_DUAL_CPU)
   if (px68k_musashi_wants_030())
      px68k_musashi_apply_machine();
   else
      px68k_frontend_apply_machine();
#elif defined(HAVE_MUSASHI)
   px68k_musashi_apply_machine();
#elif defined(PX68K_STANDALONE_FRONTEND)
   px68k_frontend_apply_machine();
#endif

   /* if available, use retro_browse_conf to set StartDir config */
   if (retro_browse_conf[0] != 0)
      strcpy(filepath, retro_browse_conf);

   if (!WinDraw_MenuInit())
   {
      WinX68k_Cleanup();
      WinDraw_Cleanup();
      return 1;
   }

   StatBar_Show(Config.WindowFDDStat);
   WinUI_Init();


   m68000_init();

   if (!WinX68k_LoadROMs())
   {
      WinX68k_Cleanup();
      WinDraw_Cleanup();
      exit (1);
   }
#ifdef PX68K_FRONTEND
   g_frontend_loaded_rom_xvi = Config.XVIMode & 3;
   g_frontend_loaded_accel = Config.Accel060turbo ? 1 : 0;
#endif

   /* before moving to WinDraw_Init() */
   Keyboard_Init();
   WinDraw_Init();

   ADPCM_Init();
#ifndef	NO_MERCURY
   Mcry_Init(winx68k_dir);
#endif

   FDD_Init();
#ifndef PX68K_FRONTEND
   SysPort_Init();
#endif
   Mouse_Init();
   Joystick_Init();
   SRAM_Init();

   ADPCM_SetVolume((uint8_t)Config.PCM_VOL);
   OPM_SetVolume((uint8_t)Config.OPM_VOL);
#ifndef	NO_MERCURY
   Mcry_SetVolume((uint8_t)Config.MCR_VOL);
#endif
   DSound_Play();

   /* apply defined command line settings (before CPU reset so media is known) */
   if (argc == 4 && argv[1][0] == '-' && argv[1][1] == 'h')
   {
      /* px68k -h <hdf> <fdd> — boot HDD with a floppy in drive 0 */
      strcpy(Config.HDImage[0], argv[2]);
      strcpy(Config.FDDImage[0], argv[3]);
      Config.FDDImage[1][0] = '\0';
   }
   else if (argc == 3 && argv[1][0] == '-' && argv[1][1] == 'h')
   {
      /* HDD only: drop stale floppies from config/ini so the previous FDD does not boot */
      Config.FDDImage[0][0] = '\0';
      Config.FDDImage[1][0] = '\0';
      strcpy(Config.HDImage[0], argv[2]);
      if (log_cb)
         log_cb(RETRO_LOG_INFO, "[PX68K] HDD image (SASI/SCSI): %s\n", Config.HDImage[0]);
   }
   else
   {
      switch (argc)
      {
         case 3:
            strcpy(Config.FDDImage[1], argv[2]);
         case 2:
            if (path_suffix_icase(argv[1], ".hdf") ||
                path_suffix_icase(argv[1], ".hds"))
            {
               Config.FDDImage[0][0] = '\0';
               Config.FDDImage[1][0] = '\0';
               strcpy(Config.HDImage[0], argv[1]);
               if (log_cb)
                  log_cb(RETRO_LOG_INFO, "[PX68K] HDD image (SASI/SCSI): %s\n", Config.HDImage[0]);
            }
            else
            {
               strcpy(Config.FDDImage[0], argv[1]);
#ifdef PX68K_FRONTEND
               px68k_frontend_prepare_fdd_only_boot();
#endif
            }
            break;
         case 0:
            /* start menu when running without content */
            /* menu_mode = menu_enter; */
            break;
      }
   }

#ifdef PX68K_FRONTEND
   if (px68k_frontend_launch_path())
      px68k_frontend_ensure_launch_disk_mounted();
   else
   {
      FDD_SetFD(0, Config.FDDImage[0], 0);
      FDD_SetFD(1, Config.FDDImage[1], 0);
   }
#else
   FDD_SetFD(0, Config.FDDImage[0], 0);
   FDD_SetFD(1, Config.FDDImage[1], 0);
#endif

   /* FIXME: actually, this sets initial register values rather than suppose to set soft-reset values */
   WinX68k_Reset();
   Timer_Init();

   MIDI_Init();
   MIDI_SetMimpiMap(Config.ToneMapFile);	/* ToneMap file usage */
   MIDI_EnableMimpiDef(Config.ToneMap);

#ifdef PX68K_FRONTEND
   g_pmain_done = 1;
#endif

   return 1;
}

static int pre_main(void)
{
   int i = 0;
   int Only1Arg;

   for (i = 0; i < 64; i++)
      xargv_cmd[i] = NULL;

   if (no_content)
   {
      PARAMCOUNT = 0;
      goto run_pmain;
   }

   Only1Arg = (strcmp(ARGUV[0], "px68k") == 0) ? 0 : 1;

   if (Only1Arg)
   {
      int cfgload = 0;

      Add_Option("px68k");

      if (path_suffix_icase(RPATH, ".hdf") ||
          path_suffix_icase(RPATH, ".hds"))
      {
         Add_Option("-h");
         cfgload = 1;
         if (log_cb)
            log_cb(RETRO_LOG_INFO, "[PX68K] auto -h for HDD image: %s\n", RPATH);
      }

      Add_Option(RPATH);
   }
   else
   {
      /* Pass all cmdline args */
      for (i = 0; i < ARGUC; i++)
         Add_Option(ARGUV[i]);
   }

   for (i = 0; i < PARAMCOUNT; i++)
      xargv_cmd[i] = (char*)(XARGV[i]);

run_pmain:
   pmain(PARAMCOUNT, (char **)xargv_cmd);

   if (PARAMCOUNT)
      xargv_cmd[PARAMCOUNT - 2] = NULL;
   
   return 0;
}

static void retro_set_controller_descriptors(void)
{
   unsigned i;
   unsigned size = 16;

   for (i = 0; i < (2 * size); i++)
      input_descs[i] = input_descs_null[0];

   if (joypad1 && joypad2)
   {
      for (i = 0; i < (2 * size); i++)
      {
         if (i < size)
            input_descs[i] = input_descs_p1[i];
         else
            input_descs[i] = input_descs_p2[i - size];
      }
   }
   else if (joypad1 || joypad2)
   {
      for (i = 0; i < size; i++)
      {
         if (joypad1)
            input_descs[i] = input_descs_p1[i];
         else
            input_descs[i] = input_descs_p2[i];
      }
   }
   else
      input_descs[0] = input_descs_null[0];
   environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, &input_descs);
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
   if (port >= 2)
      return;

   switch (device)
   {
      case RETRO_DEVICE_JOYPAD:
         if (port == 0)
            joypad1 = true;
         if (port == 1)
            joypad2 = true;
         break;
      case RETRO_DEVICE_KEYBOARD:
         if (port == 0)
            joypad1 = false;
         if (port == 1)
            joypad2 = false;
         break;
      case RETRO_DEVICE_NONE:
         if (port == 0)
            joypad1 = false;
         if (port == 1)
            joypad2 = false;
         break;
      default:
         if (log_cb)
            log_cb(RETRO_LOG_ERROR, "[libretro]: Invalid device, setting type to RETRO_DEVICE_JOYPAD ...\n");
   }
   log_cb(RETRO_LOG_INFO, "Set Controller Device: %d, Port: %d %d %d\n", device, port, joypad1, joypad2);
   retro_set_controller_descriptors();
}

void retro_set_environment(retro_environment_t cb)
{
   int nocontent = 1;

   static const struct retro_controller_description port[] = {
      { "RetroPad",              RETRO_DEVICE_JOYPAD },
      { "RetroKeyboard",         RETRO_DEVICE_KEYBOARD },
      { 0 },
   };

   static const struct retro_controller_info ports[] = {
      { port, 2 },
      { port, 2 },
      { NULL, 0 },
   };

   environ_cb = cb;
   cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)ports);
   cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &nocontent);

   libretro_supports_option_categories = 0;
   libretro_set_core_options(cb, &libretro_supports_option_categories);

#ifdef USE_LIBRETRO_VFS
   {
      vfs_iface_info.required_interface_version = 1;
      vfs_iface_info.iface                      = NULL;
      if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs_iface_info))
      {
         filestream_vfs_init(&vfs_iface_info);
	      path_vfs_init(&vfs_iface_info);
         dirent_vfs_init(&vfs_iface_info);
      }
   }
#endif
}

static void update_variables(int running)
{
   int i = 0, snd_opt = 0;
   char key[256] = {0};
   struct retro_variable var = {0};

   update_variable_midi_interface(running);

   strcpy(key, "px68k_joytype");
   var.key = key;
   for (i = 0; i < 2; i++)
   {
      key[strlen("px68k_joytype")] = '1' + i;
      var.value = NULL;
      if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      {
         int val = Config.JOY_TYPE[i];
         if (!(strcmp(var.value, "Default (2 Buttons)")))
            Config.JOY_TYPE[i] = PAD_2BUTTON;
         else if (!(strcmp(var.value, "CPSF-MD (8 Buttons)")))
            Config.JOY_TYPE[i] = PAD_CPSF_MD;
         else if (!(strcmp(var.value, "CPSF-SFC (8 Buttons)")))
            Config.JOY_TYPE[i] = PAD_CPSF_SFC;
         else if (!(strcmp(var.value, "Cyberstick (Digital)")))
            Config.JOY_TYPE[i] = PAD_CYBERSTICK_D;
         else if (!(strcmp(var.value, "Cyberstick (Analog)")))
            Config.JOY_TYPE[i] = PAD_CYBERSTICK_A;
         if (Config.JOY_TYPE[i] != val)
         {
            log_cb(RETRO_LOG_DEBUG, "player: %d type: %d\n", i + 1, Config.JOY_TYPE[i]);
            Joystick_Init();
         }
      }
   }

   var.key = "px68k_cpuspeed";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "10Mhz") == 0)
         Config.clockmhz = 10;
      else if (strcmp(var.value, "16Mhz") == 0)
         Config.clockmhz = 16;
      else if (strcmp(var.value, "25Mhz") == 0)
         Config.clockmhz = 25;
      else if (strcmp(var.value, "33Mhz (OC)") == 0)
         Config.clockmhz = 33;
#if defined(_WIN32) && defined(PX68K_STANDALONE_FRONTEND)
      else if (strcmp(var.value, "50Mhz (OC)") == 0)
         Config.clockmhz = 50;
      else if (strcmp(var.value, "75Mhz (OC)") == 0)
         Config.clockmhz = 75;
#endif
      else if (strcmp(var.value, "66Mhz (OC)") == 0)
         Config.clockmhz = 66;
      else if (strcmp(var.value, "100Mhz (OC)") == 0)
         Config.clockmhz = 100;
      else if (strcmp(var.value, "200Mhz (OC)") == 0)
         Config.clockmhz = 200;
   }

   var.key = "px68k_ramsize";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      int value = 0;
      if (strcmp(var.value, "1MB") == 0)
         value = 1;
      else if (strcmp(var.value, "2MB") == 0)
         value = 2;
      else if (strcmp(var.value, "3MB") == 0)
         value = 3;
      else if (strcmp(var.value, "4MB") == 0)
         value = 4;
      else if (strcmp(var.value, "5MB") == 0)
         value = 5;
      else if (strcmp(var.value, "6MB") == 0)
         value = 6;
      else if (strcmp(var.value, "7MB") == 0)
         value = 7;
      else if (strcmp(var.value, "8MB") == 0)
         value = 8;
      else if (strcmp(var.value, "9MB") == 0)
         value = 9;
      else if (strcmp(var.value, "10MB") == 0)
         value = 10;
      else if (strcmp(var.value, "11MB") == 0)
         value = 11;
      else if (strcmp(var.value, "12MB") == 0)
         value = 12;

      Config.ram_size = (value * 1024 * 1024);
   }

   var.key = "px68k_analog";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         opt_analog = false;
      if (!strcmp(var.value, "enabled"))
         opt_analog = true;
   }

   var.key    = "px68k_adpcm_vol";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      snd_opt = atoi(var.value);
      if (snd_opt != Config.PCM_VOL)
      {
         Config.PCM_VOL = snd_opt;
         ADPCM_SetVolume((uint8_t)Config.PCM_VOL);
      }
   }

   var.key    = "px68k_opm_vol";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      snd_opt = atoi(var.value);
      if (snd_opt != Config.OPM_VOL)
      {
         Config.OPM_VOL = snd_opt;
         OPM_SetVolume((uint8_t)Config.OPM_VOL);
      }
   }

#ifndef NO_MERCURY
   var.key    = "px68k_mercury_vol";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      snd_opt = atoi(var.value);
      if (snd_opt != Config.MCR_VOL)
      {
         Config.MCR_VOL = snd_opt;
         Mcry_SetVolume((uint8_t)Config.MCR_VOL);
      }
   }
#endif

   update_variable_disk_drive_swap();

   var.key    = "px68k_menufontsize";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "normal") == 0)
         Config.MenuFontSize = 0;
      else
         Config.MenuFontSize = 1;
   }

   var.key    = "px68k_joy1_select";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "XF1"))
         Config.joy1_select_mapping = KBD_XF1;
      else if (!strcmp(var.value, "XF2"))
         Config.joy1_select_mapping = KBD_XF2;
      else if (!strcmp(var.value, "XF3"))
         Config.joy1_select_mapping = KBD_XF3;
      else if (!strcmp(var.value, "XF4"))
         Config.joy1_select_mapping = KBD_XF4;
      else if (!strcmp(var.value, "XF5"))
         Config.joy1_select_mapping = KBD_XF5;
      else if (!strcmp(var.value, "F1"))
         Config.joy1_select_mapping = KBD_F1;
      else if (!strcmp(var.value, "F2"))
         Config.joy1_select_mapping = KBD_F2;
      else if (!strcmp(var.value, "OPT1"))
         Config.joy1_select_mapping = KBD_OPT1;
      else if (!strcmp(var.value, "OPT2"))
         Config.joy1_select_mapping = KBD_OPT2;
      else
         Config.joy1_select_mapping = 0;
   }

   var.key    = "px68k_save_fdd_path";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.save_fdd_path = 0;
      if (!strcmp(var.value, "enabled"))
         Config.save_fdd_path = 1;
   }

   var.key    = "px68k_save_hdd_path";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.save_hdd_path = 0;
      if (!strcmp(var.value, "enabled"))
         Config.save_hdd_path = 1;
   }

   var.key    = "px68k_rumble_on_disk_read";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         opt_rumble_enabled = false;
      if (!strcmp(var.value, "enabled"))
         opt_rumble_enabled = true;
   }

   /* PX68K Menu */

   var.key      = "px68k_joy_mouse";
   var.value    = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      int value = 0;
      if (!strcmp(var.value, "Joystick"))
         value = 0;
      else if (!strcmp(var.value, "Mouse"))
         value = 1;

      Config.JoyOrMouse = value;
      Mouse_StartCapture(value == 1);
   }

   var.key    = "px68k_vbtn_swap";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "TRIG1 TRIG2"))
         Config.VbtnSwap = 0;
      else if (!strcmp(var.value, "TRIG2 TRIG1"))
         Config.VbtnSwap = 1;
   }

   var.key    = "px68k_no_wait_mode";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.NoWaitMode = 0;
      else if (!strcmp(var.value, "enabled"))
         Config.NoWaitMode = 1;
   }

   var.key    = "px68k_frameskip";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      uint8_t prev = Config.FrameRate;
      if (!strcmp(var.value, "Auto Frame Skip"))
         Config.FrameRate = 7;
      else if (!strcmp(var.value, "1/2 Frame"))
         Config.FrameRate = 2;
      else if (!strcmp(var.value, "1/3 Frame"))
         Config.FrameRate = 3;
      else if (!strcmp(var.value, "1/4 Frame"))
         Config.FrameRate = 4;
      else if (!strcmp(var.value, "1/5 Frame"))
         Config.FrameRate = 5;
      else if (!strcmp(var.value, "1/6 Frame"))
         Config.FrameRate = 6;
      else if (!strcmp(var.value, "1/8 Frame"))
         Config.FrameRate = 8;
      else if (!strcmp(var.value, "1/16 Frame"))
         Config.FrameRate = 16;
      else if (!strcmp(var.value, "1/32 Frame"))
         Config.FrameRate = 32;
      else if (!strcmp(var.value, "1/60 Frame"))
         Config.FrameRate = 60;
      else if (!strcmp(var.value, "Full Frame"))
         Config.FrameRate = 1;
      if (log_cb && Config.FrameRate != prev)
         log_cb(RETRO_LOG_INFO, "[PX68K] frameskip applied: \"%s\" FrameRate=%u (was %u)\n",
                var.value, (unsigned)Config.FrameRate, (unsigned)prev);
   }

   var.key    = "px68k_fast_draw_opt";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.FastDrawMode = 0;
      else if (!strcmp(var.value, "enabled"))
         Config.FastDrawMode = 1;
   }

   var.key    = "px68k_null_video_on_skip";
   var.value  = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.NullVideoOnSkip = 0;
      else if (!strcmp(var.value, "enabled"))
         Config.NullVideoOnSkip = 1;
   }

   var.key     = "px68k_adjust_frame_rates";
   var.value   = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      int temp = Config.AdjustFrameRates;
      if (!strcmp(var.value, "disabled"))
         Config.AdjustFrameRates = 0;
      else if (!strcmp(var.value, "enabled"))
         Config.AdjustFrameRates = 1;

      if (running) /* minimize the chance of resetting av_info during startup */
         CHANGEAV_TIMING = CHANGEAV_TIMING || Config.AdjustFrameRates != temp;
   }

   var.key   = "px68k_audio_desync_hack";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Config.AudioDesyncHack = 0;
      else if (!strcmp(var.value, "enabled"))
         Config.AudioDesyncHack = 1;
   }

   var.key   = "px68k_text_off";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Debug_Text = 1;
      else if (!strcmp(var.value, "enabled"))
         Debug_Text = 0;
   }

   var.key   = "px68k_grp_off";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Debug_Grp = 1;
      else if (!strcmp(var.value, "enabled"))
         Debug_Grp = 0;
   }

   var.key   = "px68k_sp_off";
   var.value = NULL;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (!strcmp(var.value, "disabled"))
         Debug_Sp = 1;
      else if (!strcmp(var.value, "enabled"))
         Debug_Sp = 0;
   }
}

/************************************
 * libretro implementation
 ************************************/

void retro_get_system_info(struct retro_system_info *info)
{
#ifndef GIT_VERSION
#define GIT_VERSION ""
#endif
#ifndef PX68K_VERSION
#define PX68K_VERSION "0.15+"
#endif
   info->library_name     = "PX68K";
   info->library_version  = PX68K_VERSION GIT_VERSION;
   info->need_fullpath    = true;
   info->valid_extensions = "dim|img|d88|88d|hdm|dup|2hd|xdf|hdf|hds|cmd|m3u";
   info->block_extract    = false;
}


void retro_get_system_av_info(struct retro_system_av_info *info)
{
   /* FIXME handle PAL/NTSC */
   struct retro_game_geometry geom   = { retrow, retroh, 800, 600, 4.0 / 3.0 };
   struct retro_system_timing timing = { FRAMERATE, SOUNDRATE };
   info->geometry                    = geom;
   info->timing                      = timing;
}

static void frame_time_cb(retro_usec_t usec)
{
   total_usec += usec;
   /* -1 is reserved as an error code for unavailable a la stdlib clock() */
   if (total_usec == (unsigned int) -1)
      total_usec = 0;
}

static void setup_frame_time_cb(void)
{
   struct retro_frame_time_callback cb;

   cb.callback   = frame_time_cb;
   cb.reference  = ceil(1000000 / FRAMERATE);
   if (!environ_cb(RETRO_ENVIRONMENT_SET_FRAME_TIME_CALLBACK, &cb))
      total_usec = (unsigned int) -1;
   else if (total_usec == (unsigned int) -1)
      total_usec = 0;
}

#ifdef USE_NATIVE_SPRITE_IO
extern int NativeSpriteIO_StateAction(StateMem *sm, int load, int data_only);
#endif
#ifdef USE_NATIVE_3D_IO
extern void Native3DIO_Tick(double fps);
extern int Native3DIO_StateAction(StateMem *sm, int load, int data_only);
#endif

/* TODO/FIXME - implement savestates */
static unsigned px68k030_state_profile(void)
{
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
   return (Config.XVIMode & 3)==3 ? 1u : 0u;
#else
   return 0;
#endif
}
int StateAction(StateMem *sm, int load, int data_only)
{
   uint32_t profile_marker=0x30303030u|px68k030_state_profile();
   SFORMAT StateRegs[] =
   {
      SFARRAYN(MEM, MEM_SIZE, "RAM"),
      SFARRAYN(EXTMEM, px68k_extmem_active() ? px68k_extmem_size() : 0, "EXTRAM030"),
#if defined(M68K_EXPERIMENTAL_030_WALK) && M68K_EXPERIMENTAL_030_WALK
      SFVAR(px68k_supervisor_boundary),
#endif
      SFARRAYN(SRAM, 16384, "SRAM"),
      SFVAR(ICount),
      SFVAR(ClkUsed),
      SFVAR(VLINE),
      SFVAR(VLINE_TOTAL),

      SFVAR(tick),
      SFVAR(timercnt),
      SFVARN(profile_marker, "PX68K030PROFILE"),

      SFEND
   };

   int ret = 0, count = 0;

   ret = PX68KSS_StateAction(sm, load, data_only, StateRegs, "MAIN", false);
   ret &= m68000_StateAction(sm, load, data_only);
   ret &= GVRAM_StateAction(sm, load, data_only);
   ret &= TVRAM_StateAction(sm, load, data_only);
   ret &= CRTC_StateAction(sm, load, data_only);
   ret &= Pal_StateAction(sm, load, data_only);
   ret &= BG_StateAction(sm, load, data_only);
#ifdef USE_NATIVE_SPRITE_IO
   ret &= NativeSpriteIO_StateAction(sm, load, data_only);
#endif
#ifdef USE_NATIVE_3D_IO
   ret &= Native3DIO_StateAction(sm, load, data_only);
#endif
   ret &= DMAC_StateAction(sm, load, data_only);
   ret &= MFP_StateAction(sm, load, data_only);
   ret &= IRQH_StateAction(sm, load, data_only);
   ret &= SCC_StateAction(sm, load, data_only);
   ret &= FDC_StateAction(sm, load, data_only);
   ret &= FDD_StateAction(sm, load, data_only);
   ret &= SASI_StateAction(sm, load, data_only);

   ret &= RTC_StateAction(sm, load, data_only);
   ret &= PIA_StateAction(sm, load, data_only);
   ret &= SysPort_StateAction(sm, load, data_only);
   ret &= IOC_StateAction(sm, load, data_only);
   ret &= SRAM_StateAction(sm, load, data_only);

   /* sound-related states */
   ret &= dswin_StateAction(sm, load, data_only);
   ret &= ADPCM_StateAction(sm, load, data_only);
   ret &= MIDI_StateAction(sm, load, data_only);
   ret &= OPM_StateAction(sm, load, data_only);

   return ret;
}

static bool UsingFastSavestates(void)
{
   int flags;
   if (environ_cb(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &flags))
      return ((flags == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE) ||
            ((flags == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_BINARY)));
   return false;
}

size_t retro_serialize_size(void)
{
   StateMem st;

   st.data           = NULL;
   st.loc            = 0;
   st.len            = 0;
   st.malloced       = 0;
   st.initial_malloc = 0;
   st.fastsavestates = 0;

   if (!PX68KSS_SaveSM(&st, 0, 0, NULL, NULL, NULL))
      return 0;

   free(st.data);

   return st.len;
}

bool retro_serialize(void *data, size_t size)
{
   StateMem st;
   bool ret          = false;
   uint8_t *_dat     = (uint8_t*)malloc(size);

   if (!_dat)
      return false;

   st.data           = _dat;
   st.loc            = 0;
   st.len            = 0;
   st.malloced       = size;
   st.initial_malloc = 0;
   st.fastsavestates = UsingFastSavestates();

   ret = PX68KSS_SaveSM(&st, 0, 0, NULL, NULL, NULL);

   memcpy(data, st.data, size);
   free(st.data);

   return ret;
}

bool retro_unserialize(const void *data, size_t size)
{
   StateMem st;
   bool ret = false;

   st.data           = (uint8_t*)data;
   st.loc            = 0;
   st.len            = size;
   st.malloced       = 0;
   st.initial_malloc = 0;
   st.fastsavestates = UsingFastSavestates();

   /* Validate before StateAction can mutate RAM or CPU registers. */
   if (!PX68KSS_Check030Memory(data, size, st.fastsavestates,
                               px68k_extmem_active() ? px68k_extmem_size() : 0,
                               px68k030_state_profile()))
      return false;
   ret = PX68KSS_LoadSM(&st, 0, 0);

   return ret;
}

/* TODO/FIXME - implement cheats */
void retro_cheat_reset(void) { }
void retro_cheat_set(unsigned index, bool enabled, const char *code) { }

bool retro_load_game(const struct retro_game_info *info)
{
   no_content = 1;
   RPATH[0] = '\0';

   if (info && info->path)
   {
      const char *full_path = info->path;
      no_content            = 0;
      snprintf(RPATH, sizeof(RPATH), "%s", full_path);
      extract_directory(base_dir, info->path, sizeof(base_dir));

      if (!retro_load_game_internal(RPATH))
         return false;
   }

   /* alloc memory pointers */
   if (!WinX68k_Init())
      return false;
   
   /* alloc OPM-related pointers */
   if (!OPM_Init(4000000/*3579545*/))
      return false;

   return true;
}

bool retro_load_game_special(unsigned game_type, const struct retro_game_info
*info, size_t num_info) { return false; }

void retro_unload_game(void)
{
   RPATH[0]    = '\0';
   firstcall   = 1;
#ifdef PX68K_FRONTEND
   g_pmain_done = 0;
#endif
}

unsigned retro_get_region(void)
{
   return RETRO_REGION_NTSC;
}

unsigned retro_api_version(void)
{
   return RETRO_API_VERSION;
}

void *retro_get_memory_data(unsigned id)
{
   if ( id == RETRO_MEMORY_SYSTEM_RAM )
      return MEM;
   return NULL;
}

size_t retro_get_memory_size(unsigned id)
{
   if ( id == RETRO_MEMORY_SYSTEM_RAM )
      return 0xc00000;
    return 0;
}

void retro_init(void)
{
   struct retro_log_callback log;
   struct retro_rumble_interface rumble;
   enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_RGB565;
   const char *system_dir      = NULL;
   const char *content_dir     = NULL;
   const char *save_dir        = NULL;
   const char *browse_dir      = NULL;

   retro_system_conf[0] = 0;
   retro_browse_conf[0] = 0;

   if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
      log_cb = log.log;
   else
      log_cb = NULL;

   /* if defined, use the system directory */
   if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system_dir) && system_dir)
      retro_system_directory = system_dir;

   /* if defined, use the system directory */
   if (environ_cb(RETRO_ENVIRONMENT_GET_CONTENT_DIRECTORY, &content_dir) && content_dir)
      retro_content_directory = content_dir;

   /* If save directory is defined use it, otherwise use system directory */
   if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir) && save_dir)
      retro_save_directory = *save_dir ? save_dir : retro_system_directory;
   else
      /* make retro_save_directory the same in case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY is not implemented by the frontend */
      retro_save_directory = retro_system_directory;
   
   /* If browse directory is defined use it for StartDir config */
   if (environ_cb(RETRO_ENVIRONMENT_GET_FILE_BROWSER_START_DIRECTORY, &browse_dir) && browse_dir)
      retro_browse_directory = browse_dir;

   if (!retro_system_directory)
      strcpy(RETRO_DIR, ".");
   else
      strcpy(RETRO_DIR, retro_system_directory);

   sprintf(retro_system_conf, "%s%ckeropi", RETRO_DIR, SLASH);

   if (retro_browse_directory)
      strcpy(retro_browse_conf, retro_browse_directory);

   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
      exit(0);

   if (environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &rumble) && rumble.set_rumble_state)
      rumble_cb = rumble.set_rumble_state;

   libretro_supports_input_bitmasks = 0;
   if (environ_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL))
      libretro_supports_input_bitmasks = 1;

   disk_swap_interface_init();

   midi_interface_init();

   /* set sane defaults */
#ifdef PX68K_FRONTEND
   Config.save_fdd_path = 0;
   Config.save_hdd_path = 0;
#else
   Config.save_fdd_path = 1;
#endif
   Config.clockmhz      = 10;
   Config.ram_size      = 2 * 1024 *1024;
   Config.JOY_TYPE[0]   = 0;
   Config.JOY_TYPE[1]   = 0;

   update_variables(0);

   memset(Core_Key_State, 0, 512);
   memset(Core_old_Key_State, 0, sizeof(Core_old_Key_State));

   FRAMERATE = framerates[Config.AdjustFrameRates][VID_MODE];
   setup_frame_time_cb();
}

void retro_deinit(void)
{
   SRAM_UpdateBoot();

   OPM_Cleanup();
#ifndef	NO_MERCURY
   Mcry_Cleanup();
#endif

   Joystick_Cleanup();
   SRAM_Cleanup();
   FDD_Cleanup();
   MIDI_Cleanup();
   WinX68k_Cleanup();
   WinDraw_Cleanup();

   SaveConfig();
   libretro_supports_input_bitmasks    = 0;
   libretro_supports_midi_output       = 0;
   libretro_supports_option_categories = 0;
#ifdef PX68K_FRONTEND
   g_pmain_done = 0;
#endif
}

void retro_reset(void)
{
   WinX68k_Reset();
   if (Config.MIDI_SW && Config.MIDI_Reset)
	   MIDI_Reset();
}

static void rumble_frames(void)
{
   static int last_read_state;

   if (!rumble_cb)
      return;

   if (last_read_state != FDD_IsReading)
   {
      if (opt_rumble_enabled && FDD_IsReading)
      {
         rumble_cb(0, RETRO_RUMBLE_STRONG, 0x8000);
         rumble_cb(0, RETRO_RUMBLE_WEAK, 0x800);
      }
      else
      {
         rumble_cb(0, RETRO_RUMBLE_STRONG, 0);
         rumble_cb(0, RETRO_RUMBLE_WEAK, 0);
      }
   }

   last_read_state = FDD_IsReading;
}

typedef struct {
   uint16_t lrkey;
   uint8_t keycode;
} LRKCNV;

static const LRKCNV KeyTable[] = {
   { RETROK_ESCAPE,        0x01 }, /* ESC */
   { RETROK_1,             0x02 }, /* 1 ! */
   { RETROK_2,             0x03 }, /* 2 " */
   { RETROK_3,             0x04 }, /* 3 # */
   { RETROK_4,             0x05 }, /* 4 $ */
   { RETROK_5,             0x06 }, /* 5 % */
   { RETROK_6,             0x07 }, /* 6 & */
   { RETROK_7,             0x08 }, /* 7 ' */
   { RETROK_8,             0x09 }, /* 8 ( */
   { RETROK_9,             0x0a }, /* 9 ) */
   { RETROK_0,             0x0b }, /* 0 _ */
   { RETROK_MINUS,         0x0c }, /* - = */
   { RETROK_EQUALS,        0x0d }, /* ^ ~ */
   { RETROK_CARET,         0x0d }, /* ^ ~ */
   { RETROK_TILDE,         0x0d }, /* ^ ~ */
   { RETROK_BACKSLASH,     0x0e }, /* ¥ | */ /* yen symbol */
   { RETROK_BACKSPACE,     0x0f }, /* BS */

   { RETROK_TAB,           0x10 }, /* TAB */
   { RETROK_q,             0x11 }, /* q Q */
   { RETROK_w,             0x12 }, /* e Q */
   { RETROK_e,             0x13 }, /* e E */
   { RETROK_r,             0x14 }, /* r R */
   { RETROK_t,             0x15 }, /* t T */
   { RETROK_y,             0x16 }, /* y Y */
   { RETROK_u,             0x17 }, /* u U */
   { RETROK_i,             0x18 }, /* i I */
   { RETROK_o,             0x19 }, /* o O */
   { RETROK_p,             0x1a }, /* p P */
   { RETROK_BACKQUOTE,     0x1b }, /* @ ` */
   { RETROK_LEFTBRACKET,   0x1c }, /*[] ] } */
   { RETROK_RETURN,        0x1d }, /* RETURN */

   { RETROK_a,             0x1e }, /* a A */
   { RETROK_s,             0x1f }, /* s S */
   { RETROK_d,             0x20 }, /* d D */
   { RETROK_f,             0x21 }, /* f F */
   { RETROK_g,             0x22 }, /* g G */
   { RETROK_h,             0x23 }, /* h H */
   { RETROK_j,             0x24 }, /* j J */
   { RETROK_k,             0x25 }, /* k K */
   { RETROK_l,             0x26 }, /* l L */
   { RETROK_SEMICOLON,     0x27 }, /* ; + */
   { RETROK_QUOTE,         0x28 }, /* : * */
   { RETROK_COLON,         0x28 }, /* : * */
   { RETROK_ASTERISK,      0x28 }, /* : * */
   { RETROK_RIGHTBRACKET,  0x29 }, /* [ { */

   { RETROK_z,             0x2a }, /* z Z */
   { RETROK_x,             0x2b }, /* x X */
   { RETROK_c,             0x2c }, /* c C */
   { RETROK_v,             0x2d }, /* v V */
   { RETROK_b,             0x2e }, /* b B */
   { RETROK_n,             0x2f }, /* n N */
   { RETROK_m,             0x30 }, /* m M */
   { RETROK_COMMA,         0x31 }, /* , < */
   { RETROK_PERIOD,        0x32 }, /* . > */
   { RETROK_SLASH,         0x33 }, /* / ? */
   { RETROK_UNDERSCORE,    0x34 }, /* _ (RO key / underbar on JP keyboard) */

   { RETROK_SPACE,         0x35 }, /* SPACE */
   { RETROK_HOME,          0x36 }, /* HOME */
   { RETROK_DELETE,        0x37 }, /* DEL */
   { RETROK_PAGEDOWN,      0x38 }, /* ROLL UP */
   { RETROK_PAGEUP,        0x39 }, /* ROLL DOWN */
   { RETROK_END,           0x3a }, /* UNDO */
   { RETROK_LEFT,          0x3b }, /* ← */
   { RETROK_UP,            0x3c }, /* ↑ */
   { RETROK_RIGHT,         0x3d }, /* → */
   { RETROK_DOWN,          0x3e }, /* ↓ */

   { RETROK_CLEAR,         0x3f }, /* CLR */
   { RETROK_KP_DIVIDE,     0x40 }, /* / */
   { RETROK_KP_MULTIPLY,   0x41 }, /* * */
   { RETROK_KP_MINUS,      0x42 }, /* - */
   { RETROK_KP7,           0x43 }, /* 7 */
   { RETROK_KP8,           0x44 }, /* 8 */
   { RETROK_KP9,           0x45 }, /* 9 */
   { RETROK_KP_PLUS,       0x46 }, /* + */
   { RETROK_KP4,           0x47 }, /* 4 */
   { RETROK_KP5,           0x48 }, /* 5 */
   { RETROK_KP6,           0x49 }, /* 6 */
   { RETROK_KP_EQUALS,     0x4a }, /* = */
   { RETROK_KP1,           0x4b }, /* 1 */
   { RETROK_KP2,           0x4c }, /* 2 */
   { RETROK_KP3,           0x4d }, /* 3 */
   { RETROK_KP_ENTER,      0x4e }, /* ENTER */
   { RETROK_KP0,           0x4f }, /*  */
   { RETROK_KP_PERIOD,     0x51 }, /* . */

   { RETROK_PRINT,         0x52 }, /* symbol input (kigou) */
   { RETROK_SCROLLOCK,     0x53 }, /* registration (touroku) */
   { RETROK_F11,           0x54 }, /* HELP */
   { RETROK_CAPSLOCK,      0x5d }, /* CAPSLOCK */

   { RETROK_INSERT,        0x5e }, /* INSERT */
   { RETROK_BREAK,         0x61 },  /* BREAK */
   { RETROK_PAUSE,         0x61 },  /* BREAK (allow shift+break combo) */
   { RETROK_F1,            0x63},  /* F1 */
   { RETROK_F2,            0x64},  /* F2 */
   { RETROK_F3,            0x65},  /* F3 */
   { RETROK_F4,            0x66},  /* F4 */
   { RETROK_F5,            0x67},  /* F5 */
   { RETROK_F6,            0x68},  /* F6 */
   { RETROK_F7,            0x69},  /* F7 */
   { RETROK_F8,            0x6a},  /* F8 */
   { RETROK_F9,            0x6b},  /* F9 */
   { RETROK_F10,           0x6c},  /* F10 */


   { RETROK_LSHIFT,        0x70 }, /* SHIFT */
   { RETROK_RSHIFT,        0x70 }, /* SHIFT */
   { RETROK_LCTRL,         0x71 }, /* CTRL */
   { RETROK_RCTRL,         0x71 }, /* CTRL */
   { RETROK_LSUPER,        0x72 }, /* OPT.1 */
   { RETROK_RSUPER,        0x73 }, /* OPT.2 */
   { RETROK_LALT,          0x72 }, /* OPT.1 */
   { RETROK_RALT,          0x73 }, /* OPT.2 */
};

/* Direct X68000 key codes (libretro/arcl_direct_keys.h): keys with no
 * libretro key of their own, polled only when a frontend turns the path on. */
static const uint8_t DirectKeyCodes[] = {
   PX68K_X68K_KEY_KP_COMMA, PX68K_X68K_KEY_TOUROKU,
   PX68K_X68K_KEY_XF1, PX68K_X68K_KEY_XF2, PX68K_X68K_KEY_XF3, PX68K_X68K_KEY_XF4, PX68K_X68K_KEY_XF5,
   PX68K_X68K_KEY_KANA, PX68K_X68K_KEY_ROMAJI, PX68K_X68K_KEY_CODE,
   PX68K_X68K_KEY_HIRAGANA, PX68K_X68K_KEY_ZENKAKU, PX68K_X68K_KEY_COPY,
};
static int direct_keys_enabled = 0;

void px68k_set_direct_keys(int enabled)
{
   direct_keys_enabled = enabled ? 1 : 0;
}

static bool mbL = false, mbR = false;

void px68k_get_core_input(px68k_core_input_t *input)
{
   memcpy(input->keys, Core_old_Key_State, sizeof(input->keys));
   input->mouse_left  = mbL;
   input->mouse_right = mbR;
   Mouse_GetWaiting(&input->mouse_dx, &input->mouse_dy, &input->mouse_buttons);
}

void px68k_set_core_input(const px68k_core_input_t *input)
{
   memcpy(Core_old_Key_State, input->keys, sizeof(input->keys));
   mbL = input->mouse_left != 0;
   mbR = input->mouse_right != 0;
   Mouse_SetWaiting(input->mouse_dx, input->mouse_dy, input->mouse_buttons);
}

static void handle_retrok(void)
{
   int i;

#define KEYP(a, b)                                                            \
   {                                                                          \
      if (Core_Key_State[a] && Core_Key_State[a] != Core_old_Key_State[a])    \
      {                                                                       \
         log_cb(RETRO_LOG_DEBUG, "KeyDown: lrkey = %3d code = %02x\n", a, b); \
         send_keycode(b, 2);                                                  \
      }                                                                       \
      else if (!Core_Key_State[a] && Core_Key_State[a] != Core_old_Key_State[a]) \
      {                                                                       \
         log_cb(RETRO_LOG_DEBUG, "KeyUp: lrkey = %3d code = %02x\n", a, b);   \
         send_keycode(b, 1);                                                  \
      }                                                                       \
   }

   if(Core_Key_State[RETROK_F12] && Core_Key_State[RETROK_F12]!=Core_old_Key_State[RETROK_F12]  )
   {
      if (menu_mode == menu_out)
      {
         oldrw     = retrow;
         oldrh     = retroh;
         retrow    = 800;
         retroh    = 600;
         CHANGEAV  = 1;
         menu_mode = menu_enter;
         DSound_Stop();
      }
      else
      {
         CHANGEAV  = 1;
         retrow    = oldrw;
         retroh    = oldrh;
         DSound_Play();
         menu_mode = menu_out;
      }
   }

   if (Core_Key_State[RETROK_COMPOSE])
   {
      static const LRKCNV KeyTable1[] = {
         { RETROK_F1,      0x55 }, /* XF1 */
         { RETROK_F2,      0x56 }, /* XF2 */
         { RETROK_F3,      0x57 }, /* XF3 */
         { RETROK_F4,      0x58 }, /* XF4 */
         { RETROK_F5,      0x59 }, /* XF5 */
         { RETROK_F6,      0x5a }, /* KANA */
         { RETROK_F7,      0x5b }, /* ROMAN Alphabet */
         { RETROK_F8,      0x5c }, /* Enter code */
         { RETROK_F9,      0x5f }, /* Hiragana */
         { RETROK_F10,     0x60 }, /* Full-width */
      };
      int i;
      for (i = 0; i < NELEMENTS(KeyTable1); i++)
      {
         KEYP(KeyTable1[i].lrkey, KeyTable1[i].keycode);
      }
   }
   else
   {
      for (i = 0; i < NELEMENTS(KeyTable); i++)
         KEYP(KeyTable[i].lrkey, KeyTable[i].keycode);
   }
   
   /* Direct key codes: independent of COMPOSE, always the code itself. */
   if (direct_keys_enabled)
   {
      for (i = 0; i < NELEMENTS(DirectKeyCodes); i++)
         KEYP(PX68K_DIRECT_KEY(DirectKeyCodes[i]), DirectKeyCodes[i]);
   }

   /* only process kb_to_joypad map when its not zero, else button is used as
    * joypad select mode */
   if (Config.joy1_select_mapping)
      KEYP(RETROK_XFX, Config.joy1_select_mapping);
#undef KEYP
}

#define CLOCK_SLICE 200

/*  Core Main Loop */
static void WinX68k_Exec(void)
{
   int clk_total, clkdiv, usedclk, hsync, clk_next, clk_count, clk_line=0;
   int KeyIntCnt = 0, MouseIntCnt = 0;
   uint32_t t_start = timeGetTime(), t_end;
   clock_t c_start = clock();
   static int cbc_logged_once = 0;
   static int last_cbc = -1;
#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
   static unsigned int last_musashi_type = 0xffffffffu;
   static unsigned int last_pc = 0xffffffffu;
   static unsigned int same_pc_count = 0;
   static unsigned int exec_diag_ticks = 0;
#endif

   if(!(cpu_readmem24_dword(0xed0008) == Config.ram_size))
   {
      cpu_writemem24(0xe8e00d, 0x31); /* SRAM write permission */
      cpu_writemem24_dword(0xed0008, Config.ram_size); /* Define RAM amount */
   }

   /* BIOS/IOCSが機種判定結果を保持するとされる作業領域を監視する。 */
   {
      int cbc = cpu_readmem24(0x00000cbc) & 0xff;
      if (!cbc_logged_once || cbc != last_cbc)
      {

         cbc_logged_once = 1;
         last_cbc = cbc;
         if (log_cb)
            log_cb(RETRO_LOG_INFO, "[PX68K] BIOS work $00000CBC = 0x%02x\n", cbc);
      }
   }

#if defined(HAVE_MUSASHI) || defined(PX68K_DUAL_CPU)
   {
#if defined(PX68K_DUAL_CPU)
      const int musashi_diag = px68k_musashi_wants_030();
#else
      const int musashi_diag = 1;
#endif
      if (musashi_diag)
      {
      unsigned int ct = m68k_get_reg(NULL, M68K_REG_CPU_TYPE);
      if (ct != last_musashi_type)
      {
         const char *name = "INVALID";
         last_musashi_type = ct;
         switch (ct)
         {
         case M68K_CPU_TYPE_68000:  name = "68000"; break;
         case M68K_CPU_TYPE_68010:  name = "68010"; break;
         case M68K_CPU_TYPE_68EC020:name = "68EC020"; break;
         case M68K_CPU_TYPE_68020:  name = "68020"; break;
         case M68K_CPU_TYPE_68EC030:name = "68EC030"; break;
         case M68K_CPU_TYPE_68030:  name = "68030"; break;
         case M68K_CPU_TYPE_68EC040:name = "68EC040"; break;
         case M68K_CPU_TYPE_68LC040:name = "68LC040"; break;
         case M68K_CPU_TYPE_68040:  name = "68040"; break;
         case M68K_CPU_TYPE_SCC68070:name = "SCC68070"; break;
         default: break;
         }
         if (log_cb)
            log_cb(RETRO_LOG_INFO, "[PX68K] MUSASHI runtime CPU type = %s (%u)\n", name, ct);
      }

      /* CPU progress diagnostics: detect if execution is stuck at same PC. */
#if defined(PX68K_STANDALONE_FRONTEND)
      if (px68k_diag_enabled)
      {
         unsigned int pc = m68k_get_reg(NULL, M68K_REG_PC) & 0x00ffffffu;
         unsigned int ppc = m68k_get_reg(NULL, M68K_REG_PPC) & 0x00ffffffu;
         unsigned int sr = m68k_get_reg(NULL, M68K_REG_SR);
         unsigned int a7 = m68k_get_reg(NULL, M68K_REG_A7);
         unsigned int usp = m68k_get_reg(NULL, M68K_REG_USP);
         unsigned int isp = m68k_get_reg(NULL, M68K_REG_ISP);
         unsigned int vbr = m68k_get_reg(NULL, M68K_REG_VBR) & 0x00ffffffu;
         unsigned int ir = m68k_get_reg(NULL, M68K_REG_IR);
         unsigned int d0 = m68k_get_reg(NULL, M68K_REG_D0);
         unsigned int opw = 0;
         unsigned int vec_l6 = 0;
         unsigned int vec_ae = 0;
         unsigned int vec_l6_op = 0;
         unsigned int vec_ae_op = 0;
         unsigned int vec_l6_pc = 0;
         unsigned int vec_ae_pc = 0;
         uint32_t ram_end = Config.ram_size;

         if (ram_end > MEM_SIZE)
            ram_end = MEM_SIZE;

         if ((pc < ram_end) || (pc >= 0x00fc0000u && pc < 0x01000000u))
         {
            opw = ((unsigned int)cpu_readmem24(pc) << 8) |
                  (unsigned int)cpu_readmem24(pc + 1);
         }

         vec_l6 = cpu_readmem24_dword((0x1eu << 2) + vbr);
         vec_ae = cpu_readmem24_dword((0x03u << 2) + vbr);
         vec_l6_pc = vec_l6 & 0x00fffffeu;
         vec_ae_pc = vec_ae & 0x00fffffeu;

         if ((vec_l6_pc < ram_end) || (vec_l6_pc >= 0x00fc0000u && vec_l6_pc < 0x01000000u))
         {
            vec_l6_op = ((unsigned int)cpu_readmem24(vec_l6_pc) << 8) |
                        (unsigned int)cpu_readmem24(vec_l6_pc + 1);
         }
         if ((vec_ae_pc < ram_end) || (vec_ae_pc >= 0x00fc0000u && vec_ae_pc < 0x01000000u))
         {
            vec_ae_op = ((unsigned int)cpu_readmem24(vec_ae_pc) << 8) |
                        (unsigned int)cpu_readmem24(vec_ae_pc + 1);
         }
         unsigned int sp0 = ((unsigned int)cpu_readmem24(a7) << 8) |
                            (unsigned int)cpu_readmem24(a7 + 1);
         unsigned int sp1 = ((unsigned int)cpu_readmem24(a7 + 2) << 8) |
                            (unsigned int)cpu_readmem24(a7 + 3);
         unsigned int sp2 = ((unsigned int)cpu_readmem24(a7 + 4) << 8) |
                            (unsigned int)cpu_readmem24(a7 + 5);
         unsigned int sp3 = ((unsigned int)cpu_readmem24(a7 + 6) << 8) |
                            (unsigned int)cpu_readmem24(a7 + 7);

         exec_diag_ticks++;
         if (pc == last_pc)
            same_pc_count++;
         else
            same_pc_count = 0;
         last_pc = pc;

         if (log_cb && (exec_diag_ticks <= 8 || (exec_diag_ticks % 120) == 0 || same_pc_count == 180))
         {
            int cbc_now = cpu_readmem24(0x00000cbc) & 0xff;
            log_cb(RETRO_LOG_INFO,
                   "[PX68K] CPU diag: pc=%08x ppc=%08x op=%04x ir=%04x sr=%04x a7=%08x usp=%08x isp=%08x vbr=%08x d0=%08x cbc=%02x same_pc=%u v1e=%08x/%04x v03=%08x/%04x st=%04x/%04x/%04x/%04x\n",
                   pc, ppc, opw & 0xffffu, ir & 0xffffu, sr & 0xffffu, a7, usp, isp, vbr, d0, cbc_now & 0xff, same_pc_count,
                   vec_l6, vec_l6_op & 0xffffu, vec_ae, vec_ae_op & 0xffffu,
                   sp0 & 0xffffu, sp1 & 0xffffu, sp2 & 0xffffu, sp3 & 0xffffu);
         }
      }
#endif
      }
   }
#endif

#if defined(HAVE_C68K) || defined(PX68K_DUAL_CPU)
#if defined(PX68K_STANDALONE_FRONTEND)
   if (px68k_diag_enabled
#if defined(PX68K_DUAL_CPU)
       && !px68k_musashi_wants_030()
#endif
      )
   {
      static unsigned int c68k_last_pc = 0xffffffffu;
      static unsigned int c68k_same_pc = 0;
      static unsigned int c68k_diag_ticks = 0;
      unsigned int pc = m68000_get_reg(M68K_PC) & 0x00ffffffu;
      unsigned int sr = m68000_get_reg(M68K_SR) & 0xffffu;
      unsigned int a7 = m68000_get_reg(M68K_A7);
      unsigned int usp = m68000_get_reg(M68K_USP);
      unsigned int d0 = m68000_get_reg(M68K_D0);
      unsigned int vec43 = cpu_readmem24_dword(0x43u << 2);
      unsigned int vec45 = cpu_readmem24_dword(0x45u << 2);
      unsigned int opw = 0;
      uint32_t ram_end = Config.ram_size;

      if (ram_end > MEM_SIZE)
         ram_end = MEM_SIZE;
      if ((pc < ram_end) || (pc >= 0x00fc0000u && pc < 0x01000000u))
      {
         opw = ((unsigned int)cpu_readmem24(pc) << 8) |
               (unsigned int)cpu_readmem24(pc + 1);
      }

      c68k_diag_ticks++;
      if (pc == c68k_last_pc)
         c68k_same_pc++;
      else
         c68k_same_pc = 0;
      c68k_last_pc = pc;

      if (log_cb && (c68k_diag_ticks <= 12 || (c68k_diag_ticks % 60) == 0 || c68k_same_pc == 120))
      {
         int cbc_now = cpu_readmem24(0x00000cbc) & 0xff;
         log_cb(RETRO_LOG_INFO,
                "[PX68K] CPU diag: pc=%08x op=%04x sr=%04x a7=%08x usp=%08x d0=%08x "
                "cbc=%02x same_pc=%u st=%02x irq=%d vec43=%08x vec45=%08x MIDI_SW=%d IPRB=%02x\n",
                pc, opw & 0xffffu, sr, a7, usp, d0, cbc_now & 0xff, c68k_same_pc,
#if defined(HAVE_C68K)
                (unsigned)(C68K.Status & 0xffu), (int)C68K.IRQLine,
#else
                0u, 0,
#endif
                vec43, vec45, Config.MIDI_SW, (unsigned)MFP[MFP_IPRB]);
      }
   }
#endif
#endif

   if (Config.FrameRate != 7)
      DispFrame = (DispFrame + 1) % Config.FrameRate;
   else
   {				/* Auto Frame Skip */
      if (FrameSkipQueue)
      {
         if (FrameSkipCount > 15)
         {
            FrameSkipCount = 0;
            FrameSkipQueue++;
            DispFrame      = 0;
         }
         else
         {
            FrameSkipCount++;
            FrameSkipQueue--;
            DispFrame      = 1;
         }
      }
      else
      {
         FrameSkipCount    = 0;
         DispFrame         = 0;
      }
   }

   vline     = 0;
   clk_count = -ICount;
   clk_total = (CRTC_Regs[0x29] & 0x10) ? VSYNC_HIGH : VSYNC_NORM;
   {
      uint16_t vlines = VLINE_TOTAL ? VLINE_TOTAL : 567u;

   clk_total = (clk_total*Config.clockmhz)/10;
   clkdiv    = Config.clockmhz;


   if(clkdiv != old_clkdiv || Config.ram_size != old_ram_size)
   {
      old_clkdiv = clkdiv;
      old_ram_size = Config.ram_size;
   }

   ICount  += clk_total;
   clk_next = (clk_total/vlines);
   hsync    = 1;

   do
   {
      int m, n = (ICount > CLOCK_SLICE) ? CLOCK_SLICE : ICount;

      if ( hsync )
      {
         hsync    = 0;
         clk_line = 0;
         MFP_Int(0);
         if ((vline >= CRTC_VSTART) && (vline < CRTC_VEND))
         {
            VLINE = ((vline - CRTC_VSTART) * CRTC_VStep) / 2;
            if (VLINE >= 600u || VLINE > 1023u)
               VLINE = (uint32_t)-1;
         }
         else
            VLINE = (uint32_t)-1;
         if ((!(MFP[MFP_AER] & 0x40)) && (vline == CRTC_IntLine))
            MFP_Int(1);
         if (MFP[MFP_AER] & 0x10)
         {
            if (vline == CRTC_VSTART)
               MFP_Int(9);
         }
         else
         {
            if (CRTC_VEND >= VLINE_TOTAL)
            {
               if ((long)vline == (CRTC_VEND - VLINE_TOTAL))
                  MFP_Int(9);		/* Is it Exciting Hour? （TOTAL<VEND） */
            }
            else
            {
               if ((long)vline == (VLINE_TOTAL-1))
                  MFP_Int(9);		/* Is it Crazy Climber? */
            }
         }
      }

      {
#if defined (HAVE_CYCLONE) || defined(PX68K_DUAL_CPU)
         m68000_execute(n);
#elif defined (HAVE_C68K)
         C68k_Exec(&C68K, n);
#elif defined (HAVE_MUSASHI)
         m68k_execute(n);
#endif /* HAVE_C68K */ /* HAVE_MUSASHI */
         m          = (n-m68000_ICountBk);
         ClkUsed   += m*10;
         usedclk    = ClkUsed/clkdiv;
         clk_line  += usedclk;
         ClkUsed   -= usedclk*clkdiv;
         ICount    -= m;
         clk_count += m;
      }

      MFP_Timer(usedclk);
      RTC_Timer(usedclk);
#ifndef NO_MERCURY
      /*
       * Mercury DMA (ch2) gates on Mcry_IsReady() -> Mcry_SampleCnt. That was
       * only bumped in Mcry_PreUpdate(clk_line) once per horizontal segment,
       * after DMA_Exec(2) in the same slice — so DMA could spin forever at
       * boot or during driver init. Advance the Mercury clock every CPU slice.
       */
      Mcry_PreUpdate(usedclk);
      Mcry_MU4AdvanceCpuCycles((uint32_t)m);
#endif
      DMA_Exec(0);
      DMA_Exec(1);
      DMA_Exec(2);
      /*
       * PCM8++ (PCM8PP.TEC): driver uses DMA CH2 for Mercury; IOCS DMA is
       * assigned to CH3. Poll CH3 here like CH0–2 so IOCS/disk paths can finish.
       */
      DMA_Exec(3);

      if (clk_count >= clk_next)
      {
         MIDI_DelayOut((Config.MIDIAutoDelay)?(Config.BufferSize*5):Config.MIDIDelay);
         MFP_TimerA();
         if ((MFP[MFP_AER] & 0x40) && (vline == CRTC_IntLine))
            MFP_Int(1);
         if ( (!DispFrame) && (vline >= CRTC_VSTART) && (vline < CRTC_VEND)
               && VLINE != (uint32_t)-1 && VLINE < 600u && VLINE <= 1023u)
         {
            if ( CRTC_VStep==1 )
            {
               /* HighReso 256dot (read twice) */
               if ( vline%2 )
               {
                  if (!Config.FastDrawMode || TextDirtyLine[VLINE])
                     WinDraw_DrawLine();
               }
            }
            else if (CRTC_VStep == 4)
            {
               /* LowReso 512dot
                * draw twice per scanline (interlace) */
               if (!Config.FastDrawMode || TextDirtyLine[VLINE])
                  WinDraw_DrawLine();
               VLINE++;
               if (VLINE < 600u && VLINE <= 1023u)
               {
                  if (!Config.FastDrawMode || TextDirtyLine[VLINE])
                     WinDraw_DrawLine();
               }
            }
            else /* High 512dot / Low 256dot */
            {
               if (!Config.FastDrawMode || TextDirtyLine[VLINE])
                  WinDraw_DrawLine();
            }
         }

         ADPCM_PreUpdate(clk_line);
         OPM_Timer(clk_line);
         MIDI_Timer(clk_line);

         KeyIntCnt++;
         if (KeyIntCnt > (VLINE_TOTAL/4))
         {
            KeyIntCnt = 0;
            Keyboard_Int();
         }
         MouseIntCnt++;
         if (MouseIntCnt > (VLINE_TOTAL / 8))
         {
            MouseIntCnt = 0;
            SCC_IntCheck();
         }
         DSound_Send0(clk_line);

         vline++;
         clk_next  = (clk_total*(vline+1))/vlines;
         hsync     = 1;
      }

#if defined(PX68K_STANDALONE_FRONTEND)
      /*
       * Single-stepping: the CPU's own timeslice can be abandoned from the
       * instruction hook, but this loop would simply start another slice and
       * keep executing.  Leave the frame early so the machine really stops
       * where the debugger asked it to.  The remainder of the frame's device
       * timing is skipped, which is what freezing a machine costs.
       */
      if (px68k_debug_exec_break_pending())
         break;
#endif
   } while (vline < vlines);
   }

   if (CRTC_Mode & 2)
   {
      /* FastClr byte adjustment (PITAPAT) */
      if (CRTC_FastClr)
      {
         /* if FastClr=1 and CRTC_Mode&2 then end */
         CRTC_FastClr--;
         if (!CRTC_FastClr)
            CRTC_Mode &= 0xfd;
      }
      else
      {
         /* FastClr start */
         if (CRTC_Regs[0x29] & 0x10)
            CRTC_FastClr = 1;
         else
            CRTC_FastClr = 2;
         TVRAM_SetAllDirty();
         GVRAM_FastClear();
      }
   }

   FDD_SetFDInt();
   if (!DispFrame)
      WinDraw_Draw();
   else
   {
      /* 表示しないフレームでも、PRESENT 未使用モードのキューはフレーム単位で
       * 捨てる (FLUSH が来ないまま溜まると、次の表示フレームで古い分まで描かれる) */
#ifdef USE_NATIVE_3D_IO
      extern void Native3DIO_SkipFrame(void);
      Native3DIO_SkipFrame();
#endif
#ifdef USE_NATIVE_SPRITE_IO
      extern void NativeSpriteIO_SkipFrame(void);
      NativeSpriteIO_SkipFrame();
#endif
   }

   t_end = timeGetTime();
#if defined(PX68K_STANDALONE_FRONTEND)
   if (px68k_diag_enabled && log_cb)
   {
      /* Host cost of one emulated frame; budget is ~16ms (NORM) / ~14ms (HIGH).
       * clock() (ms resolution on MSVC) is used because timeGetTime() is a
       * seconds-granular fake in this tree.  Accumulated in clock ticks and
       * converted once per report so per-frame rounding doesn't drop time. */
      static uint32_t s_ft_acc, s_ft_max, s_ft_cnt;
      uint32_t ft = (uint32_t)(clock() - c_start);
      s_ft_acc += ft;
      if (ft > s_ft_max)
         s_ft_max = ft;
      if (++s_ft_cnt >= 512)
      {
         uint32_t total_ms = (uint32_t)((uint64_t)s_ft_acc * 1000u / CLOCKS_PER_SEC);
         log_cb(RETRO_LOG_INFO,
                "[PX68K] frame exec avg=%u.%02ums max=%ums over %u frames\n",
                total_ms / s_ft_cnt, (total_ms % s_ft_cnt) * 100u / s_ft_cnt,
                (uint32_t)((uint64_t)s_ft_max * 1000u / CLOCKS_PER_SEC), s_ft_cnt);
         s_ft_acc = s_ft_max = s_ft_cnt = 0;
      }
   }
#else
   (void)c_start;
#endif
   if ((int)(t_end - t_start) > ((CRTC_Regs[0x29] & 0x10) ? 14 : 16))
   {
      FrameSkipQueue += ((t_end - t_start) / ((CRTC_Regs[0x29] & 0x10) ? 14 : 16)) + 1;
      if (FrameSkipQueue > 100)
         FrameSkipQueue = 100;
   }
}

void retro_run(void)
{
   int i;
   int mouse_x, mouse_y, mouse_l, mouse_r;
   bool updated    = false;

   if (firstcall)
   {
      pre_main();
      firstcall     = 0;
      /* Initialization done */
      update_variables(0);
      soundbuf_size = SNDSZ;
      return;
   }

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
      update_variables(1);

   if (CHANGEAV || CHANGEAV_TIMING)
   {
      if (CHANGEAV_TIMING)
      {
         struct retro_system_av_info system_av_info;
         retro_get_system_av_info(&system_av_info);
         FRAMERATE                            = framerates[Config.AdjustFrameRates][VID_MODE];
         system_av_info.timing.fps            = FRAMERATE;
         environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &system_av_info);
         setup_frame_time_cb();
         CHANGEAV_TIMING                      = 0;
         CHANGEAV                             = 0;
      }
      if (CHANGEAV)
      {
         struct retro_system_av_info system_av_info;
         system_av_info.geometry.base_width   = retrow;
         system_av_info.geometry.base_height  = retroh;
         system_av_info.geometry.aspect_ratio = (float)4.0/3.0;
         environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &system_av_info);
         CHANGEAV                             = 0;
      }
      soundbuf_size                           = SNDSZ;
   }

   input_poll_cb();
   rumble_frames();

   FDD_IsReading = 0;

   if (     (menu_mode == menu_out)
         && (  Config.AudioDesyncHack
            || Config.NoWaitMode
            || Timer_GetCount()))
   {
      Joystick_Update(0, -1, 0);
      Joystick_Update(0, -1, 1);

#ifdef USE_NATIVE_3D_IO
      /* N3D の時刻 (エミュレート時刻) を 1 フレーム分進める */
      Native3DIO_Tick(FRAMERATE);
#endif
      WinX68k_Exec();
   }

   mouse_x       = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X);
   mouse_y       = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y);

   Mouse_Event(0, mouse_x, mouse_y);

   mouse_l       = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT);
   mouse_r       = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT);

   if(!mbL && mouse_l)
   {
      mbL         = true;
      Mouse_Event(1,1.0,0);
   }
   else if(mbL && !mouse_l)
   {
      mbL         = false;
      Mouse_Event(1,0,0);
   }
   if(!mbR && mouse_r)
   {
      mbR         = true;
      Mouse_Event(2,1.0,0);
   }
   else if(mbR && !mouse_r)
   {
      mbR         = false;
      Mouse_Event(2,0,0);
   }

   for(i = 0; i < 320; i++)
      Core_Key_State[i] = input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, i) ? 0x80: 0;

   Core_Key_State[RETROK_XFX] = 0;

   if (direct_keys_enabled)
   {
      for (i = 0; i < NELEMENTS(DirectKeyCodes); i++)
      {
         unsigned id = PX68K_DIRECT_KEY(DirectKeyCodes[i]);
         Core_Key_State[id] = input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, id) ? 0x80 : 0;
      }
   }

   /* Joypad Key for Menu */
   if (input_state_cb(0, RETRO_DEVICE_JOYPAD,0, RETRO_DEVICE_ID_JOYPAD_L2))
      Core_Key_State[RETROK_F12] = 0x80;

   if (input_state_cb(0, RETRO_DEVICE_JOYPAD,0, RETRO_DEVICE_ID_JOYPAD_R2))  /*Joypad key for touroku key in order to enable MIDI when preseed on start up in Wolfteam games*/
      Core_Key_State[RETROK_SCROLLOCK] = 0x80;

   if (Config.joy1_select_mapping)
   {
      /* Joypad Key for Mapping */
      if (input_state_cb(0, RETRO_DEVICE_JOYPAD,0,
               RETRO_DEVICE_ID_JOYPAD_SELECT))
         Core_Key_State[RETROK_XFX] = 0x80;
   }

   if(memcmp( Core_Key_State,Core_old_Key_State , sizeof(Core_Key_State) ) )
      handle_retrok();

   memcpy(Core_old_Key_State,Core_Key_State , sizeof(Core_Key_State) );

   if (menu_mode != menu_out)
   {
      int ret = 0;
      int key = 0;
      if (Core_Key_State[RETROK_RIGHT] || Core_Key_State[RETROK_PAGEDOWN])
         key |= JOY_RIGHT;
      if (Core_Key_State[RETROK_LEFT] || Core_Key_State[RETROK_PAGEUP])
         key |= JOY_LEFT;
      if (Core_Key_State[RETROK_UP])
         key |= JOY_UP;
      if (Core_Key_State[RETROK_DOWN])
         key |= JOY_DOWN;
      if (Core_Key_State[RETROK_z] || Core_Key_State[RETROK_RETURN])
         key |= JOY_TRG1;
      if (Core_Key_State[RETROK_x] || Core_Key_State[RETROK_BACKSPACE])
         key |= JOY_TRG2;

      Joystick_Update(1, key, 0);

      ret       = WinUI_Menu(menu_mode == menu_enter);
      menu_mode = menu_in;
      if (ret == WUM_MENU_END)
      {
         DSound_Play();
         menu_mode = menu_out;
      }
   }

   if (Config.AudioDesyncHack)
   {
      int nsamples = audio_samples_avail();
      if (nsamples > soundbuf_size)
         audio_samples_discard(nsamples - soundbuf_size);
   }
   raudio_callback(soundbuf, NULL, soundbuf_size << 2);

   if (libretro_supports_midi_output && midi_cb.output_enabled())
      midi_cb.flush();

#if defined(PX68K_STANDALONE_FRONTEND)
   if (px68k_diag_enabled && log_cb)
   {
      static unsigned int video_diag_ticks = 0;
      unsigned int nz = 0;
      unsigned int samples;
      unsigned int i;

      video_diag_ticks++;
      if (video_diag_ticks <= 10 || (video_diag_ticks % 120) == 0)
      {
         if (videoBuffer)
         {
            samples = retrow * retroh;
            if (samples > 800u * 600u)
               samples = 800u * 600u;
            for (i = 0; i < samples; i += 113)
            {
               if (videoBuffer[i] != 0)
                  nz++;
            }
         }
         log_cb(RETRO_LOG_INFO,
                "[PX68K] VIDEO: %ux%u contrast=%u vstart=%u vend=%u mode=%02x "
                "DispFrame=%u null_on_skip=%d nz_sample=%u\n",
                (unsigned)retrow, (unsigned)retroh,
                (unsigned)SysPort_GetContrast(),
                (unsigned)CRTC_VSTART, (unsigned)CRTC_VEND,
                (unsigned)CRTC_Mode,
                (unsigned)DispFrame,
                Config.NullVideoOnSkip ? 1 : 0,
                nz);
      }
   }
#endif

   audio_batch_cb((const int16_t*)soundbuf, soundbuf_size);
   /* TODO/FIXME - hardcoded pitch here */
   if (Config.NullVideoOnSkip && DispFrame)
      video_cb(NULL, retrow, retroh, 0);
   else
      video_cb(videoBuffer, retrow, retroh, /*retrow*/ 800 << 1);
}

