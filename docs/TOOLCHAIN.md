# Toolchain setup

Engine360 builds on **Windows 10/11**. Every command runs from **Git Bash** in the Engine360 folder
(`sh tools/build.sh ...`). You only need the toolchains for the targets you build.

| Target | Needs |
|---|---|
| `pc`, `pc-d3d11` | w64devkit (GCC for Windows), Python 3 with Pillow and NumPy |
| `xbox360` | WSL 2 with Debian, xsdk and its PowerPC GCC, glslang (one setup script); Xenia Canary for testing |
| `browser` | Emscripten in the same WSL distro (one setup script) |
| `xbox-series` | Visual Studio with the UWP C++ tools, a Windows SDK, CMake |

## Where Engine360 looks for tools

`tools/env.sh` sets these variables. The defaults are inside the Engine360 folder (`toolchain/`, which git ignores)
or the standard WSL paths the setup scripts use. To use copies elsewhere, export the variable or copy
`tools/local.env.example` to `tools/local.env` (git-ignored) and edit it.

| Variable | Default | What |
|---|---|---|
| `E360_W64DEVKIT` | `toolchain/w64devkit` | Windows GCC |
| `E360_XENIA` | `toolchain/xenia/xenia_canary.exe` | Xbox 360 emulator (tests) |
| `E360_WSL_DISTRO` | `Debian` | WSL distro with xsdk and emsdk |
| `E360_EMSDK` | `/opt/emsdk` | Emscripten SDK, inside that distro |
| `E360_VS_GENERATOR` | `Visual Studio 18 2026` | CMake generator for `xbox-series` |
| `E360_TEST_FONT` | `C:/Windows/Fonts/arial.ttf` | a TrueType font the self-test converts (not shipped) |

## Windows PC (`pc`, `pc-d3d11`)

1. Install [Git for Windows](https://git-scm.com/download/win) (gives Git Bash) and
   [Python 3](https://www.python.org/downloads/), then `pip install pillow numpy`.
2. Download [w64devkit](https://github.com/skeeto/w64devkit/releases) (the x64 zip) and unpack it so that
   `toolchain/w64devkit/bin/g++.exe` exists, or set `E360_W64DEVKIT`. It includes the Direct3D 9/11, XInput and
   XAudio2 headers and libraries.
3. Check: `sh tools/build.sh pc samples/hello360 --smoke 60`.

The `pc-d3d11` target compiles its shaders at build time through Windows' own `d3dcompiler_47.dll` (part of Windows
10/11), called from Python.

## Xbox 360 (`xbox360`)

The Xbox 360 target uses [xsdk](https://github.com/xenosworks/xsdk), an open-source Xbox 360 SDK made from public
reverse engineering (no Microsoft SDK or leaked material). It includes a newlib C/C++ runtime, the kernel and XAM
imports, a Xenos GPU layer, the xost shader compiler and the XEX packer. Engine360 drives it through
`engine/platform/xbox360/`.

1. Install WSL 2 and Debian, from PowerShell: `wsl --install -d Debian` (reboot if asked, then create the user).
2. Run the setup script as root (from PowerShell, with your Engine360 path):

   ```powershell
   wsl.exe -d Debian -u root --exec bash /mnt/c/path/to/Engine360/tools/setup_xbox360_wsl.sh
   ```

   It installs build packages and glslang, clones xsdk to `/root/xenon/xsdk` at the commit Engine360 is tested with
   (`XSDK_REF=master` for the newest), applies `engine/platform/xbox360/patches/xsdk-file-share-read.patch` (lets a
   game read a file another handle is reading), builds xsdk's cross compiler into `/root/xsdk-gcc` (GCC 15, binutils,
   newlib for `powerpc-xsdk-elf`; this takes 30-90 minutes), and builds `libxsdk.a`. It is safe to re-run.
3. Check: `sh tools/build.sh xbox360 samples/hello360`. The shader step also applies `tools/patch_xost_math.py` to
   xost (a fix for scalar/RGB maths; idempotent) and builds xost's host library.

xsdk has no license file yet. Read its README before you redistribute anything built with it.

**Emulator (optional, for tests):** download [Xenia Canary](https://github.com/xenia-canary/xenia-canary/releases)
and unpack it so `toolchain/xenia/xenia_canary.exe` exists (or set `E360_XENIA`). `tools/xenia_smoke.ps1` runs a
build headless and can capture a frame. Xenia is good for crash and smoke checks; the console is the real test (see
[PLATFORMS.md](PLATFORMS.md)).

**Real console:** an Xbox 360 that runs unsigned code (RGH/JTAG) with the Aurora dashboard. Copy
`build/<game>/xbox360/usb/<game>/` to a FAT32 USB drive and add or launch it from Aurora.

## Browser (`browser`)

```powershell
wsl.exe -d Debian -u root --exec bash /mnt/c/path/to/Engine360/tools/setup_browser_wsl.sh
```

installs Emscripten to `/opt/emsdk` (`EMSDK_VERSION` picks a release; Engine360 was tested with 7.0.0). The build
writes `index.html`, `game.js`, `game.wasm` and `game.data`. Serve them from a web server that sends
`Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp` (the game uses threads).

## Xbox Series X|S (`xbox-series`)

Visual Studio 2022 or 2026 with the *Universal Windows Platform development* workload, *C++ (v14x) Universal Windows
Platform tools*, a Windows 11 SDK, and CMake 3.21+. Set `E360_VS_GENERATOR="Visual Studio 17 2022"` for VS 2022.
Console setup is in [XBOX_SERIES.md](XBOX_SERIES.md).

## Check everything

```sh
sh tools/test_all.sh
```

It builds and runs every target this machine supports and prints PASS, FAIL or SKIP (with the reason) for each step.
