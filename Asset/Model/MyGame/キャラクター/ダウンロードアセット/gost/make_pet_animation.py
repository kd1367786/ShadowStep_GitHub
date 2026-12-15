# ステージセレクトのゴースト（Gost2.gltf）の「なでられ」モーションを作って、
# アニメーションだけの glTF（Gost2_Pet.gltf / Gost2_Pet.bin）として書き出す。
#
#   python make_pet_animation.py
#
# 元のモデルには、なでられた時に使えるモーションが無い（StageClear / Attack1 は体ごと回ってしまう）。
# そこで待機（Idle）をそのまま土台にして、その上へ次の動きを足す:
#   - 頭: 手にすり寄るように左右へ傾き（ロール）、少し首を振り、うなずくように小さく沈む
#   - 首・背骨: 頭について行くように、少し遅れて揺れる
#   - 裾（Xtra01 → Xtra0102）: 気持ちよさそうに、さらに遅れて大きく揺れる
# 角度はモデル空間の軸で決め、各ボーンの親の向きから、そのボーンのローカルの回転へ直す。
#
# もう1本、手の位置で動かす "PetStroke" も作る。これは時間で流すモーションではなく、
# 再生位置 = なでている手の左右の位置（先頭: 手が左端 / 末尾: 手が右端）として使う。
#   - 頭: 手に押されて、手の側へ傾き、顔も少し手の方を向く
#   - 首・背骨: 頭について曲がる
#   - 裾: 手と反対へ引きずられる
# 実行時は手の位置を ばね で追わせて再生位置を動かすので、少し遅れて揺り戻す。
#
# 実行時は sys_PersonaBackdrop が ModelData::ImportAnimationsFromGltf でこれらのクリップを足し、
# 背骨から上と裾だけへ、回転だけ重ねる（位置・ルートは触らない）。
# 角度の向き: モデル空間の +X が画面の右（カメラは -Z 側から見る）。
import json, math, os, struct

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, 'Gost2.gltf')
OUT_GLTF = os.path.join(HERE, 'Gost2_Pet.gltf')
OUT_BIN = os.path.join(HERE, 'Gost2_Pet.bin')
CLIP_NAME = 'Pet'
STROKE_CLIP_NAME = 'PetStroke'

# PetStroke の傾き（度）。手が右端の時の値。左端では符号が反対になる。
#                 (ロール, 首振り)   ロールは負で、上側（頭）/ 下側（裾）が +X（画面の右）へ動く
STROKE = {
    'Bip001 Spine':    (-6.0, 0.0),
    'Bip001 Neck':     (-8.0, 0.0),
    'Bip001 Head':     (-20.0, -5.0),
    # 裾は下へ垂れているので、同じ向きの回転で先が手と反対（画面の左）へ動く
    'Bip001 Xtra01':   (-14.0, 0.0),
    'Bip001 Xtra0102': (-18.0, 0.0),
}
STROKE_KEYS = 21
STROKE_DURATION = 1.0

# ---- 動きの設定（度）----
# 1周期は待機と同じ長さにして、待機の揺れと噛み合わせる。
MOTION = {
    #             (ロール振幅, ロール位相, 首振り振幅, 首振り位相, うなずき)
    'Bip001 Spine':    (7.0, 0.0, 3.0, 0.5, 0.0),
    'Bip001 Neck':     (7.0, -0.5, 2.0, 0.0, 0.0),
    'Bip001 Head':     (16.0, -1.0, 8.0, 0.8, 5.0),
    'Bip001 Xtra01':   (18.0, -1.6, 0.0, 0.0, 0.0),
    'Bip001 Xtra0102': (26.0, -2.3, 0.0, 0.0, 0.0),
}
FPS = 30


# ---------------- quaternion (x, y, z, w) ----------------
def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz)


def qconj(q):
    return (-q[0], -q[1], -q[2], q[3])


def qnorm(q):
    n = math.sqrt(sum(c * c for c in q)) or 1.0
    return tuple(c / n for c in q)


def qaxis(axis, deg):
    h = math.radians(deg) * 0.5
    s = math.sin(h)
    return (axis[0] * s, axis[1] * s, axis[2] * s, math.cos(h))


def qslerp(a, b, t):
    dot = sum(x * y for x, y in zip(a, b))
    if dot < 0.0:
        b = tuple(-c for c in b)
        dot = -dot
    if dot > 0.9995:
        return qnorm(tuple(x + (y - x) * t for x, y in zip(a, b)))
    th = math.acos(min(1.0, dot))
    s = math.sin(th)
    wa = math.sin((1 - t) * th) / s
    wb = math.sin(t * th) / s
    return tuple(wa * x + wb * y for x, y in zip(a, b))


# ---------------- glTF 読み込み ----------------
doc = json.load(open(SRC, encoding='utf-8'))
raw = open(os.path.join(HERE, doc['buffers'][0]['uri']), 'rb').read()


def accessor(i):
    a = doc['accessors'][i]
    bv = doc['bufferViews'][a['bufferView']]
    n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[a['type']]
    off = bv.get('byteOffset', 0) + a.get('byteOffset', 0)
    stride = bv.get('byteStride', 4 * n)
    return [struct.unpack_from('<' + 'f' * n, raw, off + k * stride) for k in range(a['count'])]


nodes = doc['nodes']
names = [n.get('name', '') for n in nodes]
index = {n: i for i, n in enumerate(names)}
parent = {}
for i, n in enumerate(nodes):
    for c in n.get('children', []):
        parent[c] = i

idle = next(a for a in doc['animations'] if a['name'] == 'Idle')
tracks = {}  # (node, path) -> (times, values, interp)
for ch in idle['channels']:
    s = idle['samplers'][ch['sampler']]
    tracks[(ch['target']['node'], ch['target']['path'])] = (
        [t[0] for t in accessor(s['input'])], accessor(s['output']), s.get('interpolation', 'LINEAR'))
duration = max(max(v[0]) for v in tracks.values())


def sample(node, path, t):
    rest = nodes[node].get('rotation' if path == 'rotation' else path, [0, 0, 0, 1] if path == 'rotation' else [0, 0, 0])
    tr = tracks.get((node, path))
    if not tr:
        return tuple(rest)
    times, values, interp = tr
    if t <= times[0] or interp == 'STEP' and t < times[-1]:
        if interp == 'STEP':
            k = max(i for i, x in enumerate(times) if x <= max(t, times[0]))
            return tuple(values[k])
        return tuple(values[0])
    if t >= times[-1]:
        return tuple(values[-1])
    k = max(i for i, x in enumerate(times) if x <= t)
    u = (t - times[k]) / max(times[k + 1] - times[k], 1e-6)
    if path == 'rotation':
        return qslerp(values[k], values[k + 1], u)
    return tuple(a + (b - a) * u for a, b in zip(values[k], values[k + 1]))


def world_rotation(node, t, memo):
    if node in memo:
        return memo[node]
    local = qnorm(sample(node, 'rotation', t))
    w = local if node not in parent else qmul(world_rotation(parent[node], t, memo), local)
    memo[node] = w
    return w


# ---------------- なでられモーションを作る ----------------
frames = int(round(duration * FPS))
times = [duration * i / frames for i in range(frames + 1)]
X, Y, Z = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)

rot_out = {name: [] for name in MOTION}
for t in times:
    p = 2.0 * math.pi * t / duration
    memo = {}
    for name, (roll, rollPh, yaw, yawPh, nod) in MOTION.items():
        ni = index[name]
        local = qnorm(sample(ni, 'rotation', t))
        pw = world_rotation(parent[ni], t, memo) if ni in parent else (0.0, 0.0, 0.0, 1.0)
        # モデル空間で足したい回転（ロール→首振り→うなずき）。うなずきは周期の倍で、軽く2回沈む。
        d = qmul(qaxis(Z, roll * math.sin(p + rollPh)),
                 qmul(qaxis(Y, yaw * math.sin(p + yawPh)),
                      qaxis(X, nod * (0.5 - 0.5 * math.cos(2.0 * p)))))
        # 親の向きの中で回すので、ローカルへ直す: local' = P^-1 * D * P * local
        newLocal = qnorm(qmul(qmul(qmul(qconj(pw), d), pw), local))
        # 前のキーと符号をそろえる（補間で遠回りしないように）
        if rot_out[name] and sum(a * b for a, b in zip(rot_out[name][-1], newLocal)) < 0:
            newLocal = tuple(-c for c in newLocal)
        rot_out[name].append(newLocal)

# 位置は待機のものをそのまま入れておく（実行時は回転だけ重ねるので、見た目には効かない）
trans_names = [names[n] for (n, path) in tracks if path == 'translation' and tracks[(n, path)][2] == 'LINEAR']
trans_out = {name: [sample(index[name], 'translation', t) for t in times] for name in trans_names}

# ---------------- PetStroke（手の位置で動かす）----------------
stroke_times = [STROKE_DURATION * i / (STROKE_KEYS - 1) for i in range(STROKE_KEYS)]
stroke_out = {name: [] for name in STROKE}
memo0 = {}
for i, t in enumerate(stroke_times):
    hand = -1.0 + 2.0 * i / (STROKE_KEYS - 1)  # -1: 手が左端, +1: 手が右端
    for name, (roll, yaw) in STROKE.items():
        ni = index[name]
        local = qnorm(sample(ni, 'rotation', 0.0))  # 待機の最初の姿勢を土台にする
        pw = world_rotation(parent[ni], 0.0, memo0) if ni in parent else (0.0, 0.0, 0.0, 1.0)
        d = qmul(qaxis(Z, roll * hand), qaxis(Y, yaw * hand))
        newLocal = qnorm(qmul(qmul(qmul(qconj(pw), d), pw), local))
        if stroke_out[name] and sum(a * b for a, b in zip(stroke_out[name][-1], newLocal)) < 0:
            newLocal = tuple(-c for c in newLocal)
        stroke_out[name].append(newLocal)

# ---------------- 書き出し ----------------
blob = bytearray()
accessors, views = [], []


def add(values, typ):
    n = {'SCALAR': 1, 'VEC3': 3, 'VEC4': 4}[typ]
    off = len(blob)
    for v in values:
        blob.extend(struct.pack('<' + 'f' * n, *(v if n > 1 else (v,))))
    views.append({'buffer': 0, 'byteOffset': off, 'byteLength': len(blob) - off})
    acc = {'bufferView': len(views) - 1, 'componentType': 5126, 'count': len(values), 'type': typ}
    if typ == 'SCALAR':
        acc['min'] = [min(values)]
        acc['max'] = [max(values)]
    accessors.append(acc)
    while len(blob) % 4:
        blob.append(0)
    return len(accessors) - 1


time_acc = add(times, 'SCALAR')
samplers, channels = [], []
stroke_time_acc = add(stroke_times, 'SCALAR')
stroke_samplers, stroke_channels = [], []
for name, values in stroke_out.items():
    stroke_samplers.append({'input': stroke_time_acc, 'output': add(values, 'VEC4'), 'interpolation': 'LINEAR'})
    stroke_channels.append({'sampler': len(stroke_samplers) - 1, 'target': {'node': index[name], 'path': 'rotation'}})
for name, values in rot_out.items():
    samplers.append({'input': time_acc, 'output': add(values, 'VEC4'), 'interpolation': 'LINEAR'})
    channels.append({'sampler': len(samplers) - 1, 'target': {'node': index[name], 'path': 'rotation'}})
for name, values in trans_out.items():
    samplers.append({'input': time_acc, 'output': add(values, 'VEC3'), 'interpolation': 'LINEAR'})
    channels.append({'sampler': len(samplers) - 1, 'target': {'node': index[name], 'path': 'translation'}})

out_nodes = []
for n in nodes:
    m = {k: n[k] for k in ('name', 'children', 'rotation', 'translation', 'scale') if k in n}
    out_nodes.append(m)

gltf = {
    'asset': {'version': '2.0', 'generator': 'make_pet_animation.py'},
    'scene': 0,
    'scenes': [{'nodes': doc['scenes'][0]['nodes']}],
    'nodes': out_nodes,
    'animations': [
        {'name': CLIP_NAME, 'samplers': samplers, 'channels': channels},
        {'name': STROKE_CLIP_NAME, 'samplers': stroke_samplers, 'channels': stroke_channels},
    ],
    'buffers': [{'uri': os.path.basename(OUT_BIN), 'byteLength': len(blob)}],
    'bufferViews': views,
    'accessors': accessors,
}
open(OUT_BIN, 'wb').write(bytes(blob))
with open(OUT_GLTF, 'w', encoding='utf-8') as f:
    json.dump(gltf, f, ensure_ascii=False, indent=1)
print(f'wrote {os.path.basename(OUT_GLTF)}: {CLIP_NAME} {duration:.2f}s ({len(times)} keys), '
      f'{STROKE_CLIP_NAME} {STROKE_DURATION:.2f}s ({STROKE_KEYS} keys)')
