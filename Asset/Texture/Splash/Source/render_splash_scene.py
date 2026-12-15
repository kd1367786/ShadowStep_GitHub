# 起動スプラッシュ用: 「月明かりの遺跡で、影の中を移動するプレイヤー（ゴースト）」をゲームのモデルで組んでレンダリングする。
#   blender -b --factory-startup -P scene.py -- <project_root> <out.png> <width> <height> <samples> [variant]
import bpy, sys, os, math
from mathutils import Vector, Euler

argv = sys.argv[sys.argv.index('--') + 1:]
ROOT, OUT = argv[0], argv[1]
RW, RH, SAMPLES = int(argv[2]), int(argv[3]), int(argv[4])
import json
PARAM = json.loads(argv[5]) if len(argv) > 5 else {}

M = lambda p: os.path.join(ROOT, 'Asset/Model/MyGame', p)
GHOST = M('キャラクター/ダウンロードアセット/gost/Gost2.gltf')
GRAVE = [M('建物/ダウンロードアセット/墓場/cemetary/grave%d.gltf' % i) for i in (1, 2, 3)]
PILLAR = M('建物/ダウンロードアセット/遺跡/RuinPillar_01/遺跡_7.gltf')
COLUMN = M('建物/ダウンロードアセット/遺跡/RomanTypeCol_01/遺跡_5.gltf')
WALL = M('建物/ダウンロードアセット/遺跡/RuinWallSegment_01/遺跡_8.gltf')
WALL2 = M('建物/ダウンロードアセット/遺跡/RuinWallSegment_02/遺跡_9.gltf')
COFFIN = M('オブジェクト/棺桶/Coffin.gltf')

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene

def place(path, loc=(0, 0, 0), rot=(0, 0, 0), scale=1.0, name=None):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    new = [o for o in bpy.data.objects if o not in before]
    root = bpy.data.objects.new(name or os.path.basename(path), None)
    scene.collection.objects.link(root)
    for o in new:
        if o.parent is None:
            o.parent = root
    root.location = loc
    root.rotation_euler = Euler([math.radians(a) for a in rot])
    root.scale = (scale, scale, scale)
    return root, new

def mat_emission(name, color, strength, alpha=None):
    m = bpy.data.materials.new(name); m.use_nodes = True
    nt = m.node_tree; nt.nodes.clear()
    out = nt.nodes.new('ShaderNodeOutputMaterial')
    em = nt.nodes.new('ShaderNodeEmission'); em.inputs['Color'].default_value = (*color, 1); em.inputs['Strength'].default_value = strength
    nt.links.new(em.outputs[0], out.inputs['Surface'])
    return m

# ---------------- 地面（苔むした石畳。月明かりで質感が出る） ----------------
bpy.ops.mesh.primitive_plane_add(size=120, location=(0, 0, 0))
ground = bpy.context.active_object
gm = bpy.data.materials.new('Ground'); gm.use_nodes = True
nt = gm.node_tree; nt_g = nt; bsdf = nt.nodes['Principled BSDF']
co = nt.nodes.new('ShaderNodeTexCoord')
vor = nt.nodes.new('ShaderNodeTexVoronoi'); vor.feature = 'DISTANCE_TO_EDGE'; vor.inputs['Scale'].default_value = 0.9
nt.links.new(co.outputs['Object'], vor.inputs['Vector'])
edge = nt.nodes.new('ShaderNodeMapRange'); edge.inputs['From Min'].default_value = 0.0; edge.inputs['From Max'].default_value = 0.06
nt.links.new(vor.outputs['Distance'], edge.inputs['Value'])
moss = nt.nodes.new('ShaderNodeTexNoise'); moss.inputs['Scale'].default_value = 1.6; moss.inputs['Detail'].default_value = 10; moss.inputs['Roughness'].default_value = 0.65
mr = nt.nodes.new('ShaderNodeValToRGB'); mr.color_ramp.elements[0].position = 0.48; mr.color_ramp.elements[1].position = 0.62
nt.links.new(moss.outputs['Fac'], mr.inputs['Fac'])
fine = nt.nodes.new('ShaderNodeTexNoise'); fine.inputs['Scale'].default_value = 18; fine.inputs['Detail'].default_value = 6
stone = nt.nodes.new('ShaderNodeMix'); stone.data_type = 'RGBA'
stone.inputs[6].default_value = (0.09, 0.088, 0.1, 1); stone.inputs[7].default_value = (0.16, 0.155, 0.17, 1)
nt.links.new(fine.outputs['Fac'], stone.inputs['Factor'])
mossc = nt.nodes.new('ShaderNodeMix'); mossc.data_type = 'RGBA'
mossc.inputs[7].default_value = (0.035, 0.06, 0.035, 1)
nt.links.new(stone.outputs[2], mossc.inputs[6]); nt.links.new(mr.outputs['Color'], mossc.inputs['Factor'])
crack = nt.nodes.new('ShaderNodeMix'); crack.data_type = 'RGBA'
crack.inputs[6].default_value = (0.015, 0.015, 0.018, 1)
nt.links.new(edge.outputs['Result'], crack.inputs['Factor']); nt.links.new(mossc.outputs[2], crack.inputs[7])
nt.links.new(crack.outputs[2], bsdf.inputs['Base Color'])
bsdf.inputs['Roughness'].default_value = 0.8
bump = nt.nodes.new('ShaderNodeBump'); bump.inputs['Strength'].default_value = 0.6
hmix = nt.nodes.new('ShaderNodeMath'); hmix.operation = 'ADD'
fs = nt.nodes.new('ShaderNodeMath'); fs.operation = 'MULTIPLY'; fs.inputs[1].default_value = 0.15
nt.links.new(fine.outputs['Fac'], fs.inputs[0]); nt.links.new(edge.outputs['Result'], hmix.inputs[0]); nt.links.new(fs.outputs[0], hmix.inputs[1])
nt.links.new(hmix.outputs[0], bump.inputs['Height']); nt.links.new(bump.outputs['Normal'], bsdf.inputs['Normal'])
ground.data.materials.append(gm)

# ---------------- 月の向き（奥の右、低い）。光は手前左へ進むので、影はカメラ側へ長く伸びる ----------------
MOON_AZ = math.radians(float(PARAM.get('moon_az', 38)))     # +Y から右(+X)へ
MOON_EL = math.radians(float(PARAM.get('moon_el', 13)))
moon_dir = Vector((math.sin(MOON_AZ) * math.cos(MOON_EL), math.cos(MOON_AZ) * math.cos(MOON_EL), math.sin(MOON_EL)))

# ---------------- 遺跡（奥に並べる） ----------------
place(WALL, (-7.5, 13, 0), (0, 0, 6), 1.0, 'wall_main')
place(WALL2, (6.5, 12.5, 0), (0, 0, -4), 1.0, 'wall_end')
for i, (x, y, kind, rz) in enumerate([(-2.6, 8.5, COLUMN, 0), (-4.2, 6.5, PILLAR, 20), (8.6, 3.6, COLUMN, 40), (8.5, 7.5, PILLAR, 0), (-6.0, 9.0, PILLAR, 70), (11.0, 11.0, COLUMN, 10)]):
    place(kind, (x, y, 0), (0, 0, rz), 1.0, 'pillar%d' % i)

def ground_it(root, objs):
    bpy.context.view_layer.update()
    zmin = min((o.matrix_world @ Vector(c)).z for o in objs if o.type == 'MESH' for c in o.bound_box)
    root.location.z -= zmin
for (x, y, g, rz, sc) in [(-3.6, 3.6, 0, 15, 0.8), (3.9, 1.6, 1, -10, 0.85), (5.2, 1.0, 2, 30, 0.8), (-5.5, 0.5, 1, 5, 0.85), (-1.9, 7.8, 0, 40, 0.75), (7.0, 4.0, 1, -25, 0.8)]:
    root, objs = place(GRAVE[g], (x, y, 0), (0, 0, rz), sc, 'grave'); ground_it(root, objs)
root, objs = place(COFFIN, tuple(PARAM.get('coffin', (2.4, -1.4, 0))), (0, 0, 62), 0.22, 'coffin'); ground_it(root, objs)

# 画面には写らない遮光板（壊れた壁のモデル）: 手前の地面に「影の道」を落とし、その中をゴーストが進む
for (x, y, rz) in [tuple(c) for c in PARAM.get('casters', [(7.5, 6.0, -52), (12.5, 2.5, -40)])]:
    root, objs = place(WALL, (x, y, 0), (0, 0, rz), 1.0, 'caster'); root.scale.z = float(PARAM.get('caster_h', 1.0)); root.scale.x = float(PARAM.get('caster_w', 1.0))
    for o in objs:
        o.visible_camera = False; o.visible_glossy = False; o.visible_transmission = False; o.visible_volume_scatter = False

# ---------------- プレイヤー（ゴースト）: 影の中を手前へすべるように進む ----------------
groot, gobjs = place(GHOST, (0, 0, 0), (float(PARAM.get('ghost_tilt', 8)), 0, float(PARAM.get('ghost_rz', 143))), 1.65, 'ghost')
for o in gobjs:
    if o.name.startswith('Icosphere'):
        o.hide_render = True
gmesh = [o for o in gobjs if o.type == 'MESH' and not o.hide_render]
arm = next((o for o in gobjs if o.type == 'ARMATURE'), None)
if arm and 'Move' in bpy.data.actions:
    arm.animation_data_create()
    act = bpy.data.actions['Move']
    arm.animation_data.action = act
    try:
        if not arm.animation_data.action_slot and act.slots:
            arm.animation_data.action_slot = act.slots[0]
    except Exception:
        pass
    f0, f1 = act.frame_range
    scene.frame_set(int(f0 + (f1 - f0) * float(PARAM.get('move_t', 0.35))))
bpy.context.view_layer.update()
gmin = min((o.matrix_world @ Vector(c)).z for o in gmesh for c in o.bound_box)
groot.location.z += 0.32 - gmin
bpy.context.view_layer.update()
gpts = [o.matrix_world @ Vector(c) for o in gmesh for c in o.bound_box]
gcenter = sum(gpts, Vector()) / len(gpts)
print('ghost center', tuple(round(v, 2) for v in gcenter), 'h', round(max(p.z for p in gpts) - min(p.z for p in gpts), 2))

# 影の中で姿が読めるよう、体の内側の紫の光と、月の側からの縁の光
bpy.ops.object.light_add(type='POINT', location=(gcenter.x, gcenter.y, gcenter.z + 0.1))
pl = bpy.context.active_object; pl.data.energy = float(PARAM.get('glow', 35)); pl.data.color = (0.6, 0.35, 1.0); pl.data.shadow_soft_size = 0.4
pl.visible_shadow = False
bpy.ops.object.light_add(type='AREA', location=(gcenter.x - 1.6, gcenter.y - 2.2, gcenter.z + 0.6))
ff = bpy.context.active_object; ff.data.energy = float(PARAM.get('face', 25)); ff.data.color = (0.7, 0.55, 1.0); ff.data.size = 1.5
ff.rotation_euler = (gcenter - ff.location).to_track_quat('-Z', 'Y').to_euler(); ff.visible_shadow = False

gcol = bpy.data.collections.new('GhostOnly'); scene.collection.children.link(gcol)
for o in gmesh: gcol.objects.link(o)
bpy.ops.object.light_add(type='AREA', location=(gcenter.x + moon_dir.x * 2.2, gcenter.y + moon_dir.y * 2.2, gcenter.z + 1.0))
rim = bpy.context.active_object; rim.data.energy = float(PARAM.get('rim', 260)); rim.data.color = (0.72, 0.8, 1.0); rim.data.size = 0.8
bpy.ops.object.light_add(type='AREA', location=(gcenter.x - moon_dir.y * 2.0 + moon_dir.x * 1.5, gcenter.y + moon_dir.x * 2.0 + moon_dir.y * 1.5, gcenter.z + 0.8))
rim2 = bpy.context.active_object; rim2.data.energy = float(PARAM.get('rim', 260)) * 0.7; rim2.data.color = (0.6, 0.45, 1.0); rim2.data.size = 0.8
rim2.rotation_euler = (gcenter - rim2.location).to_track_quat('-Z', 'Y').to_euler()
rim.rotation_euler = (gcenter - rim.location).to_track_quat('-Z', 'Y').to_euler()
try:
    rim.light_linking.receiver_collection = gcol
    ff.light_linking.receiver_collection = gcol
    rim2.light_linking.receiver_collection = gcol
except Exception as e:
    print('light linking failed', e)

# 霊気の粒（体のまわりと通ってきた後ろに）
import random
random.seed(5)
mote_mat = mat_emission('Mote', (0.45, 0.12, 1.0), 2.5)
back = Vector((math.sin(math.radians(float(PARAM.get('ghost_rz', 143)))) * 1, -math.cos(math.radians(float(PARAM.get('ghost_rz', 143)))) * 1, 0))
for i in range(int(PARAM.get('motes', 45))):
    t = random.random() ** 1.5
    p = gcenter + back * (t * 3.5) + Vector((random.gauss(0, 0.35 + t * 0.4), random.gauss(0, 0.35 + t * 0.4), random.gauss(-0.1, 0.35)))
    p.z = max(0.15, p.z)
    bpy.ops.mesh.primitive_ico_sphere_add(radius=random.uniform(0.006, 0.018) * (1.2 - t * 0.6), subdivisions=2, location=p)
    m = bpy.context.active_object; m.data.materials.append(mote_mat); m.visible_shadow = False

# ---------------- 月（低い平行光）と夜空 ----------------
bpy.ops.object.light_add(type='SUN', location=(0, 0, 10))
sun = bpy.context.active_object
sun.data.energy = float(PARAM.get('sun', 3.2)); sun.data.color = (0.7, 0.78, 1.0); sun.data.angle = math.radians(0.6)
sun.rotation_euler = (-moon_dir).to_track_quat('-Z', 'Y').to_euler()

world = bpy.data.worlds.new('Night'); scene.world = world; world.use_nodes = True
nt = world.node_tree; bg = nt.nodes['Background']
coord = nt.nodes.new('ShaderNodeTexCoord'); sep = nt.nodes.new('ShaderNodeSeparateXYZ')
nt.links.new(coord.outputs['Generated'], sep.inputs[0])
ramp = nt.nodes.new('ShaderNodeValToRGB')
ramp.color_ramp.elements[0].position = 0.5; ramp.color_ramp.elements[0].color = (0.018, 0.012, 0.04, 1)
ramp.color_ramp.elements[1].position = 0.72; ramp.color_ramp.elements[1].color = (0.002, 0.002, 0.008, 1)
nt.links.new(sep.outputs['Z'], ramp.inputs['Fac'])
stars = nt.nodes.new('ShaderNodeTexVoronoi'); stars.inputs['Scale'].default_value = 500
sr = nt.nodes.new('ShaderNodeValToRGB'); sr.color_ramp.elements[0].position = 0.0; sr.color_ramp.elements[0].color = (0.9, 0.9, 1, 1)
sr.color_ramp.elements[1].position = 0.03; sr.color_ramp.elements[1].color = (0, 0, 0, 1)
nt.links.new(stars.outputs['Distance'], sr.inputs['Fac'])
add = nt.nodes.new('ShaderNodeMix'); add.data_type = 'RGBA'; add.blend_type = 'ADD'; add.inputs['Factor'].default_value = 0.6
nt.links.new(ramp.outputs['Color'], add.inputs[6]); nt.links.new(sr.outputs['Color'], add.inputs[7])
nt.links.new(add.outputs[2], bg.inputs['Color']); bg.inputs['Strength'].default_value = 1.0

bpy.ops.mesh.primitive_uv_sphere_add(radius=float(PARAM.get('moon_r', 13)), location=moon_dir * 200, segments=48, ring_count=24)
moon = bpy.context.active_object
mm = mat_emission('Moon', (1.0, 0.96, 0.88), 8.0)
nt = mm.node_tree; em = next(n for n in nt.nodes if n.type == 'EMISSION')
mn = nt.nodes.new('ShaderNodeTexNoise'); mn.inputs['Scale'].default_value = 3.0; mn.inputs['Detail'].default_value = 6
mc = nt.nodes.new('ShaderNodeValToRGB'); mc.color_ramp.elements[0].position = 0.4; mc.color_ramp.elements[0].color = (0.62, 0.6, 0.62, 1)
mc.color_ramp.elements[1].position = 0.62; mc.color_ramp.elements[1].color = (1.0, 0.97, 0.9, 1)
nt.links.new(mn.outputs['Fac'], mc.inputs['Fac']); nt.links.new(mc.outputs['Color'], em.inputs['Color'])
moon.data.materials.append(mm); moon.visible_shadow = False

# 薄い霧（逆光の月明かりが柱の間から筋になって見える）
bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 8, 0.7))
fog = bpy.context.active_object; fog.scale = (60, 50, 1.4)
fm = bpy.data.materials.new('Fog'); fm.use_nodes = True
nt = fm.node_tree; nt.nodes.remove(nt.nodes['Principled BSDF'])
vs = nt.nodes.new('ShaderNodeVolumePrincipled'); vs.inputs['Density'].default_value = float(PARAM.get('fog', 0.004)); vs.inputs['Color'].default_value = (0.65, 0.62, 0.9, 1)
vs.inputs['Anisotropy'].default_value = 0.6
nt.links.new(vs.outputs[0], nt.nodes['Material Output'].inputs['Volume'])
fog.data.materials.append(fm); fog.visible_shadow = False

# ---------------- 昼（さわやかな朝）モード: 青空・朝日・明るい石畳。ゴーストは日差しを避けて影の中を進む ----------------
if PARAM.get('day'):
    sun.data.energy = float(PARAM.get('sun', 4.5)); sun.data.color = (1.0, 0.94, 0.84); sun.data.angle = math.radians(1.2)
    nt = world.node_tree; nt.nodes.clear()
    out = nt.nodes.new('ShaderNodeOutputWorld'); bg = nt.nodes.new('ShaderNodeBackground')
    coord = nt.nodes.new('ShaderNodeTexCoord'); sep = nt.nodes.new('ShaderNodeSeparateXYZ')
    nt.links.new(coord.outputs['Generated'], sep.inputs[0])
    skyn = nt.nodes.new('ShaderNodeTexSky')
    types = [i.identifier for i in skyn.bl_rna.properties['sky_type'].enum_items]
    print('sky types', types)
    for t in ('MULTIPLE_SCATTERING', 'NISHITA', 'SINGLE_SCATTERING', 'HOSEK_WILKIE'):
        if t in types:
            skyn.sky_type = t; break
    for attr, val in (('sun_disc', False), ('sun_elevation', MOON_EL), ('sun_rotation', math.radians(90) - MOON_AZ), ('altitude', 300.0), ('air_density', 1.0), ('dust_density', 0.6), ('ozone_density', 1.4)):
        try: setattr(skyn, attr, val)
        except Exception as e: print('sky attr', attr, e)
    # 雲（上空だけ、ふんわり）
    cn = nt.nodes.new('ShaderNodeTexNoise'); cn.inputs['Scale'].default_value = 2.5; cn.inputs['Detail'].default_value = 8; cn.inputs['Roughness'].default_value = 0.55
    cm = nt.nodes.new('ShaderNodeMapping'); cm.inputs['Scale'].default_value = (1.0, 1.0, 4.0)
    nt.links.new(coord.outputs['Generated'], cm.inputs['Vector']); nt.links.new(cm.outputs['Vector'], cn.inputs['Vector'])
    cr = nt.nodes.new('ShaderNodeValToRGB'); cr.color_ramp.elements[0].position = 0.5; cr.color_ramp.elements[1].position = 0.66
    nt.links.new(cn.outputs['Fac'], cr.inputs['Fac'])
    hz = nt.nodes.new('ShaderNodeMapRange'); hz.inputs['From Min'].default_value = float(PARAM.get('cloud_lo', 0.04)); hz.inputs['From Max'].default_value = float(PARAM.get('cloud_hi', 0.2))
    nt.links.new(sep.outputs['Z'], hz.inputs['Value'])
    cmask = nt.nodes.new('ShaderNodeMath'); cmask.operation = 'MULTIPLY'
    nt.links.new(cr.outputs['Color'], cmask.inputs[0]); nt.links.new(hz.outputs['Result'], cmask.inputs[1])
    mixc = nt.nodes.new('ShaderNodeMix'); mixc.data_type = 'RGBA'; mixc.inputs[7].default_value = (float(PARAM.get('cloud', 6.0)),) * 3 + (1,)
    nt.links.new(cmask.outputs[0], mixc.inputs['Factor']); nt.links.new(skyn.outputs['Color'], mixc.inputs[6])
    nt.links.new(mixc.outputs[2], bg.inputs['Color']); bg.inputs['Strength'].default_value = float(PARAM.get('sky', 0.25))
    nt.links.new(bg.outputs[0], out.inputs['Surface'])
    # 太陽の円盤（逆光の時だけ画面に入る）
    em = next(n for n in moon.data.materials[0].node_tree.nodes if n.type == 'EMISSION')
    for l in list(em.inputs['Color'].links): moon.data.materials[0].node_tree.links.remove(l)
    em.inputs['Color'].default_value = (1.0, 0.97, 0.9, 1); em.inputs['Strength'].default_value = 40
    moon.scale = (0.45, 0.45, 0.45)
    vs.inputs['Color'].default_value = (0.85, 0.9, 1.0, 1); vs.inputs['Anisotropy'].default_value = 0.4
    # 明るい石畳と若草色の苔
    stone.inputs[6].default_value = (0.2, 0.19, 0.17, 1); stone.inputs[7].default_value = (0.3, 0.285, 0.26, 1)
    mossc.inputs[7].default_value = (0.11, 0.3, 0.045, 1)
    mr.color_ramp.elements[0].position = 0.32; mr.color_ramp.elements[1].position = 0.44
    crack.inputs[6].default_value = (0.08, 0.075, 0.07, 1)
    # 芝生のテクスチャを主役に、石畳はところどころに
    gi = nt_g.nodes.new('ShaderNodeTexImage')
    gi.image = bpy.data.images.load(os.path.join(ROOT, 'Asset/Model/MyGame/環境/ダウンロードアセット/Village/2d/textures/T_ENV_TERRAIN_grass_01_BC.png'))
    gmap = nt_g.nodes.new('ShaderNodeMapping'); gmap.inputs['Scale'].default_value = (0.9, 0.9, 0.9)
    nt_g.links.new(co.outputs['Object'], gmap.inputs['Vector']); nt_g.links.new(gmap.outputs['Vector'], gi.inputs['Vector'])
    gbr = nt_g.nodes.new('ShaderNodeHueSaturation'); gbr.inputs['Saturation'].default_value = 1.15; gbr.inputs['Value'].default_value = 1.1
    nt_g.links.new(gi.outputs['Color'], gbr.inputs['Color'])
    nt_g.links.new(gbr.outputs['Color'], mossc.inputs[7])
    mr.color_ramp.elements[0].position = 0.2; mr.color_ramp.elements[1].position = 0.32
    # 木を奥とまわりに（ゲームのステージで使っている針葉樹）
    TREE = os.path.join(ROOT, 'Asset/Model/新規追加/植物/木/木.gltf')
    for (x, y, sc, rz) in PARAM.get('trees', [(-9, 11, 1.0, 0), (-6.5, 14, 1.25, 40), (9.5, 13, 1.15, 80), (13, 8, 1.0, 10), (-13, 6, 1.1, 60), (3.5, 17, 1.3, 20), (-2.5, 18, 1.2, 0), (15, 15, 1.3, 30), (-16, 12, 1.4, 70)]):
        root, objs = place(TREE, (x, y, 0), (0, 0, rz), sc, 'tree'); ground_it(root, objs)
    # 奥の森の縁
    import random as _r
    _r.seed(11)
    for i in range(int(PARAM.get('forest', 40))):
        a = math.radians(_r.uniform(-75, 75)) + math.atan2(2.2, 0.9)
        rr = _r.uniform(22, 34)
        x, y = math.sin(a) * rr, math.cos(a) * rr
        root, objs = place(TREE, (x, y, 0), (0, 0, _r.uniform(0, 360)), _r.uniform(0.45, 0.75), 'forest'); ground_it(root, objs)
    # ゴーストまわりの光は控えめに、霊気の粒は水色のきらめきに
    pl.data.energy = float(PARAM.get('glow', 8)); pl.data.color = (0.7, 0.6, 1.0)
    ff.data.color = (1.0, 0.97, 0.95); rim.data.color = (1.0, 0.92, 0.8); rim2.data.color = (0.75, 0.85, 1.0)
    em2 = next(n for n in mote_mat.node_tree.nodes if n.type == 'EMISSION')
    em2.inputs['Color'].default_value = (0.55, 0.85, 1.0, 1); em2.inputs['Strength'].default_value = 6

# ---------------- カメラ ----------------
cam_data = bpy.data.cameras.new('Cam'); cam = bpy.data.objects.new('Cam', cam_data); scene.collection.objects.link(cam)
scene.camera = cam
cam_data.lens = float(PARAM.get('lens', 30))
cam.location = Vector(PARAM.get('cam', (-2.4, -4.6, 0.75)))
target = Vector(PARAM.get('target', (0.9, 2.0, 1.25)))
cam.rotation_euler = (target - cam.location).to_track_quat('-Z', 'Y').to_euler()
cam_data.dof.use_dof = True; cam_data.dof.focus_distance = (gcenter - cam.location).length; cam_data.dof.aperture_fstop = float(PARAM.get('fstop', 2.2))

if PARAM.get('top'):
    cam_data.type = 'ORTHO'; cam_data.ortho_scale = 26; cam.location = (1, 2, 40); cam.rotation_euler = (0, 0, 0); cam_data.dof.use_dof = False
    fog.hide_render = True
    bpy.ops.mesh.primitive_cone_add(radius1=0.6, depth=0.1, location=(gcenter.x, gcenter.y, 3)); bpy.context.active_object.data.materials.append(mat_emission('mk', (1, 0, 0), 5))
# ---------------- アニメ調モード: EEVEE のセルシェーディング＋輪郭線＋アニメ空と入道雲 ----------------
ANIME = bool(PARAM.get('anime'))
if ANIME:
    fog.hide_render = True; moon.hide_render = True
    pl.data.energy = 0; ff.data.energy = 0; rim.data.energy = 0; rim2.data.energy = 0
    sun.data.energy = float(PARAM.get('sun', 4.0)); sun.data.angle = math.radians(0.3); sun.data.color = (1.0, 0.97, 0.9)
    NIGHT = bool(PARAM.get('night'))
    SH = PARAM.get('shade', (0.2, 0.17, 0.42) if NIGHT else (0.52, 0.58, 0.86))   # 影色（青紫寄りがアニメっぽい）
    LIT = tuple(PARAM.get('lit', (0.72, 0.76, 1.0) if NIGHT else (1, 1, 1)))
    if NIGHT: sun.data.color = (0.75, 0.78, 1.0)
    THR = float(PARAM.get('thr', 0.35))

    def toon_nodes(nt, base_sock, base_val, shade=SH, rim_col=None, glow=0.0, alpha_sock=None, glow_col=(0.85, 0.8, 1.0)):
        out = next((n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL' and n.is_active_output), None) or next(n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL')
        for s in ('Volume', 'Displacement'):
            for l in list(out.inputs[s].links): nt.links.remove(l)
        diff = nt.nodes.new('ShaderNodeBsdfDiffuse'); diff.inputs['Color'].default_value = (1, 1, 1, 1)
        s2r = nt.nodes.new('ShaderNodeShaderToRGB'); nt.links.new(diff.outputs[0], s2r.inputs[0])
        bw = nt.nodes.new('ShaderNodeRGBToBW'); nt.links.new(s2r.outputs['Color'], bw.inputs[0])
        ramp = nt.nodes.new('ShaderNodeValToRGB'); cr = ramp.color_ramp; cr.interpolation = 'CONSTANT'
        cr.elements[0].position = 0.0; cr.elements[0].color = (*shade, 1)
        cr.elements[1].position = THR; cr.elements[1].color = (*LIT, 1)
        nt.links.new(bw.outputs[0], ramp.inputs['Fac'])
        mul = nt.nodes.new('ShaderNodeMix'); mul.data_type = 'RGBA'; mul.blend_type = 'MULTIPLY'; mul.inputs['Factor'].default_value = 1.0
        if base_sock is not None: nt.links.new(base_sock, mul.inputs[6])
        else: mul.inputs[6].default_value = base_val
        nt.links.new(ramp.outputs['Color'], mul.inputs[7])
        col = mul.outputs[2]
        if glow > 0:
            g = nt.nodes.new('ShaderNodeMix'); g.data_type = 'RGBA'; g.blend_type = 'SCREEN'; g.inputs['Factor'].default_value = glow
            nt.links.new(col, g.inputs[6]); g.inputs[7].default_value = (*glow_col, 1); col = g.outputs[2]
        if rim_col is not None:
            lw = nt.nodes.new('ShaderNodeLayerWeight'); lw.inputs['Blend'].default_value = 0.5
            rr = nt.nodes.new('ShaderNodeValToRGB'); rr.color_ramp.interpolation = 'CONSTANT'
            rr.color_ramp.elements[0].color = (0, 0, 0, 1); rr.color_ramp.elements[1].position = 0.62; rr.color_ramp.elements[1].color = (*rim_col, 1)
            nt.links.new(lw.outputs['Facing'], rr.inputs['Fac'])
            ad = nt.nodes.new('ShaderNodeMix'); ad.data_type = 'RGBA'; ad.blend_type = 'ADD'; ad.inputs['Factor'].default_value = 1.0
            nt.links.new(col, ad.inputs[6]); nt.links.new(rr.outputs['Color'], ad.inputs[7]); col = ad.outputs[2]
        em = nt.nodes.new('ShaderNodeEmission'); nt.links.new(col, em.inputs['Color'])
        last = em.outputs[0]
        if alpha_sock is not None:
            tr = nt.nodes.new('ShaderNodeBsdfTransparent'); mx = nt.nodes.new('ShaderNodeMixShader')
            nt.links.new(alpha_sock, mx.inputs[0]); nt.links.new(tr.outputs[0], mx.inputs[1]); nt.links.new(em.outputs[0], mx.inputs[2]); last = mx.outputs[0]
        nt.links.new(last, out.inputs['Surface'])

    done = set()
    def toonify(mat, **kw):
        if mat is None or mat in done or not mat.use_nodes: return
        done.add(mat)
        nt = mat.node_tree
        p = next((n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED'), None)
        if p is None: return
        bl = p.inputs['Base Color'].links
        al = p.inputs['Alpha'].links
        toon_nodes(nt, bl[0].from_socket if bl else None, tuple(p.inputs['Base Color'].default_value), alpha_sock=al[0].from_socket if al else None, **kw)
        if al:
            try: mat.surface_render_method = 'DITHERED'
            except Exception: pass

    # 地面: 平塗りの若草色2トーン＋ところどころ石畳
    nt = gm.node_tree
    for n in list(nt.nodes):
        if n.type == 'OUTPUT_MATERIAL': continue
        nt.nodes.remove(n)
    co2 = nt.nodes.new('ShaderNodeTexCoord')
    gn = nt.nodes.new('ShaderNodeTexNoise'); gn.inputs['Scale'].default_value = 0.35; gn.inputs['Detail'].default_value = 3
    nt.links.new(co2.outputs['Object'], gn.inputs['Vector'])
    gr = nt.nodes.new('ShaderNodeValToRGB'); gr.color_ramp.interpolation = 'CONSTANT'
    G0, G1 = ((0.05, 0.2, 0.07), (0.08, 0.28, 0.09)) if NIGHT else ((0.16, 0.42, 0.07), (0.24, 0.55, 0.1))
    gr.color_ramp.elements[0].color = (*G0, 1); gr.color_ramp.elements[1].position = 0.5; gr.color_ramp.elements[1].color = (*G1, 1)
    nt.links.new(gn.outputs['Fac'], gr.inputs['Fac'])
    sv = nt.nodes.new('ShaderNodeTexVoronoi'); sv.inputs['Scale'].default_value = 1.1
    nt.links.new(co2.outputs['Object'], sv.inputs['Vector'])
    pn = nt.nodes.new('ShaderNodeTexNoise'); pn.inputs['Scale'].default_value = 0.22; pn.inputs['Detail'].default_value = 2
    nt.links.new(co2.outputs['Object'], pn.inputs['Vector'])
    pr = nt.nodes.new('ShaderNodeValToRGB'); pr.color_ramp.interpolation = 'CONSTANT'; pr.color_ramp.elements[1].position = float(PARAM.get('path', 0.62))
    nt.links.new(pn.outputs['Fac'], pr.inputs['Fac'])
    stc = nt.nodes.new('ShaderNodeValToRGB'); stc.color_ramp.interpolation = 'CONSTANT'
    stc.color_ramp.elements[0].color = (0.62, 0.6, 0.55, 1); stc.color_ramp.elements[1].position = 0.5; stc.color_ramp.elements[1].color = (0.74, 0.72, 0.66, 1)
    nt.links.new(sv.outputs['Color'], stc.inputs['Fac'])
    pm = nt.nodes.new('ShaderNodeMix'); pm.data_type = 'RGBA'
    nt.links.new(pr.outputs['Color'], pm.inputs['Factor']); nt.links.new(gr.outputs['Color'], pm.inputs[6]); nt.links.new(stc.outputs['Color'], pm.inputs[7])
    toon_nodes(nt, pm.outputs[2], None)

    cam_pos = cam.location.copy()
    hull_mats = {}
    def hull_mat(color):
        key = tuple(round(c, 3) for c in color)
        if key not in hull_mats:
            m = mat_emission('Outline', color, 1.0); m.use_backface_culling = True
            try: m.use_backface_culling_shadow = True
            except Exception: pass
            hull_mats[key] = m
        return hull_mats[key]
    ghost_set = set(gmesh)
    skip_names = ('Mote', 'Cloud')
    for o in list(scene.objects):
        if o.type not in ('MESH',) or o == ground or o == fog or o == moon or o.hide_render: continue
        is_ghost = o in ghost_set
        for slot in o.material_slots:
            if slot.material and slot.material.name.startswith('Mote'): continue
            if is_ghost:
                toonify(slot.material, shade=tuple(PARAM.get('gshade', (0.8, 0.82, 1.0))), rim_col=tuple(PARAM.get('grim', (0.55, 0.85, 1.0))), glow=float(PARAM.get('gglow', 0.22)), glow_col=tuple(PARAM.get('gglow_col', (0.85, 0.8, 1.0))))
            else:
                toonify(slot.material)
        if any(s.material and s.material.name.startswith(skip_names) for s in o.material_slots): continue
        if not o.visible_camera: continue
        # 内側を向いた外殻で輪郭線（距離に応じて太さを揃える）
        bpy.context.view_layer.update()
        c = o.matrix_world @ (sum((Vector(b) for b in o.bound_box), Vector()) / 8)
        d = max(1.0, (c - cam_pos).length)
        wscale = max(o.matrix_world.to_scale())
        t = float(PARAM.get('line', 0.0016)) * d * (1.15 if is_ghost else 1.0) / max(wscale, 1e-4)
        o.data.materials.append(hull_mat((0.22, 0.14, 0.4) if is_ghost else ((0.03, 0.02, 0.08) if NIGHT else (0.07, 0.06, 0.1))))
        sm = o.modifiers.new('Outline', 'SOLIDIFY'); sm.thickness = t; sm.offset = 1.0; sm.use_flip_normals = True
        sm.use_even_offset = False; sm.use_rim = False; sm.material_offset = len(o.data.materials) - 1

    # 空: カメラに見える所はアニメ調グラデーション、照明としては弱い環境光だけ（影をくっきり残す）
    nt = world.node_tree; nt.nodes.clear()
    out = nt.nodes.new('ShaderNodeOutputWorld')
    coord = nt.nodes.new('ShaderNodeTexCoord'); sep = nt.nodes.new('ShaderNodeSeparateXYZ')
    nt.links.new(coord.outputs['Generated'], sep.inputs[0])
    sk = nt.nodes.new('ShaderNodeValToRGB'); e = sk.color_ramp.elements
    e[0].position = 0.0; e[0].color = (0.62, 0.84, 1.0, 1)
    e[1].position = 0.55; e[1].color = (0.03, 0.17, 0.62, 1)
    e3 = e.new(0.18); e3.color = (0.2, 0.5, 0.97, 1)
    nt.links.new(sep.outputs['Z'], sk.inputs['Fac'])
    skycol = sk.outputs['Color']
    if NIGHT:
        es = sorted(sk.color_ramp.elements, key=lambda x: x.position)
        es[0].color = (0.32, 0.12, 0.62, 1); es[1].color = (0.07, 0.03, 0.2, 1); es[2].color = (0.008, 0.006, 0.03, 1)
        es[1].position = float(PARAM.get('sky_mid', 0.16)); es[2].position = float(PARAM.get('sky_top', 0.45))
        st = nt.nodes.new('ShaderNodeTexVoronoi'); st.inputs['Scale'].default_value = float(PARAM.get('star_scale', 260))
        nt.links.new(coord.outputs['Generated'], st.inputs['Vector'])
        sr = nt.nodes.new('ShaderNodeMapRange'); sr.inputs['From Min'].default_value = 0.035; sr.inputs['From Max'].default_value = 0.0
        nt.links.new(st.outputs['Distance'], sr.inputs['Value'])
        sm2 = nt.nodes.new('ShaderNodeMath'); sm2.operation = 'MULTIPLY'; nt.links.new(sr.outputs['Result'], sm2.inputs[0]); nt.links.new(sep.outputs['Z'], sm2.inputs[1])
        sm3 = nt.nodes.new('ShaderNodeMath'); sm3.operation = 'MULTIPLY'; sm3.inputs[1].default_value = 4.0; nt.links.new(sm2.outputs[0], sm3.inputs[0])
        sa = nt.nodes.new('ShaderNodeMix'); sa.data_type = 'RGBA'; sa.blend_type = 'ADD'
        nt.links.new(sm3.outputs[0], sa.inputs['Factor']); nt.links.new(skycol, sa.inputs[6]); sa.inputs[7].default_value = (0.9, 0.85, 1.0, 1)
        skycol = sa.outputs[2]
    bgc = nt.nodes.new('ShaderNodeBackground'); nt.links.new(skycol, bgc.inputs['Color'])
    bga = nt.nodes.new('ShaderNodeBackground'); bga.inputs['Color'].default_value = (0.4, 0.35, 0.9, 1) if NIGHT else (0.55, 0.65, 0.9, 1); bga.inputs['Strength'].default_value = float(PARAM.get('amb', 0.35))
    lp = nt.nodes.new('ShaderNodeLightPath'); mx = nt.nodes.new('ShaderNodeMixShader')
    nt.links.new(lp.outputs['Is Camera Ray'], mx.inputs[0]); nt.links.new(bga.outputs[0], mx.inputs[1]); nt.links.new(bgc.outputs[0], mx.inputs[2])
    nt.links.new(mx.outputs[0], out.inputs['Surface'])

    # 入道雲（メタボールの塊をトゥーンで）
    cloud_mat = bpy.data.materials.new('Cloud'); cloud_mat.use_nodes = True
    cnt = cloud_mat.node_tree
    for n in list(cnt.nodes):
        if n.type != 'OUTPUT_MATERIAL': cnt.nodes.remove(n)
    toon_nodes(cnt, None, tuple(PARAM.get('cloud_col', (1.0, 1.0, 1.0))) + (1,), shade=tuple(PARAM.get('cloud_shade', (0.6, 0.68, 0.9))))
    if NIGHT:
        moon.hide_render = False; moon.scale = (1, 1, 1)
        mm2 = mat_emission('MoonToon', tuple(PARAM.get('moon_col', (1.0, 0.95, 0.85))), float(PARAM.get('moon_str', 2.5)))
        moon.data.materials.clear(); moon.data.materials.append(mm2)
        em2 = next(n for n in mote_mat.node_tree.nodes if n.type == 'EMISSION')
        em2.inputs['Color'].default_value = (0.62, 0.35, 1.0, 1); em2.inputs['Strength'].default_value = 5
    import random as _cr
    _cr.seed(int(PARAM.get('cloud_seed', 3)))
    fwd = (target - cam_pos); fwd.z = 0; fwd.normalize()
    side = Vector((fwd.y, -fwd.x, 0))
    for (u, dist, h, w) in PARAM.get('clouds', [(-0.55, 170, 28, 34), (0.05, 200, 40, 46), (0.62, 160, 24, 30), (1.1, 190, 34, 38)]):
        mb = bpy.data.metaballs.new('CloudMB'); mb.resolution = 1.2; mb.render_resolution = 0.8; mb.threshold = 0.6
        ob = bpy.data.objects.new('Cloud', mb); scene.collection.objects.link(ob)
        ob.location = cam_pos + fwd * dist + side * (u * dist * 0.62) + Vector((0, 0, h))
        tall = float(PARAM.get('cloud_tall', 0.8))
        for i in range(int(w * float(PARAM.get("cloud_n", 1.0)))):
            a = _cr.uniform(-1, 1); x = a * w * 0.5
            env = (1 - abs(a) ** 1.6)
            z = _cr.random() ** 0.8 * env * w * tall
            r = (0.35 + 0.65 * env) * w * float(PARAM.get("cloud_r", 0.17)) * (1 - 0.35 * z / max(1, w * tall)) + _cr.uniform(1.5, 4)
            el = mb.elements.new(); el.co = (x + _cr.uniform(-2, 2), _cr.uniform(-w * 0.15, w * 0.15), z + r * 0.55); el.radius = r
        ob.data.materials.append(cloud_mat)
        ob.rotation_euler = (0, 0, math.atan2(fwd.y, fwd.x) - math.pi / 2 + math.pi / 2 * 0)
        ob.rotation_euler.z = math.atan2(side.y, side.x)
    cam_data.dof.aperture_fstop = float(PARAM.get('fstop', 5.6))

# ---------------- レンダリング設定 ----------------
scene.render.engine = 'CYCLES'
if ANIME:
    for eng in ('BLENDER_EEVEE_NEXT', 'BLENDER_EEVEE'):
        try:
            scene.render.engine = eng; break
        except TypeError:
            pass
    print('engine', scene.render.engine)
    try: scene.eevee.taa_render_samples = SAMPLES
    except Exception: pass
    scene.view_settings.view_transform = 'Standard'
    scene.view_settings.exposure = float(PARAM.get('exposure', 0.0))
    scene.render.resolution_x = RW; scene.render.resolution_y = RH; scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = 'PNG'; scene.render.filepath = OUT
    bpy.ops.wm.save_as_mainfile(filepath=os.path.splitext(OUT)[0] + '.blend')
    bpy.ops.render.render(write_still=True)
    print('rendered', OUT)
    sys.exit(0)
prefs = bpy.context.preferences.addons['cycles'].preferences
for dev_type in ('OPTIX', 'CUDA'):
    try:
        prefs.compute_device_type = dev_type; prefs.get_devices()
        if any(d.type == dev_type for d in prefs.devices):
            for d in prefs.devices: d.use = d.type == dev_type
            scene.cycles.device = 'GPU'; break
    except Exception:
        pass
print('device', scene.cycles.device, prefs.compute_device_type)
scene.cycles.samples = SAMPLES; scene.cycles.use_denoising = True
scene.cycles.volume_bounces = 1; scene.cycles.max_bounces = 6
scene.render.resolution_x = RW; scene.render.resolution_y = RH; scene.render.resolution_percentage = 100
scene.view_settings.view_transform = 'AgX'
try: scene.view_settings.look = PARAM.get('look', 'AgX - Medium High Contrast')
except Exception: pass
scene.view_settings.exposure = float(PARAM.get('exposure', 0.3))
scene.render.image_settings.file_format = 'PNG'
scene.render.filepath = OUT
bpy.ops.wm.save_as_mainfile(filepath=os.path.splitext(OUT)[0] + '.blend')
bpy.ops.render.render(write_still=True)
print('rendered', OUT)
