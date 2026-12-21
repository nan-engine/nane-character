"""GLR correspondences in GNM space. Pixel coordinates have their origin at the top left."""
import cv2
import numpy as np
from face_models import predictor, verified


class FaceDetector:
    def __init__(self):
        cv2.setNumThreads(1)
        self.net = cv2.FaceDetectorYN.create(str(verified('yunet.onnx')), '', (320, 320), .78)
        self.metadata, self.predict = predictor('glr')
        spec = self.metadata['signatures'][0]['tasks'][0]['landmarks']
        self.indices = np.asarray(spec['landmark_indices'])
        self.problem = ''

    def locate(self, bgr):
        h, w = bgr.shape[:2]
        scale = min(1., 512 / max(h, w))
        small = cv2.resize(bgr, None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA)
        self.net.setInputSize(small.shape[1::-1])
        faces = self.net.detect(small)[1]
        if faces is None or len(faces) != 1:
            self.problem = 'No face detected' if faces is None else 'Keep just one face in view'
            return None
        box = faces[0, :4] / scale
        if min(box[2:]) < 64:
            self.problem = 'Face too small. Use a closer shot'
            return None
        crop, transform = face_crop(bgr, box, self.metadata)
        result = self.predict(image=crop[None])
        points = result['landmarks_pixel'][0]
        var = result['landmarks_variances'][0, :, 0]
        if (points.shape != (729, 2) or var.shape != (729,) or not np.isfinite(points).all()
                or not np.isfinite(var).all() or np.min(var) < 0 or np.median(var[:663]) > 55):
            self.problem = 'Face unclear. Use a well-lit frontal shot'
            return None
        self.problem = ''
        return box, points, var, transform


def face_crop(bgr, box, metadata):
    roi = metadata['roi_info']
    side = roi['roi_size']['width']
    width = max(box[2:]) * (1 + 2 * roi['expansion_factor'])
    origin = box[:2] + box[2:] * .5 - width * .5
    step = width / side
    transform = np.array([[step, 0, origin[0]], [0, step, origin[1]]], dtype=float)
    border = cv2.BORDER_REPLICATE if roi['padding_mode'] == 'replicate' else cv2.BORDER_CONSTANT
    image = cv2.warpAffine(bgr, transform, (side, side), flags=cv2.WARP_INVERSE_MAP | cv2.INTER_LINEAR,
                           borderMode=border)
    return cv2.cvtColor(image, cv2.COLOR_BGR2RGB), transform


def camera(points, pixels, weights):
    """Robust scaled orthographic fit, with orthogonal rows so yaw cannot mimic a smile."""
    w = weights
    for _ in range(3):
        origin = np.average(points, axis=0, weights=w)
        center = np.average(pixels, axis=0, weights=w)
        x, y = points - origin, pixels - center
        xt = x.T * w
        affine = np.linalg.solve(xt @ x, xt @ y)
        u, _, vt = np.linalg.svd(affine, full_matrices=False)
        axes = u @ vt
        projected = x @ axes
        scale = np.sum(projected * y * w[:, None]) / np.sum(projected**2 * w[:, None])
        residual = y - projected * scale
        w = weights / (1 + np.sum(residual**2, axis=1) / 36)
    if not 400 < scale < 5000:
        raise ValueError('Face outside tracking range')
    return axes * scale, center - origin @ axes * scale


def unproject_delta(residual, projection):
    return residual @ projection.T / np.sum(projection[:, 0]**2)


class ExpressionFit:
    """Fit a fixed, calibrated rest face to the camera, then solve its OpenXR blend weights."""
    def __init__(self, ids, gain=1.0):
        with np.load(verified('gnm_openxr_head.npz'), allow_pickle=False) as g:
            groups = {k: v[ids] > .5 for k, v in zip(g['vertex_group_names'], g['vertex_groups'])}
            self.mask = groups['skin'] | groups['eyes']
            keep = ids[self.mask]
            self.rest = g['template_vertex_positions'][keep].astype(float)
            self.names = g['expression_names'].tolist()
            self.delta = g['expression_basis'][:, keep].astype(float)
            self.eyes = groups['eyes'][self.mask]
            self.rigid = (groups['nose_region'] | groups['forehead_region'] | groups['ears']
                          | groups['left_zygomatic_region'] | groups['right_zygomatic_region'])[self.mask]
        # OpenXR has lid shapes for gaze. The eyeballs themselves rotate separately.
        self.names += ['lookX', 'lookY', 'lookDepth']
        gaze = np.zeros((3, len(keep), 3))
        gaze[0, self.eyes, 0] = gaze[1, self.eyes, 1] = .013
        self.delta = np.concatenate((self.delta, gaze))
        self.gain = gain
        self.neutral = self.rest.copy()
        self.weights = np.zeros(len(self.names))

    def calibrate(self, samples):
        corrections = []
        # Estimate only the observed in-plane correction in the actor's local space.
        # These offsets never enter the character mesh or the saved clip.
        for pixels, variance in samples:
            target = pixels[self.mask].astype(float)
            confidence = 5 / (4 + variance[self.mask].astype(float))
            mat, offset = camera(self.rest, target, confidence * np.where(self.rigid, 1., .06))
            corrections.append(unproject_delta(target - (self.rest @ mat + offset), mat))
        self.neutral = self.rest + np.clip(np.median(corrections, axis=0), -.018, .018)

    def solve(self, pixels, variance, dt):
        target = pixels[self.mask].astype(float)
        confidence = 5 / (4 + variance[self.mask].astype(float))
        fit = confidence * np.where(self.rigid, 1., .06)
        moved = self.neutral + np.tensordot(self.weights, self.delta, axes=1)
        mat, offset = camera(moved, target, fit)
        residual = target - (self.neutral @ mat + offset)

        # Constrained weighted least squares. Precondition by column norm and use
        # projected gradient steps so opposing lip shapes cannot cancel arbitrarily.
        row = np.sqrt(confidence)[:, None]
        design = ((self.delta @ mat) * row).reshape(len(self.names), -1)
        gram = design @ design.T
        damp = 70 + .018 * gram.diagonal()
        rhs = design @ (residual * row).ravel() + .25 * damp * self.weights
        gram.flat[::len(gram)+1] += damp
        scale = np.sqrt(gram.diagonal())
        gram /= scale[:, None] * scale
        rhs /= scale
        step = .98 / np.max(np.sum(np.abs(gram), axis=1))
        lower = np.zeros_like(scale)
        lower[-3:-1] = -.6 * scale[-3:-1]
        x = self.weights * scale
        y = x
        for i in range(24):
            nxt = np.clip(y + step * (rhs - gram @ y), lower, scale)
            y = nxt + (nxt - x) * i / (i + 3)
            x = nxt
        self.weights += (x / scale - self.weights) * (1 - np.exp(-dt / .041))
        value = np.clip(self.weights * self.gain, 0, 1)
        value[-3:-1] = np.clip(self.weights[-3:-1] * self.gain, -.52, .52)
        value[-1] = np.sqrt(1 - value[-3:-1] @ value[-3:-1]) - 1
        return value
