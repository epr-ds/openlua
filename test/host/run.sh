#!/usr/bin/env bash
# Build + run the host tests (POSIX backend via olfs, vendored Lua 5.1).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD="$ROOT/out"
mkdir -p "$BUILD"

LUASRC="$ROOT/third_party/lua/src"
HOST_CFLAGS=(-O2 -Wall -Wextra -Werror)
LOG="$BUILD/build.log"
: > "$LOG"

run() {
    if ! "$@" >>"$LOG" 2>&1; then
        echo "build failed; compiler log follows:" >&2
        cat "$LOG" >&2
        exit 1
    fi
}

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" \
    "$ROOT/engine/fs/olfs.c" \
    "$ROOT/test/host/test_olfs.c" \
    -o "$BUILD/olfs_test"
"$BUILD/olfs_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" \
    "$ROOT/engine/gfx/transform.c" \
    "$ROOT/test/host/test_transform.c" \
    -lm -o "$BUILD/transform_test"
"$BUILD/transform_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" \
    "$ROOT/engine/util/textwrap.c" \
    "$ROOT/test/host/test_textwrap.c" \
    -o "$BUILD/textwrap_test"
"$BUILD/textwrap_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" \
    "$ROOT/engine/data/psmf.c" \
    "$ROOT/test/host/test_psmf.c" \
    -o "$BUILD/psmf_test"
"$BUILD/psmf_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" \
    "$ROOT/engine/data/pbp.c" \
    "$ROOT/test/host/test_pbp.c" \
    -o "$BUILD/pbp_test"
"$BUILD/pbp_test"

# bzip2 predates modern warning hygiene; build it as a plain object group.
BZIP2SRC="$ROOT/third_party/bzip2"
BZOBJS=()
for f in bzlib blocksort compress crctable decompress huffman randtable; do
    run gcc -O2 -I"$BZIP2SRC" -c "$BZIP2SRC/$f.c" -o "$BUILD/bz_$f.o"
    BZOBJS+=("$BUILD/bz_$f.o")
done

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" -I"$ROOT/third_party/miniz" \
    -I"$ROOT/third_party/bzip2" \
    "$ROOT/test/host/test_archive.c" \
    "$ROOT/engine/fs/archive.c" "$ROOT/engine/fs/olfs.c" \
    "$ROOT/third_party/miniz/miniz.c" \
    "$ROOT/third_party/miniz/miniz_tdef.c" \
    "$ROOT/third_party/miniz/miniz_tinfl.c" \
    "$ROOT/third_party/miniz/miniz_zip.c" \
    "${BZOBJS[@]}" \
    -o "$BUILD/archive_test"
(cd "$BUILD" && ./archive_test "$ROOT/test/host/fixtures")

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT" \
    "$ROOT/engine/3d/obj.c" \
    "$ROOT/test/host/test_obj.c" \
    -o "$BUILD/obj_test"
(cd "$BUILD" && ./obj_test)

CORE="lapi lcode ldebug ldo ldump lfunc lgc llex lmem lobject
      lopcodes loslib lparser lstate lstring ltable ltm lvm lzio
      lauxlib lbaselib ldblib liolib lmathlib lstrlib ltablib
      loadlib linit lundump"

OBJS=()
for f in $CORE; do
    run gcc -O2 -I"$LUASRC" -c "$LUASRC/$f.c" -o "$BUILD/$f.o"
    OBJS+=("$BUILD/$f.o")
done

run gcc "${HOST_CFLAGS[@]}" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_batt.c" \
    "$ROOT/engine/sys/battery.c" "$ROOT/engine/core/olreg.c" \
    "${OBJS[@]}" -lm -o "$BUILD/batt_test"
"$BUILD/batt_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT/test/host/stub" -I"$LUASRC" -I"$ROOT" -I"$ROOT/third_party/stb" \
    "$ROOT/test/host/test_cam.c" \
    "$ROOT/engine/sys/cam.c" \
    "$ROOT/engine/img/image_mem.c" \
    "$ROOT/engine/core/stb_impl.c" \
    "$ROOT/test/host/font_stub.c" \
    "$ROOT/engine/core/olreg.c" "${OBJS[@]}" \
    -lm -o "$BUILD/cam_test"
"$BUILD/cam_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT/test/host/stub" -I"$LUASRC" -I"$ROOT" \
    -I"$ROOT/third_party/stb" \
    "$ROOT/test/host/test_umd.c" \
    "$ROOT/engine/sys/umd.c" "$ROOT/engine/sys/game.c" \
    "$ROOT/engine/data/pbp.c" "$ROOT/engine/fs/olfs.c" \
    "$ROOT/engine/img/image_mem.c" \
    "$ROOT/engine/core/stb_impl.c" \
    "$ROOT/test/host/font_stub.c" \
    "$ROOT/engine/core/olreg.c" "${OBJS[@]}" \
    -lm -o "$BUILD/umd_test"
"$BUILD/umd_test"

run gcc "${HOST_CFLAGS[@]}" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_net.c" \
    "$ROOT/engine/net/net.c" \
    "$ROOT/engine/sys/http.c" \
    "$ROOT/engine/sys/ftp.c" \
    "$ROOT/engine/fs/olfs.c" \
    "$ROOT/engine/core/olreg.c" "${OBJS[@]}" \
    -lpthread -lm -o "$BUILD/net_test"
"$BUILD/net_test"

run gcc "${HOST_CFLAGS[@]}" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_os.c" \
    "$ROOT/engine/sys/os.c" "$ROOT/engine/core/olreg.c" \
    "${OBJS[@]}" -lm -o "$BUILD/os_test"
"$BUILD/os_test"

run gcc "${HOST_CFLAGS[@]}" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_hardware.c" \
    "$ROOT/engine/sys/hardware.c" "$ROOT/engine/core/olreg.c" \
    "${OBJS[@]}" -lm -o "$BUILD/hardware_test"
"$BUILD/hardware_test"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT/test/host/stub" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_maps.c" "$ROOT/engine/core/olreg.c" \
    "${OBJS[@]}" -lm -o "$BUILD/maps_test"
"$BUILD/maps_test"

run gcc "${HOST_CFLAGS[@]}" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_sound.c" \
    "$ROOT/engine/snd/sound.c" \
    "$ROOT/engine/snd/minimp3_impl.c" \
    "$ROOT/engine/core/olreg.c" \
    "${OBJS[@]}" \
    -lm -o "$BUILD/sound_test"
"$BUILD/sound_test" "$ROOT/test/host/test.mp3"

run gcc "${HOST_CFLAGS[@]}" -I"$LUASRC" -I"$ROOT" \
    "$ROOT/test/host/test_mp3_stream.c" \
    "$ROOT/engine/snd/minimp3_impl.c" \
    "$ROOT/engine/core/olreg.c" \
    "${OBJS[@]}" \
    -lm -o "$BUILD/mp3_stream_test"
"$BUILD/mp3_stream_test" "$ROOT/test/host/test.mp3"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT/test/host/stub" -I"$LUASRC" -I"$ROOT" \
    -I"$ROOT/third_party/stb" \
    "$ROOT/test/host/test_sfont.c" "$ROOT/test/host/font_stub.c" \
    "$ROOT/engine/font/font.c" "$ROOT/engine/font/font_atlas.c" \
    "$ROOT/engine/font/font_draw.c" "$ROOT/engine/font/font_lua.c" \
    "$ROOT/engine/font/pgf.c" "$ROOT/engine/font/pgf_decode.c" \
    "$ROOT/engine/font/pgf_draw.c" "$ROOT/engine/font/pgf_height.c" \
    "$ROOT/engine/core/stb_impl.c" \
    "$ROOT/engine/core/olreg.c" "${OBJS[@]}" \
    -lm -o "$BUILD/sfont_test"
"$BUILD/sfont_test" "$ROOT/assets"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT/test/host/stub" -I"$LUASRC" -I"$ROOT" \
    -I"$ROOT/third_party/stb" \
    "$ROOT/test/host/test_pgf.c" "$ROOT/test/host/font_stub.c" \
    "$ROOT/engine/font/font.c" "$ROOT/engine/font/font_atlas.c" \
    "$ROOT/engine/font/font_draw.c" "$ROOT/engine/font/font_lua.c" \
    "$ROOT/engine/font/pgf.c" "$ROOT/engine/font/pgf_decode.c" \
    "$ROOT/engine/font/pgf_draw.c" "$ROOT/engine/font/pgf_height.c" \
    "$ROOT/engine/core/stb_impl.c" \
    "$ROOT/engine/core/olreg.c" "${OBJS[@]}" \
    -lm -o "$BUILD/pgf_test"
"$BUILD/pgf_test" "$ROOT/assets"

run gcc "${HOST_CFLAGS[@]}" -I"$ROOT/test/host/stub" -I"$LUASRC" -I"$ROOT" \
    -I"$ROOT/third_party/stb" -I"$ROOT/third_party/miniz" \
    -I"$ROOT/third_party/bzip2" \
    "$ROOT/test/host/host_main.c" \
    "$ROOT/engine/core/olreg.c" "$ROOT/engine/fs/olfs.c" \
    "$ROOT/engine/core/color.c" \
    "$ROOT/engine/fs/files.c" \
    "$ROOT/engine/fs/archive.c" \
    "$ROOT/third_party/miniz/miniz.c" \
    "$ROOT/third_party/miniz/miniz_tdef.c" \
    "$ROOT/third_party/miniz/miniz_tinfl.c" \
    "$ROOT/third_party/miniz/miniz_zip.c" \
    "${BZOBJS[@]}" \
    "$ROOT/engine/fs/ini.c" \
    "$ROOT/engine/data/json.c" \
    "$ROOT/engine/data/pbp.c" \
    "$ROOT/engine/font/font.c" "$ROOT/engine/font/font_atlas.c" \
    "$ROOT/engine/font/font_draw.c" "$ROOT/engine/font/font_lua.c" \
    "$ROOT/engine/font/pgf.c" "$ROOT/engine/font/pgf_decode.c" \
    "$ROOT/engine/font/pgf_draw.c" "$ROOT/engine/font/pgf_height.c" \
    "$ROOT/engine/gfx/splash.c" \
    "$ROOT/engine/img/image.c" \
    "$ROOT/engine/img/image_mem.c" \
    "$ROOT/engine/core/stb_impl.c" \
    "$ROOT/test/host/font_stub.c" \
    "$ROOT/engine/snd/sound.c" \
    "$ROOT/engine/snd/minimp3_impl.c" \
    "$ROOT/engine/sys/savedata.c" \
    "$ROOT/engine/sys/battery.c" \
    "$ROOT/engine/sys/power.c" \
    "$ROOT/engine/sys/os.c" \
    "$ROOT/engine/sys/hardware.c" \
    "$ROOT/engine/sys/osk.c" \
    "$ROOT/engine/sys/game.c" \
    "$ROOT/engine/sys/cam.c" \
    "$ROOT/engine/sys/umd.c" \
    "$ROOT/engine/sys/usb.c" \
    "$ROOT/engine/sys/sio.c" \
    "$ROOT/engine/sys/ir.c" \
    "$ROOT/engine/sys/wlan.c" \
    "$ROOT/engine/sys/socket.c" \
    "$ROOT/engine/sys/http.c" \
    "$ROOT/engine/sys/ftp.c" \
    "$ROOT/engine/sys/adhoc.c" \
    "$ROOT/engine/sys/bluetooth.c" \
    "$ROOT/engine/net/net.c" \
    "$ROOT/engine/util/olmath.c" \
    "$ROOT/engine/util/timers.c" \
    "$ROOT/engine/ecs/ecs.c" \
    "$ROOT/engine/3d/obj.c" \
    "$ROOT/engine/3d/amg.c" \
    "$ROOT/engine/3d/cam3d.c" \
    "$ROOT/engine/3d/texture3d.c" \
    "$ROOT/engine/3d/model3d.c" \
    "${OBJS[@]}" \
    -lpthread -lm -o "$BUILD/host_test"

rm -rf "$BUILD"/t3work "$BUILD"/PSP "$BUILD"/iniwork "$BUILD"/soundwork "$BUILD"/jsonwork "$BUILD"/data "$BUILD"/objwork "$BUILD"/archivework "$BUILD"/archive_lua
cd "$BUILD"
./host_test "$ROOT/test/host/test_phase3.lua"
OPENLUA_ROOT="$ROOT" ./host_test "$ROOT/test/host/test_archive.lua"
./host_test "$ROOT/test/host/test_timers.lua"
./host_test "$ROOT/test/host/test_ecs.lua"
./host_test "$ROOT/test/host/test_math.lua"
./host_test "$ROOT/test/host/test_ini.lua"
./host_test "$ROOT/test/host/test_json.lua"
./host_test "$ROOT/test/host/test_savedata.lua"
./host_test "$ROOT/test/host/test_batt.lua"
./host_test "$ROOT/test/host/test_power.lua"
./host_test "$ROOT/test/host/test_os.lua"
./host_test "$ROOT/test/host/test_hardware.lua"
./host_test "$ROOT/test/host/test_sound.lua"
./host_test "$ROOT/test/host/test_sfont.lua"
./host_test "$ROOT/test/host/test_pgf.lua"
./host_test "$ROOT/test/host/test_compat.lua"
OPENLUA_ROOT="$ROOT" ./host_test "$ROOT/test/host/test_3d.lua"
# Splash defaults are relative to the working directory, like script.lua paths.
(cd "$ROOT" && OPENLUA_ROOT="$ROOT" "$BUILD/host_test" "$ROOT/test/host/test_splash.lua")
OPENLUA_ROOT="$ROOT" ./host_test "$ROOT/test/host/test_osk.lua"
(cd "$ROOT" && OPENLUA_ROOT="$ROOT" "$BUILD/host_test" "$ROOT/test/host/test_game.lua")
OPENLUA_ROOT="$ROOT" ./host_test "$ROOT/test/host/test_cam.lua"
OPENLUA_ROOT="$ROOT" ./host_test "$ROOT/test/host/test_peripherals.lua"
OPENLUA_ROOT="$ROOT" ./host_test "$ROOT/test/host/test_net.lua"
