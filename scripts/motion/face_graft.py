"""Fit a Studio GNM portrait onto a cooked humanoid without retargeting the rig."""
import json
from pathlib import Path
import re
import shutil
import struct

import cv2
import numpy as np

from face_models import progress
from face_files import child, dependencies, document, pixels, check_destinations
from face_portrait import ORIGIN, atlas, smooth, unit

SKIN = np.dtype([('j', '<u2', 4), ('w', '<f4', 4)])
MESH = struct.Struct('<8sIIQQII')
PART = struct.Struct('<QQII')
RIG = struct.Struct('<8sIIIiII')
NECK = 1.466


def link(source, dest):
    root = source.parent
    doc = document(root, source.name, '.naneasset.json')
    if (source.name != 'head.naneasset.json' or doc.get('mesh') != 'head.nanemesh' or
            doc.get('morphs') != 'head.nanemorph' or doc.get('skeleton') != 'head.naneskin' or
            not doc.get('attribution', '').startswith('Google GNM v4.0 Head and OpenXR Head')):
        raise ValueError('Select a GNM head.naneasset.json made by Character Studio.')
    dest.mkdir()
    dependencies(root, dest, doc)
    for name in (source.name, 'head.nanemesh', 'head.naneskin', 'head.nanemorph', 'gnm_identity.json'):
        if name != 'gnm_identity.json' or (root / name).exists():
            shutil.copyfile(child(root, name, name), dest / name)


class Model:
    def __init__(self, path):
        self.root = path.parent
        self.doc = document(self.root, path.name, '.naneasset.json')
        mesh = child(self.root, self.doc['mesh'], '.nanemesh').read_bytes()
        tag, self.version, stride, n, m, count, _ = MESH.unpack_from(mesh)
        self.levels = {1: 1, 2: 4, 3: 6}.get(self.version)
        if (tag != b'VCRMESH\0' or stride != 48 or not self.levels or n > 2_000_000 or
                m > 12_000_000 or count != len(self.doc['submeshes']) or count > 512):
            raise ValueError('Expected a cooked Nane triangle mesh within Studio limits.')
        offset = MESH.size
        self.parts = []
        self.errors = []
        for part in self.doc['submeshes']:
            first, size, slot, _ = PART.unpack_from(mesh, offset)
            offset += PART.size
            if self.levels == 1:
                starts, sizes, errors = [first], [size], [0.]
            else:
                k = self.levels
                levels = struct.unpack_from(f'<{k}I{k}I{k}f', mesh, offset)
                starts, sizes, errors = levels[:k], levels[k:2*k], levels[2*k:]
                offset += k*12
            if slot != part['material_index'] or any(a+b > m or b % 3 for a, b in zip(starts, sizes)):
                raise ValueError('Invalid mesh section.')
            self.parts.append([slice(a, a+b) for a, b in zip(starts, sizes)])
            self.errors.append(errors)
        self.v = np.frombuffer(mesh, '<f4', n*12, offset).reshape(-1, 12).copy()
        self.indices = np.frombuffer(mesh, '<u4', m, offset + n*48)
        if self.indices.max() >= n or not np.isfinite(self.v).all():
            raise ValueError('Invalid vertex data.')
        skin = child(self.root, self.doc['skeleton'], '.naneskin').read_bytes()
        tag, version, bones, vertices, _, _, _ = RIG.unpack_from(skin)
        if (tag, version, vertices) != (b'VCRSKIN\0', 1, n) or not 0 < bones <= 256:
            raise ValueError('Invalid skeleton header.')
        self.records, self.names, self.joints = [], [], []
        offset = RIG.size
        for _ in range(bones):
            length, = struct.unpack_from('<I', skin, offset)
            start = offset + 4
            end = start + length
            self.names.append(skin[start:end].decode())
            inverse = np.frombuffer(skin, '<f4', 16, end+44).reshape(4, 4).T
            self.joints.append(np.linalg.inv(inverse)[:3, 3])
            self.records.append(skin[offset:end+108])
            offset = end + 108
        self.header = skin[:RIG.size]
        self.weights = np.frombuffer(skin, SKIN, n, offset)
        if offset + n*24 != len(skin):
            raise ValueError('Unsupported skin layout.')

    def tris(self, part, level=0):
        return self.indices[self.parts[part][level]].reshape(-1, 3)


def anatomy(body):
    names = [re.sub('[^a-z0-9]', '', n.lower().split(':')[-1]) for n in body.names]
    if 'head' not in names or not any(n.startswith('neck') for n in names):
        raise ValueError('Head replacement needs a humanoid with Head and Neck joints.')
    skull = names.index('head')
    neck = max((i for i, n in enumerate(names) if n.startswith('neck')), key=lambda i: body.joints[i][1])
    pivot = body.joints[skull]
    eyes = [i for i, n in enumerate(names) if n in ('lefteye', 'righteye', 'eyel', 'eyer')]
    height = np.ptp(body.v[:, 1])
    scale = height / 1.80
    center = pivot + np.array([0, .126, .077])*scale
    if len(eyes) == 2:
        a, b = (body.joints[i] for i in eyes)
        if .045*scale < abs(a[0]-b[0]) < .085*scale and .075*scale < a[1]-pivot[1] < .17*scale:
            center = (a+b)*.5
            scale = np.clip(abs(a[0]-b[0])/.064, .93*scale, 1.07*scale)
    if not .3 < scale < 2 or center[2] <= pivot[2]:
        raise ValueError('Use an upright Y-up humanoid in metres facing +Z.')
    # Choose the skin section spanning the throat and skull. A high collar can also
    # be weighted to Head. Only remove separate sections located on the skull.
    cut = center[1] - .134*scale
    p = body.v[:, :3]
    axis = np.linalg.norm((p-pivot)[:, ::2], axis=1)
    above = (p[:, 1] > cut) & (axis < .19*scale)
    crown = (p[:, 1] > center[1] - .04*scale) & above
    weights = (body.weights['w'] * (body.weights['j'] == skull)).sum(1)
    scores, remove = {}, set()
    for k, part in enumerate(body.doc['submeshes']):
        ids = np.unique(body.tris(k))
        label = (part['name'] + ' ' + part['material']).lower()
        if re.search('cloth|jacket|parka|shirt|denim|hood|scarf|collar|coat|armor|hat_|helmet', label):
            continue
        if np.all(above[ids]) and crown[ids].any():
            remove.add(k)
        elif crown[ids].any() and (p[ids, 1] < cut).any():
            scores[k] = weights[ids[crown[ids]]].sum()
    if not scores or max(scores.values()) < 8:
        raise ValueError('Cannot isolate a continuous skinned neck. The original model was kept.')
    skin = max(scores, key=scores.get)

    return skin, remove, above, cut, scale, center, skull, neck, eyes, axis


def fit(body, head):
    skin, remove, above, cut, scale, center, skull, neck, eyes, axis = anatomy(body)
    p = body.v[:, :3]
    points = head.v[:, :3]
    y = points[:, 1].copy()
    points[:] = center + (points - ORIGIN)*scale
    # Lower neck follows the imported neck instead of moving rigidly with the jaw.
    band = smooth(NECK, 1.502, y)
    points[:, 1] += (1-band)*(cut - center[1] - (NECK-ORIGIN[1])*scale)
    head.weights = np.zeros(len(points), SKIN)
    # Sample the original blend through the neck, including chest influences.
    # Both rims use these exact weights for every pose and every LOD.
    ids = np.unique(body.tris(skin))
    ids = ids[(axis[ids] < .105*scale) & (abs(p[ids, 1]-cut) < .006*scale)]
    total = np.bincount(body.weights['j'][ids].ravel(), body.weights['w'][ids].ravel(),
                        minlength=len(body.names))
    secondary = [i for i in np.argsort(-total) if i != skull][:3]
    influence = [skull] + secondary
    blend = total[influence]
    if not len(ids) or blend.sum() <= 0:
        influence, blend = [skull, neck], np.array([.4, .6])
    head.weights['j'][:, :len(influence)] = influence
    head.weights['w'][:, :len(influence)] = (1-band[:, None])*(blend/blend.sum())
    head.weights['w'][:, 0] += band
    if len(eyes) == 2:
        ids = np.unique(head.tris(3))
        for joint in eyes:
            same = (points[ids, 0] - center[0])*(body.joints[joint][0]-center[0]) > 0
            head.weights['j'][ids[same], 0] = joint
    return skin, remove, above, y, float(cut), scale


class Rim:
    """Clip a section and walk the actual loop, including duplicated UV edges."""
    def __init__(self, vertices, triangles, keep, height, plane):
        kept = keep[triangles].sum(1)
        self.inside = triangles[kept == 3]
        self.faces = []
        self.points = {}
        adjacency = {}
        crossing = triangles[(kept > 0) & (kept < 3)]
        if not 3 <= len(crossing) <= 8192:
            raise ValueError('Could not locate the neck cross-section.')
        for tri in crossing:
            # Start at the vertex entering the remaining part of the triangle.
            a, b, c = map(int, tri)
            while not keep[a] or keep[c]:
                a, b, c = b, c, a
            inner = [a, b] if keep[b] else [a]
            ends = []
            for i, j in ((inner[-1], c if keep[b] else b), (a, c)):
                if (height[i]-plane)*(height[j]-plane) > 0:
                    raise ValueError('The head intersects another part of this mesh.')
                t = (plane-float(height[i])) / (float(height[j])-float(height[i]))
                v = vertices[i] + t*(vertices[j]-vertices[i])
                key = tuple(v[[0, 2]])
                self.points[key] = v
                ends.append((key, v))
            start, end = ends[0][0], ends[1][0]
            if start == end:
                continue
            self.faces.append((inner, *ends))
            adjacency.setdefault(start, []).append(end)
            adjacency.setdefault(end, []).append(start)
        if not adjacency or any(len(row) != 2 for row in adjacency.values()):
            raise ValueError('Expected one closed neck loop. Check the mesh for open edges.')
        xy = np.array(list(adjacency))
        cx, cz = (xy.min(0) + xy.max(0))*.5
        # The widest vertex of a trapezius can be far behind the ear.
        # Start at the anterior midline to align the two rims without twist.
        loop = [min((q for q in adjacency if q[1] > cz), key=lambda q: abs(q[0]-cx))]
        prev = None
        while True:
            u, v = adjacency[loop[-1]]
            nxt = v if u == prev else u
            if nxt == loop[0]:
                break
            prev = loop[-1]
            loop.append(nxt)
        if len(loop) != len(adjacency):
            raise ValueError('Multiple loops cross the neck. Separate the collar and body materials.')
        xy = np.array(loop, dtype=float)
        if np.sum(xy[:, 0]*np.roll(xy[:, 1], -1) - xy[:, 1]*np.roll(xy[:, 0], -1)) < 0:
            loop[1:] = reversed(loop[1:])
        self.xy = np.array(loop + loop[:1], dtype=float)
        dist = np.r_[0., np.cumsum(np.linalg.norm(np.diff(self.xy, axis=0), axis=1))]
        self.s = dist / dist[-1]
        self.order = dict(zip(loop, self.s))

    def close(self, samples, boundary, extra, base, offset):
        # Subdivide both sides at the union of arc-length samples. Duplicate
        # attributes at UV seams, but use identical positions, normals and weights.
        ids = {t: i for i, t in enumerate(samples)}
        triangles = []
        for inner, (a, va), (b, vb) in self.faces:
            i, j = ids[self.order[a]], ids[self.order[b]]
            step = 1 if (j-i) % len(samples) < len(samples)/2 else -1
            run = (j-i)*step % len(samples)
            si, sj = samples[i], samples[j]
            if step*(sj-si) < 0:
                sj += step
            polygon = [index + offset for index in inner]
            for h in range(run+1):
                k = (i+step*h) % len(samples)
                t = (step*(samples[k]-si) % 1.)/abs(sj-si)
                v = va + t*(vb-va)
                v[:6] = boundary[k]
                polygon.append(base + len(extra))
                extra.append(v)
            triangles.extend((polygon[0], u, v) for u, v in zip(polygon[1:], polygon[2:]))
        return np.vstack((self.inside + offset, np.array(triangles, '<u4')))


def stitch(body, head):
    skin, remove, above, y, cut, scale = fit(body, head)
    n = len(head.v)
    base = n + len(body.v)
    extra, levels = [], []
    slots = [k for k in range(len(body.parts)) if k not in remove]
    top = Rim(head.v, head.tris(0), y >= NECK, y, NECK)
    for level in range(body.levels):
        lower = Rim(body.v, body.tris(skin, level), ~above, body.v[:, 1], cut)
        samples = np.union1d(top.s[:-1], lower.s[:-1])
        xz = np.column_stack([np.interp(samples, lower.s, axis) for axis in lower.xy.T])
        mid = (lower.xy.min(0) + lower.xy.max(0))*.5
        radii = np.ptp(lower.xy, axis=0)*.5
        if np.any(radii < .018*scale) or np.any(radii > .115*scale):
            raise ValueError('The neck opening is outside the supported humanoid range.')
        if not level:
            # Blend the tapered portrait into the measured cross-section.
            fraction = (1-smooth(NECK, 1.496, y))[:, None]
            delta = head.v[:, :3:2] - (top.xy.max(0) + top.xy.min(0))*.5
            angle = np.arctan2(delta[:, 1], delta[:, 0])
            rim = top.xy[:-1] - (top.xy.max(0) + top.xy.min(0))*.5
            azimuth = np.arctan2(rim[:, 1], rim[:, 0])
            target = np.column_stack([np.interp(angle, azimuth, np.interp(top.s[:-1], lower.s, a),
                                                period=2*np.pi) for a in lower.xy.T])
            head.v[:, :3:2] += fraction*(target-head.v[:, :3:2])
        normal = unit(xz-mid)
        boundary = np.column_stack([xz[:, 0], np.full(len(xz), cut), xz[:, 1], normal[:, 0],
                                    np.zeros(len(xz)), normal[:, 1]])
        body_skin = lower.close(samples, boundary, extra, base, n)
        head_skin = top.close(samples, boundary, extra, base, 0)
        levels.append([body_skin if k == skin else body.tris(k, level)+n for k in slots] +
                      [head_skin] + [head.tris(k) for k in range(1, len(head.parts))])

    seam = np.zeros(len(extra), SKIN)
    seam[:] = head.weights[np.argmin(y)]
    vertices = np.vstack((head.v, body.v, extra)).astype('<f4')
    # The seam has new normals. Interpolated UV tangents need to be projected
    # onto that plane and normalized before sampling a normal map.
    normal = vertices[base:, 3:6].astype(float)
    tangent = vertices[base:, 8:11].astype(float)
    tangent -= normal * (tangent*normal).sum(axis=1, keepdims=True)
    degenerate = np.linalg.norm(tangent, axis=1) < 1.e-8
    tangent[degenerate] = np.cross(normal[degenerate], [0., 1., 0.])
    vertices[base:, 8:11] = unit(tangent)
    vertices[base:, 11] = np.where(vertices[base:, 11] < 0., -1., 1.)
    weights = np.concatenate((head.weights, body.weights, seam))
    # Strip the discarded head. Keep the entire GNM prefix in NMR1 order.
    indices = np.concatenate([part.ravel() for level in levels for part in level])
    used = np.zeros(len(vertices), bool)
    used[:n] = True
    used[indices] = True
    remap = np.cumsum(used, dtype='<u4')-1
    parts = [(body, k) for k in slots] + [(head, k) for k in range(len(head.parts))]
    return vertices[used], weights[used], remap[indices], levels, parts, y, scale, skin, cut


def neck_color(body, skin, cut):
    """Estimate the local albedo from the imported skin, without changing its texture."""
    mat = document(body.root, body.doc['submeshes'][skin]['material'], '.nanematerial.json')
    texture = mat.get('textures', {}).get('base_color')
    if not texture:
        return None
    doc = document(body.root, texture, '.nanetexture.json')
    source = doc['source']
    ids = np.unique(body.tris(skin))
    uv = body.v[ids[abs(body.v[ids, 1]-cut) < .005], 6:8]
    uv = np.clip(uv * [1, -1] + [0, 1], 0, .999999)
    if len(uv) < 4:
        return None
    if not source.lower().endswith(('.nanetex', '.png', '.jpg', '.jpeg')):
        return None
    path = child(body.root, pixels(texture, source), ('.nanetex', '.png', '.jpg', '.jpeg'))
    if path.suffix == '.nanetex':
        if doc.get('storage') != 'bc7':
            return None
        # Nane's opaque BC7 mode 6 stores two 7-bit endpoints per channel.
        # Only use those blocks for the estimate, ignoring other modes.
        blocks = []
        with path.open('rb') as f:
            magic, version, w, h = struct.unpack('<8sIII', f.read(20))
            if magic != b'VCRTEX01' or version != 1 or not 0 < max(w, h) <= 16384:
                return None
            for x, y in (uv[:1024]*[w, h]).astype(int)//4:
                f.seek(40 + 16*int(y*((w+3)//4)+x))
                bits = int.from_bytes(f.read(16), 'little')
                if bits & 127 == 64:
                    blocks.append([((bits >> (7+14*i)) & 127) + ((bits >> (14+14*i)) & 127)
                                   for i in range(3)])
        if len(blocks) < 4:
            return None
        color = np.median(blocks, axis=0)
    else:
        image = cv2.imdecode(np.fromfile(path, 'u1'), cv2.IMREAD_COLOR)
        if image is None:
            return None
        x, y = (uv*image.shape[1::-1]).astype(int).T
        color = np.median(image[y, x, ::-1], axis=0)
    return color if 30 < color.mean() < 245 else None


def match_neck(body, head, skin, cut, folder, y):
    # Tint only the combined model's atlas. The reusable portrait, identity
    # recipe and all imported material files remain byte-for-byte original.
    color = neck_color(body, skin, cut)
    if color is None:
        return
    file = folder/'portrait_skin.png'
    if not file.is_file():
        return
    pixels = cv2.imdecode(np.fromfile(file, 'u1'), cv2.IMREAD_UNCHANGED)
    if pixels is None or pixels.shape != (1024, 1024, 4):
        return
    tris = head.tris(0)
    height, used = atlas(head.v[tris, 6:8], tris, y[:, None], 1024)
    rim = used & (abs(height[:, :, 0]-NECK) < .004)
    if not rim.any():
        return
    delta = color[::-1] - np.median(pixels[rim, :3], axis=0)
    amount = smooth(1.524, 1.474, height)
    pixels[:, :, :3] = np.clip(pixels[:, :, :3] + amount*np.clip(delta, -65, 65), 0, 255)
    ok, encoded = cv2.imencode('.png', pixels)
    if not ok:
        raise ValueError('Cannot encode the matched neck texture.')
    encoded.tofile(file)


def fitted_materials(previous, body, parts):
    # A fitted character can have higher-resolution maps and body tints
    # independent of the reusable portrait. Identity edits keep their UVs.
    if not previous or Path(previous).parent.name != 'portrait':
        return None
    root = Path(previous).parent.parent
    if not (root/'studio.naneasset.json').is_file():
        return None
    prior = document(root, 'studio.naneasset.json', '.naneasset.json')
    slots = prior.get('submeshes', [])
    if not prior.get('studio_gnm') or len(slots) != len(parts):
        return None
    # Body sections retain their order, followed by the five GNM v4 slots.
    for slot, (model, k) in zip(slots, parts):
        if model is body and slot['name'] != body.doc['submeshes'][k]['name']:
            return None
    # Older fitted meshes may use a separate opaque haircut with different
    # UVs. The generated scalp is a masked shell, so use its own alpha map
    # unless the fitted slot also provides a cutout material.
    hair = document(root, slots[-1]['material'], '.nanematerial.json')
    compatible = hair.get('alpha_mode') == 'mask' and hair.get('textures', {}).get('base_color')
    return root, slots, None if compatible else hair


def fitted_attachment(body, head, previous, v, weights, indices, levels, cut, scale):
    """Retain custom fitted hair and lashes, even if part of the section is animated."""
    prior = Model(Path(previous).parent.parent/'studio.naneasset.json')
    # Compare like with like. A new seed may generate a different haircut
    # even when the previous fitted model used a standard generated shell.
    old = Model(Path(previous))
    if np.array_equal(prior.tris(-1), old.tris(-1)):
        ids = np.unique(old.tris(-1))
        if np.array_equal(prior.v[ids, 6:8], old.v[ids, 6:8]):
            return None
    if (prior.records[:len(body.records)] != body.records or
            prior.names[len(body.records):] != head.names[3:] or prior.levels != body.levels):
        raise ValueError('The custom portrait attachment belongs to a different rig.')
    if not np.array_equal(old.tris(0), head.tris(0)):
        raise ValueError('The source face topology changed. Refit the custom attachment first.')
    follow = child(prior.root, prior.doc['morphs'], '.nanemorph', 96 << 20).read_bytes()
    tag, prefix, count, first = struct.unpack_from('<4sIII', follow)
    if (tag != b'NMR1' or first != len(body.records) or count != 71 or prefix > len(prior.v)
            or len(follow) != 16 + 12*prefix*count):
        raise ValueError('Invalid fitted attachment morphs.')
    original = [prior.tris(-1, level) for level in range(prior.levels)]
    ids = np.unique(np.concatenate(original))
    if len(ids) > 1_000_000 or not len(ids):
        raise ValueError('Custom attachment exceeds Studio limits.')
    # The original attachment can have different UVs and many more hair
    # vertices than the generated shell. Carry its neutral surface with
    # the change in the scalp and face, keeping every authored skin weight.
    fit(body, old)
    anchors = np.unique(old.tris(0))
    if np.array_equal(old.tris(-1), head.tris(-1)):
        anchors = np.union1d(anchors, old.tris(-1))
    anchors = anchors[old.v[anchors, 1] > cut]
    if len(anchors) < 4:
        raise ValueError('No matching anchors for the fitted attachment.')
    source = np.ascontiguousarray(old.v[anchors, :3])
    delta = head.v[anchors, :3]-source
    tree = cv2.flann_Index(source, dict(algorithm=1, trees=1))
    hair = prior.v[ids].copy()
    for start in range(0, len(hair), 16384):
        p = hair[start:start+16384, :3]
        rows, dist2 = tree.knnSearch(np.ascontiguousarray(p), 4, params=dict(checks=-1))
        if (rows < 0).any() or (rows >= len(anchors)).any():
            raise ValueError('Missing attachment anchor.')
        w = 1/(dist2+(.002*scale)**2)
        w /= w.sum(1, keepdims=True)
        p += np.einsum('ij,ijk->ik', w, delta[rows])
    # Rebuild the NMR1 prefix from the actually referenced face and
    # attachment vertices. UV duplicates and animated lashes stay separate.
    n = len(head.v)
    morph_ids = ids[ids < prefix]
    missing = np.iinfo(np.uint32).max
    visible = np.zeros(len(v), bool)
    splits = []
    offset = 0
    for level in levels:
        count = sum(t.size for t in level[:-1])
        splits.append(indices[offset:offset+count])
        visible[splits[-1]] = True
        offset += count + level[-1].size
    face = np.flatnonzero(visible[:n])
    torso = np.flatnonzero(visible[n:])+n
    remap = np.full(len(v), missing, '<u4')
    remap[face] = np.arange(len(face))
    remap[torso] = np.arange(len(torso))+len(face)+len(morph_ids)
    attach = np.full(len(prior.v), missing, '<u4')
    attach[ids] = np.arange(len(ids))+len(face)
    attach[ids[len(morph_ids):]] += len(torso)
    if len(face)+len(ids)+len(torso) > 2_000_000 or (len(face)+len(morph_ids))*71*12+16 > 96 << 20:
        raise ValueError('Combined fitted portrait exceeds Studio limits.')
    output = []
    for level, surface, extra in zip(levels, splits, original):
        level[-1] = attach[extra]
        output.extend((remap[surface], level[-1].ravel()))
    def combine(base, added):
        return np.concatenate([base[face], added[:len(morph_ids)], base[torso], added[len(morph_ids):]])
    extra_deltas = np.frombuffer(follow, '<f2', offset=16).reshape(71, prefix, 6)[:, morph_ids]
    return combine(v, hair), combine(weights, prior.weights[ids]), np.concatenate(output), face, extra_deltas


def graft(body, folder, previous=None):
    progress('Fitting the neck to the imported bind pose')
    head = Model(folder/'portrait/head.naneasset.json')
    if body.doc.get('morphs') or body.doc.get('lods') or body.doc.get('impostors'):
        raise ValueError('Choose the original body without existing morphs or external LODs.')
    if (len(body.names)+71 > 256 or len(head.names) != 74 or
            any(not name.startswith('morph:') for name in head.names[3:]) or
            [p['name'] for p in head.doc['submeshes']] != ['skin', 'enamel', 'gum', 'eye', 'basehair']):
        raise ValueError('GNM requires a Studio v4 portrait and 71 free control slots.')
    v, weights, indices, levels, parts, y, scale, skin, cut = stitch(body, head)
    fitted = fitted_materials(previous, body, parts)
    morph_ids, attachment = np.arange(len(y)), None
    if fitted:
        custom = fitted_attachment(body, head, previous, v, weights, indices, levels, cut, scale)
        if custom is not None:
            v, weights, indices, morph_ids, attachment = custom
            fitted = fitted[0], fitted[1], None
    doc = body.doc.copy()
    # Publication owns the link. A bind can carry a prior revision or
    # a private pending transfer that must not leak into the game file.
    doc.pop('studio_transfer', None)
    doc.update(mesh='body.nanemesh', skeleton='game.naneskin', materials=[], submeshes=[],
               attribution=(doc.get('attribution', '') + ' ' + head.doc['attribution']).strip(), generate_lods=False)
    doc['geometry'].update(vertex_count=len(v), index_count=len(indices))
    progress('Keeping the original rig, materials and animation files')
    check_destinations(folder, [doc['mesh'], 'game.naneskin', 'studio.naneskin', 'face.nanemorph',
                                'game.naneasset.json', 'studio.naneasset.json'])
    with (folder/doc['mesh']).open('xb') as f:
        f.write(MESH.pack(b'VCRMESH', body.version, 48, len(v), len(indices), len(parts), 0))
        sizes = np.array([[part.size for part in level] for level in levels])
        starts = (np.cumsum(sizes).reshape(sizes.shape)-sizes)
        for slot, (model, k) in enumerate(parts):
            section = model.doc['submeshes'][k].copy()
            if fitted:
                _, slots, replace_hair = fitted
                section['name'] = slots[slot]['name']
                if slot != len(slots)-1 or replace_hair is None:
                    section['material'] = slots[slot]['material']
            name = section['material']
            if name not in doc['materials']:
                doc['materials'].append(name)
            index = doc['materials'].index(name)
            section.update(material_index=index, first_index=int(starts[0, slot]),
                           index_count=int(sizes[0, slot]))
            doc['submeshes'].append(section)
            f.write(PART.pack(starts[0, slot], sizes[0, slot], index, 0))
            if body.levels > 1:
                count = body.levels
                errors = model.errors[k] if model is body else [0.]*count
                f.write(struct.pack(f'<{count}I{count}I{count}f', *starts[:, slot], *sizes[:, slot], *errors))
        v.tofile(f)
        indices.tofile(f)
    if fitted:
        source, slots, previous_hair = fitted
        reuse = slots if previous_hair is None else slots[:-1]
        dependencies(source, folder, dict(materials=[s['material'] for s in reuse]))
        if previous_hair is not None:
            dependencies(head.root, folder, dict(materials=[doc['submeshes'][-1]['material']]))
            # Preserve project shading properties on the compatible hair mask.
            hair = doc['submeshes'][-1]['material']
            replacement = document(folder, hair, '.nanematerial.json')
            for key in ('surface_layer', 'double_sided'):
                if key in previous_hair:
                    replacement[key] = previous_hair[key]
            (folder/hair).write_text(json.dumps(replacement, indent=2), encoding='utf8')
        dependencies(body.root, folder, dict(materials=[], animations=doc.get('animations', [])))
    else:
        dependencies(body.root, folder, dict(
            materials=[body.doc['submeshes'][k]['material'] for model, k in parts if model is body],
            animations=doc.get('animations', [])))
        dependencies(head.root, folder, head.doc)
        match_neck(body, head, skin, cut, folder, y)
    # The game uses the exact original palette size for auxiliary animation
    # systems. Only Studio needs the additional non-deforming OpenXR controls.
    for name, records in [('game', body.records), ('studio', body.records + head.records[3:])]:
        header = bytearray(body.header)
        struct.pack_into('<II', header, 12, len(records), len(v))
        with (folder/(name+'.naneskin')).open('xb') as f:
            f.write(header)
            f.write(b''.join(records))
            weights.tofile(f)
    (folder/'game.naneasset.json').write_text(json.dumps(doc, indent=2), encoding='utf8')
    data = child(head.root, 'head.nanemorph', '.nanemorph').read_bytes()
    if struct.unpack_from('<4sIII', data) != (b'NMR1', len(y), 71, 3) or len(data) != 16 + 12*len(y)*71:
        raise ValueError('Invalid GNM expression data.')
    with (folder/'face.nanemorph').open('xb') as f:
        prefix = len(morph_ids)+(attachment.shape[1] if attachment is not None else 0)
        f.write(struct.pack('<4sIII', b'NMR1', prefix, 71, len(body.names)))
        fade = smooth(NECK, 1.49, y[morph_ids])[:, None]
        for i, channel in enumerate(np.frombuffer(data, '<f2', offset=16).reshape(71, len(y), 6)):
            out = channel[morph_ids].astype('<f4')*fade
            out[:, :3] *= scale
            out.astype('<f2').tofile(f)
            if attachment is not None:
                attachment[i].tofile(f)
    doc.update(skeleton='studio.naneskin', morphs='face.nanemorph', studio_gnm=True)
    (folder/'studio.naneasset.json').write_text(json.dumps(doc, indent=2), encoding='utf8')


def build(job):
    from face_portrait import create
    folder = Path('graft')
    folder.mkdir()
    body = Model(Path(job['body']))
    skin, _, _, cut, *_ = anatomy(body)
    if job.get('link'):
        link(Path(job['link']), folder/'portrait')
    else:
        if not job.get('previous'):
            color = neck_color(body, skin, cut)
            if color is not None:
                job['skin'] = np.clip(color/250., 0, 1).tolist()
        create(job)
        Path('portrait').rename(folder/'portrait')
    graft(body, folder, job.get('previous'))
    return {}
