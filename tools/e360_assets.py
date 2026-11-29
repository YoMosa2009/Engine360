#!/usr/bin/env python3
"""Engine360 asset converter: turns source art into the files the engine loads.

    python tools/e360_assets.py texture in.png out.dds [--format auto|dxt1|dxt5|argb] [--no-mips]
    python tools/e360_assets.py font in.ttf out.e3f [--size 32] [--pixel]
    python tools/e360_assets.py model in.obj|in.gltf|in.glb out.e3m [--scale 1] [--no-flip]
    python tools/e360_assets.py game <game-folder> <out-folder>      (tools/build.sh runs this for <game>/assets)

`game` converts everything under <game>/assets into <out-folder>, keeping the folder layout:
    *.png *.jpg *.jpeg *.tga *.bmp  -> .dds   DXT1 (opaque) or DXT5 (with alpha), with mipmaps. Files in a folder named
                                              ui/, sprites/ or fonts/ (anywhere in the path) are uncompressed 32-bit
                                              ARGB without mipmaps, for crisp 2D. Override per file with a suffix:
                                              name.argb.png, name.dxt1.png, name.dxt5.png (the suffix is dropped).
    *.ttf *.otf                     -> .e3f   32 px; name@48.ttf makes name_48.e3f at 48 px; add ".pixel" before the
                                              extension (name.pixel.ttf) for unsmoothed, point-sampled pixel fonts.
    *.obj *.gltf *.glb              -> .e3m   plus their textures as .dds beside the model.
    anything else (.wav, .bin, ...) -> copied unchanged.
Only changed inputs are converted again; outputs whose input was deleted are removed.

Formats (little-endian; loaders in engine/src/assets.cpp and draw2d.cpp):
    .dds  standard DirectDraw Surface: DXT1, DXT5 or A8R8G8B8, full mip chain unless --no-mips.
    .e3f  "E3F1", u16 lineHeight, u16 baseline, u16 glyphCount, u16 flags (1 = pixel font),
          glyphCount x {u16 code, x, y, w, h; i16 xoff, yoff; u16 advance}, u32 ddsBytes, .dds atlas (A8R8G8B8, white
          with coverage in alpha). xoff/yoff place the glyph relative to the pen at the top of the line.
    .e3m  "E3M1", u32 vertexCount, indexCount, partCount, flags (1 = 32-bit indices), float boundsMin[3],
          boundsMax[3], sphere center[3], radius; partCount x {u32 firstIndex, indexCount; float color[4]; u32 flags
          (1 = alpha test); char texture[64] (relative to the model's folder, "" = none)}; vertexCount x {float
          position[3], normal[3], uv[2]}; indices (u16, or u32 with flag 1).
Models are converted from right-handed Y-up (Blender's OBJ/glTF export) to Engine360's left-handed Y-up by negating Z
(and reversing the winding so front faces stay clockwise, the D3D default); --no-flip keeps coordinates as they are.
Requires Python 3.8+ with Pillow and NumPy (pip install pillow numpy).
(Made by Claude Opus 5.5, 2026-11-29.)
"""
import argparse
import base64
import io
import json
import math
import os
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

TOOL_MTIME = os.path.getmtime(__file__)
IMAGE_EXT = {".png", ".jpg", ".jpeg", ".tga", ".bmp"}
FONT_EXT = {".ttf", ".otf"}
MODEL_EXT = {".obj", ".gltf", ".glb"}
UNCOMPRESSED_FOLDERS = {"ui", "sprites", "fonts"}


# ----------------------------------------------------------------------------------------------------------- textures

def _rgb565(c):
    """c: (..., 3) uint8 -> (..., ) uint16 565 and the colour it decodes to (float)."""
    r = (c[..., 0].astype(np.uint32) * 31 + 127) // 255
    g = (c[..., 1].astype(np.uint32) * 63 + 127) // 255
    b = (c[..., 2].astype(np.uint32) * 31 + 127) // 255
    packed = (r << 11 | g << 5 | b).astype(np.uint16)
    decoded = np.stack([(r << 3 | r >> 2), (g << 2 | g >> 4), (b << 3 | b >> 2)], -1).astype(np.float32)
    return packed, decoded


def _blocks(rgba):
    """(h, w, 4) uint8 -> (by, bx, 16, 4), edge-padded to multiples of 4."""
    h, w = rgba.shape[:2]
    ph, pw = (-h) % 4, (-w) % 4
    if ph or pw:
        rgba = np.pad(rgba, ((0, ph), (0, pw), (0, 0)), mode="edge")
    H, W = rgba.shape[:2]
    return rgba.reshape(H // 4, 4, W // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(H // 4, W // 4, 16, 4)


def _color_block(px):
    """px: (N, 16, 4) uint8 -> (N, 8) bytes of DXT colour blocks (4-colour mode). Bounding-box endpoints along the
    principal axis, inset a little, then the nearest of the 4 palette colours per texel."""
    rgb = px[..., :3].astype(np.float32)
    mean = rgb.mean(1, keepdims=True)
    centered = rgb - mean
    cov = np.einsum("nki,nkj->nij", centered, centered)
    axis = np.ones((px.shape[0], 3), np.float32)
    for _ in range(8):  # power iteration for the principal axis
        axis = np.einsum("nij,nj->ni", cov, axis)
        axis /= np.maximum(np.linalg.norm(axis, axis=1, keepdims=True), 1e-6)
    proj = np.einsum("nki,ni->nk", centered, axis)
    lo, hi = proj.min(1), proj.max(1)
    inset = (hi - lo) / 32.0
    c0 = np.clip(mean[:, 0] + axis * (hi - inset)[:, None], 0, 255).round().astype(np.uint8)
    c1 = np.clip(mean[:, 0] + axis * (lo + inset)[:, None], 0, 255).round().astype(np.uint8)
    p0, d0 = _rgb565(c0)
    p1, d1 = _rgb565(c1)
    swap = p0 < p1  # 4-colour mode needs color0 > color1
    p0, p1 = np.where(swap, p1, p0), np.where(swap, p0, p1)
    d0, d1 = np.where(swap[:, None], d1, d0), np.where(swap[:, None], d0, d1)
    palette = np.stack([d0, d1, (2 * d0 + d1) / 3, (d0 + 2 * d1) / 3], 1)  # (N, 4, 3)
    dist = ((rgb[:, :, None, :] - palette[:, None, :, :]) ** 2).sum(-1)  # (N, 16, 4)
    idx = dist.argmin(-1).astype(np.uint32)
    idx[p0 == p1] = 0  # equal endpoints: 3-colour mode; index 0 is color0
    bits = (idx << (2 * np.arange(16, dtype=np.uint32))).sum(1).astype(np.uint32)
    out = np.zeros((px.shape[0], 8), np.uint8)
    out[:, 0:2] = p0.astype("<u2").view(np.uint8).reshape(-1, 2)
    out[:, 2:4] = p1.astype("<u2").view(np.uint8).reshape(-1, 2)
    out[:, 4:8] = bits.astype("<u4").view(np.uint8).reshape(-1, 4)
    return out


def _alpha_block(px):
    """px: (N, 16, 4) -> (N, 8) DXT5 alpha blocks (8-value mode: alpha0 > alpha1)."""
    a = px[..., 3].astype(np.int32)
    a0, a1 = a.max(1), a.min(1)
    flat = a0 == a1
    a0 = np.where(flat, np.minimum(a0 + 1, 255), a0)
    a1 = np.where(flat & (a0 == a1), a1 - 1, a1)  # a == 255 everywhere: 255/254
    a0f, a1f = a0[:, None].astype(np.float32), a1[:, None].astype(np.float32)
    palette = np.concatenate([a0f, a1f] + [((7 - i) * a0f + i * a1f) / 7 for i in range(1, 7)], 1)  # (N, 8)
    idx = np.abs(a[:, :, None] - palette[:, None, :]).argmin(-1).astype(np.uint64)
    bits = (idx << (3 * np.arange(16, dtype=np.uint64))).sum(1).astype(np.uint64)
    out = np.zeros((px.shape[0], 8), np.uint8)
    out[:, 0] = a0.astype(np.uint8)
    out[:, 1] = a1.astype(np.uint8)
    for k in range(6):
        out[:, 2 + k] = ((bits >> np.uint64(8 * k)) & np.uint64(255)).astype(np.uint8)
    return out


def encode_dxt(rgba, fmt):
    blocks = _blocks(rgba)
    by, bx = blocks.shape[:2]
    flat = blocks.reshape(-1, 16, 4)
    color = _color_block(flat)
    if fmt == "dxt1":  # opaque (alpha is dropped; auto picks DXT5 for images with alpha)
        return color.reshape(by, bx, 8).tobytes()
    return np.concatenate([_alpha_block(flat), color], 1).reshape(by, bx, 16).tobytes()


def mip_chain(img, mips):
    levels = [img]
    while mips and (levels[-1].width > 1 or levels[-1].height > 1):
        w, h = max(1, levels[-1].width // 2), max(1, levels[-1].height // 2)
        levels.append(levels[-1].resize((w, h), Image.BOX))
    return levels


def dds_bytes(img, fmt="auto", mips=True):
    """PIL image -> .dds bytes (fmt: auto, dxt1, dxt5, argb)."""
    img = img.convert("RGBA")
    if fmt == "auto":
        fmt = "dxt5" if img.getextrema()[3][0] < 255 else "dxt1"
    levels = mip_chain(img, mips)
    w, h = img.size
    body = bytearray()
    for level in levels:
        a = np.asarray(level, np.uint8)
        if fmt == "argb":
            body += a[..., [2, 1, 0, 3]].tobytes()  # B G R A bytes = little-endian 0xAARRGGBB
        else:
            body += encode_dxt(a, fmt)
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | (0x20000 if len(levels) > 1 else 0)  # CAPS HEIGHT WIDTH PIXELFORMAT [MIPMAPCOUNT]
    if fmt == "argb":
        flags |= 0x8  # PITCH
        pitch = w * 4
        pf = struct.pack("<II4sIIIII", 32, 0x41, b"\0\0\0\0", 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    else:
        flags |= 0x80000  # LINEARSIZE
        pitch = max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * (8 if fmt == "dxt1" else 16)
        pf = struct.pack("<II4sIIIII", 32, 0x4, fmt.upper().encode(), 0, 0, 0, 0, 0)
    caps = 0x1000 | (0x400008 if len(levels) > 1 else 0)  # TEXTURE [COMPLEX MIPMAP]
    header = struct.pack("<4sIIIIIII44x", b"DDS ", 124, flags, h, w, pitch, 0, len(levels)) + pf + struct.pack("<IIII4x", caps, 0, 0, 0)
    assert len(header) == 128
    return bytes(header) + bytes(body), fmt


def convert_texture(src, dst, fmt="auto", mips=True):
    data, used = dds_bytes(Image.open(src), fmt, mips)
    Path(dst).parent.mkdir(parents=True, exist_ok=True)
    Path(dst).write_bytes(data)
    return used


# -------------------------------------------------------------------------------------------------------------- fonts

def make_font(src, dst, size=32, pixel=False, first=32, last=126, extra=range(160, 256)):
    font = ImageFont.truetype(str(src), size)
    ascent, descent = font.getmetrics()
    codes = [c for c in list(range(first, last + 1)) + list(extra) if c == 32 or font.getmask(chr(c)).getbbox()]
    if 63 not in codes:
        codes.append(63)
    glyphs, pad, atlas_w = [], 2, 512
    x = y = row_h = 0
    for c in codes:
        l, t, r, b = font.getbbox(chr(c), anchor="la")
        w, h = max(0, r - l), max(0, b - t)
        if x + w + pad > atlas_w:
            x, y, row_h = 0, y + row_h + pad, 0
        glyphs.append([c, x, y, w, h, l, t, int(round(font.getlength(chr(c))))])
        x += w + pad
        row_h = max(row_h, h)
    atlas_h = 1
    while atlas_h < y + row_h + pad:
        atlas_h *= 2
    cover = Image.new("L", (atlas_w, atlas_h), 0)
    draw = ImageDraw.Draw(cover)
    if pixel:
        draw.fontmode = "1"
    for c, gx, gy, w, h, l, t, _ in glyphs:
        if w and h:
            draw.text((gx - l, gy - t), chr(c), font=font, fill=255, anchor="la")
    rgba = Image.merge("RGBA", (Image.new("L", cover.size, 255),) * 3 + (cover,))
    dds, _ = dds_bytes(rgba, "argb", mips=False)
    out = bytearray(b"E3F1" + struct.pack("<HHHH", ascent + descent, ascent, len(glyphs), 1 if pixel else 0))
    for c, gx, gy, w, h, l, t, adv in glyphs:
        out += struct.pack("<HHHHHhhH", c, gx, gy, w, h, l, t, adv)
    out += struct.pack("<I", len(dds)) + dds
    Path(dst).parent.mkdir(parents=True, exist_ok=True)
    Path(dst).write_bytes(out)
    return len(glyphs), atlas_w, atlas_h


# ------------------------------------------------------------------------------------------------------------- models

class Mesh:
    """Triangles grouped by material, before deduplication."""

    def __init__(self):
        self.positions, self.normals, self.uvs = [], [], []  # per corner (3 per triangle), lists of tuples or None
        self.materials = []  # per triangle: material index
        self.material_list = []  # dicts: name, color(4), texture (Path, bytes or None), alpha_test


def _smooth_normals(positions, crease_degrees=60.0):
    """positions: (T*3, 3) -> per-corner normals: area-weighted face normals averaged over the corners that share a
    position, but only across faces within crease_degrees of each other (hard edges stay hard)."""
    p = np.asarray(positions, np.float64).reshape(-1, 3, 3)
    face = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])  # length = 2 x area
    unit = face / np.maximum(np.linalg.norm(face, axis=1, keepdims=True), 1e-12)
    groups = {}
    for corner, key in enumerate(map(tuple, np.asarray(positions, np.float64).round(6))):
        groups.setdefault(key, []).append(corner)
    limit = math.cos(math.radians(crease_degrees))
    out = np.zeros((len(positions), 3))
    for corners in groups.values():
        tris = np.array(corners) // 3
        similar = unit[tris] @ unit[tris].T >= limit  # (k, k)
        out[corners] = similar.astype(np.float64) @ face[tris]
    out /= np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-12)
    return out


def load_obj(path):
    path = Path(path)
    v, vt, vn = [], [], []
    mesh = Mesh()
    materials = {}
    current = None

    def material_index(name):
        if name not in materials:
            materials[name] = len(mesh.material_list)
            mesh.material_list.append({"name": name, "color": [1, 1, 1, 1], "texture": None, "alpha_test": False})
        return materials[name]

    def read_mtl(file):
        if not file.exists():
            print(f"  warning: {file.name} not found", file=sys.stderr)
            return
        m = None
        for line in file.read_text(errors="replace").splitlines():
            parts = line.strip().split()
            if not parts:
                continue
            if parts[0] == "newmtl":
                m = mesh.material_list[material_index(" ".join(parts[1:]))]
            elif m is None:
                continue
            elif parts[0] == "Kd":
                m["color"][:3] = [float(x) for x in parts[1:4]]
            elif parts[0] == "d":
                m["color"][3] = float(parts[1])
            elif parts[0] == "Tr":
                m["color"][3] = 1 - float(parts[1])
            elif parts[0] == "map_Kd":
                m["texture"] = (file.parent / parts[-1]).resolve()
            elif parts[0] == "map_d":
                m["alpha_test"] = True

    for line in path.read_text(errors="replace").splitlines():
        parts = line.strip().split()
        if not parts or parts[0].startswith("#"):
            continue
        tag = parts[0]
        if tag == "v":
            v.append(tuple(float(x) for x in parts[1:4]))
        elif tag == "vt":
            vt.append((float(parts[1]), 1.0 - float(parts[2]) if len(parts) > 2 else 1.0))  # OBJ v points up
        elif tag == "vn":
            vn.append(tuple(float(x) for x in parts[1:4]))
        elif tag == "mtllib":
            read_mtl(path.parent / " ".join(parts[1:]))
        elif tag == "usemtl":
            current = material_index(" ".join(parts[1:]))
        elif tag == "f":
            corners = []
            for ref in parts[1:]:
                ids = ref.split("/")
                def at(lst, i):
                    if i >= len(ids) or not ids[i]:
                        return None
                    k = int(ids[i])
                    return lst[k - 1 if k > 0 else len(lst) + k]
                corners.append((at(v, 0), at(vt, 1), at(vn, 2)))
            if current is None:
                current = material_index("default")
            for i in range(1, len(corners) - 1):  # fan
                for c in (corners[0], corners[i], corners[i + 1]):
                    mesh.positions.append(c[0])
                    mesh.uvs.append(c[1] or (0.0, 0.0))
                    mesh.normals.append(c[2])
                mesh.materials.append(current)
    return mesh


GLTF_TYPES = {5120: "b", 5121: "B", 5122: "h", 5123: "H", 5125: "I", 5126: "f"}
GLTF_COUNTS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def load_gltf(path):
    path = Path(path)
    raw = path.read_bytes()
    chunks = []
    if raw[:4] == b"glTF":
        at = 12
        while at < len(raw):
            length, kind = struct.unpack_from("<II", raw, at)
            chunks.append((kind, raw[at + 8:at + 8 + length]))
            at += 8 + length
        doc = json.loads(next(c for k, c in chunks if k == 0x4E4F534A))
        glb_bin = next((c for k, c in chunks if k == 0x004E4942), None)
    else:
        doc, glb_bin = json.loads(raw), None

    def uri_bytes(uri):
        if uri.startswith("data:"):
            return base64.b64decode(uri.split(",", 1)[1])
        return (path.parent / uri.replace("%20", " ")).read_bytes()

    buffers = [glb_bin if "uri" not in b else uri_bytes(b["uri"]) for b in doc.get("buffers", [])]

    def view_bytes(index):
        bv = doc["bufferViews"][index]
        start = bv.get("byteOffset", 0)
        return buffers[bv["buffer"]][start:start + bv["byteLength"]], bv.get("byteStride")

    def accessor(index):
        acc = doc["accessors"][index]
        if "sparse" in acc:
            raise SystemExit(f"{path.name}: sparse accessors are not supported")
        ctype, count, n = GLTF_TYPES[acc["componentType"]], acc["count"], GLTF_COUNTS[acc["type"]]
        data, stride = view_bytes(acc["bufferView"])
        size = struct.calcsize("<" + ctype)
        stride = stride or size * n
        base = acc.get("byteOffset", 0)
        arr = np.array([struct.unpack_from(f"<{n}{ctype}", data, base + i * stride) for i in range(count)], np.float64)
        if acc.get("normalized"):
            arr /= {"b": 127, "B": 255, "h": 32767, "H": 65535}[ctype]
        return arr

    def image_source(tex_index):
        tex = doc["textures"][tex_index]
        img = doc["images"][tex["source"]]
        if "uri" in img and not img["uri"].startswith("data:"):
            return (path.parent / img["uri"].replace("%20", " ")).resolve()
        data = uri_bytes(img["uri"]) if "uri" in img else view_bytes(img["bufferView"])[0]
        return bytes(data)

    mesh = Mesh()
    for i, m in enumerate(doc.get("materials", [])):
        pbr = m.get("pbrMetallicRoughness", {})
        tex = pbr.get("baseColorTexture")
        mesh.material_list.append({"name": m.get("name", f"material{i}"), "color": list(pbr.get("baseColorFactor", [1, 1, 1, 1])),
                                   "texture": image_source(tex["index"]) if tex else None,
                                   "alpha_test": m.get("alphaMode", "OPAQUE") in ("MASK", "BLEND")})
    default_material = None

    def node_matrix(node):
        if "matrix" in node:
            return np.array(node["matrix"], np.float64).reshape(4, 4)  # column-major -> rows are columns: M^T
        t = np.array(node.get("translation", [0, 0, 0]), np.float64)
        x, y, z, w = node.get("rotation", [0, 0, 0, 1])
        s = np.array(node.get("scale", [1, 1, 1]), np.float64)
        r = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)],
                      [2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)],
                      [2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)]])  # row-vector form
        m = np.eye(4)
        m[:3, :3] = r * s[:, None]
        m[3, :3] = t
        return m  # row-vector convention: p' = p @ m

    def visit(index, parent):
        nonlocal default_material
        node = doc["nodes"][index]
        world = node_matrix(node) @ parent
        if "mesh" in node:
            normal_m = np.linalg.inv(world[:3, :3]).T
            for prim in doc["meshes"][node["mesh"]]["primitives"]:
                if prim.get("mode", 4) != 4:
                    print(f"  warning: {path.name}: skipping a non-triangle primitive", file=sys.stderr)
                    continue
                attrs = prim["attributes"]
                pos = accessor(attrs["POSITION"])
                pos = np.c_[pos, np.ones(len(pos))] @ world
                nrm = accessor(attrs["NORMAL"]) @ normal_m if "NORMAL" in attrs else None
                uv = accessor(attrs["TEXCOORD_0"]) if "TEXCOORD_0" in attrs else np.zeros((len(pos), 2))
                idx = accessor(prim["indices"]).astype(np.int64).ravel() if "indices" in prim else np.arange(len(pos))
                mat = prim.get("material")
                if mat is None:
                    if default_material is None:
                        default_material = len(mesh.material_list)
                        mesh.material_list.append({"name": "default", "color": [1, 1, 1, 1], "texture": None, "alpha_test": False})
                    mat = default_material
                for k in range(0, len(idx) - 2, 3):
                    for c in idx[k:k + 3]:
                        mesh.positions.append(tuple(pos[c, :3]))
                        mesh.normals.append(tuple(nrm[c]) if nrm is not None else None)
                        mesh.uvs.append(tuple(uv[c]))
                    mesh.materials.append(mat)
        for child in node.get("children", []):
            visit(child, world)

    scene = doc.get("scenes", [{}])[doc.get("scene", 0)] if doc.get("scenes") else {"nodes": list(range(len(doc.get("nodes", []))))}
    for n in scene.get("nodes", []):
        visit(n, np.eye(4))
    return mesh


def convert_model(src, dst, scale=1.0, flip=True):
    src, dst = Path(src), Path(dst)
    mesh = load_obj(src) if src.suffix.lower() == ".obj" else load_gltf(src)
    if not mesh.materials:
        raise SystemExit(f"{src.name}: no triangles")
    pos = np.asarray(mesh.positions, np.float64) * scale
    if any(n is None for n in mesh.normals):
        smooth = _smooth_normals(pos)
        nrm = np.array([n if n is not None else smooth[i] for i, n in enumerate(mesh.normals)], np.float64)
    else:
        nrm = np.asarray(mesh.normals, np.float64)
    nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-12)
    uv = np.asarray(mesh.uvs, np.float64)
    if flip:
        pos[:, 2] *= -1
        nrm[:, 2] *= -1
        tri = np.arange(len(pos)).reshape(-1, 3)[:, [0, 2, 1]].ravel()  # mirror -> reverse the winding
        pos, nrm, uv = pos[tri], nrm[tri], uv[tri]
    verts = np.c_[pos, nrm, uv].astype(np.float32)

    # Textures: written as .dds beside the model; part names are relative to the model's folder.
    tex_names = {}
    for m in mesh.material_list:
        t = m["texture"]
        if t is None:
            m["file"] = ""
            continue
        key = str(t) if isinstance(t, Path) else hash(t)
        if key not in tex_names:
            stem = t.stem if isinstance(t, Path) else f"{dst.stem}_tex{len(tex_names)}"
            name = f"{stem}.dds"
            try:
                img = Image.open(t if isinstance(t, Path) else io.BytesIO(t))
                data, _ = dds_bytes(img, "auto", True)
                (dst.parent / name).parent.mkdir(parents=True, exist_ok=True)
                (dst.parent / name).write_bytes(data)
            except (OSError, ValueError) as e:
                print(f"  warning: {src.name}: texture {t if isinstance(t, Path) else 'embedded'}: {e}", file=sys.stderr)
                name = ""
            tex_names[key] = name
        m["file"] = tex_names[key]
        if len(m["file"]) > 63:
            raise SystemExit(f"{src.name}: texture name too long: {m['file']}")

    # Deduplicate vertices per material, build parts.
    tri_mat = np.asarray(mesh.materials)
    parts, indices, vertex_rows, vertex_map = [], [], [], {}
    for mat in sorted(set(tri_mat.tolist())):
        first = len(indices)
        corners = np.nonzero(np.repeat(tri_mat == mat, 3))[0]
        for c in corners:
            key = verts[c].tobytes()
            k = vertex_map.get(key)
            if k is None:
                k = vertex_map[key] = len(vertex_rows)
                vertex_rows.append(verts[c])
            indices.append(k)
        parts.append((first, len(indices) - first, mesh.material_list[mat]))
    vertices = np.array(vertex_rows, np.float32)
    lo, hi = vertices[:, :3].min(0), vertices[:, :3].max(0)
    center = (lo + hi) / 2
    radius = float(np.linalg.norm(vertices[:, :3] - center, axis=1).max())
    wide = len(vertices) > 65535
    out = bytearray(b"E3M1" + struct.pack("<IIII", len(vertices), len(indices), len(parts), 1 if wide else 0))
    out += struct.pack("<10f", *lo, *hi, *center, radius)
    for first, count, m in parts:
        out += struct.pack("<II4fI64s", first, count, *[float(c) for c in m["color"]], 1 if m["alpha_test"] else 0,
                           m["file"].encode())
    out += vertices.astype("<f4").tobytes()
    out += np.asarray(indices, "<u4" if wide else "<u2").tobytes()
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(out)
    return len(vertices), len(indices) // 3, len(parts), sorted(n for n in tex_names.values() if n)


# --------------------------------------------------------------------------------------------------------------- game

def texture_rule(rel):
    """(output relative path, format, mips) for an image under assets/."""
    parts = rel.name.split(".")
    fmt, mips = "auto", True
    if len(parts) > 2 and parts[-2].lower() in ("argb", "dxt1", "dxt5"):
        fmt = parts[-2].lower()
        parts = parts[:-2] + [parts[-1]]
    elif any(p.lower() in UNCOMPRESSED_FOLDERS for p in rel.parts[:-1]):
        fmt = "argb"
    if fmt == "argb":
        mips = False
    return rel.with_name(".".join(parts[:-1]) + ".dds"), fmt, mips


def font_rule(rel):
    stem = rel.name[: -len(rel.suffix)]
    pixel = stem.lower().endswith(".pixel")
    if pixel:
        stem = stem[: -len(".pixel")]
    size = 32
    if "@" in stem:
        stem, s = stem.rsplit("@", 1)
        size = int(s)
        stem = f"{stem}_{size}"
    return rel.with_name(stem + ".e3f"), size, pixel


def convert_game(game, out):
    game, out = Path(game), Path(out)
    src_root = game / "assets"
    out.mkdir(parents=True, exist_ok=True)
    produced, done, skipped = set(), 0, 0
    manifest_path = out / ".e360_assets.json"  # model -> the .dds files it wrote (dot file: not copied into data/)
    old_manifest = json.loads(manifest_path.read_text()) if manifest_path.exists() else {}
    manifest = {}
    for src in sorted(p for p in src_root.rglob("*") if p.is_file()):
        rel = src.relative_to(src_root)
        ext = src.suffix.lower()
        if ext in (".mtl", ".bin") or rel.name.startswith("."):
            continue  # read by the model converter
        if ext in IMAGE_EXT:
            dst_rel, fmt, mips = texture_rule(rel)
        elif ext in FONT_EXT:
            dst_rel, size, pixel = font_rule(rel)
        elif ext in MODEL_EXT:
            dst_rel = rel.with_suffix(".e3m")
        else:
            dst_rel = rel
        dst = out / dst_rel
        produced.add(dst.resolve())
        fresh = dst.exists() and dst.stat().st_mtime >= max(src.stat().st_mtime, TOOL_MTIME)
        if ext in MODEL_EXT:
            key = dst_rel.as_posix()
            if fresh and key in old_manifest:
                manifest[key] = old_manifest[key]
                for name in manifest[key]:
                    produced.add((dst.parent / name).resolve())
                skipped += 1
                continue
            nv, nt, nparts, textures = convert_model(src, dst)
            manifest[key] = textures
            for name in textures:
                produced.add((dst.parent / name).resolve())
            print(f"  model   {rel} -> {dst_rel}: {nv} vertices, {nt} triangles, {nparts} parts")
        elif fresh:
            skipped += 1
            continue
        elif ext in IMAGE_EXT:
            used = convert_texture(src, dst, fmt, mips)
            print(f"  texture {rel} -> {dst_rel} ({used}{', mips' if mips else ''})")
        elif ext in FONT_EXT:
            n, w, h = make_font(src, dst, size, pixel)
            print(f"  font    {rel} -> {dst_rel} ({size} px, {n} glyphs, atlas {w}x{h})")
        else:
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(src.read_bytes())
        done += 1
    manifest_path.write_text(json.dumps(manifest, indent=1))
    produced.add(manifest_path.resolve())
    for p in sorted(out.rglob("*"), reverse=True):  # remove outputs whose source is gone
        if p.is_file() and p.resolve() not in produced:
            p.unlink()
        elif p.is_dir() and not any(p.iterdir()):
            p.rmdir()
    print(f"assets: {done} converted, {skipped} up to date -> {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    t = sub.add_parser("texture")
    t.add_argument("src"), t.add_argument("dst")
    t.add_argument("--format", default="auto", choices=("auto", "dxt1", "dxt5", "argb"))
    t.add_argument("--no-mips", action="store_true")
    f = sub.add_parser("font")
    f.add_argument("src"), f.add_argument("dst")
    f.add_argument("--size", type=int, default=32)
    f.add_argument("--pixel", action="store_true")
    m = sub.add_parser("model")
    m.add_argument("src"), m.add_argument("dst")
    m.add_argument("--scale", type=float, default=1.0)
    m.add_argument("--no-flip", action="store_true")
    g = sub.add_parser("game")
    g.add_argument("game"), g.add_argument("out")
    a = ap.parse_args()
    if a.cmd == "texture":
        print("texture:", convert_texture(a.src, a.dst, a.format, not a.no_mips))
    elif a.cmd == "font":
        print("font: %d glyphs, atlas %dx%d" % make_font(a.src, a.dst, a.size, a.pixel))
    elif a.cmd == "model":
        print("model: %d vertices, %d triangles, %d parts, textures %s" % convert_model(a.src, a.dst, a.scale, not a.no_flip))
    else:
        convert_game(a.game, a.out)


if __name__ == "__main__":
    main()
