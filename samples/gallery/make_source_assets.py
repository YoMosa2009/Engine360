#!/usr/bin/env python3
"""Regenerates the gallery sample's source art in assets/ (all of it is drawn by this script; CC0).
    python samples/gallery/make_source_assets.py
The engine's build converts assets/ into data/ (tools/e360_assets.py): PNG -> .dds, OBJ/glTF/GLB -> .e3m.
"""
import base64
import io
import json
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ASSETS = HERE / "assets"


def png_bytes(img):
    b = io.BytesIO()
    img.save(b, "PNG")
    return b.getvalue()


def bricks(size=128):
    img = Image.new("RGB", (size, size), (70, 60, 55))
    d = ImageDraw.Draw(img)
    rows, bw = 8, size // 4
    bh = size // rows
    for r in range(rows):
        off = (bw // 2) * (r % 2)
        for c in range(-1, 5):
            x = c * bw + off
            shade = 150 + ((r * 7 + c * 13) % 5) * 12
            d.rectangle([x + 2, r * bh + 2, x + bw - 2, r * bh + bh - 2], fill=(shade, shade // 2 + 20, shade // 3 + 10))
    return img


def glass(size=128):
    img = Image.new("RGBA", (size, size))
    px = img.load()
    for y in range(size):
        for x in range(size):
            dx, dy = (x - size / 2) / (size / 2), (y - size / 2) / (size / 2)
            r = math.hypot(dx, dy)
            a = 0 if r > 1 else int(220 * (1 - r) + 35)
            px[x, y] = (120, 200, 255, a)
    return img


def ship():
    art = [
        "................",
        ".......##.......",
        "......#WW#......",
        "......#WW#......",
        ".....#WBBW#.....",
        ".....#WBBW#.....",
        "....#WWWWWW#....",
        "...#WWRWWRWW#...",
        "..#WWWWWWWWWW#..",
        ".#WWW##WW##WWW#.",
        "#WW#..#WW#..#WW#",
        "#W#...#OO#...#W#",
        "##....#OO#....##",
        "......#YY#......",
        ".......YY.......",
        "................",
    ]
    colors = {".": (0, 0, 0, 0), "#": (30, 30, 50, 255), "W": (225, 230, 240, 255), "B": (60, 140, 255, 255),
              "R": (230, 60, 60, 255), "O": (255, 150, 30, 255), "Y": (255, 230, 80, 255)}
    img = Image.new("RGBA", (16, 16))
    for y, row in enumerate(art):
        for x, ch in enumerate(row):
            img.putpixel((x, y), colors[ch])
    return img


def coin_sheet(frames=8, size=16):
    img = Image.new("RGBA", (frames * size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for f in range(frames):
        w = max(1, int(abs(math.cos(f / frames * math.pi)) * (size - 4)))
        x0 = f * size + (size - w) // 2
        d.ellipse([x0, 2, x0 + w, size - 3], fill=(255, 200, 40, 255), outline=(150, 100, 0, 255))
    return img


def crate_obj():
    tex = Image.new("RGB", (64, 64), (150, 105, 55))
    d = ImageDraw.Draw(tex)
    d.rectangle([0, 0, 63, 63], outline=(90, 60, 30), width=5)
    d.line([0, 0, 63, 63], fill=(110, 75, 40), width=5)
    tex.save(ASSETS / "models" / "crate.png")
    (ASSETS / "models" / "crate.mtl").write_text("newmtl wood\nKd 1 1 1\nmap_Kd crate.png\n")
    v = [(x, y, z) for x in (-0.5, 0.5) for y in (-0.5, 0.5) for z in (-0.5, 0.5)]
    lines = ["# crate: a unit cube (counter-clockwise faces, right-handed, Y up)", "mtllib crate.mtl"]
    lines += [f"v {x} {y} {z}" for x, y, z in v]
    lines += ["vt 0 0", "vt 1 0", "vt 1 1", "vt 0 1"]
    lines += ["vn 1 0 0", "vn -1 0 0", "vn 0 1 0", "vn 0 -1 0", "vn 0 0 1", "vn 0 0 -1"]
    lines.append("usemtl wood")
    idx = lambda x, y, z: 1 + (x > 0) * 4 + (y > 0) * 2 + (z > 0)  # noqa: E731
    faces = [  # corners counter-clockwise seen from outside, normal index
        ([(1, -1, 1), (1, -1, -1), (1, 1, -1), (1, 1, 1)], 1),
        ([(-1, -1, -1), (-1, -1, 1), (-1, 1, 1), (-1, 1, -1)], 2),
        ([(-1, 1, 1), (1, 1, 1), (1, 1, -1), (-1, 1, -1)], 3),
        ([(-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1)], 4),
        ([(-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)], 5),
        ([(1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1)], 6),
    ]
    for corners, n in faces:
        refs = [f"{idx(*c)}/{t + 1}/{n}" for t, c in enumerate(corners)]
        lines.append("f " + " ".join(refs))  # quads: the converter triangulates
    (ASSETS / "models" / "crate.obj").write_text("\n".join(lines) + "\n")


def pyramid_gltf():
    """A pyramid as a child node (rotated + translated under a scaled parent), with an embedded PNG texture."""
    tip, base = (0, 1, 0), [(-0.5, 0, -0.5), (0.5, 0, -0.5), (0.5, 0, 0.5), (-0.5, 0, 0.5)]
    pos, uv = [], []
    for i in range(4):  # sides, counter-clockwise from outside
        a, b = base[i], base[(i + 1) % 4]
        pos += [b, a, tip]
        uv += [(1, 1), (0, 1), (0.5, 0)]
    pos += [base[0], base[1], base[2], base[0], base[2], base[3]]  # bottom (seen from below)
    uv += [(0, 0), (1, 0), (1, 1), (0, 0), (1, 1), (0, 1)]
    pbin = b"".join(struct.pack("<3f", *p) for p in pos)
    tbin = b"".join(struct.pack("<2f", *t) for t in uv)
    stripes = Image.new("RGB", (32, 32))
    for y in range(32):
        for x in range(32):
            stripes.putpixel((x, y), (240, 90, 70) if (y // 4) % 2 else (250, 220, 120))
    buf = pbin + tbin
    doc = {
        "asset": {"version": "2.0", "generator": "Engine360 gallery"},
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"scale": [1.2, 1.2, 1.2], "children": [1]},
                  {"mesh": 0, "translation": [0, 0.1, 0], "rotation": [0, math.sin(math.pi / 8), 0, math.cos(math.pi / 8)]}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "material": 0}]}],
        "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "baseColorFactor": [1, 1, 1, 1]}}],
        "textures": [{"source": 0}],
        "images": [{"uri": "data:image/png;base64," + base64.b64encode(png_bytes(stripes)).decode()}],
        "buffers": [{"byteLength": len(buf), "uri": "data:application/octet-stream;base64," + base64.b64encode(buf).decode()}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(pbin)},
                        {"buffer": 0, "byteOffset": len(pbin), "byteLength": len(tbin)}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(pos), "type": "VEC3",
                       "min": [-0.5, 0, -0.5], "max": [0.5, 1, 0.5]},
                      {"bufferView": 1, "componentType": 5126, "count": len(uv), "type": "VEC2"}],
    }
    (ASSETS / "models" / "pyramid.gltf").write_text(json.dumps(doc, indent=1))


def gem_glb():
    """An octahedron in a binary glTF, indexed (u16), no texture: a base colour only, flat normals given."""
    v = [(1, 0, 0), (-1, 0, 0), (0, 1.4, 0), (0, -1.4, 0), (0, 0, 1), (0, 0, -1)]
    faces = [(0, 2, 4), (4, 2, 1), (1, 2, 5), (5, 2, 0), (4, 3, 0), (1, 3, 4), (5, 3, 1), (0, 3, 5)]  # CCW outside
    pos, nrm, idx = [], [], []
    for f in faces:
        a, b, c = (v[i] for i in f)
        n = [(b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]),
             (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]),
             (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])]
        ln = math.sqrt(sum(x * x for x in n))
        for p in (a, b, c):
            idx.append(len(pos))
            pos.append(tuple(x * 0.5 for x in p))
            nrm.append(tuple(x / ln for x in n))
    pbin = b"".join(struct.pack("<3f", *p) for p in pos)
    nbin = b"".join(struct.pack("<3f", *n) for n in nrm)
    ibin = b"".join(struct.pack("<H", i) for i in idx)
    ibin += b"\0" * ((-len(ibin)) % 4)
    buf = pbin + nbin + ibin
    doc = {
        "asset": {"version": "2.0", "generator": "Engine360 gallery"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2, "material": 0}]}],
        "materials": [{"pbrMetallicRoughness": {"baseColorFactor": [0.3, 0.95, 0.55, 1]}}],
        "buffers": [{"byteLength": len(buf)}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(pbin)},
                        {"buffer": 0, "byteOffset": len(pbin), "byteLength": len(nbin)},
                        {"buffer": 0, "byteOffset": len(pbin) + len(nbin), "byteLength": len(idx) * 2}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(pos), "type": "VEC3",
                       "min": [-0.5, -0.7, -0.5], "max": [0.5, 0.7, 0.5]},
                      {"bufferView": 1, "componentType": 5126, "count": len(nrm), "type": "VEC3"},
                      {"bufferView": 2, "componentType": 5123, "count": len(idx), "type": "SCALAR"}],
    }
    js = json.dumps(doc).encode()
    js += b" " * ((-len(js)) % 4)
    glb = struct.pack("<4sII", b"glTF", 2, 12 + 8 + len(js) + 8 + len(buf))
    glb += struct.pack("<I4s", len(js), b"JSON") + js + struct.pack("<I4s", len(buf), b"BIN\0") + buf
    (ASSETS / "models" / "gem.glb").write_bytes(glb)


def main():
    for d in ("textures", "sprites", "models"):
        (ASSETS / d).mkdir(parents=True, exist_ok=True)
    bricks().save(ASSETS / "textures" / "bricks.png")
    glass().save(ASSETS / "textures" / "glass.png")
    ship().save(ASSETS / "sprites" / "ship.png")
    coin_sheet().save(ASSETS / "sprites" / "coin_sheet.png")
    crate_obj()
    pyramid_gltf()
    gem_glb()
    print("wrote", sorted(str(p.relative_to(HERE)) for p in ASSETS.rglob("*") if p.is_file()))


if __name__ == "__main__":
    main()
