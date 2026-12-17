/*
 * Genesis Plus GX - Pandory DX front end (SDL 2.0.7)
 *
 * Replaces sdl/sdl2/main.c for the Pandory DX arcade cabinet (Rockchip RK3128, 4 x Cortex-A7, Mali-400, 640x480):
 *  - picture: the core renders 32-bit pixels, they go straight to a GPU texture (no SDL surface conversion); the
 *    texture upload and SDL_RenderPresent run on a thread of their own (one GL-context hand-over at start)
 *  - pace and frame skip: a frame that ends more than half a frame late leaves the NEXT picture undrawn (never two in
 *    a row); the core still runs every frame, so game logic and sound keep full speed
 *  - cabinet keys (arrows + A-F + 1/I for player 1, PgUp/PgDn/Home/End + K-P + 2/9 for player 2), 1+2 = menu
 *  - an in-app menu and ROM browser that need no keyboard; save states; SRAM / backup RAM saved per game
 *  - log lines for the device (renderer, audio, keys, profile)
 *
 * Environment switches (set in the launcher): GPGX_PROFILE=1, GPGX_FRAMESKIP=0, GPGX_RENDER_THREAD=0,
 * GPGX_VOLUME=0..100 (default 10), GPGX_ROM_DIR=<folder>, GPGX_WINDOWED=1 (PC testing).
 */

#include "SDL.h"

#include "shared.h"
#include "startfilter.h"
#include "font8x13.h"

#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <stdarg.h>

/* Host-native button test only (-DPANDORY_TEST, never in the device build; CLAUDE.md 8.7). The keys come from a script
 * (GPGX_TEST_KEYS="tick:scancode:d|u;...", GPGX_TEST_END=ticks). Real SDL key events are pushed; the keyboard state the
 * game reads is shadowed, because SDL does not change SDL_GetKeyboardState for events pushed by the program. */
#ifdef PANDORY_TEST
#include <stdio.h>
static Uint8 test_ks[SDL_NUM_SCANCODES];
static struct { int tick, sc, down; } test_steps[1024];
static int test_n, test_i, test_tick, test_end = 2000;
#define PDX_KEYSTATE() test_ks
static void test_parse(const char *s)
{
  char buf[4096], *tok, *save = NULL;
  snprintf(buf, sizeof(buf), "%s", s);
  for (tok = strtok_r(buf, ";", &save); tok && test_n < 1024; tok = strtok_r(NULL, ";", &save))
  {
    int t, sc; char d;
    if (sscanf(tok, "%d:%d:%c", &t, &sc, &d) == 3 && sc > 0 && sc < SDL_NUM_SCANCODES)
    {
      test_steps[test_n].tick = t; test_steps[test_n].sc = sc; test_steps[test_n].down = (d == 'd');
      test_n++;
    }
  }
}
#else
#define PDX_KEYSTATE() SDL_GetKeyboardState(NULL)
#endif

#define SCREEN_W 640
#define SCREEN_H 480
#define MENU_W   320
#define MENU_H   240
#define VBUF_W   720
#define VBUF_H   576
#define RING_SAMPLES (48000 * 2) /* one second of interleaved stereo */

int joynum = 0;
int log_error = 0;
int debug_on  = 0;

/* ------------------------------------------------------------------------------------------------------------- */
/* small helpers                                                                                                   */

static void plog(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  fflush(stderr);
}

static int env_int(const char *name, int def)
{
  const char *v = getenv(name);
  if (!v || !*v) return def;
  return atoi(v);
}

static double now_ms(void)
{
  return (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency();
}

/* ------------------------------------------------------------------------------------------------------------- */
/* settings                                                                                                        */

static int opt_profile, opt_frameskip, opt_thread, opt_windowed;
static int volume = 10; /* percent: the system mixer starts at its maximum on this device, so the game's own mix is turned down */

/* volume is kept in settings.cfg (in the game folder, the launcher's working folder) */
static int saved_volume = -1;

static void settings_load(void)
{
  FILE *fp = fopen("settings.cfg", "r");
  int v;
  if (fp)
  {
    if (fscanf(fp, "volume=%d", &v) == 1 && v >= 0 && v <= 100) volume = v;
    fclose(fp);
  }
  saved_volume = volume;
}

static void settings_save(void)
{
  FILE *fp;
  if (volume == saved_volume) return;
  fp = fopen("settings.cfg", "w");
  if (fp) { fprintf(fp, "volume=%d\n", volume); fclose(fp); }
  saved_volume = volume;
}

/* ------------------------------------------------------------------------------------------------------------- */
/* sound: the core's frame is pushed into a ring, SDL's callback drains it                                         */

static SDL_AudioDeviceID audio_dev;
static int audio_rate = 48000;
static int audio_ok;

static struct { int16 *buf; int rd, wr, count; } ring;
static int16 soundframe[4096];

static void audio_cb(void *userdata, Uint8 *stream, int len)
{
  int want = len / 2; /* samples */
  int n = ring.count < want ? ring.count : want;
  int i;
  int16 *out = (int16 *)stream;
  (void)userdata;
  for (i = 0; i < n; i++)
  {
    out[i] = ring.buf[ring.rd];
    ring.rd = (ring.rd + 1) % RING_SAMPLES;
  }
  ring.count -= n;
  for (; i < want; i++) out[i] = 0;
}

static void audio_push(const int16 *src, int n)
{
  int i, gain = volume * 256 / 100;
  if (!audio_ok) return;
  SDL_LockAudioDevice(audio_dev);
  /* too far ahead of the speaker (clock drift): drop the oldest */
  if (ring.count + n > 6144)
  {
    int drop = ring.count + n - 3072;
    if (drop > ring.count) drop = ring.count;
    ring.rd = (ring.rd + drop) % RING_SAMPLES;
    ring.count -= drop;
  }
  for (i = 0; i < n; i++)
  {
    ring.buf[ring.wr] = (int16)((src[i] * gain) >> 8);
    ring.wr = (ring.wr + 1) % RING_SAMPLES;
  }
  ring.count += n;
  SDL_UnlockAudioDevice(audio_dev);
}

static void audio_clear(void)
{
  if (!audio_ok) return;
  SDL_LockAudioDevice(audio_dev);
  ring.rd = ring.wr = ring.count = 0;
  SDL_UnlockAudioDevice(audio_dev);
}

static void audio_start(void)
{
  SDL_AudioSpec want, have;
  if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) { plog("audio: init failed: %s", SDL_GetError()); return; }
  SDL_zero(want);
  want.freq = 48000; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = audio_cb;
  audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
  if (!audio_dev) { plog("audio: open failed: %s", SDL_GetError()); return; }
  ring.buf = (int16 *)calloc(RING_SAMPLES, sizeof(int16));
  if (!ring.buf) { SDL_CloseAudioDevice(audio_dev); return; }
  audio_rate = have.freq;
  audio_ok = 1;
  plog("audio: opened, device %d Hz, %d channels, %d frames a buffer (%s), volume %d%%",
       have.freq, have.channels, have.samples, SDL_GetCurrentAudioDriver(), volume);
}

/* ------------------------------------------------------------------------------------------------------------- */
/* picture: jobs for the picture thread (or drawn inline when there is no thread)                                  */

typedef struct
{
  int game, gw, gh;       /* a new game frame: gw x gh pixels in gpix */
  int menu;               /* draw the menu overlay from mpix */
  uint32 *gpix;
  uint32 *mpix;
} job_t;

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *game_tex, *menu_tex;
static int tex_w, tex_h, cur_w, cur_h;
static SDL_GLContext gl_ctx;
static uint32 *vbuf; /* the core's bitmap: VBUF_W x VBUF_H, 0xAARRGGBB */

static job_t jobs[2];
static int job_w, job_r;
static SDL_sem *sem_job, *sem_free, *sem_ready;
static SDL_Thread *pic_thread;
static volatile int pic_quit, pic_ok;
static volatile double pic_upload_ms, pic_present_ms; /* accumulated, for the profile line */

static void pic_draw(const job_t *j)
{
  double t0 = now_ms(), t1;
  if (j->game)
  {
    if (!game_tex || j->gw != tex_w || j->gh != tex_h)
    {
      if (game_tex) SDL_DestroyTexture(game_tex);
      SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1"); /* the filter is fixed at creation in SDL 2.0.7 */
      game_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, j->gw, j->gh);
      tex_w = j->gw; tex_h = j->gh;
    }
    if (game_tex) SDL_UpdateTexture(game_tex, NULL, j->gpix, j->gw * 4);
    cur_w = j->gw; cur_h = j->gh;
  }
  SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
  SDL_RenderClear(renderer);
  if (game_tex) SDL_RenderCopy(renderer, game_tex, NULL, NULL);
  if (j->menu && menu_tex)
  {
    SDL_UpdateTexture(menu_tex, NULL, j->mpix, MENU_W * 4);
    SDL_RenderCopy(renderer, menu_tex, NULL, NULL);
  }
  t1 = now_ms();
  SDL_RenderPresent(renderer);
  pic_upload_ms += t1 - t0;
  pic_present_ms += now_ms() - t1;
}

static int pic_thread_fn(void *arg)
{
  (void)arg;
  /* the one hand-over: the main thread released the context, this thread keeps it from now on */
  pic_ok = (SDL_GL_MakeCurrent(window, gl_ctx) == 0);
  if (!pic_ok) plog("picture thread: SDL_GL_MakeCurrent failed: %s", SDL_GetError());
  SDL_SemPost(sem_ready);
  if (!pic_ok) return 0;
  for (;;)
  {
    SDL_SemWait(sem_job);
    if (pic_quit) break;
    pic_draw(&jobs[job_r]);
    job_r ^= 1;
    SDL_SemPost(sem_free);
  }
  return 0;
}

static int video_start(void)
{
  Uint32 wflags = opt_windowed ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP;
  SDL_RendererInfo info;
  int i;

  if (SDL_InitSubSystem(SDL_INIT_VIDEO) < 0) { plog("video: init failed: %s", SDL_GetError()); return 0; }
  window = SDL_CreateWindow("Genesis Plus GX", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, SCREEN_W, SCREEN_H, wflags);
  if (!window) { plog("video: window failed: %s", SDL_GetError()); return 0; }
  renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
  if (!renderer) { plog("video: renderer failed: %s", SDL_GetError()); return 0; }
  SDL_GetRendererInfo(renderer, &info);
  plog("Renderer: %s%s", info.name, (info.flags & SDL_RENDERER_ACCELERATED) ? " (accelerated)" : "");
  SDL_RenderSetLogicalSize(renderer, SCREEN_W, SCREEN_H); /* 4:3, the GPU scales */
  SDL_ShowCursor(0);

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
  menu_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, MENU_W, MENU_H);
  if (menu_tex) SDL_SetTextureBlendMode(menu_tex, SDL_BLENDMODE_BLEND);

  vbuf = (uint32 *)calloc(VBUF_W * VBUF_H, sizeof(uint32));
  for (i = 0; i < 2; i++)
  {
    jobs[i].gpix = (uint32 *)calloc(VBUF_W * VBUF_H, sizeof(uint32));
    jobs[i].mpix = (uint32 *)calloc(MENU_W * MENU_H, sizeof(uint32));
  }
  if (!vbuf || !jobs[0].gpix || !jobs[1].gpix || !jobs[0].mpix || !jobs[1].mpix) { plog("video: out of memory"); return 0; }

  /* picture thread: needs a GL context to hand over (the dummy video driver has none) */
  gl_ctx = SDL_GL_GetCurrentContext();
  if (opt_thread && gl_ctx)
  {
    sem_job = SDL_CreateSemaphore(0);
    sem_free = SDL_CreateSemaphore(2);
    sem_ready = SDL_CreateSemaphore(0);
    SDL_GL_MakeCurrent(window, NULL);
    pic_thread = SDL_CreateThread(pic_thread_fn, "picture", NULL);
    if (pic_thread)
    {
      SDL_SemWait(sem_ready);
      if (!pic_ok) { SDL_WaitThread(pic_thread, NULL); pic_thread = NULL; }
    }
    if (!pic_thread) SDL_GL_MakeCurrent(window, gl_ctx); /* fall back to one thread */
  }
  plog("picture thread: %s", pic_thread ? "on" : "off (picture drawn on the emulation's thread)");
  return 1;
}

static void video_stop(void)
{
  if (pic_thread)
  {
    pic_quit = 1;
    SDL_SemPost(sem_job);
    SDL_WaitThread(pic_thread, NULL);
    pic_thread = NULL;
    SDL_GL_MakeCurrent(window, gl_ctx);
  }
  if (game_tex) SDL_DestroyTexture(game_tex);
  if (menu_tex) SDL_DestroyTexture(menu_tex);
  if (renderer) SDL_DestroyRenderer(renderer);
  if (window) SDL_DestroyWindow(window);
}

/* hand a picture over: the game's frame (if gw > 0) and/or the menu overlay (if mpix) */
static void pic_submit(int gw, int gh, const uint32 *menu_pixels)
{
  job_t *j;
  if (pic_thread)
  {
    SDL_SemWait(sem_free);
    j = &jobs[job_w];
  }
  else
  {
    j = &jobs[0];
  }
  j->game = (gw > 0);
  j->menu = (menu_pixels != NULL);
  if (gw > 0)
  {
    int y;
    j->gw = gw; j->gh = gh;
    for (y = 0; y < gh; y++) memcpy(j->gpix + y * gw, vbuf + y * VBUF_W, gw * 4);
  }
  if (menu_pixels) memcpy(j->mpix, menu_pixels, MENU_W * MENU_H * 4);
  if (pic_thread)
  {
    job_w ^= 1;
    SDL_SemPost(sem_job);
  }
  else
  {
    pic_draw(j);
  }
}

/* ------------------------------------------------------------------------------------------------------------- */
/* cabinet keys                                                                                                    */

enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_B1, K_B2, K_B3, K_B4, K_B5, K_B6, K_START, K_SELECT, K_COUNT };

static const SDL_Scancode keymap[2][K_COUNT] =
{
  { SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
    SDL_SCANCODE_A, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D, SDL_SCANCODE_E, SDL_SCANCODE_F,
    SDL_SCANCODE_1, SDL_SCANCODE_I },
  { SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_HOME, SDL_SCANCODE_END,
    SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_M, SDL_SCANCODE_N, SDL_SCANCODE_O, SDL_SCANCODE_P,
    SDL_SCANCODE_2, SDL_SCANCODE_9 }
};

static pdx_start_t start_f[2];
static int chord_latched, select_latched;
static int mask_until_released; /* after the menu closes: ignore buttons still held */
static int pad_dev[2] = { -1, -1 };

static int any_cabinet_key_down(const Uint8 *ks)
{
  int p, k;
  for (p = 0; p < 2; p++)
    for (k = 0; k < K_COUNT; k++)
      if (ks[keymap[p][k]]) return 1;
  return 0;
}

/* called by the core once a frame (osd_input_update) */
int sdl_input_update(void)
{
  const Uint8 *ks = PDX_KEYSTATE();
  int p;

  if (mask_until_released)
  {
    if (any_cabinet_key_down(ks))
    {
      for (p = 0; p < 2; p++) { pdx_start_cancel(&start_f[p]); if (pad_dev[p] >= 0) input.pad[pad_dev[p]] = 0; }
      return 1;
    }
    mask_until_released = 0;
  }

  for (p = 0; p < 2; p++)
  {
    const SDL_Scancode *k = keymap[p];
    uint16 pad = 0;
    int start = pdx_start_step(&start_f[p], ks[k[K_START]]);

    if (pad_dev[p] < 0) continue;

    if (ks[k[K_UP]]) pad |= INPUT_UP; else if (ks[k[K_DOWN]]) pad |= INPUT_DOWN;
    if (ks[k[K_LEFT]]) pad |= INPUT_LEFT; else if (ks[k[K_RIGHT]]) pad |= INPUT_RIGHT;
    if (ks[k[K_B1]]) { pad |= INPUT_A; if (system_hw & SYSTEM_SMS) pad |= INPUT_B; } /* Master System / Game Gear: A and B = button 1 */
    if (ks[k[K_B2]]) pad |= INPUT_B;
    if (ks[k[K_B3]]) pad |= INPUT_C;
    if (ks[k[K_B4]]) pad |= INPUT_X;
    if (ks[k[K_B5]]) pad |= INPUT_Y;
    if (ks[k[K_B6]]) pad |= INPUT_Z;
    if (ks[k[K_SELECT]]) pad |= INPUT_MODE;
    if (start) pad |= INPUT_START;
    input.pad[pad_dev[p]] = pad;
  }
  return 1;
}

/* ------------------------------------------------------------------------------------------------------------- */
/* game: load, saves                                                                                               */

static int game_loaded;
static char game_name[200];
static char game_path[600];
static char saves_dir[64] = "saves";
static uint8 sram_saved[0x10000];

static uint8 brm_format[0x40] =
{
  0x5f,0x5f,0x5f,0x5f,0x5f,0x5f,0x5f,0x5f,0x5f,0x5f,0x5f,0x00,0x00,0x00,0x00,0x40,
  0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
  0x53,0x45,0x47,0x41,0x5f,0x43,0x44,0x5f,0x52,0x4f,0x4d,0x00,0x01,0x00,0x00,0x00,
  0x52,0x41,0x4d,0x5f,0x43,0x41,0x52,0x54,0x52,0x49,0x44,0x47,0x45,0x5f,0x5f,0x5f
};

static void make_saves_dir(void)
{
  mkdir(saves_dir, 0755);
}

static void save_path(char *out, size_t n, const char *ext)
{
  snprintf(out, n, "%s/%s%s", saves_dir, game_name, ext);
}

static void set_game_name(const char *path)
{
  const char *b = strrchr(path, '/');
  char *dot;
  b = b ? b + 1 : path;
  snprintf(game_name, sizeof(game_name), "%s", b);
  dot = strrchr(game_name, '.');
  if (dot) *dot = 0;
  /* characters that do not belong in a file name */
  for (dot = game_name; *dot; dot++) if (*dot == '/' || *dot == ' ' || *dot == '\'') *dot = '_';
  snprintf(game_path, sizeof(game_path), "%s", path);
}

static void sram_load(void)
{
  char p[300];
  FILE *fp;
  if (!sram.on) return;
  save_path(p, sizeof(p), ".srm");
  fp = fopen(p, "rb");
  if (fp) { if (fread(sram.sram, 1, 0x10000, fp) == 0) { /* short file: keep what was read */ } fclose(fp); }
  memcpy(sram_saved, sram.sram, 0x10000);
}

static void sram_save(int force)
{
  char p[300];
  FILE *fp;
  if (!sram.on) return;
  if (!force && !memcmp(sram_saved, sram.sram, 0x10000)) return;
  make_saves_dir();
  save_path(p, sizeof(p), ".srm");
  fp = fopen(p, "wb");
  if (fp) { fwrite(sram.sram, 0x10000, 1, fp); fclose(fp); memcpy(sram_saved, sram.sram, 0x10000); }
}

static void brm_load(void)
{
  FILE *fp;
  char p[300];
  if (system_hw != SYSTEM_MCD) return;

  snprintf(p, sizeof(p), "%s/scd.brm", saves_dir);
  fp = fopen(p, "rb");
  if (fp) { if (fread(scd.bram, 0x2000, 1, fp) != 1) { /* keep */ } fclose(fp); }
  if (memcmp(scd.bram + 0x2000 - 0x20, brm_format + 0x20, 0x20))
  {
    memset(scd.bram, 0x00, 0x200);
    brm_format[0x10] = brm_format[0x12] = brm_format[0x14] = brm_format[0x16] = 0x00;
    brm_format[0x11] = brm_format[0x13] = brm_format[0x15] = brm_format[0x17] = (sizeof(scd.bram) / 64) - 3;
    memcpy(scd.bram + 0x2000 - 0x40, brm_format, 0x40);
  }

  if (scd.cartridge.id)
  {
    snprintf(p, sizeof(p), "%s/cart.brm", saves_dir);
    fp = fopen(p, "rb");
    if (fp) { if (fread(scd.cartridge.area, scd.cartridge.mask + 1, 1, fp) != 1) { /* keep */ } fclose(fp); }
    if (memcmp(scd.cartridge.area + scd.cartridge.mask + 1 - 0x20, brm_format + 0x20, 0x20))
    {
      memset(scd.cartridge.area, 0x00, scd.cartridge.mask + 1);
      brm_format[0x10] = brm_format[0x12] = brm_format[0x14] = brm_format[0x16] = (((scd.cartridge.mask + 1) / 64) - 3) >> 8;
      brm_format[0x11] = brm_format[0x13] = brm_format[0x15] = brm_format[0x17] = (((scd.cartridge.mask + 1) / 64) - 3) & 0xff;
      memcpy(scd.cartridge.area + scd.cartridge.mask + 1 - sizeof(brm_format), brm_format, sizeof(brm_format));
    }
  }
}

static void brm_save(void)
{
  FILE *fp;
  char p[300];
  if (system_hw != SYSTEM_MCD) return;
  make_saves_dir();
  if (!memcmp(scd.bram + 0x2000 - 0x20, brm_format + 0x20, 0x20))
  {
    snprintf(p, sizeof(p), "%s/scd.brm", saves_dir);
    fp = fopen(p, "wb");
    if (fp) { fwrite(scd.bram, 0x2000, 1, fp); fclose(fp); }
  }
  if (scd.cartridge.id && !memcmp(scd.cartridge.area + scd.cartridge.mask + 1 - 0x20, brm_format + 0x20, 0x20))
  {
    snprintf(p, sizeof(p), "%s/cart.brm", saves_dir);
    fp = fopen(p, "wb");
    if (fp) { fwrite(scd.cartridge.area, scd.cartridge.mask + 1, 1, fp); fclose(fp); }
  }
}

static void assign_pads(void)
{
  int d, n = 0;
  pad_dev[0] = pad_dev[1] = -1;
  for (d = 0; d < MAX_DEVICES && n < 2; d++)
  {
    if (input.dev[d] == NO_DEVICE) continue;
    if (input.dev[d] <= DEVICE_PAD2B) pad_dev[n++] = d;
    else plog("input: device %d is not a pad (type %d): the cabinet has no mouse or light gun, it is left alone", d, input.dev[d]);
  }
  plog("input: player 1 = device %d, player 2 = device %d", pad_dev[0], pad_dev[1]);
}

static void game_unload(void)
{
  if (!game_loaded) return;
  sram_save(1);
  brm_save();
  audio_shutdown();
  game_loaded = 0;
}

static double frame_ms = 1000.0 / 60.0;

static int game_load(const char *path)
{
  game_unload();
  memset(&bitmap, 0, sizeof(t_bitmap));
  bitmap.width  = VBUF_W;
  bitmap.height = VBUF_H;
  bitmap.pitch  = VBUF_W * 4;
  bitmap.data   = (uint8 *)vbuf;
  bitmap.viewport.changed = 3;
  memset(vbuf, 0, VBUF_W * VBUF_H * 4);

  set_game_name(path);
  if (!load_rom((char *)path))
  {
    plog("rom: could not load '%s'", path);
    return 0;
  }
  plog("rom: %s (%s)", path, (rominfo.international[0] != 0x20) ? rominfo.international : rominfo.domestic);

  audio_init(audio_rate, 0);
  system_init();
  make_saves_dir();
  brm_load();
  sram_load();
  system_reset();
  assign_pads();
  game_loaded = 1;
  frame_ms = 1000.0 / (snd.frame_rate > 1.0 ? snd.frame_rate : (vdp_pal ? 50.0 : 60.0));
  plog("system: hw %d, %s, %.2f frames a second", system_hw, vdp_pal ? "PAL" : "NTSC", 1000.0 / frame_ms);
  audio_clear();
  mask_until_released = 1;
  return 1;
}

static int state_slot = 1;
static char menu_msg[64];

static uint8 *state_buf;

static void state_save_slot(void)
{
  char p[300], ext[8];
  FILE *fp;
  int len;
  if (!game_loaded) return;
  if (!state_buf) state_buf = (uint8 *)malloc(STATE_SIZE);
  if (!state_buf) return;
  make_saves_dir();
  snprintf(ext, sizeof(ext), ".gp%d", state_slot);
  save_path(p, sizeof(p), ext);
  len = state_save(state_buf);
  fp = fopen(p, "wb");
  if (fp && fwrite(state_buf, len, 1, fp) == 1) snprintf(menu_msg, sizeof(menu_msg), "Saved slot %d", state_slot);
  else snprintf(menu_msg, sizeof(menu_msg), "Could not save slot %d", state_slot);
  if (fp) fclose(fp);
}

static void state_load_slot(void)
{
  char p[300], ext[8];
  FILE *fp;
  if (!game_loaded) return;
  if (!state_buf) state_buf = (uint8 *)malloc(STATE_SIZE);
  if (!state_buf) return;
  snprintf(ext, sizeof(ext), ".gp%d", state_slot);
  save_path(p, sizeof(p), ext);
  fp = fopen(p, "rb");
  if (!fp) { snprintf(menu_msg, sizeof(menu_msg), "Slot %d is empty", state_slot); return; }
  memset(state_buf, 0, STATE_SIZE);
  if (fread(state_buf, 1, STATE_SIZE, fp) > 0)
  {
    if (state_load(state_buf) > 0) snprintf(menu_msg, sizeof(menu_msg), "Loaded slot %d", state_slot);
    else snprintf(menu_msg, sizeof(menu_msg), "Slot %d is not for this game", state_slot);
    bitmap.viewport.changed = 3;
  }
  fclose(fp);
  audio_clear();
}

/* ------------------------------------------------------------------------------------------------------------- */
/* menu and ROM browser                                                                                            */

enum { MENU_OFF, MENU_MAIN, MENU_BROWSE };
enum { MI_RESUME, MI_LOAD, MI_SAVE, MI_LOADSTATE, MI_RESET, MI_VOLUME, MI_QUIT, MI_COUNT };

static int menu_mode = MENU_OFF;
static int menu_sel;
static int running = 1;
static uint32 menu_pix[MENU_W * MENU_H];

typedef struct { char name[256]; int dir; } entry_t;
static entry_t *entries;
static int n_entries, browse_sel, browse_top;
static char browse_dir[600] = ".";

static void draw_rect(int x, int y, int w, int h, uint32 c)
{
  int i, j;
  for (j = y; j < y + h; j++)
    for (i = x; i < x + w; i++)
      if (i >= 0 && i < MENU_W && j >= 0 && j < MENU_H) menu_pix[j * MENU_W + i] = c;
}

static void draw_text(int x, int y, const char *s, uint32 c, int max_cols)
{
  int col = 0;
  for (; *s && col < max_cols; s++, col++)
  {
    int ch = (unsigned char)*s, r, b;
    if (ch < 32 || ch > 126) ch = '?';
    for (r = 0; r < 13; r++)
    {
      unsigned char bits = font8x13[ch - 32][r];
      for (b = 0; b < 8; b++)
      {
        int px = x + col * 8 + b, py = y + r;
        if ((bits & (0x80 >> b)) && px >= 0 && px < MENU_W && py >= 0 && py < MENU_H) menu_pix[py * MENU_W + px] = c;
      }
    }
  }
}

static void draw_line(int row, const char *s, int selected)
{
  int y = 4 + row * 14;
  if (selected) draw_rect(6, y - 1, MENU_W - 12, 14, 0xFFE0E0E0);
  draw_text(10, y, s, selected ? 0xFF101010 : 0xFFE0E0E0, 38);
}

static int rom_ext_ok(const char *n)
{
  static const char *ext[] = { ".md", ".bin", ".gen", ".smd", ".mdx", ".sms", ".gg", ".sg", ".sc", ".zip", ".cue", ".chd", ".iso", ".gz", NULL };
  const char *dot = strrchr(n, '.');
  int i;
  if (!dot) return 0;
  for (i = 0; ext[i]; i++) if (!strcasecmp(dot, ext[i])) return 1;
  return 0;
}

static int entry_cmp(const void *a, const void *b)
{
  const entry_t *x = (const entry_t *)a, *y = (const entry_t *)b;
  if (!strcmp(x->name, "..")) return -1;
  if (!strcmp(y->name, "..")) return 1;
  if (x->dir != y->dir) return y->dir - x->dir;
  return strcasecmp(x->name, y->name);
}

static void browse_scan(void)
{
  DIR *d;
  struct dirent *e;
  int cap = 256;
  free(entries);
  entries = (entry_t *)malloc(cap * sizeof(entry_t));
  n_entries = 0; browse_sel = 0; browse_top = 0;
  if (!entries) return;
  snprintf(entries[n_entries].name, 256, "..");
  entries[n_entries++].dir = 1;
  d = opendir(browse_dir);
  if (!d) return;
  while ((e = readdir(d)) != NULL)
  {
    char full[900];
    struct stat st;
    int isdir;
    if (e->d_name[0] == '.') continue;
    snprintf(full, sizeof(full), "%s/%s", browse_dir, e->d_name);
    if (stat(full, &st) != 0) continue;
    isdir = S_ISDIR(st.st_mode);
    if (!isdir && !rom_ext_ok(e->d_name)) continue;
    if (n_entries == cap)
    {
      entry_t *ne;
      cap *= 2;
      ne = (entry_t *)realloc(entries, cap * sizeof(entry_t));
      if (!ne) break;
      entries = ne;
    }
    snprintf(entries[n_entries].name, 256, "%s", e->d_name);
    entries[n_entries++].dir = isdir;
  }
  closedir(d);
  qsort(entries, n_entries, sizeof(entry_t), entry_cmp);
}

static void browse_up(void)
{
  char *slash = strrchr(browse_dir, '/');
  if (slash && slash != browse_dir) *slash = 0;
  else if (!strcmp(browse_dir, ".")) snprintf(browse_dir, sizeof(browse_dir), "..");
  else if (slash == browse_dir) browse_dir[1] = 0;
  else snprintf(browse_dir, sizeof(browse_dir), ".");
}

static void menu_open(int mode)
{
  menu_mode = mode;
  menu_sel = 0;
  menu_msg[0] = 0;
  pdx_start_cancel(&start_f[0]);
  pdx_start_cancel(&start_f[1]);
  sram_save(0);
  if (audio_ok) { SDL_PauseAudioDevice(audio_dev, 1); audio_clear(); }
  if (mode == MENU_BROWSE) browse_scan();
}

static void menu_close(void)
{
  menu_mode = MENU_OFF;
  pdx_start_cancel(&start_f[0]);
  pdx_start_cancel(&start_f[1]);
  settings_save();
  mask_until_released = 1; /* the buttons still held belong to the menu, not to the game */
  if (audio_ok) { audio_clear(); SDL_PauseAudioDevice(audio_dev, 0); }
}

static void menu_toggle(void)
{
  if (menu_mode == MENU_OFF) menu_open(game_loaded ? MENU_MAIN : MENU_BROWSE);
  else if (game_loaded) menu_close();
}

enum { NAV_NONE, NAV_UP, NAV_DOWN, NAV_LEFT, NAV_RIGHT, NAV_OK, NAV_BACK };

static int nav_of(SDL_Scancode sc)
{
  switch (sc)
  {
    case SDL_SCANCODE_UP: case SDL_SCANCODE_PAGEUP: return NAV_UP;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_PAGEDOWN: return NAV_DOWN;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_HOME: return NAV_LEFT;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_END: return NAV_RIGHT;
    case SDL_SCANCODE_A: case SDL_SCANCODE_K: case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: return NAV_OK;
    case SDL_SCANCODE_B: case SDL_SCANCODE_L: case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_ESCAPE: return NAV_BACK;
    default: return NAV_NONE;
  }
}

static int main_item_enabled(int i)
{
  if (!game_loaded) return (i == MI_LOAD || i == MI_VOLUME || i == MI_QUIT);
  return 1;
}

static void menu_key(SDL_Scancode sc)
{
  int nav = nav_of(sc);
  if (nav == NAV_NONE) return;

  if (menu_mode == MENU_MAIN)
  {
    int step = (nav == NAV_UP) ? -1 : 1;
    if (nav == NAV_UP || nav == NAV_DOWN)
    {
      do menu_sel = (menu_sel + step + MI_COUNT) % MI_COUNT; while (!main_item_enabled(menu_sel));
    }
    else if (nav == NAV_BACK) menu_close();
    else if (nav == NAV_LEFT || nav == NAV_RIGHT)
    {
      int d = (nav == NAV_LEFT) ? -1 : 1;
      if (menu_sel == MI_SAVE || menu_sel == MI_LOADSTATE) state_slot = (state_slot - 1 + d + 4) % 4 + 1;
      else if (menu_sel == MI_VOLUME) { volume += 5 * d; if (volume < 0) volume = 0; if (volume > 100) volume = 100; }
    }
    else if (nav == NAV_OK)
    {
      switch (menu_sel)
      {
        case MI_RESUME: menu_close(); break;
        case MI_LOAD: menu_open(MENU_BROWSE); break;
        case MI_SAVE: state_save_slot(); break;
        case MI_LOADSTATE: state_load_slot(); break;
        case MI_RESET: system_reset(); menu_close(); break;
        case MI_VOLUME: break;
        case MI_QUIT: running = 0; break;
      }
    }
  }
  else if (menu_mode == MENU_BROWSE)
  {
    if (nav == NAV_UP && browse_sel > 0) browse_sel--;
    else if (nav == NAV_DOWN && browse_sel < n_entries - 1) browse_sel++;
    else if (nav == NAV_LEFT) browse_sel = (browse_sel > 10) ? browse_sel - 10 : 0;
    else if (nav == NAV_RIGHT) browse_sel = (browse_sel + 10 < n_entries) ? browse_sel + 10 : n_entries - 1;
    else if (nav == NAV_BACK)
    {
      if (game_loaded) { menu_mode = MENU_MAIN; menu_sel = MI_LOAD; }
    }
    else if (nav == NAV_OK && browse_sel < n_entries)
    {
      entry_t *e = &entries[browse_sel];
      if (e->dir)
      {
        if (!strcmp(e->name, "..")) browse_up();
        else
        {
          size_t l = strlen(browse_dir);
          if (l + 1 + strlen(e->name) + 1 < sizeof(browse_dir)) snprintf(browse_dir + l, sizeof(browse_dir) - l, "/%s", e->name);
        }
        browse_scan();
      }
      else
      {
        char full[900];
        snprintf(full, sizeof(full), "%s/%s", browse_dir, e->name);
        if (game_load(full)) menu_close();
        else snprintf(menu_msg, sizeof(menu_msg), "Could not load that file");
      }
    }
    if (browse_sel < browse_top) browse_top = browse_sel;
    if (browse_sel >= browse_top + 14) browse_top = browse_sel - 13;
  }
}

static void menu_render(void)
{
  char line[96];
  int i;
  draw_rect(0, 0, MENU_W, MENU_H, 0xC0000000);
  draw_rect(4, 2, MENU_W - 8, MENU_H - 4, 0xE0181830);
  if (menu_mode == MENU_MAIN)
  {
    static const char *names[MI_COUNT] = { "Resume", "Load game...", "Save state", "Load state", "Reset", "Volume", "Quit" };
    draw_line(0, "GENESIS PLUS GX", 0);
    for (i = 0; i < MI_COUNT; i++)
    {
      if (i == MI_SAVE || i == MI_LOADSTATE) snprintf(line, sizeof(line), "%s  < slot %d >", names[i], state_slot);
      else if (i == MI_VOLUME) snprintf(line, sizeof(line), "%s  < %d%% >", names[i], volume);
      else snprintf(line, sizeof(line), "%s", names[i]);
      if (!main_item_enabled(i)) { draw_text(10, 4 + (i + 2) * 14, line, 0xFF707070, 38); continue; }
      draw_line(i + 2, line, i == menu_sel);
    }
    if (menu_msg[0]) draw_text(10, 4 + 11 * 14, menu_msg, 0xFFFFE060, 38);
    draw_text(10, MENU_H - 30, "Arrows: move   A: choose   B: back", 0xFFA0A0A0, 38);
    draw_text(10, MENU_H - 17, "Start 1 + Start 2: close the menu", 0xFFA0A0A0, 38);
  }
  else if (menu_mode == MENU_BROWSE)
  {
    snprintf(line, sizeof(line), "%s", browse_dir);
    draw_text(10, 4, "Choose a game", 0xFFFFE060, 38);
    draw_text(10, 4 + 14, line, 0xFFA0A0A0, 38);
    for (i = 0; i < 14 && browse_top + i < n_entries; i++)
    {
      entry_t *e = &entries[browse_top + i];
      snprintf(line, sizeof(line), e->dir ? "[%s]" : "%s", e->name);
      draw_line(i + 2, line, browse_top + i == browse_sel);
    }
    if (n_entries <= 1) draw_text(10, 4 + 3 * 14, "(no games here)", 0xFFA0A0A0, 38);
    if (menu_msg[0]) draw_text(10, MENU_H - 30, menu_msg, 0xFFFFE060, 38);
    draw_text(10, MENU_H - 17, "A: open   B: back   Left/Right: page", 0xFFA0A0A0, 38);
  }
}

/* ------------------------------------------------------------------------------------------------------------- */
/* main                                                                                                            */

static void load_boot_rom(void)
{
  FILE *fp;
  system_bios = 0;
  memset(boot_rom, 0xFF, sizeof(boot_rom));
  fp = fopen(MD_BIOS, "rb");
  if (fp != NULL)
  {
    int i;
    if (fread(boot_rom, 1, 0x800, fp) < 0x800) { /* a short file fails the header check below */ }
    fclose(fp);
    if (!memcmp((char *)(boot_rom + 0x120), "GENESIS OS", 10))
    {
      system_bios = SYSTEM_MD;
      for (i = 0; i < 0x800; i += 2) { uint8 t = boot_rom[i]; boot_rom[i] = boot_rom[i + 1]; boot_rom[i + 1] = t; }
      for (i = 0x800; i < 0x10000; i++) boot_rom[i] = boot_rom[i & 0x7ff];
    }
  }
}

static int key_log_count;

int main(int argc, char **argv)
{
  Uint64 freq;
  double deadline = 0.0, prof_start = 0.0;
  int skip_next = 0, skipped_last = 0, skipped_total = 0, frames = 0, prof_frames = 0, sram_tick = 0;
  double acc_emu = 0, acc_snd = 0, acc_pic = 0, acc_wait = 0;
  double up0 = 0, pr0 = 0;
  const char *rom_dir_env;
  int p;

  opt_profile   = env_int("GPGX_PROFILE", 0);
  opt_frameskip = env_int("GPGX_FRAMESKIP", 1);
  opt_thread    = env_int("GPGX_RENDER_THREAD", 1);
  opt_windowed  = env_int("GPGX_WINDOWED", 0);
#ifdef PANDORY_TEST
  {
    const char *ts = getenv("GPGX_TEST_KEYS"), *te = getenv("GPGX_TEST_END");
    if (ts) test_parse(ts);
    if (te) test_end = atoi(te);
  }
#endif
  settings_load();
  volume        = env_int("GPGX_VOLUME", volume); /* the environment wins over settings.cfg */
  if (volume < 0) volume = 0;
  if (volume > 100) volume = 100;
  plog("switches: frame skip %s, picture thread %s, profile %s (set GPGX_PROFILE=1 in the launcher), volume %d%%",
       opt_frameskip ? "on (1 in a row at most)" : "off", opt_thread ? "wanted" : "off", opt_profile ? "on" : "off", volume);

  error_init();
  set_config_defaults();
  for (p = 0; p < 2; p++) pdx_start_init(&start_f[p]);
  load_boot_rom();

  if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_EVENTS) < 0) { plog("SDL_Init failed: %s", SDL_GetError()); return 1; }
  if (!video_start()) return 1;
  audio_start();
  if (SDL_InitSubSystem(SDL_INIT_JOYSTICK) == 0) plog("Joysticks: %d", SDL_NumJoysticks());

  /* where the browser starts: the ROM's folder, GPGX_ROM_DIR, or the current folder */
  rom_dir_env = getenv("GPGX_ROM_DIR");
  if (argc > 1)
  {
    char *slash;
    snprintf(browse_dir, sizeof(browse_dir), "%s", argv[1]);
    slash = strrchr(browse_dir, '/');
    if (slash) *slash = 0; else snprintf(browse_dir, sizeof(browse_dir), ".");
  }
  else if (rom_dir_env && *rom_dir_env)
  {
    snprintf(browse_dir, sizeof(browse_dir), "%s", rom_dir_env);
  }
  if (argc > 1 && !game_load(argv[1])) menu_open(MENU_BROWSE);
  else if (argc <= 1) menu_open(MENU_BROWSE);

  freq = SDL_GetPerformanceFrequency();
  (void)freq;
  if (audio_ok && game_loaded) SDL_PauseAudioDevice(audio_dev, 0);
  deadline = now_ms();

  while (running)
  {
    SDL_Event ev;
#ifdef PANDORY_TEST
    /* this tick's scripted keys as real key events, then one state line for the checker */
    while (test_i < test_n && test_steps[test_i].tick <= test_tick)
    {
      SDL_Event te;
      int sc = test_steps[test_i].sc, dn = test_steps[test_i].down;
      test_i++;
      test_ks[sc] = (Uint8)dn;
      memset(&te, 0, sizeof(te));
      te.type = dn ? SDL_KEYDOWN : SDL_KEYUP;
      te.key.state = dn ? SDL_PRESSED : SDL_RELEASED;
      te.key.keysym.scancode = (SDL_Scancode)sc;
      SDL_PushEvent(&te);
    }
    printf("T %d menu %d sel %d p1 %04x p2 %04x\n", test_tick, menu_mode != MENU_OFF, menu_sel,
           pad_dev[0] >= 0 ? (unsigned)input.pad[pad_dev[0]] : 0xffffu,
           pad_dev[1] >= 0 ? (unsigned)input.pad[pad_dev[1]] : 0xffffu);
    fflush(stdout);
    if (++test_tick > test_end) { printf("T timeout\n"); return 3; }
#endif
    const Uint8 *ks;
    double t0, t1, t2, t3;

    /* events */
    while (SDL_PollEvent(&ev))
    {
      if (ev.type == SDL_QUIT) running = 0;
      else if (ev.type == SDL_KEYDOWN)
      {
        SDL_Scancode sc = ev.key.keysym.scancode;
        ks = PDX_KEYSTATE();
        if (!ev.key.repeat && key_log_count < 24)
        {
          key_log_count++;
          plog("key: scancode %d (%s)%s", (int)sc, SDL_GetScancodeName(sc), menu_mode ? ", the menu's" : "");
        }
        if (sc == SDL_SCANCODE_1 || sc == SDL_SCANCODE_2)
        {
          int other = ks[sc == SDL_SCANCODE_1 ? SDL_SCANCODE_2 : SDL_SCANCODE_1];
          if (pdx_chord_down(1, ev.key.repeat, other, &chord_latched))
          {
            pdx_start_cancel(&start_f[0]); pdx_start_cancel(&start_f[1]);
            menu_toggle();
          }
          continue;
        }
        if (sc == SDL_SCANCODE_I || sc == SDL_SCANCODE_9) /* Select 1 + Select 2 together: the same menu chord */
        {
          int other = ks[sc == SDL_SCANCODE_I ? SDL_SCANCODE_9 : SDL_SCANCODE_I];
          if (pdx_chord_down(1, ev.key.repeat, other, &select_latched))
          {
            pdx_start_cancel(&start_f[0]); pdx_start_cancel(&start_f[1]);
            menu_toggle();
            continue;
          }
        }
        if (menu_mode == MENU_OFF)
        {
          if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F1) menu_toggle(); /* a USB keyboard */
        }
        else menu_key(sc);
      }
    }
    ks = PDX_KEYSTATE();
    pdx_chord_release(ks[SDL_SCANCODE_1], ks[SDL_SCANCODE_2], &chord_latched);
    pdx_chord_release(ks[SDL_SCANCODE_I], ks[SDL_SCANCODE_9], &select_latched);

    if (menu_mode != MENU_OFF)
    {
      menu_render();
      pic_submit(0, 0, menu_pix);
      if (!pic_thread || 1) SDL_Delay(16);
      deadline = now_ms(); prof_frames = 0; prof_start = deadline;
      acc_emu = acc_snd = acc_pic = acc_wait = 0; skipped_total = 0; skip_next = 0;
      up0 = pic_upload_ms; pr0 = pic_present_ms;
      continue;
    }
    if (!game_loaded) { menu_open(MENU_BROWSE); continue; }

    /* one frame of the core (the core calls sdl_input_update) */
    t0 = now_ms();
    if (system_hw == SYSTEM_MCD) system_frame_scd(skip_next);
    else if ((system_hw & SYSTEM_PBC) == SYSTEM_MD) system_frame_gen(skip_next);
    else system_frame_sms(skip_next);
    t1 = now_ms();

    { int n = audio_update(soundframe) * 2; audio_push(soundframe, n); }
    t2 = now_ms();

    if (!skip_next)
    {
      int gw, gh;
      if (bitmap.viewport.changed & 1) bitmap.viewport.changed &= ~1;
      gw = bitmap.viewport.w + 2 * bitmap.viewport.x;
      gh = bitmap.viewport.h + 2 * bitmap.viewport.y;
      if (gw > VBUF_W) gw = VBUF_W;
      if (gh > VBUF_H) gh = VBUF_H;
      if (gw > 0 && gh > 0) pic_submit(gw, gh, NULL);
    }
    t3 = now_ms();

    /* pace, and the frame skip rule: more than half a frame late -> the next picture is not drawn, never two in a row */
    deadline += frame_ms;
    {
      double late = t3 - deadline;
      int want_skip = (late > frame_ms * 0.5) && opt_frameskip && !skipped_last;
      double w0 = t3;
      if (late > frame_ms * 5.0) deadline = t3; /* far behind (a pause, a load): do not try to catch up */
      if (!want_skip)
      {
        double rem;
        while ((rem = deadline - now_ms()) > 0.0)
        {
          if (rem > 2.0) SDL_Delay((Uint32)(rem - 1.0));
        }
      }
      acc_wait += now_ms() - w0;
      skipped_last = skip_next;
      skip_next = want_skip;
      if (skip_next) skipped_total++;
    }

    acc_emu += t1 - t0; acc_snd += t2 - t1; acc_pic += t3 - t2;
    frames++;
    prof_frames++;

    if (++sram_tick >= 600) { sram_tick = 0; sram_save(0); } /* every ~10 s: write the save RAM if it changed */

    if (opt_profile && prof_frames >= 120)
    {
      double span = now_ms() - prof_start;
      plog("profile: %.1f fps | emu %.1f sound %.1f picture %.1f (thread: upload %.1f present %.1f) | wait %.1f ms a frame | %d of %d pictures skipped",
           prof_frames * 1000.0 / span, acc_emu / prof_frames, acc_snd / prof_frames, acc_pic / prof_frames,
           (pic_upload_ms - up0) / prof_frames, (pic_present_ms - pr0) / prof_frames, acc_wait / prof_frames, skipped_total, prof_frames);
      prof_frames = 0; prof_start = now_ms(); acc_emu = acc_snd = acc_pic = acc_wait = 0; skipped_total = 0;
      up0 = pic_upload_ms; pr0 = pic_present_ms;
    }
  }

  game_unload();
  settings_save();
  error_shutdown();
  if (audio_ok) { SDL_CloseAudioDevice(audio_dev); free(ring.buf); }
  video_stop();
  SDL_Quit();
  return 0;
}
