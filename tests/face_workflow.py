"""Offline tests for the private CPU worker. No downloads or personal media."""
from contextlib import chdir
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, sys.argv.pop(1))
import face_video
import face_models
import face_identity
import face_graft
import gnm_body
import studio
from face_fit import camera, unproject_delta
from ai_edge_litert.interpreter import Interpreter
import cv2
import numpy as np


class FaceTests(unittest.TestCase):
    def test_body_seeds_and_ranges(self):
        shape = gnm_body.parameters(dict(seed=31, face_seed=65))
        c = gnm_body.identity(shape)
        np.testing.assert_array_equal(c, gnm_body.identity(json.loads(json.dumps(shape))))
        other = gnm_body.identity(dict(shape, seed=32))
        np.testing.assert_array_equal(c[161:261], other[161:261])
        self.assertGreater(np.linalg.norm(c[61:161]-other[61:161]), 1.)
        other = gnm_body.identity(dict(shape, face_seed=66))
        np.testing.assert_array_equal(c[:161], other[:161])
        self.assertGreater(np.linalg.norm(c[161:261]-other[161:261]), 1.)
        for bad in [dict(seed=-1), dict(height=np.nan), dict(hands=1.1), dict(body_pca=[1.]*99)]:
            with self.assertRaises(ValueError):
                gnm_body.parameters(bad)

    @unittest.skipUnless(all((face_models.HOME / f).is_file() for f in
                         ('gnm_body.npz','gnm_head.npz','gnm_openxr_head.npz')), 'GNM Body not installed')
    def test_body_skin_motion_and_face(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            studio.run(dict(action='body', params=dict(height=1.91, shoulders=.7, thigh=.5, seed=64)))
            asset = face_graft.Model(Path('portrait/body.naneasset.json'))
            self.assertEqual(asset.names[:30], studio.SOMA['names'])
            self.assertEqual(asset.doc['gnm_body']['seed'], 64)
            self.assertEqual(len(asset.names), 141)
            self.assertAlmostEqual(float(asset.v[:, 1].min()), 0., places=5)
            self.assertAlmostEqual(float(asset.v[:, 1].max()), 1.91, delta=.015)
            np.testing.assert_allclose(asset.weights['w'].sum(1), 1., atol=1.e-6)
            self.assertLess(asset.weights['j'].max(), 70)
            bones = []
            for name, record in zip(asset.names, asset.records):
                parent, *offset = struct.unpack_from('<i3f', record, 4+len(name))
                bones.append(dict(name=name, parent=parent, offset=offset))
            q = np.tile([0.,0.,0.,1.], (2,30,1))
            _, _, result = studio.retarget(dict(bones=bones,gnm_hip_m=bones[0]['offset'][1]),
                                            np.zeros((2,3)), q, False)
            # A raw T-pose returns to horizontal arms from the fitted A pose.
            for idx in [11,17]:
                x,y,_ = bones[idx+1]['offset']
                angle = 2*np.arctan2(*result[0,idx,2:])
                self.assertAlmostEqual(x*np.sin(angle)+y*np.cos(angle), 0., places=5)
            data = Path('portrait/body.nanemorph').read_bytes()
            magic,n,channels,start = struct.unpack_from('<4sIII', data)
            self.assertEqual((magic, channels, start), (b'NMR1', 71, 70))
            self.assertLess(n,len(asset.v))
            morphs = np.frombuffer(data,'<f2',offset=16).reshape(channels,n,6)
            self.assertTrue(np.isfinite(morphs).all())
            for name in ['jaw_drop','eyes_closed_l','lookX']:
                self.assertGreater(np.max(np.abs(morphs[asset.names.index('morph:'+name)-start,:,:3])), .001)

    @unittest.skipUnless(all((face_models.HOME / f).is_file() for f in
                         ('gnm_body.npz','gnm_head.npz','gnm_openxr_head.npz')), 'GNM Body not installed')
    def test_saved_head_on_body_rebuild(self):
        import face_portrait as fp
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            with np.load(face_models.verified('gnm_body.npz')) as g, np.load(face_models.verified('gnm_head.npz')) as h:
                ids = gnm_body.head_indices(g, h)
                np.testing.assert_array_equal(g['expression_basis'][:, ids], h['expression_basis'])
                v, j, _, scale = gnm_body.shape(g, gnm_body.parameters({}))
                original = v.copy()
                ring = np.intersect1d(ids, g['triangles'][~np.isin(g['triangles'],ids).all(1)])
                self.assertEqual(len(ring),110)
                eyes = h['template_joint_positions'][2:4]
                points = h['template_vertex_positions']-eyes.mean(0)
                gnm_body.attach(v,j,ids,scale,points,eyes-eyes.mean(0),h)
                np.testing.assert_array_equal(v[ring],original[ring])
                face = points[:,1] > -.10
                np.testing.assert_allclose(v[ids[face]],points[face]*scale+j[6:8].mean(0),atol=1.e-6)
            fit = np.linspace(-.25,.25,253,dtype=np.float32)
            with patch.object(fp,'photo',return_value=(fit,None)):
                fp.create(dict(gnm_body.parameters({'seed':9}),source='portrait.jpg',blend=.1))
            Path('portrait').rename('head')
            # Simulate a portrait from the previous albedo-only Studio build.
            material = Path('head/portrait_skin.nanematerial.json')
            legacy = json.loads(material.read_bytes())
            legacy['textures'] = {'base_color':'portrait_skin.nanetexture.json'}
            legacy['pbr']['roughness'] = 178/255
            material.write_text(json.dumps(legacy))
            studio.run(dict(action='body',portrait=dict(link='head/head.naneasset.json')))
            self.assertEqual(json.loads(material.read_bytes()),legacy)
            self.assertEqual(Path('head/portrait_skin.png').read_bytes(),Path('portrait/portrait_skin.png').read_bytes())
            Path('portrait').rename('first')
            initial = face_graft.Model(Path('first/body.naneasset.json'))
            self.assertEqual(initial.doc['gnm_portrait']['seed'],9)
            studio.run(dict(action='body',previous_body='first/body.naneasset.json',
                            material_source='first/body.naneasset.json',params=dict(height=1.94,neck=.3),
                            portrait=dict(seed=18,blend=.35)))
            updated = face_graft.Model(Path('portrait/body.naneasset.json'))
            self.assertEqual(updated.names,initial.names)
            self.assertEqual(updated.doc['gnm_portrait']['base'],fit.tolist())
            self.assertEqual(updated.doc['gnm_portrait']['seed'],18)
            self.assertGreater(updated.joints[6][1],initial.joints[6][1])
            for key in ('skin','basehair','surface'):
                texture = 'portrait_'+key+'.nanematerial.json'
                mat = json.loads((Path('portrait')/texture).read_bytes())
                self.assertEqual(set(mat['textures']),{'base_color','normal','metallic_roughness'})
                for ref in mat['textures'].values():
                    image = json.loads((Path('portrait')/ref).read_bytes())['source']
                    self.assertEqual((Path('portrait')/image).read_bytes(),(Path('first')/image).read_bytes())

    def test_join_on_unequal_neck_loops(self):
        def ring(size, above):
            a = np.arange(size)*2*np.pi/size
            v = np.zeros((size*2, 12), np.float32)
            v[:size, :3] = np.column_stack([np.cos(a), -np.ones(size), np.sin(a)])
            v[size:, :3] = v[:size, :3]*[1, -1, 1]
            tri = []
            for i in range(size):
                j = (i+1) % size
                tri.extend([(i, j, i+size), (i+size, j, j+size)])
            return face_graft.Rim(v, np.asarray(tri), (v[:, 1] > 0) == above, v[:, 1], 0.)

        low, high = ring(11, False), ring(16, True)
        samples = np.union1d(low.s[:-1], high.s[:-1])
        boundary = np.zeros((len(samples), 6))
        boundary[:, 0] = np.arange(len(samples))
        for rim in (low, high):
            extra = []
            tris = rim.close(samples, boundary, extra, 100, 0)
            edges = [(int(extra[b-100][0]), int(extra[c-100][0])) for _, b, c in tris if b >= 100]
            self.assertEqual(sorted(tuple(sorted(pair)) for pair in edges),
                             sorted(tuple(sorted((i, (i+1) % len(samples)))) for i in range(len(samples))))

    @unittest.skipUnless(all((face_models.HOME / file).is_file() for file in
                             ('gnm_head.npz', 'gnm_openxr_head.npz')), 'GNM weights not installed')
    def test_import_keeps_rig_clothes_and_animation(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            # A single skin section spans head and torso. Even a high collar
            # fully weighted to Head must survive the cut.
            angles = np.arange(16)*np.pi/8
            v = np.zeros((52, 12), '<f4')
            tri = []
            for level, y in enumerate([1.51, 1.59, 1.80]):
                base = 16*level
                v[base:base+16, :3] = np.column_stack([.06*np.cos(angles), np.full(16, y), .06*np.sin(angles)])
                if level:
                    for i in range(16):
                        a, b = base+i, base+(i+1)%16
                        tri.extend([(a-16, b-16, a), (a, b-16, b)])
            v[48:51, :3] = [[-.10, 1.5, 0], [.10, 1.6, .05], [.10, 1.7, -.06]]
            tri.append((48, 49, 50))
            sections = []
            materials = []
            with Path('test.nanemesh').open('wb') as f:
                f.write(face_graft.MESH.pack(b'VCRMESH', 1, 48, len(v), len(tri)*3, 2, 0))
                for slot, (name, start, count) in enumerate([('skin', 0, 192), ('parka', 192, 3)]):
                    f.write(face_graft.PART.pack(start, count, slot, 0))
                    filename = name+'.nanematerial.json'
                    materials.append(filename)
                    Path(filename).write_text('{}')
                    sections.append(dict(name=name, material_index=slot, material=filename,
                                         first_index=start, index_count=count))
                v.tofile(f)
                np.asarray(tri, '<u4').tofile(f)
            weights = np.zeros(len(v), face_graft.SKIN)
            weights['w'][:, 0] = 1
            weights['j'][:, 0] = 2
            with Path('test.naneskin').open('wb') as f:
                f.write(face_graft.RIG.pack(b'VCRSKIN', 1, 4, len(v), 0, 0, 0))
                for j, (name, y) in enumerate([(b'Hips', .9), (b'Neck', 1.52), (b'Head', 1.57), (b'Extra', 1.7)]):
                    f.write(struct.pack('<I', len(name)) + name)
                    f.write(struct.pack('<i10f', j-1, 0, y, 0, 0, 0, 0, 1, 1, 1, 1))
                    bind = np.eye(4, dtype='<f4')
                    bind[3, 1] = -y
                    bind.tofile(f)
                weights.tofile(f)
            src = Path('test.naneasset.json')
            src.write_text(json.dumps(dict(mesh='test.nanemesh', skeleton='test.naneskin', geometry={},
                                           materials=materials, submeshes=sections,
                                           animations=[dict(name='idle', path='idle.naneanim')])))
            Path('idle.naneanim').write_bytes(b'unchanged binary clip')
            original = face_graft.Model(src)
            face_graft.build(dict(body=str(src), skin=[.8, .6, .5], eyes=[.2, .3, .4], hair=[.1]*3))
            game = face_graft.Model(Path('graft/game.naneasset.json'))
            studio = face_graft.Model(Path('graft/studio.naneasset.json'))
            self.assertEqual(original.records, game.records)
            self.assertEqual(game.records, studio.records[:4])
            self.assertEqual(len(studio.records), 4+71)
            self.assertEqual(game.doc['animations'], original.doc['animations'])
            self.assertEqual(Path('graft/idle.naneanim').read_bytes(), Path('idle.naneanim').read_bytes())
            np.testing.assert_array_equal(game.v[game.tris(1)], v[original.tris(1)])
            np.testing.assert_array_equal(game.weights[game.tris(1)], weights[original.tris(1)])
            np.testing.assert_array_equal(game.v, studio.v)
            np.testing.assert_array_equal(game.weights, studio.weights)
            np.testing.assert_allclose(game.weights['w'].sum(1), 1., atol=1.e-6)
            cut = face_graft.anatomy(original)[3]
            seam = game.v[np.isclose(game.v[:, 1], cut, rtol=0., atol=1.e-7)]
            self.assertGreater(len(seam), 16)
            np.testing.assert_allclose(np.linalg.norm(seam[:, 8:11], axis=1), 1., atol=1.e-6)
            np.testing.assert_allclose((seam[:, 8:11]*seam[:, 3:6]).sum(axis=1), 0., atol=1.e-6)
            self.assertNotIn('morphs', game.doc)
            self.assertEqual(struct.unpack_from('<II', Path('graft/face.nanemorph').read_bytes(), 8), (71, 4))
            # The fitted skin can be different from the reusable portrait.
            # Editing shape again must keep that skin and the original clips.
            Path('graft').rename('saved')
            skin = Path('saved/portrait_skin.nanematerial.json')
            data = json.loads(skin.read_bytes())
            data['pbr']['roughness'] = .31
            data['textures']['normal'] = 'textures/detail.nanetexture.json'
            skin.write_text(json.dumps(data))
            Path('saved/textures').mkdir()
            Path('saved/source').mkdir()
            Path('saved/textures/detail.nanetexture.json').write_text(json.dumps(dict(source='source/detail.png')))
            Path('saved/source/detail.png').write_bytes(b'fitted normal')
            fitted_hair = Path('saved/portrait_basehair.nanematerial.json')
            fitted_hair.write_text(json.dumps(dict(alpha_mode='opaque', surface_layer=4)))
            face_graft.build(dict(body=str(src), previous='saved/portrait/head.naneasset.json',
                                  seed=29, blend=.1, hair=[.1]*3))
            self.assertEqual((Path('graft')/skin.name).read_bytes(), skin.read_bytes())
            self.assertEqual(Path('graft/source/detail.png').read_bytes(), b'fitted normal')
            hair = json.loads(Path('graft/portrait_basehair.nanematerial.json').read_bytes())
            self.assertEqual((hair['alpha_mode'], hair['surface_layer']), ('mask', 4))
            self.assertEqual(Path('graft/idle.naneanim').read_bytes(), b'unchanged binary clip')

    def test_seed_repeats_and_preserves_the_fitted_shape(self):
        base = np.linspace(-1., 1., 253, dtype=np.float32)
        base[172] = -37.1  # A fitted eye coordinate can exceed the variation range.
        recipe = dict(seed=1728, blend=1.)
        seeded, _ = face_identity.identity(base, recipe)
        other, _ = face_identity.identity(base, dict(seed=42, blend=1.))
        repeat, _ = face_identity.identity(np.zeros(253), recipe)
        self.assertGreater(np.linalg.norm(seeded[:170] - other[:170]), 1.)
        np.testing.assert_array_equal(seeded, repeat)
        offsets = np.zeros(253)
        offsets[[2, 170, 252]] = [1., .3, -.6]
        values, saved = face_identity.identity(base, dict(seed=1728, blend=.5, adjustments=offsets))
        np.testing.assert_allclose(values, (base + seeded)*.5 + offsets, atol=2.e-6)
        restored, _ = face_identity.identity(saved['base'], saved)
        np.testing.assert_array_equal(restored, values)
        original, _ = face_identity.identity(saved['base'], {})
        np.testing.assert_array_equal(original, base)

    def test_reject_invalid_identity_data(self):
        for options in (dict(blend=float('nan')), dict(seed=-1), dict(seed=2**31),
                        dict(seed=1.5), dict(adjustments=[0.] * 252), dict(adjustments=[4.] * 253)):
            with self.assertRaises(ValueError):
                face_identity.identity(np.zeros(253), options)
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / face_identity.FILENAME
            file.write_text('{"schema":"other"}', encoding='utf8')
            with self.assertRaisesRegex(ValueError, 'version'):
                face_identity.previous_base(file.parent, None, None, None, None)

    @unittest.skipUnless(all((face_models.HOME / file).is_file() for file in
                             ('gnm_head.npz', 'gnm_openxr_head.npz')), 'GNM weights not installed')
    def test_legacy_studio_head_round_trip(self):
        import face_portrait
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            source = Path('older')
            changed = Path('seeded')
            restored = Path('reset')
            colors = dict(skin=[.8, .6, .5], hair=[.1, .1, .1], eyes=[.2, .4, .5])
            with patch.object(face_portrait, 'OUT', source):
                face_portrait.create(dict(colors, seed=101, blend=.7))
            (source / face_identity.FILENAME).unlink()  # Simulate a pre-recipe head.
            skin = source / 'portrait_skin.nanematerial.json'
            descriptor = json.loads(skin.read_bytes())
            descriptor['pbr']['roughness'] = .47
            descriptor['textures']['normal'] = 'detail.nanetexture.json'
            skin.write_text(json.dumps(descriptor))
            (source / 'detail.nanetexture.json').write_text(json.dumps(dict(source='detail.nanetex')))
            (source / 'detail.nanetex').write_bytes(b'authored normal map')
            (source / 'unrelated.txt').write_text('other character')
            with patch.object(face_portrait, 'OUT', changed):
                face_portrait.create(dict(colors, previous=str(source / 'head.naneasset.json'), seed=42, blend=1))
            with patch.object(face_portrait, 'OUT', restored):
                face_portrait.create(dict(colors, previous=str(changed / 'head.naneasset.json'), blend=0))

            def positions(path):
                # The skin comes first and shares the same packed UV indices across identities.
                return np.fromfile(path / 'head.nanemesh', '<f4', count=8192*12,
                                   offset=40 + 5*24).reshape(-1, 12)[:, :3]
            self.assertGreater(np.max(abs(positions(changed) - positions(source))), .002)
            np.testing.assert_allclose(positions(restored), positions(source), atol=2.e-6)
            for texture in ('portrait_skin.png', 'portrait_eye.png', 'portrait_basehair.png',
                            skin.name, 'detail.nanetexture.json', 'detail.nanetex'):
                self.assertEqual((changed / texture).read_bytes(), (source / texture).read_bytes())
                self.assertEqual((restored / texture).read_bytes(), (source / texture).read_bytes())
            self.assertFalse((changed / 'unrelated.txt').exists())

    def test_models_checked_before_inference(self):
        self.assertTrue(callable(Interpreter))
        with tempfile.TemporaryDirectory() as folder, patch.object(face_models, 'HOME', Path(folder)):
            with self.assertRaisesRegex(ValueError, 'Missing'):
                face_models.verified('glr.json')
            (Path(folder) / 'glr.json').write_bytes(b'{}')
            with self.assertRaisesRegex(ValueError, 'Corrupt'):
                face_models.verified('glr.json')

    def test_pose_is_separate_from_expression(self):
        rng = np.random.default_rng(7)
        points = rng.normal(0., .04, (200, 3))
        pose = 1540 * np.array([[.8, 0.], [0., -1.], [.6, 0.]])
        offset = np.array([112., 120.])
        pixels = points @ pose + offset
        pixels[0] += 30.
        confidence = np.ones(len(points))
        confidence[0] = 0.
        projection, shift = camera(points, pixels, confidence)
        np.testing.assert_allclose(projection, pose, atol=1e-5)
        np.testing.assert_allclose(shift, offset)
        delta = pixels - (points @ projection + shift)
        np.testing.assert_allclose(unproject_delta(delta, projection) @ projection, delta, atol=1e-8)

    def test_gaps_and_calibration(self):
        class Fit:
            names = ['jaw_drop']
            weights = np.zeros(1)

            def calibrate(self, samples):
                self.reference = samples[0][0]

            def solve(self, value, confidence, dt):
                return [value - self.reference]

        fit = Fit()
        times = np.array([0., .05, .1, .35, .6, .8])
        samples = [(.1, 1), None, (.9, 1), None, (.7, 1), None]
        with patch.object(face_video, 'progress'):
            solved = face_video.solve(fit, times, samples, 0.)
            np.testing.assert_allclose(solved[:, 0], [0., .4, .8, 0., .6, 0.], atol=1e-8)
            with self.assertRaisesRegex(ValueError, 'neutral'):
                face_video.solve(fit, times, samples, 1.)
            with self.assertRaisesRegex(ValueError, 'No trackable'):
                face_video.solve(fit, times, [None] * len(times), 0.)

    def test_animation_file(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            times = np.array([0., .04, .11])
            values = np.array([[0., 0.], [.2, -.15], [.5, .1]])
            names = ['jaw_drop', 'lookY']
            face_video.write_morphs('face', names, times, values)
            data = Path('take.naneanim').read_bytes()
            magic, version, duration, rate, _, tracks, _, _ = struct.unpack_from('<8sIffIIII', data)
            self.assertEqual((magic, version, tracks), (b'VCRANIM\0', 1, 2))
            self.assertAlmostEqual(duration, times[-1])
            self.assertAlmostEqual(rate, 2 / times[-1], places=4)
            for i, name in enumerate(names):
                start = data.index(('morph:' + name).encode()) + len(name) + 6
                self.assertEqual(struct.unpack_from('<iIII', data, start), (-1, 3, 0, 0))
                keys = np.frombuffer(data, '<f4', 12, start + 16).reshape(-1, 4)
                np.testing.assert_allclose(keys[:, 0], times)
                np.testing.assert_allclose(keys[:, 1], values[:, i])
            with self.assertRaises(ValueError):
                face_video.write_morphs('bad', names, np.array([0., .1, .1]), values)
            with self.assertRaises(ValueError):
                face_video.write_morphs('bad', names, times, values * 3)

    def test_embedded_decoder(self):
        class Detector:
            problem = ''

            def locate(self, image):
                return None if image.mean() < 30 else (None, image.mean(), 1., None)

        with tempfile.TemporaryDirectory() as folder, patch.object(face_video, 'progress'):
            file = Path(folder) / 'test.avi'
            writer = cv2.VideoWriter(str(file), cv2.VideoWriter_fourcc(*'MJPG'), 25, (96, 96))
            try:
                self.assertTrue(writer.isOpened())
                for i in range(6):
                    writer.write(np.full((96, 96, 3), i * 40, np.uint8))
            finally:
                writer.release()
            times, samples = face_video.read_video(file, Detector())
            np.testing.assert_allclose(times, np.arange(6) / 25)
            self.assertIsNone(samples[0])
            self.assertAlmostEqual(samples[-1][0], 200, delta=2)
            image, _ = face_video.read_portrait_frame(file, .12, Detector())
            self.assertAlmostEqual(image.mean(), 120, delta=2)
            with self.assertRaises(ValueError):
                face_video.read_portrait_frame(file, 1., Detector())


if __name__ == '__main__':
    unittest.main()
