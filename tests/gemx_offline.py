"""Check the GEM-X bridge with Studio's bundled NumPy. Never load or fetch weights."""

import json
import sys
import tempfile
from contextlib import chdir
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, sys.argv[1])
import gemx_capture
import gemx_runtime as runtime
import numpy as np
import soma_npz
import studio


def check():
    names = ['Root'] + ['detail'] * 77
    bones = []
    n = 7
    joints = np.zeros((n, 77, 3))
    joints[:, 0] = [2, 1.3, -3]
    joints[:, 0, 0] += np.arange(n) * 0.125
    for i, joint in enumerate(soma_npz.BODY):
        name = studio.SOMA['names'][i]
        names[joint + 1] = name
        parent = studio.SOMA['parent'][i]
        offset = studio.SOMA['offsets'][i]
        bones.append({'name': name, 'parent': parent, 'offset': offset})
        if i:
            joints[:, joint] = joints[:, soma_npz.BODY[parent]] + np.asarray(offset) * 1.25
    matrices = np.broadcast_to(np.eye(3), (n, 77, 3, 3)).copy()
    matrices[:, 20] = np.diag([-1.0, -1.0, 1.0])
    logits = np.zeros((n, 6))
    logits[:4, :4] = np.eye(4)
    logits[:, 4:] = 2.0
    tracks = np.ones(n, dtype=bool)
    args = (names, joints, matrices, logits, tracks, {})
    for invalid in (names[1:], ['Root', 'Wrong'] + names[2:]):
        with np.testing.assert_raises(ValueError):
            gemx_capture.write_soma(invalid, *args[1:])
    tracks[:] = False
    with np.testing.assert_raises(ValueError):
        gemx_capture.write_soma(*args)
    tracks[:] = True
    gemx_capture.write_soma(*args)
    with np.load('source.npz', allow_pickle=False) as take:
        np.testing.assert_allclose(take['root_positions'][:, 0], np.arange(n) * 0.1, atol=1e-6)
        np.testing.assert_allclose(take['root_positions'][:, 1], 1.04, atol=1e-6)
        assert not take['looping'] and take['fps'] == 30
    job = {
        'action': 'gemx',
        'device': 'cpu',
        'backend': 'auto',
        'start': 0,
        'duration': 0,
        'camera': 'static',
        'name': 'test',
        'bones': bones,
        'source': str(Path('test.mp4').resolve()),
    }
    Path(job['source']).touch()
    runtime.validate(job)
    for invalid in (
        {'duration': 61},
        {'start': -1},
        {'camera': 'bogus'},
        {'backend': 'cuda'},
        {'backend': 'bad'},
        {'source': 'missing.mp4'},
    ):
        with np.testing.assert_raises(ValueError):
            runtime.validate(job | invalid)
    with patch.object(runtime, 'run', return_value={'frames': n}):
        result = studio.run(job.copy())
        assert result == {'capture': {'frames': n}, 'soma77': True, 'soma_contacts': '1248000'}
        assert Path('take.naneanim').is_file()
        detail = np.fromfile('soma77.f32', dtype='<f4').reshape(n, 47, 4)
        np.testing.assert_allclose(detail[:, list(soma_npz.EXTRA).index(20), 2], 1.0)

    attempts = []

    def worker(command, env):
        device = command[-1]
        attempts.append(device)
        report = (
            {'error': 'Device lost', 'accelerator_error': True} if device != 'cpu' else {'device': device}
        )
        Path('gemx.json').write_text(json.dumps(report))

    with (
        patch.object(runtime, 'HOME', Path.cwd() / 'models'),
        patch.object(runtime, 'models'),
        patch.object(runtime, 'environment'),
        patch.object(runtime, 'run_command', worker),
    ):
        for gpu in ('cuda', 'directml'):
            attempts.clear()
            result = runtime.run(job | {'device': gpu, 'adapter': 0})
            assert result['device'] == 'cpu' and result['fallback'] == 'Device lost'
            assert attempts == [gpu, 'cpu']
            attempts.clear()
            with np.testing.assert_raises(RuntimeError):
                runtime.run(job | {'backend': gpu, 'device': gpu, 'adapter': 0})
            assert attempts == [gpu]


with tempfile.TemporaryDirectory(prefix='nane-gemx-offline-') as folder, chdir(folder):
    check()
