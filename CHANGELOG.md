# Changelog

All notable changes to OpenLua are recorded here. The project is pre-1.0 and
APIs may still change; see the
[API Reference](https://github.com/epr-ds/openlua/wiki/API-Reference) for the
current surface.

## Unreleased

### Added
- `draw.fillrects(rects [, count])` draws a flat `x,y,w,h,color` array in a
  single Lua call. Entries feed the same untextured triangle run as
  `draw.fillrect`, so triangle split, clipping and blend order are unchanged;
  `count` limits a reused scratch buffer. A radar built from a few hundred
  1 px strips now crosses the Lua/C boundary once instead of once per strip.
- Optional `PERF=1` frame stats (`PERF` defaults to `0`): `screen.flip()` logs
  a 120-frame line to `openlua.log` with fps, draw calls, GE sync, finish and
  vblank time, and the widest sync in the window. The counters compile out of
  release builds.
- OneLua text parity through OpenLua's own PGF decoder: `font.load(path)` now
  decodes revision-2 PGF files in-process (`engine/font/pgf.c`) instead of
  linking Sony's `sceLibFont`/`libfont.prx`, so `oneFont.pgf` and game fonts
  render on real hardware and in PPSSPP. The decoder uses a bounds-checked
  LSB-first bit reader with per-glyph seeks, packs printable ASCII
  (`0x20`..`0x7E`) into a <=512 px atlas and expands 4-bit coverage to white
  ABGR. Glyph placement follows intraFont's 26.6 advances quantized to
  quarter-pixel pen steps, 7-bit signed bearings and the unfloored alignment
  width; PGF shadow maps are parsed and the baked shadow bitmaps are drawn in a
  first pass. `screen.textheight` returns the loader-computed line height
  (20 px for `oneFont.pgf`, 16 for `halo5-ltn0`, 13 for `halo-ltn0`) and
  ignores its size argument like OneLua, while text is anchored at
  `0.7 * maxAscender` so glyphs land on the same rows as OneLua at any
  requested scale. Revision-3 or truncated PGFs fall back to the same-stem
  `.png` atlas. Removes the `OPENLUA_NO_PGF` build split and its sceFont stubs;
  adds `tools/gen_pgf_fixture.py` and committed fixture PGFs, with host coverage
  (`pgf C: 54 checks`, `pgf Lua: 20 assertions`, `compat: 57`).
- Built-in Entity Component System (`ecs`) with `ecs.world()`/`ecs.new()`,
  `spawn`/`create`, component `set`/`get`/`has`/`remove`, `query`, systems,
  `update` and `clear`. Entities are userdata handles carrying a slot
  generation; `destroy` and `clear` bump the generation, so a stale handle
  stays dead after its slot is reused, and handles from another world or from a
  collected world are rejected without dereferencing anything. Components are
  ordinary Lua values stored per world (table identity preserved, `false`
  counts as present, `nil` removes), and systems run in registration order with
  copied filters, an `enabled` flag and callback errors that propagate out of
  `update`. Includes host Lua assertions covering generations, foreign
  worlds, queries during destroy/reuse, systems, clear, growth, GC churn and
  handle collectability, plus API/architecture documentation (#46).
- OneLua archive module: `files.scan`, `files.extract` and `files.extractfile`
  list and unpack ZIP (stored/deflate, ZIP64), TAR (ustar, GNU long names, pax
  `path`/`size`), TAR.GZ, TAR.BZ2, single-file GZIP and single-file BZIP2
  archives. ZIP and raw deflate use the vendored MIT `miniz` 3.1.2; bzip2
  streams use the vendored BSD-like libbzip2 1.0.8 decompressor; the gzip
  header/trailer and TAR records are parsed in-tree, so no zlib or LGPL decoder
  is linked. Member names with `..`, absolute paths or device prefixes are
  rejected, extraction writes `<dst>.part` and renames on success, and
  encrypted or non-store/deflate ZIP entries are refused. RAR, 7z and xz are
  recognised by magic and reported as `unsupported archive format`.
  `threadextract`/`threadextractfile` are registered as synchronous aliases.
  Includes 78 C checks, 44 Lua assertions, committed fixtures with
  `tools/gen_archive_fixtures.py`, and API/architecture documentation (#49).
- OneLua compatibility layer for running unmodified OneLua games, verified by
  booting and playing `halo-zero-infinity-psp` in PPSSPP from start screen
  through menu navigation, Settings, Play and live gameplay:
  - The vendored Lua 5.1 lexer/parser now accepts OneLua compound assignment
    (`+=`, `-=`, `*=`, `/=`, `%=`, `^=`), including table fields and indexed
    targets, and `table.unpack` aliases the existing `unpack`.
  - `screen.print` accepts the OneLua text-first and font-first signatures with
    `size`, text colour, shadow colour and `__ALEFT`/`__ACENTER`/`__ARIGHT`/
    `__AFULL` alignment (applied per line). `screen.textwidth` and the new
    `screen.textheight` accept the OneLua `(font, text, size)` / `(text, size)`
    forms while keeping the legacy `(text, handle)` form.
  - `oneFont.pgf` beside the EBOOT (or its baked `oneFont.png` in the standard
    `OPENLUA_NO_PGF` build) is loaded as the startup default for
    `screen.print`/`draw.print`, matching OneLua's built-in font. Loading a
    font no longer changes the default implicitly.
  - A `.pgf` that cannot be decoded falls back to a sibling `.png` atlas with
    the same stem, loaded through the SFont path. This lets games with custom
    PGF Halo fonts run in the standard `OPENLUA_NO_PGF` EBOOT without Sony's
    `libfont.prx`; advances stay proportional because baked atlases use
    magenta separator runs.
  - `color` gained `loadpalette` and the OneLua named palette (`white`,
    `black`, `red`, `green`, `blue`, `yellow`, `cyan`, `magenta`, `orange`,
    `gray`/`grey`, `lightgray`, `darkgray`, `transparent`).
  - Sub-rect `image.blit`/`image.blitsprite` honour `image.fliph`/`image.flipv`
    per call, so one spritesheet drives both facings and the baked `_left`
    mirror sheets are unnecessary. Verified with the Spartan `body.png` /
    `battlerifle.png` atlases in PPSSPP and by a pixel-for-pixel comparison
    against the old mirror sheets.
  - Script errors now draw a wrapped fatal screen: the Lua message (including
    its traceback) is soft-wrapped to 58 columns instead of running off the
    right edge, the same text is written to `openlua.log`, and the crash path
    no longer reads the error string after `lua_close()`.
  - `draw.gradrect` and `draw.print`, and `image.resize` (implemented as
    per-axis scale factors because OpenLua scales at blit time).
  - `buttons.read` now fills OneLua's stateful booleans (`buttons.start`,
    `buttons.cross`, ...), the `held`/`released` sub-tables and
    `analogx`/`analogy`, while still returning the legacy bitmask and analog
    values. Added `buttons.interval`, `waitforkey`, `analogtodpad`,
    `homepopup` and `assign`.
  - The module-level `timer` table (`timer.new/start/time/gettime/stoptime/
    reset/startreset`) is registered alongside the original `timers` table.
  - `test/host/test_compat.lua` (57 assertions) covers the added surface; the
    full host suite then ran 676 C checks and 966 Lua assertions.
- MP3 audio streaming through the vendored minimp3 decoder (CC0, `MINIMP3_NO_SIMD`).
  `sound.load` detects `.mp3`, ID3v2 tags or a raw MPEG frame sync, keeps the
  compressed file on storage and decodes one frame per output chunk, downmixing
  to mono and resampling to 44100 Hz with a fractional position carried across
  frame boundaries. Replay, loop and `sound.free` rewind/close the stream. This makes
  OneLua games whose music is multi-megabyte MP3 (for example
  `halo-zero-infinity-psp`'s 16-track menu playlist) work without the 8 MB WAV
  in-RAM cap; verified in PPSSPP with the decoded stream active on a hardware
  channel. The host sound test grew to 66 checks with a real 44.1 kHz stereo
  fixture, an invalid-MP3 case, replay, resample-length checks and a 9 MB
  stream.
- Automated GitHub Releases in the `Build` workflow: pushes to `main` run the
  host suite and PSP build, bump the patch version from the latest `v*` tag,
  tag the commit and publish `openlua-tester-<version>.zip`,
  `openlua-<version>.EBOOT.PBP` and `SHA256SUMS.txt`. A manual dispatch can
  choose a minor/major/pre-release version. See the
  [Releasing guide](https://github.com/epr-ds/openlua/wiki/Releasing).
- `demos/tester.lua`, a self-contained on-device test menu for every module on
  PSP-1000/2000/3000/E1000/Go. It has per-page checks, interactive
  hardware actions behind explicit key presses, a SELECT-cycled declared model
  saved to `tester.cfg`, a built-in font fallback and a START batch that writes
  `test_report.txt` with PASS/FAIL/INFO/SKIP totals. `tools/package_tester.sh`
  stages `EBOOT.PBP`, `script.lua` and `assets/`; the
  [Hardware Test Menu](https://github.com/epr-ds/openlua/wiki/Hardware-Test-Menu)
  documents deployment, controls, safety and the PPSSPP and real-hardware
  results. The
  full PPSSPP batch reports 225 checks with 0 fail in the standard build; a
  real PSP-1000 (firmware 6.61, `ms0:`) matches that result.
- Fixed recursive directory deletion on FAT layers that omit `FIO_S_IFDIR`
  from `st_attr`: `olfs_rdelete`, `olfs_list`, `olfs_copy_tree` and
  `olfs_copyfile` now use the `dopen` fallback and report directory modes.
- OneLua networking modules: `wlan` (`init`, `term`, `connect`, `disconnect`,
  `isconnected`, `status`, `getip`, `strength`, `over`, `getconfigs`, `scan`,
  `autoconnect`, `autostatus`), TCP `socket` (`connect`, `server`, `accept`,
  `send`, `recv`, `close`, `term`), synchronous `http` (`getfile`, `postfile`,
  `request`, `term`), read-only passive `ftp` (`init`, `term`, `state`),
  `adhoc` (`init`, `term`, `getmac`, `scan`, `gettotal` plus documented
  matching/PDP stubs) and a `bluetooth` compatibility stub. A shared
  refcounted `engine/net` layer initialises `sceNet`/`sceNetInet` once and
  tears it down with the last user, so modules can be started and stopped
  independently. WLAN profile mutation and Sony's dialog are not exposed;
  HTTP is plaintext HTTP/1.x only (no TLS, 16 MB body cap, four redirects,
  in-memory cookies) and the OneLua background flag runs synchronously; FTP is
  anonymous/read-only and rejects path escapes and write commands; adhoc
  requires the WLAN switch and the matching/PDP calls return empty results.
  Includes 79 C checks with live loopback TCP/HTTP/FTP servers, 94 Lua
  assertions, `demos/network.lua`, a PPSSPP capture and API/architecture/demo/
  verification documentation (#45).
- OneLua peripheral modules: read-only `umd` (`init`, `present`, `size`,
  `type`, `gameid`, `info`, `term`), USB mass storage `usb` (`mstick`, `umd`,
  `flash0`-`flash3`, `stop`, `isconnected`, `isactive`), plus API-compatible
  `sio` (`init`, `baud`, `available`, `read`, `write`, `print`, `putstring`,
  `term`) and `ir` (`init`, `baud`, `state`, `get`, `put`, `read`, `write`,
  `term`). `umd.init` mounts `disc0:` and waits for READY; `umd.gameid`/`info`
  reuse the shared bounds-checked PARAM.SFO parser, and `umd.size` walks the
  mounted ISO9660 tree with a depth/entry budget and returns GB with four
  decimals. `umd.dumpiso`/`umd.launch` are intentionally not registered.
  `usb.umd`/`flash*` would need Sony's optional `_usbdevice.prx`; the standard
  build omits that import so the EBOOT can boot, and those calls are no-ops
  with `isactive` false. USB storage and the camera
  are documented as mutually exclusive. `sio`/`ir` register their documented
  signatures but stay inactive in the user-mode build because raw UART/IR
  access needs a kernel driver. Every module returns documented empty values
  when the hardware is absent. Includes 12 C checks, 89 Lua assertions,
  `demos/peripherals.lua`, a PPSSPP capture and API/architecture/demo/
  verification documentation (#44).
- OneLua `cam` module for the PSP GO! CAM USB accessory: `init`, `begin`,
  `state`, `available`, `render` (native or scaled), `shot` (PNG snapshot),
  `toimage` (ordinary image handle), `direction`, brightness/contrast/
  sharpness/saturation/zoom/EV/effect controls, autoreverse, mirror and
  `term`. Video frames are read as JPEG and decoded in memory through the
  shared image path. Every call is safe when the camera is absent: init/begin
  return `0`, getters `-1`, state/available `false`, and render/shot/toimage
  do nothing or return `0`/`nil`. OneLua's 1-based effect/EV enums and 1x..5x
  zoom are mapped and clamped to the PSPSDK ranges. Includes 23 C checks, 90
  Lua assertions, `demos/cam.lua`, a PPSSPP capture with dummy camera frames,
  and API/architecture/demo/verification documentation (#43).
- OneLua `game` module (read-only subset): `game.info(path)` returns every
  valid PARAM.SFO entry in a Lua table, converting `0x0404` integers to numbers
  and `0x0004`/`0x0204` UTF-8 values to strings. `game.geticon0`,
  `game.getpic0` and `game.getpic1` extract ICON0/PIC0/PIC1 from the PBP and
  return normal `image` handles decoded in memory, ready for `image.blit`,
  `image.scale` and the usual GC path. A new bounds-checked PBP/PARAM.SFO
  parser rejects truncated headers, unsorted or out-of-range sections, bad keys
  and short values; missing or malformed files return `nil`. Section reads are
  capped (128 KB for SFO, 4 MB per image). `game.pack`, `game.add`,
  `game.remove`, `game.unpack` and `game.launch` are intentionally not
  registered, and ISO/CSO images are not parsed yet. Includes 53 C checks, 46
  Lua assertions, the generated `assets/sample.pbp` fixture
  (`tools/gen_pbp.py`), `demos/game.lua`, a PPSSPP capture and
  API/architecture/demo/verification documentation (#40).
- OneLua on-screen keyboard module: `osk.init(desc, text [, type [, textmax
  [, lines [, mode]]]])` opens the PSP system keyboard, supports normal and
  numeric modes, clamps length (`1..512`), lines (`1..8`) and language
  (`-1..10`), and returns the edited UTF-8 string, `""` for an empty field or
  `nil` on cancel/start failure. The module restores the 2D GE state, clear
  colour and both display buffers so the frame loop can resume immediately.
  Chinese modes use the firmware language because PSPSDK lacks a Chinese enum.
  Includes 54 host assertions, `demos/osk.lua`, PPSSPP open/edit captures and
  API/verification documentation; PPSSPP has no OSK cancel control, so the
  `nil` branch is host-tested and PSP-only (#42).
- OneLua splash module: `splash.show`, `splash.old` and `splash.oldschool`
  display a single PNG or a slideshow of up to 32 images for about two seconds
  each, with a short fade, centred 480x272 scaling, fresh Cross/Circle/Start
  skip input and black letterboxing. Missing, unreadable and oversized images
  are skipped; if nothing loads an original geometric fallback is drawn.
  Splash restores the 2D GE state and previous clear colour, so normal drawing
  continues afterwards. Includes 20 host assertions, the generated
  `assets/splash*.png` trio (reproducible with `tools/gen_splash.py`),
  `demos/splash.lua`, PPSSPP captures and API/demo documentation (#41).
- OneLua 3D module family: `amg` scene control, `cam3d` cameras,
  `texture3d` textures and `model3d` models on top of a new original OBJ/MTL
  parser and a PSP GE 3D renderer. `amg.begin`/`mode2d`/`update` make the
  2D↔3D state switch explicit; models are lit by material `Kd`/`d`, textured
  through `map_Kd`, batched per material and depth-tested; `amg.fog`,
  `amg.perspective` and points/lines/triangles render styles are supported.
  Includes 26 C parser checks, 33 Lua assertions, the generated
  `assets/3d/` cube/MTL/checker, a rotating `demos/3d.lua` PPSSPP capture and a
  2D `sfont` regression capture. Lighting, animation, transparent face sorting
  and real-hardware verification remain out of scope and are documented in
  the [API Reference](https://github.com/epr-ds/openlua/wiki/API-Reference)
  (#39).
- OneLua PGF font support: `font.load(path)` opens a PSP PGF through
  `sceLibFont`, rasterizes printable ASCII (`0x20`..`0x7E`) into a cached
  <=512 px RGBA atlas, and returns a proportional font handle;
  `font.setdefault(handle_or_path)` selects it for `screen.print`. Fixed-cell
  `font.new` and the three-argument `font.load(path, cellW, cellH)` alias keep
  working, and `sfont` is unchanged. Includes 17 C checks, 20 Lua assertions,
  `demos/pgf.lua` and a PPSSPP capture of `flash0:/font/ltn0.pgf` (#38).
- OneLua `sfont` compatibility: `sfont.load`, `sfont.print`, `sfont.letters`
  and `sfont.width` for classic variable-width SFont sheets (magenta top-row
  separators, glyphs from `!`) and fixed 95-cell fallbacks. Existing fixed-cell
  `font.new` and `font.load(path, cellW, cellH)` handles, `font.print` and
  `font.textwidth` metrics are unchanged. Font sheets are repacked into atlases
  no wider than 512 px for the PSP GE; the generated fixed and classic assets
  now both load correctly. Includes `assets/sfont.png`, 20 C checks, 19 Lua
  assertions and
  the graphical `demos/sfont.lua` demo (#37).
- OneLua `hw` hardware compatibility: `getmodel`, `firmware`, `region`,
  `baryon`, `tachyon`, `pommel`, `fuseid`, `fusecfg`, `kirk`, `spock`,
  `nandseed`, `ofwinitial`, `board`, `gen`, `pandora`, `nand`, `volume`,
  `mute`, `headphone`, `audioout` and `led`. Model/firmware use public
  user-mode queries; volume/mute use the `/CONFIG/SYSTEM/SOUND` registry with
  clamped 1..30 and 0/1 inputs; headphone detection and audio routing use
  `sceHprm`/`sceAudioRouting`. Kernel-only motherboard/fuse/NAND/region/LED
  values return documented fallbacks instead of importing a kernel driver.
  PPSSPP 1.20.4 lacks the sound registry category, so it reports the
  session-local `27`/`0` fallback. Includes 54 host formatting/clamping checks,
  67 Lua assertions and a self-contained graphical demo (#36).
- OneLua `os` system compatibility: extends the stock Lua `os` table with
  `delay`, `getdate`, `nick`, `mac`, `language`, `password`, `ram`, `totalram`,
  `cpu`, `bus`, `infoms0`, `infoef0`, `cfw`, `versiontxt` and an explicit
  PSP-only `restart`. System parameters, RTC, WLAN, memory, clock and
  filesystem capacity use public PSPSDK APIs with documented host fallbacks.
  `password`/`cfw` report safe fallbacks, `restart` uses
  `sceKernelLoadExec`, and dialog/PRX calls are predictable no-side-effect
  stubs. Includes 10 host formatting checks, 61 Lua assertions and a
  self-contained graphical demo (#35).
- OneLua `power` management module: `plugged`, `lock`, `unlock`, `tick`,
  `suspend` and `off` over the public PSPSDK power API. `power.off()` requests
  standby because PSPSDK has no user-mode software shutdown; suspend/standby
  calls use inert host stubs and are omitted from the demo. Includes 14 host
  assertions and a self-contained graphical demo (#34).
- OneLua `batt` battery telemetry: read-only `exists`, `charging`,
  `lifepercent`, `lifetimemin`, `lifetime`, `temp`, `volt`, `remaincap`,
  `fullcap` and `low` bindings over `scePower`, with host-tested formatting
  and a self-contained demo. Battery serial/mode queries, mode changes and
  EEPROM backup/restore are documented safe no-ops because the public PSPSDK
  user-mode API does not expose them (#33).
- OneLua `math` compatibility helpers: `math.minmax`, `math.bitnot`,
  `math.bitand` and `math.bitor` extend the standard Lua 5.1 table with
  32-bit signed bitwise semantics. Includes 23 host assertions and a
  self-contained graphical demo (#32).
- PMF/PSMF playback through the PSP `sceMpeg` libraries: blocking
  `pmf.run(path [, x, y])`, global `onPmfPlay(playing)` callbacks,
  `pmf.play`/`pause`/`stop`, full-screen and positioned video scanout, and
  ATRAC3+ audio output. A portable PSMF header parser validates the magic,
  version, stream range, timestamps and dimensions, with 20 host checks (#5).
- JSON module with `decode`, `encode`, `load` and `save`: bounded file reads,
  atomic writes, strict malformed-input errors, escape/unicode handling and
  host coverage (#30).
- Host coverage for map geometry, savedata slot/layout validation and traversal
  rejection, plus a GitHub Actions workflow that runs the host suite and builds
  an `EBOOT.PBP` artifact (#28).
- Architecture, API, development and contributing documentation.
- `LICENSE` (MIT).
- Runnable demos under `demos/` with shared assets under `assets/`.

### Removed
- The repository `docs/` tree. Documentation now lives on the
  [project wiki](https://github.com/epr-ds/openlua/wiki); README, build,
  contributor, demo and source references point there.
- Bring-up leftovers: `Makefile.hello`, `Makefile.helloA`, `tests/helloA`,
  `tests/hello_psp` and `test_hello`, plus the `.gitignore` patterns that
  only applied to them.

### Changed
- README condensed to a project overview, quick start, example and status
  summary; the module, compatibility and status tables now live on the wiki.
- ECS worlds now store components as one Lua table per live slot, keyed by
  component name, instead of one table per component name keyed by the entity
  handle. A component `get`/`set`/`has`/`remove` drops from four table lookups
  to two, `destroy` drops the slot table in one step instead of scanning every
  component name, and `query`/`update` resolve the filter length and cache the
  component and entity tables once per iteration. Dynamic component names no
  longer leave empty name tables behind after their last entity dies. The
  public `ecs` API, handle generations and component value identity are
  unchanged.
- `draw.fillrect` now appends to one untextured triangle list instead of
  submitting its own draw call. The run flushes when the pipeline changes
  (texture bind, text, clear, flip, teardown) or the vertex buffer fills, so
  the recorded order and blend state still match the old per-rectangle
  submission. This removes the per-rectangle GE command overhead that made a
  HUD built from hundreds of strips expensive on hardware.
- OpenLua now requests the post-3.50 official maximum clock at boot:
  333 MHz CPU / 333 MHz PLL / 166 MHz bus via `scePowerSetClockFrequency()`.
  Firmware and CFW otherwise leave homebrew at 222/111, which made every
  CPU-side cost about 50% higher; `os.cpu()` remains the runtime override and
  `make DEFAULT_CPU_MHZ=222` restores the old default. `DEFAULT_CPU_MHZ=0`
  leaves the firmware/CFW "GAME" clock untouched. The change does not alter
  rendering, so pixel output is unchanged.
- `gfx_blit` now writes axis-aligned quads straight into the sprite batch.
  Unit-scale blits use integer destination vertices and texel-space UVs,
  while scaled blits reuse the generic transform's float expressions so the
  rounded positions match exactly; both skip the normalized-UV divides and,
  at unit scale, the per-vertex `lrintf`. Rotated quads keep the existing
  transform. A new `sprite_push` helper owns the batch-boundary rule for all
  sprite paths. Under PPSSPP's software renderer 400 unit-scale `image.blit`
  calls drop from 1.76 s to 1.42 s of draw CPU over 300 frames (1.36 s to
  1.02 s with constant arguments), 400 1.5x scaled blits from 1.76 s to
  1.51 s, and alternating two textures from 3.00 s to 2.68 s, while rotated
  blits are unchanged. The text/mixed scene drops from 0.93 s to 0.86 s. A
  scaling parity scene covering per-axis and fractional scales, default and
  explicit pivots, flips, tints, alpha, sub-rects, frame sheets, z values and
  edge clipping produced byte-identical framebuffers, along with the existing
  cull, map, 19-metric and translucent-overlap scenes.
- `map.blit` now appends its visible tiles straight into the shared sprite run
  through `gfx_blit_tiles` instead of calling `gfx_blit` once per tile. Tiles
  are axis-aligned, unscaled and share one surface, so the batch path writes
  the same texel UVs and vertex positions without the per-tile pivot/rotation
  transform and argument validation. Runs split at the same 64-quad and
  texture-change boundaries as the generic path, keeping blend order intact.
  Under PPSSPP's software renderer a full 30x16 `map.blit` drops from 0.60 s to
  0.14 s of draw CPU over 300 frames, the 1600x800 scrolling map from 0.69 s
  to 0.16 s, and 2040 visible 8px tiles from 2.68 s to 0.59 s. A map parity
  scene mixing 8/16/32/64px tiles, alpha levels, empty cells, edge clipping
  and interleaved sprites and text produced byte-identical framebuffers, as
  did the existing cull, 19-metric parity and translucent-overlap scenes.
- Off-screen 2D geometry no longer reaches the GE. `map.blit` clamps its
  row/column walk to the tiles that overlap the 480x272 screen, and
  `gfx_blit` rejects axis-aligned quads whose destination rectangle is fully
  outside it before computing the transform; rotated quads keep the existing
  scissor-clipped path. A 50x100 (1600x800) scrolling map drops from 6.21 s to
  0.69 s of draw CPU over 300 frames, while a fully visible 30x16 map stays at
  0.60 s (was 0.58 s) and the sprite/mixed scenes are unchanged. An edge-case
  scene covering maps and sprites at every boundary, exact off-screen
  positions, scaled and rotated sprites and fractional text anchors produced
  byte-identical framebuffers on the old and new builds; the 480x272 parity
  scene, its 19 metrics, and the translucent-overlap and long-text scenes also
  remain byte-identical.
- Consecutive `image.blit`/`map.blit` calls that share a surface submit as one
  GE draw array (up to 64 quads) instead of one `GU_TRIANGLE_FAN` each.
  `gfx.c` accumulates quads in a fixed buffer, caches the nearest-sampled
  sprite pipeline and bound texture, and flushes pending sprites before text,
  raw primitives, clears, flips and texture teardown so blend and depth order
  are unchanged. Single-quad runs keep the four-vertex fan. Under PPSSPP's
  software renderer a 30x16 `map.blit` drops from 0.96 s to 0.58 s of draw CPU
  over 300 frames, while the mixed and text scenes stay at their Phase 3a
  times (1.06 s and 1.13 s) and alternating two textures is unchanged (3.48 s
  vs 3.50 s). The 480x272 parity scene, all 19 metrics and a translucent
  overlap scene are byte-identical.
- PGF text runs are submitted as one GE draw array instead of one per glyph.
  `engine/gfx/gfx_batch.c` collects up to 64 glyphs per `GU_SPRITES` array,
  shares the linear-filtered atlas state, and streams longer strings through a
  fixed stack buffer without per-frame allocation. `gfx_blit_text` routes
  single glyphs through the same path, so clipping, quarter-texel UVs,
  sub-pixel placement and shadow ordering are unchanged. Under PPSSPP's
  software renderer the text-heavy 300-frame draw CPU time drops from 2.50 s
  to 1.13 s and the mixed benchmark from 1.40 s to 1.06 s. The 480x272 parity
  scene and all 19 metrics stay byte-identical, and the 600-frame benchmark
  remains at the 60 fps vblank cap (~10.0 s).
- Font code is split into focused modules without changing behavior.
  `font.c` owns the handle table and loaders, `font_atlas.c` lazily repacks
  sheets, `font_draw.c` implements drawing and measurement, and `font_lua.c`
  holds the Lua bindings. The PGF decoder is split into `pgf.c` (loader and
  atlas), `pgf_decode.c` (container/bitmap decoding), `pgf_height.c` (OneLua
  textheight simulation) and `pgf_draw.c` (rendering). Shared state crosses
  modules only through `font_internal.h`/`pgf_internal.h`. Host font suites and
  the 480x272 PPSSPP parity scene remain byte-identical.
- 2D rendering batches every sprite, glyph, shape and clear into one GE
  display list per frame instead of starting, finishing and syncing a list per
  draw. `gfx_flip_scene` submits once per frame and queues the post-swap clear
  for the next list; raw GE users (`draw.c`, `gfx3d.c`, PMF and the OSK) flush
  first. Texture writes are ordered with a lazy dirty flag: queued draws are
  drained before CPU pixels change, and one dcache writeback runs before the
  next GE draw. PGF text caches the atlas texture/filter/wrap/blend state
  across consecutive glyphs. Rendering is pixel-identical to the previous
  path in a 480x272 parity scene covering quarter-pixel text anchors, shadows,
  alignment, tinted/scaled/rotated/flipped images, shapes and an `image.copy`
  between text draws; the 600-frame PPSSPP benchmark drops from ~20.1 s to
  ~10.0 s (30 fps to the 60 fps vblank cap).
- PSP Go storage support: savedata probes M2 (`ms0:/`) and internal storage
  (`ef0:/`), creates the missing `PSP/SAVEDATA` directory, keeps existing saves
  on their volume, and loads/deletes across both. Device paths use the
  canonical `ms0:/...`/`ef0:/...` separator, script discovery has explicit
  `app0:/` fallbacks, and `files.move` falls back to recursive copy + delete
  across volumes because `sceIoRename` cannot cross filesystems. Boot falls
  back to `app0:/` when the `argv[0]` directory cannot be entered. Includes
  cross-filesystem host tests and `demos/storage.lua`; PPSSPP 1.20.4 verifies
  `app0:`/`ms0:` boot, savedata and files, but has no PSP Go model and does not
  emulate `ef0:` (#31).
- Docker builds now use a local builder image with `ccache`, run `make` with
  the host CPU count by default, and keep generated files owned by the
  invoking user. The compiler cache lives in git-ignored
  `docker/.cache/ccache`; CI restores and saves the same cache (#8).
- Documentation split into a navigable `docs/` set; stale design notes were
  removed.
- Demo and asset paths consolidated; generators now default to `assets/`.
- Project board populated with fields, views and audit-derived backlog.
- OneLua module-index audit added scoped parity issues #33–#45 (battery,
  power, OS, hardware, fonts, 3D, game, splash, OSK, camera, peripherals and
  networking) to the project board.

### Fixed
- ECS entity equality no longer raises when an entity is compared with an
  unrelated userdata. Lua 5.1 can dispatch `__eq` to either operand's
  metatable, so the metamethod now validates both operands before reading
  handle fields.
- ECS `clear()` now empties the component and entity tables in place instead
  of replacing them. A query iterator or an `update` already in progress caches
  those tables, so a callback that clears the world no longer leaves the rest
  of that iteration looking at stale storage.
- ECS `remove_system` now marks a system removed and lets the next `update`
  compact the registration array. Removing a later system from a callback no
  longer shifts the array under the active loop and skips the system after it.
  Auto-generated system names now scan the existing names instead of relying
  on the array length, so a removed or user-named system cannot leave the next
  auto name duplicated.
- Textures uploaded from main RAM are swizzled in place on first bind and the
  GE is switched to swizzled sampling, matching OneLua/OSLib. The linear
  layout rendered correctly but made the GE's block-oriented texture fetch
  much slower on real hardware; PPSSPP hid the cost, while the animated Halo
  Zero sheet dropped the game to 12-15 fps on a PSP. Swizzling happens once
  per surface, preserves the 8888 pixel values, filtering and blend order, and
  falls back to linear sampling for surfaces too small to arrange in whole
  16-byte x 8-row blocks. `image.save` and camera captures read back through
  `gfx_surface_read_row`, and 3D textures prepare before their batch starts.
- `files.exists()` now survives real-PSP path handling that PPSSPP does not
  model: `sceIoGetstat("modules/lib/")` can be rejected even when the directory
  is present. Existence checks retry without the trailing slash, then fall back
  to `sceIoDopen()`/`sceIoOpen()` as OneLua does; size and directory probes and
  `files.list` use the same cleaned path. This fixes
  `ScriptLoader: directory 'modules/lib/' does not exist` when booting Halo Zero
  Infinity on a PSP 1000 (6.61 PRO-C), while keeping the stat fast path a single
  syscall for normal paths.
- Mono output no longer reaches the hardware as stereo, which is what still
  garbled music after the 0.1.9 audio rework. `pspaudio.h` declares
  `PSP_AUDIO_FORMAT_MONO` as an `enum`, so the `#ifndef` fallback was always
  taken and quietly redefined it to `0` — `PSP_AUDIO_FORMAT_STEREO` (the real
  mono value is `0x10`). Every channel was therefore reserved as stereo and
  asked to read 2048 samples out of a 1024-sample mono buffer: double pitch,
  twice the buffer overrun, and interleaved noise. The fallback now only applies
  off-PSP, and a `snd_audio_format_check` typedef fails the PSP build if the two
  constants ever collide again. Verified in PPSSPP with a synthetic 441 Hz tone
  (dump shows a clean 441 Hz, 100-sample period, `L == R`) and with the game's
  music: engine-captured PCM matches `menu_9.mp3` at correlation 0.9988 and
  ratio 1.000, and the emulator's dump matches that capture at 0.979.
- Sound now plays at the right pitch and without stutter or garbling on a PSP.
  `sceAudioChReserve` has no rate argument: hardware channels 0..7 always mix
  at 44100 Hz, while the module resampled everything to 22050 Hz, so music and
  effects played an octave high and twice too fast. Everything (WAV, VMA, MP3)
  is now resampled to 44100 Hz and `sound.rate` reports 44100. Feeding channels
  from `screen.flip()` also left a silent gap between chunks, and the MP3 path
  rewrote the staging buffer the driver was still reading, which garbled
  streams. Each playing sound now owns a small output thread with two private,
  64-byte-aligned buffers and `sceAudioOutputBlocking()`, so output is gapless
  and an in-flight buffer is never modified; looping sounds wrap inside a chunk
  instead of inserting silence, and stop/free join the thread before releasing
  the channel. Host builds keep the per-flip pump for the test suite.
- MP3 music no longer skips. The streaming wrapper could hand minimp3 a buffer
  whose last frame was cut in half at the 64 KB window boundary; minimp3 then
  resets its decoder state, including the Layer III bit reservoir, and every
  frame referring back into it failed to decode. About 1% of a track was lost
  (a 287 s menu track rendered 3.5 s short, with a constant resync drift), which
  is what made long music sound broken. The wrapper now refills so only a real
  end-of-file can truncate a frame. Verified by rendering the game's
  `menu_15.mp3` through the real engine code: 11,969/11,969 frames, exactly
  287.256 s, and a constant offset against an `ffmpeg` decode across the whole
  track instead of a growing drift.
- Sound effects no longer fall silent after the first few assets load. Sounds
  lived in a fixed pool of 8 slots, so once a game cached its menu and first
  effects, every later `sound.load` failed and callers that cached the nil
  handle (a negative cache) never retried. `halo-zero-infinity-psp` lost
  gameplay sounds this way (`spartan/walk`, `assault_rifle/shoot`, `dryfire`,
  `jackal/dth` all failed to load). Loaded sounds now occupy a slot table that
  grows on demand, so any number of sounds can stay resident; only the eight
  hardware channels limit how many play at once. Covered by a new host check
  that keeps 24 sounds loaded and playable.
- Text and primitive drawing no longer force every colour opaque. `set_vert`
  keeps the caller's alpha, so OneLua's translucent dimmer
  (`color.new(0, 0, 0, 140)`) blends over the scene instead of painting a black
  rectangle over the Settings/Play/Forge backgrounds. Colours with no alpha byte
  but a non-zero RGB value stay opaque, and a fully zero word stays transparent.
- `hw.getmodel()` no longer reports a non-Go PSP as a Go when its firmware
  exposes an empty `ef0:` stub. Model detection now requires non-zero `ef0:`
  capacity, matching `os.infoef0()`. A real PSP-1000 with CFW was reported as
  `Go` while `ef0:` was absent; the decision is now a pure, host-tested helper.
- The hardware test menu no longer re-runs a page action on every frame. The
  live-demo pages (GRAPHICS, FONTS, GAME, 3D, CAMERA) restarted their demo
  immediately after Circle/O exited it, so O looked like a no-op and never
  reached the menu. Actions now run only on a real key press, the menu-open key
  is not re-dispatched to the page in the same frame, and the live demos start
  only on X (START/SELECT no longer launch them). The FONTS demo also loads its
  SFont once instead of every frame, so repeated visits no longer exhaust the
  eight font slots. Verified with a host navigation simulation covering every
  page opened with both X and O, and in PPSSPP v1.20.4 for all five demo pages
  (demo starts, first O returns to the page, second O returns to the menu).
  Verified interactively on a PSP-1001 (6.61 PRO-C Infinity) running
  `v0.1.30`.
- The PSP build no longer statically imports `pspUsbDevice` and
  `sceUsbstorBoot`. On a normal CFW boot where `_usbdevice.prx` is not running,
  those imports made the EBOOT refuse to launch with `8002013C`
  (`SCE_KERNEL_ERROR_LIBRARY_NOTFOUND`). `usb.mstick()` still uses the standard
  `sceUsb` path; `usb.umd()`/`flash*()` are now documented no-ops and the tester
  reports them as `SKIP` instead of `PASS`.
- The standard PSP build no longer links `sceLibFont`. On real hardware that
  symbol is exported by the per-game user module `libfont.prx`, not by a flash0
  kernel module, so the static import caused the same `8002013C` boot failure
  (PPSSPP hid it because it emulates `sceFont` in HLE). `engine/font/pgf.c` now
  compiles `OPENLUA_NO_PGF` stubs in the PSP build; host and opt-in builds keep
  the real PGF loader. PNG (`font.new`) and SFont fonts are unaffected.
- Added `tools/bootprobe`, a minimal diagnostic EBOOT packaged as
  `PSP/GAME/OpenLuaProbe` and released as `openlua-probe-<version>.EBOOT.PBP`.
  It distinguishes a console/CFW that cannot run homebrew from a main EBOOT with
  an unresolved import, and writes `openlua_probe.txt` with the optional-module
  load results.
- The generated 5x7 font sheet now draws `N` with a left-to-right diagonal
  instead of a mirrored glyph, so `OPENLUA` and other generated text read
  correctly at every scale. `assets/font.png`, `assets/sfont.png` and the
  splash images were regenerated; the 3D and SFont verification captures were
  refreshed.
- Sound playback now reserves explicit channels through `sceAudioChReserve`,
  releases them on stop/free/natural end, rejects invalid channel arguments,
  rejects files shorter than the RIFF signature without over-reading, bounds
  WAV chunk lengths, and surfaces resampling/allocation failure (#25).
- Host builds now use their mocked audio-channel API instead of accidentally
  overriding it with fallback macros; PSP builds call the real pspaudio
  functions.
- Renderer now draws one transformed quad per sprite, with correct source
  stride, pivot, scale, flip, tint, per-blit alpha and no temporary-buffer leak
  (#19, #20).
- GE draw/display/depth buffers are now passed as EDRAM offsets instead of
  absolute `0x04000000` pointers. `sceGuSwapBuffers` adds the EDRAM base
  itself, so the previous values presented main-memory garbage.
  `gfx_vram_fb()` still returns an absolute address for PMF scanout.
- 2D depth setup now uses a `0..0xFFFF` range, clears depth to zero and keeps
  `GU_GEQUAL`, so the default `z=0` primitives render and larger z-indexes draw
  in front. Face culling is disabled because flips/rotation reverse winding.
- Sprite pixel buffers are 16-byte aligned, and blit UVs are converted from
  normalised coordinates to the texel space the GE samples. This fixes
  spritesheet frames and non-zero source rectangles.
- The transforms demo now passes the image handle to `image.rotate` /
  `image.scale` / `image.tint` and rotates the asymmetric triangle frame so the
  rotation is visible.
- Frame clear now happens after the buffer swap, so the presented frame is no
  longer cleared (#19).
- `image.blit` accepts a source rectangle without an explicit alpha argument.
- Timer elapsed values are non-negative and monotonic, `stoptime()` is stable,
  `timers.new(initial_ms)` and `reset(initial_ms)` apply their offset, and timer
  methods are exposed through `__index` (#21).
- INI writes now insert middle/first/last section keys under the correct header,
  keep sectionless keys before the first section, stream lines without the 2 MB
  static buffer, and use a temp file plus backup when replacing the original
  (#23).
- Portable FS cwd copies respect the destination cap, absolute PSP `chdir`
  updates the cached cwd, `mkdir_p` creates absolute chains and accepts existing
  directories, and directory listings reject names/paths that do not fit instead
  of truncating them (#22).
- Savedata now creates and probes `PSP/SAVEDATA` before writing, rejects unsafe
  game IDs and overlong subtitles, documents the highest-numbered-slot load
  semantics, and drops the unused local `mkdir_p` helper (#24, #28).
- Maps anchor their tileset through the Lua registry until `map.free`, validate
  every map cell before allocating, and no longer leak a partial map when a row
  is malformed; explicit `map.free` ownership is documented (#26).
- Image userdata now expose instance methods through `__index`, so `img:getw()`
  and other method calls work alongside `image.getw(img)`. Added `flipx`/`flipy`
  aliases, a `font.load` alias, clearer `image.load` argument forms, and
  `image.save` now reports write failures (#27).
- PMF cleanup no longer frees the `sceMpeg`-owned AVC elementary-stream
  buffer, which caused end-of-playback hangs and invalid memory accesses.
- PSP link order no longer triggers `psp-fixup-imports` stub warnings, including
  the `sceUtility` stub pulled in by libcglue (#6).
- Documentation no longer claims unimplemented APIs are complete.

## 2026-10-19

### Added
- Phase 3 modules: `files`, `ini`, `data`/`savedata`, `map`.
- Host test harness for the portable storage layer (46 assertions).
- Native WAV/VMA sound module with per-flip audio pumping.
- SFont rendering and `screen.print` / `screen.textwidth`.
- Sprite transforms: flip, scale, tint, pivot rotation, z-index.
- Project board at <https://github.com/users/epr-ds/projects/4>.

### Changed
- Standardised Lua binding registration and cross-platform headers.
- Build library order adjusted for `psp-fixup-imports`.

## Earlier

- Phase 1: Lua host, GE pipeline, image loading, draw primitives, buttons,
  timers, and the first PSP EBOOT.
