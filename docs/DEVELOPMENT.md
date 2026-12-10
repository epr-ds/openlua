# Development Guide

## Prerequisites

- Docker (recommended) or a local PSPSDK toolchain (`psp-gcc`, `psp-ld`, ...).
- `gcc`, `make` and `bash` for the host tests.
- Python 3 for asset generators.

The build script uses `pspdev/pspdev:latest` through a local
`openlua-pspdev:local` builder image that adds `ccache`.

## Build

```bash
# Standard incremental build (Docker)
bash docker/build.sh

# Clean rebuild; run the two steps separately
bash docker/build.sh clean
bash docker/build.sh
```

The first build creates the builder image and populates
`docker/.cache/ccache`; subsequent builds, including clean rebuilds, reuse
cached compiler output. The cache directory is git-ignored and can be deleted
at any time with `rm -rf docker/.cache/ccache`.

Environment overrides:

| Variable | Default | Purpose |
|---|---|---|
| `JOBS` | detected CPU count | Parallel `make` jobs |
| `PSPDEV_IMAGE` | `pspdev/pspdev:latest` | Base toolchain image |
| `OPENLUA_BUILDER_IMAGE` | `openlua-pspdev:local` | Cached builder image tag |

When not running as root, the container uses the current user ID so generated
objects and `EBOOT.PBP` stay owned by you.

Outputs:

- `EBOOT.PBP` — deploy to `PSP/GAME/OpenLua/`
- `openlua.elf` — intermediate ELF

The PGF font path uses OpenLua's own revision-2 decoder in `engine/font/pgf.c`
(loader/atlas), `pgf_decode.c` (container and bitmap decoding), `pgf_height.c`
(OneLua textheight simulation) and `pgf_draw.c` (rendering); it does not link
Sony's `sceLibFont` and does not need a game's `libfont.prx`, so PGF fonts such
as `oneFont.pgf` load on real hardware and in PPSSPP. No Sony PGF asset is
bundled. Unsupported containers fall back to a same-stem `.png` atlas.

Do not run `bash docker/build.sh clean all` in one invocation: the PSPSDK
makefile parallelises them and the link can race.

Local toolchain build:

```bash
make            # uses $(psp-config --pspsdk-path)
make clean
```

## Host tests

Host-testable pieces (VFS, timers, OneLua math/battery/OS/hardware helpers,
power/OS/hardware bindings, transform math, OBJ/MTL parsing, PBP/SFO parsing,
archive containers, PGF/SFont atlas packing, splash image loading, OSK argument
handling, game image extraction, camera value mapping and absent-hardware
behaviour, network URL/response parsing and loopback TCP/HTTP/FTP paths, Lua
modules):

```bash
bash test/host/run.sh
```

Expected: `olfs: 47 checks, 0 failed`, `transform: 176 checks, 0 failed`,
`textwrap: 25 checks, 0 failed`, `psmf: 20 checks, 0 failed`,
`pbp: 53 checks, 0 failure(s)`, `archive: 78 checks, 0 failed`,
`obj: 26 checks, 0 failed`, `battery: 16 checks, 0 failed`,
`cam: 23 checks, 0 failure(s)`, `umd: 12 checks, 0 failure(s)`,
`net: 79 checks, 0 failure(s)`, `RESULT: 10 passed, 0 failed` for the OS C
helpers, `RESULT: 60 passed, 0 failed` for the hardware helpers,
`maps: 26 checks, 0 failed`, `sound: 70 checks, 0 failed`,
`mp3_stream: 11 checks, 0 failed`,
`sfont C: 20 checks, 0 failure(s)` and `pgf C: 17 checks, 0 failure(s)`
(769 C checks total), then `RESULT: 46 passed, 0 failed`,
`RESULT: 21 passed, 0 failed` for timers, `RESULT: 134 passed, 0 failed` for
ECS, `RESULT: 23 passed, 0 failed` for math, `RESULT: 24 passed, 0 failed` for
INI, `RESULT: 89 passed, 0 failed` for JSON, `RESULT: 64 passed, 0 failed` for
savedata, `RESULT: 22 passed, 0 failed` for battery,
`RESULT: 14 passed, 0 failed` for power, `RESULT: 61 passed, 0 failed` for the
OS Lua surface, `RESULT: 67 passed, 0 failed` for hardware,
`RESULT: 13 passed, 0 failed` for sound, `sfont Lua: 19 assertions,
0 failure(s)`, `pgf Lua: 20 assertions, 0 failure(s)`,
`RESULT: 33 passed, 0 failed` for the 3D handle/API surface,
`splash Lua: 20 assertions, 0 failure(s)`,
`osk Lua: 54 assertions, 0 failure(s)`,
`game Lua: 46 assertions, 0 failure(s)`,
`cam Lua: 90 assertions, 0 failure(s)`,
`archive Lua: 44 assertions, 0 failure(s)`, `peripherals Lua: 89 assertions,
0 failure(s)` and `net Lua: 94 assertions, 0 failure(s)` (1144 Lua assertions
total). The ECS suite covers generational handle invalidation after slot reuse,
foreign-world rejection, foreign-userdata equality, component identity and
`false` values, query ordering and mutation during iteration, system
filters/order/error propagation, removal during update, auto-name collisions,
clear during a query or system callback, component release and GC churn. The PGF
tests use `test/host/pspfont_stub.c` in place of the PSP system library; real
PGF rendering is checked separately in PPSSPP. The 3D host test exercises
parse/load/transform/render bookkeeping only; GE output is checked in PPSSPP.
The splash test loads and validates the generated PNGs but skips the timed
display loop, which is PPSSPP-verified. The OSK host test validates defaults,
clamping, UTF-8 round trips, empty input and error paths; the system dialog is
PPSSPP-verified. The game suite covers the PBP/SFO parser, Lua metadata, image
extraction and malformed-file paths; extracted artwork is PPSSPP-verified.
The camera C test covers the OneLua-to-PSPSDK effect/EV/zoom mappings and
clamping; the Lua suite checks the absent-hardware contract, setters and
argument errors. PPSSPP's dummy camera frames verify the active video path.
The peripheral C test covers UMD type names and the four-decimal size format;
its Lua suite covers the absent UMD drive, inactive USB modes and the
documented SIO/IR stubs, including argument errors. PPSSPP verifies UMD
present/init/type and the USB state flags.
The networking C suite exercises URL and IPv4 validation plus live TCP, HTTP and
FTP requests against in-process loopback servers; its Lua suite checks argument
handling, socket lifecycle, HTTP response fields and the absent-network
contract. No real WiFi, adhoc or Bluetooth hardware is involved.
Build output is kept in `out/build.log`; the script prints it only when a build
fails.

## Hardware test menu

`demos/tester.lua` exercises every module on a real PSP. Build the EBOOT, then
stage `EBOOT.PBP`, `script.lua` and `assets/` in one step:

```bash
bash docker/build.sh
bash tools/package_tester.sh            # -> out/tester-package/
```

Copy the staged `PSP/` tree to `ms0:` or `ef0:` and launch it. START writes
`test_report.txt`; interactive USB/network/camera/OSK/PMF actions only run on
an explicit key press. See [TESTER.md](TESTER.md) for the page list, controls,
model profiles, safety rules and the current PPSSPP-only result.

Repository hygiene check:

```bash
bash tools/check_repo_hygiene.sh
```

This fails if `*.o`, `*.elf`, `*.pbp`, `EBOOT.PBP`, `PARAM.SFO` or an AppImage
is tracked. The generated `assets/sample.pbp` test fixture is the exception.

The script builds all host targets with `-Wall -Wextra -Werror` and runs the C
tests (`test_olfs.c`, `test_transform.c`, `test_psmf.c`, `test_pbp.c`,
`test_obj.c`, `test_batt.c`, `test_cam.c`, `test_umd.c`, `test_net.c`,
`test_os.c`, `test_maps.c`, `test_sound.c`, `test_sfont.c`, `test_pgf.c`) plus
the Lua suites for files/INI/JSON/savedata/timers/math/battery/power/os/
hardware/font/sfont/pgf/3D/splash/osk/game/cam/peripherals/network in `out/`. Compiler
output is captured in `out/build.log` and shown only if a build fails.

## Project layout

```text
engine/
  core/   main.c, olreg.c/h, stb_impl.c
  gfx/    gfx.c/h (surface + GE + batched sprite runs),
          gfx_batch.c (batched text runs),
          draw.c/h (primitives), gfx3d.c/h (3D GE),
          splash.c/h (splash screens)
  img/    image.c/h (Lua image module, stb decode), image_mem.c (in-memory
          decode for extracted data)
  font/   font.c/h (handles + loaders), font_atlas.c (lazy packing),
          font_draw.c (drawing/metrics), font_lua.c (Lua bindings),
          font_internal.h; pgf.c/h (PGF loader/atlas), pgf_decode.c,
          pgf_height.c (OneLua textheight), pgf_draw.c, pgf_internal.h
  snd/    sound.c/h (WAV/VMA/MP3 + PSP audio), minimp3_impl.c
  input/  buttons.c/h
  util/   timers.c/h, olmath.c/h (OneLua math helpers)
  fs/     olfs.c/h (platform VFS), files.c/h, archive.c/h, ini.c/h
  data/   json.c/h, psmf.c/h, pbp.c/h (PBP + PARAM.SFO parser)
  net/    net.c/h (shared stack refcount, TCP/DNS helpers)
  sys/    savedata.c/h, battery.c/h, power.c/h, os.c/h, osk.c/h, game.c/h,
          cam.c/h, umd.c/h, usb.c/h, sio.c/h, ir.c/h, wlan.c/h, socket.c/h,
          http.c/h, ftp.c/h, adhoc.c/h, bluetooth.c/h
  maps/   maps.c/h
  3d/     obj.c/h (OBJ/MTL), amg.c/h, cam3d.c/h, texture3d.c/h, model3d.c/h
third_party/
  lua/src Lua 5.1.5
  stb/    stb_image.h, stb_image_write.h
  miniz/  miniz.c/h, miniz_zip, miniz_tdef, miniz_tinfl
  bzip2/  bzlib, blocksort, compress, decompress, huffman, crctable, randtable
assets/   demo/test assets (including assets/3d/ and the splash PNGs)
demos/    runnable Lua demos
docs/     architecture, API, development, tester and release guides
test/     host and on-device tests
tools/    asset generators (gen_font.py, gen_3d_assets.py, gen_splash.py, ...),
          package_tester.sh and local PPSSPP
```

## Adding a Lua module

1. Create `engine/<area>/<name>.c` and `.h` with a
   `void <name>_api_register(lua_State *L)` function.
2. Build the table with `lua_newtable` + `ol_setfuncs` + `lua_setglobal`.
3. Declare the register function in the header and call it from
   `register_api()` in `engine/core/main.c`.
4. Add the object file to `OBJS` in `Makefile`.
5. Prefer pure logic in a separate function so it can be host-tested.
6. Document the API in `docs/API.md` and add a demo/test if user-facing.

Keep handle tables small and fixed unless there is a clear ownership reason to
allocate dynamically. If a module stores a pointer owned by another Lua value
(for example a map's tileset), anchor it with a registry reference, as `map` does.

## Debugging boot

- `openlua.log` in the app directory receives boot markers and Lua errors.
- `flash0:/openlua_boot.txt` (with `app0:` fallback) receives short early-boot
  markers from `main.c`.
- On a Lua error, the engine closes the state and displays the error on the
  debug screen.
- In PPSSPP: disable software rendering and enable fast memory if needed.

If `main()` never runs, the failure is before Lua starts: check the EBOOT,
toolchain link order and module imports.

## Storage paths

| Context | Paths |
|---|---|
| PSP app directory | `app0:/`, current directory after `chdir_to_appdir` |
| Memory Stick / M2 | `ms0:/` |
| PSP Go internal storage | `ef0:/` |
| Host tests | `./`, `out/` |

`chdir_to_appdir` uses `argv[0]` and falls back to `app0:/` when the launch
path is unavailable, so relative `script.lua`/asset paths work from Memory
Stick and PSP Go internal storage. Script discovery also tries the explicit
`app0:/script.lua` (and `SCRIPT.LUA`/`boot.lua`) paths, which resolve to the
EBOOT directory on either volume. `files.*` accepts either volume explicitly.

Savedata uses the canonical `ms0:/PSP/SAVEDATA` and `ef0:/PSP/SAVEDATA` paths
(never the driver-specific `ms0:PSP` form), creates the missing directory on
the first writable root, keeps an existing game on its current volume, and
searches both volumes for loads and deletes. `files.copy` works across
volumes; `files.move` uses copy + delete when `sceIoRename` cannot cross from
`ms0:` to `ef0:` (or back).

## Coding conventions

- C99, 4-space indent, braces on the same line for functions and control flow.
- Keep platform code inside `#if defined(__PSP__)`; expose a portable core.
- Check PSP API return values; audio and file calls can fail when a channel or
  path is unavailable.
- Pixel buffers are ABGR and must use the `realW` stride, never the logical
  width, when addressing rows.
- Power-of-two padding is mandatory for GE textures.
- CPU writes to texture memory must be ordered against queued GE draws. Use
  the `gfx_surface_*` mutators or call `gfx_cache_note()` after writing a
  surface directly; the writeback is deferred and coalesced, so do not add a
  dcache flush per pixel or per image.
- Do not log secrets or dump whole user files.

## Common pitfalls

| Symptom | Likely cause |
|---|---|
| Blank frame after `screen.flip()` | Frame clear/swap ordering (#19) |
| Garbled scaled sprite | Wrong stride or non-power-of-two upload (#20) |
| Save not found on PSP | Save root probe did not create the directory (#24) |
| `power.off()` enters standby instead of switching off | PSPSDK has no user-mode software shutdown; use the hardware power switch (#34) |
| Script unexpectedly relaunches | `os.restart()` is destructive and PSP-only; keep it behind an explicit user action (#35) |
| `os.password()`/`os.cfw()` look empty or `UNK` | PSPSDK has no public password or reliable CFW query; these are documented fallbacks (#35) |
| `hw.baryon()`/`tachyon`/`board`/`gen`/`nand` all show `UNK` | Motherboard, fuse and NAND identity need kernel-mode IDStorage/syscon; user-mode builds return documented fallbacks (#36) |
| `hw.volume()` shows `27` and does not change PPSSPP audio | PPSSPP 1.20.4 has no `/CONFIG/SYSTEM/SOUND` registry category; OpenLua reports a session-local `27`/`0` fallback and still writes the registry when available (#36) |
| `hw.audioout()` always shows `0` in PPSSPP | PPSSPP 1.20.4's `sceAudioRoutingGetMode` HLE always returns `0`; the setter still selects the route (#36) |

## PSP model compatibility

| Model | Application storage | Save/file roots | Status |
|---|---|---|---|
| PSP-1000 | `ms0:` | `ms0:` | Boot and full START batch passed on a PSP-1001; interactive demo retest pending |
| PSP-2000 / 3000 | `ms0:` | `ms0:` | Code path and host tests; device verification pending |
| PSP Go N1000 | `ef0:` internal or `ms0:` M2 | `ef0:` internal + `ms0:` M2 | `app0:`/`ms0:` boot, savedata and file paths verified in PPSSPP 1.20.4; internal `ef0:` + M2 cross-volume verification needs real hardware (#31) |
| Host tests | `./` | `./` + `data/` | Covered by the host suite, including cross-volume copy/move |

The build targets the 6.00+ PSPSDK API (`_PSP_FW_VERSION=600`) and is intended
for current custom firmware. Verify boot, controller, display and audio on
real hardware before release.

PPSSPP 1.20.4 exposes `ms0:` (memory stick) and `app0:`, but it has no PSP Go
model option (its `PSPModel` setting only offers PSP-1000 and PSP-2000/3000)
and it does not emulate the PSP Go's `ef0:` internal-storage volume. PPSSPP can
therefore verify `app0:`/`ms0:` boot, savedata and filesystem paths, but not
the Go model or `ef0:` itself. The host suite models two independent save
roots and exercises the copy + delete cross-volume move fallback; see
`demos/storage.lua` for the on-device check.

## Continuous integration

`.github/workflows/build.yml` runs on every push and pull request:

1. host `test/host/run.sh` plus the repository hygiene check;
2. PSPSDK Docker build producing `EBOOT.PBP`;
3. `EBOOT.PBP` artifact upload.
