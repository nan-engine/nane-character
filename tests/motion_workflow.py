"""Offline coverage for the packaged motion worker. No project assets or credentials."""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, sys.argv.pop(1))
import studio
import soma_npz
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

    def test_soma_interchange(self):
        job = rig()
        job.update(gnm_hip_m=.91, fps=60, loop=False)
        job['bones'][0]['offset'][1] = .91
        for b in (12, 18):
            job['bones'][b]['offset'] = [.23 if b == 12 else -.23, -.18, 0]
        pos = self.p.copy()
        pos[:, 1] -= .32
        np.column_stack((pos, self.q.reshape(2, -1))).astype('<f4').tofile('soma.f32')
        studio.run(dict(job, action='export_soma'))
        imported = dict(bones=job['bones'], gnm_hip_m=.91)
        p, q = studio.read_take('motion.npz', imported)
        self.assertEqual((imported['fps'], imported['loop']), (60, False))
        _, p, q = studio.retarget(imported, p, q, False)
        np.testing.assert_allclose(pos, p, atol=1.e-6)
        np.testing.assert_allclose(np.abs((self.q*q).sum(-1)), 1, atol=1.e-6)

    def test_soma77_and_contact_interchange(self):
        q = studio.normalize(np.random.default_rng(99).normal(size=(2, 77, 4)))
        q[1, :4] = np.eye(4)
        matrices = soma_npz.xyzw_to_matrices(q)
        marks = np.array([[1, 1, 0, 0], [0, 1, 1, 1]], dtype=bool)
        np.savez('input.npz', root_positions=self.p, local_rot_mats=matrices, foot_contacts=marks)
        job = rig()
        result = studio.run(dict(job, action='npz', source='input.npz', name='SOMA-77'))
        self.assertEqual(result, {'soma77': True, 'soma_contacts': '3e'})
        expanded = marks[:, [0, 1, 1, 2, 3, 3]]
        expanded[1, 4] = False
        np.savez('six.npz', root_positions=self.p[None], local_rot_mats=matrices[None],
                 foot_contacts=expanded[None])
        self.assertEqual(studio.run(dict(job, action='npz', source='six.npz', name='six')), result)
        np.savez('bad.npz',root_positions=self.p,local_rot_mats=matrices,foot_contacts=expanded[:, :5])
        with self.assertRaises(ValueError):
            studio.read_take('bad.npz', dict(job))
        p, body = studio.read_take('input.npz')
        np.testing.assert_allclose(np.abs((body*q[:, soma_npz.BODY]).sum(-1)), 1, atol=1.e-6)
        np.column_stack((p, body.reshape(2, -1))).astype('<f4').tofile('soma.f32')
        studio.run(dict(job, **result, action='export_soma', loop=False, fps=30))
        with np.load('motion.npz') as data:
            np.testing.assert_allclose(data['local_rot_mats'], matrices, atol=1.e-6)
            np.testing.assert_array_equal(data['foot_contacts'], marks)
        np.savez('legacy.npz',root_positions=self.p,local_rotations_xyzw=self.q,contacts=marks[None])
        self.assertEqual(studio.run(dict(job, action='npz', source='legacy.npz', name='legacy')),
                         {'soma_contacts': '3e'})
        for invalid in (matrices[:, :22], matrices*0., -matrices):
            np.savez('bad.npz', root_positions=self.p, local_rot_mats=invalid)
            with self.assertRaises(ValueError):
                studio.read_take('bad.npz')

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

    def test_cpp_soma_dimensions(self):
        import ctypes as c
        folder = Path.cwd()
        for name in ('model.gguf', runtime.TEXT, 'tokenizer.gguf'):
            (folder/name).write_bytes(b'GGUF')
        frames = 30
        root = np.tile(np.float32([[0, 1.04, 0]]), (frames, 1))
        q = np.zeros((frames, 77, 4), dtype=np.float32)
        q[..., 3] = 1
        q[-1, 20] = [0, 0, -0.6, 0.8]
        lib = MagicMock()
        lib.kimodo_motion_frames.return_value = frames
        lib.kimodo_motion_joints.return_value = 77
        lib.kimodo_motion_root_positions.return_value = root.ctypes.data_as(c.POINTER(c.c_float))
        lib.kimodo_motion_local_rotations_xyzw.return_value = q.ctypes.data_as(c.POINTER(c.c_float))
        args = dict(rig(), action='generate', backend='cpp', model='rp', version='v1.1', frames=frames,
                    model_path=str(folder/'model.gguf'), prompt='Test', steps=1, seed=1, name='test')
        with patch.object(runtime, 'cpp_library', return_value=lib), patch.dict(os.environ, {}):
            result = studio.run(dict(args))
            self.assertTrue(result['soma77'])
            extra = np.fromfile('soma77.f32', dtype='<f4').reshape(frames, 47, 4)
            np.testing.assert_allclose(extra[-1, soma_npz.EXTRA.tolist().index(20)], q[-1, 20])
            lib.kimodo_motion_joints.return_value = 22
            with self.assertRaises(ValueError):
                studio.run(dict(args))
            self.assertEqual(lib.kimodo_motion_free.call_count, 2)
            self.assertEqual(lib.kimodo_model_free.call_count, 2)

    def test_native_soma_output(self):
        import runpy
        name = 'Kimodo-SOMA-RP-v1.1'
        Path(name).mkdir()
        Path(name, 'config.yaml').write_text('test')
        Path('request.json').write_text(json.dumps(dict(prompt='Test', frames=30, seed=42, steps=1)))
        modules = {key: MagicMock() for key in ('torch', 'kimodo', 'kimodo.tools', 'huggingface_hub')}
        model = modules['kimodo'].load_model.return_value
        for joints in (30, 77):
            matrices = np.broadcast_to(np.eye(3), (1, 30, joints, 3, 3)).copy()
            matrices[0, -1, 20] = np.diag([-1, -1, 1])
            model.return_value = dict(root_positions=np.zeros((1, 30, 3)), local_rot_mats=matrices,
                                      foot_contacts=np.ones((1, 30, 6 if joints == 77 else 4)))
            with patch.dict(sys.modules, modules), patch.object(sys, 'path', list(sys.path)), \
                 patch.object(sys, 'argv', ['native.py', name, name, 'generate']):
                runpy.run_path(str(studio.HERE / 'native.py'))
            args = rig()
            _, body = studio.read_take('source.npz', args)
            self.assertEqual(body.shape, (30, 30, 4))
            self.assertEqual(args['soma_contacts'], 'f'*30)
            self.assertEqual('_detail' in args, joints == 77)
            with np.load('source.npz', allow_pickle=False) as raw:
                np.testing.assert_array_equal(raw['local_rot_mats'], matrices[0])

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
