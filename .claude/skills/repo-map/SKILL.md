---
name: repo-map
description: Map of the DOSBox Staging repo - main folders, entry points, and where each subsystem lives. Use when you need to find where something is implemented and don't already know the file, instead of listing directories or searching broadly.
---

# DOSBox Staging repo map

Use this to pick a file or folder, then grep for the symbol there. Don't read
whole files; many are thousands of lines long.

## Entry points

- `src/main.cpp`: `main()`, command line handling, startup
- `src/dosbox.cpp`:
  - `DOSBOX_InitModuleConfigsAndMessages()`: registers all config sections
  - `DOSBOX_InitModules()` / `DOSBOX_DestroyModules()`: module lifecycle order
  - `normal_loop()`, `DOSBOX_RunMachine()`: main emulation loop
  - The `[dosbox]` config section and machine type selection
- `src/gui/sdl_gui.cpp`: window, SDL events, presentation (`GFX_*`)
- `src/shell/shell.cpp`: the DOS shell

Module convention: `MODULE_AddConfigSection()`, `MODULE_Init()`,
`MODULE_Destroy()`. To find the code behind a config setting, grep for the
setting name in quotes.

## Source (`src/`)

Headers sit next to the sources; module-internal ones are in `private/`.

| Folder | Contents |
|---|---|
| `audio/` | Mixer, compressor, noise gate, disk noise, OPL capture; `clap/` is the CLAP plugin host |
| `capture/` | Audio, MIDI, and video capture; `image/` screenshots, `video/` ZMBV codec |
| `config/` | Config file parsing, sections, and properties (`setup.*`, `config.*`) |
| `cpu/` | CPU cores (`core_*`), paging, callbacks, flags, MMX |
| `debugger/` | Built-in debugger |
| `dos/` | DOS kernel, files, memory, drives (`drive_*`), CD-ROM, mounting, locale, keyboard layouts |
| `dos/programs/` | Built-in commands with their own program (MOUNT, MIXER, BOOT, ...) |
| `fpu/` | FPU emulation |
| `gui/` | SDL window, key mapper, titlebar, clipboard |
| `gui/render/` | Renderer, OpenGL/SDL backends, shaders, deinterlacer, scalers |
| `hardware/` | Memory, ports, PIC, timer, DMA, IDE, PCI, CMOS |
| `hardware/audio/` | Sound Blaster, OPL, GUS, PC speaker, Tandy, MPU-401, IMFC, LPT DACs |
| `hardware/video/` | VGA (`vga_*`; `vga_draw.cpp` is scanout), SVGA cards, Voodoo, `reelmagic/` |
| `hardware/input/` | Keyboard, mouse, joystick, 8042/8255 controllers |
| `hardware/network/` | IPX, NE2000 |
| `hardware/serialport/` | Serial ports, softmodem, null modem, serial mouse |
| `ints/` | BIOS, INT 10h video BIOS (`int10_*`), EMS, XMS |
| `midi/` | MIDI devices: FluidSynth, MT-32, Sound Canvas, CLAP, OS backends |
| `misc/` | Logging, translatable messages (`messages.*`), Unicode, filesystem and OS helpers |
| `network/` | Host Ethernet backend (slirp) |
| `platform/` | Windows resources |
| `shell/` | DOS shell, internal commands (`shell_cmds.cpp`), batch files, autoexec |
| `utils/` | Small reusable helpers: strings, maths, RGB types, ring buffer, `checks.h` |
| `webserver/` | HTTP API |
| `libs/` | Vendored third-party code; don't reformat, and exclude it from searches |

## Outside `src/`

| Path | Contents |
|---|---|
| `tests/` | GoogleTest unit tests (`<topic>_tests.cpp`), test helpers in `utils/`, data in `files/` and `*_data/` |
| `resources/` | Runtime data: `shaders/`, `shader-presets/`, `translations/`, `drives/`, code page mappings |
| `website/` | MkDocs site; `docs/<version>/manual/` is the user manual, `docs/versions.json` lists versions |
| `docs/` | Developer docs: `build-*.md`, `CONTRIBUTING.md`, `TRANSLATING.md` |
| `extras/` | Packaging assets, icons, HTTP API examples (`api/`), translation tools |
| `scripts/` | `tools/` (formatting, commit checks, releases), `linting/`, `packaging/`, `ci/` |
| `.github/workflows/` | CI per platform, linting, website deployment |
| `CMakePresets.json`, `vcpkg.json` | Build presets, dependencies |

## Common tasks

- **New setting**: the module's `*_AddConfigSection()` or its settings
  function, then the matching manual chapter in `website/docs/`
- **New built-in DOS program**: `src/dos/programs/`, registered in
  `src/dos/dos_programs.cpp`
- **New source file or test**: add it to the nearest `CMakeLists.txt`, in that
  folder or a parent

## Keeping this current

Update this file when folders or entry points are added, moved, or renamed.
Don't add line numbers, or details that a quick grep would find.
