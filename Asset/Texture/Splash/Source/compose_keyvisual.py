# レンダリングした素材を、タイトル画面風のキービジュアル（1920x1080）に組む。
#   python compose_keyvisual.py <素材フォルダ> <出力.jpg> [layout名]
# テーマ: 「日差し（左上の太陽）と影（右下の夜）」の境目を、影の側へすべり込むゴースト。
#         背景に時計の文字盤（時間操作）、浮島ステージ、時の足場、ゴールの棺。
import sys, math, random, os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageChops

SRC, DST = sys.argv[1], sys.argv[2]
LAYOUT = sys.argv[3] if len(sys.argv) > 3 else 'A'
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../..'))
W, H = 1920, 1080
rnd = random.Random(8)
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)

def load(name): return Image.open(os.path.join(SRC, name)).convert('RGBA')
def crop(im): return im.crop(im.getbbox())
def fit(im, h=None, w=None):
    im = crop(im)
    if h: return im.resize((int(im.width * h / im.height), h), Image.LANCZOS)
    return im.resize((w, int(im.height * w / im.width)), Image.LANCZOS)
def glow_of(im, color, radius, strength=1.0):
    a = im.split()[3].point(lambda p: min(255, int(p * strength)))
    g = Image.new('RGBA', im.size, color + (0,)); g.putalpha(a)
    pad = radius * 3
    big = Image.new('RGBA', (im.width + pad * 2, im.height + pad * 2), (0, 0, 0, 0)); big.paste(g, (pad, pad), g)
    return big.filter(ImageFilter.GaussianBlur(radius)), pad
def paste_glow(base, im, pos, color, radius, strength=1.0):
    gl, pad = glow_of(im, color, radius, strength)
    base.alpha_composite(gl, (pos[0] - pad, pos[1] - pad))
def screen(base, layer):
    return ImageChops.screen(base.convert('RGB'), layer.convert('RGB')).convert('RGBA')

# ---------------- 背景: 左上の日差し → 右下の深い紫の夜（斜めの境目） ----------------
d = (xx / W) * 0.62 + (yy / H) * 0.38          # 0=左上 … 1=右下
sun_side = np.clip((0.42 - d) / 0.22, 0, 1)[..., None]
night = np.stack([0.05 + 0.10 * (1 - d), 0.02 + 0.03 * (1 - d), 0.13 + 0.16 * (1 - d)], -1)
night = night * (0.55 + 0.45 * (1 - np.clip(np.hypot(xx / W - 0.68, yy / H - 0.55) * 1.6, 0, 1)))[..., None]
sunc = np.stack([np.full_like(d, 1.0), 0.72 - 0.25 * d, 0.36 - 0.25 * d], -1)
bg = night * (1 - sun_side) + sunc * sun_side
# 星雲のもや
noise = Image.effect_noise((W // 8, H // 8), 64).resize((W, H), Image.BICUBIC).filter(ImageFilter.GaussianBlur(40))
nz = (np.asarray(noise).astype(np.float32) / 255 - 0.5) * 2
bg += (np.clip(nz, 0, 1) * (1 - sun_side[..., 0]) * 0.10)[..., None] * np.array([0.5, 0.3, 1.0])
# 星
for i in range(500):
    x, y = rnd.randrange(W), rnd.randrange(H)
    if sun_side[y, x, 0] < 0.05:
        b = rnd.uniform(0.3, 1.0) * (1 - sun_side[y, x, 0])
        bg[y, x] = np.maximum(bg[y, x], [0.8 * b, 0.8 * b, 1.0 * b])
img = Image.fromarray((np.clip(bg, 0, 1) * 255).astype(np.uint8)).convert('RGBA')

# 太陽（左上の角）と光の筋
sun_xy = (110, 70)
rays = Image.new('RGBA', (W, H), (0, 0, 0, 0)); rd = ImageDraw.Draw(rays)
for i in range(16):
    a0 = math.radians(-5 + i * 7 + rnd.uniform(-2, 2)); a1 = a0 + math.radians(rnd.uniform(1.2, 3.0))
    L = 2600
    rd.polygon([sun_xy, (sun_xy[0] + math.cos(a0) * L, sun_xy[1] + math.sin(a0) * L), (sun_xy[0] + math.cos(a1) * L, sun_xy[1] + math.sin(a1) * L)], fill=(255, 220, 150, rnd.randint(18, 45)))
rays = rays.filter(ImageFilter.GaussianBlur(6))
# 光の筋は影の側では消す
mask = Image.fromarray((np.clip(1.25 - d * 2.0, 0, 1) * 255).astype(np.uint8))
rays.putalpha(ImageChops.multiply(rays.split()[3], mask))
img.alpha_composite(rays)
sg = Image.new('RGBA', (W, H), (0, 0, 0, 0)); ImageDraw.Draw(sg).ellipse((sun_xy[0] - 330, sun_xy[1] - 330, sun_xy[0] + 330, sun_xy[1] + 330), fill=(255, 230, 170, 255))
img = screen(img, sg.filter(ImageFilter.GaussianBlur(90)))
ImageDraw.Draw(img).ellipse((sun_xy[0] - 150, sun_xy[1] - 150, sun_xy[0] + 150, sun_xy[1] + 150), fill=(255, 236, 190, 255))
ImageDraw.Draw(img).ellipse((sun_xy[0] - 120, sun_xy[1] - 120, sun_xy[0] + 120, sun_xy[1] + 120), fill=(255, 253, 245, 255))

# ---------------- 時計の文字盤（時間操作） ----------------
CL = {'A': (1300, 500, 460), 'B': (900, 560, 440)}[LAYOUT]
clock = Image.new('RGBA', (W, H), (0, 0, 0, 0)); cd = ImageDraw.Draw(clock)
cx, cy, R = CL
col = (190, 160, 255)
for r, wd, al in ((R, 5, 110), (R - 26, 2, 70), (R * 0.62, 2, 50)):
    cd.ellipse((cx - r, cy - r, cx + r, cy + r), outline=col + (al,), width=wd)
for i in range(60):
    a = math.radians(i * 6); big = i % 5 == 0
    r0, r1 = R - (60 if big else 40), R - 30
    cd.line((cx + math.cos(a) * r0, cy + math.sin(a) * r0, cx + math.cos(a) * r1, cy + math.sin(a) * r1), fill=col + ((120 if big else 60),), width=(6 if big else 2))
for a, ln, wd in ((math.radians(-70), R * 0.5, 10), (math.radians(20), R * 0.75, 6)):
    cd.line((cx, cy, cx + math.cos(a) * ln, cy + math.sin(a) * ln), fill=col + (90,), width=wd)
cd.ellipse((cx - 14, cy - 14, cx + 14, cy + 14), fill=col + (120,))
img.alpha_composite(clock.filter(ImageFilter.GaussianBlur(1.2)))
img.alpha_composite(clock.filter(ImageFilter.GaussianBlur(10)))

# ---------------- 浮島ステージ ----------------
isl = load('island.png')
if LAYOUT == 'A':
    isl = fit(isl, w=980); ip = (820, 300)
else:
    isl = fit(isl, w=700); ip = (1180, 400)
paste_glow(img, isl, ip, (120, 60, 255), 40, 0.6)
img.alpha_composite(isl, ip)

# ---------------- 時の足場・棺（まわりに浮かべる） ----------------
def put(name, w, pos, rot, glow):
    im = fit(load(name), w=w).rotate(rot, expand=True, resample=Image.BICUBIC)
    paste_glow(img, im, pos, glow, 22, 0.8); img.alpha_composite(im, pos)
if LAYOUT == 'A':
    put('ff.png', 220, (1620, 90), -12, (255, 140, 60))
    put('rw.png', 210, (760, 330), 14, (80, 140, 255))
    put('coffin.png', 120, (1690, 560), -8, (255, 60, 60))
else:
    put('ff.png', 210, (1610, 110), -12, (255, 140, 60))
    put('rw.png', 200, (170, 700), 14, (80, 140, 255))
    put('coffin.png', 115, (1690, 640), -8, (255, 60, 60))

# ---------------- 主人公のゴースト ----------------
hero = load('hero.png')
if LAYOUT == 'A':
    hero = fit(hero, h=640); hp = (1220, 330)
else:
    hero = fit(hero, h=650); hp = (900 - hero.width // 2, 300)
# 足元から伸びる影の尾
trail = Image.new('RGBA', (W, H), (0, 0, 0, 0)); td = ImageDraw.Draw(trail)
for i in range(26):
    t = i / 25
    x = hp[0] + hero.width * 0.5 - t * 520; y = hp[1] + hero.height * (0.7 + 0.1 * t)
    r = hero.width * 0.32 * (1 - t * 0.85)
    td.ellipse((x - r, y - r * 0.6, x + r, y + r * 0.6), fill=(110, 50, 220, int(90 * (1 - t))))
img.alpha_composite(trail.filter(ImageFilter.GaussianBlur(26)))
# ---------------- 霊気の粒・きらめき ----------------
lay = Image.new('RGBA', (W, H), (0, 0, 0, 0)); ld = ImageDraw.Draw(lay)
for i in range(90):
    x = rnd.gauss(hp[0] + hero.width * 0.4, 380); y = rnd.gauss(hp[1] + hero.height * 0.55, 260)
    if hp[0] + hero.width * 0.12 < x < hp[0] + hero.width * 0.88 and hp[1] < y < hp[1] + hero.height * 0.8: continue
    r = rnd.choice([2, 2, 3, 4, 6, 10]); c = rnd.randint(150, 255)
    ld.ellipse((x - r, y - r, x + r, y + r), fill=(int(c * 0.7), int(c * 0.45), c, rnd.randint(120, 230)))
img.alpha_composite(lay.filter(ImageFilter.GaussianBlur(1.6)))
spark = load('../../../Texture/MyGame/Effect/Fx2D_Sparkle.png') if False else None

paste_glow(img, hero, hp, (140, 70, 255), 55, 1.0)
paste_glow(img, hero, hp, (190, 140, 255), 14, 0.7)
img.alpha_composite(hero, hp)

# ---------------- ロゴ ----------------
logo = Image.open(os.path.join(ROOT, 'Asset/Puppet2D/TitleLogo/title_logo.png')).convert('RGBA')
if LAYOUT == 'A':
    logo = fit(logo, w=900); lp = (130, 600)
else:
    logo = fit(logo, w=860); lp = (W // 2 - 430 - 60, 18)
paste_glow(img, logo, lp, (90, 30, 200), 30, 0.9)
img.alpha_composite(logo, lp)

# ---------------- 仕上げ: 周辺減光 ----------------
a = np.asarray(img.convert('RGB')).astype(np.float32) / 255
v = np.hypot((xx / W - 0.5) * 1.1, yy / H - 0.5)
sunv = np.clip(1 - np.hypot(xx - sun_xy[0], yy - sun_xy[1]) / 700, 0, 1)
a *= (1 - np.clip(v - 0.42, 0, 1) * 0.9 * (1 - sunv))[..., None]
Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8)).save(DST, quality=93)
print('saved', DST)
