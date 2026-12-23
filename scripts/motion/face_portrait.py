"""Bake a neutral GNM v4 identity and matching OpenXR targets for the Studio neck join."""
import json
import os
from pathlib import Path
import struct

os.environ['OPENCV_IO_MAX_IMAGE_PIXELS'] = '48000000'
import cv2
import numpy as np
from face_fit import FaceDetector, camera, face_crop
from face_models import predictor, progress, verified
import face_identity
from face_files import check_destinations, child, dependencies, document

OUT = Path('portrait')
ORIGIN = np.array([0, 1.6135, .070])
CREDIT = ('Google GNM v4.0 Head and OpenXR Head, Copyright 2026 Google LLC. '
          'Neutral identity fitted and transformed into Nane space, UV and NMR1 data repacked for Studio.')


def photo(path, seconds):
    from face_video import EXTENSIONS, read_portrait_frame
    detector = FaceDetector()
    if path.suffix.lower() in EXTENSIONS:
        image, located = read_portrait_frame(path, seconds, detector)
    else:
        if path.suffix.lower() not in ('.png', '.jpg', '.jpeg', '.webp', '.bmp') or not path.is_file():
            raise ValueError('Choose a local JPEG, PNG, WebP or BMP portrait.')
        if not 0 < path.stat().st_size <= 100 << 20:
            raise ValueError('Choose a nonempty portrait under 100 MiB.')
        image = cv2.imdecode(np.fromfile(path, np.uint8), cv2.IMREAD_COLOR)
        if image is None:
            raise ValueError('Cannot decode this portrait.')
        located = detector.locate(image)
    if located is None:
        raise ValueError(detector.problem + '. Select a single frontal portrait.')
    box, pixels, variance, to_image = located
    progress('GMR   Fitting the neutral identity')
    metadata, run = predictor('gmr')
    crop, _ = face_crop(image, box, metadata)
    coefficients = run(color_image=crop[None])['identity.coefficients'][0]
    if coefficients.shape != (253,) or not np.isfinite(coefficients).all():
        raise ValueError('Unexpected GMR identity prediction.')
    # GMR's expression, pose and camera parameters belong to the photograph, not the bind pose.
    return coefficients, (image, detector.indices, pixels, variance, to_image)


def project(points, groups, source, triangles):
    image, ids, target, var, crop = source
    skin = groups['skin'][ids]
    keep = ids[skin]
    mat, center = camera(points[keep], target[skin], 1 / (4 + var[skin]))
    if np.cross(mat[:, 1], mat[:, 0])[2] < .76 * np.linalg.norm(mat[:, 0])**2:
        raise ValueError('Use a frontal portrait with both eyes visible.')
    # Refine colour lookup only. Smooth out sparse landmark residuals along mesh
    # edges, never from one side of the mouth or eye opening to the other.
    uv = points @ mat + center
    confidence = np.zeros(len(points))
    confidence[keep] = 30 / (2 + var[skin])
    correction = np.zeros_like(uv)
    correction[keep] = np.clip(target[skin] - uv[keep], -20, 20)
    a, b = triangles.ravel(), np.roll(triangles, 1, axis=1).ravel()
    degree = np.maximum(1, np.bincount(a, minlength=len(points)))
    bias = correction * confidence[:, None]
    for _ in range(36):
        mean = np.column_stack([np.bincount(a, weights=v[b], minlength=len(points)) / degree
                                for v in correction.T])
        correction = (mean + bias) / (1.005 + confidence[:, None])
    return image, (uv + correction) @ crop[:, :2].T + crop[:, 2]


def unit(a):
    return a / np.maximum(1.e-14, np.linalg.norm(a, axis=-1, keepdims=True))


def normals(position, triangles):
    a, b, c = position[triangles].transpose(1, 0, 2)
    area = np.cross(b - a, c - a)
    return unit(accumulate(area, triangles, len(position)))


def accumulate(data, triangles, size):
    return np.column_stack([sum(np.bincount(i, weights=component, minlength=size) for i in triangles.T)
                            for component in data.T])


def smooth(lo, hi, x):
    t = np.clip((x - lo) / (hi - lo), 0., 1.)
    return t*t*(3 - 2*t)


def atlas(uvs, triangles, attributes, size):
    """Rasterize GNM's separate UV corners with interpolated vertex attributes."""
    coords = (uvs * [1, -1] + [0, 1]) * size - .5
    owner = np.full((size, size), -1, np.int32)
    for i, tri in enumerate(np.rint(coords).astype(np.int32)):
        cv2.fillConvexPoly(owner, tri, i)
    y, x = np.where(owner >= 0)
    result = np.zeros((size, size, attributes.shape[1]), np.float32)
    for start in range(0, len(x), 65536):
        sx, sy = x[start:start+65536], y[start:start+65536]
        faces = owner[sy, sx]
        a, b, c = coords[faces].transpose(1, 0, 2)
        e, f = b - a, c - a
        d = np.column_stack((sx, sy)) - a
        det = e[:, 0]*f[:, 1] - e[:, 1]*f[:, 0]
        det[abs(det) < 1.e-8] = 1
        u = (d[:, 0]*f[:, 1] - d[:, 1]*f[:, 0]) / det
        v = (d[:, 1]*e[:, 0] - d[:, 0]*e[:, 1]) / det
        weights = np.maximum(0., np.column_stack((1 - u - v, u, v)))
        weights /= weights.sum(axis=1, keepdims=True)
        result[sy, sx] = np.einsum('ij,ijk->ik', weights, attributes[triangles[faces]])
    return result, owner >= 0


def skin_map(points, groups, triangles, uvs, source, skin_color):
    lip = groups['upper_lip'] | groups['lower_lip']
    cavity = groups['mouth_sock'] | (~groups['skin_exterior'] & ~groups['eye_sockets'] &
                                    (points[:, 1] > -.056) & (points[:, 1] < -.025))
    data = np.column_stack((points * 1000, lip, cavity, groups['eye_sockets']))
    if source:
        image, projected = project(points, groups, source, triangles)
        data = np.column_stack((data, projected))
    attr, used = atlas(uvs, triangles, data, 1536)
    x, y, z, lips, deep, sockets = attr[:, :, :6].transpose(2, 0, 1)
    ax = abs(x)
    rng = np.random.default_rng(9283)
    noise = rng.standard_normal(x.shape, dtype=np.float32)
    def grain(size):
        return cv2.resize(rng.standard_normal((size,size), dtype=np.float32), x.shape, interpolation=cv2.INTER_CUBIC)
    # Pigmentation at three scales, finer around the nose and cheeks.
    pigment = .65*grain(64) + .30*grain(190) + .18*grain(530)
    def spot(cx, cy, rx, ry):
        return np.exp(-((ax-cx)/rx)**2 - ((y-cy)/ry)**2) * smooth(-15, 8, z)
    rgb = np.broadcast_to(skin_color, (*x.shape, 3)).astype(np.float32) * 246
    rgb += pigment[:, :, None] * [3.4, 2.6, 2.4]
    rgb += spot(42, -25, 22, 22)[:, :, None] * [7, -7, -4]
    rgb += spot(30, 0, 23, 14)[:, :, None] * [-15, -22, -19]
    rgb += spot(0, -32, 12, 12)[:, :, None] * [3, -8, -5]
    rgb *= (1 - .07*spot(20, -80, 40, 30))[:, :, None]
    lips = cv2.GaussianBlur(lips, (0,0), 1.5)
    rgb *= 1 - lips[:, :, None] * [.085, .34, .23]
    cheek = spot(38, -21, 30, 19)
    freckles = np.maximum(0., grain(700)-1.45) * cheek
    rgb -= freckles[:, :, None] * [20, 26, 21]
    rgb += spot(69, -28, 9, 21)[:, :, None] * [6,-7,-8]
    rgb -= spot(34, -10, 15, 4)[:, :, None] * [7, 8, 4]
    rgb -= spot(0, -39, 14, 3)[:, :, None] * [16, 15, 12]
    # A soft eyebrow follows the underlying animated skin. Photographs supply
    # their own brows in the central part of the atlas.
    arc = (ax - 31) / 24
    strand = np.sin(6.3*ax - y*(2.7+1.45*arc) + .62*noise)
    brow = (smooth(1, .68, abs(arc)) * smooth(5.4, 1, abs(y - 19 + 6*arc*arc + .36*noise))
            * smooth(-2, 11, z))
    rgb *= (1 - (.60 + .16*strand)*brow)[:, :, None]
    if source:
        sx, sy = attr[:, :, 6], attr[:, :, 7]
        projected = cv2.remap(image, sx, sy, cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)[:, :, ::-1]
        weight = (smooth(-2, 20, z) * smooth(-116, -90, y) * smooth(57, 34, y)
                  * smooth(71, 52, ax) * (1 - sockets))
        # Keep the optical surfaces and oral cavity out of the albedo.
        weight *= 1 - .97*spot(31, -1, 15, 6)
        weight *= 1 - .7*spot(0, -71, 20, 4)
        patch = used & (spot(42, -25, 18, 14) > .4)
        if patch.any():
            mid = np.median(projected[patch], axis=0)
            # Reduce broad lighting gradients while retaining skin detail.
            low = cv2.resize(cv2.GaussianBlur(cv2.resize(projected, (128, 128)), (0, 0), 3.2), x.shape)
            projected = projected.astype(np.float32) - .38*(low - mid)
            projected = np.clip(projected * np.clip((np.array(skin_color)*228)/(mid+1), .65, 1.5), 0, 255)
        weight *= 1-.48*brow
        rgb += .88*weight[:, :, None] * (projected - rgb)
    # Measure from the actual lid rims in UV space so the lash line closes
    # with the eyes, also on fitted heads with asymmetric lids.
    rim = cv2.distanceTransform((sockets < .45).astype('u1'),cv2.DIST_L2,5)
    lash = smooth(4.8, .8, rim)*smooth(-3, 1, y)*smooth(-2, 6, z)
    rgb *= (1 - lash*(.59 + .08*noise))[:, :, None]
    rgb *= (1 - .20*smooth(3., .5, rim))[:, :, None]
    rgb *= (1 - .16*spot(31, 2, 18, 6))[:, :, None]
    rgb *= (1 - .9*deep - .47*sockets)[:, :, None]
    rgb += noise[:, :, None]*1.65
    # Produce a linear roughness map and a tangent normal from pore relief.
    # Only high frequencies go into the normal, so UV chart borders stay smooth.
    tzone = spot(0, -17, 17, 26) + .8*spot(0, 32, 32, 22)
    rough = .69 - .105*tzone - .18*lips + .08*brow + .016*pigment + .009*noise
    pore = cv2.GaussianBlur(noise, (0,0), .66)
    height = (.54 + .35*cheek + .23*tzone)*pore + .11*grain(420)
    height += lips*.46*np.sin(6*x+.43*y + .7*pigment)
    ao = 1 - .45*deep - .28*sockets - .15*spot(31, 1, 20, 8) - .08*brow
    # Fill texel gutters across UV seams for bilinear filtering and mip generation.
    for _ in range(5):
        value = cv2.blur(rgb * used[:, :, None], (3, 3))
        coverage = cv2.blur(used.astype(np.float32), (3, 3))
        edge = ~used & (coverage > 0)
        rgb[edge] = value[edge] / coverage[edge, None]
        used |= edge
    rgb[~used] = np.asarray(skin_color)*246
    height[~used], rough[~used], ao[~used] = 0., .69, 1.
    return rgb, attr[:, :, :3], height, rough, ao


def eye_map(color):
    # Source checkouts and installed Studio builds share the same iris atlas.
    here = Path(__file__).resolve().parent
    for base in (here.parent, here.parents[1]/'assets'):
        file = base/'character_templates/eye_stroma.png'
        if file.is_file():
            image = cv2.imdecode(np.fromfile(file, np.uint8), cv2.IMREAD_UNCHANGED)
            if image is not None and image.shape == (512,512,4):
                mask = image[:, :, 3:].astype(np.float32)/255
                tint = .29 + .99*np.asarray(color)
                result = image[:, :, 2::-1]*(1+mask*(tint-1))
                y,x = np.mgrid[-1:1:512j,-1:1:512j]
                r = np.hypot(x,y)
                result *= (1-.34*smooth(.30,.39,r)*smooth(.45,.39,r))[:,:,None]
                result *= (.82+.20*smooth(.38,-.12,y))[:,:,None]
                return result
    y, x = np.mgrid[-1:1:256j, -1:1:256j]
    r, a = np.hypot(x, y), np.arctan2(y, x)
    iris = np.asarray(color) * 160 * (1 + .14*np.sin(91*a + 5*r) + .12*np.sin(131*a + 9*r))[:, :, None]
    iris *= (1 - .58*smooth(.29, .4, r))[:, :, None]
    iris += (1 - smooth(.12, .16, r))[:, :, None] * (np.array([14, 10, 9]) - iris)
    white = ((1 - .47*smooth(.46, 1, r)) * (.9 + .1*y))[:, :, None] * [183, 176, 167]
    return iris + smooth(.39, .42, r)[:, :, None] * (white - iris)


def metadata(name, kind, **fields):
    path = OUT / (name + '.nane' + kind + '.json')
    doc = dict(schema='nane.asset', version=1, kind='model' if kind == 'asset' else kind, name=name, **fields)
    path.write_text(json.dumps(doc, indent=2), encoding='utf8')
    return path.name


def write_maps(name, texture, detail, *, explicit_usage=False):
    textures = {}
    keys = {}
    if texture is not None:
        keys['base_color'] = name + '_base_color' if explicit_usage else name
    if detail is not None:
        for usage in ('normal', 'metallic_roughness'):
            keys[usage] = name + '_' + usage
    check_destinations(OUT, (key + ext for key in keys.values() for ext in ('.png', '.nanetexture.json')))

    def write_map(usage, pixels):
        key = keys[usage]
        file = key + '.png'
        rgb = np.clip(pixels, 0, 255).astype('u1')
        code = cv2.COLOR_RGBA2BGRA if rgb.shape[2] == 4 else cv2.COLOR_RGB2BGRA
        ok, png = cv2.imencode('.png', cv2.cvtColor(rgb, code))
        if not ok:
            raise ValueError('Unable to encode portrait material')
        png.tofile(OUT / file)
        textures[usage] = metadata(key, 'texture', origin='generated', source=file,
            source_format='png', usage=usage, color_space='srgb' if usage=='base_color' else 'linear', decode='deferred',
            width=rgb.shape[1], height=rgb.shape[0])
    if texture is not None:
        write_map('base_color',texture)
    if detail is not None:
        height, roughness, ao = detail
        dy, dx = np.gradient(height)
        normal = np.dstack((-dx, dy, np.ones_like(dx)))
        normal /= np.linalg.norm(normal,axis=2,keepdims=True)
        write_map('normal',127.5*(normal+1))
        write_map('metallic_roughness',255*np.dstack((ao,roughness,np.zeros_like(ao))))
    return textures


def material(slot, color, rough, texture=None, detail=None, *, body=False):
    name = ('body_' if body else 'portrait_') + slot
    check_destinations(OUT, [name + '.nanematerial.json'])
    textures = write_maps(name, texture, detail, explicit_usage=body)
    skin = slot in ('skin','hands')
    alpha = dict(alpha_mode='mask', alpha_cutoff=.5) if slot == 'basehair' else {}
    return metadata(name, 'material', textures=textures, double_sided=False, **alpha,
                    occlusion_in_metallic_roughness=detail is not None,
                    pbr=dict(base_color=[*color, 1.], metallic=0., roughness=rough, ambient_occlusion=1.,
                             model='subsurface' if skin else 'standard', ior=1.38 if skin else 1.36,
                             subsurface_strength=.78 if skin else 0., subsurface_profile='skin' if skin else 'none'))


def portrait_materials(points, groups, skin, uv, source, colors):
    rgb, xyz, height, rough, ao = skin_map(points, groups, skin, uv, source, colors['skin'])
    slots = dict(skin=material('skin', [1]*3, 1., rgb, (.205*height, rough, ao)),
                 enamel=material('enamel', [.43, .38, .32], .37),
                 gum=material('gum', [.135, .022, .019], .42),
                 eye=material('eye', [1]*3, .255, eye_map(colors['eyes'])))
    return slots, xyz


def complete_legacy_skin(slots, points, groups, skin, uv, color):
    """Upgrade a copy of the old Studio default only. Respect authored maps."""
    if slots['skin'] != 'portrait_skin.nanematerial.json':
        return
    mat = document(OUT, slots['skin'], '.nanematerial.json')
    if (mat.get('textures') != {'base_color':'portrait_skin.nanetexture.json'} or
            mat.get('pbr', {}).get('roughness') != 178/255 or mat.get('name') != 'portrait_skin'):
        return
    _, _, height, rough, ao = skin_map(points, groups, skin, uv, None, color)
    detail = [cv2.resize(a, (1024,1024), interpolation=cv2.INTER_AREA) for a in (.205*height,rough,ao)]
    mat['textures'].update(write_maps('portrait_skin', None, detail))
    mat['pbr']['roughness'] = 1.
    mat['occlusion_in_metallic_roughness'] = True
    (OUT/slots['skin']).write_text(json.dumps(mat,indent=2),encoding='utf8')


def pack_geometry(points, parts, stem, origin):
    vertices, indices, submeshes, ids = [], [], [], []
    first = count = 0
    all_tris = np.concatenate([part[1] for part in parts])
    normal = normals(points, all_tris)
    for slot, tris, uv, mat in parts:
        # Only split vertices at material and UV seams. Average normals using
        # the original GNM vertex index in both the rest and deformed meshes.
        unique, local = np.unique(np.column_stack((tris.ravel(), uv.reshape(-1, 2))),
                                  axis=0, return_inverse=True)
        src = unique[:, 0].astype(int)
        tex = unique[:, 1:]
        local = local.reshape(-1, 3)
        p, n = points[src], normal[src]
        a, b, c = p[local].transpose(1, 0, 2)
        i, j, k = tex[local].transpose(1, 0, 2)
        e, f = j - i, k - i
        direction = ((b-a) * f[:, 1:] - (c-a) * e[:, 1:]) * np.sign(e[:, :1]*f[:, 1:] - f[:, :1]*e[:, 1:])
        tangent = accumulate(direction, local, len(src))
        tangent -= n * (tangent*n).sum(axis=1, keepdims=True)
        invalid = np.linalg.norm(tangent, axis=1) < 1.e-10
        tangent[invalid] = np.cross(n[invalid], np.eye(3)[np.argmin(abs(n[invalid]), axis=1)])
        vertices.append(np.column_stack((p + origin, n, tex, unit(tangent), np.ones(len(p)))))
        indices.append(local + count)
        ids.append(src)
        submeshes.append(dict(name=slot, first_index=first, index_count=local.size,
                              material_index=len(submeshes), material=mat))
        count += len(p)
        first += local.size
    vertices = np.concatenate(vertices).astype('<f4')
    if not np.isfinite(vertices).all():
        raise ValueError('Non-finite portrait geometry')
    with (OUT / (stem + '.nanemesh')).open('wb') as f:
        f.write(struct.pack('<8sIIQQII', b'VCRMESH', 1, 48, count, first, len(parts), 0))
        for i, part in enumerate(submeshes):
            f.write(struct.pack('<QQII', part['first_index'], part['index_count'], i, 0))
        vertices.tofile(f)
        np.concatenate(indices).astype('<u4').tofile(f)
    return vertices, ids, submeshes, all_tris, normal


def pack(points, delta, names, parts):
    vertices, groups, submeshes, all_tris, normal = pack_geometry(points, parts, 'head', ORIGIN)
    ids = np.concatenate(groups)
    count, first = len(ids), all_tris.size
    if not np.isfinite(delta).all():
        raise ValueError('Non-finite portrait morphs')
    with (OUT / 'head.nanemorph').open('wb') as f:
        f.write(struct.pack('<4sIII', b'NMR1', count, len(names), 3))
        for displacement in delta:
            dn = normals(points + displacement, all_tris) - normal
            np.column_stack((displacement[ids], dn[ids])).astype('<f2').tofile(f)
    bones = ['Root', 'Head', 'Chest'] + ['morph:' + n for n in names]
    with (OUT / 'head.naneskin').open('wb') as f:
        f.write(struct.pack('<8sIIIiII', b'VCRSKIN', 1, len(bones), count, 0, 0, 0))
        for i, bone in enumerate(bones):
            data = bone.encode('ascii')
            f.write(struct.pack('<I', len(data)) + data)
            f.write(struct.pack('<i10f', 0 if i in (1, 2) else -1, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1))
            np.eye(4, dtype='<f4').tofile(f)
        skin = np.zeros(count, dtype=[('j', '<u2', 4), ('w', '<f4', 4)])
        skin['j'][:, :2] = [1, 2]
        skin['w'][:, 0] = smooth(1.474, 1.538, vertices[:, 1])
        skin['w'][:, 1] = 1 - skin['w'][:, 0]
        skin.tofile(f)
    metadata('head', 'asset', mesh='head.nanemesh', skeleton='head.naneskin', morphs='head.nanemorph',
             generate_lods=False, source_format='nanechar', detail_aa='coverage', attribution=CREDIT,
             geometry=dict(vertex_count=count, index_count=first, index_type='uint32', primitive='triangles',
                           vertex_stride=48, vertex_layout=dict(position='float3', normal='float3',
                                                               texcoord0='float2', tangent='float4')),
             submeshes=submeshes, materials=[s['material'] for s in submeshes])


def short_crop(points, triangles, uv, atlas_positions, color, ears, hair_material=None):
    # Duplicate just the upper scalp with a small, tapered offset. It is a
    # separate material so switching to Bald also removes the entire hairline.
    def hairline(x, y, z):
        back = smooth(4, -124, z)
        temple = smooth(40, 68, abs(x)) * smooth(-105, -32, z)
        return y - 64 + 107*back + 26*temple - 3*np.sin(abs(x)*.095)**2
    if hair_material is None:
        x, y, z = atlas_positions.transpose(2, 0, 1)
        rng = np.random.default_rng(240)
        grain = rng.standard_normal(x.shape, dtype=np.float32)
        fibres = cv2.resize(rng.standard_normal((510,1152),dtype=np.float32), x.shape,
                            interpolation=cv2.INTER_CUBIC)
        strands = .72*fibres+.28*grain
        boundary = hairline(x, y, z) + .58*grain + 1.22*strands
        fade = smooth(-1.,15.,boundary)
        rgb = np.asarray(color,dtype=np.float32)*np.maximum(0, 245 + 49*strands + 27*grain)[:, :, None]
        rgb += (1-fade[:,:,None])*[41,30,22]
        margin = cv2.dilate((boundary>0).astype('u1'),np.ones((15,15),'u1'))>0
        rgb[~margin]=0
        strands[~margin]=0
        tex = np.dstack((rgb, (boundary > 0) * 255))
        hair_material = material('basehair', [1, 1, 1], 1., tex,
                                 (.14*strands, .805+.065*strands, np.ones_like(x)))
    dist = hairline(*(points.T * 1000))
    mask = (dist[triangles].max(axis=1) > -7) & (points[triangles, 1].min(axis=1) > -.09)
    mask &= ~ears[triangles].any(axis=1)
    keep, index = np.unique(triangles[mask], return_inverse=True)
    lift = (.001 + .006*smooth(-.005, .09, points[keep, 1])) * smooth(-3, 18, dist[keep])
    shell = points[keep] + normals(points, triangles)[keep] * (lift + .0006)[:, None]
    sub = ('basehair', index.reshape(-1, 3) + len(points), uv[mask], hair_material)
    return shell, sub


def portrait_parts(groups, tris, uvs):
    skin = np.all(groups['skin'][tris], axis=1)
    oral = groups['upper_teeth_and_gums'] | groups['lower_teeth_and_gums'] | groups['tongue']
    enamel = groups['teeth'][tris].sum(axis=1) >= 2
    gum = np.all(oral[tris], axis=1) & ~enamel
    eye = np.all(groups['eye_exteriors'][tris], axis=1)
    return [(tris[mask], uvs[mask]) for mask in (skin, enamel, gum, eye)]


def previous_materials(folder, filename='head.naneasset.json'):
    # Identity coefficients move vertices, but the GNM UV layout stays fixed.
    # Retain authored PBR parameters, masks, normal maps and full-size atlases.
    model = document(folder, filename, '.naneasset.json')
    slots = {part['name']: part['material'] for part in model['submeshes']
             if part['name'] not in ('surface', 'hands', 'groom', 'groom_roots')
             and not part['name'].startswith('cloth_')}
    if set(slots) != {'skin', 'eye', 'gum', 'enamel', 'basehair'}:
        raise ValueError('Expected a Studio GNM portrait with five material slots.')
    dependencies(folder, OUT, dict(materials=slots.values()))
    if model.get('studio_groom', {}).get('skin_base'):
        original = child(folder, 'groom_source_skin.png', '.png')
        skin = child(OUT, 'portrait_skin.png', '.png')
        skin.write_bytes(original.read_bytes())
        if model['studio_groom'].get('roughness_base'):
            response = child(folder, 'groom_source_roughness.png', '.png')
            child(OUT, 'portrait_skin_metallic_roughness.png', '.png').write_bytes(response.read_bytes())
        hair = child(OUT, slots['basehair'], '.nanematerial.json')
        material_data = json.loads(hair.read_bytes())
        material_data['pbr']['base_color'][3] = 1.
        hair.write_text(json.dumps(material_data, indent=2), encoding='utf-8')
    return slots


def create(job):
    OUT.mkdir()
    base, source = np.zeros(face_identity.COUNT, np.float32), None
    previous = Path(job['previous']).parent if job.get('previous') else None
    if previous is None and job.get('source'):
        progress('Finding the face and landmarks')
        base, source = photo(Path(job['source']), float(job.get('neutral_seconds', 0)))
    progress('GNM   Building anatomy and the skin atlas')
    with np.load(verified('gnm_head.npz'), allow_pickle=False) as g, \
            np.load(verified('gnm_openxr_head.npz'), allow_pickle=False) as xr:
        tris, uvs = g['triangles'], g['triangle_uvs']
        if not np.array_equal(tris, xr['triangles']):
            raise ValueError('Incompatible GNM topologies')
        groups = {k: v > .5 for k, v in zip(g['vertex_group_names'], g['vertex_groups'])}
        surfaces = portrait_parts(groups, tris, uvs)
        if previous is not None:
            base = face_identity.previous_base(previous, g, groups, surfaces, ORIGIN)
        coeff, recipe = face_identity.identity(base, job)
        (OUT / face_identity.FILENAME).write_text(json.dumps(recipe), encoding='utf8')

        def shape(part):
            return g['template_' + part + '_positions'] + np.tensordot(coeff, g[part + '_identity_basis'], axes=1)
        joints = shape('joint').astype(float)
        center = joints[2:].mean(axis=0)
        points = shape('vertex').astype(float) - center
        names = xr['expression_names'].tolist()
        delta = xr['expression_basis'].astype(float)
    # Camera-facing optical shells move about each individual fitted eye centre.
    optical = groups['eye_exteriors']
    q = points - (np.where(groups['left_eye'][:, None], joints[2], joints[3]) - center)
    points[optical, 2] -= .08 * q[optical, 2]
    gaze = np.zeros((3, len(points), 3))
    a, b, c = q[optical].T
    gaze[0, optical] = np.column_stack((c, a*0, -a))
    gaze[1, optical] = np.column_stack((a*0, c, -b))
    gaze[2, optical] = q[optical]
    delta = np.concatenate((delta, gaze))
    names += ['lookX', 'lookY', 'lookDepth']
    (skin, skin_uv), enamel, gum, (eye, _) = surfaces
    if previous is not None:
        slots = previous_materials(previous)
        atlas_positions = None
    else:
        slots, atlas_positions = portrait_materials(points, groups, skin, skin_uv,
                                                    source if job.get('photo_color', True) else None, job)
    # GNM includes a shoulder apron. Keep a single neck ring where Studio
    # cuts the mesh even on a wide or tilted fitted neck. Preserve the jaw.
    x, y, z = points.T
    radius = np.hypot(x, z + .089)
    throat = smooth(-.083, -.141, y) * (1 - smooth(-.049, -.012, z)*smooth(-.160, -.125, y))
    scale = 1 - throat * np.maximum(0, 1 - .052 / np.maximum(radius, .001))
    points[:, 0] *= scale
    points[:, 2] = (z + .089) * scale - .089
    tex = .5 + (q[eye, :2] + [0., .0011]) / .032
    parts = [('skin', skin, skin_uv, slots['skin']),
             ('enamel', *enamel, slots['enamel']),
             ('gum', *gum, slots['gum']),
             ('eye', eye, tex, slots['eye'])]
    shell, part = short_crop(points, skin, skin_uv, atlas_positions, job['hair'],
                             groups['ears'], slots.get('basehair'))
    points = np.vstack((points, shell))
    delta = np.pad(delta, ((0, 0), (0, len(shell)), (0, 0)))
    parts.append(part)
    progress('Baking OpenXR facial controls')
    pack(points, delta, names, parts)
    return {}
