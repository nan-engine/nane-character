"""Bake the pinned GNM v4 Body preview into an editable SOMA and OpenXR asset."""
import json
from pathlib import Path
import struct
import numpy as np
import face_identity
from face_files import document, child, copy_body_material
import face_models as models
import face_portrait as fp
import cv2

CONTROLS = ('torso neck shoulders upper_arm forearm pelvis thigh shin chest waist hips '
            'arms thighs calves hands feet head').split()
BASE_COLOR = [65/255, 80/255, 96/255]


def parameters(options):
    spec = {key: 0. for key in CONTROLS}
    spec.update(seed=42, face_seed=42, height=1.72, variation=.68, face_variation=.65,
                body_pca=[0.]*100, face_pca=[0.]*100, skin=[.76, .55, .44],
                hair=[.17, .10, .07], eyes=[.24, .38, .42],
                base_top=BASE_COLOR.copy(), base_bottom=BASE_COLOR.copy())
    for key, value in options.items():
        if key not in spec:
            raise ValueError('Unknown GNM Body parameter: ' + key)
        if key in ('seed', 'face_seed'):
            if type(value) != int or not 0 <= value <= 2147483647:
                raise ValueError('Use a seed between 0 and 2147483647')
        else:
            lo, hi = ((1.40, 2.15) if key == 'height' else (-1., 1.) if key in CONTROLS else
                      (-3., 3.) if key.endswith('_pca') else (0., 1.))
            a = np.asarray(value, dtype=float)
            if a.shape != np.shape(spec[key]) or not ((a >= lo) & (a <= hi)).all():
                raise ValueError('Invalid GNM parameter: ' + key)
            value = a.tolist()
        spec[key] = value
    return spec


def identity(p):
    rng = np.random.default_rng(p['seed'])
    face = np.random.default_rng(p['face_seed'])
    c = np.zeros(352, np.float32)
    # Skeleton bases encode fractional changes in link length, unlike PCA.
    c[:3] = .145*p['torso']
    c[4] = .16*p['neck']
    for i in (6, 30):
        c[i:i+3] = [.21*p['shoulders'], .18*p['upper_arm'], .18*p['forearm']]
    for i in (53, 57):
        c[i:i+3] = [.18*p['pelvis'], .17*p['thigh'], .17*p['shin']]
    c[61:161] = rng.normal(size=100)*p['variation'] + p['body_pca']
    c[161:261] = face.normal(size=100)*p['face_variation'] + p['face_pca']
    c[341:349] = rng.normal(size=8)*p['variation']
    return np.clip(c, -3., 3.)


def shape(g, p):
    c = identity(p)

    def fitted(part):
        return (g['template_'+part+'_positions'] + np.tensordot(c, g[part+'_identity_basis'], axes=1)).astype(float)
    v, j = fitted('vertex'), fitted('joint')
    w = g['skinning_weights'].T.astype(float)
    # Smooth volume edits are local to the fitted bones, before changing bind pose.
    d = np.zeros_like(v)
    y = (v[:, 1]-j[0, 1])/(j[4, 1]-j[0, 1])
    trunk = w[:, :4].sum(1) + w[:, [8, 32]].sum(1)
    for key, level, radius in [('hips', -.05, .26), ('waist', .35, .23), ('chest', .72, .26)]:
        factor = .22*p[key]*trunk*np.exp(-((y-level)/radius)**2)
        d[:, [0, 2]] += factor[:, None]*(v[:, [0, 2]]-j[0, [0, 2]])
    for arm, leg in [(9, 56), (33, 60)]:
        for k, key in [(arm, 'arms'), (arm+1, 'arms'), (leg, 'thighs'), (leg+1, 'calves')]:
            axis = j[k+1]-j[k]
            radial = v-j[k]
            radial -= np.outer(radial @ axis / (axis @ axis), axis)
            d += .24*p[key]*w[:, k:k+1]*radial
        for start, end, key in [(arm+2, arm+23, 'hands'), (leg+2, leg+4, 'feet')]:
            factor = .17*p[key]
            d += factor*w[:, start:end].sum(1, keepdims=True)*(v-j[start])
            j[start+1:end] += factor*(j[start+1:end]-j[start])
    d += .12*p['head']*w[:, 5:8].sum(1, keepdims=True)*(v-j[5])
    j[6:8] += .12*p['head']*(j[6:8]-j[5])
    v += d

    # Align the A pose with Studio's 45 degree arm correction and straight
    # legs. Transform the skin and descendants together, including fingers.
    bind = j.copy()
    aligned = np.zeros_like(v)
    rotations = np.tile(np.eye(3), (len(j), 1, 1))
    for i, parent in enumerate(g['joint_parent_indices']):
        if parent >= 0:
            bind[i] = bind[parent]+rotations[parent] @ (j[i]-j[parent])
        if i in (9, 10, 33, 34, 56, 57, 60, 61):
            a = j[i+1]-j[i]
            b = np.array([np.sign(j[i, 0])*.995 if i < 56 else 0., -1., 0.])
            a /= np.linalg.norm(a)
            b /= np.linalg.norm(b)
            x, y, z = np.cross(a, b)
            m = np.array([[0., -z, y], [z, 0., -x], [-y, x, 0.]])
            rotations[i] += m + m @ m / (1 + a @ b)
        elif 11 <= i < 32 or 35 <= i < 56:
            rotations[i] = rotations[parent]
        mask = w[:, i] > 0
        aligned[mask] += w[mask, i:i+1]*((v[mask]-j[i]) @ rotations[i].T + bind[i])
    ground = aligned[:, 1].min()
    scale = p['height']/(aligned[:, 1].max()-ground)
    aligned[:, 1] -= ground
    bind[:, 1] -= ground
    return aligned*scale, bind*scale, w, scale*(1+.12*p['head'])


def rig(g, soma, v, j, weights):
    # Preserve the entire SOMA-30 prefix. Thumb/middle endpoints are SOMA
    # markers, the original articulated chains follow the prefix.
    order = [0,1,2,3,4,None,5,None,6,7,32,33,34,35,39,47,8,9,10,11,15,23,
             60,61,62,63,56,57,58,59] + list(range(12,32)) + list(range(36,56))
    lookup = {joint: i for i, joint in enumerate(order) if joint is not None}
    names = soma['names'] + [str(g['joint_names'][k]) for k in order[30:]]
    parents = soma['parent'] + [lookup[g['joint_parent_indices'][k]] for k in order[30:]]
    pos = j[[k or 0 for k in order]]
    pos[5] = .5*(j[4]+j[5])
    pos[7] = j[5]+(j[5]-j[4])*.08
    w = np.zeros((len(v), len(names)))
    w[:len(weights), [lookup[i] for i in range(64)]] = weights
    w[len(weights):, 6] = 1.
    w[:, 5] = w[:, 4]*fp.smooth(j[4, 1], j[5, 1], v[:, 1])
    w[:, 4] -= w[:, 5]
    skin = np.zeros(len(v), dtype=[('j', '<u2', 4), ('w', '<f4', 4)])
    skin['j'] = np.argsort(-w, axis=1)[:, :4]
    top = np.take_along_axis(w, skin['j'], axis=1)
    skin['w'] = top/top.sum(1, keepdims=True)
    return names, parents, pos, skin


def head_indices(g, h):
    """Match the pinned topologies once per bake, including teeth and eyes."""
    ht = h['triangles'].astype(np.int64)
    group = g['vertex_groups'][g['vertex_group_names'].tolist().index('head')] > .5
    triangles = g['triangles'].astype(np.int64)
    bt = triangles[group[triangles].all(1)]
    if ht.shape != bt.shape:
        raise ValueError('Incompatible Body and Head topology')

    # Both templates share the central face in eye-relative coordinates.
    # Match whole triangles to disambiguate coincident vertices. Follow
    # directed edges across regions where the neutral shapes diverge.
    def keys(model, eyes, faces):
        p = model['template_vertex_positions'] - model['template_joint_positions'][eyes].mean(0)
        rounded = np.rint(p[faces]*1.e5).astype('<i4')
        return np.ascontiguousarray(rounded).reshape(-1,9).view('V36').ravel()
    src, dst = keys(h, slice(2,4), ht), keys(g, slice(6,8), bt)
    _, a, b = np.intersect1d(src, dst, return_indices=True)
    ids = np.full(len(h['template_vertex_positions']), -1, np.int64)
    ids[ht[a]] = bt[b]
    def sides(faces):
        return np.vstack((faces, faces[:, [1,2,0]], faces[:, [2,0,1]]))
    n = len(group)
    edges = sides(bt)
    index = edges[:, 0]*n + edges[:, 1]
    order = np.argsort(index)
    index = index[order]
    remaining = sides(ht)
    for _ in range(128):
        remaining = remaining[ids[remaining[:, 2]] < 0]
        if not len(remaining):
            break
        known = remaining[(ids[remaining[:, :2]] >= 0).all(1)]
        if not len(known):
            break
        steps = np.searchsorted(index, ids[known[:, 0]]*n + ids[known[:, 1]])
        if (steps >= len(order)).any():
            raise ValueError('Invalid GNM face connectivity')
        ids[known[:, 2]] = edges[order[steps], 2]
    if (not np.array_equal(np.sort(ids), np.flatnonzero(group)) or
            not np.array_equal(np.unique(ids[ht], axis=0), np.unique(bt, axis=0))):
        raise ValueError('GNM face is not a complete one-to-one match')
    return ids


def fitted_head(job, h, groups, surfaces):
    previous, photo, base = None, None, np.zeros(face_identity.COUNT)
    settings = job.get('portrait', {})
    if job.get('previous_body'):
        previous = Path(job['previous_body'])
        saved = document(previous.parent, previous.name, '.naneasset.json')['gnm_portrait']
        if saved.get('schema') != face_identity.SCHEMA:
            raise ValueError('Unsupported GNM portrait recipe')
        base = saved['base']
        if not settings:
            settings = saved
    elif settings.get('link'):
        previous = Path(settings['link'])
        if previous.name != 'head.naneasset.json':
            raise ValueError('Select a saved Studio GNM head')
        folder = previous.parent
        base = face_identity.previous_base(folder, h, groups, surfaces, fp.ORIGIN)
        if (folder/face_identity.FILENAME).exists():
            settings = json.loads(child(folder, face_identity.FILENAME, '.json', 65536).read_bytes())
    elif settings.get('source'):
        base, photo = fp.photo(Path(settings['source']), float(settings.get('neutral_seconds', 0.)))
        if not settings.get('photo_color', True):
            photo = None
    coeff, recipe = face_identity.identity(base, settings)
    def fitted(part):
        return h['template_'+part+'_positions'] + np.tensordot(coeff, h[part+'_identity_basis'], axes=1)
    points, joints = fitted('vertex'), fitted('joint')
    eyes = joints[2:4].astype(float)
    origin = eyes.mean(0)
    return points-origin, eyes-origin, recipe, previous, photo


def attach(v, j, ids, scale, points, eyes, h):
    # The outer ring belongs to the body. Only blend the neck and shoulder
    # apron, using the template so this mask stays fixed across all edits.
    y = h['template_vertex_positions'][:, 1] - h['template_joint_positions'][2:4, 1].mean()
    blend = fp.smooth(-.149, -.101, y)
    center = j[6:8].mean(0)
    v[ids] += blend[:, None]*(points*scale+center-v[ids])
    j[6:8] = eyes*scale+center


def expressions(xr, ids, groups, v, j, scale):
    names = xr['expression_names'].tolist()
    delta = np.zeros((len(names)+3, len(v), 3), np.float32)
    delta[:-3, ids] = xr['expression_basis']*scale
    eyes = ids[groups['eye_exteriors']]
    q = v[ids] - np.where(groups['left_eye'][:, None], j[6], j[7])
    v[eyes, 2] -= .08*q[groups['eye_exteriors'], 2]
    a, b, c = q[groups['eye_exteriors']].T
    delta[-3, eyes] = np.column_stack((c, a*0, -a))
    delta[-2, eyes] = np.column_stack((a*0, c, -b))
    delta[-1, eyes] = q[groups['eye_exteriors']]
    return names + ['lookX', 'lookY', 'lookDepth'], delta, q/scale


def body_material(template, tris, uv, previous, params):
    if previous:
        source = Path(previous)
        doc = document(source.parent,source.name,'.naneasset.json')
        old = doc.get('gnm_body', {})
        if doc.get('gnm_finish') == 1 and all(
                np.allclose(old.get(k, BASE_COLOR), params[k]) for k in ('base_top', 'base_bottom')):
            surface = next(item['material'] for item in doc['submeshes'] if item['name']=='surface')
            return copy_body_material(source.parent, fp.OUT, surface, 'body_surface')
    # Work in canonical coordinates so the finish follows changes in shape.
    # Lay out the tonal bands before adding a finer, UV-space woven finish.
    xyz, used = fp.atlas(uv, tris, template, 1024)
    x, y, z = xyz.transpose(2, 0, 1)
    x = abs(x)
    inset = fp.smooth(.08, .13, x) * fp.smooth(.95, 1.11, y) * fp.smooth(.21, .14, x)
    taper = y - 1.265 + .42*x
    yoke = fp.smooth(-.003, .003, taper)
    trim = fp.smooth(.005, .001, abs(taper+.013)) * fp.smooth(.32,.23,x)
    accent = fp.smooth(.010,.0,abs(y-.155)) + fp.smooth(.01, .003, abs(x-.50))
    accent *= fp.smooth(.75,.94,y) + fp.smooth(.4,.2,y)
    panel = .76 + .24*yoke - .25*inset - .20*fp.smooth(.145,.08,y)
    panel -= .15*fp.smooth(.54,.41,y)*fp.smooth(.015,.09,-z)
    top = np.asarray(params['base_top'], np.float32)*255
    bottom = np.asarray(params['base_bottom'], np.float32)*255
    # Keep the waist in template space so it follows height and body edits.
    upper = fp.smooth(.982, .990, y)[:, :, None]
    rgb = panel[:, :, None]*(bottom + upper*(top-bottom))
    rgb += (trim+.55*accent)[:, :, None]*[42,78,77]
    rough = .76 - .14*yoke - .24*trim + .04*inset
    # Guard UV islands before resampling to keep seams out of mip levels.
    for _ in range(4):
        coverage = cv2.blur(used.astype(np.float32),(3,3))
        edge = ~used & (coverage > 0)
        rgb[edge] = cv2.blur(rgb*used[:,:,None],(3,3))[edge]/coverage[edge,None]
        rough[edge] = cv2.blur(rough*used,(3,3))[edge]/coverage[edge]
        used |= edge
    size = 2048
    row = np.arange(size, dtype=np.float32)
    weave = np.cos(1.56*row)*np.sin(1.56*row[:,None])
    weave += .38*np.sin(1.15*row+.65*row[:,None])
    weave += .27*np.random.default_rng(71).standard_normal(weave.shape,dtype=np.float32)
    weave[cv2.resize(used.astype('u1'),(size,size),interpolation=cv2.INTER_NEAREST)==0] = 0
    rgb = cv2.resize(rgb,(size,size)) + 7*weave[:,:,None]
    rough = cv2.resize(rough,(size,size)) + .067*weave
    return fp.material('surface', [1]*3, 1., rgb, (.24*weave,rough,np.ones_like(rough)), body=True)


def create(job, soma):
    p = parameters(job.get('params', {}))
    files = ['gnm_body.npz', 'gnm_head.npz', 'gnm_openxr_head.npz']
    models.install(files)
    fp.OUT.mkdir()
    models.progress('GNM Body   Fitting skeleton and proportions')
    portrait, previous, photo = {}, None, None
    with np.load(models.HOME/files[0]) as g, np.load(models.HOME/files[1]) as h, np.load(models.HOME/files[2]) as xr:
        if not np.array_equal(h['triangles'], xr['triangles']):
            raise ValueError('Incompatible OpenXR topology')
        ids = head_indices(g, h)
        groups = {k: v > .5 for k, v in zip(h['vertex_group_names'], h['vertex_groups'])}
        surfaces = fp.portrait_parts(groups, h['triangles'], h['triangle_uvs'])
        (skin, uv), (enamel, euv), (gum, guv), (eye, _) = surfaces
        v, j, weights, scale = shape(g, p)
        if job.get('portrait') or job.get('previous_body'):
            points, eyes, recipe, previous, photo = fitted_head(job, h, groups, surfaces)
            portrait['gnm_portrait'] = recipe
            attach(v, j, ids, scale, points, eyes, h)
        controls, delta, q = expressions(xr, ids, groups, v, j, scale)
        center = j[6:8].mean(0)
        local = (v[ids]-center)/scale
        if previous:
            slots = fp.previous_materials(previous.parent, previous.name)
            fp.complete_legacy_skin(slots,local,groups,skin,uv,p['skin'])
            xyz = None
        else:
            slots, xyz = fp.portrait_materials(local, groups, skin, uv, photo, p)
        shell, hair = fp.short_crop(local, skin, uv, xyz, p['hair'], groups['ears'], slots.get('basehair'))
        hair = (hair[0], hair[1]-len(ids)+len(v), *hair[2:])
        v = np.vstack([v, shell*scale+center])
        bones, parents, pos, influences = rig(g, soma, v, j, weights)
        body_groups = dict(zip(g['vertex_group_names'], g['vertex_groups'] > .5))
        tri = g['triangles']
        keep = body_groups['skin'][tri].all(1) & ~body_groups['head'][tri].all(1)
        hands = (body_groups['left_hand'] | body_groups['right_hand'])[tri].all(1) & keep
        torso, tuv = tri[keep & ~hands], g['triangle_uvs'][keep & ~hands]
        hand, huv = tri[hands], g['triangle_uvs'][hands]
        surface = body_material(g['template_vertex_positions'],torso,tuv,job.get('material_source'),p)
    grain = np.random.default_rng(11).standard_normal((512,512),dtype=np.float32)
    color = np.asarray(p['skin'])*244 + grain[:,:,None]*1.75
    parts = [('skin', ids[skin], uv, slots['skin']),
             ('enamel', ids[enamel], euv, slots['enamel']),
             ('gum', ids[gum], guv, slots['gum']),
             ('eye', ids[eye], .5+(q[eye, :2]+[0., .0011])/.032, slots['eye']),
             hair, ('hands', hand, huv, fp.material('hands', [1]*3, 1., color,
                                                   (.08*grain,.65+.025*grain,np.ones_like(grain)), body=True)),
             ('surface', torso, tuv, surface)]
    models.progress('GNM Body   Baking skin and OpenXR animation')
    _, sections_ids, sections, tris, normal = fp.pack_geometry(v, parts, 'body', 0.)
    ids = np.concatenate(sections_ids)
    # NMR1 only needs the facial prefix, before scalp and body.
    count = sum(map(len, sections_ids[:4]))
    face = ids[:count]
    if not np.isfinite(delta).all() or not np.isfinite(influences['w']).all():
        raise ValueError('Invalid GNM Body rig')
    with (fp.OUT/'body.nanemorph').open('wb') as f:
        f.write(struct.pack('<4sIII', b'NMR1', count, len(controls), len(bones)))
        for displacement in delta:
            deformed = v.copy()
            deformed[:len(displacement)] += displacement
            dn = fp.normals(deformed, tris)[face] - normal[face]
            np.column_stack((displacement[face], dn)).astype('<f2').tofile(f)
    with (fp.OUT/'body.naneskin').open('wb') as f:
        f.write(struct.pack('<8sIIIiII', b'VCRSKIN', 1, len(bones)+len(controls), len(ids), 0, 0, 0))
        for i, key in enumerate(bones + ['morph:'+n for n in controls]):
            name = key.encode('ascii')
            parent = parents[i] if i < len(parents) else -1
            point = pos[i] if i < len(pos) else np.zeros(3)
            offset = point-pos[parent] if parent >= 0 else point
            f.write(struct.pack('<I', len(name))+name)
            f.write(struct.pack('<i10f', parent, *offset, 0,0,0,1, 1,1,1))
            inv = np.eye(4, dtype='<f4')
            inv[3, :3] = -point
            inv.tofile(f)
        influences[ids].tofile(f)
    fp.metadata('body', 'asset', mesh='body.nanemesh', skeleton='body.naneskin', morphs='body.nanemorph',
                generate_lods=False, source_format='nanechar', detail_aa='coverage', gnm_body=p, gnm_finish=1,
                attribution='GNM v4.0 Body preview adapted to SOMA-30. '+fp.CREDIT,
                geometry=dict(vertex_count=len(ids), index_count=tris.size, index_type='uint32', primitive='triangles',
                              vertex_stride=48, vertex_layout=dict(position='float3', normal='float3',
                                                                  texcoord0='float2', tangent='float4')),
                submeshes=sections, materials=[s['material'] for s in sections], **portrait)
    return {}
