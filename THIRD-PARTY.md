# Third-party software

## In this repository

| Files | What | License |
|---|---|---|
| `port/` (parts) | Began as the project template of [ps3recomp](https://github.com/sp00nznet/ps3recomp) by Ned Heller / sp00nznet | MIT |
| `patches/ps3recomp.diff` | Changes to ps3recomp | MIT, like ps3recomp |
| `patches/mesa-nouveau.diff` | Changes to devkitPro's [mesa](https://github.com/devkitPro/mesa) (the nouveau driver) | MIT, like the files it changes |
| `port/switch/launcher/` | [nx-hbloader](https://github.com/switchbrew/nx-hbloader) 2.4.5, changed to start this port | ISC, see `LICENSE.md` there |
| `port/minimp3.h` | [minimp3](https://github.com/lieff/minimp3) | CC0 |
| `port/gl/khronos/` | OpenGL headers from [Khronos](https://github.com/KhronosGroup/OpenGL-Registry) | MIT, see the files |
| `port/third_party/libdeflate/` | Parts of [libdeflate](https://github.com/ebiggers/libdeflate) | MIT, see `COPYING` there |

## Downloaded by the build

Nothing below is included here. `build.ps1` downloads it into `tools\`, and each item keeps its own license.

| Software | Used for | Where from |
|---|---|---|
| ps3recomp | the recompiler and the PS3 runtime; part of both versions | https://github.com/sp00nznet/ps3recomp |
| glslang, SPIRV-Cross | shader translation; part of the Switch version | https://github.com/KhronosGroup |
| mesa, libdrm_nouveau (devkitPro) | the Switch's OpenGL driver; part of the Switch version | https://github.com/devkitPro |
| devkitA64, libnx, SDL2, zlib | compiling for the Switch; the libraries are part of the Switch version | https://devkitpro.org |
| FFmpeg (LGPL build) | movies and sound on PC; its DLLs are in `dist\pc` | https://github.com/FFmpeg-Builds/FFmpeg-Builds |
| FFmpeg 8.0.1 source (LGPL 2.1, only its MPEG-4 and MP3 decoders) | movies; part of the Switch version | https://ffmpeg.org |
| RPCS3 | installing the firmware, decrypting the two programs | https://rpcs3.net |
| llvm-mingw, CMake, Ninja | compiling | https://github.com/mstorsjo/llvm-mingw, https://cmake.org, https://ninja-build.org |
| Python, Pillow, PyCryptodome | the build's scripts | https://www.python.org |
| MSYS2 | private shell for devkitPro | https://www.msys2.org |
| hacBrewPack | making the NSP (only with `-Keys`) | https://github.com/rlaphoenix/hacBrewPack |

ps3recomp includes an ATRAC3 decoder under the LGPL 2.1 (`third_party/at3_standalone`, from FFmpeg by way of PPSSPP) and SMAA under the MIT license.
