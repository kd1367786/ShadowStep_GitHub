# -*- coding: utf-8 -*-
"""
タイトルロゴ（1枚絵 title_logo.png）から、動くロゴの Rive ランタイム形式（title_logo.riv）を作る。

    python make_title_logo_riv.py

書き出すもの（Ghost と同じ置き方）:
  title_logo.riv                 エンジンが読む Rive ランタイム形式
  Parts/*.png                    パーツの絵（1枚ずつ）
  Source/title_logo_parts.psd    パーツをレイヤーに分けた PSD（Rive エディタへ持ち込む用。組み方は Source/RIVE_EDIT_GUIDE.md）

ロゴは文字と石の板が1枚に焼き込まれた絵なので、パーツを切り離して大きく動かすことはできない。
そこで「元の絵の上に、同じ形の部品を重ねて動かす」作りにしている。
  - ゴーストの目: 目の上を暗い布でふさぎ、その上に目だけを切り出した絵を重ねて縦につぶす → まばたき
  - 目・ゴースト・棺・ルーン文字: 光（ぼかした丸）をスクリーン合成で重ね、明るさを変える → 光る・瞬く
  - 石の文字: 文字の明るい所だけを白くした絵を、斜めの細い四角で切り抜いて横へ流す → 光の帯が走る

ステートマシン "TitleLogo"（アートボードの既定）
  入力  intro (Trigger)  … 登場をもう一度流す
        select (Trigger) … 決定した時の光
  レイヤー main（光の明滅）/ blink（目）/ shine（光の帯）
座標は元の絵のピクセル（左上が原点・+Y が下・回転は時計回りが正）。

.riv の書き方は rive-runtime（MyLibrary/Rive/source/rive-runtime）の読み込み処理と
生成済みヘッダー（include/rive/generated/*_base.hpp の typeKey / propertyKey）に合わせている。
"""
import io
import math
import os
import struct

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
LOGO_PATH = os.path.join(HERE, 'title_logo.png')   # 元の1枚絵（タイトル画面は縦横比と、読めない時の代わりにも使う）
OUT_PATH = os.path.join(HERE, 'title_logo.riv')
PARTS_DIR = os.path.join(HERE, 'Parts')                          # パーツの絵（1枚ずつ PNG）
PSD_PATH = os.path.join(HERE, 'Source', 'title_logo_parts.psd')  # Rive エディタへ持ち込む用

FPS = 30
RIVE_MAJOR, RIVE_MINOR = 7, 5

# ---- rive-runtime の typeKey / propertyKey ----
T_BACKBOARD, T_ARTBOARD, T_NODE, T_IMAGE = 23, 1, 2, 100
T_SHAPE, T_RECTANGLE, T_CLIPPING_SHAPE = 3, 7, 42
T_IMAGE_ASSET, T_FILE_ASSET_CONTENTS = 105, 106
T_LINEAR_ANIMATION, T_KEYED_OBJECT, T_KEYED_PROPERTY, T_KEYFRAME_DOUBLE = 31, 25, 26, 30
T_STATE_MACHINE, T_SM_NUMBER, T_SM_TRIGGER, T_SM_LAYER = 53, 56, 58, 57
T_BLEND_1D, T_BLEND_ANIM_1D = 76, 75
T_ENTRY, T_ANY, T_EXIT, T_ANIM_STATE = 63, 62, 64, 61
T_TRANSITION, T_COND_TRIGGER = 65, 68

P_NAME, P_PARENT = 4, 5
P_WIDTH, P_HEIGHT, P_CLIP, P_DEFAULT_SM = 7, 8, 196, 236
P_X, P_Y, P_ROT, P_SX, P_SY, P_OPACITY = 13, 14, 15, 16, 17, 18
P_BLEND_MODE = 23
P_IMAGE_ASSET_ID = 206
P_PATH_W, P_PATH_H = 20, 21
P_CLIP_SOURCE, P_CLIP_FILL_RULE, P_CLIP_VISIBLE = 92, 93, 94
P_ASSET_NAME, P_ASSET_ID, P_ASSET_H, P_ASSET_W, P_BYTES = 203, 204, 207, 208, 212
P_ANIM_NAME, P_FPS, P_DURATION, P_LOOP = 55, 56, 57, 59
P_OBJECT_ID, P_PROPERTY_KEY, P_FRAME, P_INTERP, P_KF_VALUE = 51, 53, 67, 68, 70
P_SM_NAME, P_SM_NUMBER_VALUE = 138, 140
P_ANIMATION_ID = 149
P_BLEND_INPUT, P_BLEND_ANIM_ID, P_BLEND_VALUE = 167, 165, 166
P_STATE_TO, P_TR_FLAGS, P_TR_DURATION, P_TR_EXIT = 151, 152, 158, 160
P_COND_INPUT = 155

UINT, DOUBLE, STRING, BOOL, BYTES = 'uint', 'double', 'string', 'bool', 'bytes'
FIELD = {
    P_NAME: STRING, P_PARENT: UINT, P_WIDTH: DOUBLE, P_HEIGHT: DOUBLE, P_CLIP: BOOL, P_DEFAULT_SM: UINT,
    P_X: DOUBLE, P_Y: DOUBLE, P_ROT: DOUBLE, P_SX: DOUBLE, P_SY: DOUBLE, P_OPACITY: DOUBLE,
    P_BLEND_MODE: UINT, P_IMAGE_ASSET_ID: UINT, P_PATH_W: DOUBLE, P_PATH_H: DOUBLE,
    P_CLIP_SOURCE: UINT, P_CLIP_FILL_RULE: UINT, P_CLIP_VISIBLE: BOOL,
    P_ASSET_NAME: STRING, P_ASSET_ID: UINT, P_ASSET_H: DOUBLE, P_ASSET_W: DOUBLE, P_BYTES: BYTES,
    P_ANIM_NAME: STRING, P_FPS: UINT, P_DURATION: UINT, P_LOOP: UINT,
    P_OBJECT_ID: UINT, P_PROPERTY_KEY: UINT, P_FRAME: UINT, P_INTERP: UINT, P_KF_VALUE: DOUBLE,
    P_SM_NAME: STRING, P_SM_NUMBER_VALUE: DOUBLE, P_ANIMATION_ID: UINT,
    P_BLEND_INPUT: UINT, P_BLEND_ANIM_ID: UINT, P_BLEND_VALUE: DOUBLE,
    P_STATE_TO: UINT, P_TR_FLAGS: UINT, P_TR_DURATION: UINT, P_TR_EXIT: UINT, P_COND_INPUT: UINT,
}
TF_EXIT_TIME, TF_EXIT_PERCENT = 1 << 2, 1 << 3
BLEND_SRC_OVER, BLEND_SCREEN = 3, 14


class Writer:
    def __init__(self):
        self.buf = bytearray()

    def varuint(self, v):
        v = int(v)
        assert v >= 0
        while True:
            b = v & 0x7F
            v >>= 7
            if v:
                self.buf.append(b | 0x80)
            else:
                self.buf.append(b)
                return

    def obj(self, type_key, props):
        self.varuint(type_key)
        for key, value in props:
            kind = FIELD[key]
            self.varuint(key)
            if kind == UINT:
                self.varuint(value)
            elif kind == DOUBLE:
                self.buf += struct.pack('<f', float(value))
            elif kind == STRING:
                data = value.encode('utf-8')
                self.varuint(len(data))
                self.buf += data
            elif kind == BOOL:
                self.buf.append(1 if value else 0)
            elif kind == BYTES:
                self.varuint(len(value))
                self.buf += value
        self.varuint(0)


# =====================================================================
# 絵を作る
# =====================================================================
logo = Image.open(LOGO_PATH).convert('RGBA')
W, H = logo.size
# アートボードの余白（ロゴ全体を動かす時に端が切れないようにするためのもの。今は目だけ動かすので 0）。
# ロゴの絵の 1 ピクセル = アートボードの 1 ピクセル（タイトル画面はこの比で描く大きさを決める）。
PAD_X, PAD_Y = 0, 0
AW, AH = W + PAD_X * 2, H + PAD_Y * 2
px = np.asarray(logo).astype(np.float32) / 255.0
lum = px[..., :3].mean(-1)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def to_image(rgba):
    return Image.fromarray((np.clip(rgba, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')


def bright_box(x0, y0, x1, y1, th):
    """箱の中の明るい所の外接矩形。"""
    ys, xs = np.nonzero(lum[y0:y1, x0:x1] > th)
    return x0 + xs.min(), y0 + ys.min(), x0 + xs.max() + 1, y0 + ys.max() + 1


def glow_sprite(size_w, size_h, color, power=2.2):
    """ぼかした丸（中心が明るい）。スクリーン合成で重ねる光。"""
    yy, xx = np.mgrid[0:size_h, 0:size_w].astype(np.float32)
    dx = (xx + 0.5 - size_w / 2) / (size_w / 2)
    dy = (yy + 0.5 - size_h / 2) / (size_h / 2)
    a = np.clip(1.0 - np.sqrt(dx * dx + dy * dy), 0.0, 1.0) ** power
    rgba = np.zeros((size_h, size_w, 4), np.float32)
    rgba[..., 0], rgba[..., 1], rgba[..., 2] = color[0] / 255, color[1] / 255, color[2] / 255
    rgba[..., 3] = a
    return to_image(rgba)


def star_sprite(size, color):
    """4本の光の筋（きらめき）。"""
    img = Image.new('L', (size, size), 0)
    d = ImageDraw.Draw(img)
    c = size / 2
    for w, l in ((size * 0.035, size * 0.5), (size * 0.02, size * 0.3)):
        d.polygon([(c, c - l), (c + w, c), (c, c + l), (c - w, c)], fill=255)
        d.polygon([(c - l * 0.75, c), (c, c - w), (c + l * 0.75, c), (c, c + w)], fill=255)
    img = img.filter(ImageFilter.GaussianBlur(size * 0.012))
    a = np.asarray(img).astype(np.float32) / 255
    a = np.maximum(a, np.asarray(glow_sprite(size, size, color, 3.0))[..., 3] / 255 * 0.8)
    rgba = np.zeros((size, size, 4), np.float32)
    rgba[..., 0], rgba[..., 1], rgba[..., 2] = color[0] / 255, color[1] / 255, color[2] / 255
    rgba[..., 3] = a
    return to_image(rgba)


assets = []   # (name, png bytes, w, h)


ASSET_IMAGES = []   # 書き出し用（PNG / PSD）


def add_asset(name, img):
    ASSET_IMAGES.append(img)
    png = io.BytesIO()
    img.save(png, format='PNG', optimize=True)
    assets.append((name, png.getvalue(), img.width, img.height))
    return len(assets) - 1


# ---- 元のロゴ ----
A_BASE = add_asset('logo', logo)

# ---- ゴーストの目 ----
EYES = {}
for side, box in (('L', (996, 288, 1028, 326)), ('R', (1032, 288, 1058, 326))):
    x0, y0, x1, y1 = bright_box(*box, 0.78)
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    pad = 5
    bx0, by0, bx1, by1 = int(x0 - pad), int(y0 - pad), int(x1 + pad), int(y1 + pad)
    crop = px[by0:by1, bx0:bx1].copy()
    # 目だけ（明るい所）を残した絵
    eye = crop.copy()
    eye[..., 3] *= smoothstep(0.25, 0.75, lum[by0:by1, bx0:bx1])
    # 目をふさぐ暗い布（目の周りの暗い色で塗った楕円）
    ring = px[by0 - 6:by1 + 6, bx0 - 6:bx1 + 6]
    dark = ring[lum[by0 - 6:by1 + 6, bx0 - 6:bx1 + 6] < 0.18][..., :3]
    color = np.median(dark, axis=0) if len(dark) else np.array([0.04, 0.03, 0.08])
    hh, ww = by1 - by0, bx1 - bx0
    yy, xx = np.mgrid[0:hh, 0:ww].astype(np.float32)
    d = np.sqrt(((xx + 0.5 - ww / 2) / (ww / 2)) ** 2 + ((yy + 0.5 - hh / 2) / (hh / 2)) ** 2)
    cover = np.zeros((hh, ww, 4), np.float32)
    cover[..., :3] = color
    cover[..., 3] = smoothstep(1.0, 0.8, d)
    EYES[side] = {
        'center': (cx, cy), 'size': (ww, hh),
        'eye': add_asset('eye_' + side, to_image(eye)),
        'cover': add_asset('eye_cover_' + side, to_image(cover)),
    }

# ---- ルーン文字（棺のまわりの光る記号） ----
RUNE_BOXES = [(1340, 485, 1395, 530), (1440, 480, 1490, 545), (1535, 455, 1580, 505), (1515, 560, 1575, 615), (1705, 385, 1745, 430)]
RUNES = []
for i, box in enumerate(RUNE_BOXES):
    x0, y0, x1, y1 = bright_box(*box, 0.75)
    pad = 6
    bx0, by0, bx1, by1 = int(x0 - pad), int(y0 - pad), int(x1 + pad), int(y1 + pad)
    crop = px[by0:by1, bx0:bx1].copy()
    crop[..., 3] *= smoothstep(0.45, 0.85, lum[by0:by1, bx0:bx1])
    crop[..., :3] = np.minimum(crop[..., :3] * 1.25 + 0.1, 1.0)
    RUNES.append({'center': ((bx0 + bx1) / 2, (by0 + by1) / 2), 'asset': add_asset('rune_%d' % i, to_image(crop))})

# ---- 光（ぼかした丸） ----
A_GLOW_EYE = add_asset('glow_eye', glow_sprite(96, 96, (215, 195, 255), 2.0))
A_GLOW_RUNE = add_asset('glow_rune', glow_sprite(96, 96, (140, 130, 255), 2.0))
A_GLOW_COFFIN = add_asset('glow_coffin', glow_sprite(160, 220, (120, 105, 255), 1.6))
A_GLOW_AURA = add_asset('glow_aura', glow_sprite(192, 192, (165, 130, 255), 1.8))
A_STAR = add_asset('star', star_sprite(128, (225, 215, 255)))

# ---- 光の帯で光らせる絵（石の文字の明るい所だけ白くしたもの。半分の大きさで持って2倍で貼る） ----
hl = np.zeros_like(px)
hl[..., :3] = 1.0
hl[..., 3] = px[..., 3] * smoothstep(0.3, 0.72, lum)
A_HIGHLIGHT = add_asset('shine_mask', to_image(hl).resize((W // 2, H // 2), Image.LANCZOS))

CROSS = bright_box(1625, 365, 1665, 420, 0.75)
CROSS_C = ((CROSS[0] + CROSS[2]) / 2, (CROSS[1] + CROSS[3]) / 2)
COFFIN_C = (1645, 425)
GHOST_HEAD = (1028, 300)


# =====================================================================
# 骨組み（Artboard のオブジェクト一覧。番号はアートボードが 0、続けて 1, 2, ...）
# Rive は一覧の後ろほど奥に描く → 手前のものから並べる。
# =====================================================================
components = []   # (typeKey, props dict)
ids = {}


def add(type_key, name, parent=0, **props):
    components.append((type_key, dict(name=name, parent=parent, **props)))
    ids[name] = len(components)
    return len(components)


def node(name, parent=0, x=0.0, y=0.0, **kw):
    return add(T_NODE, name, parent, x=x, y=y, **kw)


def image(name, parent, asset, x=0.0, y=0.0, blend=BLEND_SRC_OVER, **kw):
    return add(T_IMAGE, name, parent, x=x, y=y, asset=asset, blend=blend, **kw)


# 全体の入れ物（ロゴの中心が支点）。ロゴ全体は動かさない。
node('root', 0, AW / 2, AH / 2)
CONTENT = node('content', ids['root'], -W / 2, -H / 2)   # ここから下はロゴの絵のピクセル座標

# 光の帯（手前）: 帯の四角で切り抜いた「白い文字」をスクリーン合成
SHINE_BANDS = [('shineWide', 300.0, 0.55), ('shineNarrow', 110.0, 1.0)]
for name, width, strength in SHINE_BANDS:
    holder = node(name, CONTENT, W / 2, H / 2, opacity=strength)
    image(name + '#image', holder, A_HIGHLIGHT, sx=2.0, sy=2.0, blend=BLEND_SCREEN)
    band = node(name + '@band', CONTENT, -400.0, H / 2, rot=0.38)
    shape = add(T_SHAPE, name + '@shape', band)
    add(T_RECTANGLE, name + '@rect', shape, w=width, h=H * 2.2)
    add(T_CLIPPING_SHAPE, name + '@clip', holder, source=shape)

# 棺の十字のきらめき
node('star', CONTENT, CROSS_C[0], CROSS_C[1], opacity=0.0)
image('star#image', ids['star'], A_STAR, blend=BLEND_SCREEN)

# ルーン文字（光る記号と、その後ろの光）
for i, r in enumerate(RUNES):
    node('rune%d' % i, CONTENT, r['center'][0], r['center'][1], opacity=0.3)
    image('rune%d#image' % i, ids['rune%d' % i], r['asset'], blend=BLEND_SCREEN)
    image('rune%d#glow' % i, ids['rune%d' % i], A_GLOW_RUNE, blend=BLEND_SCREEN, sx=0.9, sy=0.9)

# 目の光（main で明滅 → blink で閉じた時に消す → 視線で目と一緒に動く）
for side in ('L', 'R'):
    e = EYES[side]
    node('eyeGlow' + side, CONTENT, e['center'][0], e['center'][1], opacity=0.55)
    node('eyeGlow%s@blink' % side, ids['eyeGlow' + side])
    node('eyeGlow%s@lookX' % side, ids['eyeGlow%s@blink' % side])
    node('eyeGlow%s@lookY' % side, ids['eyeGlow%s@lookX' % side])
    image('eyeGlow%s#image' % side, ids['eyeGlow%s@lookY' % side], A_GLOW_EYE, blend=BLEND_SCREEN)

# 目（切り出した目）。元の目は下の布でいつもふさぎ、この目を視線で動かし、まばたきで縦につぶす
for side in ('L', 'R'):
    e = EYES[side]
    node('eye' + side, CONTENT, e['center'][0], e['center'][1])
    node('eye%s@lookX' % side, ids['eye' + side])
    node('eye%s@lookY' % side, ids['eye%s@lookX' % side])
    image('eye%s#image' % side, ids['eye%s@lookY' % side], e['eye'])
for side in ('L', 'R'):
    e = EYES[side]
    node('cover' + side, CONTENT, e['center'][0], e['center'][1])
    image('cover%s#image' % side, ids['cover' + side], e['cover'])

# ゴーストのまわりの光・棺の光
node('aura', CONTENT, GHOST_HEAD[0], GHOST_HEAD[1] + 20, opacity=0.2)
image('aura#image', ids['aura'], A_GLOW_AURA, blend=BLEND_SCREEN, sx=1.6, sy=1.6)
node('coffinGlow', CONTENT, COFFIN_C[0], COFFIN_C[1], opacity=0.3)
image('coffinGlow#image', ids['coffinGlow'], A_GLOW_COFFIN, blend=BLEND_SCREEN, sx=1.3, sy=1.3)

# 元の絵（一番奥）
image('logo#image', CONTENT, A_BASE, W / 2, H / 2)

REST = {}   # (name, prop) -> 初期値
for type_key, p in components:
    if type_key == T_NODE:
        for prop, key in ((P_X, 'x'), (P_Y, 'y'), (P_ROT, 'rot'), (P_SX, 'sx'), (P_SY, 'sy'), (P_OPACITY, 'opacity')):
            REST[(p['name'], prop)] = p.get(key, 1.0 if key in ('sx', 'sy', 'opacity') else 0.0)


# =====================================================================
# アニメーション
#   各レイヤーが動かす値（Node 名, プロパティ）を決め、そのレイヤーのアニメーションは全部の値にキーを打つ。
#   値は「アニメーション名, 時間 → 値」の関数で決め、30fps で焼き込む。
# =====================================================================
def ease_out_back(t):
    t = min(max(t, 0.0), 1.0)
    c1 = 1.70158
    return 1 + (c1 + 1) * (t - 1) ** 3 + c1 * (t - 1) ** 2


def ease_in_out(t):
    t = min(max(t, 0.0), 1.0)
    return t * t * (3 - 2 * t)


def pulse(t, t0, rise, fall):
    """t0 から rise 秒で 1 へ、fall 秒で 0 へ戻る山。"""
    d = t - t0
    if d < 0:
        return 0.0
    if d < rise:
        return ease_in_out(d / rise)
    if d < rise + fall:
        return 1.0 - ease_in_out((d - rise) / fall)
    return 0.0


def wave(t, period, phase=0.0):
    """0〜1 をなめらかに行き来する（ループの長さで割り切れる周期を使う）。"""
    return 0.5 + 0.5 * math.sin(2 * math.pi * (t / period + phase))


IDLE_LEN = 6.0
RUNE_PHASE = [0.0, 0.37, 0.71, 0.18, 0.55]
RUNE_PERIOD = [3.0, 2.0, 3.0, 6.0, 2.0]


def rune_twinkle(i, t):
    return 0.25 + 0.75 * wave(t, RUNE_PERIOD[i], RUNE_PHASE[i]) ** 3


# ---- main: 光の明滅 ----
def main_value(anim, t, name, prop):
    if name.startswith('eyeGlow') and '@' not in name:
        if anim == 'intro':
            flash = pulse(t, 0.75, 0.12, 0.7)
            if prop == P_OPACITY:
                return 0.55 * ease_in_out((t - 0.7) / 0.3) + 0.45 * flash
            return 1.0 + 0.9 * flash
        if anim == 'select':
            flash = pulse(t, 0.0, 0.1, 0.9)
            return (0.55 + 0.45 * flash) if prop == P_OPACITY else 1.0 + 1.2 * flash
        breathe = wave(t, 3.0)
        return (0.42 + 0.22 * breathe) if prop == P_OPACITY else 0.95 + 0.1 * breathe
    if name.startswith('rune'):
        i = int(name[4:])
        if anim == 'intro':
            t0 = 0.9 + i * 0.12
            k = (t - t0) / 0.35
            pop = 0.0 if k <= 0 else ease_out_back(k)
            if prop == P_OPACITY:
                return min(1.0, max(0.0, k * 3)) * (1.0 - 0.75 * ease_in_out((t - 1.6) / 0.4))
            return max(pop, 0.0) * 1.0 + 0.4 * pulse(t, t0, 0.15, 0.3)
        if anim == 'select':
            flash = pulse(t, i * 0.05, 0.12, 0.8)
            base = rune_twinkle(i, 0.0)
            return (base + (1 - base) * flash) if prop == P_OPACITY else 1.0 + 0.5 * flash
        if prop == P_OPACITY:
            return rune_twinkle(i, t)
        return 0.92 + 0.16 * wave(t, RUNE_PERIOD[i], RUNE_PHASE[i])
    if name == 'coffinGlow':
        if anim == 'intro':
            return 0.3 * ease_in_out((t - 0.4) / 0.6) + 0.5 * pulse(t, 1.2, 0.15, 0.6)
        if anim == 'select':
            return 0.3 + 0.6 * pulse(t, 0.0, 0.1, 1.0)
        return 0.22 + 0.2 * wave(t, 3.0, 0.25)
    if name == 'aura':
        if anim == 'intro':
            return 0.2 * ease_in_out((t - 0.5) / 0.5) + 0.35 * pulse(t, 0.75, 0.12, 0.8)
        if anim == 'select':
            return 0.2 + 0.45 * pulse(t, 0.0, 0.1, 1.0)
        return 0.14 + 0.12 * wave(t, 6.0)
    if name == 'star':
        if anim == 'intro':
            k = pulse(t, 1.3, 0.12, 0.45)
        elif anim == 'select':
            k = pulse(t, 0.05, 0.1, 0.6)
        else:
            k = pulse(t, 2.4, 0.12, 0.5)
        if prop == P_OPACITY:
            return k
        if prop == P_ROT:
            return k * 0.6
        return 0.3 + 0.9 * k
    raise KeyError(name)


MAIN_TRACKS = []
for side in ('L', 'R'):
    MAIN_TRACKS += [('eyeGlow' + side, P_OPACITY), ('eyeGlow' + side, P_SX), ('eyeGlow' + side, P_SY)]
for i in range(len(RUNES)):
    MAIN_TRACKS += [('rune%d' % i, P_OPACITY), ('rune%d' % i, P_SX), ('rune%d' % i, P_SY)]
MAIN_TRACKS += [('coffinGlow', P_OPACITY), ('aura', P_OPACITY), ('star', P_OPACITY), ('star', P_ROT), ('star', P_SX), ('star', P_SY)]


# ---- blink: 目 ----
def eye_open(anim, t):
    """1: 開いている, 0: 閉じている。"""
    if anim == 'wake':
        if t < 0.7:
            return 0.0
        k = (t - 0.7) / 0.18
        return min(1.0, ease_out_back(k) if k < 1 else 1.0)

    def one(t0):
        d = t - t0
        if d < 0 or d > 0.22:
            return 1.0
        if d < 0.07:
            return 1 - d / 0.07
        if d < 0.11:
            return 0.0
        return (d - 0.11) / 0.11
    return min(one(2.0), one(4.3), one(4.58))


def blink_value(anim, t, name, prop):
    o = eye_open(anim, t)
    closed = o < 0.999
    if name.startswith('eye') and '@' not in name and not name.startswith('eyeGlow'):
        return max(0.08, min(o, 1.15)) if prop == P_SY else 1.0 + 0.1 * (1 - min(o, 1.0))
    if name.startswith('eyeGlow'):
        return 0.15 + 0.85 * min(max(o, 0.0), 1.0)
    raise KeyError(name)


BLINK_TRACKS = []
for side in ('L', 'R'):
    BLINK_TRACKS += [('eye' + side, P_SX), ('eye' + side, P_SY),
                     ('eyeGlow%s@blink' % side, P_OPACITY)]


# ---- shine: 光の帯 ----
SHINE_FROM, SHINE_TO = -350.0, W + 350.0


def shine_value(anim, t, name, prop):
    if anim == 'shine_intro':
        k = ease_in_out((t - 0.55) / 1.1)
    elif anim == 'shine_select':
        k = ease_in_out(t / 0.7)
    else:
        k = ease_in_out((t - 4.0) / 1.2)
    lag = 0.0 if 'Wide' in name else 0.03
    return SHINE_FROM + (SHINE_TO - SHINE_FROM) * min(max(k - lag, 0.0), 1.0) / (1.0 - lag)


SHINE_TRACKS = [(name + '@band', P_X) for name, _, _ in SHINE_BANDS]


animations = []   # (name, frames, loop, tracks, fn)
ANIM = {}


def add_animation(name, duration, loop, tracks, fn):
    ANIM[name] = len(animations)
    animations.append((name, max(int(round(duration * FPS)), 1), loop, tracks, fn))


add_animation('intro', 2.0, False, MAIN_TRACKS, main_value)
add_animation('idle', IDLE_LEN, True, MAIN_TRACKS, main_value)
add_animation('select', 1.2, False, MAIN_TRACKS, main_value)
# 視線: ゴーストの目（と目の光）だけがマウスを追う。lookX = 1（マウスが右）で右へ、lookY = 1（マウスが上）で上へ。
LOOK = {
    # (Node, プロパティ): (lookX = 1 の時の値, lookY = 1 の時の値)
    ('eyeL@lookX', P_X): (5.0, None), ('eyeR@lookX', P_X): (5.0, None),
    ('eyeGlowL@lookX', P_X): (5.0, None), ('eyeGlowR@lookX', P_X): (5.0, None),
    ('eyeL@lookY', P_Y): (None, -3.0), ('eyeR@lookY', P_Y): (None, -3.0),
    ('eyeGlowL@lookY', P_Y): (None, -3.0), ('eyeGlowR@lookY', P_Y): (None, -3.0),
}
LOOK_TRACKS = {axis: [k for k, v in LOOK.items() if v[axis] is not None] for axis in (0, 1)}


def look_fn(axis, amount):
    return lambda anim, t, name, prop: LOOK[(name, prop)][axis] * amount


for axis, label in ((0, 'lookX'), (1, 'lookY')):
    for tag, amount in (('neg', -1.0), ('zero', 0.0), ('pos', 1.0)):
        add_animation('%s_%s' % (label, tag), 0.2, True, LOOK_TRACKS[axis], look_fn(axis, amount))

add_animation('wake', 1.0, False, BLINK_TRACKS, blink_value)
add_animation('blink', 5.0, True, BLINK_TRACKS, blink_value)
add_animation('shine_intro', 1.8, False, SHINE_TRACKS, shine_value)
add_animation('shine_loop', 8.0, True, SHINE_TRACKS, shine_value)
add_animation('shine_select', 0.8, False, SHINE_TRACKS, shine_value)


def write_animation(w, anim):
    name, n, loop, tracks, fn = anim
    w.obj(T_LINEAR_ANIMATION, [(P_ANIM_NAME, name), (P_FPS, FPS), (P_DURATION, n), (P_LOOP, 1 if loop else 0)])
    by_node = {}
    for node_name, prop in tracks:
        by_node.setdefault(node_name, []).append(prop)
    for node_name, props in by_node.items():
        w.obj(T_KEYED_OBJECT, [(P_OBJECT_ID, ids[node_name])])
        for prop in props:
            vs = [fn(name, f / FPS, node_name, prop) for f in range(n + 1)]
            w.obj(T_KEYED_PROPERTY, [(P_PROPERTY_KEY, prop)])
            frames = [0] if max(vs) - min(vs) < 1e-5 else range(len(vs))
            for f in frames:
                w.obj(T_KEYFRAME_DOUBLE, [(P_FRAME, f), (P_INTERP, 1), (P_KF_VALUE, vs[f])])


# =====================================================================
# ステートマシン
# =====================================================================
INPUTS = [('intro', 'trigger'), ('select', 'trigger'), ('lookX', 'number'), ('lookY', 'number')]
INPUT_INDEX = {name: i for i, (name, _) in enumerate(INPUTS)}


def write_state_machine(w):
    w.obj(T_STATE_MACHINE, [(P_ANIM_NAME, 'TitleLogo')])
    for name, kind in INPUTS:
        if kind == 'number':
            w.obj(T_SM_NUMBER, [(P_SM_NAME, name), (P_SM_NUMBER_VALUE, 0.0)])
        else:
            w.obj(T_SM_TRIGGER, [(P_SM_NAME, name)])

    def layer(name, states):
        """states: (kind, props, transitions)。0: entry / 1: any / 2: exit の後に並べる。
        transitions: (行き先, flags, duration_ms, exit_time, trigger名 or None)"""
        w.obj(T_SM_LAYER, [(P_SM_NAME, name)])
        for kind, props, transitions in states:
            w.obj(kind, props)
            for to, flags, dur, exit_time, trigger in transitions:
                w.obj(T_TRANSITION, [(P_STATE_TO, to), (P_TR_FLAGS, flags), (P_TR_DURATION, dur), (P_TR_EXIT, exit_time)])
                if trigger:
                    w.obj(T_COND_TRIGGER, [(P_COND_INPUT, INPUT_INDEX[trigger])])

    def state(anim, transitions=()):
        return (T_ANIM_STATE, [(P_ANIMATION_ID, ANIM[anim])], list(transitions))

    done = TF_EXIT_TIME | TF_EXIT_PERCENT

    # main: 登場 → 待機（ループ）。決定でパッと光ってから待機へ。
    layer('main', [(T_ENTRY, [], [(3, 0, 0, 0, None)]),
                   (T_ANY, [], [(3, 0, 100, 0, 'intro'), (5, 0, 60, 0, 'select')]),
                   (T_EXIT, [], []),
                   state('intro', [(4, done, 300, 100, None)]),     # 3
                   state('idle'),                                     # 4
                   state('select', [(4, done, 300, 100, None)])])    # 5
    # blink: 目を開ける → まばたき（ループ）
    layer('blink', [(T_ENTRY, [], [(3, 0, 0, 0, None)]),
                    (T_ANY, [], [(3, 0, 0, 0, 'intro')]),
                    (T_EXIT, [], []),
                    state('wake', [(4, done, 0, 100, None)]),
                    state('blink')])
    # shine: 登場の光 → ときどき光る（ループ）。決定で速い光。
    # lookX / lookY: 入力の値で端の姿勢を混ぜる（ゴーストの視線と同じ作り）
    for axis in ('lookX', 'lookY'):
        w.obj(T_SM_LAYER, [(P_SM_NAME, axis)])
        w.obj(T_ENTRY, [])
        w.obj(T_TRANSITION, [(P_STATE_TO, 3), (P_TR_FLAGS, 0), (P_TR_DURATION, 0), (P_TR_EXIT, 0)])
        w.obj(T_ANY, [])
        w.obj(T_EXIT, [])
        w.obj(T_BLEND_1D, [(P_BLEND_INPUT, INPUT_INDEX[axis])])
        for tag, value in (('neg', -1.0), ('zero', 0.0), ('pos', 1.0)):
            w.obj(T_BLEND_ANIM_1D, [(P_BLEND_ANIM_ID, ANIM['%s_%s' % (axis, tag)]), (P_BLEND_VALUE, value)])

    layer('shine', [(T_ENTRY, [], [(3, 0, 0, 0, None)]),
                    (T_ANY, [], [(3, 0, 0, 0, 'intro'), (5, 0, 0, 0, 'select')]),
                    (T_EXIT, [], []),
                    state('shine_intro', [(4, done, 0, 100, None)]),
                    state('shine_loop'),
                    state('shine_select', [(4, done, 0, 100, None)])])


# =====================================================================
# ファイル
# =====================================================================
# =====================================================================
# パーツの書き出し（Ghost と同じく、PNG と レイヤー分けした PSD を置く）
# =====================================================================
def world_of(index):
    """component（1 始まり）の、アートボード上の位置・拡大・不透明度（親の Node をたどる。回転は使っていない）。"""
    x, y, sx, sy, op = 0.0, 0.0, 1.0, 1.0, 1.0
    chain = []
    while index:
        chain.append(components[index - 1][1])
        index = components[index - 1][1]['parent']
    for p in reversed(chain):
        x, y = x + p.get('x', 0.0) * sx, y + p.get('y', 0.0) * sy
        sx, sy = sx * p.get('sx', 1.0), sy * p.get('sy', 1.0)
        op *= p.get('opacity', 1.0)
    return x, y, sx, sy, op


def psd_layers():
    """PSD のレイヤー（下から順）。普段は見えないもの（不透明度 0・光の帯で切り抜くもの）は非表示にする。"""
    layers = []
    for i in reversed(range(len(components))):
        type_key, p = components[i]
        if type_key != T_IMAGE:
            continue
        x, y, sx, sy, op = world_of(i + 1)
        img = ASSET_IMAGES[p['asset']]
        if abs(sx - 1.0) > 1e-3 or abs(sy - 1.0) > 1e-3:
            img = img.resize((max(1, round(img.width * sx)), max(1, round(img.height * sy))), Image.LANCZOS)
        clipped = p['name'].startswith('shine')
        if clipped and not p['name'].startswith(SHINE_BANDS[0][0]):
            continue   # 光の帯の絵は2本とも同じなので、PSD には1枚だけ置く
        # Rive は表示中のレイヤーしか読み込まないので、全部表示にする。
        # 普段は見えないもの: 目の布と目（重ねると元と同じ見た目）・十字のきらめきは 100%、光の帯の絵は控えめに 20%。
        if clipped:
            opacity = 0.2
        elif op < 1e-3:
            opacity = 1.0
        else:
            opacity = op
        name = 'shine_mask' if clipped else p['name'].replace('#image', '').replace('#', '_')
        layers.append({
            'name': name,
            'image': img,
            'left': int(round(x - img.width / 2)), 'top': int(round(y - img.height / 2)),
            'opacity': opacity,
            'hidden': False,
            'screen': p['blend'] == BLEND_SCREEN,
        })
    return layers


def packbits_row(row):
    """1 行を PackBits（PSD の RLE）で縮める。row は uint8 の numpy 配列。"""
    n = len(row)
    out = bytearray()
    if n == 0:
        return bytes(out)
    change = np.flatnonzero(np.diff(row)) + 1
    starts = np.concatenate(([0], change))
    ends = np.concatenate((change, [n]))
    lit = bytearray()

    def flush():
        i = 0
        while i < len(lit):
            k = min(128, len(lit) - i)
            out.append(k - 1)
            out.extend(lit[i:i + k])
            i += k
        lit.clear()

    data = row.tobytes()
    for s0, e0 in zip(starts.tolist(), ends.tolist()):
        L = e0 - s0
        if L >= 3:
            flush()
            v = data[s0]
            while L > 0:
                k = min(128, L)
                if k == 1:
                    out.append(0)
                else:
                    out.append(257 - k)
                out.append(v)
                L -= k
        else:
            lit.extend(data[s0:e0])
    flush()
    return bytes(out)


def rle_channel(plane):
    """1 チャンネル（h x w）を RLE で。戻り値: (行ごとのバイト数の表, データ)。"""
    rows = [packbits_row(plane[y]) for y in range(plane.shape[0])]
    table = b''.join(struct.pack('>H', len(r)) for r in rows)
    return table, b''.join(rows)


def write_psd(path, layers):
    """パーツをレイヤーに分けた PSD を書く（外部ライブラリなし。8bit RGB・RLE 圧縮）。
    Photoshop が書くのと同じ形にそろえる（Rive などの読み込みが厳しいツールでも開けるように）:
      - ヘッダーは 4 チャンネル、レイヤー数は負（統合画像の 4 チャンネル目が透明度という印）
      - 画像リソースに解像度（72dpi）を入れる
      - レイヤーと統合画像は RLE（PackBits）で縮める
      - レイヤー名は Unicode 名（luni）も入れる
    キャンバスはアートボードと同じ大きさ（ロゴの周りに余白つき）。スクリーン合成のレイヤーは描画モードも「スクリーン」にする。"""
    be = lambda fmt, *v: struct.pack('>' + fmt, *v)

    def pad(b, n):
        return b + b'\0' * ((n - len(b) % n) % n)

    records = b''
    channel_data = b''
    for L in layers:
        a = np.asarray(L['image'].convert('RGBA'))
        h, w = a.shape[:2]
        left, top = L['left'], L['top']
        rec = be('iiii', top, left, top + h, left + w) + be('H', 4)
        for cid, ch in zip((-1, 0, 1, 2), (3, 0, 1, 2)):
            table, body = rle_channel(np.ascontiguousarray(a[..., ch]))
            blob = be('H', 1) + table + body          # 1 = RLE
            rec += be('hI', cid, len(blob))
            channel_data += blob
        name = L['name']
        nm = name.encode('ascii', 'replace')[:255]
        pascal = pad(bytes([len(nm)]) + nm, 4)
        uni = be('I', len(name)) + name.encode('utf-16-be')
        luni = b'8BIMluni' + be('I', len(pad(uni, 4))) + pad(uni, 4)
        extra = be('I', 0) + be('I', 0) + pascal + luni
        mode = b'scrn' if L['screen'] else b'norm'
        flags = 0x08 | (0x02 if L['hidden'] else 0)   # bit3: bit4 が有効, bit1: 非表示
        rec += b'8BIM' + mode + bytes([int(round(L['opacity'] * 255)), 0, flags, 0]) + be('I', len(extra)) + extra
        records += rec

    layer_info = be('h', -len(layers)) + records + channel_data
    layer_info = pad(layer_info, 2)
    layer_and_mask = be('I', len(layer_info)) + layer_info + be('I', 0)

    # 画像リソース: 解像度 72dpi（ResolutionInfo = 1005）
    res = be('IHHIHH', 72 << 16, 1, 1, 72 << 16, 1, 1)
    resources = b'8BIM' + be('H', 1005) + b'\0\0' + be('I', len(res)) + res

    # 統合画像は元のロゴ（光は足さない）。R, G, B, 透明度の順に RLE
    canvas = Image.new('RGBA', (AW, AH), (0, 0, 0, 0))
    canvas.paste(logo, (PAD_X, PAD_Y))
    la = np.asarray(canvas)
    tables, bodies = b'', b''
    for ch in (0, 1, 2, 3):
        t, d = rle_channel(np.ascontiguousarray(la[..., ch]))
        tables += t
        bodies += d

    data = (b'8BPS' + be('H', 1) + b'\0' * 6 + be('HIIHH', 4, AH, AW, 8, 3)
            + be('I', 0)
            + be('I', len(resources)) + resources
            + be('I', len(layer_and_mask)) + layer_and_mask
            + be('H', 1) + tables + bodies)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)
    print('wrote %s (%d layers, %dx%d, %.1f MB)' % (os.path.relpath(path, HERE), len(layers), AW, AH, len(data) / 1e6))


def write_parts():
    os.makedirs(PARTS_DIR, exist_ok=True)
    for (name, _, _, _), img in zip(assets, ASSET_IMAGES):
        if name == 'logo':
            continue   # 元の絵は同じフォルダの title_logo.png
        img.save(os.path.join(PARTS_DIR, name + '.png'), optimize=True)
    print('wrote Parts/ (%d png)' % (len(assets) - 1))
    write_psd(PSD_PATH, psd_layers())


def build():
    write_parts()
    w = Writer()
    w.buf += b'RIVE'
    w.varuint(RIVE_MAJOR)
    w.varuint(RIVE_MINOR)
    w.varuint(0)      # file id
    w.varuint(0)      # 知らないプロパティの一覧（使わないので空）

    w.obj(T_BACKBOARD, [])
    for i, (name, png, iw, ih) in enumerate(assets):
        w.obj(T_IMAGE_ASSET, [(P_ASSET_NAME, name), (P_ASSET_ID, i), (P_ASSET_W, iw), (P_ASSET_H, ih)])
        w.obj(T_FILE_ASSET_CONTENTS, [(P_BYTES, png)])

    w.obj(T_ARTBOARD, [(P_NAME, 'TitleLogo'), (P_WIDTH, AW), (P_HEIGHT, AH), (P_CLIP, False), (P_DEFAULT_SM, 0)])
    for type_key, p in components:
        base = [(P_NAME, p['name']), (P_PARENT, p['parent'])]
        xform = [(P_X, p.get('x', 0.0)), (P_Y, p.get('y', 0.0)), (P_ROT, p.get('rot', 0.0)),
                 (P_SX, p.get('sx', 1.0)), (P_SY, p.get('sy', 1.0)), (P_OPACITY, p.get('opacity', 1.0))]
        if type_key == T_NODE:
            w.obj(T_NODE, base + xform)
        elif type_key == T_IMAGE:
            w.obj(T_IMAGE, base + xform + [(P_BLEND_MODE, p['blend']), (P_IMAGE_ASSET_ID, p['asset'])])
        elif type_key == T_SHAPE:
            w.obj(T_SHAPE, base + xform)
        elif type_key == T_RECTANGLE:
            w.obj(T_RECTANGLE, base + [(P_PATH_W, p['w']), (P_PATH_H, p['h'])])
        elif type_key == T_CLIPPING_SHAPE:
            w.obj(T_CLIPPING_SHAPE, base + [(P_CLIP_SOURCE, p['source']), (P_CLIP_FILL_RULE, 0), (P_CLIP_VISIBLE, True)])
    for anim in animations:
        write_animation(w, anim)
    write_state_machine(w)

    with open(OUT_PATH, 'wb') as f:
        f.write(w.buf)
    print('wrote %s (%d bytes, %d images, %d components, %d animations)' % (
        os.path.basename(OUT_PATH), len(w.buf), len(assets), len(components), len(animations)))


if __name__ == '__main__':
    build()
