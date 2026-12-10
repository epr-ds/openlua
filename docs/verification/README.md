# PPSSPP verification (historical)

> These captures document PPSSPP v1.20.4 runs and are kept as evidence for the
> features shown. They are not a current status page. Real-hardware batch
> results and open gaps live in [`TESTER.md`](../TESTER.md).

These captures were produced with PPSSPP v1.20.4 using the **software**
renderer on a headless Xvfb display. They are emulator-only.

The EBOOT was built with `bash docker/build.sh` and the test script was copied
next to it as `script.lua` (with `assets/` alongside). Each image is downscaled
from the 960x544 PPSSPP window to the native 480x272 PSP resolution. Some
earlier captures include PPSSPP's `Log to file` banner; it is part of the
emulator OSD, not the game. The splash runs were taken with logging disabled.

| Capture | What it shows | Source |
|---|---|---|
| ![smoke](smoke.png) | Dark background, green fill, white outline and red line | `demos/smoke.lua` |
| ![transforms](transforms.png) | Triangle at 0/30/60/90 degrees, 45-degree scaled + tinted triangle, 2x circle, vertically flipped triangle | `transform_check.lua` |
| ![flip](flip.png) | Normal, horizontal, vertical and combined flips; flipped explicit source rects and whole-sheet blit | `demos/flip.lua` |
| ![depth](depth.png) | Red (z=10) drawn before green (z=5); red remains on top in the overlap. Blue (z=20) is separate | `depth_check.lua` |
| ![battery](battery.png) | `batt` telemetry: 100%, ON BATTERY, 0:00 remaining, 0 C; PPSSPP reports no voltage/capacity, so those fields show `-` | `demos/battery.lua` |
| ![power](power.png) | `power` demo: PLUGGED YES, TICK YES; PPSSPP 1.20.4 does not implement lock/unlock, so those show NO with HLE N/A; suspend/off are marked NOT RUN | `demos/power.lua` |
| ![os](os.png) | `os` demo: PPSSPP nickname/language/MAC, RTC date, 222/111 MHz clocks and free/total memory; PPSSPP reports no flash0 version or MS/ef0 capacity, so those show N/A; CFW is UNKNOWN | `demos/os.lua` |
| ![hardware](hardware.png) | `hw` demo: EMULATOR, firmware 6.60, region `--`, session volume 27/mute OFF, no headphone; board/gen/NAND and LED show documented kernel-only fallbacks; audio route reports mode 0 because of PPSSPP's `GetMode` HLE | `demos/hardware.lua` |
| ![sfont](sfont.png) | `sfont` demo: fixed-font header, classic SFont print with final X marker, variable-width measurement, 94-letter count and `sfont.load` summary | `demos/sfont.lua` |
| ![pgf](pgf.png) | PGF demo: `flash0:/font/ltn0.pgf` loaded through `font.load`, selected with `font.setdefault`, proportional text and measured width/line-height | `demos/pgf.lua` |
| ![3d](3d.png) | Textured rotating OBJ cube through `amg`/`cam3d`/`model3d`/`texture3d`, with the 2D HUD drawn after `amg.mode2d(1)` | `demos/3d.lua` |
| ![3d-2d-regression](3d-2d-regression.png) | 2D regression after the 3D work: classic SFont text, variable widths, markers and lines still render normally | `demos/sfont.lua` |
| ![splash](splash.png) | Current splash: generated `assets/splash.png`, centred and scaled to the screen with a fade | `demos/splash.lua` |
| ![splash-old](splash-old.png) | `splash.old()` showing the generated retro `assets/splash_old.png` | `demos/splash.lua` |
| ![splash-oldschool](splash-oldschool.png) | `splash.oldschool()` showing the original OSLib-style tribute (not historical OSLib artwork) | `demos/splash.lua` |
| ![splash-2d](splash-2d.png) | Normal 2D frame loop after four splash slideshows, proving the GE state and clear colour were restored | `demos/splash.lua` |
| ![osk-open](osk-open.png) | System OSK open: description, initial `Player` text, 20-character limit, normal English keyboard | `demos/osk.lua` |
| ![osk-edit](osk-edit.png) | After deleting two characters and finishing: `osk.init` returned `Play`, and the normal 2D loop resumed | `demos/osk.lua` |
| ![game](game.png) | `game` demo: PARAM.SFO TITLE/TITLE_ID/CATEGORY/APP_VER/PARENTAL_LEVEL/BOOTABLE, ICON0 `144x80`, and the extracted PIC1/PIC0 artwork | `demos/game.lua` |
| ![cam](cam.png) | `cam` demo: init/available/begin/state YES, 480x272 dummy camera frame, `toimage` OK and `shot` YES; control getters show `n/a` because PPSSPP lacks that HLE | `demos/cam.lua` |
| ![peripherals](peripherals.png) | `umd`/`usb`/`sio`/`ir` demo: UMD present/init/type GAME, empty gameid/title and `0.0000` size for a homebrew EBOOT, USB active/connected YES, SIO/IR unavailable | `demos/peripherals.lua` |
| ![network](network.png) | `wlan`/`socket`/`http`/`ftp`/`adhoc`/`bluetooth` demo: module registration, not-connected WLAN state, refused loopback connect/request, inactive FTP, adhoc unavailable and Bluetooth NO | `demos/network.lua` |
| ![storage](storage.png) | `storage` demo booted from `ms0:/PSP/GAME/OpenLua`: app-directory cwd, `app0:` access, `ms0:` write/list, savedata save/load/delete YES; `ef0:` absent because PPSSPP does not emulate it | `demos/storage.lua` |

Before these fixes the smoke test showed only the clear colour, sprites sampled
the transparent corner of the sheet, and window capture of the engine's GUI was
garbage. See the issue comments for [#19] and [#20].

The 3D capture was taken with `demos/3d.lua` and the original generated
`assets/3d/` cube, MTL and checker texture. PPSSPP's OSD messages were disabled
in the emulator config for this capture. The rotating cube is textured and
depth-tested; the 3D→2D switch is explicit (`amg.mode2d(1)`), and the HUD uses
the normal 2D blitter. `demos/sfont.lua` was rerun afterwards as a 2D
regression check. This 3D capture is emulator-only.

The four splash captures come from `demos/splash.lua` and the generated
`assets/splash*.png` images. The first three were taken at roughly 1 s, 3 s and
5 s into the demo's slideshows; the last one was taken after the 10 s sequence,
where the script continues with a normal `screen.clear`/`screen.print`/
`screen.flip` loop. Logging was disabled for these runs, so the earlier
`Log to file` banner does not appear. The timed/skip loop and input edge
detection are PSP-only; the host test covers argument handling, image loading,
slide skipping and the no-asset fallback. This splash capture is emulator-only.

The OSK captures come from `demos/osk.lua` at a 960x544 PPSSPP window
(downscaled to 480x272). The first shows the system keyboard after
`osk.init("OpenLua OSK demo", "Player", 1, 20, 1, 1)` opened; the second was
taken after pressing Circle twice (deleting `er`) and Start, where the demo
draws `osk.init`'s return value `Play`. This confirms the dialog opens, edits
and returns UTF-8 text without leaking GE/display state into the following 2D
frames. PPSSPP 1.20.4 provides no OSK cancel control (Circle deletes
characters) and its OSK HLE always reports `PSP_UTILITY_OSK_RESULT_CHANGED`,
so the `nil` cancel branch cannot be exercised in the emulator; it is covered
by `test/host/test_osk.lua` and the PSP-only result handling. This OSK capture
is emulator-only.

The `game` capture comes from `demos/game.lua` at a 960x544 PPSSPP window
(downscaled to 480x272). The demo reads the generated `assets/sample.pbp`,
prints the PARAM.SFO fields returned by `game.info`, and blits ICON0, PIC0 and
PIC1 as ordinary image handles returned by `game.geticon0`/`getpic0`/`getpic1`.
This confirms the bounds-checked PBP/SFO parser, in-memory image decode and the
read-only Lua surface. The parser and malformed-input paths are covered by
`test/host/test_pbp.c` and `test/host/test_game.lua`; this capture is
emulator-only.

The `cam` capture comes from `demos/cam.lua`. PPSSPP's `sceUsbCam` HLE supplies
a dummy 480x272 JPEG frame, so the demo confirms `cam.init`/`cam.begin`, live
`cam.render` scaling, `cam.toimage` returning a normal image handle, and
`cam.shot` writing a 480x272 PNG snapshot. The image is the emulator's red
dummy frame, not a real camera picture. PPSSPP 1.20.4 does not implement the
`sceUsbCam` control get/set HLE, so brightness/contrast/saturation/zoom/effect
show `n/a`; those setters and the absent-hardware contract are covered by
`test/host/test_cam.c` and `test/host/test_cam.lua`. No GO! CAM accessory was
available; this capture is emulator-only.

The `peripherals` capture comes from `demos/peripherals.lua`. PPSSPP's
`sceUmd` HLE reports the homebrew EBOOT as an inserted `GAME` disc, so the demo
confirms `umd.init`, `umd.present` and `umd.type`. There is no
`disc0:/PSP_GAME/PARAM.SFO` on that volume, so `umd.gameid` stays empty,
`umd.info` is `nil` and `umd.size` is `0.0000`; those fields need a real game
disc. PPSSPP implements the `sceUsb` state flags, so `usb.mstick` reports
active/connected `YES`; it does not implement `_usbdevice`, UART or IR, which
matches the standard build (the UMD/flash USB modes are omitted at link time)
and leaves the `sio`/`ir` modules as documented stubs. The demo
never dumps a disc or exposes flash, and `umd.dumpiso`/`umd.launch` are not
registered. The UMD helpers and the absent-hardware contract are covered by
`test/host/test_umd.c` and `test/host/test_peripherals.lua`. No game UMD, USB
host or SIO/IR hardware was available; this capture is emulator-only.

The `network` capture comes from `demos/network.lua`. It shows `wlan.init`
succeeding (the shared stack initialises) while the connection state is
disconnected and no IP/strength/profile is available, then the documented
failures for a refused loopback socket and HTTP request, an inactive FTP
server, adhoc unavailable (the WLAN switch is off in the emulator) and the
Bluetooth stub returning `NO`. It does **not** start the FTP server, add a
WiFi profile or join an adhoc group. The live TCP/HTTP/FTP paths are covered by
`test/host/test_net.c` against in-process loopback servers, and the Lua
contract by `test/host/test_net.lua`; PPSSPP verified registration and the safe
absence path only. No real WiFi, adhoc, Bluetooth or LAN network was exercised,
and HTTPS is unsupported because PSPSDK has no TLS client.

The `storage` capture comes from `demos/storage.lua`, with the EBOOT deployed
under `ms0:/PSP/GAME/OpenLua/` so the boot path is a Memory Stick path rather
than a loose `umd0:` PBP. It shows `files.cdir()` returning
`ms0:/PSP/GAME/OPENLUA`, `app0:` access succeeding (via the relative
`script.lua` fallback, because PPSSPP does not mount `app0:` as a stat-able
device), `ms0:/PSP/OPENLUA_COMPAT` write/list, and savedata
save/load/delete. `ef0:` is absent and the cross-volume copy/move rows are NO:
PPSSPP 1.20.4 neither offers a PSP Go model (its `PSPModel` setting only lists
PSP-1000 and PSP-2000/3000) nor emulates the Go's `ef0:` internal storage, so
the internal-volume and `ef0:`↔`ms0:` paths need real hardware. The
cross-volume move fallback itself is covered on the host by
`test/host/test_olfs.c` (`/tmp` vs `/dev/shm`). No PSP Go, M2 card or `ef0:`
hardware was available; this capture is emulator-only.

On a separate desktop run (PPSSPP v1.19.3 on Windows), the standard OpenLua
EBOOT was copied next to **Halo Zero Infinity PSP** and booted from its own
folder. The game's `script.lua` uses OneLua compound assignment and its PGF
fonts (`oneFont.pgf`, `halo-ltn0`, `halo5-ltn0`) are decoded by the software
PGF decoder. Verified:

- the “PRESS START” splash with the Halo title and button glyph;
- the six-entry main menu, with one d-pad Down moving exactly one row
  (PLAY → FORGE → MULTIPLAYER);
- Settings (LANGUAGE/SFX/MUSIC/CONTROLS/DEFAULT/SAVE with the description
  panel and Accept/Back footer), the bindings table reached through CONTROLS,
  and the Forge and Credits scenes;
- Play (map/difficulty/start rows) and the match intro;
- live platform gameplay with camera scrolling, sprites, platforms and HUD,
  including a 1.5 s walk to the right.
- the menu body text drawn with the game's bundled `oneFont.pgf` (loaded as the
  startup default and decoded in-process), while titles keep the explicitly
  passed Halo fonts; `screen.textheight` matched OneLua (20 px for `oneFont`),
  the menu row pitch matched (22 px), and the title rows landed within 1 px of
  OneLua;
- the Settings, Play and Forge backgrounds visible under OneLua's translucent
  dimmer instead of a black overlay;
- menu music: the MP3 stream stayed active on a hardware channel with
  `streaming=1` and `orig_rate=48000`. (That run reported 22050 Hz output,
  which was the pitch/speed bug fixed later; the current build resamples MP3
  to the 44100 Hz hardware rate.)

`crash.log` stayed absent throughout. This game run is emulator-only; FAT
case-insensitivity and PPSSPP's uppercase traceback paths still need
confirmation on real hardware.

A follow-up one-sheet flip check used only the right-facing Spartan
`body.png` and `battlerifle.png` atlases in a standalone OpenLua app: idle and
walk cells were drawn normal, `image.fliph`, `image.flipv` and both, and a
walking Spartan reversed direction without `body_left.png` (or any `_left`
sheet) being loaded. The same sub-rect cell sampled from the flipped right-hand
sheet was then compared pixel-for-pixel with the baked mirror sheets for
`body`, `battlerifle` and `unarmed`: 230,400 pixels each, 0 mismatches. No game
art is committed here.

[#19]: https://github.com/epr-ds/openlua/issues/19
[#20]: https://github.com/epr-ds/openlua/issues/20
[#36]: https://github.com/epr-ds/openlua/issues/36
[#37]: https://github.com/epr-ds/openlua/issues/37
[#38]: https://github.com/epr-ds/openlua/issues/38
[#39]: https://github.com/epr-ds/openlua/issues/39
[#40]: https://github.com/epr-ds/openlua/issues/40
[#41]: https://github.com/epr-ds/openlua/issues/41
[#42]: https://github.com/epr-ds/openlua/issues/42
[#43]: https://github.com/epr-ds/openlua/issues/43
[#44]: https://github.com/epr-ds/openlua/issues/44
[#45]: https://github.com/epr-ds/openlua/issues/45
[#31]: https://github.com/epr-ds/openlua/issues/31
