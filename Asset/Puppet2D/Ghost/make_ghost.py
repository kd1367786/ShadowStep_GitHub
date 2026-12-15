# -*- coding: utf-8 -*-
"""
チュートリアルの案内役「ゴースト」の Puppet2D（Live2D と同じ考え方の 2D パペット）データを作る。
見た目はプレイヤーのゴースト（Asset/Model/MyGame/キャラクター/ダウンロードアセット/gost/Gost2.gltf）に合わせる:
ラベンダー灰のシーツ・上が暗く裾が明るいグラデーション・紫の角・くり抜いた目と口・4つに裂けた裾。

    python make_ghost.py

同じフォルダへ、全パーツを1枚に詰めたアトラス（ghost_atlas.png）とリグ（ghost.puppet.json）を書き出す。
本物の Live2D（moc3 + texture_00.png）と同じく、各パーツはアトラスの切り取る範囲（"uv"）で絵を指す。
座標はキャンバス単位（512x512、中心が原点、+Y が上）。絵は1単位 = TEX_SCALE ピクセルで描く。
パラメータ・変形のキー・揺れもの・表情・モーションも、ここでまとめて決めている。

台座（丸い枠）に全身が収まるよう、角の先・裾の先まで中心 (0, -6) から半径 215 以内に置く。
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

INK = (40, 24, 52, 255)
INK_W = 5.0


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
        a, b, c = (1 - t) ** 2, 2 * (1 - t) * t, t * t
        out.append((a * p0[0] + b * p1[0] + c * p2[0], a * p0[1] + b * p1[1] + c * p2[1]))
    return out


def cbez(p0, p1, p2, p3, n=28):
    out = []
    for i in range(n + 1):
        t = i / n
        a, b, c, d = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3
        out.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return out


def arc_pts(cx, cy, rx, ry, a0, a1, n=40):
    """角度は度。0 が +X、反時計回り。"""
    out = []
    for i in range(n + 1):
        a = math.radians(a0 + (a1 - a0) * i / n)
        out.append((cx + rx * math.cos(a), cy + ry * math.sin(a)))
    return out


_GRID = None


def units():
    global _GRID
    if _GRID is None:
        ys, xs = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
        _GRID = (xs / K - CANVAS / 2, CANVAS / 2 - ys / K)
    return _GRID


def new_layer():
    return Image.new('RGBA', (SIZE, SIZE), (0, 0, 0, 0))


def mask_of(draw_fn):
    m = Image.new('L', (SIZE, SIZE), 0)
    draw_fn(ImageDraw.Draw(m))
    return m


def poly_mask(seq):
    return mask_of(lambda d: d.polygon(pts(seq), fill=255))


def mask_and(a, b):
    return Image.fromarray(np.minimum(np.asarray(a), np.asarray(b)), 'L')


def fill_mask(mask, rgba):
    arr = np.zeros((SIZE, SIZE, 4), np.uint8)
    arr[..., 0], arr[..., 1], arr[..., 2] = rgba[0], rgba[1], rgba[2]
    arr[..., 3] = (np.asarray(mask, dtype=np.float32) * (rgba[3] / 255.0)).astype(np.uint8)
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


def outline_poly(img, seq_units, width=INK_W, color=INK, closed=True):
    d = ImageDraw.Draw(img)
    w = max(1, int(round(width * K)))
    seq = pts(seq_units)
    if closed:
        seq = seq + [seq[0]]
    d.line(seq, fill=color, width=w, joint='curve')
    r = w / 2
    for (x, y) in seq:
        d.ellipse([x - r, y - r, x + r, y + r], fill=color)


def round_line(img, seq_units, width, color):
    d = ImageDraw.Draw(img)
    w = max(1, int(round(width * K)))
    seq = pts(seq_units)
    d.line(seq, fill=color, width=w, joint='curve')
    r = w / 2
    for (x, y) in seq:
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
    ux0 = x0 / TEX_SCALE - CANVAS / 2
    ux1 = x1 / TEX_SCALE - CANVAS / 2
    uy0 = CANVAS / 2 - y0 / TEX_SCALE
    uy1 = CANVAS / 2 - y1 / TEX_SCALE
    rect = [round((ux0 + ux1) / 2, 3), round((uy0 + uy1) / 2, 3), round(ux1 - ux0, 3), round(uy0 - uy1, 3)]
    return crop, rect


# ---------------------------------------------------------------------
# 色（プレイヤーのゴーストのテクスチャ ma071_EvilGhost_1.png から拾った色）
# ---------------------------------------------------------------------
SHEET_TOP = hexrgb('#4f4a66')     # 頭のてっぺん（暗いラベンダー灰）
SHEET_MID = hexrgb('#7a7398')
SHEET_LOW = hexrgb('#aaa0cb')     # 裾（明るいラベンダー）
SHEET_LIGHT = hexrgb('#c9c0e6')
SHEET_RIM = hexrgb('#e4dcff')
SHEET_SHADOW = hexrgb('#3a344f')
BACK_TOP = hexrgb('#2c2840')      # シーツの裏（奥に見える裾）
BACK_LOW = hexrgb('#5d5580')
HORN_DARK = hexrgb("#2e1a36")
HORN_MID = hexrgb("#5a3058")
HORN_LIGHT = hexrgb("#a06a98")
HOLE = hexrgb('#1b1121')          # くり抜いた目・口
HOLE_IN = hexrgb('#3b2148')
GLINT = hexrgb('#f1e8ff')
GLOW = hexrgb('#b98cff')
TONGUE = hexrgb('#d9729f')
CHEEK = hexrgb('#ff8fc8')
SWEAT = hexrgb('#a9e4ff')

HEAD_C = (0.0, 62.0)
HEAD_R = 100.0
HEM_Y = -142.0            # 裾の谷の高さ
EYE_L = (-38.0, 64.0)
EYE_R = (38.0, 64.0)
MOUTH_C = (0.0, 18.0)


def sheet_outline():
    """頭からシーツの裾まで（時計回り、左下の裾から）。裾は4つに裂ける。"""
    # 裾: 先（下へ尖る）と谷を交互に
    hem = [(-114, -170), (-76, HEM_Y + 4), (-40, -182), (0, HEM_Y), (40, -182), (76, HEM_Y + 4), (114, -170)]
    seq = []
    # 左の脇: 裾の左端 → 頭の左
    seq += cbez((-114, -170), (-110, -96), (-108, -10), (-HEAD_R, HEAD_C[1]), 30)
    # 頭の丸（左 → 上 → 右）
    seq += arc_pts(HEAD_C[0], HEAD_C[1], HEAD_R, HEAD_R * 1.02, 180, 0, 60)[1:]
    # 右の脇: 頭の右 → 裾の右端
    seq += cbez((HEAD_R, HEAD_C[1]), (108, -10), (110, -96), (114, -170), 30)[1:]
    # 裾（右 → 左）。先は尖らせ、谷はなめらかに
    rev = hem[::-1]
    for i in range(len(rev) - 1):
        a, b = rev[i], rev[i + 1]
        mid = ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2 + (6 if b[1] > a[1] else -6))
        seq += qbez(a, mid, b, 12)[1:]
    return seq, hem


def sheet_color(X, Y):
    # 上が暗く、裾へ向かって明るい（元のテクスチャと同じ向き）
    t = smoothstep(150, -180, Y)
    c = lerp_color(SHEET_TOP, SHEET_MID, np.clip(t * 1.6, 0, 1))
    c = c + (np.array(SHEET_LOW[:3], np.float32) - c) * np.clip(t * 1.6 - 0.6, 0, 1)[..., None]
    # 頭は丸く陰影（左上から光）
    nx = (X - HEAD_C[0]) / HEAD_R
    ny = (Y - HEAD_C[1]) / HEAD_R
    r2 = nx * nx + ny * ny
    nz = np.sqrt(np.clip(1 - r2, 0, 1))
    L = np.array([-0.5, 0.55, 0.67])
    L = L / np.linalg.norm(L)
    lam = nx * L[0] + ny * L[1] + nz * L[2]
    head = (r2 < 1.0) & (Y > HEAD_C[1] - 30)
    lit = smoothstep(0.55, 0.75, lam) * head
    c = c + (np.array(SHEET_LIGHT[:3], np.float32) - c) * (lit * 0.55)[..., None]
    # 脇の陰（右側が暗い）
    side = smoothstep(40, 112, X) * smoothstep(HEAD_C[1] + 20, HEAD_C[1] - 40, Y)
    c = c + (np.array(SHEET_SHADOW[:3], np.float32) - c) * (side * 0.35)[..., None]
    # 縦のひだ: 裾の谷から上へ伸びる暗い筋、先へ伸びる明るい筋
    for vx, s in ((-76, -1), (0, -1), (76, -1), (-40, 1), (40, 1), (-112, 1), (112, 1)):
        w = np.exp(-((X - vx) / 9.0) ** 2) * smoothstep(-20, -150, Y)
        target = SHEET_SHADOW if s < 0 else SHEET_RIM
        c = c + (np.array(target[:3], np.float32) - c) * (w * (0.28 if s < 0 else 0.18))[..., None]
    return c


# ---------------------------------------------------------------------
# パーツ
# ---------------------------------------------------------------------
def part_sheet():
    img = new_layer()
    seq, _ = sheet_outline()
    m = poly_mask(seq)
    img = Image.alpha_composite(img, shade_mask(m, sheet_color))
    # 頭のてっぺんのつや
    gl = mask_of(lambda d: d.ellipse(bbox(-44, 132, 30, 13), fill=255))
    gl = gl.rotate(-28, center=P(-44, 132), resample=Image.BICUBIC).filter(ImageFilter.GaussianBlur(3 * K))
    img = Image.alpha_composite(img, fill_mask(mask_and(gl, m), (255, 255, 255, 80)))
    # ふちの淡い光（幽霊らしく、輪郭の内側がほんのり光る）
    edge = m.filter(ImageFilter.GaussianBlur(6 * K))
    ea = np.asarray(m, np.float32) - np.asarray(edge, np.float32)
    ea = np.clip(ea * 2.2, 0, 255).astype(np.uint8)
    img = Image.alpha_composite(img, fill_mask(Image.fromarray(ea, 'L'), SHEET_RIM[:3] + (110,)))
    outline_poly(img, seq, INK_W + 0.5)
    return img


def part_sheet_back():
    """奥の裾（シーツの裏）。表の裾の谷から少しのぞいて、遅れて揺れる。"""
    img = new_layer()
    hem = [(-100, -160), (-58, -150), (-20, -176), (20, -176), (58, -150), (100, -160)]
    seq = [(-98, -40), (98, -40)]
    seq += cbez((98, -40), (102, -90), (104, -130), hem[-1], 16)[1:]
    rev = hem[::-1]
    for i in range(len(rev) - 1):
        a, b = rev[i], rev[i + 1]
        mid = ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2 + (5 if b[1] > a[1] else -5))
        seq += qbez(a, mid, b, 10)[1:]
    seq += cbez(hem[0], (-104, -130), (-102, -90), (-98, -40), 16)[1:]

    def fn(X, Y):
        return lerp_color(BACK_TOP, BACK_LOW, smoothstep(-60, -175, Y))
    img = Image.alpha_composite(img, shade_mask(poly_mask(seq), fn))
    outline_poly(img, seq, INK_W)
    return img


def horn_shape(sign):
    """sign: +1 = 左（画面の左）"""
    s = -sign
    base_out = (s * 86, 104)
    base_in = (s * 62, 140)
    tip = (s * 128, 172)
    outer = cbez(base_out, (s * 112, 108), (s * 128, 132), tip, 18)
    inner = cbez(tip, (s * 112, 152), (s * 86, 150), base_in, 18)
    close = qbez(base_in, (s * 70, 118), base_out, 8)
    return outer + inner[1:] + close[1:-1], tip


def part_horn(sign):
    img = new_layer()
    seq, tip = horn_shape(sign)
    s = -sign

    def fn(X, Y):
        d = np.sqrt((X - tip[0]) ** 2 + (Y - tip[1]) ** 2)
        c = lerp_color(HORN_LIGHT, HORN_DARK, np.clip(d / 70.0, 0, 1))
        # 外側のふちに明るい筋
        return c
    img = Image.alpha_composite(img, shade_mask(poly_mask(seq), fn))
    # つや
    hl = cbez((s * 92, 116), (s * 108, 122), (s * 118, 140), (s * 122, 158), 12)
    round_line(img, hl, 3.2, HORN_LIGHT[:3] + (200,))
    outline_poly(img, seq, INK_W - 0.5)
    return img


def part_arm(sign):
    """シーツの袖（脇から出る小さな手）。指さし・手振りに使う。"""
    img = new_layer()
    s = -sign
    seq = (cbez((s * 92, 14), (s * 120, 10), (s * 146, -10), (s * 152, -34), 16)
           + cbez((s * 152, -34), (s * 156, -50), (s * 138, -58), (s * 124, -46), 12)[1:]
           + cbez((s * 124, -46), (s * 114, -38), (s * 102, -34), (s * 90, -36), 12)[1:])

    def fn(X, Y):
        c = lerp_color(SHEET_MID, SHEET_LOW, smoothstep(10, -50, Y))
        return c
    img = Image.alpha_composite(img, shade_mask(poly_mask(seq), fn))
    outline_poly(img, seq, INK_W, closed=True)
    return img


def eye_socket(c, sign):
    """くり抜いた目。外側の上が高く内側が低い（元のゴーストのいたずらっぽい目）。sign: +1 = 左"""
    cx, cy = c
    s = sign  # 内側は +X（左目）/ -X（右目）
    top_out = (cx - s * 24, cy + 14)
    top_in = (cx + s * 20, cy + 3)
    bottom = (cx, cy - 22)
    seq = qbez(top_out, (cx, cy + 12), top_in, 14)
    seq += cbez(top_in, (cx + s * 26, cy - 6), (cx + s * 14, cy - 22), bottom, 14)[1:]
    seq += cbez(bottom, (cx - s * 16, cy - 22), (cx - s * 30, cy - 4), top_out, 14)[1:]
    return seq


def part_eye(c, sign):
    img = new_layer()
    seq = eye_socket(c, sign)
    m = poly_mask(seq)

    def fn(X, Y):
        # 奥がほんのり紫に光る
        d = np.sqrt((X - c[0]) ** 2 + (Y - (c[1] - 8)) ** 2)
        return lerp_color(HOLE_IN, HOLE, np.clip(d / 18.0, 0, 1))
    img = Image.alpha_composite(img, shade_mask(m, fn))
    outline_poly(img, seq, 2.5, INK)
    return img


def part_glint(c):
    """目の中の光（瞳）。視線で動く。"""
    img = new_layer()
    cx, cy = c[0], c[1] - 3
    g = mask_of(lambda d: d.ellipse(bbox(cx, cy, 9, 9), fill=255)).filter(ImageFilter.GaussianBlur(3 * K))
    img = Image.alpha_composite(img, fill_mask(g, GLOW[:3] + (190,)))
    d = ImageDraw.Draw(img)
    d.ellipse(bbox(cx, cy, 5.2, 6.2), fill=GLINT)
    d.ellipse(bbox(cx - 6, cy + 6, 2.4, 2.4), fill=(255, 255, 255, 230))
    return img


def part_eye_closed(c):
    img = new_layer()
    round_line(img, arc_pts(c[0], c[1] + 4, 20, 10, 200, 340, 20), 6.0, HOLE)
    return img


def part_eye_smile(c):
    img = new_layer()
    round_line(img, arc_pts(c[0], c[1] - 8, 20, 16, 20, 160, 20), 7.0, HOLE)
    return img


def mouth_grin():
    """元のゴーストと同じ、横に広い三日月の口（閉じ）。"""
    cx, cy = MOUTH_C
    top = qbez((cx - 34, cy + 8), (cx, cy - 2), (cx + 34, cy + 8), 20)
    bottom = cbez((cx + 34, cy + 8), (cx + 30, cy - 18), (cx - 30, cy - 18), (cx - 34, cy + 8), 24)
    return top + bottom[1:-1]


def part_mouth_closed():
    img = new_layer()
    seq = mouth_grin()
    img = Image.alpha_composite(img, fill_mask(poly_mask(seq), HOLE))
    outline_poly(img, seq, 2.5, INK)
    return img


def part_mouth_open():
    img = new_layer()
    cx, cy = MOUTH_C
    top = qbez((cx - 36, cy + 10), (cx, cy + 2), (cx + 36, cy + 10), 20)
    bottom = cbez((cx + 36, cy + 10), (cx + 34, cy - 34), (cx - 34, cy - 34), (cx - 36, cy + 10), 28)
    seq = top + bottom[1:-1]
    m = poly_mask(seq)

    def fn(X, Y):
        return lerp_color(HOLE_IN, HOLE, np.clip((cy + 6 - Y) / 20.0, 0, 1))
    img = Image.alpha_composite(img, shade_mask(m, fn))
    tm = mask_and(mask_of(lambda d: d.ellipse(bbox(cx + 4, cy - 22, 16, 9), fill=255)), m)
    img = Image.alpha_composite(img, fill_mask(tm, TONGUE))
    # 小さな牙
    d = ImageDraw.Draw(img)
    for fx in (-18, 18):
        fang = [(cx + fx - 5, cy + 7), (cx + fx + 5, cy + 7), (cx + fx, cy - 3)]
        d.polygon(pts(fang), fill=GLINT)
    outline_poly(img, seq, 2.5, INK)
    return img


def part_cheek(c):
    img = new_layer()
    m = mask_of(lambda d: d.ellipse(bbox(c[0], c[1], 16, 8), fill=255)).filter(ImageFilter.GaussianBlur(3.5 * K))
    return Image.alpha_composite(img, fill_mask(m, CHEEK[:3] + (200,)))


def part_sweat():
    img = new_layer()
    cx, cy = 96, 116
    seq = qbez((cx, cy + 24), (cx - 8, cy + 8), (cx - 10, cy), 8) + cbez((cx - 10, cy), (cx - 10, cy - 14), (cx + 10, cy - 14), (cx + 10, cy))[1:] + qbez((cx + 10, cy), (cx + 8, cy + 8), (cx, cy + 24), 8)[1:]
    img = Image.alpha_composite(img, fill_mask(poly_mask(seq), SWEAT))
    d = ImageDraw.Draw(img)
    d.ellipse(bbox(cx - 4, cy - 2, 3, 4), fill=(255, 255, 255, 230))
    outline_poly(img, seq, 3.0)
    return img


def part_wisp():
    """足元の淡い霊気（体の後ろでゆらぐ）。"""
    img = new_layer()
    m = mask_of(lambda d: d.ellipse(bbox(0, -150, 120, 36), fill=255)).filter(ImageFilter.GaussianBlur(14 * K))
    return Image.alpha_composite(img, fill_mask(m, GLOW[:3] + (120,)))


# ---------------------------------------------------------------------
# リグ
# ---------------------------------------------------------------------
PARAMS = [
    ("AngleX", -1, 1, 0), ("AngleY", -1, 1, 0), ("AngleZ", -1, 1, 0),
    ("BodyX", -1, 1, 0), ("BodyY", -1, 1, 0), ("Breath", 0, 1, 0),
    ("EyeOpenL", 0, 1, 1), ("EyeOpenR", 0, 1, 1), ("EyeBallX", -1, 1, 0), ("EyeBallY", -1, 1, 0),
    ("EyeSmile", 0, 1, 0), ("Surprise", 0, 1, 0), ("Worry", 0, 1, 0), ("Cheek", 0, 1, 0.2),
    ("MouthOpen", 0, 1, 0), ("MouthForm", -1, 1, 0.5), ("Sweat", 0, 1, 0),
    ("ArmL", -1, 1, 0), ("ArmR", -1, 1, 0), ("ArmSwayL", -1, 1, 0), ("ArmSwayR", -1, 1, 0),
    ("Hem", -1, 1, 0), ("HemBack", -1, 1, 0), ("Float", -1, 1, 0), ("Glow", 0, 1, 0.5),
]


def key(param, values, frames):
    return {"param": param, "values": values, "frames": frames}


def lr3(param, a, b, c):
    return key(param, [-1, 0, 1], [a, b, c])


ATLAS_NAME = 'ghost_atlas.png'
ATLAS_GAP = 2   # パーツの間のすき間（ピクセル）。各パーツは finish() で透明なふち 4px を持つので、合わせて 6px 離れる


def pack_atlas(crops):
    """パーツの絵を高さの順に棚へ並べて1枚に詰め、ghost_atlas.png を書く。
    戻り値: テクスチャ名 → [u0, v0, u1, v1]（0..1。v は下向き）"""
    items = sorted(crops.items(), key=lambda kv: (-kv[1].height, -kv[1].width, kv[0]))
    for width in (512, 1024, 2048, 4096):
        x = y = shelf_h = 0
        place = {}
        ok = True
        for name, im in items:
            if im.width + ATLAS_GAP > width:
                ok = False
                break
            if x + im.width + ATLAS_GAP > width:
                x = 0
                y += shelf_h + ATLAS_GAP
                shelf_h = 0
            place[name] = (x + ATLAS_GAP, y + ATLAS_GAP)
            x += im.width + ATLAS_GAP
            shelf_h = max(shelf_h, im.height)
        used_h = y + shelf_h + ATLAS_GAP * 2
        if ok and used_h <= width:
            break
    height = 1
    while height < used_h:
        height *= 2
    atlas = Image.new('RGBA', (width, height), (0, 0, 0, 0))
    uvs = {}
    for name, im in items:
        px, py = place[name]
        atlas.paste(im, (px, py))
        uvs[name] = [round(px / width, 6), round(py / height, 6), round((px + im.width) / width, 6), round((py + im.height) / height, 6)]
    atlas.save(os.path.join(OUT, ATLAS_NAME), optimize=True)
    print('wrote %s (%dx%d, %d parts)' % (ATLAS_NAME, width, height, len(items)))
    return uvs


PSD_DIR = 'Source'
PSD_NAME = 'ghost_parts.psd'
# 普段は見えない差し替えパーツ（表情で出し入れする）。PSD では非表示レイヤーにしておく
PSD_HIDDEN = {'eye_closed_L', 'eye_closed_R', 'eye_smile_L', 'eye_smile_R', 'mouth_open', 'sweat'}


def write_psd(path, layers):
    """パーツをレイヤーに分けた PSD を書く（外部ライブラリなし。8bit RGB・圧縮なし）。
    layers: [(レイヤー名, 切り出した絵 RGBA, rect=[cx, cy, w, h] キャンバス単位)] を下から順に。
    レイヤーはキャンバス（CANVAS*TEX_SCALE ピクセル四方）の上の、元と同じ位置に置く。"""
    import struct
    size = CANVAS * TEX_SCALE
    be = lambda fmt, *v: struct.pack('>' + fmt, *v)

    records = b''
    channel_data = b''
    composite = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    for name, im, rect in layers:
        cx, cy, w, h = rect
        left = int(round((cx - w / 2 + CANVAS / 2) * TEX_SCALE))
        top = int(round((CANVAS / 2 - (cy + h / 2)) * TEX_SCALE))
        im = im.convert('RGBA')
        right, bottom = left + im.width, top + im.height
        # チャンネルは R, G, B, 透明度(-1) の順（並びを決め打ちで読むツールでも正しく読めるように）
        planes = [im.getchannel(c).tobytes() for c in ('R', 'G', 'B', 'A')]
        rec = be('iiii', top, left, bottom, right) + be('H', 4)
        for cid, plane in zip((0, 1, 2, -1), planes):
            rec += be('hI', cid, len(plane) + 2)
            channel_data += be('H', 0) + plane          # 0 = 圧縮なし
        nm = name.encode('ascii', 'replace')[:255]
        pascal = bytes([len(nm)]) + nm
        pascal += b'\0' * ((4 - len(pascal) % 4) % 4)
        extra = be('I', 0) + be('I', 0) + pascal      # レイヤーマスクなし・ブレンド範囲なし・名前
        hidden = name in PSD_HIDDEN
        # 不透明度 255・クリッピングなし・フラグ（bit1 = 非表示）・予備
        rec += b'8BIMnorm' + bytes([255, 0, 2 if hidden else 0, 0]) + be('I', len(extra)) + extra
        records += rec
        if not hidden:
            composite.alpha_composite(im, (left, top))

    layer_info = be('h', len(layers)) + records + channel_data
    if len(layer_info) % 2:
        layer_info += b'\0'
    layer_and_mask = be('I', len(layer_info)) + layer_info + be('I', 0)

    merged = b''.join(composite.getchannel(c).tobytes() for c in ('R', 'G', 'B', 'A'))
    data = (b'8BPS' + be('H', 1) + b'\0' * 6 + be('HIIHH', 4, size, size, 8, 3)
            + be('I', 0) + be('I', 0)
            + be('I', len(layer_and_mask)) + layer_and_mask
            + be('H', 0) + merged)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)
    print('wrote %s (%d layers, %dx%d)' % (os.path.relpath(path, OUT), len(layers), size, size))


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

    crops = {}  # テクスチャ名 → 切り出した絵（最後に1枚のアトラスへ詰める）
    rects = {}  # テクスチャ名 → キャンバス上の置き場所（PSD のレイヤー位置に使う）

    def save(name, img):
        crop, rect = finish(img)
        crops[name + '.png'] = crop
        rects[name + '.png'] = rect
        print('  ', name, rect)
        return rect

    head_top = (0.0, HEAD_C[1] + HEAD_R)

    # まとめ役: 全体（ふわふわ浮く・左右の揺れ・傾き）。支点は頭の中心
    add("root", pivot=HEAD_C, keys=[
        lr3("BodyX", {"x": -18, "rot": 6}, {}, {"x": 18, "rot": -6}),
        lr3("BodyY", {"y": -12}, {}, {"y": 12}),
        lr3("Float", {"y": -8}, {}, {"y": 8}),
        lr3("AngleZ", {"rot": 10}, {}, {"rot": -10}),
    ])

    r = save("wisp", part_wisp())
    add("wisp", "wisp.png", None, 0, r, (0, -150), (1, 1), [
        key("Glow", [0, 1], [{"opacity": 0.3, "sx": 0.85}, {"opacity": 1.0, "sx": 1.1}]),
        lr3("Float", {"sx": 1.12, "opacity": 1.0}, {}, {"sx": 0.86, "opacity": 0.7}),
        lr3("BodyX", {"x": -10}, {}, {"x": 10}),
    ])

    r = save("sheet_back", part_sheet_back())
    add("sheet_back", "sheet_back.png", "root", 5, r, (0, -40), (6, 6), [
        lr3("HemBack", {"bendX": -26}, {}, {"bendX": 26}),
        lr3("AngleX", {"x": 8}, {}, {"x": -8}),
    ])

    # 袖（体の後ろから出る）
    for sign, side, arm, sway in ((1, "L", "ArmL", "ArmSwayL"), (-1, "R", "ArmR", "ArmSwayR")):
        r = save("arm_" + side, part_arm(sign))
        s = -sign
        add("arm_" + side, "arm_%s.png" % side, "root", 8, r, (s * 94, -6), (4, 3), [
            # +1: 腕を上げて指す（左の腕は時計回り＝負で上がる）
            lr3(arm, {"rot": 18 * sign, "x": s * -6}, {}, {"rot": -62 * sign, "x": s * 8, "y": 6}),
            lr3(sway, {"rot": 14 * sign}, {}, {"rot": -14 * sign}),
            lr3("AngleX", {"x": -6}, {}, {"x": 6}),
            lr3("Float", {"rot": -6 * sign}, {}, {"rot": 6 * sign}),
        ])

    for sign, side in ((1, "L"), (-1, "R")):
        r = save("horn_" + side, part_horn(sign))
        s = -sign
        add("horn_" + side, "horn_%s.png" % side, "root", 12, r, (s * 76, 120), (2, 3), [
            lr3("AngleX", {"x": -10, "sx": 0.92 if sign < 0 else 1.04}, {}, {"x": 10, "sx": 0.92 if sign > 0 else 1.04}),
            lr3("AngleY", {"y": -6}, {}, {"y": 5}),
            key("Surprise", [0, 1], [{}, {"rot": -10 * sign, "y": 4}]),
            key("Worry", [0, 1], [{}, {"rot": 12 * sign, "y": -3}]),
        ])

    r = save("sheet", part_sheet())
    add("sheet", "sheet.png", "root", 20, r, head_top, (8, 10), [
        # 裾のなびき（頭はほとんど動かず、下へ行くほど大きく曲がる）
        lr3("Hem", {"bendX": -34}, {}, {"bendX": 34}),
        lr3("AngleX", {"skewX": -10}, {}, {"skewX": 10}),
        lr3("Float", {"sy": 1.03, "sx": 0.985}, {}, {"sy": 0.97, "sx": 1.015}),
        key("Breath", [0, 1], [{}, {"sy": 1.015}]),
    ])

    # 顔: 向きに合わせて大きくずらす（顔の部品がまとめて動くので、丸い頭が振り向いて見える）
    add("face", parent="sheet", order=30, pivot=(0, 50), keys=[
        lr3("AngleX", {"x": -24, "sx": 0.96}, {}, {"x": 24, "sx": 0.96}),
        lr3("AngleY", {"y": -12, "sy": 0.96}, {}, {"y": 12}),
    ])

    for sign, side, c in ((1, "L", EYE_L), (-1, "R", EYE_R)):
        open_param = "EyeOpen" + side
        far_at_right = sign > 0
        turn = lr3("AngleX", {"x": -5, "sx": 0.84 if not far_at_right else 1.05}, {}, {"x": 5, "sx": 0.84 if far_at_right else 1.05})
        add("eye_" + side, parent="face", order=32, pivot=c, keys=[
            turn,
            key(open_param, [0, 0.35, 1], [{"sy": 0.08, "opacity": 0}, {"sy": 0.55}, {}]),
            key("EyeSmile", [0, 0.6], [{}, {"opacity": 0, "sy": 0.5}]),
            key("Surprise", [0, 1], [{}, {"sx": 1.12, "sy": 1.3, "rot": 14 * sign}]),
            # 困り顔: 目の傾きを反対にする（内側が上がる）
            key("Worry", [0, 1], [{}, {"rot": 26 * sign, "sy": 0.9}]),
        ])
        r = save("eye_" + side, part_eye(c, sign))
        add("eye_hole_" + side, "eye_%s.png" % side, "eye_" + side, 32, r, c, (2, 2))
        r = save("glint_" + side, part_glint(c))
        add("glint_" + side, "glint_%s.png" % side, "eye_" + side, 33, r, (c[0], c[1] - 3), (1, 1), [
            lr3("EyeBallX", {"x": -7}, {}, {"x": 7}),
            lr3("EyeBallY", {"y": -6}, {}, {"y": 5}),
            key("Glow", [0, 1], [{"opacity": 0.55, "sx": 0.85, "sy": 0.85}, {"opacity": 1.0, "sx": 1.05, "sy": 1.05}]),
            key("Surprise", [0, 1], [{}, {"sx": 0.7, "sy": 0.7}]),
        ])
        r = save("eye_closed_" + side, part_eye_closed(c))
        add("eye_closed_" + side, "eye_closed_%s.png" % side, "face", 34, r, c, (2, 1), [
            turn,
            key(open_param, [0, 0.3, 1], [{"opacity": 1}, {"opacity": 0}, {"opacity": 0}]),
            key("EyeSmile", [0, 0.5], [{}, {"opacity": 0}]),
        ])
        r = save("eye_smile_" + side, part_eye_smile(c))
        add("eye_smile_" + side, "eye_smile_%s.png" % side, "face", 34, r, c, (2, 1), [
            turn,
            key("EyeSmile", [0.2, 0.8], [{"opacity": 0}, {"opacity": 1}]),
        ])
        cc = (sign * -64, 30)
        r = save("cheek_" + side, part_cheek(cc))
        add("cheek_" + side, "cheek_%s.png" % side, "face", 31, r, cc, (1, 1), [
            key("Cheek", [0, 1], [{"opacity": 0.0}, {"opacity": 1.0}]),
            lr3("AngleX", {"x": -4}, {}, {"x": 4}),
        ])

    r = save("mouth_closed", part_mouth_closed())
    add("mouth_closed", "mouth_closed.png", "face", 36, r, (MOUTH_C[0], MOUTH_C[1] + 4), (3, 2), [
        key("MouthOpen", [0, 0.25], [{}, {"opacity": 0}]),
        # -1: への字（上下を返す） / 0: 小さな口 / 1: にんまり
        key("MouthForm", [-1, 0, 1], [{"sy": -0.7, "sx": 0.7}, {"sy": 0.45, "sx": 0.7}, {"sy": 1.0, "sx": 1.0}]),
        lr3("AngleX", {"x": -6}, {}, {"x": 6}),
    ])
    r = save("mouth_open", part_mouth_open())
    add("mouth_open", "mouth_open.png", "face", 36, r, (MOUTH_C[0], MOUTH_C[1] + 8), (3, 3), [
        key("MouthOpen", [0, 0.2, 1], [{"opacity": 0, "sy": 0.2, "sx": 0.7}, {"sy": 0.45, "sx": 0.85}, {}]),
        key("MouthForm", [-1, 0, 1], [{"sx": 0.75}, {"sx": 0.85}, {"sx": 1.0}]),
        key("Surprise", [0, 1], [{}, {"sx": 0.55, "sy": 1.15}]),
        lr3("AngleX", {"x": -6}, {}, {"x": 6}),
    ])
    r = save("sweat", part_sweat())
    add("sweat", "sweat.png", "face", 40, r, (96, 116), (1, 2), [
        key("Sweat", [0, 1], [{"opacity": 0, "y": 10}, {}]),
    ])

    physics = [
        # 裾は体の動きに遅れてなびく。奥の裾はさらに柔らかく
        {"output": "Hem", "inputs": [["BodyX", -1.1], ["AngleX", -0.6], ["AngleZ", 0.8], ["Float", 0.3]], "stiffness": 26, "damping": 3.2, "gain": 1.6},
        {"output": "HemBack", "inputs": [["BodyX", -1.2], ["AngleX", -0.7], ["AngleZ", 0.9], ["Float", -0.3]], "stiffness": 18, "damping": 2.6, "gain": 1.8},
        {"output": "ArmSwayL", "inputs": [["BodyY", -1.0], ["Float", -0.8], ["BodyX", 0.6]], "stiffness": 40, "damping": 4.5, "gain": 1.0},
        {"output": "ArmSwayR", "inputs": [["BodyY", -1.0], ["Float", -0.8], ["BodyX", -0.6]], "stiffness": 40, "damping": 4.5, "gain": 1.0},
    ]

    def sine(param_amp, period, duration, phase=0.0, n=16):
        out = []
        for i in range(n + 1):
            t = duration * i / n
            out.append([round(t, 3), round(param_amp * math.sin(2 * math.pi * (t / period) + phase), 4)])
        return out

    def wave(t0, t1, n, amp=1.0, low=0.35, end=0.0):
        out = [[round(t0, 3), 0.0]]
        for i in range(1, n * 2 + 1):
            t = t0 + (t1 - t0) * i / (n * 2)
            out.append([round(t, 3), amp if i % 2 else low])
        out.append([round(t1 + 0.2, 3), end])
        return out

    motions = [
        # 待機: ゆっくり浮き沈みして、少し左右へ漂う（ループ）
        {"name": "idle", "duration": 4.0, "loop": True, "fade": 0.4, "curves": {
            "Float": sine(1.0, 2.0, 4.0),
            "BodyX": sine(0.25, 4.0, 4.0, 0.6),
            "AngleZ": sine(0.12, 4.0, 4.0, 2.2),
            "Glow": sine(0.3, 2.0, 4.0, 1.2),
        }},
        {"name": "appear", "duration": 1.0, "curves": {
            "BodyY": [[0, -1], [0.18, 1], [0.4, -0.5], [0.6, 0.25], [1.0, 0]],
            "AngleZ": [[0, 0.6], [0.3, -0.4], [0.6, 0.15], [1.0, 0]],
            "ArmL": wave(0.1, 0.7, 2, 0.8, 0.3), "ArmR": wave(0.1, 0.7, 2, 0.8, 0.3)}},
        {"name": "nod", "duration": 0.7, "curves": {
            "AngleY": [[0, 0], [0.15, -0.7], [0.35, 0.2], [0.7, 0]],
            "BodyY": [[0, 0], [0.15, -0.4], [0.7, 0]]}},
        {"name": "happy", "duration": 1.4, "curves": {
            "BodyY": [[0, 0], [0.1, -0.7], [0.28, 1], [0.48, -0.5], [0.66, 0.9], [0.86, -0.3], [1.05, 0.2], [1.4, 0]],
            "AngleZ": [[0, 0], [0.3, 0.55], [0.7, -0.55], [1.4, 0]],
            "ArmL": [[0, 0], [0.2, 1], [1.1, 1], [1.4, 0]], "ArmR": [[0, 0], [0.2, 1], [1.1, 1], [1.4, 0]],
            "Glow": [[0, 0], [0.2, 0.5], [1.4, 0]]}},
        {"name": "point_right", "duration": 1.9, "curves": {
            "BodyX": [[0, 0], [0.3, 0.5], [1.5, 0.5], [1.9, 0]],
            "AngleZ": [[0, 0], [0.3, 0.3], [1.5, 0.3], [1.9, 0]],
            "ArmR": [[0, 0], [0.25, 1], [0.45, 0.75], [0.65, 1], [0.85, 0.75], [1.05, 1], [1.5, 0.95], [1.9, 0]]}},
        {"name": "point_left", "duration": 1.9, "curves": {
            "BodyX": [[0, 0], [0.3, -0.5], [1.5, -0.5], [1.9, 0]],
            "AngleZ": [[0, 0], [0.3, -0.3], [1.5, -0.3], [1.9, 0]],
            "ArmL": [[0, 0], [0.25, 1], [0.45, 0.75], [0.65, 1], [0.85, 0.75], [1.05, 1], [1.5, 0.95], [1.9, 0]]}},
        {"name": "panic", "duration": 0.8, "loop": True, "fade": 0.2, "curves": {
            "BodyX": [[0, 0], [0.1, 0.45], [0.2, -0.45], [0.3, 0.45], [0.4, -0.45], [0.5, 0.45], [0.6, -0.45], [0.7, 0.45], [0.8, 0]],
            "ArmL": [[0, 0.6], [0.2, 1], [0.4, 0.6], [0.6, 1], [0.8, 0.6]],
            "ArmR": [[0, 1], [0.2, 0.6], [0.4, 1], [0.6, 0.6], [0.8, 1]]}},
        {"name": "bye", "duration": 2.3, "curves": {
            "ArmR": [[0, 0], [0.2, 1], [0.4, 0.55], [0.6, 1], [0.8, 0.55], [1.0, 1], [1.2, 0.55], [1.4, 1], [1.8, 0.6], [2.3, 0]],
            "AngleZ": [[0, 0], [0.4, 0.35], [0.8, -0.2], [1.2, 0.35], [1.6, -0.2], [2.3, 0]],
            "BodyY": [[0, 0], [0.5, 0.4], [1.0, 0], [1.5, 0.4], [2.3, 0]]}},
    ]

    expressions = [
        {"name": "happy", "values": {"EyeSmile": 1.0, "Cheek": 0.7, "MouthForm": 0.5, "MouthOpen": 0.4, "Glow": 0.3}},
        {"name": "proud", "values": {"EyeSmile": 0.6, "Cheek": 0.35, "MouthForm": 0.5}},
        {"name": "worried", "values": {"Worry": 1.0, "Sweat": 1.0, "MouthForm": -1.5}},
        {"name": "surprised", "values": {"Surprise": 1.0, "MouthOpen": 0.8, "MouthForm": -0.5, "Sweat": 0.6}},
        {"name": "thinking", "values": {"Worry": 0.4, "MouthForm": -0.9}},
    ]

    # ---- アトラス: 全パーツを1枚へ詰め、各パーツは切り取る範囲（uv）で指す ----
    # Rive / Cubism Editor へ持ち込む用: パーツをレイヤーに分けた PSD（描く順に下から積む）
    layers = []
    for p in sorted(parts, key=lambda q: q["order"]):   # sorted は安定なので、同じ order は並んだ順
        name = p.get("texture")
        if name:
            layers.append((p["id"], crops[name], rects[name]))
    write_psd(os.path.join(OUT, PSD_DIR, PSD_NAME), layers)

    uvs = pack_atlas(crops)
    for p in parts:
        name = p.get("texture")
        if name:
            p["texture"] = ATLAS_NAME
            p["uv"] = uvs[name]

    rig = {
        "canvas": [CANVAS, CANVAS],
        "parameters": [{"id": p[0], "min": p[1], "max": p[2], "default": p[3]} for p in PARAMS],
        "parts": parts,
        "physics": physics,
        "motions": motions,
        "expressions": expressions,
    }
    with open(os.path.join(OUT, 'ghost.puppet.json'), 'w', encoding='utf-8') as f:
        json.dump(rig, f, ensure_ascii=False, indent=1)
    print('wrote ghost.puppet.json (%d parts)' % len(parts))


if __name__ == '__main__':
    build()
