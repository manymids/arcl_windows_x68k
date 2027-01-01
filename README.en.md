# X68030 Serenity — Windows Emulator / MCP Server

[日本語版](README.md)

This project provides a Windows frontend for the Sharp X68000 emulator core based on [px68k-libretro](https://github.com/libretro/px68k-libretro). In addition to normal interactive use through an SDL2 GUI, it can run as a stdio server for the [Model Context Protocol (MCP)](https://modelcontextprotocol.io/). An MCP client can capture the display, send input, interact with the Human68k console, inspect debugging information, and manage save states.

This repository contains no BIOS, CG-ROM, Human68k, game software, or other disk images. Use only files that you have obtained and are entitled to use.

## Requirements

- Windows 10 or Windows 11, 64-bit
- An MSYS2 `MINGW64` environment for source builds
- BIOS and CG-ROM dumps from an X68000 system
- A bootable disk image in `.XDF`, `.HDF`, `.D88`, or `.DIM` format

The frontend and the documented build procedure target Windows / MinGW-w64 only.

## Required files

### BIOS and CG-ROM

The X68000 BIOS and CG-ROM are copyrighted Sharp firmware. Obtain the following files from hardware or another source that you are entitled to use, then place them here:

```text
px68k/
  system/
    keropi/
      iplrom.dat
      cgrom.dat
      iplrom30.dat   (when using X68030 mode)
      rom30.dat      (recommended when using X68030 mode)
```

The directory is not tracked by Git. Create it after a fresh clone if necessary:

```powershell
New-Item -ItemType Directory -Force px68k\system\keropi
```

Do not commit or redistribute BIOS, CG-ROM, Human68k system disks, or game disks with this project.

### Disk image

Store the image you intend to boot anywhere on the host. The examples below use `C:\X68000\HUMAN302.XDF`. Quote or otherwise pass paths containing spaces as individual command arguments.

## Build

1. Install [MSYS2](https://www.msys2.org/).
2. Open the **MSYS2 MINGW64** shell and verify that `MSYSTEM=MINGW64`.
3. Install build dependencies:

```bash
pacman -S --needed mingw-w64-x86_64-toolchain mingw-w64-x86_64-SDL2 mingw-w64-x86_64-cmake
```

4. At the repository root, configure and build:

```bash
cmake -S windows -B windows/build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build windows/build -j
```

The executable is written to `windows/build/arcl_windows_x68k.exe`. SDL2 and zlib are configured for static linking, so a normal build does not require separately distributing SDL2 or zlib DLLs. Keep `-DCMAKE_BUILD_TYPE=Release`: an unoptimized build runs at less than half of real-time speed (Release is also the default when it is omitted). File and folder names outside ASCII need Windows 10 1903 or later. To rebuild from a clean CMake configuration, remove `windows/build/` and run the configure command again.

## Run in interactive mode

The following command opens the SDL2 window and boots the selected disk image:

```powershell
windows\build\arcl_windows_x68k.exe --system-dir px68k\system C:\X68000\HUMAN302.XDF
```

Interactive mode processes GUI events, rendering, and emulation on one thread. Its speed depends on the host and is not limited to original hardware speed.

| Key | Action |
|---|---|
| `Esc` | Exit |
| `F5` | Pause / resume |
| `F1` | Toggle frame/state information in the window title |
| `F2` | Save the current display as a PNG image |

CPU clock, RAM size, CPU mode (68000 / 68030 / 68040), and 030 expansion memory can be selected at startup:

```powershell
windows\build\arcl_windows_x68k.exe --system-dir px68k\system --clock 25 --ram 8 C:\X68000\HUMAN302.XDF
windows\build\arcl_windows_x68k.exe --system-dir px68k\system --cpu 68030 --ext-mem C:\X68000\HUMAN302.XDF
```

- `--clock`: `10`, `16`, `25`, `33`, `66`, or `100` MHz (default: `10`)
- `--ram`: `1` through `12` MB (default: `2`)
- `--cpu`: `68000` (default, C68K), `68030`, or `68040` (Musashi + 68881/68882 FPU / X68030 hardware mode)
- `--ext-mem`: Enable 16 MB expansion RAM at `$01000000` (IO DATA TS-6BE16 equivalent) in X68030 mode (enabled by default with `--cpu 68030`; disable with `--no-ext-mem`, or enable up to 256 MB with `--ext-mem-experimental`)

### Expansion hardware & native extensions

- **Mercury Unit (M288 / MU4 / DMAC CH2)**: Supports the Mercury-Unit mapped at `$ECC000 - $ECC1FF` (dual YMF288, 16-bit DAC, MU4 4-channel PCM stream engine, and DMAC CH2 integration).
- **Sylvia (Native Sprite I/O)**: Supports the host-rendered native sprite extension mapped at `$EB7000 - $EB7FFF` (specification: [Sylvia_Sprite_Engine_Spec.md](Sylvia_Sprite_Engine_Spec.md)).
- **Olivia (Native 3D / N3D I/O)**: Supports the host-rendered native 3D rasterizer extension mapped at `$EB5000 - $EB5FFF`, with polygon/pixel statistics and camera/model inspection via the `x68k_n3d` L3 MCP tool (specification: [Olivia_Polygon_Engine_Spec.md](Olivia_Polygon_Engine_Spec.md)).
- **X68030 Serenity System Architecture**: See [X68030_Serenity_Spec.md](X68030_Serenity_Spec.md) for the integrated 68030 + Sylvia + Olivia architecture specification.

## Run in MCP mode

In MCP mode, the executable processes newline-delimited JSON-RPC 2.0 through standard input and output. Standard output is reserved for MCP messages, so start it as a stdio server from an MCP client rather than using it directly in a terminal.

```powershell
windows\build\arcl_windows_x68k.exe --mcp --mcp-layers all --system-dir px68k\system --arcl-allow-root C:\X68000 C:\X68000\HUMAN302.XDF
```

| Option | Meaning |
|---|---|
| `--mcp-layers LIST` | Layers to offer (comma-separated `l0`..`l4`, or `all`; `control` is always on and may be listed). Default `l0,l1` |
| `--arcl-state-dir DIR` | Folder for `arcl_save_state` named slots. Default: `arcl-state` beside the executable |
| `--arcl-allow-root DIR` | Folder MCP tools may read and write host files in (repeatable). `arcl_host_dir`, `arcl_mount` and every tool's `path` must lie inside one; a relative path is taken from the first. Without it, no host file access |

The SDL2 window remains available by default in MCP mode. A person can observe the agent's actions and use `F5` to pause or resume execution. If you prefer to run headless in the background without opening a GUI window, pass the `--no-window` option. The emulator starts paused; it advances only after the client calls `arcl_run` or `arcl_resume`.

### MCP client configuration

`.mcp.json.example` and `.codex/config.toml.example` are path-independent examples. Copy the appropriate file and replace the disk-image placeholder with a local path.

```powershell
Copy-Item .mcp.json.example .mcp.json
```

`.mcp.json` and `.codex/config.toml` are intentionally ignored because they are local configuration. Do not add them, executable builds, firmware, or disk images to a public repository.

### Capability layers

`--mcp-layers` accepts a comma-separated list of `l0` through `l4`, or `all`. The default is `l0,l1`.

| Layer | Main capabilities |
|---|---|
| Control | Run, pause, reset, save, and load |
| L0 | Display capture, keyboard, mouse, joypad, and audio capture |
| L1 | Human68k console, media changes, and host directories |
| L2 | Registers, memory, breakpoints, and disassembly |
| L3 | Video, VRAM, palette, sprites, DMA, IRQ, OPM, and N3D (`x68k_n3d`) |
| L4 | Named snapshots, rewind, and speed measurement |

Use the JSON Schema returned by `tools/list` after connecting for the exact input and output contract of each tool. L2 and higher include operations that can modify emulated state; connect only trusted MCP clients.

### ARCL common spec v0.6

The server follows chapter 12 of `arcl_common_spec.md` (the unified profile, v0.6); `arcl_status` reports `arcl_spec: "0.6"`. In short:

- Replies: success is a JSON text block plus the same payload as `structuredContent`; failure is `isError: true` with `{"error": {"code", "message"}, ...}`. Both carry `machine`, `frame`, `state` and `running`. Codes: `bad_argument`, `unknown_key`, `layer_disabled`, `limit_exceeded`, `unsupported`, `not_found`, `path_denied`, `busy`, `internal`.
- An unreadable line gets -32700 (id null) and the server reads on. An unknown tool, a tool of a layer not offered, or an argument of the wrong type (`"frames":"5"`) is -32602.
- Addresses: an integer, or a hex string with a `0x`/`$` prefix or an `h` suffix. A bare string (`"1000"`) is `bad_argument`. Byte strings are `data` (lower-case hex).
- `arcl_save_state`/`arcl_load_state`: `slot` is a name (`[A-Za-z0-9_-]{1,64}`) saved as `<slot>.x68s` in the state folder, so it survives the process; an integer 0-9 is taken as the name "0".."9". `path` (inside an allow root) works too. The input held when the state was saved (keys, joypads, mouse buttons) is held again after loading; `arcl_snapshot` and `arcl_rewind` do the same. A file saved by an older version has no held input, and loading it leaves the current one.
- `arcl_snapshot` takes `action` `save`/`load`/`delete`/`list` (`create`/`restore` are aliases) and `name` (`slot` and `snapshot_name` are aliases).
- `frames` above its limit (`arcl_run` 36000, `tap` and `arcl_type` 3600, `arcl_audio_record` 3300) is `limit_exceeded`; below 1 it is `bad_argument`. `grid` of `arcl_screenshot` is an interval in source dots, or `true` for 8.
- Key names are case-insensitive; replies use the canonical lower-case name. X68000 keys: `rollup` `rolldown` `undo` `help` `clr` `capslock` `kigou` `break` `opt1` `opt2` `kp0`-`kp9` `kp_period` `kp_enter` `kp_plus` `kp_minus` `kp_multiply` `kp_divide` `kp_equals` `kp_comma` `xf1`-`xf5` `kana` `romaji` `code` `hiragana` `zenkaku` `copy` `touroku`. `equal` is an alias of `caret` (the ^ key right of `-`), `scrolllock` of `touroku`. The keys from `kp_comma` on have no libretro key, so the core sends their X68000 key code directly (`px68k-libretro/libretro/arcl_direct_keys.h`); a human player still reaches `xf1`-`xf5` and `kana`-`zenkaku` with COMPOSE+F1-F10 as before. `f12` (core menu) is refused. `touroku` only sends key code 0x53: MIDI output is switched by the core option `px68k_midi_output`, and games that pick MIDI when the registration key is held at start (Wolfteam titles and others) can still be told so with this key, as with a human keyboard.
- `tap` on `arcl_key`/`arcl_joypad`/`arcl_mouse` advances exactly `frames` frames. `arcl_type` returns `typed` and `dropped` (characters without a key are skipped and counted).
- `arcl_input_macro` steps are `{"tool": "arcl_key", "args": {...}}` (the old `op` form is still accepted). All steps are checked first; the reply has `steps_completed`, `frames_used` and `results`, plus `failed_step` and `error` on failure.
- `arcl_screenshot` returns the picture as an MCP image block (the `image_png_base64` field is gone). `arcl_console_read` returns `lines`. `arcl_audio_record` records while advancing `frames` (the old start/stop/status form still works).
- `arcl_run` stops on a breakpoint only with `until_break: true`; a hit from an earlier call or from a run without it never stops a later run. `text_match` reacts only to text that appears after the call.
- A breakpoint or watchpoint hit during `arcl_resume` stops the machine like a debugger: `state` becomes `"paused"` (after the frame that hit), and `arcl_status` and `arcl_pause` carry `break` (same shape as `arcl_run`'s) until the machine is advanced, reset or loaded again.
- Register values (`arcl_registers`, `arcl_write_registers`, `arcl_stack`) are `"0x"` + lower-case hex strings; inputs take integers or hex strings like addresses.
- `arcl_step` is no longer listed (the C68K core cannot stop per instruction).

## Known limitations

- `arcl_type` and `arcl_command` cannot enter `^`, `_`, `~` or non-ASCII characters (`arcl_type` skips them and counts them in `dropped`; `arcl_command` types nothing and fails).
- `arcl_console_read` recognizes half-width characters. Full-width characters and kanji may appear as `?`.
- There is no instruction-level stepping (`arcl_step`). Use `arcl_run(frames=1)` or an exec breakpoint with `arcl_run(until_break=true)`.
- Breakpoints and watchpoints stop at frame granularity (the frame that hit is completed). The `pc` of a hit is the PC the CPU held at the access, not necessarily the instruction's first byte; `size` is always 1 and `value` is that one byte (the bus hook is byte-wide). An exec breakpoint is noticed at the next bus access after the PC enters its range, not on the instruction fetch.
- `x68k_opm` is frontend-maintained observation state, not part of save states. Its values may remain zero after loading a state until the guest writes OPM registers again.

## Repository layout

| Path | Contents |
|---|---|
| `windows/` | Windows frontend, MCP server, and CMake configuration |
| `px68k-libretro/` | px68k-libretro source with minimal ARCL hooks |
| `arcl_common_spec.md` | Japanese ARCL cross-machine tool contract |
| `arcl_common_spec.en.md` | English ARCL cross-machine tool contract |
| `X68030_Serenity_Spec.md` | X68030 Serenity overall system architecture specification |
| `Sylvia_Sprite_Engine_Spec.md` | Native sprite engine "Sylvia" specification |
| `Olivia_Polygon_Engine_Spec.md` | Native 3D polygon engine "Olivia" (N3D) specification |
| `.mcp.json.example` | MCP client configuration example |
| `.codex/config.toml.example` | Codex CLI configuration example |
| `LICENSE` | Full text of the GNU General Public License v2 |

## License and Copyright Notices

This project is released as **free, non-commercial open-source software (freeware)** under the terms of the **GNU General Public License v2 (GPL v2)**. See [LICENSE](LICENSE) and [px68k-libretro/COPYING](px68k-libretro/COPYING) for the full license text.

### Non-Commercial Distribution Notice

In accordance with the license terms of the `fmgen` sound generator ([px68k-libretro/fmgen/readme.txt](px68k-libretro/fmgen/readme.txt)) and the original `WinX68k` emulator ([px68k-libretro/doc/kero_src.txt](px68k-libretro/doc/kero_src.txt)), **any distribution or derivative work must be distributed free of charge as freeware**, and **commercial use (such as integration into commercial software or paid distribution) is prohibited**.

Furthermore, **all code and specifications newly added in this project (including the Windows frontend, MCP server, X68030 Serenity extensions, Sylvia sprite engine, and Olivia 3D engine) also follow the license terms of the original `WinX68k` and inherit the requirement that any distribution must be free of charge as freeware and must not be used commercially (such as integration into commercial software or paid distribution).**

Preserve all existing copyright headers, credits, and license notices when modifying or redistributing this repository.

### Included Components and Credits

This project incorporates the following open-source and freeware components, each compatible with GPL v2:

- **WinX68k / Keropi** — Copyright (c) 2000-02 Kenjo ([px68k-libretro/doc/kero_src.txt](px68k-libretro/doc/kero_src.txt))
- **xkeropi / PEACE** — Copyright (c) 2003, 2008 NONAKA Kimihiro / Copyright 2000 Masaru OKI (BSD License, [px68k-libretro/libretro/windraw.c](px68k-libretro/libretro/windraw.c), [px68k-libretro/libretro/peace.c](px68k-libretro/libretro/peace.c))
- **px68k / px68k-libretro** — Hissorii, Awed, libretro contributors (GPL v2, [px68k-libretro/COPYING](px68k-libretro/COPYING))
- **FM Sound Generator (fmgen)** — Copyright (C) 1998-2003 cisc ([px68k-libretro/fmgen/readme.txt](px68k-libretro/fmgen/readme.txt))
- **Mercury-Unit V4 (MU4) Register Core (XEiJ derived)** — Copyright Makoto Kamada / XEiJ ([px68k-libretro/x68k/mercury_mu4.c](px68k-libretro/x68k/mercury_mu4.c))
- **C68K M68000 Emulation Core** — Copyright 2003-2004 Stephane Dallongeville (GPL v2)
- **Musashi M68000/020/030/040 Processor Emulator** — Copyright 1998-2002 Karl Stenerud (MIT License, [px68k-libretro/m68000/musashi/m68k.h](px68k-libretro/m68000/musashi/m68k.h))
- **68060 Control-Register Overlay (Hatari cross-checked)** — Bernd Schmidt, Toni Wilen and contributors (GPL-2.0-or-later, [px68k-libretro/m68000/musashi/m68k060.h](px68k-libretro/m68000/musashi/m68k060.h))
- **68851/68030/68040 PMMU & MB89352 SPC (MAME derived)** — R. Belmont, Nicola Salmoria and the MAME Team (BSD-3-Clause / GPL-2.0+, [px68k-libretro/m68000/musashi/m68kmmu.h](px68k-libretro/m68000/musashi/m68kmmu.h), [px68k-libretro/x68k/spc030.c](px68k-libretro/x68k/spc030.c))
- **SoftFloat IEC/IEEE Floating-Point Arithmetic Package** — John R. Hauser / MAME adaptation (BSD-style / Public Domain, [px68k-libretro/m68000/musashi/softfloat/README.txt](px68k-libretro/m68000/musashi/softfloat/README.txt))
- **libretro-common** — Copyright (C) 2010-2020 The RetroArch team (MIT / GPL)

### Hardware ROM / BIOS and Disk Images

X68000 BIOS / CG-ROM files (`iplrom.dat`, `cgrom.dat`, `iplrom30.dat`, `rom30.dat`, etc.), Human68k system disks, and commercial disk images belong to Sharp Corporation and their respective rights holders. They are not covered by this repository's license and must never be bundled or redistributed with it.
