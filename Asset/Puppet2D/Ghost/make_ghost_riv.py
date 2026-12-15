# -*- coding: utf-8 -*-
"""
ゴーストの Puppet2D データ（ghost.puppet.json + ghost_atlas.png）から、Rive のランタイム形式（ghost.riv）を作る。

    python make_ghost_riv.py

.riv の書き方は rive-runtime（MyLibrary/Rive/source/rive-runtime）の読み込み処理と生成済みヘッダー
（include/rive/generated/*_base.hpp の typeKey / PropertyKey）に合わせている。

作り:
  - 画像: パーツの絵を1枚ずつ PNG にして .riv の中へ埋め込む（ImageAsset + FileAssetContents）。
  - 骨組み: パーツごとに Node を重ねる（体・視線X・視線Y・表情・まばたき・口パクの「層」ごとに1段）。
    同じ値を別のステートマシンのレイヤーが取り合わないよう、レイヤーごとに動かす Node を分けている。
  - アニメーション: Puppet2D のパラメータとモーションを 30fps で計算し、Node の位置・回転・拡大・不透明度の
    キーフレームへ焼き込む（メッシュの曲げは Rive の Node では表せないので省く）。揺れもの（袖）も焼き込む。
  - ステートマシン "Ghost":
      入力  mood (Number: 0 普通 / 1 得意 / 2 喜び / 3 困り / 4 驚き / 5 考え中)
            talking (Bool) / panic (Bool) / lookX, lookY (Number: -1..1)
            appear / nod / happy / pointL / pointR / bye (Trigger)
      レイヤー body（待機と動き）/ face（表情）/ blink（まばたき）/ talk（口パク）/ lookX / lookY（視線のブレンド）
座標: Rive は左上が原点・+Y が下・回転は時計回りが正。Puppet2D（中心原点・+Y が上・反時計回りが正）から直す。
"""
import io
import json
import math
import os
import struct

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
RIG_PATH = os.path.join(HERE, 'ghost.puppet.json')
OUT_PATH = os.path.join(HERE, 'ghost.riv')

FPS = 30
PX = 2.0                 # キャンバス 1 単位 = 2 ピクセル（アトラスの絵と同じ細かさ）
RIVE_MAJOR, RIVE_MINOR = 7, 5

# ---- rive-runtime の typeKey / propertyKey ----
T_BACKBOARD, T_ARTBOARD, T_NODE, T_IMAGE = 23, 1, 2, 100
T_IMAGE_ASSET, T_FILE_ASSET_CONTENTS = 105, 106
T_LINEAR_ANIMATION, T_KEYED_OBJECT, T_KEYED_PROPERTY, T_KEYFRAME_DOUBLE = 31, 25, 26, 30
T_STATE_MACHINE, T_SM_NUMBER, T_SM_BOOL, T_SM_TRIGGER, T_SM_LAYER = 53, 56, 59, 58, 57
T_ENTRY, T_ANY, T_EXIT, T_ANIM_STATE, T_BLEND_1D, T_BLEND_ANIM_1D = 63, 62, 64, 61, 76, 75
T_TRANSITION, T_COND_TRIGGER, T_COND_BOOL, T_COND_NUMBER = 65, 68, 71, 70

P_NAME, P_PARENT = 4, 5
P_WIDTH, P_HEIGHT, P_CLIP, P_DEFAULT_SM = 7, 8, 196, 236
P_X, P_Y, P_ROT, P_SX, P_SY, P_OPACITY = 13, 14, 15, 16, 17, 18
P_IMAGE_ASSET_ID = 206
P_ASSET_NAME, P_ASSET_ID, P_ASSET_H, P_ASSET_W, P_BYTES = 203, 204, 207, 208, 212
P_ANIM_NAME, P_FPS, P_DURATION, P_LOOP = 55, 56, 57, 59
P_OBJECT_ID, P_PROPERTY_KEY, P_FRAME, P_INTERP, P_KF_VALUE = 51, 53, 67, 68, 70
P_SM_NAME, P_SM_NUMBER_VALUE, P_SM_BOOL_VALUE = 138, 140, 141
P_ANIMATION_ID, P_BLEND_INPUT, P_BLEND_ANIM_ID, P_BLEND_VALUE = 149, 167, 165, 166
P_STATE_TO, P_TR_FLAGS, P_TR_DURATION, P_TR_EXIT = 151, 152, 158, 160
P_COND_INPUT, P_COND_OP, P_COND_VALUE = 155, 156, 157

# 値の種類（core_registry.hpp の propertyFieldId と同じ分け方）
UINT, DOUBLE, STRING, BOOL, BYTES = 'uint', 'double', 'string', 'bool', 'bytes'
FIELD = {
    P_NAME: STRING, P_PARENT: UINT, P_WIDTH: DOUBLE, P_HEIGHT: DOUBLE, P_CLIP: BOOL, P_DEFAULT_SM: UINT,
    P_X: DOUBLE, P_Y: DOUBLE, P_ROT: DOUBLE, P_SX: DOUBLE, P_SY: DOUBLE, P_OPACITY: DOUBLE,
    P_IMAGE_ASSET_ID: UINT, P_ASSET_NAME: STRING, P_ASSET_ID: UINT, P_ASSET_H: DOUBLE, P_ASSET_W: DOUBLE,
    P_BYTES: BYTES, P_ANIM_NAME: STRING, P_FPS: UINT, P_DURATION: UINT, P_LOOP: UINT,
    P_OBJECT_ID: UINT, P_PROPERTY_KEY: UINT, P_FRAME: UINT, P_INTERP: UINT, P_KF_VALUE: DOUBLE,
    P_SM_NAME: STRING, P_SM_NUMBER_VALUE: DOUBLE, P_SM_BOOL_VALUE: BOOL,
    P_ANIMATION_ID: UINT, P_BLEND_INPUT: UINT, P_BLEND_ANIM_ID: UINT, P_BLEND_VALUE: DOUBLE,
    P_STATE_TO: UINT, P_TR_FLAGS: UINT, P_TR_DURATION: UINT, P_TR_EXIT: UINT,
    P_COND_INPUT: UINT, P_COND_OP: UINT, P_COND_VALUE: DOUBLE,
}

# StateTransitionFlags
TF_EXIT_TIME, TF_EXIT_PERCENT = 1 << 2, 1 << 3
# TransitionConditionOp
OP_EQUAL, OP_NOT_EQUAL = 0, 1


# =====================================================================
# 書き出し
# =====================================================================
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
        """props: [(propertyKey, value)]。既定値と同じものも書いてよい。"""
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
# Puppet2D のリグを読む
# =====================================================================
rig = json.load(open(RIG_PATH, encoding='utf-8'))
PARAMS = {p['id']: p for p in rig['parameters']}
DEFAULTS = {p['id']: p['default'] for p in rig['parameters']}
PARTS = rig['parts']
PART_INDEX = {p['id']: i for i, p in enumerate(PARTS)}
MOTIONS = {m['name']: m for m in rig['motions']}
EXPRESSIONS = {e['name']: e['values'] for e in rig['expressions']}

# パラメータを、それを動かすステートマシンのレイヤーへ割り当てる（Node の段）
LAYER_OF_PARAM = {}
for name in ('BodyX', 'BodyY', 'Float', 'AngleZ', 'ArmL', 'ArmR', 'ArmSwayL', 'ArmSwayR', 'Breath', 'Glow', 'Hem', 'HemBack'):
    LAYER_OF_PARAM[name] = 'body'
for name in ('AngleX', 'EyeBallX'):
    LAYER_OF_PARAM[name] = 'lookX'
for name in ('AngleY', 'EyeBallY'):
    LAYER_OF_PARAM[name] = 'lookY'
for name in ('EyeSmile', 'Worry', 'Surprise', 'Cheek', 'MouthForm', 'Sweat'):
    LAYER_OF_PARAM[name] = 'face'
for name in ('EyeOpenL', 'EyeOpenR'):
    LAYER_OF_PARAM[name] = 'blink'
LAYER_OF_PARAM['MouthOpen'] = 'talk'
LAYERS = ['body', 'lookX', 'lookY', 'face', 'blink', 'talk']


def sample_key(key, v):
    vals, frames = key['values'], key['frames']
    if v <= vals[0]:
        return frames[0]
    if v >= vals[-1]:
        return frames[-1]
    for i in range(1, len(vals)):
        if v > vals[i]:
            continue
        t = (v - vals[i - 1]) / max(vals[i] - vals[i - 1], 1e-6)
        a, b = frames[i - 1], frames[i]
        out = {}
        for k in ('x', 'y', 'rot', 'sx', 'sy', 'opacity'):
            d = 1.0 if k in ('sx', 'sy', 'opacity') else 0.0
            out[k] = a.get(k, d) + (b.get(k, d) - a.get(k, d)) * t
        return out
    return frames[-1]


def local_for_layer(part, layer, values):
    """パーツの、あるレイヤーのパラメータだけによる変形（Puppet2D の足し算・掛け算と同じ）。"""
    acc = {'x': 0.0, 'y': 0.0, 'rot': 0.0, 'sx': 1.0, 'sy': 1.0, 'opacity': 1.0}
    for key in part.get('keys', []):
        if LAYER_OF_PARAM.get(key['param']) != layer:
            continue
        v = values.get(key['param'], DEFAULTS[key['param']])
        f = sample_key(key, v)
        acc['x'] += f.get('x', 0.0)
        acc['y'] += f.get('y', 0.0)
        acc['rot'] += f.get('rot', 0.0)
        acc['sx'] *= f.get('sx', 1.0)
        acc['sy'] *= f.get('sy', 1.0)
        acc['opacity'] *= f.get('opacity', 1.0)
    return acc


def part_layers(part):
    return sorted({LAYER_OF_PARAM[k['param']] for k in part.get('keys', []) if k['param'] in LAYER_OF_PARAM}, key=LAYERS.index)


def clamp_param(name, v):
    p = PARAMS[name]
    lo, hi = min(p['min'], p['max']), max(p['min'], p['max'])
    return min(max(v, lo), hi)


# =====================================================================
# 骨組み（Artboard のオブジェクト一覧）
# =====================================================================
ART = int(round(rig['canvas'][0] * PX))   # 1024
components = []   # (typeKey, props, info)


def to_art(x, y):
    return ((x + rig['canvas'][0] / 2) * PX, (rig['canvas'][1] / 2 - y) * PX)


# パーツごとに Node を段にして積む: <id>（親の支点からの位置） → <id>@lookX → ... → 画像
chain = {}        # part id -> {layer: component index}（'base' は一番外の Node）
deepest = {}      # part id -> 子をぶら下げる component index
pivot_of = {}
for part in PARTS:
    rect = part.get('rect', [0, 0, 0, 0])
    px, py = part.get('pivot', rect[:2])
    pivot_of[part['id']] = (px, py)
    parent = part.get('parent')
    if parent:
        qx, qy = pivot_of[parent]
        x, y = (px - qx) * PX, -(py - qy) * PX
        parent_index = deepest[parent]
    else:
        x, y = to_art(px, py)
        parent_index = 0
    layers = part_layers(part)
    chain[part['id']] = {}
    idx = len(components) + 1
    components.append((T_NODE, {'name': part['id'], 'parent': parent_index, 'x': x, 'y': y}, None))
    chain[part['id']]['base'] = idx
    last = idx
    for layer in layers:
        idx = len(components) + 1
        components.append((T_NODE, {'name': part['id'] + '@' + layer, 'parent': last, 'x': 0.0, 'y': 0.0}, None))
        chain[part['id']][layer] = idx
        last = idx
    deepest[part['id']] = last

# 画像（Rive は一覧の後ろほど奥に描く → 手前のパーツから並べる）
atlas = Image.open(os.path.join(HERE, 'ghost_atlas.png')).convert('RGBA')
assets = []        # (name, png bytes, w, h)
textured = [p for p in PARTS if p.get('texture')]
draw_order = sorted(range(len(textured)), key=lambda i: textured[i]['order'])   # 奥 → 手前（安定）
for i in reversed(draw_order):
    part = textured[i]
    u0, v0, u1, v1 = part['uv']
    W, H = atlas.size
    crop = atlas.crop((round(u0 * W), round(v0 * H), round(u1 * W), round(v1 * H)))
    png = io.BytesIO()
    crop.save(png, format='PNG', optimize=True)
    asset_id = len(assets)
    assets.append((part['id'], png.getvalue(), crop.width, crop.height))
    cx, cy, w, h = part['rect']
    px, py = pivot_of[part['id']]
    components.append((T_IMAGE, {'name': part['id'] + '#image', 'parent': deepest[part['id']],
                                 'x': (cx - px) * PX, 'y': -(cy - py) * PX, 'asset': asset_id}, None))


def set_rest(values):
    """既定のパラメータでの姿勢を、各 Node の初期値へ入れる。"""
    for part in PARTS:
        for layer, idx in chain[part['id']].items():
            if layer == 'base':
                continue
            acc = local_for_layer(part, layer, values)
            props = components[idx - 1][1]
            props.update({'x': acc['x'] * PX, 'y': -acc['y'] * PX, 'rot': -math.radians(acc['rot']),
                          'sx': acc['sx'], 'sy': acc['sy'], 'opacity': acc['opacity']})


set_rest(dict(DEFAULTS))


# =====================================================================
# アニメーション（パラメータの時間変化 → Node のキーフレーム）
# =====================================================================
def sample_curve(points, t):
    if not points:
        return 0.0
    if t <= points[0][0]:
        return points[0][1]
    if t >= points[-1][0]:
        return points[-1][1]
    for i in range(1, len(points)):
        if t > points[i][0]:
            continue
        t0, v0 = points[i - 1]
        t1, v1 = points[i]
        k = (t - t0) / max(t1 - t0, 1e-6)
        k = k * k * (3 - 2 * k)     # Puppet2D と同じ、キーの間はなめらかに
        return v0 + (v1 - v0) * k
    return points[-1][1]


def motion_values(name, t, loop):
    m = MOTIONS[name]
    if loop:
        t = math.fmod(t, m['duration'])
    return {p: sample_curve(c, t) for p, c in m['curves'].items()}


def run_physics(frames_params, loop):
    """袖の揺れもの（ばね）を、Puppet2D と同じ式で時間に沿って計算して足す。ループは2周回して2周目を使う。"""
    defs = [d for d in rig.get('physics', []) if LAYER_OF_PARAM.get(d['output']) == 'body']
    if not defs:
        return frames_params
    n = len(frames_params)
    passes = 2 if loop else 1
    dt = 1.0 / FPS
    state = [None] * len(defs)
    result = None
    for ps in range(passes):
        out = []
        for f in range(n):
            vals = dict(frames_params[f])
            for i, d in enumerate(defs):
                target = sum(vals.get(p, DEFAULTS[p]) * w for p, w in d['inputs'])
                if state[i] is None:
                    state[i] = [target, 0.0]
                x, v = state[i]
                h = dt / 4
                for _ in range(4):
                    a = -d['stiffness'] * (x - target) - d['damping'] * v
                    v += a * h
                    x += v * h
                state[i] = [x, v]
                vals[d['output']] = vals.get(d['output'], DEFAULTS[d['output']]) + (x - target) * d['gain']
            out.append(vals)
        result = out
    return result


animations = []   # (name, frames, loop, layer, [param dict per frame])


def add_animation(name, layer, duration, loop, fn, physics=False):
    n = max(int(round(duration * FPS)), 1)
    frames = []
    for f in range(n + 1):
        t = f / FPS
        vals = dict(DEFAULTS)
        for p, v in fn(t).items():
            vals[p] = v
        frames.append(vals)
    if physics:
        frames = run_physics(frames, loop)
    for vals in frames:
        for p in list(vals):
            vals[p] = clamp_param(p, vals[p])
    animations.append((name, n, loop, layer, frames))
    return len(animations) - 1


def with_defaults_added(curves):
    """モーションの値は既定値からの足し算。"""
    return {p: DEFAULTS[p] + v for p, v in curves.items()}


def idle_at(t):
    v = motion_values('idle', t, True)
    v['Breath'] = 0.5 + 0.5 * math.sin(2 * math.pi * t / 2.0) - DEFAULTS['Breath']
    return v


def body_motion(name):
    """動きは待機の上に重ねる（Puppet2D では待機がずっと流れているのと同じ見た目にする）。"""
    def fn(t):
        v = idle_at(t)
        for p, x in motion_values(name, t, MOTIONS[name].get('loop', False)).items():
            v[p] = v.get(p, 0.0) + x
        return with_defaults_added(v)
    return fn


A = {}
A['idle'] = add_animation('idle', 'body', MOTIONS['idle']['duration'], True, lambda t: with_defaults_added(idle_at(t)), physics=True)
for name in ('appear', 'nod', 'happy', 'point_left', 'point_right', 'bye'):
    A[name] = add_animation(name, 'body', MOTIONS[name]['duration'] + 0.1, False, body_motion(name), physics=True)
A['panic'] = add_animation('panic', 'body', MOTIONS['panic']['duration'] * 2, True, body_motion('panic'), physics=True)

# 表情（mood の番号の順）
MOODS = ['normal', 'proud', 'happy', 'worried', 'surprised', 'thinking']
for mood in MOODS:
    expr = EXPRESSIONS.get(mood, {})
    vals = {p: DEFAULTS[p] + v for p, v in expr.items() if LAYER_OF_PARAM.get(p) == 'face'}
    A['face_' + mood] = add_animation('face_' + mood, 'face', 0.2, True, lambda t, vals=vals: vals)

# まばたき（4秒に1回、ときどき2回続ける）
def blink(t):
    def one(t0):
        d = t - t0
        if d < 0 or d > 0.2:
            return 1.0
        if d < 0.06:
            return 1 - d / 0.06
        if d < 0.1:
            return 0.0
        return (d - 0.1) / 0.1
    e = min(one(1.2), one(3.1), one(3.4))
    return {'EyeOpenL': e, 'EyeOpenR': e}
A['blink'] = add_animation('blink', 'blink', 4.0, True, blink)

# 口パク
A['mouth_closed'] = add_animation('mouth_closed', 'talk', 0.2, True, lambda t: {'MouthOpen': 0.0})


def talk(t):
    # 1.2 秒で一周する、不規則に見える開け閉め（ループの継ぎ目で値がそろう周波数だけを使う）
    w = 2 * math.pi / 1.2
    v = 0.5 * math.sin(w * 6 * t) + 0.35 * math.sin(w * 4 * t + 1.3) + 0.15 * math.sin(w * 10 * t)
    return {'MouthOpen': min(max(0.3 + v * 0.8, 0.0), 1.0)}
A['talk'] = add_animation('talk', 'talk', 1.2, True, talk)

# 視線（ブレンド用の端の姿勢）
for axis, params in (('lookX', ('AngleX', 'EyeBallX')), ('lookY', ('AngleY', 'EyeBallY'))):
    for tag, v in (('neg', -1.0), ('zero', 0.0), ('pos', 1.0)):
        A[axis + '_' + tag] = add_animation(axis + '_' + tag, axis, 0.2, True,
                                            lambda t, params=params, v=v: {p: v for p in params})


def write_animation(w, anim):
    name, n, loop, layer, frames = anim
    w.obj(T_LINEAR_ANIMATION, [(P_ANIM_NAME, name), (P_FPS, FPS), (P_DURATION, n), (P_LOOP, 1 if loop else 0)])
    # そのレイヤーの Node は、同じレイヤーの全アニメーションで全部キーを打つ（前の動きの値が残らないように）
    for part in PARTS:
        idx = chain[part['id']].get(layer)
        if idx is None:
            continue
        tracks = {P_X: [], P_Y: [], P_ROT: [], P_SX: [], P_SY: [], P_OPACITY: []}
        for vals in frames:
            acc = local_for_layer(part, layer, vals)
            tracks[P_X].append(acc['x'] * PX)
            tracks[P_Y].append(-acc['y'] * PX)
            tracks[P_ROT].append(-math.radians(acc['rot']))
            tracks[P_SX].append(acc['sx'])
            tracks[P_SY].append(acc['sy'])
            tracks[P_OPACITY].append(acc['opacity'])
        used = [k for k, vs in tracks.items() if max(vs) - min(vs) > 1e-5 or LAYER_KEYED[layer].get((idx, k))]
        if not used:
            continue
        w.obj(T_KEYED_OBJECT, [(P_OBJECT_ID, idx)])
        for k in used:
            w.obj(T_KEYED_PROPERTY, [(P_PROPERTY_KEY, k)])
            vs = tracks[k]
            constant = max(vs) - min(vs) <= 1e-5
            frame_list = [0] if constant else range(len(vs))
            for f in frame_list:
                w.obj(T_KEYFRAME_DOUBLE, [(P_FRAME, f), (P_INTERP, 1), (P_KF_VALUE, vs[f])])


# どのレイヤーで、どの Node のどの値が動くか（どれか1つのアニメーションで動けば、全アニメーションでキーを打つ）
LAYER_KEYED = {layer: {} for layer in LAYERS}
for name, n, loop, layer, frames in animations:
    for part in PARTS:
        idx = chain[part['id']].get(layer)
        if idx is None:
            continue
        rest = components[idx - 1][1]
        for vals in frames:
            acc = local_for_layer(part, layer, vals)
            cur = {P_X: acc['x'] * PX, P_Y: -acc['y'] * PX, P_ROT: -math.radians(acc['rot']),
                   P_SX: acc['sx'], P_SY: acc['sy'], P_OPACITY: acc['opacity']}
            base = {P_X: rest['x'], P_Y: rest['y'], P_ROT: rest['rot'], P_SX: rest['sx'], P_SY: rest['sy'], P_OPACITY: rest['opacity']}
            for k in cur:
                if abs(cur[k] - base[k]) > 1e-5:
                    LAYER_KEYED[layer][(idx, k)] = True


# =====================================================================
# ステートマシン
# =====================================================================
INPUTS = [('mood', 'number', 0.0), ('talking', 'bool', False), ('panic', 'bool', False),
          ('lookX', 'number', 0.0), ('lookY', 'number', 0.0),
          ('appear', 'trigger', None), ('nod', 'trigger', None), ('happy', 'trigger', None),
          ('pointL', 'trigger', None), ('pointR', 'trigger', None), ('bye', 'trigger', None)]
INPUT_INDEX = {name: i for i, (name, _, _) in enumerate(INPUTS)}


def write_state_machine(w):
    w.obj(T_STATE_MACHINE, [(P_ANIM_NAME, 'Ghost')])
    for name, kind, value in INPUTS:
        if kind == 'number':
            w.obj(T_SM_NUMBER, [(P_SM_NAME, name), (P_SM_NUMBER_VALUE, value)])
        elif kind == 'bool':
            w.obj(T_SM_BOOL, [(P_SM_NAME, name), (P_SM_BOOL_VALUE, value)])
        else:
            w.obj(T_SM_TRIGGER, [(P_SM_NAME, name)])

    def layer(name, states):
        """states: [(kind, props, transitions)] を、0: entry / 1: any / 2: exit の後に並べる。
        transitions: [(行き先の番号, flags, duration_ms, exit_time, [conditions])]"""
        w.obj(T_SM_LAYER, [(P_SM_NAME, name)])
        for kind, props, blend, transitions in states:
            w.obj(kind, props)
            for anim_id, value in blend:
                w.obj(T_BLEND_ANIM_1D, [(P_BLEND_ANIM_ID, anim_id), (P_BLEND_VALUE, value)])
            for to, flags, dur, exit_time, conds in transitions:
                w.obj(T_TRANSITION, [(P_STATE_TO, to), (P_TR_FLAGS, flags), (P_TR_DURATION, dur), (P_TR_EXIT, exit_time)])
                for c in conds:
                    if c[0] == 'trigger':
                        w.obj(T_COND_TRIGGER, [(P_COND_INPUT, INPUT_INDEX[c[1]])])
                    elif c[0] == 'bool':
                        w.obj(T_COND_BOOL, [(P_COND_INPUT, INPUT_INDEX[c[1]]), (P_COND_OP, OP_EQUAL if c[2] else OP_NOT_EQUAL)])
                    else:
                        w.obj(T_COND_NUMBER, [(P_COND_INPUT, INPUT_INDEX[c[1]]), (P_COND_OP, c[2]), (P_COND_VALUE, c[3])])

    def anim_state(anim_name, transitions=()):
        return (T_ANIM_STATE, [(P_ANIMATION_ID, A[anim_name])], [], list(transitions))

    # ---- body: 待機 + 動き（トリガー）+ 慌てる（Bool） ----
    S_IDLE, S_PANIC = 3, 4
    moves = [('appear', 'appear'), ('nod', 'nod'), ('happy', 'happy'), ('pointL', 'point_left'), ('pointR', 'point_right'), ('bye', 'bye')]
    any_tr = [(S_PANIC, 0, 200, 0, [('bool', 'panic', True)])]
    states = [anim_state('idle'), anim_state('panic', [(S_IDLE, 0, 250, 0, [('bool', 'panic', False)])])]
    for i, (trigger, anim) in enumerate(moves):
        any_tr.append((5 + i, 0, 150, 0, [('trigger', trigger)]))
        # 最後まで流したら待機へ戻る
        states.append(anim_state(anim, [(S_IDLE, TF_EXIT_TIME | TF_EXIT_PERCENT, 250, 100, [])]))
    layer('body', [(T_ENTRY, [], [], [(S_IDLE, 0, 0, 0, [])]), (T_ANY, [], [], any_tr), (T_EXIT, [], [], [])] + states)

    # ---- face: mood の番号で表情を切り替える ----
    any_tr = [(3 + i, 0, 180, 0, [('number', 'mood', OP_EQUAL, float(i))]) for i in range(len(MOODS))]
    layer('face', [(T_ENTRY, [], [], [(3, 0, 0, 0, [])]), (T_ANY, [], [], any_tr), (T_EXIT, [], [], [])]
          + [anim_state('face_' + m) for m in MOODS])

    # ---- blink ----
    layer('blink', [(T_ENTRY, [], [], [(3, 0, 0, 0, [])]), (T_ANY, [], [], []), (T_EXIT, [], [], []), anim_state('blink')])

    # ---- talk ----
    layer('talk', [(T_ENTRY, [], [], [(3, 0, 0, 0, [])]), (T_ANY, [], [], []), (T_EXIT, [], [], []),
                   anim_state('mouth_closed', [(4, 0, 60, 0, [('bool', 'talking', True)])]),
                   anim_state('talk', [(3, 0, 100, 0, [('bool', 'talking', False)])])])

    # ---- 視線: lookX / lookY の値で端の姿勢を混ぜる ----
    for axis in ('lookX', 'lookY'):
        blend = [(A[axis + '_neg'], -1.0), (A[axis + '_zero'], 0.0), (A[axis + '_pos'], 1.0)]
        layer(axis, [(T_ENTRY, [], [], [(3, 0, 0, 0, [])]), (T_ANY, [], [], []), (T_EXIT, [], [], []),
                     (T_BLEND_1D, [(P_BLEND_INPUT, INPUT_INDEX[axis])], blend, [])])


# =====================================================================
# ファイル
# =====================================================================
def build():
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

    w.obj(T_ARTBOARD, [(P_NAME, 'Ghost'), (P_WIDTH, ART), (P_HEIGHT, ART), (P_CLIP, False), (P_DEFAULT_SM, 0)])
    for type_key, p, _ in components:
        props = [(P_NAME, p['name']), (P_PARENT, p['parent']), (P_X, p['x']), (P_Y, p['y'])]
        if type_key == T_NODE:
            props += [(P_ROT, p.get('rot', 0.0)), (P_SX, p.get('sx', 1.0)), (P_SY, p.get('sy', 1.0)), (P_OPACITY, p.get('opacity', 1.0))]
            w.obj(T_NODE, props)
        else:
            w.obj(T_IMAGE, props + [(P_IMAGE_ASSET_ID, p['asset'])])
    for anim in animations:
        write_animation(w, anim)
    write_state_machine(w)

    with open(OUT_PATH, 'wb') as f:
        f.write(w.buf)
    print('wrote %s (%d bytes, %d images, %d components, %d animations)' % (
        os.path.basename(OUT_PATH), len(w.buf), len(assets), len(components), len(animations)))


if __name__ == '__main__':
    build()
