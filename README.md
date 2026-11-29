# Engine360

A small C++ game engine for making your own **Xbox 360 homebrew** games. The same game code also builds for Windows,
the browser, and Xbox Series X|S in Developer Mode.

Engine360 grew out of the engine of a larger Xbox 360 homebrew project, Fortnite360. It keeps the console technology
that was hard to build: a Direct3D 9 layer on the Xbox 360's Xenos GPU, offline shader compilation for every
platform, asynchronous logging, an audio mixer and an automated emulator test pipeline. It contains no code, art or
data from any commercial game.

It is written to be used by people **and by AI coding agents**: [AGENTS.md](AGENTS.md) tells Claude Code, Codex,
Gemini/Antigravity, Cursor and others how to build, run, screenshot and verify a game without help.

## What you get

- **A small API**: `e360.h` (game loop, controllers and keyboard, the Direct3D 9 device, shaders by name, files,
  logging, sounds, screenshots) and `draw.h` (textures and models from files, 2D sprites, shapes and text).
- **An asset pipeline**: drop PNG/JPG/TGA, TTF/OTF and OBJ/glTF/GLB files into your game's `assets/` folder; the
  build turns them into DXT-compressed textures with mipmaps, font atlases and ready-to-draw models.
- **Five build targets from one source**:

  | Target | Output | How it runs | Status |
  |---|---|---|---|
  | Windows PC | `game.exe` (Direct3D 9) | double-click | working |
  | Xbox 360 | `default.xex` + `data/` | console with Aurora, or Xenia | working in Xenia; real-console run pending |
  | Browser | `index.html` + `game.js/.wasm` | WebGL2 browser (page served with COOP/COEP headers) | builds; not yet run in a page |
  | Xbox Series X\|S | UWP package (Direct3D 11) | Developer Mode | renderer working on PC; package not yet built |
  | PC, Direct3D 11 | `game.exe` | double-click | working (tests the Series renderer) |

- **Two samples**: `samples/hello360` (a cube you drive around, with a jump sound, rumble and a HUD) and
  `samples/gallery` (every drawing helper: models from OBJ/glTF/GLB, DXT textures, sprite sheets, text).
- **Tools**: `build.sh` (every target), `new_game.py`, `e360_assets.py` (asset converter), `build_shaders.py`,
  `test_all.sh` (self-test with screenshots and an emulator run), `xenia_smoke.ps1`, toolchain setup scripts.

## Showcase

| Windows PC (Direct3D 9) | Xbox 360 build in Xenia |
|---|---|
| ![The gallery sample on PC](docs/images/gallery.png) | ![The gallery sample running as an Xbox 360 default.xex in Xenia](docs/images/gallery_xbox360_xenia.png) |
| ![hello360 on PC](docs/images/hello360_pc.png) | ![hello360 as an Xbox 360 build in Xenia](docs/images/hello360_xbox360_xenia.png) |

Same source, same frame loop. More captures, including the Direct3D 11 (Xbox Series) renderer:
[docs/SHOWCASE.md](docs/SHOWCASE.md).

## Quick start

On Windows, with [Git for Windows](https://git-scm.com/download/win), Python 3 (`pip install pillow numpy`) and
[w64devkit](https://github.com/skeeto/w64devkit/releases) unpacked to `toolchain/w64devkit`:

```sh
python tools/new_game.py mygame
sh tools/build.sh pc games/mygame --run
```

Edit `games/mygame/game.cpp` and rebuild. A minimal game:

```cpp
#include <e360/draw.h>
using namespace e360;

class MyGame : public Game {
    float x = 600;
public:
    bool init() override { return true; }
    void update(float dt) override { x += pad(0).lx * 300 * dt; if (pad(0).hit(Back)) quit(); }
    void render() override {
        device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(255, 30, 40, 70), 1.0f, 0);
        begin2D();
        drawRect(x, 340, 80, 40, rgba(255, 160, 40));
        drawText(40, 40, "Hello, Xbox 360!", White, 2);
        end2D();
    }
};
E360_GAME(MyGame)
```

For the Xbox 360, set up the toolchain once ([docs/TOOLCHAIN.md](docs/TOOLCHAIN.md)), then:

```sh
sh tools/build.sh xbox360 games/mygame
```

Copy `build/mygame/xbox360/usb/mygame` to your console's USB drive, add the folder in Aurora
(Settings > Content > Manage Paths), and launch it.

## Documentation

| File | What it covers |
|---|---|
| [AGENTS.md](AGENTS.md) | how AI agents (and people) build, test and change games here |
| [docs/API.md](docs/API.md) | the core API (`e360.h`, `math.h`) |
| [docs/ASSETS.md](docs/ASSETS.md) | textures, models, 2D drawing, text and the asset converter (`draw.h`) |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | how the engine and its platform backends fit together |
| [docs/SHADERS.md](docs/SHADERS.md) | writing HLSL + GLSL shader pairs |
| [docs/PLATFORMS.md](docs/PLATFORMS.md) | Xbox 360, browser, PC and Series limits and quirks |
| [docs/TOOLCHAIN.md](docs/TOOLCHAIN.md) | installing the compilers and the emulator |
| [docs/XBOX_SERIES.md](docs/XBOX_SERIES.md) | building for Xbox Series X\|S Developer Mode |
| [docs/SHOWCASE.md](docs/SHOWCASE.md) | screenshots from every target |
| [docs/ROADMAP.md](docs/ROADMAP.md) | progress tracker: what works, what is next |
| [docs/PROVENANCE.md](docs/PROVENANCE.md) | where each file came from |

## Built on

- [xsdk](https://github.com/xenosworks/xsdk): the open-source Xbox 360 SDK and xost shader compiler the Xbox 360 target
  uses (fetched by the setup script; not included here).
- [Xenia Canary](https://github.com/xenia-canary/xenia-canary) for emulator tests,
  [w64devkit](https://github.com/skeeto/w64devkit) for Windows builds, [Emscripten](https://emscripten.org) for the
  browser.

## Contributing

Issues and pull requests are welcome. Run `sh tools/test_all.sh` before and after a change and include its table in
the pull request; follow the rules in [AGENTS.md](AGENTS.md) (they apply to people too). Say which targets you could
test: PC, Xenia and a real Xbox 360 are different levels of evidence.

## License

[MIT](LICENSE). Games you make with Engine360 are yours; keep the license notice with copies of the engine's source.
The Xbox 360 target links [xsdk](https://github.com/xenosworks/xsdk), a separate project with its own terms.

## Legal notes

Xbox 360 homebrew runs only on consoles modified to run unsigned code. Xbox Series X|S Developer Mode is Microsoft's
supported route for personal apps and games (it needs a Partner Center developer account). Engine360 is not
affiliated with or endorsed by Microsoft. Ship only content you have the rights to.
