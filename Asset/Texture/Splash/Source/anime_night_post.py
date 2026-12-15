import sys, random
import numpy as np
from PIL import Image, ImageFilter, ImageDraw
src, dst = sys.argv[1], sys.argv[2]; logo = sys.argv[3] if len(sys.argv) > 3 else None
im = Image.open(src).convert('RGB'); a = np.asarray(im).astype(np.float32) / 255
H, W, _ = a.shape
# bloom (moon, ghost, motes)
br = np.clip((a.max(2, keepdims=True) - 0.62) / 0.38, 0, 1) * a
b = Image.fromarray((br * 255).astype(np.uint8))
bl = sum(np.asarray(b.filter(ImageFilter.GaussianBlur(r))).astype(np.float32) / 255 * w for r, w in ((5, 0.6), (18, 0.55), (60, 0.5), (140, 0.35)))
bl *= np.array([0.95, 0.85, 1.0])
a = 1 - (1 - a) * (1 - np.clip(bl, 0, 1))
# purple bokeh particles like the title screen
rnd = random.Random(7)
lay = Image.new('RGB', (W, H)); d = ImageDraw.Draw(lay)
for i in range(70):
    x, y = rnd.uniform(0, W), rnd.uniform(0, H * 0.95); r = rnd.choice([2, 3, 3, 4, 6, 9, 14])
    c = int(rnd.uniform(90, 200)); d.ellipse((x - r, y - r, x + r, y + r), fill=(int(c * 0.6), int(c * 0.35), c))
lay = np.asarray(lay.filter(ImageFilter.GaussianBlur(2.2))).astype(np.float32) / 255
a = 1 - (1 - a) * (1 - lay * 0.75)
# deepen + purple grade + vignette
yy, xx = np.mgrid[0:H, 0:W]
v = np.sqrt(((xx / W) - 0.5) ** 2 * 1.2 + ((yy / H) - 0.48) ** 2)
a *= (1 - np.clip(v - 0.32, 0, 1) * 1.1)[..., None]
a = np.clip(a * np.array([0.98, 0.95, 1.03]), 0, 1)
out = Image.fromarray((a * 255).astype(np.uint8))
if logo:
    lg = Image.open(logo).convert('RGBA'); lw = int(W * float(sys.argv[6]) if len(sys.argv) > 6 else W * 0.5); lg = lg.resize((lw, int(lg.height * lw / lg.width)), Image.LANCZOS)
    x0, y0 = int(W * float(sys.argv[4])), int(H * float(sys.argv[5]))
    glow = Image.new('RGBA', out.size, (0, 0, 0, 0)); sh = Image.new('RGBA', lg.size, (60, 20, 140, 0)); sh.putalpha(lg.split()[3].point(lambda p: p * 0.85))
    glow.paste(sh, (x0, y0), sh); glow = glow.filter(ImageFilter.GaussianBlur(28))
    out = Image.alpha_composite(out.convert('RGBA'), glow); out = Image.alpha_composite(out, Image.new('RGBA', out.size, (0, 0, 0, 0)))
    out.paste(lg, (x0, y0), lg); out = out.convert('RGB')
out.save(dst, quality=93)
