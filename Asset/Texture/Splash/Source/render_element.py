# キービジュアル用の素材（ゴースト・ペット・棺・時の足場など）を、背景透過の PNG で 1 つずつレンダリングする。
#   blender -b --factory-startup -P render_element.py -- <project_root> <out.png> <W> <H> <samples> '<json>'
# json: {"items":[{"path":..., "loc":[x,y,z], "rot":[deg..], "scale":s, "ghost":1, "action":"Move", "t":0.5}],
#        "view":[az, el], "lens":50, "fit":1.1, "key":[az, el, energy], "rim":energy, "glow":[r,g,b]}
import bpy, sys, os, math, json
from mathutils import Vector, Euler

argv = sys.argv[sys.argv.index('--') + 1:]
ROOT, OUT = argv[0], argv[1]
RW, RH, SAMPLES = int(argv[2]), int(argv[3]), int(argv[4])
P = json.loads(argv[5]); g = lambda k, d: P.get(k, d)
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
GLOW = tuple(g('glow', (0.55, 0.22, 1.0)))

def ghostify(objs):
    for o in objs:
        if o.type != 'MESH': continue
        for slot in o.material_slots:
            m = slot.material
            if not m or m.get('_g'): continue
            m['_g'] = 1; nt = m.node_tree; p = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
            if m.name.startswith('PlayerFace'):
                # 表情パーツ（sys_PlayerFace のアトラス）はゴーストの色を乗せず、ゲーム内と同じ色で見せる。
                # 暗い夜の背景に沈まないよう、テクスチャの色を少しだけ自発光させる。
                bl = p.inputs['Base Color'].links
                if bl:
                    nt.links.new(bl[0].from_socket, p.inputs['Emission Color'])
                    p.inputs['Emission Strength'].default_value = float(g('face_emit', 0.35))
                continue
            lw = nt.nodes.new('ShaderNodeLayerWeight'); lw.inputs['Blend'].default_value = 0.35
            rp = nt.nodes.new('ShaderNodeMath'); rp.operation = 'POWER'; rp.inputs[1].default_value = 2.5; nt.links.new(lw.outputs['Facing'], rp.inputs[0])
            rs = nt.nodes.new('ShaderNodeMath'); rs.operation = 'MULTIPLY_ADD'; rs.inputs[1].default_value = float(g('rim_str', 2.4)); rs.inputs[2].default_value = float(g('core_str', 0.04))
            nt.links.new(rp.outputs[0], rs.inputs[0])
            p.inputs['Emission Color'].default_value = (*GLOW, 1); nt.links.new(rs.outputs[0], p.inputs['Emission Strength'])
            p.inputs['Roughness'].default_value = 0.55
            bl = p.inputs['Base Color'].links
            if bl:
                tm = nt.nodes.new('ShaderNodeMix'); tm.data_type = 'RGBA'; tm.blend_type = 'MULTIPLY'; tm.inputs['Factor'].default_value = 1.0
                nt.links.new(bl[0].from_socket, tm.inputs[6]); tm.inputs[7].default_value = tuple(g('tint', (0.72, 0.6, 1.0))) + (1,)
                nt.links.new(tm.outputs[2], p.inputs['Base Color'])

def clean_face(objs, root):
    # Gost2 の顔は、元の「くぼんだ目と口」を頭の表面へ押し戻して平らにしてある（make_player_face.py）。
    # 押し戻した口の壁が、面積ほぼ 0 の三角形や裏返った三角形として残り、
    # 拡大した一枚絵では昔のニヤリ口の形をした黒い破線に見える。顔の前の範囲でだけ、それらを取り除く。
    # 座標は glTF 読み込み後のメッシュ空間（Blender: x, y=-glTF z, z=glTF y）。顔は +Y を向く。
    import bmesh
    for o in objs:
        if o.type != 'MESH': continue
        if any(s.material and s.material.name.startswith('PlayerFace') for s in o.material_slots) and len(o.material_slots) == 1:
            continue
        bpy.context.view_layer.update()
        M = root.matrix_world.inverted() @ o.matrix_world   # メッシュ空間 → glTF 読み込み直後の空間
        R = M.to_3x3().inverted().transposed()
        bm = bmesh.new(); bm.from_mesh(o.data)
        face_mat = {i for i, s in enumerate(o.material_slots) if s.material and s.material.name.startswith('PlayerFace')}
        # まず、同じ点へ押し戻された頂点どうしを1つにまとめる（穴を開けずに、つぶれた三角形を消す）。
        # 顔パーツ（板）の頂点は対象外。
        plate_verts = {v for f in bm.faces if f.material_index in face_mat for v in f.verts}
        region = []
        for v in bm.verts:
            if v in plate_verts: continue
            c = M @ v.co
            if abs(c.x) < 0.26 and 0.5 < c.z < 0.95 and c.y > 0.0: region.append(v)
        scale = M.to_scale().x
        bmesh.ops.remove_doubles(bm, verts=region, dist=float(g('clean_face_merge', 0.02)) / scale)
        bm.faces.ensure_lookup_table()
        kill = []
        for f in bm.faces:
            if f.material_index in face_mat: continue
            c = M @ f.calc_center_median()
            if abs(c.x) > 0.24 or not (0.5 < c.z < 0.95) or c.y < 0.03: continue
            n = (R @ f.normal).normalized()
            pts = [M @ v.co for v in f.verts]
            area = ((pts[1] - pts[0]).cross(pts[2] - pts[0])).length * 0.5 if len(pts) == 3 else 1.0
            if area < 2.0e-6 or n.y < 0.0:
                kill.append(f)
        bmesh.ops.delete(bm, geom=kill, context='FACES')
        bm.to_mesh(o.data); bm.free(); o.data.update()
        print('clean_face', o.name, 'removed', len(kill))

allmesh = []
for it in g('items', []):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=os.path.join(ROOT, it['path']))
    new = [o for o in bpy.data.objects if o not in before]
    root = bpy.data.objects.new('root', None); scene.collection.objects.link(root)
    for o in new:
        if o.parent is None: o.parent = root
        if o.name.startswith('Icosphere'): o.hide_render = True
    root.location = it.get('loc', (0, 0, 0)); root.rotation_euler = Euler([math.radians(a) for a in it.get('rot', (0, 0, 0))])
    s = it.get('scale', 1.0); root.scale = (s, s, s) if not isinstance(s, list) else s
    arm = next((o for o in new if o.type == 'ARMATURE'), None)
    if arm and it.get('action') and it['action'] in bpy.data.actions:
        arm.animation_data_create(); act = bpy.data.actions[it['action']]; arm.animation_data.action = act
        try:
            if act.slots: arm.animation_data.action_slot = act.slots[0]
        except Exception: pass
        f0, f1 = act.frame_range; scene.frame_set(int(f0 + (f1 - f0) * it.get('t', 0.5)))
    for nm, off in it.get('offsets', {}).items():
        o = next((o for o in new if o.name.startswith(nm)), None)
        if o:
            o.location += Vector(off[:3])
            if len(off) > 3: o.rotation_euler.rotate(Euler([math.radians(v) for v in off[3:6]]))
    if it.get('clean_face'): clean_face(new, root)
    if it.get('ghost'): ghostify(new)
    if it.get('emit'):
        for o in new:
            if o.type == 'MESH':
                for slot in o.material_slots:
                    m = slot.material; p = next((n for n in m.node_tree.nodes if n.type == 'BSDF_PRINCIPLED'), None) if m else None
                    if p and p.inputs['Base Color'].links:
                        nt = m.node_tree; nt.links.new(p.inputs['Base Color'].links[0].from_socket, p.inputs['Emission Color']); p.inputs['Emission Strength'].default_value = float(it['emit'])
    allmesh += [o for o in new if o.type == 'MESH' and not o.hide_render]
print('actions', [a.name for a in bpy.data.actions])
bpy.context.view_layer.update()
pts = [o.matrix_world @ Vector(c) for o in allmesh for c in o.bound_box]
c = sum(pts, Vector()) / len(pts); rad = max((q - c).length for q in pts)

# ライト: 左上から暖色の日差し（ゲームの敵）、右後ろから紫の縁取り、下から弱い青
def light(kind, az, el, energy, color, dist=10, size=3):
    a, e = math.radians(az), math.radians(el)
    d = Vector((math.sin(a) * math.cos(e), -math.cos(a) * math.cos(e), math.sin(e)))
    bpy.ops.object.light_add(type=kind, location=c + d * dist); l = bpy.context.active_object
    l.data.energy = energy; l.data.color = color
    if kind == 'AREA': l.data.size = size
    if kind == 'SUN': l.data.angle = math.radians(2)
    l.rotation_euler = (-d).to_track_quat('-Z', 'Y').to_euler(); return l
ka, ke, kE = g('key', [-40, 45, 3.5])
light('SUN', ka, ke, kE, tuple(g('key_col', (1.0, 0.86, 0.66))))
light('AREA', g('rim_az', 150), 20, float(g('rim', 900)) * (rad / 1.0) ** 2, GLOW, dist=rad * 3, size=rad * 2)
light('AREA', 20, -30, float(g('fill', 120)) * (rad / 1.0) ** 2, (0.4, 0.5, 1.0), dist=rad * 3, size=rad * 3)
world = bpy.data.worlds.new('W'); scene.world = world; world.use_nodes = True
bg = world.node_tree.nodes['Background']; bg.inputs['Color'].default_value = (0.25, 0.22, 0.45, 1); bg.inputs['Strength'].default_value = float(g('amb', 0.4))

cd = bpy.data.cameras.new('C'); cam = bpy.data.objects.new('C', cd); scene.collection.objects.link(cam); scene.camera = cam
cd.lens = float(g('lens', 60))
az, el = [math.radians(v) for v in g('view', [20, 10])]
vd = Vector((math.sin(az) * math.cos(el), -math.cos(az) * math.cos(el), math.sin(el)))
fov = 2 * math.atan(18 / cd.lens) * min(1.0, RH / RW) if RW >= RH else 2 * math.atan(18 / cd.lens)
dist = rad * float(g('fit', 1.15)) / math.sin(fov / 2)
cam.location = c + vd * dist; cam.rotation_euler = (-vd).to_track_quat('-Z', 'Y').to_euler(); cd.clip_end = dist * 10

scene.render.engine = 'CYCLES'
prefs = bpy.context.preferences.addons['cycles'].preferences
for dt in ('OPTIX', 'CUDA'):
    try:
        prefs.compute_device_type = dt; prefs.get_devices()
        if any(d.type == dt for d in prefs.devices):
            for d in prefs.devices: d.use = d.type == dt
            scene.cycles.device = 'GPU'; break
    except Exception: pass
scene.cycles.samples = SAMPLES; scene.cycles.use_denoising = True
scene.render.film_transparent = True
scene.render.resolution_x = RW; scene.render.resolution_y = RH; scene.render.resolution_percentage = 100
scene.view_settings.view_transform = 'AgX'
try: scene.view_settings.look = 'AgX - Medium High Contrast'
except Exception: pass
scene.view_settings.exposure = float(g('exposure', 0.0))

def center_mouth():
    # 顔パーツ（PlayerFace）の口を、このカメラから見て「両目の真ん中を通る顔の中心線」の上へ寄せる。
    # 頭の丸みとポーズの傾きのせいで、斜めから見ると口だけが横にずれて見えるため、
    # 口の行（アトラスのセル内 v = 0.56〜0.80）の UV だけを横にずらして見た目を補正する（一枚絵専用）。
    from bpy_extras.object_utils import world_to_camera_view
    EYE_L, EYE_R, MOUTH = (0.2881, 0.3896), (0.7100, 0.3896), (0.499, 0.6605)   # セル内の位置（make_player_face.py の通常顔）
    CELL = 0.25
    BAND = (0.56, 0.80)
    dg = bpy.context.evaluated_depsgraph_get()
    for o in [o for o in scene.objects if o.type == 'MESH' and not o.hide_render]:
        fidx = {i for i, s in enumerate(o.material_slots) if s.material and s.material.name.startswith('PlayerFace')}
        if not fidx: continue
        eo = o.evaluated_get(dg); me = eo.to_mesh(); me.calc_loop_triangles()
        uvs = me.uv_layers.active.data; mw = eo.matrix_world
        tris = [t for t in me.loop_triangles if t.material_index in fidx]
        def surf(cu, cv):
            # セル内座標 → glTF UV（u, v）→ Blender UV（u, 1-v）→ その UV がある体表面の点
            p = Vector((cu * CELL, 1.0 - cv * CELL))
            for t in tris:
                a, b, c = (uvs[l].uv for l in t.loops)
                den = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y)
                if abs(den) < 1e-12: continue
                w0 = ((b.y - c.y) * (p.x - c.x) + (c.x - b.x) * (p.y - c.y)) / den
                w1 = ((c.y - a.y) * (p.x - c.x) + (a.x - c.x) * (p.y - c.y)) / den
                w2 = 1 - w0 - w1
                if min(w0, w1, w2) < -1e-6: continue
                v = [me.vertices[me.loops[l].vertex_index].co for l in t.loops]
                return world_to_camera_view(scene, cam, mw @ (v[0] * w0 + v[1] * w1 + v[2] * w2)).to_2d() * Vector((RW, RH))
            return None
        L, R = surf(*EYE_L), surf(*EYE_R)
        if L is None or R is None: eo.to_mesh_clear(); continue
        mid = (L + R) * 0.5
        # 画面の横方向で両目の真ん中に合わせる（頭が少し傾いていても、見た目で口が真ん中に来るように）。
        e = Vector((1.0, 0.0))
        def off(cu):
            m = surf(cu, MOUTH[1]); return None if m is None else (m - mid).dot(e)
        cu = MOUTH[0]
        for _ in range(6):
            d0 = off(cu); d1 = off(cu + 0.01)
            if d0 is None or d1 is None or abs(d1 - d0) < 1e-6: break
            cu -= d0 / ((d1 - d0) / 0.01)
        print('center_mouth: before %.2f px, after %.2f px, shift %.4f (cell)' % (off(MOUTH[0]), off(cu), MOUTH[0] - cu))
        eo.to_mesh_clear()
        # 口の行の UV を (MOUTH[0] - cu) だけずらす → 表面の位置 cu に口の中心が来る。
        shift = (MOUTH[0] - cu) * CELL
        ouv = o.data.uv_layers.active.data
        for poly in o.data.polygons:
            if poly.material_index not in fidx: continue
            for li in poly.loop_indices:
                cv = (1.0 - ouv[li].uv.y) / CELL
                if BAND[0] <= cv <= BAND[1]: ouv[li].uv.x += shift
        o.data.update()

if g('center_mouth', 0): center_mouth()
scene.render.image_settings.file_format = 'PNG'; scene.render.image_settings.color_mode = 'RGBA'; scene.render.filepath = OUT
bpy.ops.render.render(write_still=True)
print('rendered', OUT)
