"""Kimodo SOMA interchange for the isolated NumPy worker."""

import numpy as np

# Indices of soma30.json names in the public SOMASkeleton77 joint order.
# https://github.com/nv-tlabs/kimodo/blob/main/kimodo/skeleton/definitions.py
BODY = np.array([0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 18, 28,
                 39, 40, 41, 42, 46, 56, 67, 68, 69, 70, 72, 73, 74, 75])
EXTRA = np.setdiff1d(np.arange(77), BODY)


def matrices_to_xyzw(values):
    """Branch on the largest component so a 180 degree turn is well conditioned."""
    out = np.empty((*values.shape[:-2], 4), dtype=np.float32)
    for start in range(0, len(out), 256):
        m = values[start:start+256].reshape(-1, 3, 3).astype(float)
        if (not np.isfinite(m).all() or np.abs(m).max() > 1.01
                or np.max(np.abs(m @ m.transpose(0, 2, 1) - np.eye(3))) > .01
                or np.min(np.linalg.det(m)) < .99):
            raise ValueError('Expected proper SOMA rotation matrices')
        diag = np.diagonal(m, axis1=1, axis2=2)
        trace = diag.sum(-1)
        scores = np.column_stack([1. + 2.*diag - trace[:, None], 1. + trace])
        largest = scores.argmax(-1)
        q = out[start:start+256].reshape(-1, 4)
        for i in range(4):
            mask = largest == i
            r = m[mask]
            s = 2. * np.sqrt(scores[mask, i])
            q[mask, i] = s * .25
            if i == 3:
                for j in range(3):
                    a, b = (j+1) % 3, (j+2) % 3
                    q[mask, j] = (r[:, b, a] - r[:, a, b]) / s
            else:
                a, b = (i+1) % 3, (i+2) % 3
                q[mask, 3] = (r[:, b, a] - r[:, a, b]) / s
                for j in (a, b):
                    q[mask, j] = (r[:, i, j] + r[:, j, i]) / s
    return out


def xyzw_to_matrices(q):
    result = np.empty((*q.shape[:-1], 3, 3), dtype='<f4')
    for start in range(0, len(q), 256):
        x, y, z, w = np.moveaxis(q[start:start+256], -1, 0)
        r = result[start:start+256]
        r[..., 0, 0] = 1-2*(y*y+z*z)
        r[..., 1, 1] = 1-2*(x*x+z*z)
        r[..., 2, 2] = 1-2*(x*x+y*y)
        r[..., 0, 1], r[..., 1, 0] = 2*(x*y-z*w), 2*(x*y+z*w)
        r[..., 0, 2], r[..., 2, 0] = 2*(x*z+y*w), 2*(x*z-y*w)
        r[..., 1, 2], r[..., 2, 1] = 2*(y*z-x*w), 2*(y*z+x*w)
    return result


def unbatch(a, dims):
    return a[0] if a.ndim == dims + 1 and a.shape[0] == 1 else a


def decode(data, job):
    p = unbatch(data['root_positions'], 2)
    if p.ndim != 2 or p.shape[1] != 3 or not 2 <= len(p) <= 18000 or not np.isfinite(p).all():
        raise ValueError('Expected 2 to 18000 SOMA root positions')
    if 'local_rot_mats' in data:
        m = unbatch(data['local_rot_mats'], 4)
        if m.shape not in ((len(p), 30, 3, 3), (len(p), 77, 3, 3)):
            raise ValueError('Expected SOMA-30 or SOMA-77 local rotation matrices')
        q = matrices_to_xyzw(m)
    elif 'local_rotations_xyzw' in data:
        q = unbatch(data['local_rotations_xyzw'], 3)
        if q.shape not in ((len(p), 30, 4), (len(p), 77, 4)):
            raise ValueError('Expected SOMA-30 or SOMA-77 XYZW quaternions')
    else:
        raise ValueError('SOMA motion requires local_rot_mats or local_rotations_xyzw')
    if job is not None:
        label = next((key for key in ('foot_contacts', 'contacts') if key in data), None)
        if label:
            marks = unbatch(data[label], 2)
            if marks.shape not in ((len(p), 4), (len(p), 6)) or not np.isfinite(marks).all():
                raise ValueError('Expected four or six foot contacts per sample')
            if marks.shape[1] == 6:
                # NVIDIA's SOMASkeleton30.output_to_SOMASkeleton77 repeats the
                # toe label on its terminal joint. Keep either toe sample.
                marks = np.column_stack((marks[:, 0], marks[:, 1:3].max(axis=1),
                                         marks[:, 3], marks[:, 4:6].max(axis=1)))
            # Left heel, left toe, right heel, right toe.
            job['soma_contacts'] = ''.join(format(int(v), 'x') for v in ((marks > .5) @ [1, 2, 4, 8]))
    if q.shape[1] == 77:
        if job is not None:
            extras = q[:, EXTRA].astype(float)
            norm = np.linalg.norm(extras, axis=-1, keepdims=True)
            if not np.isfinite(norm).all() or norm.min() < 1.e-6:
                raise ValueError('Invalid SOMA-77 detail rotation')
            job['_detail'] = (extras / norm).astype('<f4')
        q = q[:, BODY]
    return p.astype(float), q.astype(float)


def encode(job, p, q, offsets):
    values = dict(root_positions=p.astype('<f4'), local_rotations_xyzw=q.astype('<f4'),
                  fps=job['fps'], looping=job['loop'], nane_bind_offsets=offsets)
    labels = job.get('soma_contacts', '')
    if labels:
        if len(labels) != len(p):
            raise ValueError('Foot contact count does not match the body motion')
        masks = np.array([int(ch, 16) for ch in labels], dtype=np.uint8)
        values['foot_contacts'] = (masks[:, None] & [1, 2, 4, 8]) != 0
    if job.get('soma77'):
        extra = np.fromfile('soma77.f32', dtype='<f4').reshape(len(p), len(EXTRA), 4)
        if not np.isfinite(extra).all() or np.max(np.abs(np.linalg.norm(extra, axis=-1) - 1.)) > .001:
            raise ValueError('Invalid SOMA-77 detail stream')
        full = np.empty((len(p), 77, 4), dtype='<f4')
        full[:, BODY], full[:, EXTRA] = q, extra
        q = full
    values['local_rot_mats'] = xyzw_to_matrices(q)
    np.savez_compressed('motion.npz', **values)
