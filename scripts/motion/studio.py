"""One isolated Studio job per working directory. No code is loaded from the project."""
import json
import os
from pathlib import Path
import re
import struct
import sys
import zipfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import kimodo_runtime as runtime
os.environ['OPENBLAS_NUM_THREADS'] = '1'
import numpy as np
import soma_npz

SOMA = json.loads((HERE / 'soma30.json').read_text())
LEGACY = ['hips', 'chest', 'head', 'L_shoulder', 'L_elbow', 'L_hand', 'R_shoulder', 'R_elbow',
          'R_hand', 'L_hip', 'L_knee', 'L_foot', 'R_hip', 'R_knee', 'R_foot']
STUDIO = {'Hips': 'Pelvis', 'Spine1': 'Spine_01', 'Spine2': 'Spine_02', 'Chest': 'Spine_03',
          'Neck1': 'Neck', 'Head': 'Head', 'Jaw': 'Jaw'}
for side, suffix in [('Left', '_L'), ('Right', '_R')]:
    for a, b in [('Shoulder', 'Clavicle'), ('Arm', 'UpperArm'), ('ForeArm', 'Forearm'),
                 ('Hand', 'Hand'), ('Leg', 'Thigh'), ('Shin', 'Shin'), ('Foot', 'Foot'), ('ToeBase', 'Toe')]:
        STUDIO[side + a] = b + suffix


def product(q, r):
    v = q[..., :3] * r[..., 3:] + r[..., :3] * q[..., 3:] + np.cross(q[..., :3], r[..., :3])
    w = q[..., 3] * r[..., 3] - (q[..., :3] * r[..., :3]).sum(-1)
    return np.concatenate([v, w[..., None]], axis=-1)


def normalize(q):
    norm = np.linalg.norm(q, axis=-1, keepdims=True)
    if not np.isfinite(norm).all() or norm.min() < 1e-6:
        raise ValueError('Invalid joint rotation')
    return q / norm


def support_feet(bones, p, q):
    """Lift a penetrating GNM sole, preserving airborne frames and horizontal motion."""
    offsets = np.asarray([b['offset'] for b in bones[:30]])
    def rotate(r, v):
        a = r[:, :3]
        return v + 2*np.cross(a, np.cross(a, v) + r[:, 3:]*v)
    floor = np.zeros(len(p))
    for start in (22, 26):
        position, rotation = p.copy(), q[:, 0]
        rest_y = offsets[0, 1]
        length = offsets[start+3, 2]
        for k in range(start, start+4):
            position += rotate(rotation, offsets[k])
            rotation = product(rotation, q[:, k])
            rest_y += offsets[k, 1]
            if k < start+2:
                continue
            # Heel and ball follow the foot, toe pads follow the toe joint.
            for reach in ((-.32, .90) if k == start+2 else (.0, .38)):
                for side in (-.23, .23):
                    sole = rotate(rotation, [side*length, -rest_y, reach*length])
                    floor = np.minimum(floor, position[:, 1]+sole[:, 1])
    p[:, 1] -= floor


def arm_correction(bones, lowered, fitted, baked):
    correction = np.zeros((30, 4))
    correction[:, 3] = 1
    for arm, sign in [(11, 1), (17, -1)]:
        angle = sign * (1 if lowered else -1) * np.pi / 4
        if fitted:
            x, y, _ = bones[arm+1]['offset']
            angle = sign * .5 * (np.arctan2(-y, abs(x)) - (np.pi/2 if baked else 0.))
        correction[arm:arm+5] = (0, 0, np.sin(angle), np.cos(angle))
    return correction[np.maximum(SOMA['parent'], 0)], correction


def export_soma(job):
    bones = job['bones'][:30]
    if ([b['name'] for b in bones] != SOMA['names'] or [b['parent'] for b in bones] != SOMA['parent']):
        raise ValueError('Expected the SOMA-30 hierarchy')
    values = np.fromfile('soma.f32', dtype='<f4').reshape(-1, 123).astype(float)
    if not 2 <= len(values) <= 18000 or not np.isfinite(values).all() or not 1 <= job['fps'] <= 480:
        raise ValueError('Invalid pose samples')
    offsets = np.asarray([b['offset'] for b in bones])
    p = values[:, :3].copy()
    q = normalize(values[:, 3:].reshape(-1, 30, 4))
    fitted = 'gnm_hip_m' in job
    lowered = abs(offsets[12, 1]) > abs(offsets[12, 0])
    if fitted or lowered:
        parent, correction = arm_correction(bones, lowered, fitted, False)
        q = normalize(product(product(parent, q), correction * [-1, -1, -1, 1]))
    p[:, 1] += 1.04 - offsets[0, 1]
    soma_npz.encode(job, p, q, offsets)
    return {}


def retarget(job, p, q, baked):
    """Convert absolute joint orientations between the T and lowered-arm bind spaces."""
    bones = job['bones']
    names = [b['name'] for b in bones]
    soma = names[:30] == SOMA['names'] and [b['parent'] for b in bones[:30]] == SOMA['parent']
    legacy = names == LEGACY and [b['parent'] for b in bones] == [-1,0,1,1,3,4,1,6,7,0,9,10,0,12,13]
    if not (soma or legacy) and not all(n in names for n in ('Pelvis', 'UpperArm_L', 'UpperArm_R', 'Foot_L', 'Foot_R')):
        raise ValueError('Choose a SOMA-30 or Studio character for this take.')
    if not 2 <= len(p) <= 18000 or p.shape != (len(p), 3) or q.shape != (len(p), 30, 4) or not np.isfinite(p).all():
        raise ValueError('Expected a finite SOMA-30 motion')
    q = normalize(q)
    lowered = legacy or (soma and abs(bones[12]['offset'][1]) > abs(bones[12]['offset'][0]))
    # The GNM bind is between SOMA's T pose and the fully lowered pose
    # used by packed game keys. Rotate by the actual half angle.
    fitted = soma and 'gnm_hip_m' in job
    if fitted or lowered != baked:
        parent, correction = arm_correction(bones, lowered, fitted, baked)
        q = product(product(parent * [-1, -1, -1, 1], q), correction)
    hip = 0 if soma or legacy else names.index('Pelvis')
    p[:, 1] += bones[hip]['offset'][1] - (0.95 if baked else 1.04)
    if fitted and not job.get('same_bind'):
        support_feet(bones, p, q)
    if soma or legacy:
        if legacy:
            # Fold the rotations of missing spine, neck and clavicle joints into their children.
            for i, j in ((2, 1), (3, 2), (5, 4), (6, 5), (11, 10), (17, 16)):
                q[:, i] = product(q[:, j], q[:, i])
            return names, p, q[:, [0,3,6,11,12,13,17,18,19,22,23,24,26,27,28]]
        return names[:30], p, q
    q[:, 6] = product(q[:, 5], q[:, 6])
    index = [i for i, key in enumerate(SOMA['names']) if STUDIO.get(key) in names]
    return [STUDIO[SOMA['names'][i]] for i in index], p, q[:, index]


def write_clip(name, names, fps, translations, rotations, loop=True):
    if not 1 <= fps <= 480 or not 2 <= len(rotations) <= 18000 or not np.isfinite(translations).all():
        raise ValueError('Invalid clip length, translation or sample rate')
    times = np.arange(len(rotations)) / fps
    rotations = normalize(rotations)

    def string(f, s):
        data = s.encode()
        f.write(struct.pack('<I', len(data)) + data)

    with open('take.naneanim', 'wb') as f:
        f.write(struct.pack('<8sIffIIII', b'VCRANIM\0', 1, times[-1], fps, loop, len(names), 0, 0))
        string(f, name)
        for i, bone in enumerate(names):
            string(f, bone)
            pos = translations.ndim == 3 or i == 0
            f.write(struct.pack('<iIII', -1, len(times) if pos else 0, len(times), 0))
            if pos:
                xyz = translations if translations.ndim == 2 else translations[:, i]
                np.column_stack([times, xyz]).astype('<f4').tofile(f)
            np.column_stack([times, rotations[:, i]]).astype('<f4').tofile(f)


def read_keys(path, name):
    if path.stat().st_size > 16 << 20 or not re.fullmatch('[a-zA-Z0-9_]+', name):
        raise ValueError('Invalid key array')
    # Parse data only, never import or execute project scripts.
    text = path.read_text(encoding='utf8')
    start = text.index('Key ' + name + '[]={')
    block = text[start:text.index('};', start)]
    rows = re.findall(r'\{\{([-\d,]+)\},\{([-\d,]+)\}\}', block)
    if not 2 <= len(rows) <= 18000:
        raise ValueError('Invalid key count')
    keys = np.array([np.fromstring(a + ',' + b, sep=',') for a, b in rows])
    if keys.shape[1] != 123 or np.abs(keys).max() > 32768:
        raise ValueError('Invalid packed SOMA data')
    return keys[:, :3] / 1000., keys[:, 3:].reshape(-1, 30, 4) / 32767.


def read_take(path, job=None):
    with zipfile.ZipFile(path) as f:
        if sum(i.file_size for i in f.infolist()) > 256 << 20:
            raise ValueError('Motion archive too large')
    with np.load(path, allow_pickle=False) as data:
        if job is not None:
            if 'fps' in data:
                job.setdefault('fps', float(data['fps'].item()))
            if 'looping' in data:
                job.setdefault('loop', bool(data['looping'].item()))
            if 'nane_bind_offsets' in data:
                # Do not apply automatic sole correction twice to a manually
                # posed character, e.g. a foot deliberately below grid level.
                offsets = [b['offset'] for b in job['bones'][:30]]
                job['same_bind'] = np.array_equal(data['nane_bind_offsets'], offsets)
        return soma_npz.decode(data, job)


def blender(job):
    exe = os.environ.get('BLENDER_EXE')
    if not exe:
        root = Path(os.environ['ProgramFiles']) / 'Blender Foundation'
        versions = sorted(root.glob('Blender */blender.exe'))
        if not versions:
            raise FileNotFoundError('Install Blender or set BLENDER_EXE to blender.exe')
        exe = versions[-1]
    args = [exe, '-b', '--factory-startup', '-t', '4', '--disable-autoexec']
    if job['action'] == 'blend':
        args.append(str(Path(job['source']).resolve()))
    runtime.progress('Running Blender in the background')
    runtime.run_command([*args, '--python-exit-code', '1', '-P', HERE / 'blender_bridge.py',
                         '--', Path('request.json').resolve()])
    if job['action'] == 'return':
        with np.load('return.npz', allow_pickle=False) as data:
            write_clip(job['name'], data['names'].tolist(), float(data['fps']), data['t'], data['q'],bool(data['loop']))


def require_private_workspace():
    work = Path.cwd().resolve()
    for directory in (work, *work.parents):
        if (directory / "assets/store.nane").is_dir():
            raise ValueError("Dev V2: do not run the raw character worker inside a project. "
                             "Open Character Studio with --project and use new_character, "
                             "tailoring bake and save_character. Use a private temporary "
                             "directory outside the project for standalone tests.")


def run(job):
    require_private_workspace()
    action = job['action']
    if action == 'fit_target':
        from tailor_transfer import transfer
        return transfer(job)
    if action == 'export_soma':
        return export_soma(job)
    if action == 'body':
        from gnm_body import create
        return create(job, SOMA)
    if action == 'face_setup':
        from face_models import install
        return install()
    if action in ('face_head', 'face_identity'):
        if job.get('body'):
            from face_graft import build
            return build(job)
        from face_portrait import create
        return create(job)
    if action == 'face_video':
        from face_video import animate
        return animate(job)
    if action in ('open_scene','pull'):
        from cascadeur_bridge import exchange
        runtime.progress('Waiting for Cascadeur. Pause playback and close dialogs.')
        target = exchange(job['source'], pull=action=='pull')
        if action == 'open_scene':
            return {'scene': str(target)}
        import shutil
        rest = Path(job['source']).with_name('rest.json')
        if rest.is_file():
            shutil.copyfile(rest,'rest.json')
        job.update(action='return',source=str(target))
        # Blender reads the on-disk request. It must open the newly exported scene.
        Path('request.json').write_text(json.dumps(job), encoding='utf8')
        blender(job)
        return {}
    result = {}
    if action in ('gemx', 'gemx_setup'):
        import gemx_runtime
        result['capture'] = gemx_runtime.run(job)
        if action == 'gemx_setup':
            return result
        p, q = read_take('source.npz', job)
    elif action in ('generate', 'install'):
        tag = job['model']
        if tag not in runtime.CPP or job['version'] not in (['v1', 'v1.1', 'v1.2'] if tag == 'rp' else ['v1', 'v1.1']):
            raise ValueError('Unsupported model')
        if job['backend'] == 'cpp' and job['version'] != 'v1.1':
            raise ValueError('The bundled kimodo.cpp supports v1.1')
        if action == 'install':
            path = runtime.install_cpp(tag, job.get('weights_dir')) if job['backend'] == 'cpp' else runtime.native(job, True)
            return {'model_path': str(path)}
        if not job['prompt'].strip() or not 30 <= job['frames'] <= 300 or not 1 <= job['steps'] <= 200:
            raise ValueError('Enter a prompt, 30-300 frames and 1-200 steps.')
        if job['backend'] == 'cpp':
            p, q = runtime.run_cpp(job)
            np.savez_compressed('source.npz', root_positions=p, local_rotations_xyzw=q)
            p, q = soma_npz.decode(dict(root_positions=p, local_rotations_xyzw=q), job)
        else:
            runtime.native(job, False)
            p, q = read_take('source.npz', job)
    elif action in ('blend', 'export', 'return'):
        blender(job)
        return {}
    elif action == 'keys':
        p, q = read_keys(Path(job['source']), job['key'])
    elif action == 'npz':
        p, q = read_take(job['source'], job)
    else:
        raise ValueError('Unknown motion job')
    if action in ('generate', 'gemx'):
        runtime.progress('Preparing character preview')
    names, p, q = retarget(job, p, q, action == 'keys')
    write_clip(job['name'], names, job.get('fps', 30), p, q, job.get('loop', True))
    if '_detail' in job:
        job.pop('_detail').tofile('soma77.f32')
        result['soma77'] = True
    if 'soma_contacts' in job:
        result['soma_contacts'] = job['soma_contacts']
    return result


if __name__ == '__main__':
    # Refuse before writing even the worker's result.json into a Dev project.
    try:
        require_private_workspace()
    except ValueError as error:
        sys.exit(str(error))
    try:
        result = run(json.loads(Path('request.json').read_text(encoding='utf8')))
    except Exception as error:
        result = {'error': str(error) or type(error).__name__}
    Path('result.json').write_text(json.dumps(result), encoding='utf8')
