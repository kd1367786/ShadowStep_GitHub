# -*- coding: utf-8 -*-
"""
プレイヤー（ゴースト）の表情差し替え用に Gost2.gltf を作り直すスクリプト。

  1. 元モデルの「くぼんだ目と口」を頭の表面へ押し戻して平らにする（体の色で塗る）。
  2. 顔の前に、頭の表面に沿った薄い板（顔パーツ）を足す。素材は別マテリアル「PlayerFace」。
  3. 表情を 4x4 に並べた画像 PlayerFace_Atlas.png を描く。
     顔パーツの UV は左上のセル（通常顔）だけを指しているので、
     実行中は Material の UV 範囲（offset）を動かすだけで表情が切り替わる（sys_PlayerFace）。

元ファイルは初回に Gost2.gltf.bak / Gost2.bin.bak として残し、2回目以降は .bak から作り直す。
使い方:  python make_player_face.py
"""
import json
import os
import shutil
import struct

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SRC_GLTF = os.path.join(HERE, "Gost2.gltf")
SRC_BIN = os.path.join(HERE, "Gost2.bin")
BAK_GLTF = SRC_GLTF + ".bak"
BAK_BIN = SRC_BIN + ".bak"
ATLAS_NAME = "PlayerFace_Atlas.png"

# 顔パーツが覆う範囲（メッシュ空間。顔は -Z 側を向いている）。
FACE_X0, FACE_X1 = -0.17, 0.17
FACE_Y0, FACE_Y1 = 0.56, 0.88
FACE_GRID_X, FACE_GRID_Y = 28, 26
FACE_SURFACE_OFFSET = 0.004   # 頭の表面から浮かせる距離（Zファイト防止）
RIM_EXCLUDE = 0.03            # くぼみの縁からこの距離より近い体の頂点は、面の形を決めるのに使わない
SURFACE_SMOOTHING = 2.0e-4    # 面のなめらかさ（大きいほど頂点から離れてもなめらかに）

# アトラス: 4x4 セル、1セル 256px。
ATLAS_COLS, ATLAS_ROWS = 4, 4
CELL = 256
SS = 4  # 描画時の拡大率（縮小してなめらかにする）

# 表情の並び（sys_PlayerFace の PlayerFaceExpression と同じ順番）。
EXPRESSIONS = [
    "Normal", "Blink", "Happy", "Excited",
    "Land", "Worried", "Pain", "Dead",
    "Surprised", "Relaxed", "Angry", "Sad",
    "Bliss", "Love", "Sleepy", "Sleep",
]

DARK = (26, 14, 32, 255)
WHITE = (250, 246, 255, 255)
PINK = (255, 120, 170, 255)
BLUE = (120, 200, 255, 255)
TONGUE = (220, 70, 110, 255)


# ---------------------------------------------------------------- glTF 読み書き
def load_accessor(g, b, i):
    a = g["accessors"][i]
    bv = g["bufferViews"][a["bufferView"]]
    n = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
    dt = {5126: "<f4", 5123: "<u2", 5125: "<u4", 5121: "u1"}[a["componentType"]]
    if bv.get("byteStride") and bv["byteStride"] != np.dtype(dt).itemsize * n:
        raise RuntimeError("interleaved buffer is not supported")
    off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
    return np.frombuffer(b, dtype=dt, count=a["count"] * n, offset=off).reshape(-1, n).copy()


def raycast_front(P, N, tris, xs, ys):
    """各 (x, y) から +Z（顔の正面の外側から奥）へ線を飛ばし、一番手前の表向きの三角形と重心座標を返す。"""
    A, B, C = P[tris[:, 0]], P[tris[:, 1]], P[tris[:, 2]]
    minx = np.minimum(np.minimum(A[:, 0], B[:, 0]), C[:, 0]); maxx = np.maximum(np.maximum(A[:, 0], B[:, 0]), C[:, 0])
    miny = np.minimum(np.minimum(A[:, 1], B[:, 1]), C[:, 1]); maxy = np.maximum(np.maximum(A[:, 1], B[:, 1]), C[:, 1])
    den = (B[:, 1] - C[:, 1]) * (A[:, 0] - C[:, 0]) + (C[:, 0] - B[:, 0]) * (A[:, 1] - C[:, 1])
    out = []
    for x, y in zip(xs, ys):
        cand = np.where((minx <= x + 1e-9) & (maxx >= x - 1e-9) & (miny <= y + 1e-9) & (maxy >= y - 1e-9) & (np.abs(den) > 1e-12))[0]
        best, best_z, best_b = None, 1e9, None
        for t in cand:
            w0 = ((B[t, 1] - C[t, 1]) * (x - C[t, 0]) + (C[t, 0] - B[t, 0]) * (y - C[t, 1])) / den[t]
            w1 = ((C[t, 1] - A[t, 1]) * (x - C[t, 0]) + (A[t, 0] - C[t, 0]) * (y - C[t, 1])) / den[t]
            w2 = 1.0 - w0 - w1
            if min(w0, w1, w2) < -1e-7:
                continue
            bary = np.array([w0, w1, w2])
            z = bary @ np.array([A[t, 2], B[t, 2], C[t, 2]])
            n = bary @ N[tris[t]]
            if n[2] >= -0.05:   # 正面を向いていない面（裏・くぼみの壁の名残）は使わない
                continue
            if z < best_z:
                best, best_z, best_b = t, z, bary
        out.append((best, best_b))
    return out


def blend_weights(joints3, weights3, bary):
    """三角形の3頂点のボーン重みを重心座標で混ぜ、大きい順に4つまで残して合計1にする。"""
    acc = {}
    for jv, wv, b in zip(joints3, weights3, bary):
        for j, w in zip(jv, wv):
            if w > 0.0:
                acc[int(j)] = acc.get(int(j), 0.0) + float(w) * float(b)
    top = sorted(acc.items(), key=lambda kv: -kv[1])[:4]
    total = sum(w for _, w in top) or 1.0
    j = np.zeros(4, dtype=np.uint8)
    w = np.zeros(4)
    for i, (jj, ww) in enumerate(top):
        j[i], w[i] = jj, ww / total
    return j, w


def check_face_follows_body(g, b, P, N, J, W, fp, fn, fj, fw, fbary, verbose=True):
    """頭や背骨を傾けた姿勢で、顔パーツが体の表面より手前に残っているかを確かめる。
    頂点ごとの「いちばん体に近づいた時のすき間」（m）を返す。"""
    per_vertex = np.full(len(fp), np.inf)
    skin = g["skins"][0]
    a = g["accessors"][skin["inverseBindMatrices"]]
    bv = g["bufferViews"][a["bufferView"]]
    ibm = np.frombuffer(b, dtype="<f4", count=a["count"] * 16,
                        offset=bv.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, 4, 4).transpose(0, 2, 1)
    names = [g["nodes"][j]["name"] for j in skin["joints"]]
    pivot = {n: np.linalg.inv(m.astype(np.float64))[:3, 3] for n, m in zip(names, ibm)}

    def rot(axis, deg):
        r = np.radians(deg); c, s = np.cos(r), np.sin(r)
        if axis == "x": return np.array([[1, 0, 0], [0, c, -s], [0, s, c]])
        if axis == "y": return np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
        return np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])

    def about(R, c):
        M = np.eye(4); M[:3, :3] = R; M[:3, 3] = c - R @ c
        return M

    poses = {
        # なでる手に合わせた傾き（make_pet_animation.py の PetStroke と同じくらい）
        "stroke R": {"Bip001 Spine": rot("z", -6), "Bip001 Neck": rot("z", -8), "Bip001 Head": rot("z", -20) @ rot("y", -5)},
        "stroke L": {"Bip001 Spine": rot("z", 6), "Bip001 Neck": rot("z", 8), "Bip001 Head": rot("z", 20) @ rot("y", 5)},
        # 強めにのけぞる・うつむく
        "lean back": {"Bip001 Spine": rot("x", -12), "Bip001 Neck": rot("x", -10), "Bip001 Head": rot("x", -25)},
        "nod": {"Bip001 Spine": rot("x", 10), "Bip001 Neck": rot("x", 10), "Bip001 Head": rot("x", 25) @ rot("z", 15)},
    }
    poses.update({
        # なでられ中（Pet ＋ PetStroke を重ねた一番大きい振れ）。裾も大きく振れる。
        "petting R": {"Bip001 Spine": rot("z", -13) @ rot("y", 3), "Bip001 Neck": rot("z", -15) @ rot("y", 2),
                      "Bip001 Head": rot("z", -36) @ rot("y", -13) @ rot("x", 5),
                      "Bip001 Xtra01": rot("z", -32), "Bip001 Xtra0102": rot("z", -44)},
        "petting L": {"Bip001 Spine": rot("z", 13) @ rot("y", -3), "Bip001 Neck": rot("z", 15) @ rot("y", -2),
                      "Bip001 Head": rot("z", 36) @ rot("y", 13) @ rot("x", 5),
                      "Bip001 Xtra01": rot("z", 32), "Bip001 Xtra0102": rot("z", 44)},
    })
    chain = ["Bip001 Spine", "Bip001 Neck", "Bip001 Head"]
    for name, pose in poses.items():
        D = {n: np.eye(4) for n in names}
        parent = np.eye(4)
        for jn in chain:
            parent = parent @ about(pose.get(jn, np.eye(3)), pivot[jn])
            D[jn] = parent
        skirt = np.eye(4)
        for jn in ("Bip001 Xtra01", "Bip001 Xtra0102"):
            if jn in pivot:
                skirt = skirt @ about(pose.get(jn, np.eye(3)), pivot[jn])
                D[jn] = skirt
        Dj = [D[n] for n in names]

        def skin_point(p, js, ws):
            M = sum(w * Dj[int(j)] for j, w in zip(js, ws) if w > 0)
            return (M @ np.r_[p, 1.0])[:3], M[:3, :3]

        worst = 1e9
        sunk = 0
        for k in range(len(fp)):
            if fbary[k] is None:
                continue
            vi, bary = fbary[k]
            body_pt = sum(bb * skin_point(P[v], J[v], W[v])[0] for v, bb in zip(vi, bary))
            face_pt, M = skin_point(fp[k], fj[k], fw[k])
            n = M @ fn[k]; n /= np.linalg.norm(n)
            margin = float(np.dot(face_pt - body_pt, n))
            worst = min(worst, margin)
            per_vertex[k] = min(per_vertex[k], margin)
            if margin < 0.001:
                sunk += 1
        if verbose:
            print(f"  pose '{name}': min gap {worst * 1000:.2f} mm, verts closer than 1mm: {sunk}")
    return per_vertex


def main():
    if not os.path.exists(BAK_GLTF):
        shutil.copy2(SRC_GLTF, BAK_GLTF)
    if not os.path.exists(BAK_BIN):
        shutil.copy2(SRC_BIN, BAK_BIN)

    with open(BAK_GLTF, encoding="utf-8") as f:
        g = json.load(f)
    with open(BAK_BIN, "rb") as f:
        b = f.read()

    prim = g["meshes"][0]["primitives"][0]
    at = prim["attributes"]
    P = load_accessor(g, b, at["POSITION"]).astype(np.float64)
    N = load_accessor(g, b, at["NORMAL"]).astype(np.float64)
    UV = load_accessor(g, b, at["TEXCOORD_0"]).astype(np.float64)
    J = load_accessor(g, b, at["JOINTS_0"])
    W = load_accessor(g, b, at["WEIGHTS_0"]).astype(np.float64)
    I = load_accessor(g, b, prim["indices"]).reshape(-1).astype(np.int64)
    tris = I.reshape(-1, 3)

    # --- 1. くぼみを平らにする ----------------------------------------------
    # 元テクスチャは横に 1/8 幅の帯が並ぶ。2本目の帯（暗い色）が目と口。
    face = (UV[:, 0] >= 0.125) & (UV[:, 0] < 0.25)
    body = UV[:, 0] < 0.125
    # 顔のまわりの体の頂点を通る、なめらかな面（薄板スプライン）を作る。
    # 多項式の当てはめだと最大 2cm ずれて、くぼみの跡がこぶ・へこみとして残っていた。
    near = body & (P[:, 2] < -0.05) & (np.abs(P[:, 0]) < 0.24) & (P[:, 1] > 0.45) & (P[:, 1] < 0.97)
    # くぼみの縁の体の頂点は、まぶた・唇のように盛り上がっている。そこを通すと面に目と口の形の起伏が残るので、
    # 縁から少し離れた頂点だけで面を作り、縁の頂点は後でその面へ寄せる。
    face_xy = P[face, :2]
    dist_to_face = np.min(np.linalg.norm(P[:, None, :2] - face_xy[None, :, :], axis=2), axis=1)
    ctrl_mask = near & (dist_to_face > RIM_EXCLUDE)
    ctrl = P[ctrl_mask]
    # 同じ位置の頂点（UVの継ぎ目で分かれた頂点）は1つにまとめる。重複があると連立方程式が解けない。
    ctrl = np.unique(np.round(ctrl, 5), axis=0)
    cx, cy, cz = ctrl[:, 0], ctrl[:, 1], ctrl[:, 2]

    def tps_kernel(r):
        with np.errstate(divide="ignore", invalid="ignore"):
            k = r * r * np.log(r)
        return np.nan_to_num(k)

    n_ctrl = len(ctrl)
    K = tps_kernel(np.hypot(cx[:, None] - cx[None, :], cy[:, None] - cy[None, :]))
    K += np.eye(n_ctrl) * SURFACE_SMOOTHING  # 少しなめらかにして、ローポリの角で波打たないようにする
    Pm = np.c_[np.ones(n_ctrl), cx, cy]
    L = np.zeros((n_ctrl + 3, n_ctrl + 3))
    L[:n_ctrl, :n_ctrl] = K
    L[:n_ctrl, n_ctrl:] = Pm
    L[n_ctrl:, :n_ctrl] = Pm.T
    sol = np.linalg.solve(L, np.r_[cz, np.zeros(3)])
    tps_w, tps_a = sol[:n_ctrl], sol[n_ctrl:]

    def surf(px, py):
        px = np.asarray(px, dtype=np.float64)
        py = np.asarray(py, dtype=np.float64)
        r = np.hypot(px[..., None] - cx, py[..., None] - cy)
        return tps_a[0] + tps_a[1] * px + tps_a[2] * py + tps_kernel(r) @ tps_w

    def surf_normal(px, py):
        e = 1.0e-4
        dzdx = (surf(px + e, py) - surf(px - e, py)) / (2 * e)
        dzdy = (surf(px, py + e) - surf(px, py - e)) / (2 * e)
        n = np.stack([dzdx, dzdy, -np.ones_like(dzdx)], axis=-1)  # 顔は -Z を向く
        return n / np.linalg.norm(n, axis=-1, keepdims=True)

    resid = np.abs(surf(cx, cy) - cz)
    print(f"surface: {n_ctrl} ctrl verts, mean err {resid.mean():.5f}, max {resid.max():.5f}")

    fi = np.where(face)[0]
    P[fi, 2] = surf(P[fi, 0], P[fi, 1])
    N[fi] = surf_normal(P[fi, 0], P[fi, 1])

    # くぼみの縁の頂点は、元の法線がくぼみの壁へ引っぱられていて、平らにしても影が輪郭として残る。
    # 顔のあたりの体の頂点も、なめらかな面の法線へ寄せる（外側へ向かって元の法線へ戻す）。
    def blend_weight(px, py):
        def ramp(v, inner, outer):
            t = np.clip((outer - v) / (outer - inner), 0.0, 1.0)
            return t * t * (3 - 2 * t)
        return (ramp(np.abs(px), 0.15, 0.21)
                * ramp(py, 0.83, 0.90) * ramp(-py, -0.60, -0.53))
    bi_front = np.where(body & (P[:, 2] < -0.05))[0]
    wgt = blend_weight(P[bi_front, 0], P[bi_front, 1])
    use = wgt > 0.0
    idx = bi_front[use]
    wv = wgt[use]
    # 位置も面へ寄せる（縁の盛り上がりを消す）。外側ほど元の位置のまま。
    P[idx, 2] = P[idx, 2] * (1.0 - wv) + surf(P[idx, 0], P[idx, 1]) * wv
    sn = surf_normal(P[idx, 0], P[idx, 1])
    mixed = N[idx] * (1.0 - wv[:, None]) + sn * wv[:, None]
    N[idx] = mixed / np.linalg.norm(mixed, axis=1, keepdims=True)
    print(f"smoothed {len(idx)} body verts around the face")

    # 体の色: 顔のまわりの体の UV は「u 一定、v は高さにほぼ比例」なので、高さから v を決める。
    # 近くの頂点の UV を借りると、隣り合う頂点で v が飛んで色の段差（くぼみの跡）に見えた。
    bi = np.where(near)[0]
    vfit = np.polyfit(P[bi, 1], UV[bi, 1], 2)
    UV[fi, 0] = np.median(UV[bi, 0])
    UV[fi, 1] = np.polyval(vfit, P[fi, 1])
    print(f"flattened {len(fi)} face verts")

    # --- 2. 顔パーツ（板）を作る ---------------------------------------------
    gx = np.linspace(FACE_X0, FACE_X1, FACE_GRID_X + 1)
    gy = np.linspace(FACE_Y0, FACE_Y1, FACE_GRID_Y + 1)
    FX, FY = np.meshgrid(gx, gy)  # [row(y), col(x)]
    fx, fy = FX.reshape(-1), FY.reshape(-1)
    # 顔パーツの各頂点を、正面から体の三角形へ落として、その点の「位置・法線・ボーンの重み」を三角形の中で補間して使う。
    # 以前は一番近い頂点の重みを借りていたため、隣り合う頂点で「頭100%」「背骨50%」のように重みが飛び、
    # 頭を傾けるモーション（なでられ等）で顔パーツが体へめり込んで、目や口が欠けていた。
    # 体の表面と同じ重みにすれば、どんな姿勢でも体の表面について動く。
    hits = raycast_front(P, N, tris, fx, fy)
    fp = np.zeros((len(fx), 3))
    fn = np.zeros((len(fx), 3))
    fj = np.zeros((len(fx), 4), dtype=np.uint8)
    fw = np.zeros((len(fx), 4), dtype=np.float64)
    fbary = []
    for k, (t, bary) in enumerate(hits):
        if t is None:
            # 体に当たらない（顔の範囲の外れ）。なめらかな面で代用し、重みは一番近い頂点から。
            p = np.array([fx[k], fy[k], float(surf(fx[k], fy[k]))])
            n = surf_normal(np.array([fx[k]]), np.array([fy[k]]))[0]
            nk = int(np.argmin(np.sum((P - p) ** 2, axis=1)))
            fj[k], fw[k] = J[nk], W[nk]
            fbary.append(None)
        else:
            vi = tris[t]
            p = bary @ P[vi]
            n = bary @ N[vi]
            n /= np.linalg.norm(n)
            fj[k], fw[k] = blend_weights(J[vi], W[vi], bary)
            fbary.append((vi, bary))
        fp[k] = p + n * FACE_SURFACE_OFFSET
        fn[k] = n
    print(f"face patch projected: {sum(1 for h in hits if h[0] is not None)}/{len(hits)} verts hit the body")
    # 顔の下の体と顔パーツを「同じボーンの重み」にして、1つのかたまりとして動かす。
    # 体の三角形は大きく、角ごとに重み（頭・背骨・裾）が違う。なでられ中は頭が 35°、裾が 45° ほど振れるので、
    # その三角形の中の面は直線的に補間されて顔パーツより手前へふくらみ、目や口が欠けていた。
    # 顔パーツが当たっている三角形の頂点（と、同じ位置にある継ぎ目の頂点）をそろえれば、どんな姿勢でもずれない。
    under = set()
    for fb in fbary:
        if fb is not None:
            under.update(int(v) for v in fb[0])
    key = {tuple(np.round(P[v], 5)) for v in under}
    rounded = np.round(P, 5)
    under = [v for v in range(len(P)) if tuple(rounded[v]) in key]
    # 重みは「頭 100%」にそろえる。顔のまわりの頭（目の高さより上と左右）はもともと全部「頭 100%」なので、
    # 同じにすれば顔のまわりに曲がり目ができない（頭 86%・背骨 14% にすると、頭を傾けた時に
    # 上の頭との境目が折れて、目の上から体がかぶさった）。曲がり目は口より下（あご）にだけ残る。
    head = [n.get("name") for n in g["nodes"]].index("Bip001 Head")
    rigid_j = np.zeros(4, dtype=np.uint8)
    rigid_w = np.zeros(4)
    rigid_j[0] = g["skins"][0]["joints"].index(head)
    rigid_w[0] = 1.0
    J = J.copy()
    W = W.copy()
    for v in under:
        J[v], W[v] = rigid_j, rigid_w
    fj[:] = rigid_j
    fw[:] = rigid_w
    ub = P[under]
    print(f"rigid area bounds x {ub[:, 0].min():.2f}..{ub[:, 0].max():.2f} y {ub[:, 1].min():.2f}..{ub[:, 1].max():.2f} z {ub[:, 2].min():.2f}..{ub[:, 2].max():.2f}")
    print(f"rigid face area: {len(under)} body verts + patch -> joints {list(rigid_j)} weights {np.round(rigid_w, 3).tolist()}")
    check_face_follows_body(g, b, P, N, J, W, fp, fn, fj, fw, fbary)
    # UV: 正面から見て左が u=0（メッシュの +X 側）、上が v=0。左上セルだけを使う。
    fu = (FACE_X1 - fx) / (FACE_X1 - FACE_X0) / ATLAS_COLS
    fv = (FACE_Y1 - fy) / (FACE_Y1 - FACE_Y0) / ATLAS_ROWS
    fuv = np.stack([fu, fv], axis=-1)
    fidx = []
    cols = FACE_GRID_X + 1
    for r in range(FACE_GRID_Y):
        for c in range(FACE_GRID_X):
            i0 = r * cols + c
            i1 = i0 + 1
            i2 = i0 + cols
            i3 = i2 + 1
            # -Z 向きの面が表になる巻き順（元メッシュの三角形と同じ向き）。
            fidx += [i0, i2, i1, i1, i2, i3]
    fidx = np.array(fidx, dtype=np.int64)

    # 巻き順を元メッシュの前面の三角形と合わせる。
    def tri_normal(pp, t):
        return np.cross(pp[t[1]] - pp[t[0]], pp[t[2]] - pp[t[0]])
    ref = None
    for t in tris:
        if np.all(body[t]) and np.all(P[t, 2] < -0.18):
            cn = tri_normal(P, t)
            if np.linalg.norm(cn) > 1e-9:
                ref = np.dot(cn, N[t].mean(axis=0))
                break
    mine = np.dot(tri_normal(fp, fidx[:3]), fn[fidx[:3]].mean(axis=0))
    if ref is not None and np.sign(ref) != np.sign(mine):
        fidx = fidx.reshape(-1, 3)[:, [0, 2, 1]].reshape(-1)
    print(f"face patch: {len(fp)} verts, {len(fidx) // 3} tris")

    # --- 3. バッファへ書き出す -----------------------------------------------
    blob = bytearray()
    views, accs = [], []

    def push(arr, dtype, gltf_type, comp, target, minmax=False):
        data = np.ascontiguousarray(arr, dtype=dtype).tobytes()
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data), "target": target})
        blob.extend(data)
        acc = {"bufferView": len(views) - 1, "componentType": comp, "count": int(len(arr)), "type": gltf_type}
        if minmax:
            acc["min"] = [float(v) for v in np.min(arr, axis=0)]
            acc["max"] = [float(v) for v in np.max(arr, axis=0)]
        accs.append(acc)
        return len(accs) - 1

    # 元のバッファはそのまま残し、更新した体の頂点と顔パーツを末尾へ足す（アニメーションは元の位置を参照し続ける）。
    blob.extend(b)
    base_views = len(g["bufferViews"])
    base_accs = len(g["accessors"])

    def remap(i):
        return base_accs + i

    body_pos = push(P.astype(np.float32), "<f4", "VEC3", 5126, 34962, True)
    body_nrm = push(N.astype(np.float32), "<f4", "VEC3", 5126, 34962)
    body_uv = push(UV.astype(np.float32), "<f4", "VEC2", 5126, 34962)
    body_jnt = push(J.astype(np.uint8), "u1", "VEC4", 5121, 34962)
    body_wgt = push(W.astype(np.float32), "<f4", "VEC4", 5126, 34962)
    face_pos = push(fp.astype(np.float32), "<f4", "VEC3", 5126, 34962, True)
    face_nrm = push(fn.astype(np.float32), "<f4", "VEC3", 5126, 34962)
    face_uv = push(fuv.astype(np.float32), "<f4", "VEC2", 5126, 34962)
    face_jnt = push(fj, "u1", "VEC4", 5121, 34962)
    face_wgt = push(fw.astype(np.float32), "<f4", "VEC4", 5126, 34962)
    face_idx = push(fidx.astype(np.uint16), "<u2", "SCALAR", 5123, 34963)
    g["bufferViews"] += views
    for a in accs:
        a["bufferView"] += base_views
    g["accessors"] += accs

    prim["attributes"]["POSITION"] = remap(body_pos)
    prim["attributes"]["NORMAL"] = remap(body_nrm)
    prim["attributes"]["TEXCOORD_0"] = remap(body_uv)
    prim["attributes"]["JOINTS_0"] = remap(body_jnt)
    prim["attributes"]["WEIGHTS_0"] = remap(body_wgt)

    g.setdefault("images", []).append({"uri": ATLAS_NAME})
    g.setdefault("textures", []).append({"sampler": 0, "source": len(g["images"]) - 1})
    g["materials"].append({
        "name": "PlayerFace",
        "doubleSided": False,
        "alphaMode": "MASK",
        "alphaCutoff": 0.5,
        "pbrMetallicRoughness": {
            "baseColorTexture": {"index": len(g["textures"]) - 1},
            "metallicFactor": 0.0,
            "roughnessFactor": 0.85,
        },
    })
    g["meshes"][0]["primitives"].append({
        "attributes": {
            "POSITION": remap(face_pos),
            "NORMAL": remap(face_nrm),
            "TEXCOORD_0": remap(face_uv),
            "JOINTS_0": remap(face_jnt),
            "WEIGHTS_0": remap(face_wgt),
        },
        "indices": remap(face_idx),
        "material": len(g["materials"]) - 1,
    })
    g["buffers"][0]["byteLength"] = len(blob)
    g["buffers"][0]["uri"] = "Gost2.bin"

    with open(SRC_BIN, "wb") as f:
        f.write(blob)
    with open(SRC_GLTF, "w", encoding="utf-8") as f:
        json.dump(g, f, ensure_ascii=False, indent=1)
    print("wrote", SRC_GLTF, SRC_BIN)

    draw_atlas(os.path.join(HERE, ATLAS_NAME))


# ---------------------------------------------------------------- 表情アトラス
# 絵柄: まるい目（光と瞳の色つき）と小さい口のやさしい顔。表情は目・まぶた・眉・口・ほっぺ・汗/涙などの組み合わせで作る。
# 線は「入り・抜き」のある筆の線（端が細い）で描く。太さが一定の線だと、記号のように見えて表情が硬くなる。
#
# 描き方の決まり:
#   - アルファ 0.5 で抜くので、塗りはすべてくっきりした形で描く（ぼかしは使えない）。
#   - ステージセレクトのゴースト（PersonaCutIn）は色を使わず、明るさ 0.16 未満だけを墨で描く。
#     目・口・眉など表情の芯は必ず DARK で描き、色の付いた部品（ほっぺ・ハート）には
#     DARK の縁取りか線を添える。白（ハイライト）はその画面では体の明るい色になり、光として見える。
#   - 顔に描くのは目・まぶた・眉・口・ほっぺだけ。汗・怒りマーク・Z・鼻ちょうちん・キラキラ・涙は
#     顔の外の 2D エフェクト（PersonaGhostFx の粒。ステージは sys_PlayerEmote）で出す。
#   - ステージ（Lit）では色がそのまま見える。
def face_px(x, y):
    """メッシュ空間 (x, y) → セル内ピクセル（256 基準）。正面から見て左が +X。"""
    return ((FACE_X1 - x) / (FACE_X1 - FACE_X0) * CELL, (FACE_Y1 - y) / (FACE_Y1 - FACE_Y0) * CELL)


# 部品は「設計座標」（1セル 256）で描き、Pen が顔の中心 FACE_CENTER を基準に ZOOM 倍へ広げる。
# 線の太さ・目の大きさもまとめて大きくなるので、顔全体の大きさは ZOOM だけで変えられる。
ZOOM = 1.4
FACE_CENTER = (128.0, 134.0)
# ZOOM 後に「目 = 中心から左右 54px・上 34px」「口 = 中心から下 30px」になる位置。
EYE_L = (FACE_CENTER[0] - 54 / ZOOM, FACE_CENTER[1] - 34 / ZOOM)   # 正面から見て左の目
EYE_R = (FACE_CENTER[0] + 54 / ZOOM, FACE_CENTER[1] - 34 / ZOOM)
MOUTH = (FACE_CENTER[0], FACE_CENTER[1] + 30 / ZOOM)
CHEEK_L = (FACE_CENTER[0] - 88 / ZOOM, FACE_CENTER[1] + 6 / ZOOM)
CHEEK_R = (FACE_CENTER[0] + 88 / ZOOM, FACE_CENTER[1] + 6 / ZOOM)

# 出力の解像度（1セル = CELL * OUT_SCALE ピクセル）。線の入り・抜きがつぶれないよう 512px にする。
OUT_SCALE = 2

BLUSH = (255, 146, 182, 255)
BLUSH_HI = (255, 204, 222, 255)  # ほっぺの光（左上の小さな楕円）
BLUSH_LINE = (214, 86, 132, 255)
BLUSH_ANGRY = (246, 96, 118, 255)  # ぷんぷんの赤いほっぺ
IRIS = (38, 20, 72, 255)         # 瞳の下の照り返し（ステージセレクトでも墨になる明るさ 0.14）
# 瞳の色（上は暗く、下へ向かってすみれ色になるグラデーション）。
# ステージセレクトでは明るさ 0.16 以上が「色」として残る（ModelCapture が色相を渡す）。
IRIS_DEEP = (70, 42, 168, 255)
IRIS_COLOR = (132, 104, 246, 255)
IRIS_LIGHT = (186, 170, 255, 255)
TEAR = (160, 214, 255, 255)      # うるんだ目の下の光
TONGUE = (232, 92, 120, 255)
MOUTH_IN = (52, 14, 30, 255)     # 口の中（DARK よりわずかに赤い。明るさ 0.13 で墨の範囲）
ANGER = (238, 64, 84, 255)


class Pen:
    def __init__(self, img, ox, oy):
        self.img = img
        self.d = ImageDraw.Draw(img)
        self.ox, self.oy = ox, oy

    def grad_poly(self, pts, y_a, col_a, y_b, col_b, y_c=None, col_c=None):
        """縦のグラデーションで塗った多角形。y は設計座標。y_a で col_a、y_b で col_b（y_c があれば col_c まで続ける）。"""
        q = [self.p(x, y) for x, y in pts]
        xs = [v[0] for v in q]
        ys = [v[1] for v in q]
        x0, y0 = int(np.floor(min(xs))) - 2, int(np.floor(min(ys))) - 2
        x1, y1 = int(np.ceil(max(xs))) + 2, int(np.ceil(max(ys))) + 2
        w, h = x1 - x0, y1 - y0
        mask = Image.new("L", (w, h), 0)
        ImageDraw.Draw(mask).polygon([(x - x0, y - y0) for x, y in q], fill=255)
        rows = np.arange(h) + y0 + 0.5
        to_design = lambda yy: self.p(0.0, yy)[1]
        stops = [(to_design(y_a), np.array(col_a, np.float64)), (to_design(y_b), np.array(col_b, np.float64))]
        if y_c is not None:
            stops.append((to_design(y_c), np.array(col_c, np.float64)))
        col = np.zeros((h, 4))
        for i in range(h):
            y = rows[i]
            if y <= stops[0][0]:
                col[i] = stops[0][1]
                continue
            col[i] = stops[-1][1]
            for (ya, ca), (yb, cb) in zip(stops[:-1], stops[1:]):
                if y <= yb:
                    t = (y - ya) / max(yb - ya, 1e-6)
                    t = t * t * (3 - 2 * t)
                    col[i] = ca * (1 - t) + cb * t
                    break
        grad = np.repeat(col[:, None, :], w, axis=1).round().clip(0, 255).astype(np.uint8)
        self.img.paste(Image.fromarray(grad, "RGBA"), (x0, y0), mask)

    def grad_ellipse(self, cx, cy, rx, ry, *stops, n=96):
        pts = [(cx + rx * np.cos(2 * np.pi * i / n), cy + ry * np.sin(2 * np.pi * i / n)) for i in range(n)]
        self.grad_poly(pts, *stops)

    def p(self, x, y):
        x = FACE_CENTER[0] + (x - FACE_CENTER[0]) * ZOOM
        y = FACE_CENTER[1] + (y - FACE_CENTER[1]) * ZOOM
        return ((self.ox + x) * SS, (self.oy + y) * SS)

    def poly(self, pts, fill=DARK):
        self.d.polygon([self.p(x, y) for x, y in pts], fill=fill)

    def ellipse(self, cx, cy, rx, ry, fill=DARK):
        x0, y0 = self.p(cx - rx, cy - ry)
        x1, y1 = self.p(cx + rx, cy + ry)
        self.d.ellipse([x0, y0, x1, y1], fill=fill)

    def ring(self, cx, cy, rx, ry, w, fill=DARK):
        x0, y0 = self.p(cx - rx, cy - ry)
        x1, y1 = self.p(cx + rx, cy + ry)
        self.d.ellipse([x0, y0, x1, y1], outline=fill, width=max(1, int(w * ZOOM * SS)))

    def line(self, pts, w, fill=DARK):
        """太さ一定の線（丸い端）。"""
        q = [self.p(x, y) for x, y in pts]
        w = w * ZOOM
        self.d.line(q, fill=fill, width=int(w * SS), joint="curve")
        r = w * SS / 2
        for x, y in (q[0], q[-1]):
            self.d.ellipse([x - r, y - r, x + r, y + r], fill=fill)

    def stroke(self, pts, w, fill=DARK, taper_in=0.35, taper_out=0.35, min_ratio=0.3):
        """入り・抜きのある筆の線。pts は中心線（設計座標）。端へ向かって細くなる。"""
        pts = np.asarray(pts, dtype=np.float64)
        if len(pts) < 2:
            return
        seg = np.linalg.norm(np.diff(pts, axis=0), axis=1)
        s = np.r_[0.0, np.cumsum(seg)]
        t = s / max(s[-1], 1e-9)
        prof = np.ones_like(t)
        if taper_in > 0:
            prof = np.minimum(prof, np.clip(t / taper_in, 0, 1) ** 0.6)
        if taper_out > 0:
            prof = np.minimum(prof, np.clip((1 - t) / taper_out, 0, 1) ** 0.6)
        width = w * (min_ratio + (1 - min_ratio) * prof)
        tang = np.gradient(pts, axis=0)
        tang /= np.maximum(np.linalg.norm(tang, axis=1, keepdims=True), 1e-9)
        nrm = np.stack([-tang[:, 1], tang[:, 0]], axis=1)
        left = pts + nrm * (width[:, None] / 2)
        right = pts - nrm * (width[:, None] / 2)
        self.poly([tuple(v) for v in np.r_[left, right[::-1]]], fill)
        for k in (0, -1):
            r = width[k] / 2
            self.ellipse(pts[k, 0], pts[k, 1], r, r, fill)

    @staticmethod
    def curve(fn, t0, t1, n=40):
        return [fn(t0 + (t1 - t0) * i / n) for i in range(n + 1)]


def both_eyes(pen, fn):
    """fn(pen, cx, cy, s) を左右の目に。s は外側の向き（左目 -1 / 右目 +1）。"""
    fn(pen, EYE_L[0], EYE_L[1], -1)
    fn(pen, EYE_R[0], EYE_R[1], +1)


def lidded_ellipse(cx, cy, rx, ry, lid, n=72):
    """楕円の上を、まぶたの線 lid(x) で切った形の点列。"""
    pts = []
    for i in range(n):
        th = 2 * np.pi * i / n
        x = cx + rx * np.cos(th)
        y = cy + ry * np.sin(th)
        pts.append((x, max(y, lid(x))))
    return pts


# ---- 目 ----
def iris_fill(pen, cx, cy, rx, ry, top):
    """瞳の色。上（top より上）は暗いまま、下へ向かってすみれ色。"""
    pen.grad_poly([(cx + rx * np.cos(2 * np.pi * i / 96), cy + ry * np.sin(2 * np.pi * i / 96)) for i in range(96)],
                  top, DARK, cy + ry * 0.35, IRIS_DEEP, cy + ry, IRIS_COLOR)


def eye_open(pen, cx, cy, s, rx=14.0, ry=19.0, hl=1.0, iris=True, look=(0.0, 0.0)):
    """ふつうの開いた目。暗い縁＋すみれ色のグラデーションの瞳＋下の照り返し＋大小2つの光。光は両目とも左上。"""
    pen.ellipse(cx, cy, rx, ry)
    lx, ly = look
    if iris:
        iris_fill(pen, cx, cy, rx - 1.7, ry - 1.7, cy - ry * 0.15 + ly)
        pen.ellipse(cx + lx, cy + ry * 0.56 + ly, rx * 0.50, ry * 0.20, IRIS_LIGHT)
    pen.ellipse(cx - rx * 0.30 + lx, cy - ry * 0.34 + ly, rx * 0.40 * hl, ry * 0.31 * hl, WHITE)
    pen.ellipse(cx + rx * 0.36 + lx, cy + ry * 0.16 + ly, rx * 0.16 * hl, rx * 0.16 * hl, WHITE)


def eye_lidded(pen, cx, cy, s, lid, rx=14.0, ry=19.0, hl=1.0, lid_w=5.0):
    """まぶたが下りた目（怒り・ねむい）。lid(x) より上を切り、まぶたの線を太めに引く。"""
    pen.poly(lidded_ellipse(cx, cy, rx, ry, lid))
    # 瞳の色（まぶたの下にのぞく所だけ）
    top = lid(cx)
    pen.grad_poly(lidded_ellipse(cx, cy, rx - 1.7, ry - 1.7, lambda x: lid(x) + 1.7),
                  max(top + 1.5, cy - ry * 0.15), DARK, cy + ry * 0.35, IRIS_DEEP, cy + ry, IRIS_COLOR)
    # 光はまぶたより下へ
    hy = max(cy - ry * 0.2, top + ry * 0.28)
    pen.ellipse(cx + rx * 0.33 * s * 0 - rx * 0.28, hy, rx * 0.30 * hl, ry * 0.18 * hl, WHITE)
    pen.ellipse(cx + rx * 0.36, cy + ry * 0.30, rx * 0.13 * hl, rx * 0.13 * hl, WHITE)
    xs = np.linspace(cx - rx * 1.06, cx + rx * 1.06, 24)
    pen.stroke([(x, lid(x) - 0.6) for x in xs], lid_w, taper_in=0.2, taper_out=0.2, min_ratio=0.55)


def eye_shut_happy(pen, cx, cy, s, w=15.0, h=13.0, lw=6.4):
    """^ の形（にっこり閉じた目）。"""
    pen.stroke(Pen.curve(lambda t: (cx + t * w, cy + 6 - h * (1 - t * t)), -1, 1), lw)


def eye_shut_soft(pen, cx, cy, s, w=15.0, h=7.0, lw=5.8, lashes=False):
    """︶ の形（安らかに閉じた目）。lashes で外側にまつげを2本。"""
    pen.stroke(Pen.curve(lambda t: (cx + t * w, cy - 1 + h * (1 - t * t)), -1, 1), lw, taper_in=0.3, taper_out=0.3)
    if lashes:
        ox = cx + s * w
        pen.stroke([(ox - s * 1.5, cy - 0.5), (ox + s * 4.5, cy + 3.5)], 2.6, taper_in=0.0, taper_out=0.8)
        pen.stroke([(ox - s * 4.0, cy + 2.5), (ox + s * 1.0, cy + 7.5)], 2.4, taper_in=0.0, taper_out=0.8)


def eye_blink(pen, cx, cy, s):
    pen.stroke(Pen.curve(lambda t: (cx + t * 15, cy + 3 + 3.5 * (1 - t * t)), -1, 1), 5.6, taper_in=0.3, taper_out=0.3)


def eye_squeeze(pen, cx, cy, s, size=12.5, lw=6.2):
    """> < の形。とがった先を顔の中心へ向ける。2本の筆の線を先で重ね、外側の端を細く抜く。"""
    tip = (cx - s * (size - 2.0), cy)
    for sign in (-1, 1):
        start = (cx + s * size, cy + sign * size)
        mid = ((start[0] + tip[0]) / 2, (start[1] + tip[1]) / 2 + sign * 1.6)
        pts = [tuple((1 - t) ** 2 * np.array(start) + 2 * (1 - t) * t * np.array(mid) + t * t * np.array(tip))
               for t in np.linspace(0, 1, 18)]
        pen.stroke(pts, lw, taper_in=0.5, taper_out=0.0, min_ratio=0.3)
    pen.ellipse(tip[0], tip[1], lw * 0.5, lw * 0.5)


def eye_spiral(pen, cx, cy, s):
    pts = []
    turns = 2.4
    for i in range(160):
        th = i / 159 * turns * 2 * np.pi
        r = 1.0 + 14.5 * i / 159
        pts.append((cx + s * r * np.cos(th), cy + r * np.sin(th)))
    pen.stroke(pts, 4.4, taper_in=0.5, taper_out=0.08, min_ratio=0.25)


def eye_white(pen, cx, cy, s, r=13.5, pupil=6.5, look=(0.0, 1.0)):
    """白目＋小さい黒目（びっくり）。白目は縁取りで形を見せる。"""
    pen.ellipse(cx, cy, r + 2.6, r + 2.6 + 1.5)
    pen.ellipse(cx, cy, r, r + 1.5, WHITE)
    px, py = cx + look[0], cy + look[1]
    # 小さな黒目のまわりに、すみれ色の瞳の輪
    pen.ellipse(px, py, pupil + 1.6, pupil + 2.4)
    pen.grad_ellipse(px, py, pupil + 0.4, pupil + 1.2, py - pupil, IRIS_DEEP, py + pupil, IRIS_COLOR)
    pen.ellipse(px, py - 0.4, pupil * 0.62, pupil * 0.62 + 0.6)
    pen.ellipse(px - pupil * 0.35, py - pupil * 0.4, pupil * 0.32, pupil * 0.32, WHITE)


def brow(pen, cx, cy, s, inner_dy, outer_dy, w=5.0, bend=2.0):
    """眉。inner_dy / outer_dy は目の中心からの高さ（マイナスが上）。bend で山なりにする。"""
    a = np.array([cx - s * 12.5, cy + inner_dy])
    b = np.array([cx + s * 13.5, cy + outer_dy])
    m = (a + b) / 2 + np.array([0.0, -bend])
    pts = [tuple((1 - t) ** 2 * a + 2 * (1 - t) * t * m + t * t * b) for t in np.linspace(0, 1, 24)]
    pen.stroke(pts, w, taper_in=0.15, taper_out=0.55, min_ratio=0.35)


# ---- 口 ----
def mouth_smile(pen, w=12.0, depth=6.0, dy=0.0, lw=5.0, dimples=True):
    mx, my = MOUTH
    pen.stroke(Pen.curve(lambda t: (mx + t * w, my + dy + depth * (1 - t * t)), -1, 1), lw, taper_in=0.3, taper_out=0.3)
    if dimples:
        # 口角の小さな上がり（にっこりして見える）
        for sx in (-1, 1):
            pen.stroke([(mx + sx * (w - 0.5), my + dy + 0.8), (mx + sx * (w + 2.5), my + dy - 2.4)], 2.6, taper_in=0.0, taper_out=0.9)


def mouth_open(pen, w=17.0, depth=19.0, dy=-4.0, tongue=True, top_curve=2.5):
    """開けた口（笑顔）。舌は口の形の内側にだけ描く。"""
    mx, my = MOUTH
    top_y = my + dy
    f = lambda t: (1 - t ** 4) ** 0.7
    top = Pen.curve(lambda t: (mx + t * w, top_y + top_curve * (1 - t * t)), -1, 1)
    bot = Pen.curve(lambda t: (mx + t * w, top_y + depth * f(t)), 1, -1)
    pen.poly(top + bot, DARK)
    # 口の中（少し赤い暗色）を一回り小さく
    tw = w - 2.2
    top_i = Pen.curve(lambda t: (mx + t * tw, top_y + 2.0 + top_curve * (1 - t * t)), -1, 1)
    bot_i = Pen.curve(lambda t: (mx + t * tw, top_y + (depth - 2.2) * f(t)), 1, -1)
    pen.poly(top_i + bot_i, MOUTH_IN)
    if tongue:
        k = 0.62
        lower = [(mx + t * tw, top_y + (depth - 2.4) * f(t)) for t in np.linspace(-k, k, 24)]
        upper = [(mx + t * tw, top_y + depth * 0.50 - 2.6 * (1 - (t / k) ** 2)) for t in np.linspace(k, -k, 24)]
        pen.poly(lower + upper, TONGUE)


def mouth_cat(pen, w=7.5, dy=2.5, lw=4.2):
    """ω の口。"""
    mx, my = MOUTH
    for x0 in (mx - w, mx):
        pen.stroke(Pen.curve(lambda t: (x0 + t * w, my + dy + 4.8 * np.sin(np.pi * t)), 0, 1, 20), lw, taper_in=0.25, taper_out=0.25)


def mouth_o(pen, rx=6.5, ry=8.0, dy=5.0):
    mx, my = MOUTH
    pen.ellipse(mx, my + dy, rx, ry)
    pen.ellipse(mx, my + dy + ry * 0.25, rx * 0.62, ry * 0.55, MOUTH_IN)


def mouth_frown(pen, w=13.0, depth=6.0, dy=8.0, lw=5.0, wobble=0.0):
    mx, my = MOUTH
    pen.stroke(Pen.curve(lambda t: (mx + t * w, my + dy - depth * (1 - t * t) + wobble * np.sin(t * np.pi * 3)), -1, 1), lw,
               taper_in=0.3, taper_out=0.3)


def mouth_wavy(pen, w=15.0, amp=2.8, waves=2.0, dy=4.0, lw=4.6):
    mx, my = MOUTH
    pen.stroke(Pen.curve(lambda t: (mx + t * w, my + dy + amp * np.sin(t * np.pi * waves)), -1, 1, 60), lw, taper_in=0.2, taper_out=0.2)


def mouth_pout(pen, w=9.0, dy=8.0):
    """への字（ふくれっつら）。"""
    mx, my = MOUTH
    pen.stroke([(mx - w, my + dy + 2.5), (mx - w * 0.3, my + dy - 2.5), (mx + w * 0.3, my + dy - 2.5), (mx + w, my + dy + 2.5)], 5.0,
               taper_in=0.3, taper_out=0.3)


def mouth_grit(pen, w=14.0, h=9.0, dy=3.0):
    """歯を食いしばる口。角の丸い口に白い歯。"""
    mx, my = MOUTH
    y = my + dy
    pts = Pen.curve(lambda t: (mx + w * np.sign(np.cos(t)) * abs(np.cos(t)) ** 0.35, y + h * np.sign(np.sin(t)) * abs(np.sin(t)) ** 0.35), 0, 2 * np.pi, 64)
    pen.poly(pts, DARK)
    ip = [(mx + (x - mx) * 0.80, y + (yy - y) * 0.66) for x, yy in pts]
    pen.poly(ip, WHITE)
    pen.line([(mx - w * 0.78, y), (mx + w * 0.78, y)], 1.8)
    for k in (-2, -1, 0, 1, 2):
        x = mx + k * w * 0.27
        pen.line([(x, y - h * 0.62), (x, y + h * 0.62)], 1.6)


# ---- ほっぺ・汗・涙など ----
def cheeks(pen, rx=12.0, ry=6.5, lines=3, color=BLUSH):
    for cx, cy in (CHEEK_L, CHEEK_R):
        pen.ellipse(cx, cy, rx, ry, color)
        pen.ellipse(cx - rx * 0.38, cy - ry * 0.30, rx * 0.30, ry * 0.26, BLUSH_HI)
        # 「///」。色の消える画面でも、ほっぺがあると分かるように暗い線で描く。
        for k in range(lines):
            off = (k - (lines - 1) / 2) * rx * 0.46
            pen.stroke([(cx + off + 2.4, cy - ry * 0.55), (cx + off - 2.4, cy + ry * 0.55)], 2.2, taper_in=0.2, taper_out=0.5)


def heart(pen, cx, cy, size, color, outline=3.0):
    if outline > 0.0:
        heart(pen, cx, cy + outline * 0.15, size + outline, DARK, 0.0)   # 縁取り
    pts = []
    for i in range(80):
        t = 2 * np.pi * i / 80
        hx = 16 * np.sin(t) ** 3
        hy = 13 * np.cos(t) - 5 * np.cos(2 * t) - 2 * np.cos(3 * t) - np.cos(4 * t)
        pts.append((cx + hx / 17.0 * size, cy - hy / 17.0 * size))
    pen.poly(pts, color)


# ---- 表情 ----
def draw_normal(pen):
    both_eyes(pen, eye_open)
    mouth_smile(pen)


def draw_blink(pen):
    both_eyes(pen, eye_blink)
    mouth_smile(pen)


def draw_happy(pen):
    both_eyes(pen, eye_shut_happy)
    mouth_open(pen)
    cheeks(pen)


def draw_excited(pen):
    both_eyes(pen, lambda p, cx, cy, s: eye_open(p, cx, cy, s, rx=15.5, ry=21.0, hl=1.2))
    mouth_open(pen, w=14.0, depth=16.0)
    cheeks(pen, 10.5, 5.5)


def draw_land(pen):
    both_eyes(pen, eye_squeeze)
    mouth_o(pen, rx=7.5, ry=5.0, dy=4.0)


def draw_worried(pen):
    both_eyes(pen, lambda p, cx, cy, s: eye_open(p, cx, cy, s, rx=12.5, ry=17.0, look=(0.0, 1.5)))
    both_eyes(pen, lambda p, cx, cy, s: brow(p, cx, cy, s, -33, -24, bend=-1.5))
    mouth_wavy(pen)


def draw_pain(pen):
    both_eyes(pen, lambda p, cx, cy, s: eye_squeeze(p, cx, cy, s, 13.0))
    both_eyes(pen, lambda p, cx, cy, s: brow(p, cx, cy, s, -31, -22, bend=-1.0))
    mouth_grit(pen)


def draw_dead(pen):
    both_eyes(pen, eye_spiral)
    mouth_wavy(pen, w=12.0, amp=2.4, waves=3.0, dy=6.0)


def draw_surprised(pen):
    both_eyes(pen, eye_white)
    both_eyes(pen, lambda p, cx, cy, s: p.stroke(Pen.curve(lambda t: (cx + t * 12, cy - 30 - 5 * (1 - t * t)), -1, 1), 4.6,
                                                taper_in=0.35, taper_out=0.35))
    mouth_o(pen, rx=7.5, ry=10.0, dy=7.0)


def draw_relaxed(pen):
    both_eyes(pen, eye_shut_soft)
    mouth_smile(pen, w=10.0, depth=5.0)
    cheeks(pen, 10.0, 5.0, lines=2)


def draw_angry(pen):
    def eye(p, cx, cy, s):
        lid = lambda x: cy - 9.0 - 0.42 * (x - cx) * s          # 内側が低い（目つきが鋭い）
        eye_lidded(p, cx, cy + 1.0, s, lid, rx=13.0, ry=17.0, lid_w=4.4)
    both_eyes(pen, eye)
    both_eyes(pen, lambda p, cx, cy, s: brow(p, cx, cy, s, -19, -32, w=6.0, bend=0.5))
    mouth_pout(pen)
    cheeks(pen, 13.0, 7.0, lines=2, color=BLUSH_ANGRY)


def draw_sad(pen):
    def eye(p, cx, cy, s):
        eye_open(p, cx, cy, s, rx=14.0, ry=19.0, hl=1.3)
        # 涙でうるんだ下の光
        p.stroke(Pen.curve(lambda t: (cx + t * 9.5, cy + 12.5 + 2.2 * (1 - t * t)), -1, 1, 16), 2.6, TEAR, 0.4, 0.4)
    both_eyes(pen, eye)
    both_eyes(pen, lambda p, cx, cy, s: brow(p, cx, cy, s, -34, -24, bend=-1.5))
    mouth_frown(pen, w=11.0, depth=4.5, dy=9.0)


def draw_bliss(pen):
    # なでられてうっとり: やわらかい ^ の目＋ω口＋濃いめのほっぺ
    both_eyes(pen, lambda p, cx, cy, s: eye_shut_happy(p, cx, cy, s, w=14.0, h=10.0, lw=5.8))
    mouth_cat(pen)
    cheeks(pen, 14.0, 8.0)


def draw_love(pen):
    both_eyes(pen, lambda p, cx, cy, s: (heart(p, cx, cy - 1, 15.5, ANGER),
                                         p.ellipse(cx - 6.5, cy - 7.5, 3.4, 2.8, WHITE),
                                         p.ellipse(cx + 5.0, cy + 2.0, 1.6, 1.6, WHITE)))
    mouth_open(pen, w=15.0, depth=17.0)
    cheeks(pen, 12.0, 6.5)


def draw_sleepy(pen):
    # まぶたが半分下りた目＋あくびの口
    def eye(p, cx, cy, s):
        # まぶたは下へふくらむ弧（重たく下りた、とろんとした目）。外側が少し下がる。
        # 半分以上下りたまぶた。下にのぞく瞳は細く、まぶたは外側へ垂れる。
        lid = lambda x: cy + 4.5 + 2.0 * (1 - ((x - cx) / 14.0) ** 2) + 0.16 * (x - cx) * s
        eye_lidded(p, cx, cy, s, lid, rx=13.5, ry=15.0, hl=0.75, lid_w=5.4)
    both_eyes(pen, eye)
    mx, my = MOUTH
    pen.ellipse(mx, my + 6.0, 7.5, 9.0)
    pen.ellipse(mx, my + 7.5, 5.2, 6.4, MOUTH_IN)
    pen.ellipse(mx, my + 11.0, 4.2, 2.6, TONGUE)
    cheeks(pen, 10.0, 5.0, lines=0)


def draw_sleep(pen):
    # すやすや: まつげ付きの閉じた目＋小さく開いた口（Z・鼻ちょうちんは 2D のエフェクトで別に出す）
    both_eyes(pen, lambda p, cx, cy, s: eye_shut_soft(p, cx, cy + 2.0, s, w=14.0, h=6.0, lw=5.2, lashes=True))
    mx, my = MOUTH
    pen.ellipse(mx, my + 7.0, 4.6, 3.8)
    pen.ellipse(mx, my + 7.8, 2.9, 2.2, MOUTH_IN)
    cheeks(pen, 10.5, 5.5, lines=0)


DRAWERS = {
    "Normal": draw_normal, "Blink": draw_blink, "Happy": draw_happy, "Excited": draw_excited,
    "Land": draw_land, "Worried": draw_worried, "Pain": draw_pain, "Dead": draw_dead,
    "Surprised": draw_surprised, "Relaxed": draw_relaxed, "Angry": draw_angry, "Sad": draw_sad,
    "Bliss": draw_bliss, "Love": draw_love, "Sleepy": draw_sleepy, "Sleep": draw_sleep,
}


def draw_atlas(path):
    big = Image.new("RGBA", (ATLAS_COLS * CELL * SS, ATLAS_ROWS * CELL * SS), (0, 0, 0, 0))
    for i, name in enumerate(EXPRESSIONS):
        c, r = i % ATLAS_COLS, i // ATLAS_COLS
        pen = Pen(big, c * CELL, r * CELL)
        DRAWERS[name](pen)
    # 乗算済みアルファで縮小し、縁の色が黒くにじまないようにする。
    size = (ATLAS_COLS * CELL * OUT_SCALE, ATLAS_ROWS * CELL * OUT_SCALE)
    img = big.convert("RGBa").resize(size, Image.LANCZOS).convert("RGBA")
    # 完全に透明な画素の色は顔の暗い色にしておく（ミップで縁が白っぽく浮かないように）。
    arr = np.array(img)
    arr[arr[..., 3] == 0, :3] = DARK[:3]
    Image.fromarray(arr, "RGBA").save(path)
    print("wrote", path)


if __name__ == "__main__":
    main()
