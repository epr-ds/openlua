# Architecture

OpenLua is a single-threaded Lua 5.1 host for the PSP. It embeds the vendored
Lua runtime, registers engine modules as global Lua tables, and runs one
`script.lua` to completion.

```text
script.lua
    │
    ▼
engine/core/main.c ── register_api() ──────────────────────────────┐
    │                                                              │
    ├── gfx/     GE pipeline, surfaces, primitives  (screen, draw,   │
    │            splash)                                             │
    ├── img/     PNG/JPEG/BMP decode via stb_image   (image)        │
    ├── font/    PGF + SFont atlas renderer          (font, sfont)  │
    ├── snd/     WAV/VMA decode, MP3 stream + PSP    (sound)        │
    ├── input/   sceCtrl polling                     (buttons)      │
    ├── util/    timers + OneLua math helpers         (timers, math) │
    ├── fs/      portable VFS, files, ini            (files, ini)   │
    ├── data/    JSON + PSMF + PBP/SFO parsing       (json, game)   │
    ├── sys/     saves + battery + power + os + hw + osk + game + cam +   │
    │            umd/usb/sio/ir                                           │
    ├── maps/    tile grid renderer                  (map)          │
    ├── 3d/      OBJ/MTL parser, camera, 3D textures  (amg, cam3d,   │
    │            and model state                      texture3d,    │
    │                                                 model3d)      │
    └── video/   PMF playback via sceMpeg            (pmf)          │
                                                                   │
                                                            Lua globals
```

## Boot sequence

`engine/core/main.c:203`

1. Register the PSP exit callback.
2. `chdir` to the directory containing the executable (`argv[0]`), falling
   back to `app0:/`. `app0:` resolves to the EBOOT directory on both Memory
   Stick (`ms0:`) and PSP Go internal storage (`ef0:`).
3. Initialise the GE (`gfx_init`).
4. Create the Lua state and open the standard libraries.
5. Register engine modules (`register_api`).
6. Find and run `script.lua` (or `SCRIPT.LUA` / `boot.lua`, an `argv` path, or
   the explicit `app0:/` equivalents).
7. On error, write `openlua.log` and fall back to the debug screen.

Boot tracing also appends short markers to
`flash0:/openlua_boot.txt`, with an `app0:` fallback.

## Lua binding pattern

Every module follows the same shape:

```c
static const luaL_Reg module_funcs[] = { ... };

void module_api_register(lua_State *L)
{
    lua_newtable(L);
    ol_setfuncs(L, module_funcs);
    lua_setglobal(L, "module");
}
```

`engine/core/olreg.c` is a tiny helper that pushes each C function and sets it
as a field. Handles are 1-based integers into global tables (`FONT_MAX`,
`MAP_MAX`, and a sound slot table that grows on demand). Userdata is only used
for `image` and `timers`, primarily to attach `__gc`.

## Rendering pipeline

`engine/gfx/gfx.c`

- `OL_Surface` is a 32-bit ABGR pixel buffer with power-of-two `realW`/`realH`
  pitch. Pixel storage is 16-byte aligned and textures are uploaded straight
  from this buffer.
- `gfx_init` allocates three 512x272x4 buffers as 8192-byte-aligned EDRAM
  offsets and configures the GE for 2D sprites. GU draw/display/depth buffer
  APIs take VRAM offsets, not absolute `0x04000000` pointers;
  `gfx_vram_fb()` adds `sceGeEdramGetAddr()` only for callers that need a real
  scanout address (PMF).
- The 2D depth range is `0..0xFFFF`, the depth buffer clears to 0 and the
  comparison is `GU_GEQUAL`, so the default `z=0` plane renders and larger
  z-indexes draw in front. Face culling is disabled because flips and rotation
  can reverse quad winding.
- `gfx_blit` is the per-sprite entry point. `transform.c` computes the four
  destination vertices and normalised UVs; `gfx_blit` converts UVs to the
  texel coordinates the GE samples and appends the quad to a fixed sprite
  run. Consecutive quads that share a surface submit as one `GU_TRIANGLES`
  array (up to 64 quads), using the same two-triangle fan split so coverage
  is unchanged; a lone quad keeps the original four-vertex `GU_TRIANGLE_FAN`.
  Scale, rotation, flips, pivot and tint are applied per quad.
- `draw.c` appends solid primitives to the shared GE list with
  `gfx_raw_begin`; gradient quads rely on the smooth-shading state configured
  in `gfx_init`.
- `screen.flip()` calls `gfx_flip_scene()`; host builds call `sound_pump()`
  first, while PSP builds feed audio from per-sound output threads.

### Fonts

`engine/font/font.c` keeps up to eight font handles and dispatches three
loaders. `font.load(path)` decodes a revision-2 PGF with the in-process
software decoder (`pgf.c`, `pgf_decode.c`, `pgf_height.c` and `pgf_draw.c`); no
Sony `sceLibFont`/`libfont.prx` is linked or required. `font.new(path, cellW,
cellH)` describes a fixed cell grid from a PNG, and `sfont.load` accepts a
classic SFont strip with magenta top-row separators and variable advances (or a
fixed 95-cell sheet as a fallback). All three share the same handle table and
print/textwidth path; PGF glyphs use the batched text renderer while PNG/SFont
glyphs use `gfx_blit`.

The font code is split by responsibility. `font.c` owns the handle table and
the PGF/PNG/SFont loaders, `font_atlas.c` lazily repacks sheets into <=512 px
textures, `font_draw.c` implements glyph/string drawing and measurement, and
`font_lua.c` holds the `font`/`sfont` tables and `screen.*` hooks. On the PGF
side, `pgf.c` parses the container and builds the atlas, `pgf_decode.c` holds
the bounds-checked bit readers/record and RLE decoders, `pgf_height.c`
reproduces OneLua's loader-time height simulation, and `pgf_draw.c` renders
glyphs and baked shadows through batched text runs (`gfx_blit_text_run`). The
split is internal: `font_internal.h` and `pgf_internal.h` are the only
cross-module interfaces.

PGF loading parses the container's metric and index tables, reads printable
ASCII (`0x20`..`0x7E`) 4-bit coverage bitmaps with a bounds-checked LSB-first
bit reader, packs those bitmaps into a <=512 px atlas, and expands them to
white ABGR with alpha. Advances and horizontal bearings remain 26.6
fixed-point internally, so PGF text is proportionally spaced. `screen.textheight`
returns the line height computed by the loader's finalize simulation (the value
OneLua stores in its font struct, not the visible ink span) and ignores the size
argument; the vertical anchor is `0.7 * maxAscender`, mirroring OneLua's default
text size. PGF shadow maps are parsed alongside the glyphs and the baked shadow
bitmaps are drawn in a first pass, matching intraFont. No PGF file is bundled: the demo uses `flash0:/font/ltn0.pgf`.

The PNG and SFont loaders decode the source image and repack its glyphs into a
texture atlas no wider than 512 px on first draw. The PSP GE cannot address
textures wider than 512 px, so the 760x16 fixed sheet and the ~782x8 classic
strip cannot be uploaded as-is. Repacking is internal: glyph counts, cell
metrics, advances, handles and Lua-visible results are unchanged. Fixed grids
use a <=512 px multi-row atlas; SFont glyphs are packed variable-width row by
row. PGF atlases use the same width limit and a single generated height.

### Frame lifecycle

2D draws append to one 256 KiB `GU_DIRECT` display list with a 4 KiB safety
headroom. `gfx_flip_scene` finishes and syncs that list once per frame, swaps
buffers, waits for vblank, then appends the colour/depth clear for the next
draw buffer to a new list, so the following draws batch behind it.
`gfx_clear_scene` drains earlier work and appends the same clear immediately.

`draw.c` primitives reserve list space with `gfx_raw_begin` and append their
own `sceGu` state and vertices; `gfx3d.c`, PMF handoff, the OSK and shutdown
call `gfx_flush` before starting a raw list or changing display/GE state.
`gfx_surface_free` drains the list first so a queued blit cannot read freed
pixels.

CPU-written textures are ordered against queued draws with a lazy dirty flag.
The `gfx_surface_*` mutators and `gfx_cache_note` drain any queued draw before
pixels change, then mark the cache dirty; the next draw performs one
`sceKernelDcacheWritebackAll()` before opening the list that samples the new
pixels. `gfx_batch.c` collects a PGF text run into one `GU_SPRITES` array per
chunk (up to 64 glyphs), shares the atlas texture/filter/wrap/blend state
across the run, and streams longer strings through a fixed stack buffer without
per-frame allocation. `gfx_blit_text` routes single glyphs through the same
batched path, so clipping, quarter-texel UVs and sub-pixel placement stay
identical. The atlas state is re-issued after any reserve that drains the list.

`gfx.c` groups `gfx_blit` quads by surface in a fixed 64-quad buffer. A run
submits one `GU_TRIANGLES` array per 64 quads, while a single quad keeps the
four-vertex fan. Axis-aligned quads bypass the generic transform: unit-scale
quads write integer vertices and texel UVs, while scaled quads mirror the
transform's float expressions before rounding. Surfaces are power-of-two
padded, so these texel UVs equal the normalized values multiplied back by
`realW`/`realH`; rotated quads keep the full pivot/rotation path.
`gfx_blit_tiles` appends the axis-aligned, unscaled tiles
collected by `map.blit` to the same buffer; because tiles share one surface,
their texel UVs and vertex positions are written directly instead of rebuilding
the pivot/rotation transform per tile. Both paths split runs at the same
64-quad and texture-change boundaries. The nearest-sampled sprite pipeline and
the bound texture are cached, so consecutive runs only re-issue
`sceGuTexImage` when the surface changes. Pending sprite quads are flushed
before text, raw primitives, clears, flips, texture teardown and CPU pixel
writes, preserving blend and depth order.

Fully clipped 2D work is skipped before submission. `map.blit` computes the
visible tile row/column range from the destination offset, walks only those
cells and batches them 64 at a time. `gfx_blit` rejects axis-aligned quads
whose destination rectangle lies entirely outside
`[0, gfx_screen_width()) x [0, gfx_screen_height())` before running the
pivot/rotation transform. A partially visible tile or quad is still submitted
and left to the GE scissor, so clipping and edge coverage are unchanged.
Rotated quads take the original transform path.

### 3D pipeline

`engine/3d/` keeps the portable data and `engine/gfx/gfx3d.c` owns all GE
state:

- `obj.c` is an original OBJ/MTL parser. It loads positions, `vt` UVs,
  `usemtl`/`Kd`/`d`, and resolves `map_Kd` relative to the MTL file. Convex
  faces are fan-triangulated; objects come from `o`/`g` groups.
- `model3d.c` converts each object into batches grouped by material, loads
  material textures through `texture3d`, and stores per-object
  position/rotation/scale. `render` walks the batches and submits them.
- `texture3d.c` wraps an `OL_Surface` (ABGR 8888) in a 1-based handle. PNG
  loading uses the same stb_image and surface allocator as `image.*`.
- `cam3d.c` stores position, look-at target, up vector and scene rotation;
  `cam3d.set` copies the state into `gfx3d.c`.
- `amg.c` owns scene lifetime, perspective, render style, fog and the 2D/3D
  switch. `amg.begin` starts a 3D depth-tested scene, `amg.mode2d(1)` restores
  depth-disabled 2D state, and `amg.update` swaps buffers and clears the next
  frame.

`gfx3d.c` uses `sceGumPerspective`/`sceGumLookAt`/`sceGumTranslate` etc. for
matrices, then submits `GU_TRIANGLES` with `GU_TEXTURE_32BITF |
GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D`. Vertex data is repacked
into the GE's texture/colour/position order before `sceGuDrawArray`; the
public `OL_3DVertex` stays in a readable position/UV/colour order. 3D texture
coordinates are normalised (0..1), unlike the texel-space UVs used by the 2D
blitter. Depth tests use `GU_LEQUAL` with a far-plane clear; culling is off
because the importers do not guarantee winding.

### Splash screens

`engine/gfx/splash.c` reuses the 2D blitter rather than adding another render
path. `show`/`old` collect one path or a table of paths, decode PNGs into
`OL_Surface` buffers with stb_image, and present each one for about two
seconds with a short fade. The image is centred on black and uniformly
downscaled if it is larger than 480x272 (each side must stay within the 512 px
GE texture limit). Missing images are skipped; a built-in geometric fallback
is drawn when nothing loads.

Before the first frame the module calls `gfx3d_finish()` so a preceding 3D
scene is left in the documented 2D state, clears the current draw buffer with
`gfx_clear_scene()`, and saves the clear colour so it can be restored when the
last image has been shown. Frames are presented through `gfx_flip_scene()`;
host builds also pump the software mixer. Input uses the same `sceCtrl`
edge detection as `buttons.read`: a fresh Cross/Circle/Start press advances
one image. The host build decodes and validates the files but does not enter
the timing loop, so the logic is covered by `test/host/test_splash.lua`.

### On-screen keyboard

`engine/sys/osk.c` exposes `osk.init(desc, text [, type [, textmax [, lines
[, mode]]]])`. Argument handling (required strings, defaults and clamping) is
portable. The PSP build converts UTF-8 to the dialog's UTF-16 buffers, builds a
`SceUtilityOskParams` with the system language/button-swap settings and runs
the `sceUtilityOsk` state machine:

```text
clear frame -> status -> INIT/VISIBLE/QUIT/FINISHED/NONE -> vblank -> swap
```

`PSP_UTILITY_DIALOG_VISIBLE` pumps `sceUtilityOskUpdate`, `QUIT` starts
shutdown and `NONE` ends the loop. The module calls `gfx3d_finish()` before
starting, saves the clear colour, and on every exit path restores the colour,
clears the presented buffers and leaves the 2D GE state. Text is converted
back from UTF-16 with surrogate clamping. The result is the edited UTF-8
string, `""` for an empty field, or `nil` on cancel/start/status failure.

The host build validates and echoes the truncated text instead of opening a
dialog; `test/host/test_osk.lua` checks defaults, clamping, UTF-8 round trips,
empty input and the error paths. The actual dialog is PPSSPP-verified.
PPSSPP 1.20.4's OSK HLE has no cancel control and always reports
`RESULT_CHANGED`, so the cancel/`nil` branch is host-tested and PSP-only.

### PBP metadata and artwork

`engine/data/pbp.c` is a pure, bounds-checked parser for the PBP container and
PARAM.SFO. `engine/sys/game.c` adds the file and Lua layer: it reads the 40-byte
PBP header, validates every section offset against the real file size, and reads
only the requested section (PARAM.SFO is capped at 128 KB and images at 4 MB).
`game.info` converts every `0x0404` integer value to a Lua number and every
`0x0004`/`0x0204` UTF-8 value to a string; `strnlen` is used because SFO strings
are not required to be NUL-terminated inside their declared value. Extracted
images are decoded with `stbi_load_from_memory` in `engine/img/image_mem.c` and
pushed as ordinary `OL.Image` userdata, so `image.*` and the normal `__gc` path
apply without temporary files.

Malformed input returns `nil`; the parser never trusts an offset or length from
the file. Only PBP is supported: ISO/CSO parsing and the destructive OneLua
`pack`/`add`/`remove`/`unpack`/`launch` operations are not registered. The
parser and Lua surface are host-tested with the generated `assets/sample.pbp`;
PPSSPP covers the extracted artwork.

### USB camera

`engine/sys/cam.c` owns the GO! CAM lifecycle and a small hardware abstraction
so the host build can compile without PSPSDK. `cam.init` starts the
`USBCamDriver` through `sceUsbStart`; `cam.begin` allocates a 1 MB driver work
area and a 512 KB JPEG frame buffer, configures 480x272 video at 30 fps with
the documented default image controls, and calls `sceUsbCamStartVideo`.
`cam.term` stops video and unloads the driver.

`cam.render` reads one `sceUsbCamReadVideoFrameBlocking` JPEG frame, decodes it
with `stbi_load_from_memory` through `image_surface_from_memory`, and submits
it with the normal 2D blitter, optionally scaled. `cam.toimage` reuses
`image_push_memory`, so camera frames follow the same `OL.Image` ownership and
`__gc` rules as files. `cam.shot` decodes the frame and writes a PNG with
`stbi_write_png`.

OneLua's 1-based effect/EV enums and 1x..5x zoom are converted to the PSPSDK
enums in small pure helpers (`cam_effect_to_psp`, `cam_ev_to_psp`,
`cam_zoom_to_psp` and their reverse mappings), which are covered by
`test/host/test_cam.c`. The host build reports no camera attached, so
`test/host/test_cam.lua` checks the documented `false`/`0`/`nil`/`-1` contract.
PPSSPP's dummy camera frames exercise the active init/begin/render/toimage/shot
path; its control get/set HLE is incomplete, and no real GO! CAM hardware was
available.

### UMD, USB and serial peripherals

`engine/sys/umd.c` wraps the read-only UMD lifecycle. `umd.init` checks
`sceUmdCheckMedium`, activates `disc0:` and waits for `PSP_UMD_READY` with a
five-second timeout. Metadata comes from `disc0:/PSP_GAME/PARAM.SFO` through
the same `game_push_sfo_table` helper as `game.info`, so both paths share one
bounds-checked parser. `umd.size` walks the mounted tree with
`engine/fs/olfs.c`, using a depth/entry budget instead of trusting sector
counts. `dumpiso`/`launch` are left unregistered because they write disc
images or start other applications.

`engine/sys/usb.c` starts `USBBusDriver` + `USBStor_Driver` and activates PID
`0x282`; that path uses only standard PSPSDK imports and works in PPSSPP.
`usb.umd`/`flash*` would need `pspUsbDeviceSetDevice` from Sony's optional
`_usbdevice.prx`. A *static* import of that library makes the EBOOT fail to
load with `8002013C` when the module is not already running, so the standard
build omits the import; those calls are no-ops and `usb.isactive` stays false.
A custom build that preloads `_usbdevice.prx` can restore the device modes.
USB storage and `cam` share the port, so callers must stop one before starting
the other.

`engine/sys/sio.c` and `engine/sys/ir.c` keep the OneLua signatures but have no
hardware backend. A user-mode EBOOT cannot touch the UART registers or install
the SIRC interrupt handler safely, and PSPSDK has no user-mode SIO syscall.
They therefore report the documented empty results (`init` 0, `read`/`get`
`-1`/`nil`, sends no-ops) so scripts can probe and fall back. A future
kernel-mode build only needs to replace the `*_hw` hooks.

The portable UMD helpers (`umd_type_name`, `umd_format_size`) are covered by
`test/host/test_umd.c`; the absent-hardware contract for all four modules is in
`test/host/test_peripherals.lua`. PPSSPP verifies UMD present/init/type and the
USB state flags. It does not implement `_usbdevice` or a UART/IR driver, so
those paths remain hardware/CFW-only.

### Networking

`engine/net/net.c` is a reference-counted portability layer over the PSP
network stack and POSIX sockets. The first `ol_net_acquire` calls `sceNetInit`
and `sceNetInetInit` (then `sceNetApctlInit` and `sceNetResolverInit` when
available); the last `ol_net_release` tears them down in reverse order. Modules
own their own reference, so a socket teardown cannot disconnect a WiFi session
that `wlan` is still using. The same layer provides TCP connect/listen/accept/
send/recv helpers, IPv4 parsing/formatting, DNS resolution and millisecond
timeouts.

`engine/sys/wlan.c` exposes the connection-state and query subset over
`sceNetApctl`. Profile enumeration and mutation stay inside Sony's dialog, so
`getconfigs`/`scan` return empty tables and `autoconnect` is a validated no-op.
`engine/sys/socket.c` wraps TCP descriptors as Lua userdata with `__gc` and
tracks up to 64 handles for `socket.term()`. `engine/sys/http.c` implements a
synchronous HTTP/1.x client with URL validation, redirect handling, cookies,
chunked decoding and strict body/header limits; HTTPS is rejected because
PSPSDK has no TLS client. `engine/sys/ftp.c` runs an anonymous read-only
passive FTP server on a thread, roots it at the working directory and rejects
path escapes as well as all write/rename/delete commands. `engine/sys/adhoc.c`
handles the `sceNetAdhoc` lifecycle, the WLAN-switch guard, MAC and peer-list
queries; its matching/PDP calls return documented empty results.
`engine/sys/bluetooth.c` is an unavailable compatibility stub because the PSP
has no built-in radio and PSPSDK has no Bluetooth stack.

The pure URL/response parsing and the live loopback TCP, HTTP and FTP paths are
covered by `test/host/test_net.c` (79 checks); the Lua surface and
absent-network contract are in `test/host/test_net.lua` (94 assertions). All
transfers are plaintext and the FTP server has no authentication, so these
features are opt-in and intended for trusted scripts and networks. PPSSPP
confirmed module registration and the safe-absence path only; no real WiFi,
adhoc, Bluetooth or LAN network was exercised.

## Audio pipeline

`engine/snd/sound.c`

1. `sound.load` either decodes the whole file (8 MB cap) or opens a stream:
   - WAV: PCM 16-bit, mono/stereo, any sample rate;
   - VMA/VOX: 4-byte sample count + 22050 Hz mono PCM;
   - MP3: detected by extension/ID3/frame sync and streamed through minimp3
     (`third_party/minimp3` + `engine/snd/minimp3_impl.c`), so long music
     tracks never sit in RAM.
2. Stereo is downmixed; everything is linearly resampled to 44100 Hz. That is
   not a choice: `sceAudioChReserve` takes no rate and channels 0..7 always mix
   at the system rate. MP3 does this per decoded frame with a fractional read
   position carried across frames.
3. MP3 input is fed to minimp3 from a 64 KB window, but a frame is never
   handed over truncated (unless the file really ends there): minimp3 drops its
   decoder state, including the Layer III bit reservoir, when the buffer ends
   mid-frame, and every frame that refers back into it then fails. That cost
   about 1% of a track before the refill guard was added.
4. `sound.play` reserves a hardware channel (`sceAudioChReserve`); explicit
   channels 1..8 and automatic next-free allocation share the same path. The
   reserve call names `PSP_AUDIO_FORMAT_MONO` (0x10) because the staging buffer
   is mono; `pspaudio.h` declares that as an `enum`, so an `#ifndef` fallback
   would redefine it to `0` — the stereo value — and make the driver read twice
   the samples out of every buffer. `sound.c` only supplies a fallback for host
   builds and a `snd_audio_format_check` typedef stops the PSP build if the
   constants ever become equal.
5. On PSP, `sound.play` also starts a per-sound output thread. It fills one of
   two private 1024-sample buffers and hands it over with
   `sceAudioOutputBlocking`, which paces the loop off the hardware clock. A
   hardware channel holds one buffer and the driver reads it in place, so the
   old flip-driven pump both gapped between chunks and, for MP3, rewrote the
   staging buffer while it played. Host builds keep the `sound_pump` path
   (`screen.flip()` feeds a chunk when the channel drains) so the suite can
   exercise the mixer without threads.
6. `sound.stop`/`sound.free` join the output thread and drain the channel
   before releasing it; natural end of playback releases it from the thread.
7. Loaded sounds are not capped: games keep their whole SFX catalogue resident
   and reuse the handles, so the slot table grows in small steps. Only eight
   channels can play at once, which is a hardware limit, but any number of
   sounds may be loaded.

## PMF playback

`engine/video/pmf.c` is PSP-only. `pmf.run` loads the AV codec modules, opens
the file with `sceIoOpen`, validates the 2048-byte PSMF header through the
portable `engine/data/psmf.c` parser, and streams the MPEG program stream
through a custom `SceMpegRingbuffer`. H.264 frames are decoded to a 512x272
main-memory buffer and composited into the inactive GE display buffer at the
requested position; ATRAC3+ audio is decoded and played through a reserved
audio channel. The callback can pause, resume or stop playback between frames.

The parser is host-tested, while the decoder is exercised on-device/PPSSPP.
`pmf.run` is intentionally blocking; scripts should keep `onPmfPlay` short.

## Storage and data

`engine/fs/olfs.c` is the only platform-specific filesystem layer. It provides
PSP (`sceIo*`) and POSIX backends behind the same API. Higher layers are pure
logic and are host-testable:

| Module | API | Storage |
|---|---|---|
| `files.c` | `files.*` | any mounted path |
| `archive.c` | `files.scan/extract/extractfile` | ZIP, TAR, GZIP, BZIP2 |
| `ini.c` | `ini.read/write` | text INI, section-aware |
| `savedata.c` | `data.save/load/delete` | `ROOT/PSP/SAVEDATA/<GAMEID>/` |
| `json.c` | `json.decode/encode/load/save` | bounded files + atomic writes |
| `maps.c` | `map.*` | in-memory tile grid over a tileset |

On host builds `savedata` falls back to `./PSP/SAVEDATA`. On PSP it probes
M2 (`ms0:/PSP/SAVEDATA`) and PSP Go internal storage
(`ef0:/PSP/SAVEDATA`), creates the directory when needed, and searches both
roots for loads and deletes. Volume joins always include the canonical `/`
after the device prefix. `olfs_move` first tries `sceIoRename`, then falls back
to a recursive copy + delete when the source and destination are on different
volumes; the fallback refuses to overwrite an existing destination.

`engine/fs/archive.c` feeds the OneLua archive functions in `files.c`. ZIP
uses the vendored miniz reader (stored/deflate, ZIP64); TAR is parsed directly,
including ustar prefixes, GNU long names and pax `path`/`size` records. GZIP
members are parsed locally (header flags, CRC32/ISIZE trailer) and the raw
deflate payload is inflated with miniz, so `.gz` and `.tar.gz` share one code
path without a zlib dependency. BZIP2 streams use the vendored libbzip2
decompressor, which verifies block and combined CRCs itself; `.tar.bz2` is
recognised by decompressing the first tar block. RAR, 7z and xz are identified
by magic and reported as unsupported. Extraction writes to `<dst>.part` and
renames it on success, and every member name is checked for `..`, absolute
paths and device prefixes before any file is created. The sequential TAR path
can skip payloads with `fseek` on plain files and inflates or bunzips then
discards for compressed streams.

## Battery telemetry

`engine/sys/battery.c` registers the OneLua `batt` table. The read-only
functions map directly to the documented `scePower` API:

| Lua | PSPSDK |
|---|---|
| `batt.exists()` | `scePowerIsBatteryExist()` |
| `batt.charging()` | `scePowerIsBatteryCharging()` |
| `batt.lifepercent()` | `scePowerGetBatteryLifePercent()` |
| `batt.lifetimemin()` | `scePowerGetBatteryLifeTime()` |
| `batt.temp()` | `scePowerGetBatteryTemp()` |
| `batt.volt()` | `scePowerGetBatteryVolt()` |
| `batt.remaincap()` | `scePowerGetBatteryRemainCapacity()` |
| `batt.fullcap()` | `scePowerGetBatteryFullCapacity()` |
| `batt.low()` | `scePowerIsLowBattery()` |

Formatting helpers (`batt_format_lifetime`, `batt_format_volt`,
`batt_format_capacity`) avoid floating-point printf and are covered by
`test/host/test_batt.c`. The host build substitutes fixed mock values so the
Lua table can be exercised by `test_batt.lua`.

Battery serial/mode queries, mode changes, and EEPROM backup/restore have no
safe public user-mode PSPSDK API. Those Lua entry points keep the OneLua
signatures but return `"-"` or `0`; they never touch flash, EEPROM or NAND.

## Power management

`engine/sys/power.c` registers the OneLua `power` table:

| Lua | PSPSDK |
|---|---|
| `power.plugged()` | `scePowerIsPowerOnline()` |
| `power.suspend()` | `scePowerRequestSuspend()` |
| `power.lock()` | `scePowerLock(0)` |
| `power.unlock()` | `scePowerUnlock(0)` |
| `power.tick()` | `scePowerTick(PSP_POWER_TICK_ALL)` |
| `power.off()` | `scePowerRequestStandby()` |

The public PSPSDK has no user-mode software shutdown. `power.off()` therefore
requests standby, the closest safe operation; a full power-off still requires
the hardware power switch. The host build provides inert stubs, and the PPSSPP
demo exercises only `plugged`, `lock`, `unlock` and `tick` so it never suspends
or powers down the emulator. PPSSPP 1.20.4 does not implement
`scePowerLock`/`scePowerUnlock`, so the demo shows those two calls as failures
with an `HLE N/A` note; `plugged` and `tick` work in the emulator.

## OS compatibility

`engine/sys/os.c` extends the stock Lua `os` table; `os.time`, `os.date` and
`os.exit` are not replaced. The OneLua additions map to public PSPSDK calls:

| Lua | PSPSDK / implementation |
|---|---|
| `os.delay(ms)` | `sceKernelDelayThread(ms * 1000)` |
| `os.getdate()` | `sceRtcGetCurrentClockLocalTime()` |
| `os.nick()` | `sceUtilityGetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME, ...)` |
| `os.mac()` | `sceWlanGetEtherAddr()` |
| `os.language()` | `sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, ...)` |
| `os.ram()` | `sceKernelTotalFreeMemSize()` plus the unused part of the newlib heap reservation |
| `os.totalram()` | `sceKernelTotalFreeMemSize()` plus the full heap reservation, cached at module registration |
| `os.cpu([mhz])` | `scePowerGetCpuClockFrequency()` / `scePowerSetCpuClockFrequency()` |
| `os.bus()` | `scePowerGetBusClockFrequency()` |
| `os.infoms0()` / `os.infoef0()` | `statvfs()` on `ms0:/` and `ef0:/` |
| `os.cfw()` | `"UNK"`: no reliable public CFW detector |
| `os.versiontxt()` | `flash0:/etc/version.txt`, trimmed |
| `os.restart()` | `sceKernelLoadExec(cwd/EBOOT.PBP)`, explicit and PSP-only |

The filesystem helpers return `{ max, free, used }` in bytes. A zero-capacity
or failed `statvfs()` becomes `nil`, which is how PPSSPP and hosts without the
volume are reported. `os.password()` returns `""`; the public user-mode PSPSDK
has no parental-password query.

`power_set_default_clock()` runs once at boot and requests the post-3.50
official maximum through `scePowerSetClockFrequency(333, 333, 166)`, so the
engine does not inherit the firmware/CFW 222/111 default or depend on the
launcher's "GAME" clock setting. `os.cpu(mhz)` still changes the CPU clock at
runtime and reports the current value. Build with `make DEFAULT_CPU_MHZ=222`
to restore the old default, or `DEFAULT_CPU_MHZ=0` to leave the firmware/CFW
clock untouched; the value is compiled in as `OPENLUA_DEFAULT_CPU_MHZ` and
`engine/sys/power.c` falls back to 333 when the macro is absent.

`os.message`, `os.messagebox`, `os.initprx`, `os.stopprx` and `os.requiere`
are deliberate stubs in this pass. They validate the OneLua argument shape and
return the documented failure/no-selection values without opening a utility
dialog, loading a PRX or changing module state.

Host builds substitute fixed system-parameter, MAC, memory and clock mocks so
the Lua surface can be exercised without touching the test machine. The
`os.lua` demo calls only read-only queries; `os.exit()`, `os.restart()`, the
dialog calls and the PRX helpers are never invoked by the demo or host tests.

## Hardware information and audio

`engine/sys/hardware.c` registers the OneLua `hw` table. The user-mode subset
uses public PSPSDK calls:

| Lua | PSPSDK / implementation |
|---|---|
| `hw.getmodel()` | PPSSPP nickname marker, `ef0:/` probe, or `"UNK"` |
| `hw.firmware()` | `sceKernelDevkitVersion()` formatted as `major.minorRevision` |
| `hw.volume([level])` | `/CONFIG/SYSTEM/SOUND` `main_volume`, clamped 1..30 |
| `hw.mute([mode])` | `/CONFIG/SYSTEM/SOUND` `mute`, clamped 0/1 |
| `hw.headphone()` | `sceHprmIsHeadphoneExist()` |
| `hw.audioout([mode])` | `sceAudioRoutingSetMode()` / `sceAudioRoutingGetMode()` |
| `hw.led(led, state)` | `-1`; `sceSysconCtrlLED` is kernel-only |

The motherboard/fuse/NAND and region values require kernel-mode IDStorage or
syscon access. Their OneLua entry points are retained with predictable
fallbacks (`"UNK"`, `"0"`, `"false"`) rather than importing a kernel driver
from the user EBOOT. Registry access is isolated in
`hw_read_sound_key`/`hw_write_sound_key` and never runs in host builds. The
audio-route setter is the only call that changes console state, and the demo
never invokes it.

PPSSPP 1.20.4 does not expose `/CONFIG/SYSTEM/SOUND`, so the PSP build keeps a
session-local `27`/`0` fallback and still attempts the registry write. The
`hw.audioout()` getter reflects PPSSPP's HLE, which always returns `0`. The
`hardware.lua` demo calls only getters; setters and LED control are marked as
not run because they change console state.

Host builds use the same formatting/clamping helpers with fixed mocks. The
pure helpers are covered by `test/host/test_hardware.c`; the Lua surface is
covered by `test/host/test_hardware.lua`.

## Memory and limits

- `PSP_HEAP_SIZE_KB(20000)` — roughly 20 MB.
- Images are capped at 1024x1024 and padded to power-of-two dimensions.
- Fonts: 8 slots, cells up to 256x256. Decoded sheets are repacked into
  atlases no wider than 512 px, the PSP GE texture limit.
- Sounds: 8 slots, 8 MB in-RAM cap for fully decoded WAV/VMA. MP3 streams
  bypass it: only a 64 KB compressed window and one staging buffer per sound
  are resident.
- Maps: 8 slots, tileset anchored via the Lua registry until `map.free`.
- INI: 512-byte parse lines, 256 KB file cap.

## Host testing

The PSP headers keep most graphics/input code out of host builds. The storage
layer, timers, OneLua math helpers, battery formatting and host mocks, power
bindings and stubs, OS formatting and host mocks, hardware formatting/clamping
and host mocks, transform math, OBJ/MTL parsing, map geometry, sound parsing
and channel bookkeeping, PBP/SFO parsing, archive containers, URL/HTTP response
parsing, loopback TCP/HTTP/FTP paths, `engine/core/olreg.c`, and the Lua sources
compile and run on the host. `test/host/run.sh` covers OLFS paths/cwd,
transforms, OBJ/MTL parsing, PBP/SFO parsing, archive listing/extraction, map
geometry, sound, battery/OS/hardware formatting, networking, and Lua-level
files/INI/archives/savedata/timers/math/battery/power/os/hardware/sound/3D/
splash/osk/game/network tests.
`.github/workflows/build.yml`
runs the suite and produces an `EBOOT.PBP` artifact on every push and PR.

## Module map

| Directory | Responsibility | Public API |
|---|---|---|
| `engine/core` | boot, Lua registration | `color`, `screen.clear/flip` |
| `engine/gfx` | surfaces, GE, primitives, splash screens | `draw.*`, `splash.*` |
| `engine/img` | image decode (file and memory), blits, transforms | `image.*` |
| `engine/font` | Software PGF decoder (revision 2), PNG/SFont loaders, atlas packer | `font.*`, `sfont.*`, `screen.print` |
| `engine/snd` | audio decode and output | `sound.*` |
| `engine/input` | controller polling | `buttons.*` |
| `engine/util` | millisecond timers, OneLua math helpers | `timers.*`, `math.*` |
| `engine/ecs` | entity/component/system worlds with generational slots | `ecs.*` |
| `engine/fs` | files, INI, archive reader, portable VFS | `files.*`, `ini.*` |
| `engine/data` | JSON parser/serializer, PSMF header parser, PBP/PARAM.SFO parser | `json.*`, PMF validation, PBP metadata |
| `engine/net` | shared network-stack refcount, TCP/DNS helpers | used by the networking modules |
| `engine/sys` | save slots, battery, power, OS queries, hardware info/audio, OSK, PBP metadata, networking | `data.*` / `savedata.*`, `batt.*`, `power.*`, `os.*`, `hw.*`, `osk.*`, `game.*`, `wlan.*`, `socket.*`, `http.*`, `ftp.*`, `adhoc.*`, `bluetooth.*` |
| `engine/maps` | tilemaps | `map.*` |
| `engine/3d` | OBJ/MTL parser, camera/model/texture state, 3D scene control | `amg.*`, `cam3d.*`, `texture3d.*`, `model3d.*` |
| `engine/gfx/gfx3d.c` | GE 3D state and textured triangle submission | shared by the 3D modules |
| `engine/video` | PMF playback through `sceMpeg` | `pmf.*` |
| `third_party` | Lua 5.1.5, stb_image/stb_image_write, miniz (ZIP/deflate), bzip2 | — |

### ECS handle safety

`engine/ecs/ecs.c` keeps a per-world slot array with a generation counter, an
`alive` flag and a free list. An entity handle is a small userdata holding
`(world id, slot, generation)`; it never stores a C pointer to the world.
`destroy` bumps the slot generation before pushing the slot onto the free list,
so any handle from an older generation compares unequal and all operations
return their documented dead value. A handle whose world was collected has
nothing left to dereference and is safely dead.

The system table lives in the world userdata's Lua environment. Components are
stored as one table per slot, keyed by component name: a lookup is two table
operations, destroying an entity drops its slot table in one step, and
component names that disappear cannot leave empty name tables behind. Handles
still gate every operation, so a stale generation can never read a reused
slot. Queries and systems resolve the filter length once per iteration and
cache the component and entity tables; `clear` empties those tables in place
so an iterator or update already in progress stays valid. The world's `__gc`
only has to free the three C arrays; it cannot leave component or entity
references behind. `query` and `update` walk slots in order, which keeps entity
ordering stable across growth and reuse.
