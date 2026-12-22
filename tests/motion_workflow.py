"""Offline coverage for the packaged motion worker. No project assets or credentials."""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, sys.argv.pop(1))
import studio
import numpy as np
import kimodo_runtime as runtime


def rig(lowered=False):
    bones = [dict(name=n, parent=p, offset=list(t)) for n, p, t in zip(
        studio.SOMA['names'], studio.SOMA['parent'], studio.SOMA['offsets'])]
    bones[0]['offset'] = [0, .95 if lowered else 1.04, 0]
    if lowered:
        bones[12]['offset'] = [0, -.305, 0]
    return dict(bones=bones)


class MotionTests(unittest.TestCase):
    def setUp(self):
        self.p = np.array([[0, 1.04, 0], [.1, 1.05, .2]])
        self.q = studio.normalize(np.random.default_rng(19).normal(size=(2, 30, 4)))
        work = tempfile.TemporaryDirectory(prefix='nane-motion-test-')
        self.addCleanup(work.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        os.chdir(work.name)

    def test_retarget_round_trip(self):
        names, pos, q = studio.retarget(rig(True), self.p.copy(), self.q, False)
        self.assertEqual(names, studio.SOMA['names'])
        self.assertAlmostEqual(pos[0, 1], .95)
        _, pos, q = studio.retarget(rig(), pos, q, True)
        np.testing.assert_allclose(pos, self.p, atol=1e-6)
        np.testing.assert_allclose(q, self.q, atol=1e-6)

    def test_gnm_flat_ground_contact_keeps_jump_and_travel(self):
        job = rig()
        job['gnm_hip_m'] = 1.04
        for joint in (12, 18):
            job['bones'][joint]['offset'] = [.2 if joint == 12 else -.2, -.2, 0.]
        p = np.array([[0., .99, .3], [.1, 1.04, .6], [.2, 1.3, .9]])
        q = np.tile([0.,0.,0.,1.], (3,30,1))
        _, result, _ = studio.retarget(job, p.copy(), q, False)
        np.testing.assert_allclose(result[:, 1], [1.04, 1.04, 1.3], atol=1.e-6)
        np.testing.assert_array_equal(result[:, [0, 2]], p[:, [0, 2]])

    def test_legacy_rig(self):
        job = dict(bones=[dict(name=n, parent=p, offset=[0, .95, 0]) for n, p in zip(
            studio.LEGACY, [-1,0,1,1,3,4,1,6,7,0,9,10,0,12,13])])
        names, pos, q = studio.retarget(job, self.p.copy(), self.q, False)
        self.assertEqual(names, studio.LEGACY)
        np.testing.assert_allclose(np.linalg.norm(q, axis=-1), np.ones((2, 15)))
        self.assertAlmostEqual(pos[0, 1], .95)

    def test_decode_packed_source(self):
        key = '{{0,950,0},{' + ','.join(['0,0,0,32767'] * 30) + '}}'
        f = Path('test.inl')
        f.write_text('constexpr Key walk[]={' + key + ',' + key + '};')
        pos, quat = studio.read_keys(f, 'walk')
        np.testing.assert_allclose(pos[:, 1], .95)
        np.testing.assert_allclose(quat[:, :, 3], 1.)
        with self.assertRaises(ValueError):
            studio.read_keys(f, 'walk.*')

    def test_write_animation(self):
        np.savez('pose.npz', root_positions=self.p, local_rotations_xyzw=self.q)
        studio.run(dict(**rig(), action='npz', source='pose.npz', name='Походка', loop=False))
        with Path('take.naneanim').open('rb') as stream:
            magic, version, duration, rate, loop, tracks, _, _ = struct.unpack('<8sIffIIII', stream.read(36))
            self.assertEqual((magic, version, rate, loop, tracks), (b'VCRANIM\0', 1, 30, 0, 30))
            self.assertAlmostEqual(duration, 1 / 30)
            self.assertEqual(stream.read(struct.unpack('<I', stream.read(4))[0]).decode(), 'Походка')
        self.q[1, 4] = np.nan
        with self.assertRaises(ValueError):
            studio.retarget(rig(), self.p, self.q, False)

    def test_local_download(self):
        src = Path('source').resolve()
        src.write_bytes(b'fixture')
        digest = hashlib.sha256(src.read_bytes()).hexdigest()
        target = Path('weights/test.gguf')
        runtime.download(src.as_uri(), target, digest)
        self.assertEqual(target.read_bytes(), src.read_bytes())
        src.unlink()
        runtime.download(src.as_uri(), target, digest)
        with self.assertRaises(ValueError):
            runtime.download(src.as_uri(), target, '0' * 64)
        self.assertEqual(target.read_bytes(), b'fixture')

    def test_shared_weights_with_empty_local_appdata(self):
        # A packaged client may have a private AppData view, while the launcher
        # and its worker see an empty one. Use only the selected profile here.
        folder = Path.cwd() / '.nane' / 'CharacterStudio' / 'weights'
        folder.mkdir(parents=True)
        files = []
        for name, _, _ in runtime.cpp_files('rp'):
            contents = b'GGUF' + name.encode()
            (folder / name).write_bytes(contents)
            files.append((name, 'unused', hashlib.sha256(contents).hexdigest()))
        with patch.object(runtime, 'HOME', Path.cwd() / 'empty'), \
             patch.object(runtime, 'cpp_files', return_value=files), \
             patch.object(runtime.urllib.request, 'urlopen', side_effect=AssertionError):
            result = studio.run(dict(action='install', model='rp', version='v1.1', backend='cpp',
                                     weights_dir=str(folder)))
            self.assertEqual(Path(result['model_path']), folder / files[0][0])
            self.assertFalse(runtime.HOME.exists())

    def test_bundled_runtime(self):
        # A user's own DLL cannot mask missing distribution files.
        runtime.HOME = Path.cwd()
        self.assertIsNotNone(runtime.cpp_library().kimodo_generate)
        for model in ('rp', 'seed'):
            self.assertEqual(len(runtime.cpp_files(model)), 3)
        import cascadeur_bridge
        for code in (cascadeur_bridge.IMPORT, cascadeur_bridge.REOPEN, cascadeur_bridge.EXPORT):
            compile(code, '<cascadeur>', 'exec')
        for script in ('blender_bridge.py', 'native.py'):
            compile((studio.HERE / script).read_bytes(), script, 'exec')


if __name__ == '__main__':
    unittest.main()
