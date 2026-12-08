#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspdebug.h>
#include <pspgu.h>
#include <psppower.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include "engine/gfx/gfx.h"
#include "engine/snd/sound.h"
#include "engine/img/image.h"
#include "engine/gfx/draw.h"
#include "engine/gfx/splash.h"
#include "engine/input/buttons.h"
#include "engine/util/olmath.h"
#include "engine/util/timers.h"
#include "engine/util/textwrap.h"
#include "engine/ecs/ecs.h"

#include "engine/font/font.h"
#include "engine/fs/files.h"
#include "engine/fs/ini.h"
#include "engine/fs/olfs.h"
#include "engine/data/json.h"
#include "engine/sys/savedata.h"
#include "engine/sys/battery.h"
#include "engine/sys/power.h"
#include "engine/sys/os.h"
#include "engine/sys/hardware.h"
#include "engine/sys/osk.h"
#include "engine/sys/game.h"
#include "engine/sys/cam.h"
#include "engine/sys/umd.h"
#include "engine/sys/usb.h"
#include "engine/sys/sio.h"
#include "engine/sys/ir.h"
#include "engine/sys/wlan.h"
#include "engine/sys/socket.h"
#include "engine/sys/http.h"
#include "engine/sys/ftp.h"
#include "engine/sys/adhoc.h"
#include "engine/sys/bluetooth.h"
#include "engine/maps/maps.h"
#include "engine/video/pmf.h"
#include "engine/3d/amg.h"
#include "engine/3d/cam3d.h"
#include "engine/3d/model3d.h"
#include "engine/3d/texture3d.h"
#include "engine/core/olreg.h"
#include "engine/core/color.h"
PSP_MODULE_INFO("OpenLua", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(20000);

static FILE *g_log = NULL;

/* ---- flash-based early-boot trace (always mounted, never fails) ---- */

/* ---- flash-based boot trace (works on real PSP + PPSSPP) ---- */

static int flash_write(const char *data, int len)
{
    FILE *f = fopen("flash0:/openlua_boot.txt", "a");
    if (!f) f = fopen("app0:/boot_trace.bin", "wb"); /* fallback: app dir */
    if (!f) f = fopen("/mnt/flash0/openlua_boot.txt", "a");
    if (f) { fwrite(data, 1, (size_t)len, f); fclose(f); }

    return 0;
}


static void debug_note(const char *msg)
{
    if (!g_log)
        g_log = fopen("openlua.log", "w");
    if (g_log) {
        fputs(msg, g_log);
        fputc('\n', g_log);
        fflush(g_log);
    }
}

static int exit_callback(int arg1, int arg2, void *common)
{
    (void)arg1; (void)arg2; (void)common;
    sceKernelExitGame();
    return 0;
}

static int callback_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

static int setup_callbacks(void)
{
    int thid = sceKernelCreateThread("openlua_exit", callback_thread, 0x11, 0xFA0, 0, 0);
    if (thid >= 0)
        sceKernelStartThread(thid, 0, NULL);
    return thid;
}

static int l_screen_clear(lua_State *L)
{
    gfx_set_clear_color((unsigned int)luaL_checkinteger(L, 1));
    return 0;
}

static int l_screen_flip(lua_State *L)
{
    static int frames = 0;
#if OPENLUA_PERF_LOG
    static unsigned long long window_start_us;
    static unsigned long long sync_total_us;
    static unsigned long long finish_total_us;
    static unsigned long long vblank_total_us;
    static unsigned long long flip_total_us;
    static unsigned long long draw_total;
    static unsigned long long sync_count;
    static unsigned long long wb_count;
    static unsigned long long note_count;
    static unsigned int window_max_sync_us;
    static int window_frames;
    unsigned long long flip_start_us = (unsigned long long)sceKernelGetSystemTimeWide();
#endif
    sound_pump();          /* feed audio once per frame (OneLua-style: pumped in flip) */
    gfx_flip_scene();
#if OPENLUA_PERF_LOG
    {
        OL_PerfSample ps;
        unsigned long long now = (unsigned long long)sceKernelGetSystemTimeWide();
        gfx_perf_take(&ps);
        draw_total += ps.draws;
        sync_total_us += ps.sync_us;
        finish_total_us += ps.finish_us;
        vblank_total_us += ps.vblank_us;
        sync_count += ps.syncs;
        wb_count += ps.writebacks;
        note_count += ps.pixel_notes;
        if (ps.max_sync_us > window_max_sync_us)
            window_max_sync_us = ps.max_sync_us;
        flip_total_us += now - flip_start_us;
        if (window_start_us == 0)
            window_start_us = flip_start_us;
        if (++window_frames == 120) {
            unsigned long long span = now - window_start_us;
            unsigned long span_ms = span ? (unsigned long)(span / 1000) : 0;
            unsigned long fps10 = span ? (unsigned long)(1200000000ULL / span) : 0;
            char line[256];

            snprintf(line, sizeof(line),
                     "perf: 120f %lums fps=%lu.%lu draw=%lu syncs=%lu "
                     "wb=%lu notes=%lu flip=%lu.%lums sync=%lu.%lums "
                     "max=%lu.%lums fin=%lu.%lums vblank=%lu.%lums "
                     "cpu=%d bus=%d",
                     span_ms, fps10 / 10, fps10 % 10,
                     (unsigned long)(draw_total / 120),
                     (unsigned long)(sync_count / 120),
                     (unsigned long)(wb_count),
                     (unsigned long)(note_count),
                     (unsigned long)(flip_total_us / 12000),
                     (unsigned long)((flip_total_us / 1200) % 10),
                     (unsigned long)(sync_total_us / 12000),
                     (unsigned long)((sync_total_us / 1200) % 10),
                     (unsigned long)(window_max_sync_us / 1000),
                     (unsigned long)((window_max_sync_us / 100) % 10),
                     (unsigned long)(finish_total_us / 12000),
                     (unsigned long)((finish_total_us / 1200) % 10),
                     (unsigned long)(vblank_total_us / 12000),
                     (unsigned long)((vblank_total_us / 1200) % 10),
                     scePowerGetCpuClockFrequency(),
                     scePowerGetBusClockFrequency());
            debug_note(line);
            window_start_us = now;
            window_frames = 0;
            draw_total = 0;
            sync_total_us = 0;
            finish_total_us = 0;
            vblank_total_us = 0;
            sync_count = 0;
            wb_count = 0;
            note_count = 0;
            window_max_sync_us = 0;
            flip_total_us = 0;
        }
    }
#endif
#if OPENLUA_PERF_LOG
    (void)frames;
#else
    if (++frames % 120 == 1)
        debug_note("screen.flip ~120 frames");
#endif
    return 0;
}

static const luaL_Reg screen_funcs[] = {
    { "clear", l_screen_clear },
    { "flip",  l_screen_flip },
    { NULL,    NULL }
};

static void register_api(lua_State *L)
{
    /* color.new / color.loadpalette + OneLua named colors */
    color_api_register(L);

    /* screen.clear / screen.flip */
    lua_newtable(L);
    ol_setfuncs(L, screen_funcs);
    lua_setglobal(L, "screen");

    image_api_register(L);
    draw_api_register(L);
    buttons_api_register(L);
    timers_api_register(L);
    ecs_api_register(L);     /* ecs.*      (world/spawn/component/system)  */
    olmath_api_register(L);  /* OneLua math helpers (extends Lua's math)   */
    font_api_register(L);   /* font table + screen.print / screen.font hooks */
    sound_api_register(L);  /* sound table (load/play/loop/vol/...)          */

    /* Phase 3: OS-level modules */
    files_api_register(L);    /* files.*    (exists/copy/move/list/...)      */
    ini_api_register(L);      /* ini.*      (read/write)                     */
    json_api_register(L);     /* json.*     (decode/encode/load/save)        */
    savedata_api_register(L); /* data.* + savedata.* (save/load/delete)      */
    battery_api_register(L);  /* batt.*     (read-only telemetry)           */
    power_api_register(L);    /* power.*    (power switch/suspend/tick)     */
    os_api_register(L);       /* os.*       (extends Lua's os table)        */
    hardware_api_register(L); /* hw.*       (identity/volume/route/LED)      */
    maps_api_register(L);     /* map.*      (new/blit/sizex/sizey/set)       */
    pmf_api_register(L);      /* pmf.*      (run/play/pause/stop)            */
    splash_api_register(L);   /* splash.*   (show/old/oldschool)             */
    osk_api_register(L);      /* osk.*      (init)                           */
    game_api_register(L);     /* game.*     (PBP info/icon/pic, read-only)   */
    cam_api_register(L);      /* cam.*      (USB camera, safe when absent)   */
    umd_api_register(L);      /* umd.*      (read-only UMD probing/mount)    */
    usb_api_register(L);      /* usb.*      (USB mass storage)               */
    sio_api_register(L);      /* sio.*      (serial, inactive in user mode)  */
    ir_api_register(L);       /* ir.*       (IR, inactive in user mode)      */
    wlan_api_register(L);     /* wlan.*     (WiFi connection state)          */
    socket_api_register(L);   /* socket.*   (TCP client/server)              */
    http_api_register(L);     /* http.*     (synchronous HTTP/1.x client)    */
    ftp_api_register(L);      /* ftp.*      (read-only FTP server)           */
    adhoc_api_register(L);    /* adhoc.*    (PSP adhoc lifecycle/peers)      */
    bluetooth_api_register(L);/* bluetooth.* (unavailable compatibility stub)*/

    /* OneLua 3D module family.  texture3d owns global texture handles and
     * must be registered before model3d is used; module registration order
     * itself is not significant. */
    amg_api_register(L);       /* amg.*      (init/begin/mode2d/update)       */
    cam3d_api_register(L);     /* cam3d.*    (new/position/eye/up/set)        */
    texture3d_api_register(L); /* texture3d.* (load/new/quality/draw/...)     */
    model3d_api_register(L);   /* model3d.*  (load/countobj/render/...)       */
}

static void chdir_to_appdir(const char *argv0)
{
    debug_note("boot: enter chdir_to_appdir");
    debug_note(argv0 ? argv0 : "(no argv0)");

    char dir[512];
    const char *slash = argv0 ? strrchr(argv0, '/') : NULL;
    if (slash) {
        size_t len = (size_t)(slash - argv0);
        if (slash == argv0)
            len = 1;                 /* argv0 was an absolute root path */
        if (len > 0 && len < sizeof(dir)) {
            memcpy(dir, argv0, len);
            dir[len] = '\0';
            if (olfs_chdir(dir) == 0) {
                debug_note("boot: cwd set from argv0");
                return;
            }
            debug_note("boot: argv0 chdir failed");
        }
    }

    /* app0: is valid for both Memory Stick and PSP Go internal storage. */
    if (olfs_chdir("app0:/") == 0)
        debug_note("boot: cwd fallback app0");
    else
        debug_note("boot: app0 chdir failed");
}

static const char *find_script(int argc, char *argv[])
{
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (f) {
            fclose(f);
            return argv[i];
        }
    }
    static const char *candidates[] = {
        "script.lua", "SCRIPT.LUA", "boot.lua",
        /* Explicit app0: fallbacks cover launches where argv[0] was not a
         * usable directory (or chdir_to_appdir fell back to app0:).  app0:
         * resolves to the EBOOT directory on both ms0: and ef0:. */
        "app0:/script.lua", "app0:/SCRIPT.LUA", "app0:/boot.lua"
    };
    for (size_t i = 0; i < sizeof(candidates)/sizeof(candidates[0]); i++) {
        FILE *f = fopen(candidates[i], "rb");
        if (f) {
            fclose(f);
            return candidates[i];
        }
    }
    (void)argc;
    return NULL;
}

/* The debug screen is a 60-column text grid. Wrap a little short of that
 * so a long Lua traceback stays inside the 480-pixel display instead of
 * running off the right edge. */
#define FATAL_WRAP_COLS 58

static void fatal_show(const char *err)
{
    char wrapped[2048];

    debug_note("boot: fatal");
    debug_note(err ? err : "(unknown)");

    ol_text_wrap(err ? err : "(unknown Lua error)",
                 FATAL_WRAP_COLS, wrapped, (int)sizeof(wrapped));

    gfx_flush();
    sceGuTerm();
    pspDebugScreenInit();
    debug_note("boot: fatal screen ready");
    pspDebugScreenSetTextColor(0xFFFFFFFF);
    pspDebugScreenPuts("OpenLua 1.0 - fatal error\n");
    pspDebugScreenPuts("----------------------------------------------------------\n");
    pspDebugScreenPuts(wrapped);
    pspDebugScreenPuts("\nThe same text is written to openlua.log\n");
    pspDebugScreenPuts("next to the EBOOT. Press HOME to exit.\n");

    while (1) {
        sceDisplayWaitVblankStart();
        sceKernelDelayThread(1000);
    }
}

int main(int argc, char **argv)
{
    flash_write("boot:main  ", 12);
    // boot trace initialized
    debug_note("boot: main");
    setup_callbacks();
    power_set_default_clock();
    debug_note("boot: clock policy applied");
    chdir_to_appdir(argc > 0 ? argv[0] : NULL);
    debug_note("boot: gfx init...");
    flash_write("boot:gfx   ", 12);
    gfx_init();
    debug_note("boot: gfx ok");
    flash_write("boot:ok    ", 12);

    lua_State *L = luaL_newstate();
    if (!L)
        fatal_show("lua state");

    luaL_openlibs(L);
    register_api(L);

    const char *script = find_script(argc, argv);
    if (!script) {
        fatal_show("no script.lua found in app dir");
    }
    debug_note("boot: script found");
    flash_write("boot:script ", 12);
    debug_note(script);

    if (luaL_dofile(L, script) != 0) {
        const char *err = lua_tostring(L, -1);
        /* Copy before lua_close(): `err` points into the Lua heap and is
         * freed with the state. */
        char message[2048];

        snprintf(message, sizeof(message), "%s",
                 err ? err : "(unknown Lua error)");
        debug_note("boot: lua error");
        debug_note(message);
        lua_close(L);
        fatal_show(message);
    }
    debug_note("boot: script returned");

    lua_close(L);
    sceKernelExitGame();
    return 0;
}
