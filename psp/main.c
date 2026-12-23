/*
 * PSP launcher for pokeruby / pokesapphire.
 *
 * A minimal libretro frontend around the gpSP core. The ROM is stored in the
 * DATA.PSAR section of the EBOOT.PBP, so each game is one self-contained file.
 */
#include <malloc.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pspkernel.h>
#include <pspaudio.h>
#include <pspctrl.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <psppower.h>
#include <psprtc.h>

#include "libretro.h"

PSP_MODULE_INFO("pokeruby-psp", PSP_MODULE_USER, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
/* Leave some memory outside the heap for thread stacks. */
PSP_HEAP_SIZE_KB(-1024);

#define GBA_W 240
#define GBA_H 160
#define SCREEN_W 480
#define SCREEN_H 272
#define FB_STRIDE 512

static volatile bool g_exit;
static volatile bool g_resumed;

static void log_line(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 1)
        n = sizeof(buf) - 1;
    if (n > 0)
        sceIoWrite(sceKernelStdout(), buf, n);
}

static void fatal(const char *msg)
{
    SceCtrlData pad;

    log_line("fatal: %s\n", msg);
    pspDebugScreenInit();
    pspDebugScreenPrintf("\n  %s\n\n  Press X to exit.\n", msg);
    do
    {
        sceCtrlReadBufferPositive(&pad, 1);
    } while (!(pad.Buttons & PSP_CTRL_CROSS) && !g_exit);
    sceKernelExitGame();
}

/* ---- Embedded ROM ------------------------------------------------------ */

static char g_eboot_path[256];
static int64_t g_rom_offset;
static int64_t g_rom_size;

static bool find_embedded_rom(void)
{
    uint32_t header[10];
    SceUID fd = sceIoOpen(g_eboot_path, PSP_O_RDONLY, 0777);
    SceOff end;
    int got;

    if (fd < 0)
        return false;
    got = sceIoRead(fd, header, sizeof(header));
    end = sceIoLseek(fd, 0, PSP_SEEK_END);
    sceIoClose(fd);
    if (got != sizeof(header) || header[0] != 0x50425000) /* "\0PBP" */
        return false;
    g_rom_offset = header[9];
    g_rom_size = end - g_rom_offset;
    return g_rom_size > 0;
}

/* The core reads the ROM through this. Only ever one file is open: the ROM. */
struct retro_vfs_file_handle
{
    SceUID fd;
    int64_t pos;
};

static const char *vfs_get_path(struct retro_vfs_file_handle *f)
{
    (void)f;
    return "game.gba";
}

static struct retro_vfs_file_handle *vfs_open(const char *path, unsigned mode, unsigned hints)
{
    static struct retro_vfs_file_handle file;
    const char *name = strrchr(path, '/');

    (void)hints;
    name = name ? name + 1 : path;
    if (mode != RETRO_VFS_FILE_ACCESS_READ || strcmp(name, "game.gba") != 0)
        return NULL;
    file.fd = sceIoOpen(g_eboot_path, PSP_O_RDONLY, 0777);
    file.pos = 0;
    return file.fd < 0 ? NULL : &file;
}

static int vfs_close(struct retro_vfs_file_handle *f)
{
    sceIoClose(f->fd);
    return 0;
}

static int64_t vfs_size(struct retro_vfs_file_handle *f)
{
    (void)f;
    return g_rom_size;
}

static int64_t vfs_tell(struct retro_vfs_file_handle *f)
{
    return f->pos;
}

static int64_t vfs_seek(struct retro_vfs_file_handle *f, int64_t off, int whence)
{
    if (whence == RETRO_VFS_SEEK_POSITION_CURRENT)
        off += f->pos;
    else if (whence == RETRO_VFS_SEEK_POSITION_END)
        off += g_rom_size;
    if (off < 0 || off > g_rom_size)
        return -1;
    f->pos = off;
    return off;
}

static int64_t vfs_read(struct retro_vfs_file_handle *f, void *dst, uint64_t len)
{
    int64_t left = g_rom_size - f->pos;
    uint32_t want = (uint32_t)((int64_t)len < left ? (int64_t)len : left);
    uint32_t done = 0;
    int tries = 0;

    while (done < want)
    {
        int n = -1;

        if (f->fd >= 0 && sceIoLseek(f->fd, g_rom_offset + f->pos + done, PSP_SEEK_SET) >= 0)
            n = sceIoRead(f->fd, (uint8_t *)dst + done, want - done);
        if (n > 0)
        {
            done += n;
            continue;
        }
        /* Sleep mode invalidates open files, and the memory stick takes a
         * moment to come back afterwards. Reopen and retry for ~10 seconds.
         * Going on with missing ROM data would only corrupt the game. */
        if (++tries > 100)
            fatal("Could not read the game from the memory stick.");
        if (f->fd >= 0)
            sceIoClose(f->fd);
        sceKernelDelayThread(100 * 1000);
        f->fd = sceIoOpen(g_eboot_path, PSP_O_RDONLY, 0777);
    }
    f->pos += done;
    return done;
}

static int64_t vfs_write(struct retro_vfs_file_handle *f, const void *src, uint64_t len)
{
    (void)f, (void)src, (void)len;
    return -1;
}

static int vfs_flush(struct retro_vfs_file_handle *f)
{
    (void)f;
    return 0;
}

static int vfs_remove(const char *path)
{
    (void)path;
    return -1;
}

static int vfs_rename(const char *from, const char *to)
{
    (void)from, (void)to;
    return -1;
}

static int64_t vfs_truncate(struct retro_vfs_file_handle *f, int64_t len)
{
    (void)f, (void)len;
    return -1;
}

static struct retro_vfs_interface g_vfs = {
    .get_path = vfs_get_path,
    .open = vfs_open,
    .close = vfs_close,
    .size = vfs_size,
    .tell = vfs_tell,
    .seek = vfs_seek,
    .read = vfs_read,
    .write = vfs_write,
    .flush = vfs_flush,
    .remove = vfs_remove,
    .rename = vfs_rename,
    .truncate = vfs_truncate,
};

/* ---- Save file --------------------------------------------------------- */

#define SAVE_SIZE 0x20000

static char g_save_path[256], g_save_tmp[256], g_save_bak[256];
static uint8_t g_saved[SAVE_SIZE];   /* what is on the memory stick */
static uint8_t g_pending[SAVE_SIZE]; /* what the last check saw */

static bool read_save(const char *path)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0777);
    int n;

    if (fd < 0)
        return false;
    n = sceIoRead(fd, g_saved, SAVE_SIZE);
    sceIoClose(fd);
    return n == SAVE_SIZE;
}

static void load_save(void)
{
    uint8_t *sram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);

    if (read_save(g_save_path) || read_save(g_save_bak))
        memcpy(sram, g_saved, SAVE_SIZE);
    else
        memcpy(g_saved, sram, SAVE_SIZE);
    memcpy(g_pending, g_saved, SAVE_SIZE);
}

/* Written to a temporary file first, and the old save is kept as a backup, so
 * losing power at any point leaves a complete save behind. */
static bool write_save(const uint8_t *data)
{
    SceUID fd = sceIoOpen(g_save_tmp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    int n;

    if (fd < 0)
        return false;
    n = sceIoWrite(fd, data, SAVE_SIZE);
    if (sceIoClose(fd) < 0 || n != SAVE_SIZE)
        return false;
    /* If the save itself is missing or bad, the backup is the only good copy. */
    if (read_save(g_save_path))
    {
        sceIoRemove(g_save_bak);
        sceIoRename(g_save_path, g_save_bak);
    }
    else
    {
        sceIoRemove(g_save_path);
    }
    if (sceIoRename(g_save_tmp, g_save_path) < 0)
        return false;
    memcpy(g_saved, data, SAVE_SIZE);
    return true;
}

/* Called about twice a second. Writes once the data has stopped changing. */
static void check_save(bool force)
{
    const uint8_t *sram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);

    if (memcmp(sram, g_saved, SAVE_SIZE) == 0)
        return;
    if (!force && memcmp(sram, g_pending, SAVE_SIZE) != 0)
    {
        memcpy(g_pending, sram, SAVE_SIZE);
        return;
    }
    if (!write_save(sram))
    {
        log_line("save failed, will retry\n");
        /* write_save may have used g_saved as scratch; make sure we retry. */
        g_saved[0] = ~sram[0];
    }
    else
    {
        log_line("saved\n");
    }
}

/* ---- Audio ------------------------------------------------------------- */

#define CORE_RATE 32768
#define OUT_RATE 44100
#define OUT_FRAMES 512
#define RING_FRAMES 8192 /* power of two */
#define RING_TARGET 3072 /* ~70 ms */

static int16_t g_ring[RING_FRAMES * 2];
static volatile uint32_t g_ring_w, g_ring_r;
static bool g_fast;

static uint32_t ring_fill(void)
{
    return g_ring_w - g_ring_r;
}

static int audio_thread(SceSize args, void *argp)
{
    static int16_t out[2][OUT_FRAMES * 2] __attribute__((aligned(64)));
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, OUT_FRAMES, PSP_AUDIO_FORMAT_STEREO);
    int buf = 0;

    (void)args, (void)argp;
    while (!g_exit)
    {
        int16_t *dst = out[buf];
        uint32_t r = g_ring_r;

        if (ring_fill() >= OUT_FRAMES)
        {
            for (int i = 0; i < OUT_FRAMES; i++, r++)
            {
                dst[i * 2] = g_ring[(r % RING_FRAMES) * 2];
                dst[i * 2 + 1] = g_ring[(r % RING_FRAMES) * 2 + 1];
            }
            g_ring_r = r;
        }
        else
        {
            memset(dst, 0, sizeof(out[0]));
        }
        if (ch < 0 || sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX, dst) < 0)
            sceKernelDelayThread(1000000LL * OUT_FRAMES / OUT_RATE);
        buf ^= 1;
    }
    if (ch >= 0)
        sceAudioChRelease(ch);
    return 0;
}

/* Resamples 32768 Hz to the PSP's 44100 Hz, linearly. */
static size_t audio_batch_cb(const int16_t *in, size_t frames)
{
    static int16_t prev[2];
    static uint32_t frac; /* 16.16 position between prev and in[0] */
    const uint32_t step = (uint32_t)(((uint64_t)CORE_RATE << 16) / OUT_RATE);
    uint32_t w = g_ring_w;

    for (size_t i = 0; i < frames; i++, in += 2)
    {
        while (frac < 0x10000)
        {
            if (w - g_ring_r < RING_FRAMES) /* full only when fast-forwarding */
            {
                int f = frac >> 2;
                int16_t *d = &g_ring[(w % RING_FRAMES) * 2];

                d[0] = prev[0] + (((in[0] - prev[0]) * f) >> 14);
                d[1] = prev[1] + (((in[1] - prev[1]) * f) >> 14);
                w++;
            }
            frac += step;
        }
        frac -= 0x10000;
        prev[0] = in[0];
        prev[1] = in[1];
    }
    g_ring_w = w;
    return frames;
}

/* ---- Video ------------------------------------------------------------- */

struct vertex
{
    float u, v;
    float x, y, z;
};

static unsigned int __attribute__((aligned(64))) g_gu_list[1024];
static int g_draw_buf;
static int g_view;

static const struct { short w, h; } g_views[] = {
    { 408, 272 }, /* full height, correct 3:2 shape */
    { 240, 160 }, /* 1:1 pixels */
    { 480, 272 }, /* stretched */
};
#define NUM_VIEWS (sizeof(g_views) / sizeof(g_views[0]))

/* Three buffers: one shown, one queued for the next vblank, one drawn to. */
static void *vram_offset(int i)
{
    return (void *)(i * FB_STRIDE * SCREEN_H * 2);
}

static void video_init(void)
{
    sceGuInit();
    sceGuStart(GU_DIRECT, g_gu_list);
    sceGuDrawBuffer(GU_PSM_5650, vram_offset(0), FB_STRIDE);
    sceGuDispBuffer(SCREEN_W, SCREEN_H, vram_offset(1), FB_STRIDE);
    sceGuOffset(2048 - SCREEN_W / 2, 2048 - SCREEN_H / 2);
    sceGuViewport(2048, 2048, SCREEN_W, SCREEN_H);
    sceGuScissor(0, 0, SCREEN_W, SCREEN_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_BLEND);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_5551, 0, 0, GU_FALSE);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuClearColor(0);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuFinish();
    sceGuSync(0, 0);
    sceGuDisplay(GU_TRUE);
}

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
    int vw = g_views[g_view].w, vh = g_views[g_view].h;
    float x = (SCREEN_W - vw) / 2, y = (SCREEN_H - vh) / 2;
    bool scaled = vw != GBA_W;
    float inset = scaled ? 0.5f : 0.0f; /* keeps the filter inside the image */
    struct vertex *v;

    (void)w, (void)h;
    if (!data)
        return; /* skipped frame */

    sceKernelDcacheWritebackRange(data, pitch * GBA_H);
    sceGuStart(GU_DIRECT, g_gu_list);
    sceGuDrawBufferList(GU_PSM_5650, vram_offset(g_draw_buf), FB_STRIDE);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuTexFlush();
    sceGuTexFilter(scaled ? GU_LINEAR : GU_NEAREST, scaled ? GU_LINEAR : GU_NEAREST);
    sceGuTexImage(0, 256, 256, pitch / 2, data);
    v = sceGuGetMemory(2 * sizeof(*v));
    v[0] = (struct vertex){ inset, inset, x, y, 0 };
    v[1] = (struct vertex){ GBA_W - inset, GBA_H - inset, x + vw, y + vh, 0 };
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, NULL, v);
    sceGuFinish();
    sceGuSync(0, 0);

    sceDisplaySetFrameBuf((uint8_t *)sceGeEdramGetAddr() + (uintptr_t)vram_offset(g_draw_buf),
                          FB_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);
    g_draw_buf = (g_draw_buf + 1) % 3;
}

/* ---- Input ------------------------------------------------------------- */

static unsigned g_buttons;

static void input_poll_cb(void)
{
    static unsigned last;
    SceCtrlData pad;
    unsigned b;

    sceCtrlPeekBufferPositive(&pad, 1);
    b = pad.Buttons;
    if ((b & ~last) & PSP_CTRL_SQUARE)
        g_view = (g_view + 1) % NUM_VIEWS;
    last = b;
    g_fast = (b & PSP_CTRL_TRIANGLE) != 0;

    /* The analog nub doubles as the D-pad. */
    if (pad.Lx < 64)
        b |= PSP_CTRL_LEFT;
    if (pad.Lx > 192)
        b |= PSP_CTRL_RIGHT;
    if (pad.Ly < 64)
        b |= PSP_CTRL_UP;
    if (pad.Ly > 192)
        b |= PSP_CTRL_DOWN;
    g_buttons = b;
}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    static const unsigned map[] = {
        [RETRO_DEVICE_ID_JOYPAD_A] = PSP_CTRL_CIRCLE,
        [RETRO_DEVICE_ID_JOYPAD_B] = PSP_CTRL_CROSS,
        [RETRO_DEVICE_ID_JOYPAD_START] = PSP_CTRL_START,
        [RETRO_DEVICE_ID_JOYPAD_SELECT] = PSP_CTRL_SELECT,
        [RETRO_DEVICE_ID_JOYPAD_UP] = PSP_CTRL_UP,
        [RETRO_DEVICE_ID_JOYPAD_DOWN] = PSP_CTRL_DOWN,
        [RETRO_DEVICE_ID_JOYPAD_LEFT] = PSP_CTRL_LEFT,
        [RETRO_DEVICE_ID_JOYPAD_RIGHT] = PSP_CTRL_RIGHT,
        [RETRO_DEVICE_ID_JOYPAD_L] = PSP_CTRL_LTRIGGER,
        [RETRO_DEVICE_ID_JOYPAD_R] = PSP_CTRL_RTRIGGER,
    };

    (void)index;
    if (port != 0 || device != RETRO_DEVICE_JOYPAD || id >= sizeof(map) / sizeof(map[0]))
        return 0;
    return (g_buttons & map[id]) != 0;
}

/* ---- Core environment -------------------------------------------------- */

static retro_audio_buffer_status_callback_t g_buf_status_cb;

/* Local time, passed off as UTC: the game only cares about the wall clock. */
static bool clock_now(struct retro_calendar_time *t)
{
    ScePspDateTime dt;
    time_t sec;

    if (sceRtcGetCurrentClockLocalTime(&dt) < 0 || sceRtcGetTime_t(&dt, &sec) < 0)
        return false;
    t->sec = sec;
    t->nsec = 0;
    t->utc_offset = 0;
    return true;
}

static bool environment_cb(unsigned cmd, void *data)
{
    static const char *const options[][2] = {
        { "gpsp_drc", "enabled" },
        { "gpsp_bios", "builtin" },
        { "gpsp_boot_mode", "game" },
        { "gpsp_rtc_time_source", "system" },
        { "gpsp_sound_rate", "32768" },
        { "gpsp_frameskip", "auto_threshold" },
        { "gpsp_frameskip_threshold", "50" },
        { "gpsp_serial", "disabled" },
        { "gpsp_rumble", "disabled" },
    };

    switch (cmd)
    {
    case RETRO_ENVIRONMENT_GET_VARIABLE:
    {
        struct retro_variable *var = data;

        for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++)
        {
            if (strcmp(var->key, options[i][0]) == 0)
            {
                var->value = options[i][1];
                return true;
            }
        }
        var->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VFS_INTERFACE:
    {
        struct retro_vfs_interface_info *info = data;

        if (info->required_interface_version > 2)
            return false;
        info->required_interface_version = 2;
        info->iface = &g_vfs;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_CALENDAR_TIME_INTERFACE:
    {
        struct retro_calendar_time_interface *iface = data;

        iface->interface_version = 1;
        iface->get_start_time = clock_now;
        iface->get_current_time = clock_now;
        iface->get_zone = NULL;
        return true;
    }
    case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK:
        g_buf_status_cb = data ? ((struct retro_audio_buffer_status_callback *)data)->callback : NULL;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return true; /* built to output the PSP's native 5551 */
    default:
        return false;
    }
}

/* ---- System callbacks -------------------------------------------------- */

static int exit_cb(int a, int b, void *c)
{
    (void)a, (void)b, (void)c;
    g_exit = true; /* the main loop saves and exits */
    return 0;
}

static int power_cb(int unused, int info, void *arg)
{
    (void)unused, (void)arg;
    if (info & PSP_POWER_CB_RESUME_COMPLETE)
        g_resumed = true;
    return 0;
}

static int callback_thread(SceSize args, void *argp)
{
    (void)args, (void)argp;
    sceKernelRegisterExitCallback(sceKernelCreateCallback("exit", exit_cb, NULL));
    scePowerRegisterCallback(0, sceKernelCreateCallback("power", (SceKernelCallbackFunction)power_cb, NULL));
    sceKernelSleepThreadCB();
    return 0;
}

/* ---- Main -------------------------------------------------------------- */

extern uint16_t *gba_screen_pixels; /* gpSP's frame buffer */

int main(int argc, char **argv)
{
    struct retro_game_info game = { 0 };
    char rom_path[256];
    char *slash;
    void *reserve;
    SceUID th;
    int skipped = 0;
    unsigned frame = 0;

    th = sceKernelCreateThread("callbacks", callback_thread, 0x11, 0x1000, PSP_THREAD_ATTR_USER, NULL);
    if (th >= 0)
        sceKernelStartThread(th, 0, NULL);

    scePowerSetClockFrequency(333, 333, 166);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    snprintf(g_eboot_path, sizeof(g_eboot_path), "%s", argc > 0 ? argv[0] : "EBOOT.PBP");
    slash = strrchr(g_eboot_path, '/');
    {
        int dir = slash ? (int)(slash - g_eboot_path + 1) : 0;

        snprintf(rom_path, sizeof(rom_path), "%.*sgame.gba", dir, g_eboot_path);
        snprintf(g_save_path, sizeof(g_save_path), "%.*sgame.sav", dir, g_eboot_path);
        snprintf(g_save_tmp, sizeof(g_save_tmp), "%.*sgame.tmp", dir, g_eboot_path);
        snprintf(g_save_bak, sizeof(g_save_bak), "%.*sgame.bak", dir, g_eboot_path);
    }
    if (!find_embedded_rom())
        fatal("No game data found in EBOOT.PBP.");

    /* The core takes all the memory it can get for the ROM (all 16 MB fit on
     * a PSP-2000 or later; a PSP-1000 streams the rest from the memory
     * stick). Allocate its frame buffer and keep a reserve beforehand. */
    gba_screen_pixels = memalign(64, GBA_W * (GBA_H + 1) * 2);
    reserve = malloc(256 * 1024);

    pspDebugScreenInit();
    pspDebugScreenPrintf("\n  Loading...\n");

    retro_set_environment(environment_cb);
    retro_set_video_refresh(video_cb);
    retro_set_audio_sample_batch(audio_batch_cb);
    retro_set_input_poll(input_poll_cb);
    retro_set_input_state(input_state_cb);
    retro_init();
    free(reserve);

    game.path = rom_path;
    if (!retro_load_game(&game))
        fatal("Could not load the game.");
    load_save();
    log_line("loaded: %d KB ROM, %d KB memory left\n", (int)(g_rom_size / 1024),
             (int)(sceKernelTotalFreeMemSize() / 1024));

    video_init();
    th = sceKernelCreateThread("audio", audio_thread, 0x12, 0x2000, PSP_THREAD_ATTR_USER, NULL);
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0)
        fatal("Could not start the audio thread.");

    while (!g_exit)
    {
        bool skip;

        if (g_resumed)
        {
            g_resumed = false;
            scePowerSetClockFrequency(333, 333, 166);
        }

        /* The audio clock paces the game. When it falls behind, or during
         * fast-forward, drop up to three out of four frames. */
        skip = (g_fast || (frame > 60 && ring_fill() < OUT_FRAMES * 2)) && skipped < 3;
        skipped = skip ? skipped + 1 : 0;
        if (g_buf_status_cb)
            g_buf_status_cb(true, skip ? 0 : 100, skip);

        retro_run();
        while (!g_fast && !g_exit && ring_fill() > RING_TARGET)
            sceKernelDelayThread(500);

        if (++frame % 30 == 0)
            check_save(false);
#ifdef SHOW_SPEED
        if (frame % 300 == 0)
        {
            static uint64_t last;
            uint64_t now = sceKernelGetSystemTimeWide();

            log_line("frame %u: %d fps\n", frame, (int)(300 * 1000000ULL / (now - last)));
            last = now;
        }
#endif
    }

    check_save(true);
    sceKernelExitGame();
    return 0;
}
