"""Offline bind-pose transfer. No project code or clip is evaluated here."""
from dataclasses import dataclass
import numpy as np
from face_graft import SKIN


def unit(v):
    norm = np.linalg.norm(v, axis=-1, keepdims=True)
    return v / np.maximum(norm, 1.e-12)


def apply(matrix, v):
    return np.einsum('nij,nj->ni', matrix, v)


def frames(m):
    parents = np.array([np.frombuffer(r, '<i4', 1, len(r)-108)[0] for r in m.records])
    local = np.array([np.frombuffer(r, '<f4', 10, len(r)-104) for r in m.records])
    inverse = np.array([np.frombuffer(r, '<f4', 16, len(r)-64).reshape(4, 4).T for r in m.records])
    if (np.any(parents < -1) or np.any(parents >= np.arange(len(parents))) or
            len(set(m.names)) != len(m.names) or not np.isfinite(local).all() or
            not np.isfinite(inverse).all() or np.any(np.abs(np.linalg.det(inverse)) < 1.e-10)):
        raise ValueError('Invalid or unordered bind hierarchy in ' + m.doc['name'])
    return parents, local, inverse.astype(float)


def parent(m, parents, i):
    return m.names[parents[i]] if parents[i] >= 0 else ''


def compare_bind(src, dst):
    a, b = frames(src), frames(dst)
    source = [n for n in src.names if not n.startswith('morph:')]
    target = [n for n in dst.names if not n.startswith('morph:')]
    rows = []
    for i, name in enumerate(src.names):
        if name not in target:
            continue
        j = dst.names.index(name)
        world = float(np.max(np.abs(a[2][i]-b[2][j])))
        local = float(np.max(np.abs(a[1][i]-b[1][j])))
        rows.append(dict(name=name, source_parent=parent(src, a[0], i), target_parent=parent(dst, b[0], j),
                         local=local, inverse_bind=world))
    return dict(source_bones=len(source), target_bones=len(target), common=len(rows),
                source_only=sorted(set(source)-set(target)), target_only=sorted(set(target)-set(source)),
                changed_parents=sum(r['source_parent'] != r['target_parent'] for r in rows),
                changed_locals=sum(r['local'] > 1.e-6 for r in rows),
                changed_inverse=sum(r['inverse_bind'] > 1.e-6 for r in rows), joints=rows)


def swing(u, v):
    """Shortest arc between segment directions, including opposing axes."""
    u, v = unit(u), unit(v)
    c = float(np.clip(u @ v, -1, 1))
    if c < -.999999:
        axis = unit(np.cross(u, np.eye(3)[np.argmin(np.abs(u))]))
        return 2*np.outer(axis, axis)-np.eye(3)
    x, y, z = np.cross(u, v)
    cross = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])
    return np.eye(3) + cross + cross @ cross / (1+c)


def validate_weights(skin, rig, name):
    w, joints = skin['w'], skin['j']
    bad = (~np.isfinite(w) | (w < 0) | ((joints >= len(rig.names)) & (w > 0))).any(1)
    bad |= np.abs(w.sum(1)-1) > 1.e-4
    if bad.any():
        raise ValueError(f'{name}: invalid weight or joint at vertex {np.flatnonzero(bad)[0]}.')


def binding(src, dst, weights, label):
    """Map a missing detail bone only up its own source chain."""
    validate_weights(weights, src, label)
    sp, _, si = frames(src)
    dp, _, di = frames(dst)
    index = {n: k for k, n in enumerate(dst.names) if not n.startswith('morph:')}
    remap, replaced = np.zeros(len(sp), dtype=int), {}
    used = np.unique(weights['j'][weights['w'] > 0])
    for k in used:
        j = int(k)
        while j >= 0 and src.names[j] not in index:
            j = sp[j]
        if j < 0 or (j != k and sp[j] < 0):
            raise ValueError(f'{label}: no target chain for {src.names[k]}.')
        if j != k:
            replaced[src.names[k]] = src.names[j]
        remap[k] = index[src.names[j]]
        # Inserting or removing helper joints is safe. Reparenting an
        # influence under another branch can route a sleeve to the other arm.
        p = sp[j]
        while p >= 0 and src.names[p] not in index:
            p = sp[p]
        t = dp[remap[k]]
        while t >= 0 and dst.names[t] not in src.names:
            t = dp[t]
        if (src.names[p] if p >= 0 else '') != (dst.names[t] if t >= 0 else ''):
            raise ValueError(f'{label}: different parent chains at {src.names[j]}.')
    transforms = np.zeros((len(sp), 3, 4))
    s, d = np.linalg.inv(si), np.linalg.inv(di)
    for k in used:
        j = int(k)
        while src.names[j] not in index:
            j = sp[j]
        t = remap[k]
        linear = d[t, :3, :3] @ si[j, :3, :3]
        children = [int(c) for c in np.flatnonzero(sp == j) if src.names[c] in index]
        # Axes in an identity-rotation bind may be encoded entirely in
        # child translations. Align in the frame of each bone before mixing.
        other = children[0] if len(children) == 1 else int(sp[j]) if not children else -1
        if other >= 0 and src.names[other] in index:
            v = linear @ (s[other, :3, 3]-s[j, :3, 3])
            w = d[index[src.names[other]], :3, 3]-d[t, :3, 3]
            a, b = np.linalg.norm(v), np.linalg.norm(w)
            if min(a, b) > 1.e-5:
                stretch = np.clip(b/a, .5, 2.)
                linear = swing(v, w) @ (np.eye(3)+(stretch-1)*np.outer(unit(v), unit(v))) @ linear
        transforms[k, :, :3] = linear
        transforms[k, :, 3] = d[t, :3, 3]-linear @ s[j, :3, 3]
    ids = np.where(weights['w'] > 0, weights['j'], 0)
    affine = np.einsum('ni,nijk->njk', weights['w'], transforms[ids])
    out = np.zeros(len(ids), SKIN)
    out['j'] = remap[ids]
    out['w'] = weights['w']
    for k in range(4):
        for j in range(k):
            shared = out['j'][:, j] == out['j'][:, k]
            out['w'][shared, j] += out['w'][shared, k]
            out['w'][shared, k] = 0
    out['w'] /= out['w'].sum(1, keepdims=True)
    out['j'][out['w'] == 0] = 0
    return affine, out, replaced


@dataclass
class Section:
    name: str
    part: int
    ids: np.ndarray
    faces: np.ndarray
    v: np.ndarray
    skin: np.ndarray


def section(model, i, triangles=None):
    """Use triangle traversal, so an index compaction can renumber the vertices."""
    if triangles is None:
        triangles = model.tris(i)
    ids, starts, inverse = np.unique(triangles, return_index=True, return_inverse=True)
    order = np.argsort(starts)
    ids = ids[order]
    triangles = np.argsort(order)[inverse.ravel()].reshape(-1, 3)
    name = model.doc['submeshes'][i]['name']
    if not len(ids):
        raise ValueError('Empty garment section: ' + name)
    return Section(name, i, ids, triangles, model.v[ids], model.weights[ids])


def same_cut(a, b):
    return len(a.ids) == len(b.ids) and np.array_equal(a.faces, b.faces)


def compatible(a, b):
    return same_cut(a, b) and np.allclose(a.v[:, 6:8], b.v[:, 6:8], rtol=0, atol=1.e-5)


def rotate_attributes(v, linear, old=None, fitted=None):
    """Transport the tangent frame and preserve custom shading on a calibrated target."""
    normal = v[:, 3:6].astype(float)
    tangent = v[:, 8:11].astype(float)
    if old is not None:
        normal -= old[:, 3:6]
        tangent -= old[:, 8:11]
    # Polar part of the local fit is bounded even at a tightly folded hem.
    left, _, right = np.linalg.svd(linear)
    left[:, :, -1] *= np.sign(np.linalg.det(left @ right))[:, None]
    rotation = left @ right
    normal = apply(rotation, normal)
    tangent = apply(rotation, tangent)
    if fitted is not None:
        normal += fitted[:, 3:6]
        tangent += fitted[:, 8:11]
    normal = unit(normal)
    tangent = unit(tangent - (normal*tangent).sum(axis=1, keepdims=True)*normal)
    v[:, 3:6], v[:, 8:11] = normal, tangent


def weld_map(section):
    # UV boundaries and rim corners address distinct render vertices.
    # Use a single differential for all copies of one physical point.
    return np.unique(section.v[:, :3], axis=0, return_inverse=True)[1].ravel()


def differential(reference, target, prior):
    """Fit a local affine differential on the sewn one-ring.
    The skeletal prior supplies the missing direction on flat panels.
    """
    a, b = reference.v[:, :3].astype(float), target.v[:, :3].astype(float)
    roots = weld_map(reference)
    edges = np.concatenate([reference.faces[:, [0, 1]], reference.faces[:, [1, 2]],
                            reference.faces[:, [2, 0]]])
    i, j = np.concatenate([edges, edges[:, ::-1]]).T
    u, v = a[j]-a[i], b[j]-b[i]
    n = int(roots.max())+1
    weight = 1/np.maximum((u*u).sum(1), .002**2)
    cov = np.zeros((n, 3, 3))
    cross = np.zeros_like(cov)
    np.add.at(cov, roots[i], np.einsum('ni,nj,n->nij', u, u, weight))
    np.add.at(cross, roots[i], np.einsum('ni,nj,n->nij', v, u, weight))
    anchor = np.zeros_like(cov)
    np.add.at(anchor, roots, prior)
    anchor /= np.bincount(roots)[:, None, None]
    fit = (cross+.5*anchor) @ np.linalg.inv(cov+.5*np.eye(3))
    left, values, right = np.linalg.svd(fit)
    return ((left*np.clip(values[:, None, :], .25, 2.)) @ right)[roots]

def audit(src, dst, s, v, skin, label, old=None):
    validate_weights(skin, dst, label)
    if not np.isfinite(v).all():
        raise ValueError(f'{label}: non-finite fitted vertices.')
    roots = weld_map(s)
    _, first = np.unique(roots, return_index=True)
    seam = first[roots]
    points = v[:, :3].astype(float)
    gap = np.linalg.norm(points-points[seam], axis=1)
    # Comparing individual influences (including reordered channels) avoids
    # accepting a seam that opens only when animated.
    diff = np.zeros(len(roots))
    for k in range(4):
        test = skin['j'][:, k, None]
        a = (skin['w']*(skin['j'] == test)).sum(1)
        b = (skin['w'][seam]*(skin['j'][seam] == test)).sum(1)
        diff = np.maximum(diff, np.abs(a-b))
    if gap.max() > 1.e-5 or diff.max() > 1.e-4:
        raise ValueError(f'{label}: split seam at {int(np.argmax(gap+diff))} '
                         f'({gap.max()*1000:.3f} mm, weight error {diff.max():.4f}).')
    i, j = np.vstack([s.faces[:, [0, 1]], s.faces[:, [1, 2]], s.faces[:, [2, 0]]]).T
    length = np.linalg.norm(points[j]-points[i], axis=1)
    rest = np.linalg.norm(s.v[j, :3]-s.v[i, :3], axis=1)
    limit = np.maximum(.05, 3*rest)
    if old is not None:
        limit = np.maximum(limit, 1.5*np.linalg.norm(old[j, :3]-old[i, :3], axis=1))
    bad = length > limit
    if bad.any():
        k = int(np.argmax(length-limit))
        raise ValueError(f'{label}: stretched edge {i[k]} to {j[k]} '
                         f'({rest[k]*1000:.1f} to {length[k]*1000:.1f} mm).')
    # A loose cuff may cross X=0. Classify its limb by weighted joint
    # anchors, then measure line crossings separately from a side swap.
    def side(m, weights):
        x = np.asarray(m.joints)[:, 0] - m.joints[0][0]
        return (x[np.where(weights['w'] > 0, weights['j'], 0)]*weights['w']).sum(1)
    a, b = side(src, s.skin), side(dst, skin)
    threshold = .025 * max(.5, np.ptp(points[:, 1]))
    flip = (a*b < 0) & (np.minimum(abs(a), abs(b)) > threshold)
    if flip.any():
        raise ValueError(f'{label}: joint influence switched sides at vertex {np.flatnonzero(flip)[0]}.')
    old_sign = s.v[:, 0]-src.joints[0][0]
    new_sign = points[:, 0]-dst.joints[0][0]
    return dict(vertices=len(v), triangles=len(s.faces), seam_mm=float(gap.max()*1000),
                max_weight_delta=float(diff.max()), longest_edge_mm=float(length.max()*1000),
                center_crossings=int(((old_sign*new_sign < 0) & (abs(new_sign) > 1.e-5)).sum()),
                side_swaps=int(flip.sum()))


def fit(src, dst, s, baseline=None, calibrated=None, keep_weights=True):
    affine, mapped, aliases = binding(src, dst, s.skin, s.name)
    v = s.v.copy()
    if calibrated is not None:
        if baseline is None or not compatible(baseline, calibrated):
            raise ValueError(f'{s.name}: reference indices or UVs do not match the target cut.')
        if not same_cut(s, baseline):
            raise ValueError(f'{s.name}: topology changed. Fit to target bones or select a compatible reference.')
        skin = calibrated.skin if keep_weights else mapped
        if np.array_equal(s.v, baseline.v):
            v[:] = calibrated.v
        else:
            linear = differential(baseline, calibrated, affine[:, :, :3])
            v[:, :3] = calibrated.v[:, :3]+apply(linear, s.v[:, :3]-baseline.v[:, :3])
            rotate_attributes(v, linear, baseline.v, calibrated.v)
    else:
        skin = mapped
        v[:, :3] = apply(affine[:, :, :3], s.v[:, :3])+affine[:, :, 3]
        rotate_attributes(v, affine[:, :, :3])
    check = audit(src, dst, s, v, skin, s.name, calibrated.v if calibrated is not None else None)
    check.update(fallback_joints=aliases, calibrated=calibrated is not None,
                 source=s.name, keep_weights=bool(keep_weights and calibrated is not None))
    if calibrated is not None:
        delta = np.linalg.norm(v[:, :3]-calibrated.v[:, :3], axis=1)
        check.update(changed=int((delta > 1.e-6).sum()), max_change_mm=float(delta.max()*1000))
    return v, skin, check
