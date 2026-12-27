# The recompilation

The game's programs are turned into C++ by [PSPRecomp](https://github.com/TeamGDB/Yakumo)
and compiled with a host that provides what a PSP would: the kernel, graphics,
sound, input and saves. The generated code comes from your own disc image during
the build and is not in this repository. To build it, see
[docs/BUILDING.md](../docs/BUILDING.md).

## Folders

| Folder | Contents |
|---|---|
| `host/` | the program's source code; `host/core/` is the Vulkan renderer |
| `patches/` | changes to PSPRecomp, applied by the build scripts ([list](patches/README.md)) |
| `windows/`, `linux/`, `android/` | build and release scripts, with a guide for each |
| `release/` | what the release scripts share |
| `testkit/` | a test run with a short report ([how to use it](testkit/README.md)) |
| `tools/` | the overlay converter for Symphony of the Night, the menu font tables, two tests |
| `third_party/` | bundled libraries ([credits](../CREDITS.md)) |

## Command line

Without options the program uses the disc image in its `game` folder.

| Option | Effect |
|---|---|
| `--iso FILE` | the disc image to use |
| `--ms DIR` | the memory stick folder, instead of `saves` |
| `--settings FILE` | another `settings.ini` |
| `--headless` | no window |
| `--frames N` | stop after N frames |
| `--press FROM-TO:CROSS+START` | hold buttons between two frames |
| `--screenshot FILE FRAME` | save one frame |
| `--scale N` | window size, as a multiple of 480x272 |
| `--no-audio` | no sound |
| `--verbose` | a more detailed log |

The settings are explained in `settings.ini` itself, which the program writes on
its first start.
