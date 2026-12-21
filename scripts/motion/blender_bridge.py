"""Background Blender. Evaluate only the chosen armature and its bound meshes."""
import json
from pathlib import Path
import struct
import sys

import bpy
from mathutils import Matrix, Quaternion, Vector
import numpy as np

WORK = Path(sys.argv[sys.argv.index('--') + 1]).parent
JOB = json.loads((WORK / 'request.json').read_text(encoding='utf8'))
SOMA = json.loads(Path(__file__).with_name('soma30.json').read_text())
C = bpy.context
# Nane is Y up, Blender is Z up. Keep a right-handed basis in both directions.
B = Matrix(((1, 0, 0, 0), (0, 0, -1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))
Y = B.inverted()


def dump(path, doc):
    path.write_text(json.dumps(doc, indent=2), encoding='utf8')


def material(directory, i, mat):
    key = 'part_' + str(i)
    color = list(mat.diffuse_color) if mat else [.5, .5, .5, 1]
    maps = {}
    if mat and mat.node_tree:
        surface = next((n for n in mat.node_tree.nodes if n.type == 'BSDF_PRINCIPLED'), None)
        if surface and not surface.inputs['Base Color'].is_linked:
            color = list(surface.inputs['Base Color'].default_value)
        nodes = [n for n in mat.node_tree.nodes if n.type == 'TEX_IMAGE' and n.image]
        for n in nodes:
            token = (n.name + n.image.name).replace('_', '').replace(' ', '').lower()
            linked = any(link.to_socket.name == 'Base Color' for link in n.outputs[0].links)
            if not linked and n.name != 'Color' and not any(t in token for t in ('diffuse', 'basecolor', 'eyecolor', 'setc2k')):
                continue
            image = n.image
            if min(image.size) == 0:
                continue
            copy = image.copy()
            ratio = min(1., 2048 / max(image.size))
            if ratio < 1:
                copy.scale(*(max(1, int(d * ratio)) for d in image.size))
            copy.file_format = 'PNG'
            copy.filepath_raw = str(directory / (key + '.png'))
            copy.save()
            maps['base_color'] = key + '.nanetexture.json'
            dump(directory / maps['base_color'], dict(schema='nane.asset', version=1, kind='texture',
                 name=key, source=key + '.png', source_format='png', usage='base_color',
                 color_space='srgb', width=copy.size[0], height=copy.size[1], decode='deferred'))
            bpy.data.images.remove(copy)
            # HG garments often have an albedo map multiplied by a colour control.
            if 'HG_' in mat.name and 'Eyes' not in mat.name and not linked:
                color = [*mat.diffuse_color[:3], 1.]
            else:
                color = [1.] * 4
            break
    filename = key + '.nanematerial.json'
    dump(directory / filename, dict(schema='nane.asset', version=1, kind='material', name=key,
         pbr=dict(base_color=color, roughness=.64, metallic=0., ambient_occlusion=1., ior=1.45), textures=maps))
    return filename


def rig_map(rig, bind):
    # Each deform group maps to a segment in the SOMA rest pose. Apply the
    # same weighted change of basis to clothing and skin before rebinding.
    source = rig.data.bones
    center = (source['thigh.L'].head_local + source['thigh.R'].head_local) / 2
    z = Vector((0, 0, 1))
    facing = (source['thigh.L'].head_local - source['thigh.R'].head_local)
    facing.z = 0
    basis = Matrix((facing.normalized(), z, facing.normalized().cross(z)))
    height = (source['head'].head_local.z - center.z)
    if height <= 0:
        raise ValueError('Expected an upright Human Generator rest pose')
    scale = (bind[6][1] - bind[0][1]) / height

    def point(v):
        return (basis @ (v - center)) * scale + Vector(bind[0])

    result = {}
    def segment(group, j, end=None, rigid=False):
        bone = source.get(group)
        if bone is None:
            return
        start = point(bone.head_local)
        axis = point(bone.tail_local) - start
        offset = Vector(bind[j])
        target = Vector(bind[end]) - offset if end is not None else axis
        linear = Matrix.Identity(3)
        if axis.length > 1.e-6 and target.length > 1.e-6:
            linear = axis.rotation_difference(target).to_matrix()
            u = np.array(axis.normalized())
            ratio = 1. if rigid else target.length / axis.length
            linear = np.array(linear) @ (np.eye(3) + np.outer(u, u) * (ratio - 1.))
        result[group] = j, np.array(start), np.array(offset), np.array(linear)

    # Keep the trunk continuous. Human Generator's spine and SOMA origins differ.
    for i, key in enumerate(['spine', 'spine.001', 'spine.002', 'spine.003', 'neck', 'head']):
        result[key] = (0, 1, 2, 3, 4, 6)[i], np.zeros(3), np.zeros(3), np.eye(3)
    eyes = .5 * (point(source['eyeball.L'].head_local) + point(source['eyeball.R'].head_local)) if (
        'eyeball.L' in source and 'eyeball.R' in source) else point(source['head'].head_local) + Vector((0,.06,.08))
    shift = .5 * (bind[8] + bind[9]) - np.array(eyes)
    for name in ['head', 'jaw']:
        result[name] = (7 if name == 'jaw' else 6, np.zeros(3), shift, np.eye(3))
    result['neck'] = (4, np.zeros(3), .6 * shift, np.eye(3))
    for suffix, arm, leg, eye in [('.L', 10, 22, 8), ('.R', 16, 26, 9)]:
        # HG's clavicle is a short oblique control, not the shoulder-to-elbow
        # segment. Stretching it to fit the SOMA collar distorts bulky garments.
        delta = bind[arm+1] - np.array(point(source['upper_arm'+suffix].head_local))
        result['shoulder'+suffix] = arm, np.zeros(3), .5 * delta, np.eye(3)
        for name, j in [('upper_arm', arm+1), ('forearm', arm+2),
                        ('thigh', leg), ('shin', leg+1), ('foot', leg+2)]:
            segment(name + suffix, j, j+1)
        segment('hand' + suffix, arm+3, arm+5, rigid=True)
        segment('toe' + suffix, leg+3)
        result['eyeball' + suffix] = eye, np.zeros(3), shift, np.eye(3)
        for bone in source:
            if bone.name.endswith(suffix) and bone.name.startswith(('f_', 'thumb', 'palm')):
                hand = result['hand' + suffix]
                result[bone.name] = (arm+4 if bone.name.startswith('thumb') else arm+3, *hand[1:])
    return result, np.array(basis) * scale, np.array(center)


def attributes(data, key, size, dtype='f'):
    a = np.empty((len(data), size), dtype)
    data.foreach_get(key, a.ravel())
    return a


def particle_hair(obj, rig, basis, center, bind, head_shift):
    """Bake visible HG strand systems into bounded, tapered, double-sided strips."""
    world = np.array(rig.matrix_world.inverted())
    for modifier in obj.modifiers:
        if modifier.type != 'PARTICLE_SYSTEM' or not modifier.show_render or not modifier.show_viewport:
            continue
        ps = modifier.particle_system
        if not ps or ps.settings.type != 'HAIR' or not ps.particles:
            continue
        scalp = ps.name.lower().startswith('hair')
        # co_hair returns world-space paths. Interpolated children may be shorter
        # than the parent's resolution. Blender returns zero beyond their last key.
        first = len(ps.particles) if ps.child_particles else 0
        total = len(ps.child_particles) or len(ps.particles)
        count = min(total, 6200 if scalp else 950)
        ids = np.linspace(first, first + total - 1, count, dtype=int)
        steps = np.unique(np.linspace(0, min(64, 1 << ps.settings.display_step), 7, dtype=int))
        paths = np.array([[ps.co_hair(obj, particle_no=int(i), step=int(s))[:] for s in steps] for i in ids])
        valid = np.isfinite(paths).all(axis=2) & (paths != 0).any(axis=2)
        lengths = np.cumprod(valid, axis=1).sum(1)
        width = .00175 if scalp else (.00033 if 'eye' in ps.name.lower() else .00078)
        slot = ps.settings.material - 1
        mat = obj.material_slots[slot].material if 0 <= slot < len(obj.material_slots) else None
        for n in np.unique(lengths):
            if n < 2:
                continue
            pts = paths[lengths == n, :n] @ world[:3, :3].T + world[:3, 3]
            pts = (pts - center) @ basis.T + bind[0] + head_shift
            pts = pts[(np.linalg.norm(pts[:, 0] - bind[6], axis=1) < .37) & (abs(pts).max(axis=(1, 2)) < 10)]
            if not len(pts):
                continue
            tangent = np.gradient(pts, axis=1)
            tangent /= np.maximum(1.e-9, np.linalg.norm(tangent, axis=2, keepdims=True))
            radial = pts - bind[6] - [0, .068, 0]
            side = np.cross(radial, tangent)
            side /= np.maximum(1.e-9, np.linalg.norm(side, axis=2, keepdims=True))
            normal = np.cross(tangent, side)
            spread = side * np.linspace(width, width * .09, n)[None, :, None]
            points = np.stack([pts - spread, pts + spread], axis=2).reshape(-1, 3)
            repeat = lambda a: np.repeat(a.reshape(-1, 3), 2, axis=0)
            verts = np.column_stack([points, repeat(normal), np.zeros((len(points), 2)),
                                     repeat(tangent), np.ones(len(points))])
            starts = np.arange(len(points)).reshape(-1, n, 2)[:, :-1, 0].reshape(-1, 1)
            yield ps.name, mat, verts, (starts + [0,2,1, 1,2,3, 0,1,2, 1,3,2]).ravel()


def import_human():
    def soma(a):
        return all(n in a.data.bones for n in SOMA['names'])
    rigs = [a for a in C.scene.objects if a.type == 'ARMATURE' and (soma(a) or
            all(key in a.data.bones for key in ('thigh.L', 'upper_arm.L', 'hand.R', 'head', 'spine')))]
    if len(rigs) != 1 and not JOB.get('rig'):
        if not rigs:
            raise ValueError('No Human Generator armature. Save an unconverted HG character in the .blend file.')
        dump(WORK / 'rigs.json', [a.name for a in rigs])
        return
    selected = JOB.get('rig') or (rigs[0].name if rigs else '')
    rig = next((a for a in rigs if a.name == selected), None)
    if not rig:
        raise ValueError('Missing armature ' + selected + '. Relink the Blender source.')
    rig.data.pose_position = 'REST'
    meshes = [o for o in C.scene.objects if o.type == 'MESH' and not o.hide_render and o.find_armature() == rig]
    for o in meshes:
        for m in o.modifiers:
            if m.type == 'SUBSURF':
                m.show_viewport = False
    C.view_layer.update()
    folder = WORK / 'model'
    folder.mkdir()
    names, parent = SOMA['names'], SOMA['parent']
    local = np.array(SOMA['offsets'])
    local[0] = [0, 1.04, 0]
    # Old project takes may include attachment tracks beyond the 30 motion joints.
    # Refit HG to the project's existing bind, including the lowered-arm variant.
    existing = JOB.get('bones', [])
    preserve = ([b['name'] for b in existing[:30]] == names and
                [b['parent'] for b in existing[:30]] == parent and
                all(np.allclose(np.array(b['bind'])[:3, :3], np.eye(3), atol=1.e-5) for b in existing))
    if preserve and not soma(rig):
        local = np.array([b['offset'] for b in existing[:30]], dtype=float)
    bind = local.copy()
    for i in range(1, 30):
        bind[i] += bind[parent[i]]
    if soma(rig):
        for i, name in enumerate(names):
            bone = rig.data.bones[name]
            if (bone.parent.name if bone.parent else None) != (names[parent[i]] if i else None):
                raise ValueError('Unexpected SOMA parent for ' + name)
            bind[i] = Y @ bone.head_local
            local[i] = bind[i] - bind[parent[i]] if i else bind[i]
        mapping = {name:(j, np.zeros(3), np.zeros(3), np.eye(3)) for j,name in enumerate(names)}
        basis, center = np.array(Y)[:3,:3], np.zeros(3)
    else:
        mapping, basis, center = rig_map(rig, bind)
    vertices, weights, indices, parts, materials = [], [], [], [], []
    count = first = 0
    dtype = [('idx', '<4u2'), ('w', '<4f4')]
    for obj in meshes:
        evaluated = obj.evaluated_get(C.evaluated_depsgraph_get())
        mesh = evaluated.data
        mesh.calc_loop_triangles()
        if not mesh.loop_triangles:
            continue
        transform = np.array(rig.matrix_world.inverted() @ evaluated.matrix_world)
        p = attributes(mesh.vertices, 'co', 3) @ transform[:3, :3].T + transform[:3, 3]
        p = (p - center) @ basis.T
        if not soma(rig):
            p += bind[0]
        w = np.zeros((len(p), 30))
        final = np.zeros_like(p)
        groups = {g.index: mapping[g.name] for g in obj.vertex_groups if g.name in mapping}
        sources = {i: [] for i in groups}
        for v in mesh.vertices:
            for g in v.groups:
                if g.group in groups and g.weight > 0:
                    sources[g.group].append((v.index, g.weight))
        for group, rows in sources.items():
            if not rows:
                continue
            j, src, dst, linear = groups[group]
            ids, amount = np.array(rows).T
            ids = ids.astype(int)
            final[ids] += ((p[ids] - src) @ linear.T + dst) * amount[:, None]
            w[ids, j] += amount
        missing = w.sum(1) < 1.e-6
        # Rigid accessories without deform groups follow the closest joint.
        if missing.any():
            near = np.linalg.norm(p[missing, None] - bind, axis=-1).argmin(1)
            w[missing, near] = 1
            final[missing] = p[missing]
            if not soma(rig):
                face = missing & (p[:, 1] > bind[6, 1] - .045) & (abs(p[:, 0]) < .16)
                w[face] = 0.
                w[face, 6] = 1.
                final[face] += mapping['head'][2]
        final /= w.sum(1)[:, None]
        if not np.isfinite(final).all() or abs(final).max() > 10:
            raise ValueError('Invalid fitted geometry for ' + obj.name)
        skin = np.zeros(len(p), dtype=dtype)
        skin['idx'] = np.argsort(-w)[:, :4]
        top = np.take_along_axis(w, skin['idx'], axis=1)
        skin['w'] = top / top.sum(1, keepdims=True)
        triangles = attributes(mesh.loop_triangles, 'loops', 3, 'i')
        slots = attributes(mesh.loop_triangles, 'material_index', 1, 'i').ravel()
        vertex = attributes(mesh.loops, 'vertex_index', 1, 'i').ravel()
        faces = vertex[triangles]
        a, b, d = final[faces].transpose(1, 0, 2)
        normal = np.zeros_like(p)
        face_normal = np.cross(b - a, d - a)
        for column in faces.T:
            np.add.at(normal, column, face_normal)
        normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1.e-12)
        normal[np.linalg.norm(normal, axis=1) < .1] = (0, 1, 0)
        uv = attributes(mesh.uv_layers.active.data, 'uv', 2) if mesh.uv_layers.active else np.zeros((len(vertex), 2))
        if not JOB.get('keep_uv'):
            uv[:, 1] = 1 - uv[:, 1]
        keys, index = np.unique(np.column_stack([vertex, uv]), axis=0, return_inverse=True)
        index = index.reshape(-1)
        ids = keys[:, 0].astype(int)
        normals = normal[ids]
        tangent = np.cross(normals, np.where((abs(normals[:, 1]) > .95)[:, None], [1,0,0], [0,1,0]))
        tangent /= np.linalg.norm(tangent, axis=1, keepdims=True)
        vertices.append(np.column_stack([final[ids], normals, keys[:, 1:], tangent, np.ones(len(ids))]))
        weights.append(skin[ids])
        for slot in np.unique(slots):
            mat = obj.material_slots[slot].material if slot < len(obj.material_slots) else None
            if mat and 'Eyes_Outer' in mat.name:
                continue
            seq = index[triangles[slots == slot]].ravel() + count
            filename = material(folder, len(parts), mat)
            parts.append(dict(name=obj.name + '_' + str(slot), first_index=first,
                              index_count=len(seq), material_index=len(parts), material=filename))
            materials.append(filename)
            indices.append(seq)
            first += len(seq)
        count += len(ids)
        if not soma(rig):
            for key, mat, verts, seq in particle_hair(evaluated, rig, basis, center, bind, mapping['head'][2]):
                hair = np.zeros(len(verts), dtype=dtype)
                hair['idx'][:, 0] = 6
                hair['w'][:, 0] = 1.
                vertices.append(verts)
                weights.append(hair)
                indices.append(seq + count)
                filename = material(folder, len(parts), mat)
                materials.append(filename)
                parts.append(dict(name=key + '_' + str(len(parts)), first_index=first,
                                  index_count=len(seq), material_index=len(parts), material=filename))
                first += len(seq)
                count += len(verts)
    if not count or not parts:
        raise ValueError('No visible meshes are bound to ' + rig.name)
    with (folder / 'body.nanemesh').open('wb') as f:
        f.write(struct.pack('<8sIIQQII', b'VCRMESH\0', 1, 48, count, first, len(parts), 0))
        for i, part in enumerate(parts):
            f.write(struct.pack('<QQII', part['first_index'], part['index_count'], i, 0))
        np.vstack(vertices).astype('<f4').tofile(f)
        np.concatenate(indices).astype('<u4').tofile(f)
    with (folder / 'body.naneskin').open('wb') as f:
        extra = existing[30:] if preserve else []
        f.write(struct.pack('<8sIIIiII', b'VCRSKIN\0', 1, 30 + len(extra), count, 0, 0, 0))
        for b in extra:
            if not 0 <= b['parent'] < len(bind):
                raise ValueError('Invalid auxiliary joint parent')
            bind = np.vstack([bind, bind[b['parent']] + b['offset']])
            local = np.vstack([local, b['offset']])
        parents = parent + [b['parent'] for b in extra]
        for i, name in enumerate(names + [b['name'] for b in extra]):
            inv = np.eye(4)
            inv[:3, 3] = -bind[i]
            f.write(struct.pack('<I', len(name.encode())) + name.encode())
            f.write(struct.pack('<i3f4f3f16f', parents[i], *local[i], 0,0,0,1, 1,1,1, *inv.T.ravel()))
        np.concatenate(weights).tofile(f)
    dump(folder / 'body.naneasset.json', dict(schema='nane.asset', version=1, kind='model', name=rig.name,
         mesh='body.nanemesh', skeleton='body.naneskin', generate_lods=False, materials=materials, submeshes=parts,
         geometry=dict(vertex_count=count, index_count=first, vertex_stride=48, index_type='uint32', primitive='triangles')))
    dump(folder / 'source.json', dict(blend=JOB['source'], rig=rig.name, skeleton='SOMA-30'))


def export_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bones = JOB['bones']
    with (WORK / 'mesh.nanemesh').open('rb') as f:
        magic, version, stride, nv, ni, groups, _ = struct.unpack('<8sIIQQII', f.read(40))
        if magic != b'VCRMESH\0' or version not in (1, 2, 3) or stride != 48 or nv > 10000000 or ni > 60000000 or groups > 65536:
            raise ValueError('Unsupported Nane mesh')
        parts = []
        for _ in range(groups):
            start, count, _, _ = struct.unpack('<QQII', f.read(24))
            parts.append((start, count))
            f.read({1:0, 2:48, 3:72}[version])
        vertex = np.fromfile(f, '<f4', nv*12).reshape(nv,12)
        xyz = vertex[:, :3]
        idx = np.fromfile(f, '<u4', ni)
        tris = np.concatenate([idx[i:i+n] for i, n in parts]).reshape(-1, 3)
    with (WORK / 'mesh.naneskin').open('rb') as f:
        magic, version, nb, n, _, _, _ = struct.unpack('<8sIIIiII', f.read(32))
        if magic != b'VCRSKIN\0' or n != nv or nb != len(bones):
            raise ValueError('The rig changed. Reopen the character.')
        for _ in range(nb):
            f.seek(struct.unpack('<I', f.read(4))[0] + 108, 1)
        weights = np.fromfile(f, [('idx', '<4u2'), ('w', '<4f4')], nv)
    used, remap = np.unique(tris, return_inverse=True)
    mesh = bpy.data.meshes.new('Character')
    mesh.from_pydata((xyz[used] @ np.array(B)[:3,:3].T).tolist(), [], remap.reshape(-1,3).tolist())
    mesh.update()
    uv = mesh.uv_layers.new(name='UVMap')
    coords = vertex[tris.ravel(), 6:8].copy()
    coords[:,1] = 1 - coords[:,1]
    uv.data.foreach_set('uv', coords.ravel())
    mesh.polygons.foreach_set('use_smooth',np.ones(len(tris),dtype=bool))
    for i, (start,count) in enumerate(parts):
        mesh.materials.append(bpy.data.materials.new('Section_' + str(i)))
    mesh.polygons.foreach_set('material_index',np.repeat(np.arange(len(parts),dtype='i'),[n//3 for _,n in parts]))
    obj = bpy.data.objects.new('Character', mesh)
    C.collection.objects.link(obj)
    arm = bpy.data.armatures.new('Skeleton')
    rig = bpy.data.objects.new('Rig', arm)
    C.collection.objects.link(rig)
    C.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode='EDIT')
    heads = [B @ Matrix(b['bind']).translation for b in bones]
    for i, b in enumerate(bones):
        bone = arm.edit_bones.new(b['name'])
        bone.head = heads[i]
        children = [heads[k] for k, row in enumerate(bones)
                    if row['parent'] == i and (heads[k] - heads[i]).length > .002]
        bone.tail = children[0] if children else bone.head + Vector((0, 0, .035))
        if b['parent'] >= 0:
            bone.parent = arm.edit_bones[bones[b['parent']]['name']]
    bpy.ops.object.mode_set(mode='OBJECT')
    obj.parent = rig
    obj.modifiers.new('Skin', 'ARMATURE').object = rig
    groups = [obj.vertex_groups.new(name=b['name']) for b in bones]
    for vertex, row in enumerate(weights[used]):
        for i, amount in zip(row['idx'], row['w']):
            if amount > 0:
                groups[i].add([vertex], float(amount), 'REPLACE')
    poses = np.fromfile(WORK / 'poses.bin', '<f4').reshape(-1, nb, 4, 4).transpose(0, 1, 3, 2)
    C.scene.render.fps = JOB['fps']
    C.scene.frame_start, C.scene.frame_end = 1, len(poses)
    rest = [arm.bones[b['name']].matrix_local.copy() for b in bones]
    # Cascadeur can recompute the FBX rest axes of unweighted end joints.
    # Store the exact rest basis used for the skin bind and all animation keys.
    dump(WORK / 'rest.json', dict(names=[b['name'] for b in bones],
         matrices=[np.array(m).tolist() for m in rest],fps=JOB['fps'],loop=JOB.get('loop',True)))
    previous = {}
    for frame, palette in enumerate(poses, 1):
        model = [B @ Matrix(m) @ Y @ rest[i] for i, m in enumerate(palette)]
        for i, b in enumerate(bones):
            pose = rig.pose.bones[b['name']]
            j = b['parent']
            basis = rest[i].inverted() @ (rest[j] @ model[j].inverted() if j >= 0 else Matrix.Identity(4)) @ model[i]
            pose.matrix_basis = basis
            if i in previous:
                pose.rotation_quaternion.make_compatible(previous[i])
            previous[i] = pose.rotation_quaternion.copy()
            for prop in ('location', 'rotation_quaternion', 'scale'):
                pose.keyframe_insert(prop, frame=frame)
    C.scene.frame_set(1)
    bpy.ops.wm.save_as_mainfile(filepath=str(WORK / 'edit.blend'))
    bpy.ops.export_scene.fbx(filepath=str(WORK / 'edit.fbx'), object_types={'MESH','ARMATURE'},
        add_leaf_bones=False, bake_anim_use_nla_strips=False, bake_anim_use_all_actions=False,
        bake_anim_simplify_factor=0., use_mesh_modifiers=False)


def read_edit():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    rest_path = Path(JOB['source']).with_name('rest.json')
    saved = json.loads(rest_path.read_text(encoding='utf8')) if rest_path.is_file() else {}
    C.scene.render.fps = int(saved.get('fps',30))
    bpy.ops.import_scene.fbx(filepath=JOB['source'], use_anim=True, anim_offset=1.)
    bones = JOB['bones']
    rigs = [o for o in C.scene.objects if o.type == 'ARMATURE' and o.animation_data and o.animation_data.action]
    if len(rigs) != 1:
        raise ValueError('Export one animated armature from Cascadeur.')
    rig = rigs[0]
    names = [b['name'] for b in bones]
    missing = [name for name in names if name not in rig.pose.bones]
    if missing:
        raise ValueError('FBX rig mismatch, missing ' + ', '.join(missing[:3]))
    start, end = (round(k) for k in rig.animation_data.action.frame_range)
    if not 1 <= end - start < 18000 or (end - start + 1)*len(names) > 1500000:
        raise ValueError('Invalid FBX animation duration')
    rest = [rig.data.bones[n].matrix_local.inverted() for n in names]
    bind = [Matrix(b['bind']) for b in bones]
    C.scene.frame_set(start)
    base = rig.matrix_world.inverted()
    if saved:
        if saved['names'] != names:
            raise ValueError('This exchange belongs to a different skeleton.')
        rest = [Matrix(m).inverted() for m in saved['matrices']]
        base = Matrix.Identity(4)
    t, q = [], []
    for frame in range(start, end + 1):
        C.scene.frame_set(frame)
        global_pose = [Y @ rig.matrix_world @ rig.pose.bones[n].matrix @ rest[i] @ base @ B @ bind[i]
                       for i, n in enumerate(names)]
        local = [(global_pose[b['parent']].inverted() @ global_pose[i] if b['parent'] >= 0 else global_pose[i])
                 for i, b in enumerate(bones)]
        t.append([list(m.translation) for m in local])
        q.append([list(m.to_quaternion()) for m in local])
    np.savez(WORK / 'return.npz', names=names, t=t, q=np.array(q)[:, :, [1,2,3,0]],loop=saved.get('loop',True),
             fps=C.scene.render.fps / C.scene.render.fps_base)


{'blend': import_human, 'export': export_scene, 'return': read_edit}[JOB['action']]()
