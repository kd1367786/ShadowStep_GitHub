import sys, random
import numpy as np
from PIL import Image, ImageFilter, ImageDraw
src, dst = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGB'); a = np.asarray(im).astype(np.float32) / 255
H, W, _ = a.shape
# ゴーストの紫の光だけをにじませる（青>緑 の画素）
purple = np.clip((a[..., 2] - a[..., 1]) * 3.0, 0, 1)[..., None] * np.clip((a.max(2, keepdims=True) - 0.35) / 0.5, 0, 1)
b = Image.fromarray((np.clip(purple * a * 1.4, 0, 1) * 255).astype(np.uint8))
bl = sum(np.asarray(b.filter(ImageFilter.GaussianBlur(r))).astype(np.float32) / 255 * w for r, w in ((6, 0.5), (24, 0.45), (70, 0.35)))
a = 1 - (1 - a) * (1 - np.clip(bl, 0, 1))
# 紫の玉ボケ（タイトル画面と同じ）
rnd = random.Random(3); lay = Image.new('RGB', (W, H)); d = ImageDraw.Draw(lay)
for i in range(45):
    x, y = rnd.uniform(0, W), rnd.uniform(0, H); r = rnd.choice([2, 3, 3, 4, 5, 8, 12])
    c = int(rnd.uniform(80, 190)); d.ellipse((x - r, y - r, x + r, y + r), fill=(int(c * 0.6), int(c * 0.35), c))
lay = np.asarray(lay.filter(ImageFilter.GaussianBlur(2.0))).astype(np.float32) / 255
a = 1 - (1 - a) * (1 - lay * 0.6)
yy, xx = np.mgrid[0:H, 0:W]
v = np.sqrt(((xx / W) - 0.5) ** 2 * 1.1 + ((yy / H) - 0.5) ** 2)
a *= (1 - np.clip(v - 0.38, 0, 1) * 0.9)[..., None]
out = Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8))
if len(sys.argv) > 3:
    lg = Image.open(sys.argv[3]).convert('RGBA'); lw = int(W * float(sys.argv[6])); lg = lg.resize((lw, int(lg.height * lw / lg.width)), Image.LANCZOS)
    x0, y0 = int(W * float(sys.argv[4])), int(H * float(sys.argv[5]))
    glow = Image.new('RGBA', out.size, (0, 0, 0, 0)); sh = Image.new('RGBA', lg.size, (60, 20, 140, 0)); sh.putalpha(lg.split()[3].point(lambda p: p * 0.85))
    glow.paste(sh, (x0, y0), sh); glow = glow.filter(ImageFilter.GaussianBlur(28))
    out = Image.alpha_composite(out.convert('RGBA'), glow); out.paste(lg, (x0, y0), lg); out = out.convert('RGB')
out.save(dst, quality=93)
