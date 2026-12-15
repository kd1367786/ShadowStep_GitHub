# ステージセレクトの2Dゴースト（ふれあい）の効果音を合成して WAV (44.1kHz / 16bit / ステレオ) で書き出す。
# ../make_game_se.py と同じ作り方・同じ音色の系統にそろえてある。
#
#   python make_ghost_se.py
#
# 出力先はこのファイルのあるフォルダ。何度実行しても同じ音になる（乱数の種を固定）。
# 鳴らす側は cmp_PersonaBackdrop の「ふれあい」→「効果音」のパス。
import math, os, wave
import numpy as np

SR = 44100
OUT = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(57)

def t_axis(sec): return np.arange(int(SR * sec)) / SR

def chirp(f0, f1, sec, curve=1.0):
    t = t_axis(sec); k = (t / sec) ** curve
    f = f0 * (f1 / f0) ** k
    return np.sin(2 * math.pi * np.cumsum(f) / SR)

def bell(f, sec, decay=3.0, partials=((1, 1.0), (2.0, 0.5), (2.76, 0.35), (5.4, 0.15))):
    t = t_axis(sec); y = np.zeros_like(t)
    for ratio, amp in partials:
        y += amp * np.sin(2 * math.pi * f * ratio * t) * np.exp(-t * decay * (1 + ratio * 0.4))
    return y

def thump(sec, f0, f1, decay):
    t = t_axis(sec)
    f = f1 + (f0 - f1) * np.exp(-t * 30)
    return np.sin(2 * math.pi * np.cumsum(f) / SR) * np.exp(-t * decay)

def lowpass(x, f):
    # 1次のローパス。高い成分の角を丸めるだけ。
    a = math.exp(-2 * math.pi * f / SR)
    y = np.zeros_like(x); s = 0.0
    for i in range(len(x)):
        s = (1 - a) * x[i] + a * s
        y[i] = s
    return y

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

def write(name, data, peak=0.7, widen=True):
    if data.ndim == 1:
        data = stereo_widen(data) if widen else np.stack([data, data], axis=1)
    m = np.max(np.abs(data)) or 1.0
    data = data / m * peak
    pcm = (np.clip(data, -1, 1) * 32767).astype('<i2')
    path = os.path.join(OUT, name)
    with wave.open(path, 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())
    print('wrote', name, f'{len(data) / SR:.2f}s')

# つつく: 「ぷにっ」。上がる短い音 + 柔らかい芯
sec = 0.2
y = chirp(380, 760, 0.12, 0.6) * np.exp(-t_axis(0.12) * 22) * 0.8
y = np.concatenate([y, np.zeros(len(t_axis(sec)) - len(y))])
place(y, thump(0.15, 220, 120, 30) * 0.5, 0.0)
write('ghost_poke.wav', lowpass(y, 5000) * env(sec, 0.002, 0.05), peak=0.55)

# なでてハート: 「ぽわん」。高い鐘を2つ、そっと
sec = 0.45
y = np.zeros(len(t_axis(sec)))
place(y, bell(1318.5, 0.4, 7.0) * 0.5, 0.0)
place(y, bell(1760.0, 0.35, 8.0) * 0.35, 0.05)
write('ghost_heart.wav', y * env(sec, 0.004, 0.15), peak=0.35)

# ぷんぷん: 「むー」。揺れる低めの音を2つ、下がりながら
sec = 0.5
t = t_axis(sec)
f = np.where(t < 0.2, 330.0, 262.0) * (1 + 0.03 * np.sin(2 * math.pi * 22 * t))
saw = 2 * ((np.cumsum(f) / SR) % 1.0) - 1
gate = ((t > 0.0) & (t < 0.17)) | ((t > 0.22) & (t < 0.48))
y = lowpass(saw * gate, 1600)
write('ghost_grumpy.wav', y * env(sec, 0.006, 0.06), peak=0.4, widen=False)

# 大好き: 上がっていくきらきらの分散和音
sec = 1.1
y = np.zeros(len(t_axis(sec)))
for i, f in enumerate((1046.5, 1318.5, 1568.0, 2093.0)):
    place(y, bell(f, 0.7, 5.0) * (0.5 - i * 0.05), i * 0.09)
sparkle = rng.standard_normal(len(t_axis(0.6))) * np.exp(-t_axis(0.6) * 6) * 0.06
place(y, sparkle * np.sin(2 * math.pi * 6000 * t_axis(0.6)), 0.3)
write('ghost_love.wav', y * env(sec, 0.003, 0.3), peak=0.5)

# 飛び起きる: 「ひゃっ」。一気に上がる音 + 息の音
sec = 0.3
y = chirp(500, 1700, 0.16, 0.5) * np.exp(-t_axis(0.16) * 12) * 0.7
y = np.concatenate([y, np.zeros(len(t_axis(sec)) - len(y))])
breath = rng.standard_normal(len(t_axis(0.12))) * np.exp(-t_axis(0.12) * 25) * 0.25
place(y, lowpass(breath, 3000), 0.0)
write('ghost_wake.wav', y * env(sec, 0.002, 0.1), peak=0.5)

# 目が回る: 「ぽよよよ」。揺れながら下がる音
sec = 0.8
t = t_axis(sec)
f = 720 * (1 - 0.45 * t / sec) * (1 + 0.12 * np.sin(2 * math.pi * 9 * t))
y = np.sin(2 * math.pi * np.cumsum(f) / SR) * (0.6 + 0.4 * np.sin(2 * math.pi * 9 * t + 1.0))
write('ghost_dizzy.wav', y * env(sec, 0.01, 0.25), peak=0.4)

# なでる（こする手が折り返した時）: 布をなでるような、柔らかい「さっ」
sec = 0.22
t = t_axis(sec)
n = rng.standard_normal(len(t))
band = lowpass(n, 2200) - lowpass(n, 500)
shape = np.sin(np.pi * np.clip(t / sec, 0, 1)) ** 1.5
write('ghost_stroke.wav', band * shape, peak=0.28)
