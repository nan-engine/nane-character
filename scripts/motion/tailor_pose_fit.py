"""Offline adjustment of a sewn shell on an existing four-influence palette."""
import json

import cv2
import numpy as np

from face_files import child
from tailor_contacts import Surface, dot, shell_crossings
from tailor_fit import audit, frames, validate_weights, weld_map


def palettes(poses, target):
    """The keys are joint names so a reordered palette cannot swap limbs."""
    if not isinstance(poses, list) or len(poses) > 8:
        raise ValueError('Select up to eight target poses.')
    names = [name for name in target.names if not name.startswith('morph:')]
    if not names or target.names[:len(names)] != names:
        raise ValueError('Pose fitting requires a contiguous skin palette.')
    samples = []
    for item in poses:
        if (not isinstance(item, dict) or set(item) != {'label', 'skin'} or
                not isinstance(item['label'], str) or not 0 < len(item['label']) <= 256 or
                not isinstance(item['skin'], dict) or set(item['skin']) != set(names)):
            raise ValueError('Each fold pose needs a label and all target skin joints by name.')
        rows = np.asarray([item['skin'][key] for key in names])
        if (rows.shape != (len(names), 12) or rows.dtype.kind not in 'iuf' or
                not np.isfinite(rows).all() or np.max(abs(rows)) > 1.e4):
            raise ValueError('Expected 12 finite model-space skin values per joint.')
        matrix = rows.astype(float).reshape(-1, 3, 4)
        if np.min(np.linalg.det(matrix[:, :, :3])) < 1.e-8:
            raise ValueError('A fold pose has a singular or reflected joint.')
        if any(np.array_equal(matrix, old) for old in samples):
            raise ValueError('Remove duplicate fold poses.')
        samples.append(matrix)
    return samples


# Stable slot order in the Tailor recipe, shared with tailoring::names.
SECTIONS = ('cloth_upper', 'cloth_lower', 'cloth_outer', 'cloth_footwear',
            'cloth_headwear', 'cloth_gloves', 'cloth_neckwear')


def read_recipe(source):
    if source.doc.get('studio_tailoring') != 'tailoring.json':
        raise ValueError('Fold fitting requires a saved Tailor recipe.')
    recipe = json.loads(child(source.root, 'tailoring.json', '.json', 64 << 20).read_bytes())
    if not isinstance(recipe, list) or len(recipe) > len(SECTIONS):
        raise ValueError('Invalid garment list in the Tailor recipe.')
    return recipe


def formed_sections(recipe):
    return {name for slot, name in enumerate(SECTIONS)
            if any(item.get('pattern', {}).get('slot') == slot and item['pattern'].get('formed')
                   for item in recipe)}


def shell_pairing(source, part, recipe=None):
    """Match the saved triangle stream before pairing the two layers and rim copies."""
    for data in read_recipe(source) if recipe is None else recipe:
        slot = data.get('pattern', {}).get('slot')
        if slot is not None and part.name in SECTIONS and slot != SECTIONS.index(part.name):
            continue
        n, count = len(data['vertices']), len(data['triangles'])
        if not (0 < n <= 12000 and 0 < count <= 36000 and count*2 <= len(part.faces) <= count*8):
            continue
        # Section compaction can reorder the render vertices. Source IDs
        # still follow the sheet, reverse sheet and edge strips in the bake.
        top = part.faces[:count]
        bottom = part.faces[count:2*count, [0, 2, 1]]
        indices = np.asarray(data['triangles'])
        if (indices.dtype.kind not in 'iu' or not np.array_equal(indices, part.ids[top]-part.ids.min())
                or not np.array_equal(part.ids[bottom], part.ids[top]+n)):
            continue
        welded = weld_map(part)
        face = welded[top]
        outer, inverse = np.unique(face, return_inverse=True)
        other = np.empty(len(outer), int)
        other[inverse.ravel()] = welded[bottom].ravel()
        groups = np.r_[outer, other]
        if (not np.array_equal(other[inverse.ravel()].reshape(-1, 3), welded[bottom])
                or not np.array_equal(np.sort(groups), np.unique(welded))):
            break
        _, first = np.unique(welded, return_index=True)
        # One update per physical point including both sides of each seam.
        point = np.argsort(groups)[welded] % len(outer)
        return first[outer], first[other], inverse.reshape(-1, 3), point
    raise ValueError(part.name+': fold poses need the complete exported shell and its matching recipe.')


def length(x):
    return np.sqrt(dot(x, x))


def nearest_surface(points, triangles):
    """Local supporting planes. Query nearby faces, including their edge regions."""
    # A single deterministic k-d tree avoids a point-by-triangle distance matrix.
    centers = np.ascontiguousarray(triangles.mean(1), 'f')
    tree = cv2.flann_Index(centers, dict(algorithm=4))
    ids, _ = tree.knnSearch(points.astype('f'), min(12, len(centers)), params={'checks': 64})
    p = points[:, None, :]
    x, y, z = triangles[ids].transpose(2, 0, 1, 3)
    normal = np.cross(y-x, z-x)
    normal /= np.maximum(1.e-14, length(normal)[..., None])
    q = p-normal*dot(p-x, normal)[..., None]
    inside = dot(normal, normal) > .5
    closest = x
    for start, end in ((x, y), (y, z), (z, x)):
        edge = end-start
        inside &= dot(np.cross(edge, q-start), normal) >= -1.e-12
        ratio = dot(p-start, edge)/np.maximum(dot(edge, edge), 1.e-16)
        test = start+edge*np.clip(ratio, 0., 1.)[..., None]
        nearer = dot(test-p, test-p) < dot(closest-p, closest-p)
        closest = np.where(nearer[..., None], test, closest)
    q = np.where(inside[..., None], q, closest)
    return q[np.arange(len(points)), np.argmin(length(q-p), axis=1)]


def lanes(skin, pose):
    ids = np.where(skin['w'] > 0, skin['j'], 0)
    if ids.max(initial=0) >= len(pose):
        raise ValueError('A cloth influence refers to a face control or missing skin joint.')
    return pose[ids]


def obstacles(target, plan, current):
    """Include the other planned sections in their new fittings."""
    remaining = {p['name']: i for i, p in enumerate(target.doc['submeshes'])}
    parts = []
    for part, name, _, v, skin, _ in plan:
        remaining.pop(name, None)
        if part is not current:
            parts.append((part.faces, v, skin))
    count = sum(len(item[0]) for item in parts) + sum(len(target.tris(i)) for i in remaining.values())
    if count > 500000:
        raise ValueError('Use a target with at most 500,000 surrounding triangles for pose fitting.')
    for i in remaining.values():
        ids, triangles = np.unique(target.tris(i), return_inverse=True)
        if len(ids):
            parts.append((triangles.reshape(-1, 3), target.v[ids], target.weights[ids]))

    def triangles(pose):
        result = []
        for faces, v, skin in parts:
            matrix = np.einsum('ni,nijk->njk', skin['w'], lanes(skin, pose))
            p = np.einsum('nij,nj->ni', matrix[:, :, :3], v[:, :3])+matrix[:, :, 3]
            result.append(p[faces])
        return np.vstack(result) if result else None
    return triangles


def layer_frame(x, faces):
    a, b, c = x[faces].transpose(1, 0, 2)
    e, f = b-a, c-a
    return e, f, np.cross(e, f)


def skin_positions(vertices, skin, pose):
    vectors = np.c_[vertices[:, :3], np.ones(len(vertices))]
    posed = np.einsum('nijk,nk->nij', lanes(skin, pose), vectors)
    return np.einsum('ni,nij->nj', skin['w'], posed)


def hit_counts(hits, n, pairs):
    return dict(outer=int(hits[:n].sum()), lining=int(hits[n:2*n].sum()), rim=int(hits[2*n:].sum()),
                self_pairs=pairs)


def inversions(x, y, faces, valid):
    d = (x-y)[faces].mean(1)
    return [(dot(layer_frame(v, faces)[2], d) < 0.) & valid for v in (x, y)]


def measure(pair, faces, edges, rest, valid):
    x, y = pair
    i, j = edges.T
    outer, lining = inversions(x, y, faces, valid)
    report = dict(outer=int(outer.sum()), lining=int(lining.sum()))
    dist = np.maximum(length(x[j]-x[i]), length(y[j]-y[i]))
    ratio = dist / np.maximum(rest, 1.e-6)
    report.update(edge_mm=float(dist.max()*1000), peak=float(ratio.max()), p95=float(np.quantile(ratio, .95)))
    return report


def project(base, raw, movable):
    """Project onto each original simplex, then bound changes to painted weights."""
    value = np.where(base > 0., raw, -1.e6)
    ordered = np.sort(-value, axis=1)
    shift = np.min((ordered.cumsum(1)+1.)/np.arange(1, 5), axis=1)
    delta = np.maximum(0., value+shift[:, None])-base
    scale = np.minimum(1., .23/np.maximum(1.e-15, abs(delta).max(1)))
    return base+delta*(scale*movable)[:, None]


def projections(poses, base, movable):
    # Restrict all derivatives to the zero-sum tangent space of occupied
    # lanes. Account for different lever arms across the sampled poses.
    free = ((base > 0.) & movable[:, None]).astype(float)
    tangent = free[:, :, None]*np.eye(4) - (
        free[:, :, None]*free[:, None, :]/np.maximum(1., free.sum(1)[:, None, None]))
    top = poses[:, 0].transpose(1, 2, 0, 3).reshape(len(base), 4, -1)
    h = tangent @ top
    metric = np.linalg.inv((h @ h.swapaxes(1, 2))/len(poses)+.09**2*np.eye(4))
    transform = (tangent @ metric @ tangent)*.09**2
    # Smooth displacements instead of absolute positions. This preserves
    # existing wrinkles and does not change a healthy bind fitting.
    offsets = poses.mean(1)
    offsets -= np.einsum('svik,vi->svk', offsets, base)[:, :, None, :]
    field = offsets.transpose(1, 2, 0, 3).reshape(len(base), 4, -1)
    correction = transform @ field
    regularizer = .025**2*len(poses)
    inverse = np.linalg.solve(regularizer*np.eye(4)+correction @ field.swapaxes(1, 2), correction)
    return transform, field, inverse


def optimize(poses, initial, base, movable, faces, edges, rest, volume, bounds):
    """Average simultaneous constraints on weights across angles, with no new joints."""
    transform, field, inverse = projections(poses, base, movable)
    i, j = edges.T
    degree = np.maximum(1, np.bincount(edges.ravel(), minlength=len(base)))
    caps = [min(3.*np.median(rest), .95*length(x[i]-x[j]).max()) for x, _ in initial]
    upper = [np.maximum(1.e-6, np.minimum(1.52*rest+.00045, cap)) for cap in caps]

    def constrain(indices, gradient, error, strength):
        projected = np.einsum('nkij,nkj->nki', transform[indices], gradient)
        fraction = error/np.maximum(1.e-25, (projected*gradient).sum((1, 2)))
        factor = np.minimum(.024/np.sqrt(dot(projected, projected).sum(1)+1.e-25), fraction)
        np.add.at(delta, indices, (factor*strength)[:, None, None]*projected)
        np.add.at(count, indices, strength[:, None] if isinstance(strength, np.ndarray) else strength)

    w = previous = base
    for step in range(144):
        trial = w+.72*(w-previous)
        delta = np.zeros_like(w)
        count = np.zeros(len(w))
        side = step % 2
        for matrix, bound, limit, cap in zip(poses, bounds, upper, caps):
            if bound is not None:
                plane, minimum = bound
                error = minimum-dot(trial-base, plane)
                ids = np.flatnonzero(error > 0.)
                constrain(ids[:, None], plane[ids, None], error[ids], 1.3)
            pair = np.einsum('vi,pvij->pvj', trial, matrix)
            x, y = pair
            shell = pair[side]
            d = shell[j]-shell[i]
            dist = length(d)
            too_long = dist > limit
            ab = edges[too_long]
            axis = d[too_long]/dist[too_long, None]
            grad = np.einsum('ntj,ntij->nti', np.stack([axis, -axis], 1), matrix[side, ab])
            # Constrain both long spans and overshoot on short seam edges.
            penalty = np.maximum(.37, dist[too_long]/max(cap, 1.e-6))**4
            penalty += .03*np.maximum(0., dist[too_long]/np.maximum(limit[too_long], .001)-1.4)**2
            constrain(ab, grad, dist[too_long]-limit[too_long], 1.15*penalty)

            # The oriented area dotted with the through-thickness vector
            # changes sign when a layer turns inside out. Include the worst
            # corner so the mean alone cannot mask an exposed lining.
            e, f, normal = layer_frame(shell, faces)
            fibres = (x-y)[faces]
            corner = np.argmin(dot(fibres, normal[:, None, :]), axis=1)
            q = .8*fibres.mean(1)+.2*fibres[np.arange(len(faces)), corner]
            height = dot(normal, q)
            target = np.maximum(.22*volume, .15*length(normal)*length(q))
            bad = (height < target) & (volume > 0.)
            face = faces[bad]
            u, v = np.cross(f[bad], q[bad]), np.cross(q[bad], e[bad])
            grad = np.einsum('ntc,ntic->nti', np.stack([-u-v, u, v], 1), matrix[side, face])
            depth = np.einsum('nc,ntic->nti', normal[bad], matrix[0, face]-matrix[1, face])
            grad += depth*(.8/3+.2*np.eye(3)[corner[bad]])[:, :, None]
            constrain(face, grad, target[bad]-height[bad], 1.)

        displacement = np.einsum('vij,vi->vj', field, trial-base)
        laplace = np.zeros_like(displacement)
        np.add.at(laplace, i, displacement[j]-displacement[i])
        np.add.at(laplace, j, displacement[i]-displacement[j])
        delta += .18*np.einsum('vin,vn->vi', inverse, laplace/degree[:, None])
        count += .18
        move = 1.18*delta/np.maximum(.15, count[:, None])+.003*(base-trial)
        previous, w = w, project(base, trial+move, movable)
    return w


def contact_guard(skin, weights, part, vertices, layout, samples, surfaces, valid, edges, lengths):
    """Check both sides of contacts, then attenuate unsafe weight changes."""
    first, second, faces, point = layout
    weld = weld_map(part)[part.faces]
    a, b = edges.T
    rest = np.maximum(lengths, 1.e-6)

    def distances(p):
        return np.maximum(length(p[first[a]]-p[first[b]]), length(p[second[a]]-p[second[b]]))

    def counts(hits, pairs):
        return hit_counts(hits, len(faces), [len(group) for group in pairs])

    original = skin['w'].astype(float)
    delta = weights[point]-original
    # A locked point can have different weights on the two layers.
    delta[(weights == original[first]).all(1)[point]] = 0.
    homogeneous = np.c_[vertices[:, :3], np.ones(len(vertices))]
    data = []
    for pose, surface in zip(samples, surfaces):
        positions = np.einsum('nijk,nk->nij', lanes(skin, pose), homogeneous)
        start = np.einsum('ni,nij->nj', original, positions)
        dist = distances(start)
        before = np.zeros(len(part.faces), bool)
        other = np.zeros(len(surface.triangles) if surface.levels else 0, bool)
        for i, j in surface.pairs(start[part.faces]):
            before[i] = other[j] = True
        pairs = shell_crossings(start[part.faces], weld, len(faces))
        data.append((positions, before, other, pairs, inversions(start[first], start[second], faces, valid), dist.max(), (dist/rest).max()))

    scale = np.ones(len(first))
    # Reduce a conflicting change locally first. Restore it on a second failure.
    limited = np.zeros(len(first), bool)
    for _ in range(12):
        frozen = np.zeros(len(first), bool)
        reduce = np.zeros(len(first), bool)
        result = (original+scale[point, None]*delta).astype('<f4')
        changed = np.flatnonzero(np.any(result != original, axis=1)[part.faces].any(1))
        checks = []
        for surface, (positions, before, other, pairs, flips, span, peak) in zip(surfaces, data):
            current = np.einsum('ni,nij->nj', result, positions)
            after = before.copy()
            after[changed] = False
            # Neither a previously clear obstacle nor a previously clear
            # garment face may acquire a crossing in a selected pose.
            for i, j in surface.pairs(current[part.faces[changed]]):
                after[changed[i]] = True
                added = changed[i[~other[j]]]
                frozen[point[part.faces[added]]] = True
            frozen[point[part.faces[after & ~before]]] = True
            # Tapering a correction can lengthen a previously quiet edge.
            dist = distances(current)
            bad = (dist > span+.0001) | (dist/rest > peak+.005)
            frozen[a[bad]] = True
            frozen[b[bad]] = True
            if frozen.any():
                checks.append((counts(before, pairs), None))
                continue
            for old, new in zip(flips, inversions(current[first], current[second], faces, valid)):
                if new.sum() > old.sum():
                    reduce[faces[new & ~old]] = True
            trial = shell_crossings(current[part.faces], weld, len(faces))
            # A decrease in lining contacts can hide new exterior crossings.
            worse = sum(map(len, trial)) > sum(map(len, pairs))
            for k, (old, new) in enumerate(zip(pairs, trial)):
                if (k == 0 or worse) and len(new) > len(old):
                    added = np.setdiff1d(new, old, assume_unique=True)
                    lhs, rhs = np.divmod(added, len(part.faces))
                    reduce[point[part.faces[lhs]]] = True
                    reduce[point[part.faces[rhs]]] = True
            checks.append((counts(before, pairs), counts(after, trial)))
        if not frozen.any() and not reduce.any():
            return result[first], checks
        if not frozen.any():
            frozen = limited & reduce
            limited |= reduce
            near = reduce.astype(float)
            for _ in range(6):
                np.maximum.at(near, faces, .78*near[faces].max(1)[:, None])
            scale *= 1.-.35*near
        scale[frozen] = 0.
        near = scale.copy()
        for ring in range(1, 4):
            np.minimum.at(near, faces, near[faces].min(1)[:, None])
            scale = np.minimum(scale, 1.-.67**ring+near)
    return original[first], [(a, a) for a, _ in checks]


def fit_shell(source, target, part, v, skin, samples, colliders, recipe=None):
    layout = shell_pairing(source, part, recipe)
    first, second, point_faces, point = layout
    top, bottom = v[first, :3].astype(float), v[second, :3].astype(float)
    edges = np.unique(np.sort(np.vstack([point_faces[:, [0, 1]], point_faces[:, [1, 2]],
                                         point_faces[:, [2, 0]]]), axis=1), axis=0)
    rest = length(top[edges[:, 0]]-top[edges[:, 1]])
    _, _, normal = layer_frame(top, point_faces)
    fibres = (top-bottom)[point_faces]
    volume = dot(normal, fibres.mean(1))
    base = skin[first]['w'].astype(float)
    ids = np.where(base > 0., skin[first]['j'], 0)
    # A helper can drive a free hem or a grip. Also protect joints that
    # anchor multiple helper chains. Never overwrite distinct lining weights.
    helper = np.array([n not in source.names and not n.startswith('morph:') for n in target.names])
    parents = frames(target)[0]
    roots = parents[helper & (parents >= 0)]
    attachments = (np.bincount(roots, minlength=len(parents)) > 1) & (parents >= 0)
    movable = (skin[first] == skin[second]) & ((base > 0.).sum(1) > 1)
    movable &= ~((helper[ids] & (base > 0.)) | (attachments[ids] & (base > .1))).any(1)
    # A vertex with a different lane order on another seam copy can be
    # equivalent in bind. Do not edit it unless the copies agree exactly.
    different = (skin != skin[first[point]])
    movable[point[different]] = False
    poses, initial, bounds, surfaces = [], [], [], []
    for pose in samples:
        matrix = lanes(skin[first], pose)
        upper = np.einsum('nijk,nk->nij', matrix, np.c_[top, np.ones(len(top))])
        lower = np.einsum('nijk,nk->nij', matrix, np.c_[bottom, np.ones(len(bottom))])
        fixed = skin[second[~movable]]
        lower[~movable] = np.einsum('ni,nijk,nk->nj', fixed['w'], lanes(fixed, pose),
                                     np.c_[bottom[~movable], np.ones(len(fixed))])[:, None]
        layers = np.stack([upper, lower])
        centers = np.einsum('ni,pnij->pnj', base, layers)
        poses.append(layers)
        initial.append(centers)
        surface = colliders(pose)
        surfaces.append(Surface(surface))
        if surface is None:
            bounds.append(None)
        else:
            mid = centers.mean(0)
            direction = mid-nearest_surface(mid, surface)
            dist = length(direction)
            plane = np.einsum('vi,vki->vk', direction/np.maximum(1.e-9, dist[:, None]), layers.mean(0))
            # Preserve the local side of nearby surfaces. These planes are
            # conservative fitting guides, not an exact collision certificate.
            bounds.append((plane, np.minimum(.004+.21*dist, dist)-dist))

    def check(pair):
        return measure(pair, point_faces, edges, rest, volume > 0.)

    before = [check(pair) for pair in initial]
    result = skin
    after = before
    adjusted = 0
    status = 'No inverted faces in these poses.'
    if any(q['outer'] or q['lining'] for q in before):
        status = 'Kept initial weights. No safe improvement for every sampled pose.'
        if movable.any():
            weights = optimize(np.asarray(poses), initial, base, movable, point_faces, edges, rest, volume, bounds)
            weights = weights.astype('<f4')
            changed = movable & (np.max(abs(weights-base), axis=1) > 1.e-4)
            weights[~changed] = base[~changed]
            weights, contacts = contact_guard(skin, weights, part, v, layout, samples, surfaces,
                                              volume > 0., edges, rest)
            changed &= np.any(weights != base, axis=1)
            candidate = [check(np.einsum('ni,pnij->pnj', weights, p)) for p in poses]
            for a, b, (old, new) in zip(before, candidate, contacts):
                a['contacts'], b['contacts'] = old, new
            if accept(before, candidate):
                after = candidate
                result = skin.copy()
                edit = changed[point]
                result['w'][edit] = weights[point[edit]]
                adjusted = int(changed.sum())
                status = 'Fitted weights. Review contacts and intermediate frames before saving.'
    return result, dict(adjusted=adjusted, faces_per_layer=len(point_faces), status=status, poses=[
        dict(before=a, after=b) for a, b in zip(before, after)])


def accept(before, candidate):
    improved = False
    for old, new in zip(before, candidate):
        if (new['outer'] > old['outer'] or new['lining'] > old['lining'] or
                new['edge_mm'] > old['edge_mm']+.5 or new['peak'] > old['peak']+.02 or
                new['p95'] > old['p95']+.05):
            return False
        improved |= new['outer']+new['lining'] < old['outer']+old['lining']
    return improved


def report_contacts(target, initial, final, rows, samples):
    """Show the complete outfits at the two endpoints, even for a sequential fit."""
    changed = [i for i, (a, b) in enumerate(zip(initial, final)) if a is not b]
    for index, row in enumerate(rows):
        if 'fold_fit' not in row:
            continue
        part = initial[index][0]
        n = row['fold_fit']['faces_per_layer']
        weld = weld_map(part)[part.faces]
        frameset = row['fold_fit']['poses']
        for key, plan in (('before', initial), ('after', final)):
            # The contact guard already evaluated the correct neighbours
            # for the first input and the last output in the sequence.
            neighbours_changed = any((i < index if key == 'before' else i > index) for i in changed)
            if not neighbours_changed and all('contacts' in frame[key] for frame in frameset):
                continue
            _, _, _, v, skin, _ = plan[index]
            obstacles_at = obstacles(target, plan, part)
            for pose, frame in zip(samples, frameset):
                same = frame[key].get('contacts')
                points = skin_positions(v, skin, pose)
                triangles = points[part.faces]
                hits = Surface(obstacles_at(pose)).crossings(triangles)
                counts = same['self_pairs'] if same else [
                    len(group) for group in shell_crossings(triangles, weld, n)]
                frame[key] = dict(frame[key], contacts=hit_counts(hits, n, counts))


def fit_poses(source, target, plan, rows, poses):
    samples = palettes(poses, target)
    if not samples:
        return
    initial = plan.copy()
    if not any(item[0].name.startswith('cloth_') for item in plan):
        return
    recipe = read_recipe(source)
    formed = formed_sections(recipe)
    validate_weights(target.weights, target, target.doc['name'])
    for index, (item, row) in enumerate(zip(plan, rows)):
        part, name, existing, v, skin, material = item
        if not part.name.startswith('cloth_'):
            continue
        # The base transfer already fitted these to the target skeleton.
        # The fold pass must not remap eyelets or lugs onto cloth vertices.
        if part.name in formed:
            row['fold_fit_skipped'] = 'formed'
            continue
        updated, report = fit_shell(source, target, part, v, skin, samples, obstacles(target, plan, part), recipe)
        for sample, entry in zip(poses, report['poses']):
            entry['label'] = sample['label']
        row['fold_fit'] = report
        if report['adjusted']:
            row.update(audit(source, target, part, v, updated, part.name, existing.v if existing else None))
            plan[index] = part, name, existing, v, updated, material
    report_contacts(target, initial, plan, rows, samples)
