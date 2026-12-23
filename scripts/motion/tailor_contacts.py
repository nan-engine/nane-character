"""Strict triangle crossings for offline fitting on a target skeleton."""
import numpy as np


def dot(a, b):
    return np.einsum('...i,...i->...', a, b)


def morton_order(points):
    # Interleave ten bits per coordinate for neighbouring leaves. Only
    # sorting uses quantized positions. Box and triangle tests use floats.
    low = points.min(0)
    v = np.clip((points-low)/(np.ptp(points, axis=0)+1.e-9)*1023, 0, 1023).astype(np.uint32)
    v = (v | v << 16) & 0x030000ff
    v = (v | v << 8) & 0x0300f00f
    v = (v | v << 4) & 0x030c30c3
    v = (v | v << 2) & 0x09249249
    return np.argsort(v[:, 0] | v[:, 1] << 1 | v[:, 2] << 2, kind='stable')


def crosses_face(a, b):
    """Match the fitting room's strict edge through face test."""
    base, u1, v1 = b.transpose(1, 0, 2)
    u, v = u1-base, v1-base
    normal = np.cross(u, v)
    q = a-base[:, None, :]
    sides = dot(q, normal[:, None, :])
    hit = np.zeros(len(a), bool)
    eps = .0001
    for i in range(3):
        s, t = sides[:, i-1], sides[:, i]
        k = np.flatnonzero((s*t < 0.) & ~hit)
        x = s[k]/(s[k]-t[k])
        p = q[k, i-1]*(1-x[:, None])+q[k, i]*x[:, None]
        first = dot(np.cross(p, v[k]), normal[k])
        second = dot(np.cross(u[k], p), normal[k])
        area = dot(normal[k], normal[k])
        hit[k] = ((first > eps*area) & (second > eps*area) & (first+second < (1-eps)*area)
                  & (x > eps) & (x < 1.-eps))
    return hit


class Surface:
    """Binary AABB tree reused for the original weights and each trial."""
    def __init__(self, triangles):
        self.triangles = triangles
        self.levels = []
        if triangles is None or not len(triangles):
            return
        lo, hi = triangles.min(1), triangles.max(1)
        self.order = morton_order((lo+hi)*.5)
        low, high = lo[self.order].T.copy(), hi[self.order].T.copy()
        self.levels.append((low, high))
        while low.shape[1] > 1:
            if low.shape[1] % 2:
                low, high = np.c_[low, low[:, -1]], np.c_[high, high[:, -1]]
            low = np.minimum(low[:, ::2], low[:, 1::2])
            high = np.maximum(high[:, ::2], high[:, 1::2])
            self.levels.append((low, high))
        self.levels.reverse()

    def pairs(self, triangles, weld=None):
        """Yield strictly crossing triangle IDs, ignoring connected faces on the same mesh."""
        if not self.levels or not len(triangles):
            return
        lo, hi = triangles.min(1).T.copy(), triangles.max(1).T.copy()
        i, j = np.arange(len(triangles)), np.zeros(len(triangles), int)
        for level, (lower, upper) in enumerate(self.levels):
            if level:
                i, j = np.repeat(i, 2), np.repeat(j*2, 2)
                j[1::2] += 1
                # An odd tail above the leaves only has its left child.
                if j.max(initial=-1) >= lower.shape[1]:
                    valid = j < lower.shape[1]
                    i, j = i[valid], j[valid]
            keep = lower[0, j] <= hi[0, i]
            for axis in range(3):
                if axis:
                    keep &= lower[axis, j] <= hi[axis, i]
                keep &= upper[axis, j] >= lo[axis, i]
            i, j = i[keep], j[keep]
            if len(i) > 1_500_000:
                raise ValueError('Too many coincident faces for pose fitting.')
        j = self.order[j]
        for start in range(0, len(i), 50000):
            batch = slice(start, start+50000)
            a, b = i[batch], j[batch]
            if weld is not None:
                keep = a < b
                a, b = a[keep], b[keep]
                separated = ~(weld[a, :, None] == weld[b, None, :]).any((1, 2))
                a, b = a[separated], b[separated]
            if not len(a):
                continue
            left, right = triangles[a], self.triangles[b]
            crossed = crosses_face(left, right) | crosses_face(right, left)
            yield a[crossed], b[crossed]

    def crossings(self, triangles):
        """Return one flag per shell triangle, regardless of the number of contacts."""
        hit = np.zeros(len(triangles), bool)
        for i, _ in self.pairs(triangles):
            hit[i] = True
        return hit


def shell_crossings(triangles, weld, count):
    """Return non-adjacent pair IDs in outer/lining/rim upper triangle order."""
    groups = [[] for _ in range(6)]
    for i, j in Surface(triangles).pairs(triangles, weld):
        # i < j. The rim may have more triangles than either face layer.
        a, b = np.minimum(i//count, 2), np.minimum(j//count, 2)
        kind = np.array([0, 2, 3])[a]+b
        for k, group in enumerate(groups):
            take = kind == k
            if take.any():
                group.append(i[take]*len(triangles)+j[take])
    return [np.concatenate(group) if group else np.empty(0, int) for group in groups]
