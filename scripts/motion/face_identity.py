"""Editable, reproducible identity in GNM v4's 170 head, 3 eye and 80 dental axes."""
import json
import struct

import numpy as np

COUNT = 253
SCHEMA = 'nane.gnm.identity.v1'
FILENAME = 'gnm_identity.json'


def vector(values, limit):
    v = np.asarray(values, dtype=np.float32)
    if v.shape != (COUNT,) or not np.isfinite(v).all() or np.any(abs(v) > limit):
        raise ValueError('Invalid GNM identity coefficients.')
    return v


def identity(base, job):
    """Blend from the original fit on every edit. Never sample from an earlier variation."""
    base = vector(base, 1000.)
    seed = job.get('seed', 42)
    blend = float(job.get('blend', 0.))
    if type(seed) is not int or not 0 <= seed <= 2147483647 or not 0. <= blend <= 1.:
        raise ValueError('Use a nonnegative 31-bit seed and a blend from 0 to 1.')
    offsets = vector(job.get('adjustments', np.zeros(COUNT)), 3.)
    # This is Studio's seed convention. The versioned recipe fixes the generator
    # and channel order. A full blend is independent of the original photograph.
    target = np.random.Generator(np.random.PCG64(seed)).standard_normal(COUNT)
    coeff = (1. - blend) * base + blend * np.clip(target, -2.5, 2.5) + offsets
    coeff = coeff.astype(np.float32)
    return coeff, dict(schema=SCHEMA, seed=seed, blend=blend, base=base.tolist(),
                       adjustments=offsets.tolist(), coefficients=coeff.tolist())


def previous_base(folder, g, groups, parts, origin):
    recipe = folder / FILENAME
    if recipe.exists():
        if recipe.stat().st_size > 65536:
            raise ValueError('Invalid GNM recipe size.')
        doc = json.loads(recipe.read_bytes())
        if doc.get('schema') != SCHEMA:
            raise ValueError('Unknown GNM recipe version.')
        return vector(doc['base'], 1000.)

    # Earlier Studio portraits stored only a mesh. Reconstruct the order of
    # the packed UV seams, omit the tapered neck and invert the optical inset.
    # Reject a different topology instead of fitting unrelated vertices.
    mesh = folder / 'head.nanemesh'
    with mesh.open('rb') as stream:
        header = struct.unpack('<8sIIQQII', stream.read(40))
        if header[:3] != (b'VCRMESH\0', 1, 48) or header[5] != 5 or header[3] > 100000:
            raise ValueError('Expected a Studio v4 GNM portrait.')
        ids = []
        for i, (tris, uv) in enumerate(parts):
            _, count, slot, _ = struct.unpack('<QQII', stream.read(24))
            if slot != i or count != tris.size:
                raise ValueError('Incompatible Studio GNM topology.')
            if i == 3:
                # Eye UVs depend on position, so each GNM vertex has just one.
                ids.append(np.unique(tris))
            else:
                ids.append(np.unique(np.column_stack((tris.ravel(), uv.reshape(-1, 2))),
                                     axis=0)[:, 0].astype(int))
        ids = np.concatenate(ids)
        stream.seek(40 + 5 * 24)
        data = np.fromfile(stream, '<f4', count=len(ids)*12).reshape(len(ids), 12)[:, :3] - origin
    if len(ids) > header[3] or not np.isfinite(data).all():
        raise ValueError('Invalid GNM rest mesh.')
    keep = data[:, 1] > -.08
    ids = ids[keep]
    if len(ids) < 8000:
        raise ValueError('Missing GNM facial surface.')
    # Add the template as the last row to apply identical linear operations.
    points = np.concatenate((g['vertex_identity_basis'], g['template_vertex_positions'][None]))
    joints = np.concatenate((g['joint_identity_basis'], g['template_joint_positions'][None]))
    points = points[:, ids].astype(np.float64)
    joints = joints.astype(np.float64)
    for side, joint in [('left_eye', 2), ('right_eye', 3)]:
        optical = (groups[side] & groups['eye_exteriors'])[ids]
        points[:, optical, 2] = .92*points[:, optical, 2] + .08*joints[:, joint:joint+1, 2]
    points -= joints[:, 2:].mean(axis=1)[:, None, :]
    basis = points[:-1].reshape(COUNT, -1)
    target = (data[keep] - points[-1]).ravel()
    coeff = np.linalg.solve(basis @ basis.T + 1.e-13*np.eye(COUNT), basis @ target)
    if np.max(abs(basis.T @ coeff - target)) > 1.e-5:
        raise ValueError('This mesh has been modified outside Studio. Keep the original GNM portrait.')
    return vector(coeff, 1000.)
