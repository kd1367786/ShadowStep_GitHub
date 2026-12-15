# -*- coding: utf-8 -*-
"""
チュートリアルの案内役「コウモリ」の Puppet2D データを作る。

    python make_navigator.py

同じフォルダへ、パーツの絵（*.png）とリグ（navigator.puppet.json）を書き出す。
座標はキャンバス単位（512x512、中心が原点、+Y が上）。絵は1単位 = TEX_SCALE ピクセルで描く。
パラメータ・変形のキー・揺れもの・表情・モーションも、ここでまとめて決めている。
"""
import json
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

OUT = os.path.dirname(os.path.abspath(__file__))
CANVAS = 512
TEX_SCALE = 2          # テクスチャの細かさ（1単位あたりのピクセル）
SS = 3                 # 描く時の拡大（縮めてなめらかにする）
K = TEX_SCALE * SS     # 描く時の 1単位あたりのピクセル
SIZE = CANVAS * K

INK = (28, 14, 52, 255)
INK_W = 6.0


def hexrgb(h, a=255):
    h = h.lstrip('#')
    return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16), a)


def P(x, y):
    return ((x + CANVAS / 2) * K, (CANVAS / 2 - y) * K)


def pts(seq):
    return [P(x, y) for (x, y) in seq]


def bbox(cx, cy, rx, ry):
    x0, y0 = P(cx - rx, cy + ry)
    x1, y1 = P(cx + rx, cy - ry)
    return [x0, y0, x1, y1]


def qbez(p0, p1, p2, n=24):
    out = []
    for i in range(n + 1):
        t = i / n
        a = (1 - t) ** 2
        b = 2 * (1 - t) * t
        c = t * t
        out.append((a * p0[0] + b * p1[0] + c * p2[0], a * p0[1] + b * p1[1] + c * p2[1]))
    return out


def cbez(p0, p1, p2, p3, n=28):
    out = []
    for i in range(n + 1):
        t = i / n
        a = (1 - t) ** 3
        b = 3 * (1 - t) ** 2 * t
        c = 3 * (1 - t) * t * t
        d = t ** 3
        out.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return out


def grid_units():
    ys, xs = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
    return xs / K - CANVAS / 2, CANVAS / 2 - ys / K


GX, GY = None, None


def units():
    global GX, GY
    if GX is None:
        GX, GY = grid_units()
    return GX, GY


def new_layer():
    return Image.new('RGBA', (SIZE, SIZE), (0, 0, 0, 0))


def mask_of(draw_fn):
    m = Image.new('L', (SIZE, SIZE), 0)
    draw_fn(ImageDraw.Draw(m))
    return m


def fill_mask(mask, rgba):
    layer = Image.new('RGBA', (SIZE, SIZE), rgba[:3] + (0,))
    a = np.asarray(mask, dtype=np.float32) * (rgba[3] / 255.0)
    arr = np.asarray(layer).copy()
    arr[..., 3] = a.astype(np.uint8)
    return Image.fromarray(arr, 'RGBA')


def shade_mask(mask, color_fn):
    """色を座標の関数で決めて、mask の形に塗る。color_fn(X, Y) -> (H, W, 3) 0..255"""
    X, Y = units()
    rgb = np.clip(color_fn(X, Y), 0, 255).astype(np.uint8)
    a = np.asarray(mask, dtype=np.uint8)
    return Image.fromarray(np.dstack([rgb, a]), 'RGBA')


def lerp_color(c0, c1, t):
    c0 = np.array(c0[:3], dtype=np.float32)
    c1 = np.array(c1[:3], dtype=np.float32)
    t = np.clip(t, 0, 1)[..., None]
    return c0 + (c1 - c0) * t


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def outline(img, poly_or_ellipse, width=INK_W, color=INK, closed=True):
    d = ImageDraw.Draw(img)
    w = max(1, int(round(width * K)))
    if poly_or_ellipse[0] == 'ellipse':
        d.ellipse(poly_or_ellipse[1], outline=color, width=w)
    else:
        seq = poly_or_ellipse[1]
        if closed:
            seq = seq + [seq[0]]
        d.line(seq, fill=color, width=w, joint='curve')
        r = w / 2
        for (x, y) in (seq if not closed else [seq[0]]):
            d.ellipse([x - r, y - r, x + r, y + r], fill=color)


def round_line(img, seq_units, width, color):
    d = ImageDraw.Draw(img)
    w = max(1, int(round(width * K)))
    seq = pts(seq_units)
    d.line(seq, fill=color, width=w, joint='curve')
    r = w / 2
    for (x, y) in (seq[0], seq[-1]):
        d.ellipse([x - r, y - r, x + r, y + r], fill=color)


def finish(img):
    """縮めて（乗算済みで平均）、透明部分へ色をにじませ、絵のある所だけ切り出す。"""
    arr = np.asarray(img, dtype=np.float32) / 255.0
    a = arr[..., 3:4]
    pm = np.concatenate([arr[..., :3] * a, a], axis=2)
    h = SIZE // SS
    pm = pm.reshape(h, SS, h, SS, 4).mean(axis=(1, 3))
    a = pm[..., 3:4]
    rgb = np.where(a > 1e-4, pm[..., :3] / np.maximum(a, 1e-4), 0.0)

    # にじませ: 透明な所へ周りの色を広げる（拡大縮小で縁が黒ずまないように）
    known = (a[..., 0] > 0.004)
    rgb = rgb.copy()
    for _ in range(10):
        acc = np.zeros_like(rgb)
        cnt = np.zeros(known.shape, dtype=np.float32)
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (1, 1), (-1, 1), (1, -1)):
            k2 = np.roll(np.roll(known, dy, 0), dx, 1)
            c2 = np.roll(np.roll(rgb, dy, 0), dx, 1)
            acc += c2 * k2[..., None]
            cnt += k2
        grow = (~known) & (cnt > 0)
        rgb[grow] = acc[grow] / cnt[grow][..., None]
        known = known | grow

    out = np.concatenate([rgb, a], axis=2)
    out8 = (np.clip(out, 0, 1) * 255 + 0.5).astype(np.uint8)
    alpha = out8[..., 3]
    ys, xs = np.nonzero(alpha > 0)
    if len(xs) == 0:
        raise RuntimeError('empty part')
    pad = 4
    x0, x1 = max(xs.min() - pad, 0), min(xs.max() + pad + 1, h)
    y0, y1 = max(ys.min() - pad, 0), min(ys.max() + pad + 1, h)
    crop = Image.fromarray(out8[y0:y1, x0:x1], 'RGBA')
    # テクスチャ座標 → キャンバス単位
    ux0 = x0 / TEX_SCALE - CANVAS / 2
    ux1 = x1 / TEX_SCALE - CANVAS / 2
    uy0 = CANVAS / 2 - y0 / TEX_SCALE
    uy1 = CANVAS / 2 - y1 / TEX_SCALE
    rect = [round((ux0 + ux1) / 2, 3), round((uy0 + uy1) / 2, 3), round(ux1 - ux0, 3), round(uy0 - uy1, 3)]
    return crop, rect


# ---------------------------------------------------------------------
# 色
# ---------------------------------------------------------------------
BODY_DARK = hexrgb('#34205f')
BODY_MID = hexrgb('#5a3b98')
BODY_LIGHT = hexrgb('#8a68cc')
BODY_RIM = hexrgb('#c39af0')
FACE = hexrgb('#7957ba')
BELLY_A = hexrgb('#b89ee9')
BELLY_B = hexrgb('#e2d5fa')
EAR_IN = hexrgb('#ef93c6')
WING_A = hexrgb('#2f1a57')
WING_B = hexrgb('#5b3a99')
WING_RIB = hexrgb('#8d6ad0')
IRIS_A = hexrgb('#fff0a6')
IRIS_B = hexrgb('#f5a83a')
IRIS_RING = hexrgb('#b5620f')
PUPIL = hexrgb('#22103c')
MOUTH_IN = hexrgb('#4a1238')
TONGUE = hexrgb('#ff7ea6')
CHEEK = hexrgb('#ff7fb6')
FOOT = hexrgb('#e9a1cb')
SWEAT = hexrgb('#9fe2ff')
BROW = hexrgb('#24123f')

BODY_C = (0.0, -6.0)
BODY_RX, BODY_RY = 128.0, 120.0
BODY_BOTTOM = BODY_C[1] - BODY_RY
EYE_L = (-44.0, 4.0)
EYE_R = (44.0, 4.0)


def toon_sphere(cx, cy, rx, ry, dark, mid, light, rim=None):
    def fn(X, Y):
        nx = (X - cx) / rx
        ny = (Y - cy) / ry
        nz = np.sqrt(np.clip(1 - nx * nx - ny * ny, 0, 1))
        L = np.array([-0.45, 0.62, 0.64])
        L = L / np.linalg.norm(L)
        lam = nx * L[0] + ny * L[1] + nz * L[2]
        t1 = smoothstep(-0.05, 0.08, lam)
        t2 = smoothstep(0.62, 0.72, lam)
        c = lerp_color(dark, mid, t1)
        c = c + (np.array(light[:3], np.float32) - c) * t2[..., None]
        if rim is not None:
            # 右下のふちに、跳ね返りの淡い光
            r = np.sqrt(nx * nx + ny * ny)
            side = np.clip((nx * 0.7 - ny * 0.7), 0, 1)
            rt = smoothstep(0.86, 0.97, r) * smoothstep(0.2, 0.6, side)
            c = c + (np.array(rim[:3], np.float32) - c) * (rt * 0.55)[..., None]
        return c
    return fn


# ---------------------------------------------------------------------
# パーツ
# ---------------------------------------------------------------------
def part_body():
    img = new_layer()
    m = mask_of(lambda d: d.ellipse(bbox(BODY_C[0], BODY_C[1], BODY_RX, BODY_RY), fill=255))
    img = Image.alpha_composite(img, shade_mask(m, toon_sphere(BODY_C[0], BODY_C[1], BODY_RX, BODY_RY, BODY_DARK, BODY_MID, BODY_LIGHT, BODY_RIM)))
    # 頭のてっぺんのつや
    gl = mask_of(lambda d: d.ellipse(bbox(-46, 70, 34, 16), fill=255))
    gl = gl.rotate(-24, center=P(-46, 70), resample=Image.BICUBIC).filter(ImageFilter.GaussianBlur(3 * K))
    img = Image.alpha_composite(img, fill_mask(gl, (255, 255, 255, 70)))
    outline(img, ('ellipse', bbox(BODY_C[0], BODY_C[1], BODY_RX, BODY_RY)), INK_W + 1)
    return img


def part_face_base():
    img = new_layer()
    m = mask_of(lambda d: d.ellipse(bbox(0, -16, 100, 76), fill=255)).filter(ImageFilter.GaussianBlur(5 * K))
    return Image.alpha_composite(img, fill_mask(m, FACE[:3] + (200,)))


def part_belly():
    img = new_layer()
    top = []
    n = 7
    for i in range(n + 1):
        x = -58 + 116 * i / n
        y = -70 + (6 if i % 2 else -4)
        top.append((x, y))
    shape = top + cbez((58, -72), (66, -102), (30, -122), (0, -124)) + cbez((0, -124), (-30, -122), (-66, -102), (-58, -72))
    m = mask_of(lambda d: d.polygon(pts(shape), fill=255))

    def fn(X, Y):
        t = np.clip(((Y + 70) / -54.0), 0, 1)
        return lerp_color(BELLY_B, BELLY_A, 1 - t * 0.6)
    img = Image.alpha_composite(img, shade_mask(m, fn))
    outline(img, ('poly', pts(shape)), 3.0, hexrgb('#7c5cbc'))
    return img


def ear_shape(sign):
    s = sign
    outer = qbez((s * -100, 66), (s * -152, 140), (s * -128, 214))
    inner = qbez((s * -128, 214), (s * -76, 168), (s * -36, 104))
    close = qbez((s * -36, 104), (s * -60, 70), (s * -100, 66), 10)
    return outer + inner[1:] + close[1:]


def part_ear(sign):
    img = new_layer()
    shape = ear_shape(sign)
    m = mask_of(lambda d: d.polygon(pts(shape), fill=255))
    img = Image.alpha_composite(img, shade_mask(m, toon_sphere(sign * -90, 120, 70, 110, BODY_DARK, BODY_MID, BODY_LIGHT)))
    # 内側
    cx, cy = sign * -84, 128
    inner = [(cx + (x - cx) * 0.58, cy + (y - cy) * 0.62 + 4) for (x, y) in shape]
    mi = mask_of(lambda d: d.polygon(pts(inner), fill=255))

    def fn(X, Y):
        return lerp_color(hexrgb('#c96aa6'), EAR_IN, np.clip((Y - 90) / 90.0, 0, 1))
    img = Image.alpha_composite(img, shade_mask(mi, fn))
    outline(img, ('poly', pts(shape)), INK_W)
    return img


def wing_shape(sign):
    s = sign
    top = cbez((s * -92, 42), (s * -130, 84), (s * -160, 104), (s * -180, 100))
    top2 = qbez((s * -180, 100), (s * -214, 96), (s * -240, 80))
    s1 = qbez((s * -240, 80), (s * -214, 40), (s * -218, -8), 14)
    s2 = qbez((s * -218, -8), (s * -186, 4), (s * -164, -40), 14)
    s3 = qbez((s * -164, -40), (s * -140, -18), (s * -104, -26), 14)
    back = qbez((s * -104, -26), (s * -84, 4), (s * -92, 42), 10)
    return top + top2[1:] + s1[1:] + s2[1:] + s3[1:] + back[1:]


def part_wing(sign):
    s = sign
    img = new_layer()
    shape = wing_shape(sign)
    m = mask_of(lambda d: d.polygon(pts(shape), fill=255))

    def fn(X, Y):
        d = np.sqrt((X - s * -176) ** 2 + (Y - 96) ** 2)
        return lerp_color(WING_B, WING_A, np.clip(d / 150.0, 0, 1))
    img = Image.alpha_composite(img, shade_mask(m, fn))
    wrist = (s * -178, 98)
    for tip in ((s * -218, -8), (s * -164, -40), (s * -240, 80)):
        round_line(img, qbez(wrist, ((wrist[0] + tip[0]) / 2 + s * 6, (wrist[1] + tip[1]) / 2 + 6), tip, 10), 3.4, WING_RIB)
    round_line(img, qbez((s * -100, 30), (s * -140, 80), wrist, 10), 4.0, WING_RIB)
    outline(img, ('poly', pts(shape)), INK_W)
    # 手首の小さなつめ
    claw = [(wrist[0] + s * 2, wrist[1] + 2), (wrist[0] + s * 10, wrist[1] + 16), (wrist[0] - s * 8, wrist[1] + 4)]
    d = ImageDraw.Draw(img)
    d.polygon(pts(claw), fill=hexrgb('#f3e9ff'))
    outline(img, ('poly', pts(claw)), 2.5)
    return img


def part_tuft():
    img = new_layer()
    shape = (qbez((-22, 104), (-30, 132), (-10, 152), 12) + qbez((-10, 152), (-4, 136), (4, 166), 12)[1:]
             + qbez((4, 166), (14, 140), (26, 150), 12)[1:] + qbez((26, 150), (28, 124), (20, 104), 12)[1:])
    m = mask_of(lambda d: d.polygon(pts(shape), fill=255))
    img = Image.alpha_composite(img, shade_mask(m, toon_sphere(0, 128, 40, 50, BODY_DARK, BODY_MID, BODY_LIGHT)))
    outline(img, ('poly', pts(shape)), INK_W - 1)
    return img


def part_feet():
    img = new_layer()
    for x in (-36, 36):
        e = bbox(x, BODY_BOTTOM + 4, 22, 14)
        m = mask_of(lambda d, e=e: d.ellipse(e, fill=255))
        img = Image.alpha_composite(img, shade_mask(m, toon_sphere(x, BODY_BOTTOM + 4, 22, 14, hexrgb('#b9719c'), FOOT, hexrgb('#ffd0e8'))))
        outline(img, ('ellipse', e), 5.0)
    return img


def part_eye_white(c):
    img = new_layer()
    e = bbox(c[0], c[1], 29, 35)
    m = mask_of(lambda d: d.ellipse(e, fill=255))

    def fn(X, Y):
        return lerp_color(hexrgb('#ffffff'), hexrgb('#d9ccf5'), np.clip((Y - (c[1] - 10)) / 40.0, 0, 1))
    img = Image.alpha_composite(img, shade_mask(m, fn))
    outline(img, ('ellipse', e), 5.0)
    # 上まぶたの線を太く
    d = ImageDraw.Draw(img)
    d.arc(e, start=200, end=340, fill=INK, width=int(9 * K))
    return img


def part_iris(c):
    img = new_layer()
    cx, cy = c[0], c[1] - 2
    e = bbox(cx, cy, 20, 21)
    m = mask_of(lambda d: d.ellipse(e, fill=255))

    def fn(X, Y):
        return lerp_color(IRIS_A, IRIS_B, np.clip((cy + 12 - Y) / 30.0, 0, 1))
    img = Image.alpha_composite(img, shade_mask(m, fn))
    d = ImageDraw.Draw(img)
    d.ellipse(e, outline=IRIS_RING, width=int(2.5 * K))
    d.ellipse(bbox(cx, cy - 1, 9, 12), fill=PUPIL)
    d.ellipse(bbox(cx - 7, cy + 8, 7.5, 7.5), fill=(255, 255, 255, 255))
    d.ellipse(bbox(cx + 7, cy - 8, 3.6, 3.6), fill=(255, 255, 255, 235))
    return img


def part_eye_closed(c):
    img = new_layer()
    d = ImageDraw.Draw(img)
    d.arc(bbox(c[0], c[1] + 6, 25, 14), start=20, end=160, fill=INK, width=int(7 * K))
    return img


def part_eye_smile(c):
    img = new_layer()
    d = ImageDraw.Draw(img)
    d.arc(bbox(c[0], c[1] - 6, 25, 18), start=200, end=340, fill=INK, width=int(8 * K))
    return img


def part_brow(c, sign):
    img = new_layer()
    # 外側が少し下がった短い眉
    seq = qbez((c[0] - sign * 16, c[1] + 46), (c[0], c[1] + 54), (c[0] + sign * 14, c[1] + 50), 12)
    round_line(img, seq, 7.0, BROW)
    return img


def part_cheek(c):
    img = new_layer()
    m = mask_of(lambda d: d.ellipse(bbox(c[0], c[1], 18, 10), fill=255)).filter(ImageFilter.GaussianBlur(3.5 * K))
    img = Image.alpha_composite(img, fill_mask(m, CHEEK[:3] + (235,)))
    # 照れ線
    for i in range(3):
        x = c[0] - 9 + i * 8
        round_line(img, [(x - 2, c[1] - 4), (x + 3, c[1] + 4)], 2.2, (255, 255, 255, 170))
    return img


def part_mouth_closed():
    img = new_layer()
    d = ImageDraw.Draw(img)
    d.arc(bbox(-9, -36, 9, 7), start=0, end=180, fill=INK, width=int(5 * K))
    d.arc(bbox(9, -36, 9, 7), start=0, end=180, fill=INK, width=int(5 * K))
    fang = [(5, -42), (13, -42), (9, -51)]
    d.polygon(pts(fang), fill=(255, 255, 255, 255))
    outline(img, ('poly', pts(fang)), 2.2)
    return img


def part_mouth_open():
    img = new_layer()
    shape = qbez((-22, -30), (0, -26), (22, -30), 10) + cbez((22, -30), (24, -50), (12, -64), (0, -64))[1:] + cbez((0, -64), (-12, -64), (-24, -50), (-22, -30))[1:]
    m = mask_of(lambda d: d.polygon(pts(shape), fill=255))
    img = Image.alpha_composite(img, fill_mask(m, MOUTH_IN))
    tm = mask_of(lambda d: d.ellipse(bbox(0, -60, 14, 9), fill=255))
    tm = Image.fromarray(np.minimum(np.asarray(tm), np.asarray(m)), 'L')
    img = Image.alpha_composite(img, fill_mask(tm, TONGUE))
    d = ImageDraw.Draw(img)
    for sx in (-1, 1):
        fang = [(sx * 14, -30), (sx * 6, -30), (sx * 10, -40)]
        d.polygon(pts(fang), fill=(255, 255, 255, 255))
    outline(img, ('poly', pts(shape)), 5.0)
    return img


def part_sweat():
    img = new_layer()
    shape = qbez((100, 82), (92, 64), (90, 56), 8) + cbez((90, 56), (90, 42), (110, 42), (110, 56))[1:] + qbez((110, 56), (108, 64), (100, 82), 8)[1:]
    m = mask_of(lambda d: d.polygon(pts(shape), fill=255))
    img = Image.alpha_composite(img, fill_mask(m, SWEAT))
    d = ImageDraw.Draw(img)
    d.ellipse(bbox(96, 54, 3, 4), fill=(255, 255, 255, 230))
    outline(img, ('poly', pts(shape)), 3.5)
    return img


# ---------------------------------------------------------------------
# リグ
# ---------------------------------------------------------------------
PARAMS = [
    ("AngleX", -1, 1, 0), ("AngleY", -1, 1, 0), ("AngleZ", -1, 1, 0),
    ("BodyX", -1, 1, 0), ("BodyY", -1, 1, 0), ("Breath", 0, 1, 0),
    ("EyeOpenL", 0, 1, 1), ("EyeOpenR", 0, 1, 1), ("EyeBallX", -1, 1, 0), ("EyeBallY", -1, 1, 0),
    ("EyeSmile", 0, 1, 0), ("Surprise", 0, 1, 0), ("Worry", 0, 1, 0), ("Cheek", 0, 1, 0.25),
    ("MouthOpen", 0, 1, 0), ("MouthForm", -1, 1, 0.4), ("Sweat", 0, 1, 0),
    ("WingL", -1, 1, 0), ("WingR", -1, 1, 0), ("WingSwayL", -1, 1, 0), ("WingSwayR", -1, 1, 0),
    ("EarL", -1, 1, 0), ("EarR", -1, 1, 0), ("Tuft", -1, 1, 0),
]


def key(param, values, frames):
    return {"param": param, "values": values, "frames": frames}


def lr3(param, a, b, c):
    return key(param, [-1, 0, 1], [a, b, c])


def build():
    parts = []

    def add(pid, texture=None, parent=None, order=0, rect=None, pivot=None, grid=None, keys=None, opacity=None):
        p = {"id": pid, "order": order}
        if texture:
            p["texture"] = texture
        if parent:
            p["parent"] = parent
        if rect:
            p["rect"] = rect
        if pivot:
            p["pivot"] = list(pivot)
        if grid:
            p["grid"] = list(grid)
        if opacity is not None:
            p["opacity"] = opacity
        p["keys"] = keys or []
        parts.append(p)

    def save(name, img):
        crop, rect = finish(img)
        crop.save(os.path.join(OUT, name + '.png'))
        print('  ', name, rect)
        return rect

    bottom = (0.0, BODY_BOTTOM)

    # まとめ役: 全体（左右の揺れ・上下の跳ね・傾き）
    add("root", pivot=bottom, keys=[
        lr3("BodyX", {"x": -22, "rot": 5}, {}, {"x": 22, "rot": -5}),
        lr3("BodyY", {"y": -10}, {}, {"y": 18}),
        lr3("AngleZ", {"rot": 9}, {}, {"rot": -9}),
    ])

    # 羽（左右）
    for sign, side, wing_param, sway in ((1, "L", "WingL", "WingSwayL"), (-1, "R", "WingR", "WingSwayR")):
        r = save("wing_" + side, part_wing(sign))
        up = -38 * sign      # 左の羽は時計回り（負）で上がる
        add("wing_" + side, "wing_%s.png" % side, "root", 10, r, (sign * -98, 10), (6, 5), [
            lr3(wing_param, {"rot": -up * 0.8, "sy": 0.9, "bendY": 10}, {}, {"rot": up, "sy": 1.05, "bendY": -14}),
            lr3(sway, {"rot": 12 * sign}, {}, {"rot": -12 * sign}),
            lr3("AngleX", {"x": 10, "sx": 1.06 if sign < 0 else 0.86}, {}, {"x": -10, "sx": 1.06 if sign > 0 else 0.86}),
            lr3("BodyY", {"rot": -10 * sign}, {}, {"rot": 6 * sign}),
        ])

    # 耳（左右）
    for sign, side, ear in ((1, "L", "EarL"), (-1, "R", "EarR")):
        r = save("ear_" + side, part_ear(sign))
        add("ear_" + side, "ear_%s.png" % side, "root", 20, r, (sign * -66, 82), (3, 6), [
            lr3(ear, {"rot": -14, "bendX": -16}, {}, {"rot": 14, "bendX": 16}),
            lr3("AngleX", {"x": 12}, {}, {"x": -12}),
            lr3("AngleY", {"y": 6}, {}, {"y": -6}),
            key("Surprise", [0, 1], [{}, {"rot": 8 * sign, "sy": 1.1}]),
            key("Worry", [0, 1], [{}, {"rot": 26 * sign, "sy": 0.92}]),
            key("BodyY", [-1, 0, 1], [{"sy": 0.94}, {}, {"sy": 1.05}]),
        ])

    r = save("feet", part_feet())
    add("feet", "feet.png", "root", 30, r, (0, BODY_BOTTOM + 10), (2, 1), [
        lr3("AngleX", {"x": -6}, {}, {"x": 6}),
        lr3("BodyY", {"y": 4, "sy": 0.9}, {}, {"y": -6, "sy": 1.05}),
    ])

    r = save("body", part_body())
    add("body", "body.png", "root", 40, r, bottom, (6, 6), [
        lr3("BodyY", {"sx": 1.07, "sy": 0.92}, {}, {"sx": 0.96, "sy": 1.05}),
        key("Breath", [0, 1], [{}, {"sy": 1.022, "sx": 0.995}]),
        lr3("AngleX", {"skewX": -6}, {}, {"skewX": 6}),
    ])

    r = save("belly", part_belly())
    add("belly", "belly.png", "body", 44, r, (0, -96), (4, 2), [
        lr3("AngleX", {"x": -22, "sx": 0.94}, {}, {"x": 22, "sx": 0.94}),
        lr3("AngleY", {"y": -8}, {}, {"y": 6}),
        key("Breath", [0, 1], [{}, {"y": 2}]),
    ])

    r = save("tuft", part_tuft())
    add("tuft", "tuft.png", "body", 46, r, (2, 106), (3, 4), [
        lr3("Tuft", {"rot": 20, "bendX": -14}, {}, {"rot": -20, "bendX": 14}),
        lr3("AngleX", {"x": -10}, {}, {"x": 10}),
        lr3("AngleY", {"y": -4}, {}, {"y": 4}),
    ])

    # 顔: 向きに合わせて大きくずらす（顔の部品がまとめて動くので、丸い体が振り向いて見える）
    add("face", parent="body", order=50, pivot=(0, -10), keys=[
        lr3("AngleX", {"x": -30, "sx": 0.97}, {}, {"x": 30, "sx": 0.97}),
        lr3("AngleY", {"y": -16, "sy": 0.97}, {}, {"y": 16}),
    ])

    r = save("face_base", part_face_base())
    add("face_base", "face_base.png", "face", 42, r, (0, -16), (4, 4), [
        lr3("AngleX", {"x": 12}, {}, {"x": -12}),
        lr3("AngleY", {"y": 6}, {}, {"y": -6}),
    ])

    for sign, side, c in ((1, "L", EYE_L), (-1, "R", EYE_R)):
        open_param = "EyeOpen" + side
        # 向いた側の目は大きく、反対側の目は細く（奥へ回り込む）
        far_at_right = sign > 0
        turn = lr3("AngleX", {"x": -6, "sx": 0.86 if not far_at_right else 1.04}, {}, {"x": 6, "sx": 0.86 if far_at_right else 1.04})
        add("eye_" + side, parent="face", order=52, pivot=c, keys=[
            turn,
            key(open_param, [0, 0.35, 1], [{"sy": 0.08, "opacity": 0}, {"sy": 0.6}, {}]),
            key("EyeSmile", [0, 0.6], [{}, {"opacity": 0, "sy": 0.5}]),
            key("Surprise", [0, 1], [{}, {"sx": 1.1, "sy": 1.14}]),
            key("Worry", [0, 1], [{}, {"sy": 0.92}]),
        ])
        r = save("eye_white_" + side, part_eye_white(c))
        add("eye_white_" + side, "eye_white_%s.png" % side, "eye_" + side, 52, r, c, (2, 2))
        r = save("iris_" + side, part_iris(c))
        add("iris_" + side, "iris_%s.png" % side, "eye_" + side, 53, r, (c[0], c[1] - 2), (2, 2), [
            lr3("EyeBallX", {"x": -9}, {}, {"x": 9}),
            lr3("EyeBallY", {"y": -8}, {}, {"y": 7}),
            key("Surprise", [0, 1], [{}, {"sx": 0.76, "sy": 0.76}]),
        ])
        r = save("eye_closed_" + side, part_eye_closed(c))
        add("eye_closed_" + side, "eye_closed_%s.png" % side, "face", 55, r, c, (2, 1), [
            turn,
            key(open_param, [0, 0.3, 1], [{"opacity": 1}, {"opacity": 0}, {"opacity": 0}]),
            key("EyeSmile", [0, 0.5], [{}, {"opacity": 0}]),
        ], opacity=1.0)
        r = save("eye_smile_" + side, part_eye_smile(c))
        add("eye_smile_" + side, "eye_smile_%s.png" % side, "face", 55, r, c, (2, 1), [
            turn,
            key("EyeSmile", [0.2, 0.8], [{"opacity": 0}, {"opacity": 1}]),
        ])
        r = save("brow_" + side, part_brow(c, sign))
        add("brow_" + side, "brow_%s.png" % side, "face", 56, r, (c[0], c[1] + 50), (2, 1), [
            turn,
            key("Worry", [0, 1], [{}, {"rot": -22 * sign, "y": 4}]),
            key("Surprise", [0, 1], [{}, {"y": 14}]),
            key("EyeSmile", [0, 1], [{}, {"y": 4}]),
        ])
        cc = (sign * -76, -30)
        r = save("cheek_" + side, part_cheek(cc))
        add("cheek_" + side, "cheek_%s.png" % side, "face", 51, r, cc, (1, 1), [
            key("Cheek", [0, 1], [{"opacity": 0.0}, {"opacity": 1.0}]),
            lr3("AngleX", {"x": -4}, {}, {"x": 4}),
        ])

    r = save("mouth_closed", part_mouth_closed())
    add("mouth_closed", "mouth_closed.png", "face", 57, r, (0, -38), (2, 2), [
        key("MouthOpen", [0, 0.25], [{}, {"opacity": 0}]),
        key("MouthForm", [-1, 0, 1], [{"sy": -0.8}, {"sy": 0.55}, {"sy": 1.15, "sx": 1.1}]),
        lr3("AngleX", {"x": -8}, {}, {"x": 8}),
    ])
    r = save("mouth_open", part_mouth_open())
    add("mouth_open", "mouth_open.png", "face", 57, r, (0, -30), (3, 3), [
        key("MouthOpen", [0, 0.2, 1], [{"opacity": 0, "sy": 0.2, "sx": 0.75}, {"sy": 0.45, "sx": 0.9}, {}]),
        key("MouthForm", [-1, 0, 1], [{"sx": 0.85}, {}, {"sx": 1.1}]),
        key("Surprise", [0, 1], [{}, {"sx": 0.78, "sy": 1.15}]),
        lr3("AngleX", {"x": -8}, {}, {"x": 8}),
    ])
    r = save("sweat", part_sweat())
    add("sweat", "sweat.png", "face", 60, r, (100, 60), (1, 2), [
        key("Sweat", [0, 1], [{"opacity": 0, "y": 10}, {}]),
    ])

    physics = [
        {"output": "EarL", "inputs": [["AngleX", -0.9], ["BodyX", -0.9], ["AngleZ", 0.7], ["BodyY", 0.5]], "stiffness": 70, "damping": 5.5, "gain": 1.5},
        {"output": "EarR", "inputs": [["AngleX", -0.9], ["BodyX", -0.9], ["AngleZ", 0.7], ["BodyY", -0.5]], "stiffness": 64, "damping": 5.0, "gain": 1.5},
        {"output": "Tuft", "inputs": [["AngleX", -1.0], ["BodyX", -1.1], ["AngleZ", 0.8], ["BodyY", 0.4]], "stiffness": 46, "damping": 4.0, "gain": 1.7},
        {"output": "WingSwayL", "inputs": [["BodyY", -1.2], ["BodyX", 0.7]], "stiffness": 38, "damping": 5.0, "gain": 1.0},
        {"output": "WingSwayR", "inputs": [["BodyY", -1.2], ["BodyX", -0.7]], "stiffness": 38, "damping": 5.0, "gain": 1.0},
    ]

    def flap(t0, t1, n, amp=1.0, end=0.0):
        out = []
        for i in range(n * 2 + 1):
            t = t0 + (t1 - t0) * i / (n * 2)
            out.append([round(t, 3), amp if i % 2 else -amp * 0.6])
        out.append([round(t1 + 0.15, 3), end])
        return out

    motions = [
        {"name": "appear", "duration": 0.9, "curves": {
            "BodyY": [[0, -1], [0.15, 1], [0.35, -0.6], [0.55, 0.3], [0.9, 0]],
            "WingL": flap(0.0, 0.6, 3), "WingR": flap(0.0, 0.6, 3)}},
        {"name": "happy", "duration": 1.3, "curves": {
            "BodyY": [[0, 0], [0.1, -0.8], [0.25, 1], [0.45, -0.6], [0.6, 1], [0.8, -0.4], [1.0, 0.25], [1.3, 0]],
            "WingL": flap(0.0, 1.0, 4), "WingR": flap(0.0, 1.0, 4),
            "AngleZ": [[0, 0], [0.3, 0.6], [0.7, -0.6], [1.3, 0]]}},
        {"name": "nod", "duration": 0.7, "curves": {
            "AngleY": [[0, 0], [0.15, -0.7], [0.35, 0.2], [0.7, 0]],
            "BodyY": [[0, 0], [0.15, -0.4], [0.7, 0]]}},
        {"name": "point_right", "duration": 1.8, "curves": {
            "BodyX": [[0, 0], [0.3, 0.55], [1.4, 0.55], [1.8, 0]],
            "AngleZ": [[0, 0], [0.3, 0.35], [1.4, 0.35], [1.8, 0]],
            "WingR": [[0, 0], [0.25, 1], [0.45, 0.6], [0.6, 1], [0.75, 0.6], [0.9, 1], [1.4, 0.9], [1.8, 0]]}},
        {"name": "point_left", "duration": 1.8, "curves": {
            "BodyX": [[0, 0], [0.3, -0.55], [1.4, -0.55], [1.8, 0]],
            "AngleZ": [[0, 0], [0.3, -0.35], [1.4, -0.35], [1.8, 0]],
            "WingL": [[0, 0], [0.25, 1], [0.45, 0.6], [0.6, 1], [0.75, 0.6], [0.9, 1], [1.4, 0.9], [1.8, 0]]}},
        {"name": "panic", "duration": 0.8, "loop": True, "fade": 0.2, "curves": {
            "BodyX": [[0, 0], [0.1, 0.45], [0.2, -0.45], [0.3, 0.45], [0.4, -0.45], [0.5, 0.45], [0.6, -0.45], [0.7, 0.45], [0.8, 0]],
            "WingL": flap(0.0, 0.65, 4, 1.0), "WingR": flap(0.0, 0.65, 4, 1.0)}},
        {"name": "bye", "duration": 2.2, "curves": {
            "WingR": [[0, 0], [0.2, 1], [0.4, 0.3], [0.6, 1], [0.8, 0.3], [1.0, 1], [1.2, 0.3], [1.4, 1], [1.7, 0.4], [2.2, 0]],
            "AngleZ": [[0, 0], [0.4, 0.4], [0.8, -0.2], [1.2, 0.4], [1.6, -0.2], [2.2, 0]],
            "BodyY": [[0, 0], [0.5, 0.4], [1.0, 0], [1.5, 0.4], [2.2, 0]]}},
        {"name": "poke", "duration": 0.6, "curves": {
            "BodyY": [[0, 0], [0.08, -1], [0.25, 0.8], [0.6, 0]],
            "WingL": flap(0.0, 0.4, 2), "WingR": flap(0.0, 0.4, 2)}},
    ]

    expressions = [
        {"name": "happy", "values": {"EyeSmile": 1.0, "Cheek": 0.7, "MouthForm": 0.6, "MouthOpen": 0.35}},
        {"name": "proud", "values": {"EyeSmile": 0.55, "Cheek": 0.35, "MouthForm": 0.6}},
        {"name": "worried", "values": {"Worry": 1.0, "Sweat": 1.0, "MouthForm": -1.4}},
        {"name": "surprised", "values": {"Surprise": 1.0, "MouthOpen": 0.75, "MouthForm": -0.4, "Sweat": 0.6}},
        {"name": "thinking", "values": {"Worry": 0.45, "MouthForm": -0.7}},
    ]

    rig = {
        "canvas": [CANVAS, CANVAS],
        "parameters": [{"id": p[0], "min": p[1], "max": p[2], "default": p[3]} for p in PARAMS],
        "parts": parts,
        "physics": physics,
        "motions": motions,
        "expressions": expressions,
    }
    with open(os.path.join(OUT, 'navigator.puppet.json'), 'w', encoding='utf-8') as f:
        json.dump(rig, f, ensure_ascii=False, indent=1)
    print('wrote navigator.puppet.json (%d parts)' % len(parts))


if __name__ == '__main__':
    build()
