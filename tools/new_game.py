#!/usr/bin/env python3
"""Create a new Engine360 game from the hello360 starter.

    python tools/new_game.py <name> [--dir games]

Copies samples/hello360 to <dir>/<name> (game.cpp, shaders/, data/), renames the game class and window title, and
prints the build commands. The name must be letters, digits, '-' or '_' (it becomes the folder and .exe name).
"""
import argparse
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("name")
    ap.add_argument("--dir", default="games", help="parent folder, relative to Engine360 (default: games)")
    a = ap.parse_args()
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]{0,40}", a.name):
        sys.exit("name: start with a letter; letters, digits, '-' and '_' only")
    dest = (ROOT / a.dir / a.name).resolve()
    if dest.exists():
        sys.exit(f"{dest} already exists")
    shutil.copytree(ROOT / "samples/hello360", dest, ignore=shutil.ignore_patterns("build", "*.exe"))
    cls = "".join(p[:1].upper() + p[1:] for p in re.split(r"[-_]", a.name))
    cls = cls if cls.endswith("Game") else cls + "Game"
    game = dest / "game.cpp"
    text = game.read_text(encoding="utf-8")
    text = text.replace("Hello360", cls).replace('c.title = "hello360 (Engine360 sample)"', f'c.title = "{a.name}"')
    text = text.replace("// hello360: the Engine360 starter game.", f"// {a.name}: an Engine360 game (started from hello360).")
    text = text.replace('log("hello360 ready', f'log("{a.name} ready').replace('log("hello360: bye")', f'log("{a.name}: bye")')
    game.write_text(text, encoding="utf-8", newline="\n")
    rel = dest.relative_to(ROOT).as_posix()
    print(f"created {rel} (class {cls})")
    print("build and test:")
    print(f"  sh tools/build.sh pc {rel} --smoke 120          # Windows, Direct3D 9")
    print(f"  sh tools/build.sh xbox360 {rel}                  # Xbox 360 default.xex (WSL Debian + xsdk)")
    print(f"  powershell -File tools/xenia_smoke.ps1 -Game {a.name} -Capture")
    print(f"  sh tools/build.sh pc-d3d11 {rel} --smoke 120     # the Xbox Series X|S renderer, on a PC")


if __name__ == "__main__":
    main()
