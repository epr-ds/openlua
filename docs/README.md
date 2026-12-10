# OpenLua Documentation

Start with the document that matches what you are doing.

| Document | Audience | Contents |
|---|---|---|
| [../README.md](../README.md) | Everyone | Project overview, quick start, current status |
| [DEVELOPMENT.md](DEVELOPMENT.md) | Contributors | Build, test, debug, add a module, conventions |
| [ARCHITECTURE.md](ARCHITECTURE.md) | Contributors | Boot flow, module layout, rendering/audio/storage internals |
| [API.md](API.md) | Script authors | Complete Lua API reference as implemented |
| [../demos/README.md](../demos/README.md) | Script authors | Runnable demos and assets |
| [TESTER.md](TESTER.md) | Testers | On-device hardware test menu, controls, model profiles and report format |
| [RELEASING.md](RELEASING.md) | Maintainers | Automated GitHub Releases, version scheme and manual dispatch |
| [../CONTRIBUTING.md](../CONTRIBUTING.md) | Contributors | Workflow, labels, review and definition of done |
| [../CHANGELOG.md](../CHANGELOG.md) | Everyone | Notable changes |

## Compatibility and status

[API.md](API.md) is the authoritative description of the implemented Lua
surface, including known deviations from OneLua. The upstream OneLua API is at
<http://onelua.x10.mx/psp/docs/en/index.html>; OpenLua is a clean-room
implementation and does not vendor the upstream documentation.

Hardware verification is recorded in [TESTER.md](TESTER.md). The PPSSPP
captures in [verification/](verification/) are historical emulator evidence.

## Project board

Delivery is tracked at <https://github.com/users/epr-ds/projects/4>.
[../CONTRIBUTING.md](../CONTRIBUTING.md) describes the board fields and the
review workflow.
