# Platforms: limits and quirks

## Xbox 360 (xsdk backend)

| Item | Value / rule |
|---|---|
| CPU | 3 PowerPC cores x 2 threads, 3.2 GHz, in-order, **big-endian**. Branchy C++ is slow; prefer simple loops over arrays |
| Memory | 512 MB shared by CPU and GPU; the title heap is about 490 MB |
| GPU | Xenos, ~DX9.0c-class. Renders into 10 MB of eDRAM, then *resolves* to memory. Output is always **1280x720** |
| Draw calls | each costs CPU submission time; hundreds per frame are fine, thousands are not (Fortnite360's budget was ~950) |
| Storage | USB 2.0 FAT32 (4 GB file limit). Read in large chunks; never write per frame. The log writer is asynchronous |
| Paths | the title folder is `game:\`; data is `game:\data\...` (use `e360::dataPath` / `readFile`) |
| Textures | A8R8G8B8, X8R8G8B8, L8, A8L8, R32F, DXT1, DXT5, ATI2 (BC5). Sides of render targets over 16 texels |
| Byte order | CPU-written floats and ints are native. Bytes from PC files (DDS blocks, PCM audio, little-endian packs) are converted by the backend for textures and audio; your own binary formats must be read with explicit little-endian helpers |
| Audio | 48 kHz mixer; sounds are 16-bit PCM mono/stereo, any sample rate |
| Input | XInput controllers 0-3 with rumble; no keyboard or mouse |
| Exit | `e360::quit()` returns to the dashboard (Aurora) |

**Running it**: Aurora on a console with BadUpdate/ABadAvatar-style homebrew access. Copy
`build/<game>/xbox360/usb/<game>/` to the USB drive and add the folder in Aurora (Settings > Content > Manage Paths >
Add, depth 1, Scan now). Edit games through Aurora's own menus, never its database files. Logs: `e360_log.txt`
and `default.log` in the game folder.

**Testing without the console**: `tools/xenia_smoke.ps1` runs the xex headless in Xenia Canary. It checks for a clean
exit and can capture frame 12. In Xenia, `game:\` is read-only, so captures and the log go to the emulator's `cache:`
(`emulator_storage/cache/`). Xenia proves the code runs; it does not prove real-console timing or GPU behaviour. The first
run after a shader change can capture a frame with only the clear colour: Xenia skips draws while it compiles host
shaders for the first time. Run it again (`tools/test_all.sh` retries once).

**Developer switches** (`launch_args.txt` beside the xex, never shipped): `--smokeframes N`, `--gpucapture`
(frame-12 PPM captures), `--gputrace` (fence every few draws to locate GPU hangs), `--safesync` (wait for the GPU
every frame), `--samecore`.

## Windows PC (Direct3D 9)

Real D3D9, XInput 9.1.0 and XAudio2 2.9, built with w64devkit (MinGW GCC). Shaders compile at start-up with
`d3dcompiler_47.dll` (part of Windows). The keyboard drives pad 0 when no controller is connected (WASD, arrows,
Space = A, Shift = B, E = X, Q = Y, Enter = Start, Esc = Back). `--screenshot <frame> <file.bmp>` saves a frame.

## PC with the Direct3D 11 backend (`pc-d3d11`)

The Xbox Series renderer on a PC window. Use it to check a game before building the UWP package. Results should
match the D3D9 build; `tools/test_all.sh` compares the two frames.

## Browser (WebGL2)

Emscripten build with pthreads, so the page must be **cross-origin isolated**: serve it with
`Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp`. `data/` is packed into
`game.data`. Gamepads use the browser Gamepad API; keyboard as on PC. Audio starts after the first click (browser
rule).

## Xbox Series X|S (Developer Mode, UWP + Direct3D 11)

See [XBOX_SERIES.md](XBOX_SERIES.md). Up to 5 GB when the app type is *Game*, Direct3D 11 feature level 11.0, and
render size = the CoreWindow size.
