# Xbox Series X|S (Developer Mode)

Engine360 games run on Xbox Series X|S as **UWP apps in Xbox Developer Mode**. Developer Mode is Microsoft's
supported way to run your own code on a retail console: it needs no console modification and no Xbox 360-style
exploit. The Xbox GDK route (ID@Xbox, devkits) is a separate, licensed program and is not covered here.

## Status (2026-11-29)

| Piece | State |
|---|---|
| Direct3D 11 renderer (`engine/platform/d3d11/`) | **built and tested on PC** (`tools/build.sh pc-d3d11`): the sample renders the same frame as Direct3D 9 |
| Shader precompilation (`build_shaders.py --platform d3d11`) | built and tested |
| UWP app (`engine/platform/xbox_series/`: CoreWindow entry, gamepads via Windows.Gaming.Input, package manifest, tiles, CMake) | **written, not yet compiled**: this PC lacks Visual Studio's UWP C++ tools and a Windows SDK |
| Install and run on a Series console | not yet done |

## How it works

Direct3D 9 does not exist on Xbox Series in Developer Mode, so the engine's D3D9-shaped API runs on Direct3D 11
(`d3d11.cpp`, the same contract as the Xbox 360 and browser backends). Shaders are compiled to SM 4.0 at build
time with the HLSL you already write for PC (`docs/SHADERS.md`). The UWP entry (`main_uwp.cpp`) does four things:
- gives the CoreWindow to the D3D11 swap chain;
- turns Windows.Gaming.Input gamepads into the XInput calls the core makes (including rumble);
- pumps window events each frame;
- points `data/` at the package install folder and the log at LocalState.

Microsoft documents these limits for UWP on Xbox
([system resources](https://learn.microsoft.com/en-us/windows/uwp/xbox-apps/system-resource-allocation),
[DirectX on Series X|S](https://walbourn.github.io/directx-and-uwp-on-xbox-series-x-s)):
- **Memory**: a title classed as an *App* gets up to 1 GB in the foreground. A title switched to *Game* gets up to
  5 GB, plus more CPU and GPU. Switch the app type to **Game** after installing (see step 4 below).
- **Direct3D 11 at feature level 11.0** in both App and Game mode on Series X|S. The engine asks for 11.0 and falls
  back to 10.1 / 10.0.

## One-time setup

1. **PC tools**: in Visual Studio Installer, add the workload *Universal Windows Platform development* with
   *C++ (v14x) Universal Windows Platform tools* and a *Windows 11 SDK*. You also need CMake 3.21 or newer
   (Visual Studio includes one).
2. **Console**: follow Microsoft's [Xbox Developer Mode activation](https://learn.microsoft.com/windows/uwp/xbox-apps/devkit-activation):
   - install the *Xbox Dev Mode* app from the Store;
   - register a Partner Center developer account (paid, once) and enter the activation code the console shows;
   - choose *Switch and restart*.
3. **Signing certificate**: the first `xbox-series` build runs `tools/xbox_series_cert.ps1`. It creates a
   self-signed certificate with subject `CN=Engine360 Developer`, matching the manifest's Publisher. It adds the
   certificate to your Windows user store and exports it to `build/xbox-series-cert/` (git-ignored).

## Build, install, run

```sh
sh tools/build.sh pc-d3d11 games/mygame --smoke 120   # check the Series renderer on the PC first
sh tools/build.sh xbox-series games/mygame            # UWP package under build/mygame/xbox-series/vs/AppPackages
```

1. In Dev Home on the console, note the Device Portal address (`https://<console-ip>:11443`) and open it from the PC.
2. Device Portal > Home > *Add*. Pick the `.msix`/`.appx`, then add its dependency packages (Microsoft.VCLibs x64)
   from the same AppPackages folder.
3. Launch the game from Dev Home.
4. In Dev Home, select the game > *View details* > change the app type to **Game**.
5. Logs: `e360_log.txt` in the app's LocalState folder (Device Portal > File explorer).

You can also deploy straight from Visual Studio: open `build/<game>/xbox-series/vs/*.sln`, set the target to
*Remote Machine*, and enter the console's IP.

## Known gaps

- `main_uwp.cpp` and the CMake project have not been compiled yet. Expect small fixes the first time (see ROADMAP).
- The swap chain is created once at the CoreWindow size. Window resizing (Windows desktop UWP) is not handled.
- Keyboard input works through CoreWindow key events. Mouse input is not wired.
- `D3DDECLTYPE_UBYTE4` and `SHORT2/4` vertex data read as normalized values on D3D11 (`docs/SHADERS.md`).
