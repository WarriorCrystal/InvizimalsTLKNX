<h1 align="center">InvizimalsTLKNX</h1>

An unofficial port of **Invizimals: The Lost Kingdom** (PlayStation 3, Europe, 2013) to **Windows PC** and **Nintendo Switch**.

The game is two PS3 programs, Story and Battle Mode, made for a PowerPC processor with six helper cores (SPUs). This project turns that machine code into portable C++ and C (static recompilation) and runs it on a layer that stands in for the PS3's system, graphics chip and sound. The game logic is the original. What's new is everything under it: the renderer, mouse, keyboard and controller support, and a lot of performance work for the Switch.

This repository contains **no game code or files, and no PS3 firmware**. It is a build-it-yourself project: the build makes everything from your own copy of the game and the official PS3 firmware, on your own computer.

> Not affiliated with or endorsed by Sony Interactive Entertainment, Novarama or Magenta Software. Invizimals and PlayStation are trademarks of Sony Interactive Entertainment. Nintendo Switch is a trademark of Nintendo. Use your own legally obtained copy of the game.

## What works

- **Story and Battle Mode**, with saves, and going from one to the other from the menu.
- **Movies**, with sound; Circle skips them.
- **PC:** 60 fps in Story, 30 fps in Battle Mode as on the PS3 (60 is an option).
- **Switch:** 30 fps, handheld and docked, at 1280x720.

Known limits:

- The game **hasn't been played from start to finish** yet. Though, all 29 levels load and draw, and battles have been tried in every arena.
- **Movies are new on the Switch**: they play correctly in an emulator, but haven't been tried on a console yet.
- **The Switch froze completely a few times during development** and had to be restarted by holding the power button. Every time, the port itself had raised the memory clock. It no longer does, but the cause isn't proven. Save when you can, and please report it if it happens to you.
- **On Switch, some effects may cause a short hitch the first time they appear.** The build prepares most shaders ahead of time, not all of them. The rest are kept after their first use.
- Only the European disc (**BLES00000**) works.

## Performance on Switch

In handheld mode, expect a **fairly stable 30 fps** at the console's normal speeds. Short dips can still happen, mostly in the first moments of a new area and in the heaviest scenes.

You don't need to overclock. If you already use a tool such as sys-clk, a modest **CPU** overclock gives the game some headroom and can smooth out those dips. It's optional and at your own risk: it costs battery life and heat. I'd leave the **memory** clock alone, because of the freezes described above. If the game ever freezes the console, go back to normal clocks first.

## Controls

### PC

Keyboard and mouse, and any XInput controller (Xbox and compatible), all at the same time.

| Keyboard and mouse | PS3 button | Action |
|---|---|---|
| W A S D | Left stick | Move (hold Left Alt to walk) |
| Mouse, or I J K L | Right stick | Camera |
| Arrow keys | D-pad | |
| Space | Cross | Jump, confirm |
| Right mouse button / Backspace | Circle | Back |
| Left mouse button | Square | |
| E | Triangle | |
| Q / F | L1 / R1 | |
| Shift / R | L2 / R2 | |
| C / middle mouse button | L3 / R3 | |
| Enter / Esc | Start | Pause menu |
| Tab | Select | |
| F1 | | Release or capture the mouse |
| F11 or Alt+Enter | | Toggle borderless fullscreen |

Change any of these in `keymap.ini`, next to the program. A controller works like the PS3's: A is Cross, B is Circle, X is Square, Y is Triangle.

### Switch

| Switch | PS3 button |
|---|---|
| Left / right stick, D-pad | The same |
| B | Cross (jump, confirm) |
| A | Circle (back) |
| Y | Square |
| X | Triangle |
| L / R | L1 / R1 |
| ZL / ZR | L2 / R2 |
| Press the left / right stick | L3 / R3 |
| + / − | Start / Select |

The buttons sit where they are on the PS3 controller, so the lower button confirms.

## Settings

On PC, settings are in `settings.ini` next to `Invizimals.exe`. Both games read it when they start.

| Setting | Values |
|---|---|
| `fullscreen` | `0` windowed, `1` borderless fullscreen |
| `vsync` | `1` waits for the display (no tearing), `0` doesn't |
| `fps_cap` | Highest frame rate, `60` by default. `30` is steadier on slower PCs; above 60, menus and some effects may run too fast |
| `battle_60fps` | `1` runs Battle Mode at 60 fps instead of 30 |
| `show_fps` | `1` shows the frame rate in the window's title |

### Where saves go

- **PC:** in `gamedata\`, next to `Invizimals.exe`. Keep that folder when you update.
- **Switch:** in `sdmc:/switch/invizimals/gamedata/` on the SD card.

## How to build

The build is one PowerShell command. It downloads its own tools into this folder and builds both versions. Nothing is installed on your system, and the PATH and registry are left alone.

### What you need

- **Windows 10 or 11** (64-bit), **16 GB of RAM**, about **30 GB** of free disk space on an NTFS drive, and an internet connection for the first build.
- **Your own disc image of the game**, European version (`BLES00000`), as an `.iso` or as a folder with `PS3_GAME` in it. It must be a **decrypted** image; one that RPCS3 can play is fine. The build checks that the programs on it are the right ones.
- **PS3 system software 4.93**, the file `PS3UPDAT.PUP`. Sony offers it on the PlayStation support website. The game uses three small parts of it that aren't on the disc.
- **For the Switch NSP only:** your console's `prod.keys`, dumped from your own console with Lockpick_RCM.

### Steps

1. Download this repository (Code → Download ZIP, or `git clone`) to a folder **without spaces in its path**, for example `C:\InvizimalsTLKNX`.
2. Open PowerShell in that folder and run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\build.ps1 -Disc "C:\path\to\game.iso" -Firmware "C:\path\to\PS3UPDAT.PUP"
   ```

   Options:
   - `-Target pc` or `-Target switch`: build only one version. The default is both.
   - `-Keys C:\path\to\prod.keys`: also make the Switch NSP. The keys are read in place; that step uses a filtered temporary copy, deleted when it finishes.
   - `-Jobs 4`: how many files to compile at once. Use a lower number if the PC runs out of memory.
   - `-SkipRecording`: leave out step 5 below. The Switch version then stutters whenever something appears for the first time.
   - `-Clean`: redo every step (the downloaded tools are kept).

3. **Answer one question.** Early on, RPCS3 opens and asks whether to install the firmware. Answer **Yes**; the build closes it when it's done.
4. Wait. The first build takes roughly half an hour on a fast 12-thread PC, plus about 2 GB of downloads and setting up the tools. Later builds skip the steps that are already done.

Everything the build produces is made from the game and the firmware. **Keep it to yourself; do not share it.** To remove it all, delete the folder.

### The results

**PC:** `dist\pc\`. Run `Invizimals.exe`, and keep the folder together.

**Switch:** `dist\switch\`. You need a console with Atmosphère and about 7 GB free on the SD card.

1. Copy the `switch` folder in `dist\switch\sd\` to the root of the SD card.
2. Install `dist\switch\invizimals.nsp` (made with `-Keys`) with an NSP installer, and start the game from the Home menu. The NSP is only a small launcher, so an update of the port just needs the new files on the SD card.

Without the NSP, start the Homebrew Menu by holding **R** while launching a game, not from the Album, and open `story.nro`. In that case, changing between Story and Battle Mode closes the program, and you start the other one (`battle.nro`) yourself. The NSP is the recommended way.

If something fails, the error names the step, and every step writes a log to `work\`.

### What the build does

1. **Tools** go into `tools\`, mostly at pinned versions: llvm-mingw (clang), CMake, Ninja, Python, FFmpeg, RPCS3, and the sources of ps3recomp, glslang and SPIRV-Cross. For the Switch also MSYS2, devkitPro (devkitA64, libnx, SDL2, mesa), FFmpeg's source and hacBrewPack (only with `-Keys`). The changes in `patches\` are applied to ps3recomp and mesa.
2. **Your disc and firmware** are read into `game\` and `firmware\`. RPCS3 installs the firmware into its own folder and decrypts the two programs. Everything is checked by SHA-256. The icon is made from the game's own artwork.
3. **The recompiler** (`scripts\lift.py`) writes both programs, their SPU programs and two firmware modules as C++ and C, then rewrites the code to keep the registers in local variables.
4. **The compilers** build it for each target.
5. **For the Switch, the PC plays the game by itself** for about 10 to 15 minutes: every level and a battle in every arena, up to four windows at once. This records the shaders and textures each of them needs, so the console can prepare them ahead of time. Leave the windows alone while it runs.
6. The results are put together in `dist\`. The game's files there are hard links, so they take no extra space.

## How it works

- **Static recompilation.** Each PowerPC and SPU function becomes a C++ or C function that does the same to a set of registers and the same 4 GB of memory. There is no emulator loop and no code made at run time, so the compiler can optimize the game like any other program.
- **The system layer** ([ps3recomp](https://github.com/sp00nznet/ps3recomp), with many changes) stands in for the PS3's threads, files, input, sound and SPU scheduling.
- **The renderer** follows the PS3's graphics commands and draws them with Direct3D 12 on PC and OpenGL on Switch.
- **On Switch**, the heaviest loops (sound mixing, skinning, visibility) are replaced with native code that gives the same results. A few files of the open-source graphics driver are changed, and the compiler lays out the code by how often each part runs in play (`profiles\`).

The long version, with the reasons behind most decisions, is the work log in [docs/NOTES.md](docs/NOTES.md).

### Layout

```
build.ps1              the one-command build
scripts/
  disc.py, check.py    reading and checking your disc
  lift.py              machine code to C, step by step
  ppu_*.py, spu_*.py   what makes the recompiled code faster
  record.py            plays the game by itself to record shaders
port/
  main.cpp             start-up, window, settings
  *_host.*, spu_*.c    native versions of some of the game's functions
  gl/                  the renderer's OpenGL side
  switch/              the Switch platform layer, launcher and packaging
  tests/               checks of the replaced code against the original
patches/               changes to ps3recomp and to mesa's Switch driver
profiles/              how often each part of the code runs (counts only)
docs/NOTES.md          the work log
```

### Logs and debug switches

The logs are `run_story.log` and `run_battle.log` on PC (next to the program), and `run_story.log` and `run_arena.log` in `sdmc:/switch/invizimals/` on Switch. Please attach them to bug reports.

Set switches as environment variables on PC, or as `NAME=value` lines in `sdmc:/switch/invizimals/env.txt` on Switch. `FPS_LOG=1` writes the frame rate to the log every second. On Switch, holding **L** while Story starts opens a menu that can load any level, using a copy of your save. The other switches are in the notes.

## Credits

- [ps3recomp](https://github.com/sp00nznet/ps3recomp): the recompiler and PS3 runtime this port builds on.
- [RPCS3](https://rpcs3.net/): installs and decrypts the firmware during the build, and its source was the reference for how the PS3 behaves.
- [devkitPro](https://devkitpro.org/) and [switchbrew](https://switchbrew.org/): devkitA64, libnx, mesa for Switch and nx-hbloader.
- [glslang](https://github.com/KhronosGroup/glslang) and [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross), for the shaders.

The full list is in [THIRD-PARTY.md](THIRD-PARTY.md).

## License

The code in this repository is under the [MIT License](LICENSE). It covers only this project's own code, not the game or the firmware, or anything the build makes from them. Files from other projects keep their own licenses; see [THIRD-PARTY.md](THIRD-PARTY.md).
