# ゲーム中の効果音（プレイヤー・ギミック・UI）を合成して WAV (44.1kHz / 16bit / ステレオ) で書き出す。
# 時間操作の音（時間操作/make_time_se.py）と同じ作り方・同じ音色の系統にそろえてある。
#
#   python make_game_se.py
#
# 出力先はこのファイルのあるフォルダ（Asset/Sound/SE）の下。何度実行しても同じ音になる（乱数の種を固定）。
import math, os, wave
import numpy as np

SR = 44100
OUT = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(31)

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

def thump(sec, f0, f1, decay):
    # 低い衝撃。音程が下がりながら消える太鼓のような芯。
    t = t_axis(sec)
    f = f1 + (f0 - f1) * np.exp(-t * 30)
    return np.sin(2 * math.pi * np.cumsum(f) / SR) * np.exp(-t * decay)

def noise_burst(sec, lo, hi, decay, q=0.9):
    t = t_axis(sec)
    n = rng.standard_normal(len(t))
    return sweep_bp(n, lo, hi, q=q) * np.exp(-t * decay)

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

def write(rel, data, peak=0.85, widen=True):
    if data.ndim == 1:
        data = stereo_widen(data) if widen else np.stack([data, data], axis=1)
    m = np.max(np.abs(data)) or 1.0
    data = data / m * peak
    pcm = (np.clip(data, -1, 1) * 32767).astype('<i2')
    path = os.path.join(OUT, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(pcm.tobytes())
    print('wrote', rel, f'{len(data) / SR:.2f}s')

def make_loopable(x, fade_sec=0.25):
    f = int(fade_sec * SR)
    head = x[:f].copy(); tail = x[-f:]
    k = np.linspace(0, 1, f)
    out = x[:-f].copy()
    out[:f] = tail * (1 - k) + head * k
    return out

# ======================= プレイヤー =======================

# 被弾（敵の攻撃が当たった）: 鈍い衝撃 + 短いざらつき + 下がる音。Scene の "Player_Hit" が参照している。
sec = 0.45
y = thump(sec, 180, 60, 9.0) * 1.0
place(y, noise_burst(0.12, 2500, 900, 30) * 0.7, 0.0)
place(y, chirp(620, 240, 0.22, 0.8) * np.exp(-t_axis(0.22) * 9) * 0.35, 0.01)
write('Player/Hit.wav', y * env(sec, 0.001, 0.08), peak=0.9, widen=False)

# ジャンプ: 軽く上がる風切り + 小さな跳ねる音
sec = 0.28
y = noise_burst(sec, 700, 2600, 11, q=1.2) * 0.8
place(y, chirp(260, 520, 0.12, 0.7) * np.exp(-t_axis(0.12) * 18) * 0.35, 0.0)
write('Player/jump.wav', y * env(sec, 0.004, 0.08), peak=0.6)

# 着地: 柔らかい足音の「とん」
sec = 0.25
y = thump(sec, 140, 70, 22) * 0.9
place(y, noise_burst(0.08, 1200, 500, 45) * 0.5, 0.0)
write('Player/land.wav', y * env(sec, 0.001, 0.06), peak=0.65, widen=False)

# 日向に出た瞬間: じゅっと焼ける音 + 高い警告の響き
sec = 0.6
y = noise_burst(sec, 4500, 2500, 5.5, q=0.7) * 0.7
y *= 1 + 0.5 * np.sin(2 * math.pi * 31 * t_axis(sec))
place(y, bell(1760, 0.5, 7.0) * 0.25, 0.0)
write('Player/sun_burn.wav', y * env(sec, 0.003, 0.2), peak=0.6)

# ゲームオーバー: 下がっていく暗い和音 + 灰が散る音
sec = 1.8
t = t_axis(sec)
drop = 1.0 - 0.35 * (t / sec) ** 1.5
phase = np.cumsum(drop) / SR
chord = np.zeros(len(t))
for f, a in ((220.0, 1.0), (261.6, 0.7), (311.1, 0.6), (110.0, 0.8)):
    chord += a * np.sin(2 * math.pi * f * phase)
chord = biquad(chord * np.exp(-t * 1.4), 'lp', 1800)
ash = sweep_bp(rng.standard_normal(len(t)), 3000, 900, q=0.8) * np.exp(-((t - 0.5) / 0.35) ** 2) * 0.5
write('Player/gameover.wav', (chord * 0.6 + ash) * env(sec, 0.01, 0.4), peak=0.75)

# 現れる（ステージ開始・リトライ）: 下から上へ集まるきらめき
sec = 1.1
t = t_axis(sec)
y = sweep_bp(rng.standard_normal(len(t)), 600, 5000, q=1.5) * np.sin(math.pi * np.clip(t / sec, 0, 1)) ** 2 * 0.6
for i, f in enumerate((784, 988, 1175, 1568)):
    place(y, bell(f, 0.7, 5.0) * 0.18, 0.25 + i * 0.12)
write('Player/appear.wav', y * env(sec, 0.02, 0.25), peak=0.6)

# ======================= ギミック =======================

# 鍵を拾った: 明るい上昇アルペジオ
sec = 0.9
y = np.zeros(len(t_axis(sec)))
for i, f in enumerate((1046.5, 1318.5, 1568.0, 2093.0)):
    place(y, bell(f, 0.6, 5.5) * (0.5 - i * 0.05), i * 0.065)
place(y, noise_burst(0.3, 6000, 8000, 12) * 0.08, 0.0)
write('Gimmick/key_pickup.wav', y * env(sec, 0.001, 0.25), peak=0.7)

# 鍵で鎖・錠が外れた: 金属のガチャッ + 鎖が落ちるじゃらっ + 解放の鐘
sec = 1.2
y = np.zeros(len(t_axis(sec)))
place(y, bell(420, 0.35, 14.0, ((1, 1.0), (2.4, 0.7), (3.9, 0.5), (6.1, 0.3))) * 0.8, 0.0)
place(y, noise_burst(0.06, 3000, 3000, 60) * 0.6, 0.0)
for i in range(7):                       # じゃらじゃら
    place(y, bell(1900 + rng.uniform(-300, 300), 0.12, 30.0, ((1, 1.0), (2.7, 0.6))) * 0.25 * (1 - i / 8), 0.12 + i * 0.045 + rng.uniform(0, 0.02))
place(y, bell(1318.5, 0.8, 3.0) * 0.3, 0.32)
place(y, bell(1975.5, 0.8, 3.5) * 0.2, 0.36)
write('Gimmick/unlock.wav', y * env(sec, 0.001, 0.3), peak=0.75)

# 装置が起動した（日向で光る装置など）: 電源が入る上昇音 + うなり
sec = 1.0
t = t_axis(sec)
rise = chirp(110, 440, 0.6, 1.6) * np.sin(math.pi * np.clip(t_axis(0.6) / 0.6, 0, 1)) ** 0.6
hum = (np.sin(2 * math.pi * 220 * t) + 0.5 * np.sin(2 * math.pi * 330 * t)) * np.clip((t - 0.35) / 0.2, 0, 1) * np.exp(-np.clip(t - 0.55, 0, None) * 5)
y = hum * 0.3
place(y, rise * 0.5, 0.0)
place(y, bell(1318.5, 0.5, 6.0) * 0.3, 0.5)
place(y, noise_burst(0.2, 2000, 6000, 12) * 0.15, 0.45)
write('Gimmick/device_on.wav', y * env(sec, 0.01, 0.2), peak=0.65)

# 装置が止まった: 下がる音
sec = 0.6
y = chirp(440, 120, 0.5, 0.7) * np.exp(-t_axis(0.5) * 3.0) * 0.6
y = np.concatenate([y, np.zeros(len(t_axis(sec)) - len(y))])
write('Gimmick/device_off.wav', biquad(y, 'lp', 1500) * env(sec, 0.005, 0.15), peak=0.5)

# 中間地点: 暖かい鐘の和音
sec = 1.6
y = np.zeros(len(t_axis(sec)))
for i, f in enumerate((523.3, 659.3, 784.0, 1046.5)):
    place(y, bell(f, 1.4, 2.0) * 0.3, i * 0.03)
place(y, sweep_bp(rng.standard_normal(len(t_axis(0.8))), 1500, 6000, q=1.2) * np.sin(math.pi * t_axis(0.8) / 0.8) * 0.15, 0.0)
write('Gimmick/checkpoint.wav', y * env(sec, 0.002, 0.4), peak=0.65)

# 石の壁・足場が動き出す: 低い擦れる音
sec = 1.1
t = t_axis(sec)
grind = sweep_bp(rng.standard_normal(len(t)), 260, 180, q=0.8) * (0.7 + 0.3 * np.sin(2 * math.pi * 9 * t))
rumble = np.sin(2 * math.pi * 48 * t) * 0.5
y = (grind * 1.4 + rumble) * np.sin(math.pi * np.clip(t / sec, 0, 1)) ** 0.7
place(y, thump(0.3, 120, 50, 10) * 0.6, 0.0)
write('Gimmick/stone_move.wav', y * env(sec, 0.01, 0.25), peak=0.6)

# 木が伸びる（時間で成長）: 葉擦れ + ぐんと伸びる上昇音
sec = 1.2
t = t_axis(sec)
rustle = sweep_bp(rng.standard_normal(len(t)), 3000, 5000, q=0.7) * (0.5 + 0.5 * np.abs(np.sin(2 * math.pi * 6 * t))) * np.sin(math.pi * t / sec)
creak = chirp(140, 260, 1.0, 1.0) * np.sin(math.pi * np.clip(t_axis(1.0) / 1.0, 0, 1)) * 0.25
y = rustle * 0.5
place(y, creak, 0.05)
write('Gimmick/tree_grow.wav', y * env(sec, 0.02, 0.3), peak=0.55)

# ======================= 時間操作の補足 =======================

# 使えない時に押した（待ち中・回復待ち中）: 低い「ぶぶっ」
sec = 0.22
t = t_axis(sec)
buzz = np.sign(np.sin(2 * math.pi * 150 * t)) * 0.4 + np.sin(2 * math.pi * 300 * t) * 0.3
gate = ((t < 0.08) | ((t > 0.11) & (t < 0.19))).astype(float)
write('時間操作/time_denied.wav', biquad(buzz * gate, 'lp', 1400) * env(sec, 0.002, 0.03), peak=0.3, widen=False)

# ゲージが空になった: 力が抜ける下降音 + 鈍い鐘
sec = 0.9
y = chirp(880, 220, 0.6, 0.6) * np.exp(-t_axis(0.6) * 3.5) * 0.4
y = np.concatenate([y, np.zeros(len(t_axis(sec)) - len(y))])
place(y, bell(392, 0.8, 4.0) * 0.4, 0.05)
write('時間操作/time_gauge_empty.wav', y * env(sec, 0.003, 0.2), peak=0.6)

# ゲージが満タンに戻った: 短いきらり
sec = 0.6
y = np.zeros(len(t_axis(sec)))
place(y, bell(1568, 0.5, 6.0) * 0.4, 0.0)
place(y, bell(2093, 0.5, 6.0) * 0.3, 0.06)
write('時間操作/time_gauge_full.wav', y * env(sec, 0.001, 0.2), peak=0.5)

# ======================= UI =======================

# ポーズを開く / 閉じる
sec = 0.3
y = noise_burst(sec, 900, 2400, 14, q=1.1) * 0.5
place(y, bell(880, 0.25, 9.0) * 0.4, 0.02)
write('UI/pause_open.wav', y * env(sec, 0.003, 0.08), peak=0.5)

y = noise_burst(sec, 2400, 900, 14, q=1.1) * 0.5
place(y, bell(659.3, 0.25, 9.0) * 0.4, 0.02)
write('UI/pause_close.wav', y * env(sec, 0.003, 0.08), peak=0.5)
