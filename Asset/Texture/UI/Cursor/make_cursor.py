# -*- coding: utf-8 -*-
"""ゲーム用のマウスカーソル画像を作る。

  python Asset/Texture/UI/Cursor/make_cursor.py

出力: このフォルダに cursor_arrow.png（128x128）。
矢印の先（ホットスポット）は画像の左上から (HOT_X, HOT_Y) ピクセル。
エンジン側（EngineCore/Scr/Framework/Input/SoftwareCursor.cpp）の kHotspotU / kHotspotV と合わせる。
ゲームの UI に合わせた紫の矢印に明るい縁、どんな背景でも見えるよう外側に暗い影、
尾の側にうっすら幽霊の煙のような光をつける。
"""
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

OUT = Path(__file__).resolve().parent
SIZE = 128
SS = 4
HOT_X, HOT_Y = 14, 10

# 矢印の形（先端が原点、1.0 = 100px）
ARROW = [
    (0.00, 0.00),
    (0.00, 0.80),
    (0.20, 0.62),
    (0.34, 0.93),
    (0.48, 0.87),
    (0.35, 0.57),
    (0.60, 0.57),
]
SCALE = 100


def pts(scale, ox, oy):
    return [(ox + x * scale, oy + y * scale) for x, y in ARROW]


def main():
    S = SIZE * SS
    ox, oy = HOT_X * SS, HOT_Y * SS
    sc = SCALE * SS
    shape = Image.new("L", (S, S), 0)
    ImageDraw.Draw(shape).polygon(pts(sc, ox, oy), fill=255)

    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    # 尾の側の淡い光（幽霊の煙）
    glow = Image.new("L", (S, S), 0)
    gd = ImageDraw.Draw(glow)
    gd.ellipse((ox + 0.10 * sc, oy + 0.45 * sc, ox + 0.70 * sc, oy + 1.05 * sc), fill=150)
    glow = glow.filter(ImageFilter.GaussianBlur(14 * SS))
    img.paste((150, 110, 255, 255), (0, 0), glow.point(lambda v: int(v * 0.55)))

    # 外側の暗い影（明るい背景でも輪郭が見える）
    shadow = shape.filter(ImageFilter.MaxFilter(9 * 2 + 1)).filter(ImageFilter.GaussianBlur(3 * SS))
    shadow_off = Image.new("L", (S, S), 0)
    shadow_off.paste(shadow, (2 * SS, 3 * SS))
    img.paste((12, 6, 28, 255), (0, 0), shadow_off.point(lambda v: int(v * 0.75)))

    # 明るい縁（形を太らせたもの）
    rim = shape.filter(ImageFilter.MaxFilter(7 * 2 + 1))
    img.paste((236, 228, 255, 255), (0, 0), rim)

    # 中身: 上が明るい紫、下が濃い紫のグラデーション
    grad = Image.new("RGBA", (S, S))
    gp = grad.load()
    top, bottom = (190, 168, 255), (92, 62, 206)
    y0, y1 = oy, oy + 0.93 * sc
    for y in range(S):
        t = min(max((y - y0) / (y1 - y0), 0.0), 1.0)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,)
        for x in range(S):
            gp[x, y] = c
    img.paste(grad, (0, 0), shape)

    # 左の縁に沿ったつや
    gloss = Image.new("L", (S, S), 0)
    ImageDraw.Draw(gloss).polygon(
        [(ox + 0.05 * sc, oy + 0.14 * sc), (ox + 0.05 * sc, oy + 0.62 * sc), (ox + 0.16 * sc, oy + 0.52 * sc), (ox + 0.40 * sc, oy + 0.50 * sc)],
        fill=90)
    gloss = ImageChops.multiply(gloss, shape).filter(ImageFilter.GaussianBlur(2 * SS))
    img.paste((255, 255, 255, 255), (0, 0), gloss)

    # 先端の小さなきらめき
    spark = Image.new("L", (S, S), 0)
    sd = ImageDraw.Draw(spark)
    r = 5 * SS
    sd.ellipse((ox - r, oy - r, ox + r, oy + r), fill=200)
    spark = spark.filter(ImageFilter.GaussianBlur(3 * SS))
    img.paste((255, 255, 255, 255), (0, 0), spark.point(lambda v: int(v * 0.6)))

    img = img.resize((SIZE, SIZE), Image.LANCZOS)
    img.save(OUT / "cursor_arrow.png")
    print("wrote cursor_arrow.png hotspot", HOT_X, HOT_Y)


if __name__ == "__main__":
    main()
