# 起動スプラッシュ用キーアート v2: ゲームのステージ（星雲に浮かぶ島・白い遺跡の壁・棺のゴール）をそのまま組み、
# 日差しを避けて壁の影の中を進むゴースト（ゲームと同じ暗い紫のテクスチャ＋紫の発光）を描く。
#   blender -b --factory-startup -P render_keyart_v2.py -- <project_root> <out.png> <W> <H> <samples> ['<json>']
import bpy, sys, os, math, json, random
from mathutils import Vector, Euler

argv = sys.argv[sys.argv.index('--') + 1:]
ROOT, OUT = argv[0], argv[1]
RW, RH, SAMPLES = int(argv[2]), int(argv[3]), int(argv[4])
P = json.loads(argv[5]) if len(argv) > 5 else {}
g = lambda k, d: P.get(k, d)

A = lambda p: os.path.join(ROOT, 'Asset/Model', p)
RUIN = lambda p: A('MyGame/建物/ダウンロードアセット/遺跡/' + p)
ISLAND = A('新規追加/Stage/2/Stage候補.gltf')
GHOST = A('MyGame/キャラクター/ダウンロードアセット/gost/Gost2.gltf')
WALL, WALL2 = RUIN('RuinWallSegment_01/遺跡_8.gltf'), RUIN('RuinWallSegment_02/遺跡_9.gltf')
PILLAR, PSEG, COL, RAIL = RUIN('RuinPillar_01/遺跡_7.gltf'), RUIN('PillarSegment_01/遺跡_3.gltf'), RUIN('RomanTypeCol_01/遺跡_5.gltf'), RUIN('RomanRail_01/遺跡_4.gltf')
GRAVE = [A('MyGame/建物/ダウンロードアセット/墓場/cemetary/grave%d.gltf' % i) for i in (1, 2, 3)]
COFFIN = A('MyGame/オブジェクト/棺桶/Coffin.gltf')
TREE = A('新規追加/植物/木/木.gltf')
ROCKS = [A('MyGame/エフェクト/SpaceRocks/%s.gltf' % n) for n in ('Isle_0', 'Isle_1', 'Rock_0', 'Rock_1', 'Rock_2', 'Rock_3', 'Rock_4', 'Rock_5')]

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
GROUND_Z = 0.0

def place(path, loc=(0, 0, 0), rot=(0, 0, 0), scale=1.0, name=None, ground=False):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    new = [o for o in bpy.data.objects if o not in before]
    root = bpy.data.objects.new(name or os.path.basename(path), None); scene.collection.objects.link(root)
    for o in new:
        if o.parent is None: o.parent = root
    root.location = loc; root.rotation_euler = Euler([math.radians(a) for a in rot])
    root.scale = (scale,) * 3 if not isinstance(scale, (list, tuple)) else scale
    if ground:
        bpy.context.view_layer.update()
        zmin = min((o.matrix_world @ Vector(c)).z for o in new if o.type == 'MESH' for c in o.bound_box)
        root.location.z += GROUND_Z - zmin
    return root, new

def emission(name, color, strength):
    m = bpy.data.materials.new(name); m.use_nodes = True; nt = m.node_tree; nt.nodes.clear()
    out = nt.nodes.new('ShaderNodeOutputMaterial'); em = nt.nodes.new('ShaderNodeEmission')
    em.inputs['Color'].default_value = (*color, 1); em.inputs['Strength'].default_value = strength
    nt.links.new(em.outputs[0], out.inputs['Surface']); return m

# ---------------- 島（ゲームのステージ）: 草と石のテクスチャはステージと同じものを貼る ----------------
ISL_S = float(g('island_s', 0.8))
iroot, iobjs = place(ISLAND, (0, 0, 0), (0, 0, float(g('island_rz', 0))), ISL_S, 'island')
TEX = {'Material__1': A('MyGame/環境/ダウンロードアセット/Village/2d/textures/T_ENV_TERRAIN_grass_01_BC.png'), 'Material__5': A('MyGame/環境/地形/Stage/stone.png')}
for o in iobjs:
    if o.type != 'MESH': continue
    for slot in o.material_slots:
        m = slot.material; key = next((k for k in TEX if m and m.name.startswith(k)), None)
        if not key: continue
        nt = m.node_tree; p = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
        ti = nt.nodes.new('ShaderNodeTexImage'); ti.image = bpy.data.images.load(TEX[key])
        hs = nt.nodes.new('ShaderNodeHueSaturation'); hs.inputs['Saturation'].default_value = float(g('grass_sat', 1.0)); hs.inputs['Value'].default_value = float(g('grass_val', 1.0))
        nt.links.new(ti.outputs['Color'], hs.inputs['Color']); nt.links.new(hs.outputs['Color'], p.inputs['Base Color'])
        p.inputs['Roughness'].default_value = 0.85
bpy.context.view_layer.update()
GROUND_Z = max((o.matrix_world @ Vector(c)).z for o in iobjs if o.type == 'MESH' for c in o.bound_box)
print('ground z', GROUND_Z)

# ---------------- ステージ 1-1 の配置をそのまま読む（エンジン Y-up 左手系 → Blender: (x, z, y), Y回転は符号反転） ----------------
LAYOUT = []
if g('stage_layout', 1):
    import json as _j
    LAYOUT = _j.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)) if '__file__' in dir() else '.', 'stage1-1_layout.json'), encoding='utf-8')) if False else _j.load(open(os.path.join(ROOT, 'Asset/Texture/Splash/Source/stage1-1_layout.json'), encoding='utf-8'))
for it in LAYOUT:
    path = it['path']
    if it['parent'] or 'Stage' in path or path.endswith('3.gltf'): continue
    if it['pos'] == [0.0, 0.0, 0.0] or max(it['scale']) > 3: continue
    x, y, z = it['pos']; sx, sy, sz = it['scale']
    place(os.path.join(ROOT, path), (x, z, GROUND_Z + y), (0, 0, -math.degrees(it['rot'][1])), (sx, sz, sy), 'stage')

# ---------------- 遺跡の配置（壁で影の道を作る） ----------------
for item in g('walls', [] if LAYOUT else [[WALL, -3.2, 2.6, 28], [WALL2, 6.0, 7.5, -8], [WALL, 9.5, -1.5, 95]]):
    path = {'W': WALL, 'W2': WALL2}.get(item[0], item[0])
    place(path, (item[1], item[2], 0), (0, 0, item[3]), item[4] if len(item) > 4 else 1.0, 'wall', ground=True)
for (kind, x, y, rz, sc) in g('props', [] if LAYOUT else [['P', -6.5, 7.5, 10, 1.0], ['C', 2.5, 10.5, 0, 1.0], ['S', 7.8, 3.0, 30, 0.9], ['R', -9.0, -2.0, 0, 1.0]]):
    place({'P': PILLAR, 'C': COL, 'S': PSEG, 'R': RAIL}[kind], (x, y, 0), (0, 0, rz), sc, 'prop', ground=True)
for (gi, x, y, rz, sc) in g('graves', [] if LAYOUT else [[0, -1.5, 6.5, 20, 0.8], [2, 4.2, 4.8, -15, 0.8], [1, -5.0, 0.5, 8, 0.85]]):
    place(GRAVE[gi], (x, y, 0), (0, 0, rz), sc, 'grave', ground=True)
cx, cy, crz = g('coffin', [3.2, 7.6, 70])
place(COFFIN, (cx, cy, 0), (0, 0, crz), float(g('coffin_s', 0.5)), 'coffin', ground=True)
for (x, y, sc, rz) in g('trees', [] if LAYOUT else [[-10.5, 9.5, 0.4, 0], [11.5, 9.0, 0.36, 50], [-12.5, 3.0, 0.33, 20]]):
    place(TREE, (x, y, 0), (0, 0, rz), sc, 'tree', ground=True)

# ---------------- 浮かぶ岩（島のまわりの宇宙に） ----------------
for (i, x, y, z, sc, rz) in g('rocks', [[0, -24, 30, 6, 2.6, 30], [1, 26, 34, 10, 3.0, 120], [2, -14, 44, 16, 2.0, 60], [3, 18, 18, -6, 1.6, 10], [4, -30, 12, -4, 2.2, 200], [5, 34, 22, 3, 1.4, 80]]):
    place(ROCKS[i], (x, y, z), (random.uniform(-15, 15), random.uniform(-15, 15), rz), sc, 'rock')

# ---------------- プレイヤー（ゴースト） ----------------
gx, gy = g('ghost', [0.0, 0.0])
groot, gobjs = place(GHOST, (gx, gy, 0), (float(g('ghost_tilt', 10)), 0, float(g('ghost_rz', 200))), float(g('ghost_s', 1.0)), 'ghost')
for o in gobjs:
    if o.name.startswith('Icosphere'): o.hide_render = True
gmesh = [o for o in gobjs if o.type == 'MESH' and not o.hide_render]
arm = next((o for o in gobjs if o.type == 'ARMATURE'), None)
if arm and 'Move' in bpy.data.actions:
    arm.animation_data_create(); act = bpy.data.actions['Move']; arm.animation_data.action = act
    try:
        if not arm.animation_data.action_slot and act.slots: arm.animation_data.action_slot = act.slots[0]
    except Exception: pass
    f0, f1 = act.frame_range; scene.frame_set(int(f0 + (f1 - f0) * float(g('move_t', 0.5))))
bpy.context.view_layer.update()
gmin = min((o.matrix_world @ Vector(c)).z for o in gmesh for c in o.bound_box)
groot.location.z += GROUND_Z + float(g('hover', 0.25)) - gmin
bpy.context.view_layer.update()
gpts = [o.matrix_world @ Vector(c) for o in gmesh for c in o.bound_box]
gc = sum(gpts, Vector()) / len(gpts)

# ゲームのテクスチャ（上がラベンダー→下が濃紺のグラデーション）はそのまま。縁と内側に紫の霊光を足す
GLOW = tuple(g('glow_col', (0.55, 0.22, 1.0)))
for o in gmesh:
    for slot in o.material_slots:
        m = slot.material
        if not m or m.get('_ghosted'): continue
        m['_ghosted'] = 1; nt = m.node_tree
        p = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
        lw = nt.nodes.new('ShaderNodeLayerWeight'); lw.inputs['Blend'].default_value = float(g('rim_blend', 0.35))
        rp = nt.nodes.new('ShaderNodeMath'); rp.operation = 'POWER'; rp.inputs[1].default_value = float(g('rim_pow', 2.5))
        nt.links.new(lw.outputs['Facing'], rp.inputs[0])
        rs = nt.nodes.new('ShaderNodeMath'); rs.operation = 'MULTIPLY_ADD'; rs.inputs[1].default_value = float(g('rim_str', 3.0)); rs.inputs[2].default_value = float(g('core_str', 0.06))
        nt.links.new(rp.outputs[0], rs.inputs[0])
        p.inputs['Emission Color'].default_value = (*GLOW, 1)
        nt.links.new(rs.outputs[0], p.inputs['Emission Strength'])
        p.inputs['Roughness'].default_value = 0.55
        bl = p.inputs['Base Color'].links
        if bl:
            tm = nt.nodes.new('ShaderNodeMix'); tm.data_type = 'RGBA'; tm.blend_type = 'MULTIPLY'; tm.inputs['Factor'].default_value = 1.0
            nt.links.new(bl[0].from_socket, tm.inputs[6]); tm.inputs[7].default_value = tuple(g('tint', (0.72, 0.6, 1.0))) + (1,)
            nt.links.new(tm.outputs[2], p.inputs['Base Color'])
# 足元に落ちる紫の光（影の中で姿を浮かせる）
bpy.ops.object.light_add(type='POINT', location=(gc.x, gc.y, gc.z - 0.1))
pl = bpy.context.active_object; pl.data.energy = float(g('pool', 12)); pl.data.color = GLOW; pl.data.shadow_soft_size = 0.5; pl.visible_shadow = False
# 霊気の粒
random.seed(4)
mote = emission('Mote', (0.6, 0.3, 1.0), 6.0)
back = Vector((-math.sin(math.radians(float(g('ghost_rz', 200)))), math.cos(math.radians(float(g('ghost_rz', 200)))), 0)) * -1
for i in range(int(g('motes', 60))):
    t = random.random() ** 1.4
    q = gc + back * (t * 3.0) + Vector((random.gauss(0, 0.4 + t * 0.4), random.gauss(0, 0.4 + t * 0.4), random.gauss(-0.1, 0.45)))
    q.z = max(GROUND_Z + 0.1, q.z)
    bpy.ops.mesh.primitive_ico_sphere_add(radius=random.uniform(0.008, 0.024) * (1.2 - t * 0.6), subdivisions=2, location=q)
    bpy.context.active_object.data.materials.append(mote); bpy.context.active_object.visible_shadow = False

# ---------------- 太陽（ゲームでは日差しが敵） ----------------
SAZ, SEL = math.radians(float(g('sun_az', 300))), math.radians(float(g('sun_el', 32)))
sdir = Vector((math.sin(SAZ) * math.cos(SEL), math.cos(SAZ) * math.cos(SEL), math.sin(SEL)))
bpy.ops.object.light_add(type='SUN'); sun = bpy.context.active_object
sun.data.energy = float(g('sun', 4.2)); sun.data.color = tuple(g('sun_col', (1.0, 0.93, 0.82))); sun.data.angle = math.radians(1.0)
sun.rotation_euler = (-sdir).to_track_quat('-Z', 'Y').to_euler()

# ---------------- 星雲の宇宙（ゲームの背景と同じ濃紺〜青緑） ----------------
world = bpy.data.worlds.new('Space'); scene.world = world; world.use_nodes = True
nt = world.node_tree; nt.nodes.clear()
out = nt.nodes.new('ShaderNodeOutputWorld'); co = nt.nodes.new('ShaderNodeTexCoord')
n1 = nt.nodes.new('ShaderNodeTexNoise'); n1.inputs['Scale'].default_value = 1.6; n1.inputs['Detail'].default_value = 12; n1.inputs['Roughness'].default_value = 0.62
nt.links.new(co.outputs['Generated'], n1.inputs['Vector'])
n2 = nt.nodes.new('ShaderNodeTexNoise'); n2.inputs['Scale'].default_value = 0.8; n2.inputs['Detail'].default_value = 4
nt.links.new(co.outputs['Generated'], n2.inputs['Vector'])
r1 = nt.nodes.new('ShaderNodeValToRGB'); e = r1.color_ramp.elements
e[0].position = 0.42; e[0].color = (0.002, 0.003, 0.012, 1); e[1].position = 0.72; e[1].color = tuple(g('neb1', (0.02, 0.07, 0.16))) + (1,)
nt.links.new(n1.outputs['Fac'], r1.inputs['Fac'])
r2 = nt.nodes.new('ShaderNodeValToRGB'); e = r2.color_ramp.elements
e[0].position = 0.5; e[0].color = (0, 0, 0, 1); e[1].position = 0.75; e[1].color = tuple(g('neb2', (0.06, 0.02, 0.12))) + (1,)
nt.links.new(n2.outputs['Fac'], r2.inputs['Fac'])
ad = nt.nodes.new('ShaderNodeMix'); ad.data_type = 'RGBA'; ad.blend_type = 'ADD'; ad.inputs['Factor'].default_value = 1
nt.links.new(r1.outputs['Color'], ad.inputs[6]); nt.links.new(r2.outputs['Color'], ad.inputs[7])
st = nt.nodes.new('ShaderNodeTexVoronoi'); st.inputs['Scale'].default_value = float(g('stars', 350))
nt.links.new(co.outputs['Generated'], st.inputs['Vector'])
sr = nt.nodes.new('ShaderNodeMapRange'); sr.inputs['From Min'].default_value = 0.03; sr.inputs['From Max'].default_value = 0.0; sr.inputs['To Max'].default_value = 3.0
nt.links.new(st.outputs['Distance'], sr.inputs['Value'])
ad2 = nt.nodes.new('ShaderNodeMix'); ad2.data_type = 'RGBA'; ad2.blend_type = 'ADD'
nt.links.new(sr.outputs['Result'], ad2.inputs['Factor']); nt.links.new(ad.outputs[2], ad2.inputs[6]); ad2.inputs[7].default_value = (0.8, 0.85, 1.0, 1)
bgc = nt.nodes.new('ShaderNodeBackground'); nt.links.new(ad2.outputs[2], bgc.inputs['Color']); bgc.inputs['Strength'].default_value = float(g('space', 1.0))
bga = nt.nodes.new('ShaderNodeBackground'); bga.inputs['Color'].default_value = tuple(g('amb_col', (0.35, 0.45, 0.8))) + (1,); bga.inputs['Strength'].default_value = float(g('amb', 0.35))
lp = nt.nodes.new('ShaderNodeLightPath'); mx = nt.nodes.new('ShaderNodeMixShader')
nt.links.new(lp.outputs['Is Camera Ray'], mx.inputs[0]); nt.links.new(bga.outputs[0], mx.inputs[1]); nt.links.new(bgc.outputs[0], mx.inputs[2])
nt.links.new(mx.outputs[0], out.inputs['Surface'])

# ---------------- カメラ（ゲームと同じく少し上から） ----------------
cd = bpy.data.cameras.new('Cam'); cam = bpy.data.objects.new('Cam', cd); scene.collection.objects.link(cam); scene.camera = cam
cd.lens = float(g('lens', 30))
cam.location = Vector(g('cam', (-4.0, -8.5, 4.2)))
tgt = Vector(g('target', (1.0, 3.0, 0.8)))
cam.rotation_euler = (tgt - cam.location).to_track_quat('-Z', 'Y').to_euler()
cd.dof.use_dof = True; cd.dof.focus_distance = (gc - cam.location).length; cd.dof.aperture_fstop = float(g('fstop', 3.5))
cd.clip_end = 1000
if g('top', 0):
    cd.type = 'ORTHO'; cd.ortho_scale = float(g('top_s', 36)); cam.location = (0, 0, 60); cam.rotation_euler = (0, 0, 0); cd.dof.use_dof = False
    bpy.ops.mesh.primitive_cone_add(radius1=0.8, depth=0.1, location=(gc.x, gc.y, 8)); bpy.context.active_object.data.materials.append(emission('mk', (1, 0, 0), 5))

# ---------------- レンダリング ----------------
scene.render.engine = 'CYCLES'
prefs = bpy.context.preferences.addons['cycles'].preferences
for dt in ('OPTIX', 'CUDA'):
    try:
        prefs.compute_device_type = dt; prefs.get_devices()
        if any(d.type == dt for d in prefs.devices):
            for d in prefs.devices: d.use = d.type == dt
            scene.cycles.device = 'GPU'; break
    except Exception: pass
scene.cycles.samples = SAMPLES; scene.cycles.use_denoising = True; scene.cycles.max_bounces = 6
scene.render.resolution_x = RW; scene.render.resolution_y = RH; scene.render.resolution_percentage = 100
scene.view_settings.view_transform = 'AgX'
try: scene.view_settings.look = g('look', 'AgX - Medium High Contrast')
except Exception: pass
scene.view_settings.exposure = float(g('exposure', 0.0))
scene.render.image_settings.file_format = 'PNG'; scene.render.filepath = OUT
if g('transparent', 0): scene.render.film_transparent = True; scene.render.image_settings.color_mode = 'RGBA'
print('ghost center', tuple(round(v, 2) for v in gc))
bpy.ops.wm.save_as_mainfile(filepath=os.path.splitext(OUT)[0] + '.blend')
bpy.ops.render.render(write_still=True)
print('rendered', OUT)
