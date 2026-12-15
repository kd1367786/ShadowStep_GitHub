# -*- coding: utf-8 -*-
"""
宇宙の空に浮かぶ天体（輪のある巨星・輪・衛星・遠くの小さな惑星・小惑星）の glTF を作る。

以前は Skybox_PS.hlsl の中で球を解析的に描いていたが、形と模様を glTF（メッシュ + テクスチャ）へ移した。
描くのは StandardShader::DrawSkyBodies（StandardShader_SkyBodies.cpp / Skybox/SkyBody_*.hlsl）。
銀河・流れ星・彗星・明るい星は従来どおり Skybox_PS.hlsl のまま。

  Planet_{0,1,2}.gltf     巨星（半径 1 の球）。縞模様と嵐の渦をテクスチャへ焼く。Y が自転軸。
  Ring_{0,1,2}.gltf       輪（XZ 平面の円環。半径は巨星の半径 = 1 を基準に inner..outer）。
                          テクスチャの u が内側→外側、alpha が塵の濃さ。
  Moon_{0,1,2}.gltf       衛星（半径 1。クレーターで少しでこぼこ）。
  FarPlanet_{0,1,2}.gltf  遠くの小さな惑星（半径 1）。
  Asteroid_{0,1,2}.gltf   小惑星（半径およそ 1 のいびつな岩）。

{0,1,2} はワールドごとの配色（StandardShader_SkyBodies.cpp の kSkyBodyVariants と並びを合わせる）。
輪の内径・外径を変えたら、C++ 側の ringInner / ringOuter も同じ値にすること（輪の影の計算に使う）。

実行: python make_space_bodies.py   （numpy と Pillow が必要）
"""
import json
import math
import os
import struct

import numpy as np
from PIL import Image

OUT = os.path.dirname(os.path.abspath(__file__))

# ---------------------------------------------------------------- 配色（リニア）
VARIANTS = [
    {   # World1: 琥珀の巨星。薄紫がかった白い輪。
        "band0": (0.98, 0.86, 0.66), "band1": (0.88, 0.55, 0.30), "band2": (0.50, 0.25, 0.16),
        "storm": (1.00, 0.42, 0.24),
        "ringColor": (0.94, 0.86, 0.98), "ringInner": 1.35, "ringOuter": 2.35,
        "moonColor": (0.78, 0.78, 0.88), "farColor": (0.42, 0.86, 0.96),
        "seed": 3.7,
    },
    {   # World2: 青い氷の巨星。細く明るい輪。
        "band0": (0.78, 0.95, 1.00), "band1": (0.40, 0.74, 0.90), "band2": (0.16, 0.36, 0.66),
        "storm": (0.95, 1.00, 1.00),
        "ringColor": (0.86, 0.95, 1.00), "ringInner": 1.55, "ringOuter": 2.15,
        "moonColor": (0.86, 0.62, 0.50), "farColor": (1.00, 0.66, 0.36),
        "seed": 14.7,
    },
    {   # World3: 紫の嵐の巨星。金の太い輪。
        "band0": (0.92, 0.70, 0.98), "band1": (0.58, 0.32, 0.80), "band2": (0.26, 0.10, 0.44),
        "storm": (1.00, 0.56, 0.66),
        "ringColor": (1.00, 0.84, 0.54), "ringInner": 1.30, "ringOuter": 2.45,
        "moonColor": (0.70, 0.86, 0.92), "farColor": (0.55, 0.95, 0.80),
        "seed": 25.7,
    },
]

# ---------------------------------------------------------------- ノイズ


def _hash3(ix, iy, iz):
    h = (ix * 73856093) ^ (iy * 19349663) ^ (iz * 83492791)
    h = (h ^ (h >> 13)) * 1274126177
    h = h ^ (h >> 16)
    return (h & 0xFFFFFF).astype(np.float64) / float(0xFFFFFF)


def noise3(p):
    """値ノイズ（0..1）。p: (..., 3)"""
    f = np.floor(p)
    t = p - f
    t = t * t * (3.0 - 2.0 * t)
    i = f.astype(np.int64)
    out = 0.0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = ((t[..., 0] if dx else 1.0 - t[..., 0])
                     * (t[..., 1] if dy else 1.0 - t[..., 1])
                     * (t[..., 2] if dz else 1.0 - t[..., 2]))
                out = out + w * _hash3(i[..., 0] + dx, i[..., 1] + dy, i[..., 2] + dz)
    return out


def fbm3(p, octaves=5):
    s, a, norm = 0.0, 0.5, 0.0
    for _ in range(octaves):
        s = s + a * noise3(p)
        norm += a
        p = p * 2.03 + 17.1
        a *= 0.5
    return s / norm


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def lerp(a, b, t):
    return a + (b - a) * t


def to_srgb8(lin):
    lin = np.clip(lin, 0.0, 1.0)
    s = np.where(lin <= 0.0031308, lin * 12.92, 1.055 * np.power(lin, 1.0 / 2.4) - 0.055)
    return np.clip(np.round(s * 255.0), 0, 255).astype(np.uint8)


def save_rgb(path, lin):
    Image.fromarray(to_srgb8(lin), "RGB").save(path)


def save_rgba(path, lin_rgb, alpha):
    rgb = to_srgb8(lin_rgb)
    a = np.clip(np.round(alpha * 255.0), 0, 255).astype(np.uint8)[..., None]
    Image.fromarray(np.concatenate([rgb, a], axis=-1), "RGBA").save(path)


def equirect_dirs(w, h):
    """テクスチャの画素ごとの球面の向き（UV 球の u=経度, v=緯度 と同じ割り付け）"""
    u = (np.arange(w) + 0.5) / w
    v = (np.arange(h) + 0.5) / h
    uu, vv = np.meshgrid(u, v)
    lon = uu * 2.0 * math.pi
    lat = (0.5 - vv) * math.pi
    return np.stack([np.cos(lat) * np.cos(lon), np.sin(lat), np.cos(lat) * np.sin(lon)], axis=-1)


# ---------------------------------------------------------------- メッシュ


def uv_sphere(seg_lon, seg_lat):
    pos, nrm, uv, idx = [], [], [], []
    for j in range(seg_lat + 1):
        v = j / seg_lat
        lat = (0.5 - v) * math.pi
        for i in range(seg_lon + 1):
            u = i / seg_lon
            lon = u * 2.0 * math.pi
            d = (math.cos(lat) * math.cos(lon), math.sin(lat), math.cos(lat) * math.sin(lon))
            pos.append(d)
            nrm.append(d)
            uv.append((u, v))
    row = seg_lon + 1
    for j in range(seg_lat):
        for i in range(seg_lon):
            a = j * row + i
            b = a + row
            # 外から見て反時計回り（glTF の表面）
            idx += [a, a + 1, b, a + 1, b + 1, b]
    return np.array(pos, np.float32), np.array(nrm, np.float32), np.array(uv, np.float32), np.array(idx, np.uint32)


def icosphere(level):
    t = (1.0 + 5.0 ** 0.5) / 2.0
    verts = [(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t), (0, 1, -t),
             (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)]
    verts = [np.array(v, np.float64) / np.linalg.norm(v) for v in verts]
    faces = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6),
             (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
             (8, 6, 7), (9, 8, 1)]
    for _ in range(level):
        cache = {}

        def mid(a, b):
            key = (min(a, b), max(a, b))
            if key not in cache:
                m = verts[a] + verts[b]
                verts.append(m / np.linalg.norm(m))
                cache[key] = len(verts) - 1
            return cache[key]
        nf = []
        for a, b, c in faces:
            ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
            nf += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
        faces = nf
    return np.array(verts, np.float64), np.array(faces, np.uint32)


def fix_winding(pos, faces):
    """面の向きを外向き（反時計回り = glTF の表）にそろえる"""
    a, b, c = pos[faces[:, 0]], pos[faces[:, 1]], pos[faces[:, 2]]
    n = np.cross(b - a, c - a)
    center = (a + b + c) / 3.0
    flip = np.einsum("ij,ij->i", n, center) < 0.0
    faces = faces.copy()
    faces[flip] = faces[flip][:, [0, 2, 1]]
    return faces


def vertex_normals(pos, faces):
    n = np.zeros_like(pos)
    a, b, c = pos[faces[:, 0]], pos[faces[:, 1]], pos[faces[:, 2]]
    fn = np.cross(b - a, c - a)
    for k in range(3):
        np.add.at(n, faces[:, k], fn)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    return n


def sphere_uv_from_dir(d):
    lon = np.arctan2(d[:, 2], d[:, 0])
    lon = np.where(lon < 0.0, lon + 2.0 * math.pi, lon)
    lat = np.arcsin(np.clip(d[:, 1], -1.0, 1.0))
    return np.stack([lon / (2.0 * math.pi), 0.5 - lat / math.pi], axis=-1)


def split_seam(pos, nrm, uv, faces):
    """経度 0/1 の継ぎ目をまたぐ三角形の頂点を複製し、u が飛ばないようにする"""
    pos, nrm, uv = list(pos), list(nrm), [list(t) for t in uv]
    out = []
    dup = {}
    for f in faces:
        us = [uv[i][0] for i in f]
        if max(us) - min(us) > 0.5:
            nf = []
            for i in f:
                if uv[i][0] < 0.5:
                    if i not in dup:
                        pos.append(pos[i])
                        nrm.append(nrm[i])
                        uv.append([uv[i][0] + 1.0, uv[i][1]])
                        dup[i] = len(pos) - 1
                    nf.append(dup[i])
                else:
                    nf.append(i)
            out.append(nf)
        else:
            out.append(list(f))
    return (np.array(pos, np.float32), np.array(nrm, np.float32), np.array(uv, np.float32),
            np.array(out, np.uint32).reshape(-1))


def annulus(inner, outer, seg, rings=4):
    pos, nrm, uv, idx = [], [], [], []
    for r in range(rings + 1):
        t = r / rings
        rad = lerp(inner, outer, t)
        for i in range(seg + 1):
            a = i / seg * 2.0 * math.pi
            pos.append((math.cos(a) * rad, 0.0, math.sin(a) * rad))
            nrm.append((0.0, 1.0, 0.0))
            # u = 内側→外側。端の画素を拾わないよう少し内へ。
            uv.append((lerp(0.002, 0.998, t), i / seg))
    row = seg + 1
    for r in range(rings):
        for i in range(seg):
            a = r * row + i
            b = a + row
            idx += [a, b, a + 1, a + 1, b, b + 1]
    return np.array(pos, np.float32), np.array(nrm, np.float32), np.array(uv, np.float32), np.array(idx, np.uint32)


# ---------------------------------------------------------------- glTF 書き出し


def write_gltf(name, pos, nrm, uv, idx, texture, material_extra=None):
    pos = np.ascontiguousarray(pos, np.float32)
    nrm = np.ascontiguousarray(nrm, np.float32)
    uv = np.ascontiguousarray(uv, np.float32)
    idx = np.ascontiguousarray(idx, np.uint32)
    blobs = [pos.tobytes(), nrm.tobytes(), uv.tobytes(), idx.tobytes()]
    offsets, data = [], b""
    for b in blobs:
        offsets.append(len(data))
        data += b
        data += b"\0" * ((4 - len(data) % 4) % 4)
    with open(os.path.join(OUT, name + ".bin"), "wb") as f:
        f.write(data)

    material = {
        "name": name,
        "pbrMetallicRoughness": {
            "baseColorFactor": [1.0, 1.0, 1.0, 1.0],
            "baseColorTexture": {"index": 0},
            "metallicFactor": 0.0,
            "roughnessFactor": 0.9,
        },
    }
    if material_extra:
        material.update(material_extra)
    gltf = {
        "asset": {"version": "2.0", "generator": "make_space_bodies.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": name, "mesh": 0}],
        "meshes": [{"name": name, "primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2},
            "indices": 3, "material": 0}]}],
        "materials": [material],
        "textures": [{"source": 0, "sampler": 0}],
        "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 33071}],
        "images": [{"uri": texture}],
        "buffers": [{"uri": name + ".bin", "byteLength": len(data)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": offsets[0], "byteLength": len(blobs[0]), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[1], "byteLength": len(blobs[1]), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[2], "byteLength": len(blobs[2]), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[3], "byteLength": len(blobs[3]), "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(pos), "type": "VEC3",
             "min": pos.min(axis=0).tolist(), "max": pos.max(axis=0).tolist()},
            {"bufferView": 1, "componentType": 5126, "count": len(nrm), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": len(uv), "type": "VEC2"},
            {"bufferView": 3, "componentType": 5125, "count": len(idx), "type": "SCALAR"},
        ],
    }
    with open(os.path.join(OUT, name + ".gltf"), "w", encoding="utf-8") as f:
        json.dump(gltf, f, indent=1)
    print("wrote", name, len(pos), "verts", len(idx) // 3, "tris")


# ---------------------------------------------------------------- テクスチャ


def gas_giant_texture(cfg, w=1024, h=512):
    d = equirect_dirs(w, h)
    seed = cfg["seed"]
    lat = d[..., 1]
    warp = fbm3(d * 2.6 + seed)
    bands = lat * 8.5 + (warp - 0.5) * 1.7
    b0 = 0.5 + 0.5 * np.sin(bands * 3.1)
    b1 = 0.5 + 0.5 * np.sin(bands * 7.7 + 1.3)
    c0, c1, c2 = (np.array(cfg[k]) for k in ("band0", "band1", "band2"))
    col = lerp(c1, c0, b0[..., None])
    col = lerp(col, c2, (b1 * 0.38)[..., None])
    # 帯に沿って流れる細い筋
    streak = fbm3(np.stack([d[..., 0] * 5.0, lat * 34.0, d[..., 2] * 5.0], axis=-1) + seed * 1.7)
    col = col * lerp(0.82, 1.14, streak)[..., None]
    # 極は暗く沈める
    col = lerp(col, c2 * 0.75, smoothstep(0.70, 0.97, np.abs(lat))[..., None])
    # 大きな嵐の渦
    sc = np.array([0.78, -0.30, 0.55])
    sc = sc / np.linalg.norm(sc)
    q = (d - sc) * np.array([1.0, 2.3, 1.0])
    r = np.linalg.norm(q, axis=-1)
    swirl = np.sin(np.arctan2(q[..., 2], q[..., 0]) * 2.0 + r * 40.0) * 0.5 + 0.5
    mask = smoothstep(0.24, 0.08, r)
    storm = lerp(np.array(cfg["storm"]), c0, (swirl * 0.45)[..., None])
    col = lerp(col, storm, (mask * 0.85)[..., None])
    col = col + c0 * (smoothstep(0.30, 0.24, r) * smoothstep(0.17, 0.24, r) * 0.25)[..., None]
    # 小さな白い斑点の嵐をいくつか
    for k, (cx, cy, cz, s) in enumerate([(-0.6, 0.35, 0.7, 0.07), (0.2, -0.55, -0.8, 0.05), (-0.9, -0.1, -0.3, 0.06)]):
        cc = np.array([cx, cy, cz])
        cc = cc / np.linalg.norm(cc)
        rr = np.linalg.norm((d - cc) * np.array([1.0, 2.0, 1.0]), axis=-1)
        col = lerp(col, c0 * 1.05, (smoothstep(s, s * 0.35, rr) * 0.75)[..., None])
    return np.clip(col, 0.0, 1.0)


def ring_texture(cfg, w=1024, h=4):
    u = (np.arange(w) + 0.5) / w
    inner, outer = cfg["ringInner"], cfg["ringOuter"]
    r = lerp(inner, outer, u)
    pts = lambda a, b, c: np.stack([a, np.full_like(a, b), np.full_like(a, c)], axis=-1)
    edge = smoothstep(0.0, 0.05, u) * (1.0 - smoothstep(0.93, 1.0, u))
    coarse = noise3(pts(r * 26.0, 1.7, 4.1))
    fine = noise3(pts(r * 120.0, 7.3, 2.9))
    density = edge * (0.30 + 0.70 * coarse) * (0.70 + 0.30 * fine)
    density *= smoothstep(0.012, 0.035, np.abs(u - 0.66))      # 外側寄りの暗い隙間
    density *= lerp(0.45, 1.0, smoothstep(0.10, 0.28, u))       # 内側の薄い帯
    density = np.clip(density * 1.25, 0.0, 1.0)
    density[0] = density[-1] = 0.0
    tone = lerp(0.75, 1.1, noise3(pts(r * 9.0, 3.0, 8.0)))
    rgb = np.array(cfg["ringColor"])[None, :] * tone[:, None]
    rgb = np.repeat(rgb[None, :, :], h, axis=0)
    a = np.repeat(density[None, :], h, axis=0)
    return np.clip(rgb, 0.0, 1.0), a


def crater_field(d, count, seed, rmin, rmax):
    """球面上のクレーター。戻り値: 高さ（負=くぼみ）, 縁の明るさ"""
    rng = np.random.default_rng(seed)
    height = np.zeros(d.shape[:-1])
    rim = np.zeros(d.shape[:-1])
    for _ in range(count):
        c = rng.normal(size=3)
        c /= np.linalg.norm(c)
        rad = rmin * (rmax / rmin) ** (rng.random() ** 1.8)
        dist = np.arccos(np.clip(np.tensordot(d, c, axes=([-1], [0])), -1.0, 1.0)) / rad
        bowl = np.where(dist < 1.0, -(1.0 - dist * dist), 0.0)
        ring = np.exp(-((dist - 1.0) / 0.22) ** 2) * 0.35
        height += (bowl + ring) * rad
        rim += np.exp(-((dist - 1.0) / 0.15) ** 2) * (dist > 0.8)
    return height, np.clip(rim, 0.0, 1.0)


def moon_albedo(d, cfg, seed):
    craters = fbm3(d * 6.0 + 21.0 + seed)
    maria = smoothstep(0.45, 0.62, fbm3(d * 2.2 + 3.0 + seed))
    h, rim = crater_field(d, 70, int(seed * 10) + 1, 0.05, 0.32)
    base = np.array(cfg["moonColor"])
    shade = lerp(1.0, 0.62, maria) * lerp(0.80, 1.12, craters)
    shade = shade * (1.0 + np.clip(h, -0.2, 0.0) * 1.4) + rim * 0.12
    return np.clip(base * shade[..., None], 0.0, 1.0)


def far_planet_texture(cfg, seed, w=512, h=256):
    d = equirect_dirs(w, h)
    b = np.array([0.2, 1.0, 0.1])
    b = b / np.linalg.norm(b)
    lat = np.tensordot(d, b, axes=([-1], [0]))
    bands = 0.5 + 0.5 * np.sin(lat * 14.0 + fbm3(d * 3.0 + 5.0 + seed) * 3.0)
    col = np.array(cfg["farColor"]) * lerp(0.65, 1.10, bands)[..., None]
    return np.clip(col, 0.0, 1.0)


def asteroid_texture(seed, w=512, h=256):
    d = equirect_dirs(w, h)
    n = fbm3(d * 5.0 + seed)
    n2 = fbm3(d * 18.0 + seed * 2.0)
    _, rim = crater_field(d, 40, int(seed * 7) + 3, 0.08, 0.40)
    dark = np.array([0.16, 0.14, 0.13])
    light = np.array([0.42, 0.37, 0.33])
    rust = np.array([0.40, 0.26, 0.18])
    col = lerp(dark, light, (n * 0.8 + n2 * 0.4 - 0.1)[..., None])
    col = lerp(col, rust, smoothstep(0.55, 0.75, fbm3(d * 2.5 + seed * 3.0))[..., None] * 0.5)
    col = col + rim[..., None] * 0.05
    return np.clip(col, 0.0, 1.0)


# ---------------------------------------------------------------- 本体


def make_bumpy_sphere(level, displace_fn):
    verts, faces = icosphere(level)
    d = verts.copy()
    verts = d * displace_fn(d)[:, None]
    faces = fix_winding(verts, faces)
    nrm = vertex_normals(verts, faces)
    uv = sphere_uv_from_dir(d)
    return split_seam(verts, nrm, uv, faces)


def main():
    planet = uv_sphere(128, 64)
    far = uv_sphere(64, 32)
    for v, cfg in enumerate(VARIANTS):
        # 巨星
        save_rgb(os.path.join(OUT, f"Planet_{v}.png"), gas_giant_texture(cfg))
        write_gltf(f"Planet_{v}", *planet, f"Planet_{v}.png")

        # 輪
        rgb, a = ring_texture(cfg)
        save_rgba(os.path.join(OUT, f"Ring_{v}.png"), rgb, a)
        write_gltf(f"Ring_{v}", *annulus(cfg["ringInner"], cfg["ringOuter"], 256), f"Ring_{v}.png",
                   {"alphaMode": "BLEND", "doubleSided": True})

        # 衛星（クレーターの形も少しだけ起こす）
        mseed = 11.0 + v * 5.0

        def moon_disp(d, s=mseed):
            h, _ = crater_field(d, 70, int(s * 10) + 1, 0.05, 0.32)
            return 1.0 + h * 0.10 + (fbm3(d * 4.0 + s) - 0.5) * 0.03
        mp, mn, muv, mi = make_bumpy_sphere(5, moon_disp)
        tex_d = equirect_dirs(1024, 512)
        save_rgb(os.path.join(OUT, f"Moon_{v}.png"), moon_albedo(tex_d, cfg, mseed))
        write_gltf(f"Moon_{v}", mp, mn, muv, mi, f"Moon_{v}.png")

        # 遠くの小さな惑星
        save_rgb(os.path.join(OUT, f"FarPlanet_{v}.png"), far_planet_texture(cfg, v * 3.0))
        write_gltf(f"FarPlanet_{v}", *far, f"FarPlanet_{v}.png")

    # 小惑星（配色はワールド共通）。いびつに伸ばし、大きなくぼみをつける。
    shapes = [((1.35, 0.85, 0.95), 31.0), ((1.1, 1.0, 0.75), 47.0), ((1.55, 0.8, 0.8), 63.0)]
    for k, (stretch, seed) in enumerate(shapes):
        st = np.array(stretch)

        def ast_disp(d, s=seed, st=st):
            h, _ = crater_field(d, 26, int(s), 0.12, 0.55)
            lump = (fbm3(d * 1.6 + s) - 0.5) * 0.55 + (fbm3(d * 5.0 + s * 2.0) - 0.5) * 0.12
            r = 1.0 + lump + h * 0.35
            return r * np.linalg.norm(d * st, axis=1)
        ap, an, auv, ai = make_bumpy_sphere(4, ast_disp)
        # 最大半径を 1 にそろえる（C++ 側の半径 = 見かけの大きさ）
        scale = 1.0 / np.max(np.linalg.norm(ap, axis=1))
        ap = ap * scale
        save_rgb(os.path.join(OUT, f"Asteroid_{k}.png"), asteroid_texture(seed))
        write_gltf(f"Asteroid_{k}", ap, an, auv, ai, f"Asteroid_{k}.png")


if __name__ == "__main__":
    main()
