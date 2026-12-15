# 時間操作の効果音を合成して WAV (44.1kHz / 16bit / ステレオ) で書き出す。
import math, os, wave
import numpy as np

SR = 44100
OUT = r'C:\3年\勉強用\新環境\ここから_19 - コピー\Asset\Sound\SE\時間操作'
rng = np.random.default_rng(1234)

def t_axis(sec): return np.arange(int(SR * sec)) / SR

def biquad(x, kind, f, q=0.707):
    w0 = 2 * math.pi * f / SR; c = math.cos(w0); s = math.sin(w0); a = s / (2 * q)
    if kind == 'lp':  b = [(1 - c) / 2, 1 - c, (1 - c) / 2]
    elif kind == 'hp': b = [(1 + c) / 2, -(1 + c), (1 + c) / 2]
    else:              b = [a, 0, -a]  # bandpass
    a0 = 1 + a; a1 = -2 * c; a2 = 1 - a
    b = [v / a0 for v in b]; a1 /= a0; a2 /= a0
    y = np.zeros_like(x); x1 = x2 = y1 = y2 = 0.0
    for i in range(len(x)):
        xi = x[i]; yi = b[0] * xi + b[1] * x1 + b[2] * x2 - a1 * y1 - a2 * y2
        y[i] = yi; x2, x1 = x1, xi; y2, y1 = y1, yi
    return y

def sweep_bp(x, f0, f1, q=2.0, block=256):
    # 中心周波数が動くバンドパス（ブロックごとに係数を更新）
    y = np.zeros_like(x); st = [0.0] * 4
    n = len(x)
    for start in range(0, n, block):
        k = start / max(n - 1, 1); f = f0 * (f1 / f0) ** k
        w0 = 2 * math.pi * f / SR; c = math.cos(w0); s = math.sin(w0); a = s / (2 * q)
        a0 = 1 + a; b0 = a / a0; b2 = -a / a0; a1 = -2 * c / a0; a2 = (1 - a) / a0
        x1, x2, y1, y2 = st
        for i in range(start, min(start + block, n)):
            xi = x[i]; yi = b0 * xi + b2 * x2 - a1 * y1 - a2 * y2
            y[i] = yi; x2, x1 = x1, xi; y2, y1 = y1, yi
        st = [x1, x2, y1, y2]
    return y

def chirp(f0, f1, sec, curve=1.0):
    t = t_axis(sec); k = (t / sec) ** curve
    f = f0 * (f1 / f0) ** k
    return np.sin(2 * math.pi * np.cumsum(f) / SR)

def bell(f, sec, decay=3.0, partials=((1, 1.0), (2.0, 0.5), (2.76, 0.35), (5.4, 0.15))):
    t = t_axis(sec); y = np.zeros_like(t)
    for ratio, amp in partials:
        y += amp * np.sin(2 * math.pi * f * ratio * t) * np.exp(-t * decay * (1 + ratio * 0.4))
    return y

def tick(sec=0.05, f=2600.0, bright=1.0):
    t = t_axis(sec)
    click = rng.standard_normal(len(t)) * np.exp(-t * 900)
    ping = np.sin(2 * math.pi * f * t) * np.exp(-t * 120) * 0.6 * bright
    body = np.sin(2 * math.pi * 900 * t) * np.exp(-t * 200) * 0.4
    return click * 0.5 + ping + body

def env(sec, attack, release, shape=2.0):
    t = t_axis(sec); n = len(t)
    e = np.ones(n)
    a = int(attack * SR); r = int(release * SR)
    if a > 0: e[:a] = (np.arange(a) / a) ** shape
    if r > 0: e[n - r:] *= (1 - np.arange(r) / r) ** shape
    return e

def place(dst, src, at):
    i = int(at * SR); j = min(len(dst), i + len(src))
    if i < len(dst): dst[i:j] += src[:j - i]

def stereo_widen(mono, delay_ms=9.0, amount=0.35):
    d = int(SR * delay_ms / 1000)
    l = mono.copy(); r = mono.copy()
    r[d:] = mono[d:] * (1 - amount) + mono[:-d] * amount
    l[d:] = mono[d:] * (1 - amount) - mono[:-d] * amount * 0.3
    return np.stack([l, r], axis=1)

def write(name, data, peak=0.85):
    if data.ndim == 1: data = stereo_widen(data)
    m = np.max(np.abs(data)) or 1.0
    data = data / m * peak
    pcm = (np.clip(data, -1, 1) * 32767).astype('<i2')
    os.makedirs(OUT, exist_ok=True)
    with wave.open(os.path.join(OUT, name), 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())
    print('wrote', name, f'{len(data) / SR:.2f}s')

def make_loopable(x, fade_sec=0.25):
    # 末尾を先頭へクロスフェードして、つなぎ目の無いループにする。
    f = int(fade_sec * SR)
    head = x[:f].copy(); tail = x[-f:]
    k = np.linspace(0, 1, f)
    out = x[:-f].copy()
    out[:f] = tail * (1 - k) + head * k
    return out

# 1) 巻き戻し開始: 逆再生のように膨らむ風 + 下がっていくテープ + 逆回しの鐘
sec = 1.0
t = t_axis(sec)
noise = rng.standard_normal(len(t))
swell = sweep_bp(noise, 900, 4200, q=1.6) * (t / sec) ** 3.0
swell[int(0.94 * SR):] *= np.linspace(1, 0, len(swell) - int(0.94 * SR)) ** 4
tape = chirp(1400, 260, 0.55, 0.7) * np.exp(-t_axis(0.55) * 2.5) * (1 + 0.15 * np.sin(2 * math.pi * 11 * t_axis(0.55)))
rev_bell = bell(988, 0.8, 4.0)[::-1] * 0.45
y = np.zeros(len(t))
y += swell * 1.0
place(y, rev_bell, 0.18)
place(y, tape * 0.35, 0.45)
write('time_rewind_start.wav', y * env(sec, 0.005, 0.03))

# 2) 早送り開始: 上がる風 + 上がる音 + きらっとした鐘
sec = 0.8
t = t_axis(sec)
noise = rng.standard_normal(len(t))
whoosh = sweep_bp(noise, 500, 6000, q=1.8) * np.sin(math.pi * np.clip(t / sec, 0, 1)) ** 1.5
rise = chirp(320, 1600, 0.45, 1.4) * np.sin(math.pi * np.clip(t_axis(0.45) / 0.45, 0, 1)) * 0.35
y = whoosh.copy()
place(y, rise, 0.0)
place(y, bell(1568, 0.5, 6.0) * 0.4, 0.38)
place(y, tick(0.05, 3200) * 0.5, 0.40)
write('time_forward_start.wav', y * env(sec, 0.01, 0.12))

# 3) 時間停止: テープが止まるように音程が落ちる和音 + 低い衝撃 + 鐘
sec = 1.6
t = t_axis(sec)
drop = np.exp(-t * 2.2)                 # 音程が 0 へ落ちていく
phase_scale = np.cumsum(drop) / SR
chord = np.zeros(len(t))
for f, a in ((261.6, 1.0), (329.6, 0.7), (392.0, 0.6), (523.3, 0.4)):
    chord += a * np.sin(2 * math.pi * f * phase_scale)
chord = biquad(chord * np.exp(-t * 1.6), 'lp', 2400)
boom = np.sin(2 * math.pi * 55 * t) * np.exp(-t * 3.5) + np.sin(2 * math.pi * 41 * t) * np.exp(-t * 2.5) * 0.6
y = chord * 0.55 + boom * 0.8
place(y, bell(1318.5, 1.3, 2.2) * 0.35, 0.02)
place(y, tick(0.06, 2200) * 0.7, 0.0)
write('time_stop.wav', y * env(sec, 0.002, 0.25))

# 4) 時間再開: すっと上がる音 + 柔らかい鐘
sec = 0.7
t = t_axis(sec)
rise = chirp(180, 900, 0.35, 1.2) * np.sin(math.pi * np.clip(t_axis(0.35) / 0.35, 0, 1))
air = sweep_bp(rng.standard_normal(len(t)), 800, 3500, q=1.4) * np.exp(-((t - 0.25) / 0.12) ** 2)
y = air * 0.8
place(y, rise * 0.4, 0.0)
place(y, bell(784, 0.5, 5.0) * 0.35, 0.28)
write('time_resume.wav', y * env(sec, 0.01, 0.15))

# 5) ダイアルのカチ
write('time_dial_tick.wav', tick(0.07, 2900) * env(0.07, 0.0005, 0.02), peak=0.7)

# 6) 巻き戻し中のループ: 逆回しの時計の音 + ゆらぐ低いうなり
sec = 2.25
t = t_axis(sec)
y = np.zeros(len(t))
for i in range(12):                      # 6回/秒の逆回しの秒針
    tk = tick(0.12, 2300 + (i % 2) * 300)[::-1] * 0.5
    place(y, tk, i / 6.0)
hum = sweep_bp(rng.standard_normal(len(t)), 300, 300, q=4.0) * 2.0 * (0.7 + 0.3 * np.sin(2 * math.pi * 1.5 * t))
flutter = np.sin(2 * math.pi * 110 * t + 0.8 * np.sin(2 * math.pi * 7 * t)) * 0.15
y += hum * 0.6 + flutter
write('time_loop_rewind.wav', make_loopable(y), peak=0.55)

# 7) 早送り中のループ: 速い秒針 + 風
sec = 2.25
t = t_axis(sec)
y = np.zeros(len(t))
for i in range(int(sec * 8)):
    place(y, tick(0.05, 3400) * 0.45, i / 8.0)
air = sweep_bp(rng.standard_normal(len(t)), 2500, 2500, q=0.9) * (0.6 + 0.4 * np.sin(2 * math.pi * 2 * t))
y += air * 0.5
write('time_loop_forward.wav', make_loopable(y), peak=0.5)

# 8) 時間停止中のループ: 止まった空気の低い響き + ゆっくりきらめく音
sec = 4.25
t = t_axis(sec)
drone = (np.sin(2 * math.pi * 55 * t) * 0.6 + np.sin(2 * math.pi * 82.5 * t) * 0.35
         + np.sin(2 * math.pi * 110 * t + 0.3 * np.sin(2 * math.pi * 0.25 * t)) * 0.2)
y = drone * (0.8 + 0.2 * np.sin(2 * math.pi * 0.25 * t))
for i, f in enumerate((1760, 2093, 1568, 2349)):
    place(y, bell(f, 1.2, 2.5) * 0.10, 0.2 + i * 1.0)
write('time_loop_pause.wav', make_loopable(y, 0.4), peak=0.5)
