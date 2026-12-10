# OpenLua — PSP Lua Engine

A clean-room, OneLua-API-compatible Lua 5.1 engine for the PlayStation
Portable, built with PSPSDK.

[![Build](https://github.com/epr-ds/openlua/actions/workflows/build.yml/badge.svg)](https://github.com/epr-ds/openlua/actions/workflows/build.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Project board](https://img.shields.io/badge/project-board-orange)](https://github.com/users/epr-ds/projects/4)
[![Lua 5.1](https://img.shields.io/badge/Lua-5.1-2c2d72)](third_party/lua)

## Overview

OpenLua runs a single `script.lua` on the PSP and exposes game-oriented Lua
modules over the hardware:

- **Lua 5.1** interpreter with OneLua's `+=`/`-=`/`*=`/`/=`/`%=`/`^=`
  compound assignment and `table.unpack`.
- **2D rendering** through the GE: PNG images, sprite frames, flips, scaling,
  rotation, tinting, primitives and splash screens.
- **Text** with OneLua PGF fonts decoded in-process (no Sony `sceFont`),
  fixed-cell PNG atlases and variable-width SFonts, plus on-screen keyboard
  input.
- **3D subset**: `amg` scenes, `cam3d` cameras, `texture3d` textures and
  OBJ/MTL models through `model3d`.
- **Audio**: WAV, VMA and streamed MP3, resampled to 44.1 kHz.
- **Data and storage**: portable files, ZIP/TAR/GZIP/BZIP2 archives, INI,
  JSON, save slots, tilemaps and an ECS with generational handles.
- **System access**: battery, power, OS queries, hardware/audio info, PBP
  metadata, USB camera, UMD/USB storage and documented networking subsets.
  Calls that need absent hardware or kernel access keep their signatures and
  return safe documented values.
- **Testing**: a hardware test menu (`demos/tester.lua`) covering every module,
  and a host suite for the portable code.

## Quick start

```bash
git clone https://github.com/epr-ds/openlua.git
cd openlua
bash docker/build.sh
```

The only build requirement is Docker; the first run pulls
`pspdev/pspdev:latest` and creates a cached builder image. A local PSPSDK
toolchain also works.

Copy `EBOOT.PBP`, a demo renamed to `script.lua` (for example
`demos/smoke.lua`) and `assets/` into `PSP/GAME/OpenLua/`, then launch from the
XMB or PPSSPP.

Host tests need no PSP toolchain:

```bash
bash test/host/run.sh
bash tools/check_repo_hygiene.sh
```

For clean rebuilds, local toolchain builds, emulator setup and troubleshooting,
see [BUILD.md](BUILD.md) and the [Building][building] and
[Troubleshooting][troubleshooting] wiki pages.

## Example

```lua
local red = color.new(255, 0, 0)
local img = image.load("assets/test_sheet.png", 64, 64)
local f   = font.new("assets/font.png", 8, 16)

screen.font(f)

while true do
    screen.clear(color.new(16, 24, 48))

    image.reset(img)
    image.blitsprite(img, 60, 80, 0)

    image.fliph(img, true)
    image.blitsprite(img, 140, 80, 1)
    image.fliph(img, false)

    draw.fillrect(20, 20, 120, 4, red)
    screen.print(20, 40, "Hello PSP")
    screen.flip()
end
```

Image instance functions work in both forms: `image.getw(img)` and `img:getw()`.
See the [API Reference][api] for every function and its current caveats.

## Status

OpenLua is pre-1.0. All documented modules are implemented and host-tested. A
PSP-1000 has passed the 225-check hardware menu with 0 failures; other models,
interactive demo retests and parts of networking, camera, UMD and PMF remain
pending. Per-module verification levels and known deviations are on
[Compatibility & Status][compat]; remaining work is tracked on the
[project board](https://github.com/users/epr-ds/projects/4).

## Documentation

The wiki is the project's documentation home.

| Where | What |
|---|---|
| [Wiki home][wiki] | Installation, quick start and all guides |
| [Building][building] | Docker/local builds and host tests |
| [Architecture][architecture] | Boot flow and module internals |
| [API Reference][api] | Complete Lua API by module |
| [Compatibility & Status][compat] | Verification levels and known deviations |
| [Hardware Test Menu][tester] | On-device test suite and results |
| [Releasing][releasing] | Versioning, CI and release assets |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Workflow and pull request checklist |
| [demos/README.md](demos/README.md) | Runnable examples |
| [CHANGELOG.md](CHANGELOG.md) | Recent changes |

## License

MIT — see [LICENSE](LICENSE). OpenLua is clean-room code; no OneLua source was
used or modified.

[wiki]: https://github.com/epr-ds/openlua/wiki
[building]: https://github.com/epr-ds/openlua/wiki/Building
[architecture]: https://github.com/epr-ds/openlua/wiki/Architecture
[api]: https://github.com/epr-ds/openlua/wiki/API-Reference
[compat]: https://github.com/epr-ds/openlua/wiki/Compatibility-and-Status
[tester]: https://github.com/epr-ds/openlua/wiki/Hardware-Test-Menu
[releasing]: https://github.com/epr-ds/openlua/wiki/Releasing
[troubleshooting]: https://github.com/epr-ds/openlua/wiki/Troubleshooting
