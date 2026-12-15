# -*- coding: utf-8 -*-
"""Xbox コントローラーのボタン案内用の画像（グリフ）を作る。

  python Asset/Texture/UI/Pad/make_pad_glyphs.py

出力: このファイルと同じフォルダに pad_*.png。
ゲームの UI（濃い紫の板・明るい文字）に合わせて、暗い地に明るい縁と文字の絵にしている。
色はそのまま使う（描く側では白を掛けるだけ）。4 倍の大きさで描いて縮め、縁をなめらかにする。
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

OUT = Path(__file__).resolve().parent
SS = 4  # 縮小前の倍率

FONT_CANDIDATES = [
    "C:/Windows/Fonts/segoeuib.ttf",
    "C:/Windows/Fonts/arialbd.ttf",
]

# ゲームの UI に合わせた色
BASE_TOP = (52, 45, 82, 255)      # 板の上側
BASE_BOTTOM = (28, 23, 48, 255)   # 板の下側
RIM = (206, 196, 255, 255)        # 明るい縁
INK = (246, 244, 255, 255)        # 文字・記号
DIM = (120, 110, 160, 255)        # 使わない向き（十字キー）

FACE = {
    "a": ((108, 196, 74, 255), "A"),
    "b": ((236, 72, 64, 255), "B"),
    "x": ((64, 142, 238, 255), "X"),
    "y": ((246, 196, 58, 255), "Y"),
}


def font(px):
    for path in FONT_CANDIDATES:
        try:
            return ImageFont.truetype(path, px)
        except OSError:
            continue
    return ImageFont.load_default()


def canvas(w, h):
    return Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))


def finish(img, name, w, h):
    img = img.resize((w, h), Image.LANCZOS)
    img.save(OUT / name)
    print("wrote", name, w, h)


def gradient_fill(size, top, bottom):
    w, h = size
    grad = Image.new("RGBA", size)
    px = grad.load()
    for y in range(h):
        t = y / max(h - 1, 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(4))
        for x in range(w):
            px[x, y] = c
    return grad


def paste_shape(img, mask, top=BASE_TOP, bottom=BASE_BOTTOM):
    """mask（L）の形に、上が明るい縦グラデーションを貼る。"""
    fill = gradient_fill(img.size, top, bottom)
    img.paste(fill, (0, 0), mask)


def text_center(draw, cx, cy, text, px, color):
    f = font(px)
    box = draw.textbbox((0, 0), text, font=f)
    tw, th = box[2] - box[0], box[3] - box[1]
    draw.text((cx - tw / 2 - box[0], cy - th / 2 - box[1]), text, font=f, fill=color)


def ellipse_mask(size, box):
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).ellipse(box, fill=255)
    return m


# ---------------------------------------------------------------
# A / B / X / Y: 丸いボタン。暗い地に色の文字、色の縁。
# ---------------------------------------------------------------
def face_button(key):
    color, letter = FACE[key]
    W = 128
    img = canvas(W, W)
    S = W * SS
    pad = 4 * SS
    d = ImageDraw.Draw(img)
    # 影（少し下）
    d.ellipse((pad, pad + 3 * SS, S - pad, S - pad + 3 * SS), fill=(0, 0, 0, 90))
    paste_shape(img, ellipse_mask(img.size, (pad, pad, S - pad, S - pad)))
    d = ImageDraw.Draw(img)
    ring = 7 * SS
    d.ellipse((pad, pad, S - pad, S - pad), outline=color, width=ring)
    # 上半分のつや
    gloss = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(gloss).ellipse((pad + ring * 2, pad + ring, S - pad - ring * 2, S * 0.55), fill=(255, 255, 255, 26))
    img.alpha_composite(gloss)
    d = ImageDraw.Draw(img)
    text_center(d, S / 2, S / 2 + 1 * SS, letter, int(70 * SS), color)
    finish(img, f"pad_{key}.png", W, W)


# ---------------------------------------------------------------
# LB / RB: 肩のボタン。外側の上の角を大きく丸めた横長の板。
# ---------------------------------------------------------------
def bumper(side):
    W, H = 192, 112
    img = canvas(W, H)
    w, h = W * SS, H * SS
    pad = 5 * SS
    m = Image.new("L", img.size, 0)
    md = ImageDraw.Draw(m)
    md.rounded_rectangle((pad, pad, w - pad, h - pad), radius=22 * SS, fill=255)
    # 外側の上の角を大きく丸める（コントローラーの肩の形）
    big = 58 * SS
    if side == "l":
        md.rectangle((pad, pad, pad + big, pad + big), fill=0)
        md.pieslice((pad, pad, pad + big * 2, pad + big * 2), 180, 270, fill=255)
    else:
        md.rectangle((w - pad - big, pad, w - pad, pad + big), fill=0)
        md.pieslice((w - pad - big * 2, pad, w - pad, pad + big * 2), 270, 360, fill=255)
    shadow = Image.new("RGBA", img.size, (0, 0, 0, 0))
    shadow.paste((0, 0, 0, 90), (0, 3 * SS), m)
    img.alpha_composite(shadow)
    paste_shape(img, m)
    # 縁: 形を少し縮めたものとの差で描く
    edge = m.copy()
    inner = m.resize((w - 12 * SS, h - 12 * SS), Image.LANCZOS)
    hole = Image.new("L", img.size, 0)
    hole.paste(inner, (6 * SS, 6 * SS))
    from PIL import ImageChops
    edge = ImageChops.subtract(edge, hole)
    rim = Image.new("RGBA", img.size, RIM)
    img.paste(rim, (0, 0), edge)
    d = ImageDraw.Draw(img)
    text_center(d, w / 2, h / 2 + 2 * SS, "LB" if side == "l" else "RB", int(54 * SS), INK)
    finish(img, f"pad_{side}b.png", W, H)


# ---------------------------------------------------------------
# LT / RT: 引き金。上が丸く、下へ少しすぼまる縦長の形。
# ---------------------------------------------------------------
def trigger(side):
    W, H = 120, 140
    img = canvas(W, H)
    w, h = W * SS, H * SS
    pad = 6 * SS
    m = Image.new("L", img.size, 0)
    md = ImageDraw.Draw(m)
    top_r = (w - pad * 2) / 2
    # 上の半円
    md.pieslice((pad, pad, w - pad, pad + top_r * 2), 180, 360, fill=255)
    # 下へすぼまる台形 + 下の丸い角
    narrow = 10 * SS
    bottom = h - pad
    md.polygon([(pad, pad + top_r), (w - pad, pad + top_r), (w - pad - narrow, bottom - 18 * SS), (pad + narrow, bottom - 18 * SS)], fill=255)
    md.rounded_rectangle((pad + narrow, bottom - 40 * SS, w - pad - narrow, bottom), radius=18 * SS, fill=255)
    shadow = Image.new("RGBA", img.size, (0, 0, 0, 0))
    shadow.paste((0, 0, 0, 90), (0, 3 * SS), m)
    img.alpha_composite(shadow)
    paste_shape(img, m)
    from PIL import ImageChops
    inner = m.resize((w - 12 * SS, h - 12 * SS), Image.LANCZOS)
    hole = Image.new("L", img.size, 0)
    hole.paste(inner, (6 * SS, 6 * SS))
    edge = ImageChops.subtract(m, hole)
    img.paste(Image.new("RGBA", img.size, RIM), (0, 0), edge)
    d = ImageDraw.Draw(img)
    text_center(d, w / 2, h * 0.47, "LT" if side == "l" else "RT", int(50 * SS), INK)
    finish(img, f"pad_{side}t.png", W, H)


def round_base(W):
    img = canvas(W, W)
    S = W * SS
    pad = 4 * SS
    d = ImageDraw.Draw(img)
    d.ellipse((pad, pad + 3 * SS, S - pad, S - pad + 3 * SS), fill=(0, 0, 0, 90))
    paste_shape(img, ellipse_mask(img.size, (pad, pad, S - pad, S - pad)))
    d = ImageDraw.Draw(img)
    d.ellipse((pad, pad, S - pad, S - pad), outline=RIM, width=5 * SS)
    return img, S


# ---------------------------------------------------------------
# メニュー（≡）とビュー（重なった2つの四角）
# ---------------------------------------------------------------
def menu_button():
    img, S = round_base(128)
    d = ImageDraw.Draw(img)
    lw = 9 * SS
    for i in (-1, 0, 1):
        y = S / 2 + i * 20 * SS
        d.rounded_rectangle((S * 0.30, y - lw / 2, S * 0.70, y + lw / 2), radius=lw / 2, fill=INK)
    finish(img, "pad_menu.png", 128, 128)


def view_button():
    img, S = round_base(128)
    d = ImageDraw.Draw(img)
    s = 38 * SS
    lw = 7 * SS
    off = 11 * SS
    c = S / 2
    d.rounded_rectangle((c - s / 2 - off, c - s / 2 - off, c + s / 2 - off, c + s / 2 - off), radius=6 * SS, outline=INK, width=lw)
    d.rounded_rectangle((c - s / 2 + off, c - s / 2 + off, c + s / 2 + off, c + s / 2 + off), radius=6 * SS, fill=INK)
    finish(img, "pad_view.png", 128, 128)


# ---------------------------------------------------------------
# 十字キー。使う向きだけ明るくする。
# ---------------------------------------------------------------
def dpad(name, lit):
    W = 128
    img = canvas(W, W)
    S = W * SS
    c = S / 2
    arm = 38 * SS      # 腕の太さ
    reach = 58 * SS    # 中心から腕の先まで
    m = Image.new("L", img.size, 0)
    md = ImageDraw.Draw(m)
    r = 10 * SS
    md.rounded_rectangle((c - arm / 2, c - reach, c + arm / 2, c + reach), radius=r, fill=255)
    md.rounded_rectangle((c - reach, c - arm / 2, c + reach, c + arm / 2), radius=r, fill=255)
    shadow = Image.new("RGBA", img.size, (0, 0, 0, 0))
    shadow.paste((0, 0, 0, 90), (0, 3 * SS), m)
    img.alpha_composite(shadow)
    paste_shape(img, m)
    from PIL import ImageChops
    inner = m.resize((S - 10 * SS, S - 10 * SS), Image.LANCZOS)
    hole = Image.new("L", img.size, 0)
    hole.paste(inner, (5 * SS, 5 * SS))
    img.paste(Image.new("RGBA", img.size, RIM), (0, 0), ImageChops.subtract(m, hole))
    d = ImageDraw.Draw(img)
    # 各腕の三角（向き）
    tri = 13 * SS
    dist = 36 * SS
    dirs = {
        "up": [(c, c - dist - tri * 0.6), (c - tri, c - dist + tri * 0.5), (c + tri, c - dist + tri * 0.5)],
        "down": [(c, c + dist + tri * 0.6), (c - tri, c + dist - tri * 0.5), (c + tri, c + dist - tri * 0.5)],
        "left": [(c - dist - tri * 0.6, c), (c - dist + tri * 0.5, c - tri), (c - dist + tri * 0.5, c + tri)],
        "right": [(c + dist + tri * 0.6, c), (c + dist - tri * 0.5, c - tri), (c + dist - tri * 0.5, c + tri)],
    }
    for key, pts in dirs.items():
        d.polygon(pts, fill=INK if key in lit else DIM)
    finish(img, f"pad_{name}.png", W, W)


# ---------------------------------------------------------------
# スティック: 丸い台に指の当たる丸、まわりに4つの向き。
# ---------------------------------------------------------------
def stick(side):
    img, S = round_base(128)
    d = ImageDraw.Draw(img)
    c = S / 2
    tr = 30 * SS
    d.ellipse((c - tr, c - tr, c + tr, c + tr), fill=(70, 62, 108, 255), outline=INK, width=5 * SS)
    text_center(d, c, c + 1 * SS, "L" if side == "l" else "R", int(40 * SS), INK)
    tri = 8 * SS
    dist = 46 * SS
    for ang in range(4):
        if ang == 0:
            pts = [(c, c - dist - tri), (c - tri, c - dist + tri * 0.4), (c + tri, c - dist + tri * 0.4)]
        elif ang == 1:
            pts = [(c, c + dist + tri), (c - tri, c + dist - tri * 0.4), (c + tri, c + dist - tri * 0.4)]
        elif ang == 2:
            pts = [(c - dist - tri, c), (c - dist + tri * 0.4, c - tri), (c - dist + tri * 0.4, c + tri)]
        else:
            pts = [(c + dist + tri, c), (c + dist - tri * 0.4, c - tri), (c + dist - tri * 0.4, c + tri)]
        d.polygon(pts, fill=RIM)
    finish(img, f"pad_{side}s.png", 128, 128)


def main():
    for k in FACE:
        face_button(k)
    bumper("l")
    bumper("r")
    trigger("l")
    trigger("r")
    menu_button()
    view_button()
    dpad("dpad", {"up", "down", "left", "right"})
    dpad("dpad_ud", {"up", "down"})
    dpad("dpad_lr", {"left", "right"})
    stick("l")
    stick("r")


if __name__ == "__main__":
    main()
