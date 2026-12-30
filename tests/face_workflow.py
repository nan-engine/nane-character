"""Offline tests for the private CPU worker. No downloads or personal media."""
from contextlib import chdir
import json
from pathlib import Path
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, sys.argv.pop(1))
import face_video
import face_models
import face_identity
import face_graft
import gnm_body
import tailor_fit
import tailor_pose_fit
from tailor_contacts import Surface, shell_crossings
import tailor_transfer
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
                texture = next(p['material'] for p in updated.doc['submeshes'] if p['name']==key)
                mat = json.loads((Path('portrait')/texture).read_bytes())
                self.assertEqual(set(mat['textures']),{'base_color','normal','metallic_roughness'})
                for ref in mat['textures'].values():
                    image = json.loads((Path('portrait')/ref).read_bytes())['source']
                    self.assertEqual((Path('portrait')/image).read_bytes(),(Path('first')/image).read_bytes())

    def test_head_and_body_dependency_names(self):
        import face_portrait as fp
        from face_files import copy_body_material
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            fp.OUT.mkdir()
            # Old portraits use the word "surface" for their packed skin response.
            packed = dict(usage='metallic_roughness', color_space='linear',
                          source='portrait_surface.nanetex', storage='bc7')
            old = fp.OUT/'portrait_surface.nanetexture.json'
            old.write_text(json.dumps(packed))
            (fp.OUT/packed['source']).write_bytes(b'head texels')
            rgb = np.zeros((3,3,3))
            x = np.ones((3,3))
            # A conflict in the *last* slot must not leave an incomplete set.
            taken = fp.OUT/'body_surface_metallic_roughness.png'
            taken.write_bytes(b'unrelated')
            with self.assertRaisesRegex(ValueError, 'Conflicting'):
                fp.material('surface', [1]*3, 1., rgb, (x,x,x), body=True)
            self.assertEqual(taken.read_bytes(), b'unrelated')
            self.assertFalse((fp.OUT/'body_surface_base_color.png').exists())
            taken.unlink()
            body = fp.material('surface', [1]*3, 1., rgb, (x,x,x), body=True)
            material = json.loads((fp.OUT/body).read_bytes())
            for usage, ref in material['textures'].items():
                desc = json.loads((fp.OUT/ref).read_bytes())
                self.assertEqual(desc['usage'], usage)
                self.assertEqual(desc['color_space'], 'srgb' if usage=='base_color' else 'linear')
                self.assertTrue((fp.OUT/desc['source']).is_file())
            # A previously saved body can still have the old base-color name.
            source = Path('source')
            source.mkdir()
            (source/'portrait_surface.png').write_bytes(b'body texels')
            (source/old.name).write_text(json.dumps(dict(usage='base_color', color_space='srgb',
                                                        source='portrait_surface.png')))
            name = 'portrait_surface.nanematerial.json'
            (source/name).write_text(json.dumps(dict(textures=dict(base_color=old.name))))
            result = copy_body_material(source, fp.OUT, name, 'body_cached')
            desc = json.loads((fp.OUT/result).read_bytes())['textures']['base_color']
            image = json.loads((fp.OUT/desc).read_bytes())['source']
            self.assertEqual((fp.OUT/image).read_bytes(), b'body texels')
            self.assertEqual(json.loads(old.read_bytes()), packed)
            self.assertEqual((fp.OUT/packed['source']).read_bytes(), b'head texels')
            with self.assertRaisesRegex(ValueError, 'Conflicting'):
                copy_body_material(source, fp.OUT, name, 'body_cached')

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


class WardrobeTests(unittest.TestCase):
    """Two small rigs with different arm directions, helper joints and UV seams."""
    def model(self, folder, target=False, z=0., shared=False):
        root = Path(folder)
        root.mkdir()
        names = ['Root', 'Right', 'Left', 'Tip', 'Extra' if target else 'Finger']
        parents = [-1, 0, 0, 2, 0 if target else 3]
        joints = np.array([[0, 0, 0], [-.2, 0, 0], [.2, 0, 0], [.3, 0, 0], [.32, 0, 0]])
        if target:
            joints[3:] = [[.2, -.12, 0], [-.28, 0, 0]]
        v = np.zeros((9, 12), '<f4')
        v[:, 5] = v[:, 8] = v[:, 11] = 1
        v[:6, :3] = [[.2, 0, z], [.3, 0, z], [.3, .04, z],
                     [.2, 0, z], [.3, .04, z], [.2, .04, z]]
        v[:6, 6:8] = [[0, 0], [1, 0], [1, 1], [.5, 0], [.5, 1], [0, 1]]
        v[6:, :3] = [[-.2, 0, 0], [-.3, 0, 0], [-.2, .1, 0]]
        if target:
            x, y = v[:6, 0].copy(), v[:6, 1].copy()
            v[:6, 0], v[:6, 1] = .2+y, (.2-x)*1.2
            v[:6, 8:11] = [0, -1, 0]
        weights = np.zeros(len(v), face_graft.SKIN)
        weights['w'][:, 0] = 1
        weights['j'][:6, 0] = 2
        weights['j'][6:, 0] = 4 if target else 1
        if not target:
            weights['j'][1, :2] = [3, 4]
            weights['w'][1, :2] = [.7, .3]
        with (root/'test.naneskin').open('xb') as f:
            f.write(face_graft.RIG.pack(b'VCRSKIN', 1, len(joints), len(v), 0, 0, 0))
            for i, (name, parent) in enumerate(zip(names, parents)):
                f.write(struct.pack('<I', len(name))+name.encode())
                f.write(struct.pack('<i10f', parent, *(joints[i]-joints[max(0, parent)]), 0, 0, 0, 1, 1, 1, 1))
                bind = np.eye(4, dtype='<f4')
                bind[3, :3] = -joints[i]
                bind.tofile(f)
            weights.tofile(f)
        sections, materials = [], []
        with (root/'test.nanemesh').open('xb') as f:
            f.write(face_graft.MESH.pack(b'VCRMESH', 1, 48, len(v), 9, 2, 0))
            for k, (name, start, count) in enumerate([('fitted' if target else 'cloth_outer', 0, 6),
                                                      ('protected', 6, 3)]):
                f.write(face_graft.PART.pack(start, count, k, 0))
                material = name+'.nanematerial.json'
                (root/material).write_text('{}')
                materials.append(material)
                sections.append(dict(name=name, material=material, material_index=k, first_index=start, index_count=count))
            v.tofile(f)
            np.array([0, 1, 2, 3, 4, 5, 0 if shared else 6, 7, 8], '<u4').tofile(f)
        doc = dict(name=folder, geometry={}, mesh='test.nanemesh', skeleton='test.naneskin',
                   materials=materials, submeshes=sections, animations=[dict(name='idle', path='idle.naneanim')])
        (root/'idle.naneanim').write_bytes(b'original motion')
        path = root/'test.naneasset.json'
        path.write_text(json.dumps(doc))
        return path

    def test_pose_fit_protects_seams_and_preserves_palette(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            author = face_graft.Model(self.model('src'))
            target = face_graft.Model(self.model('dst', True))
            author.doc['studio_tailoring'] = 'tailoring.json'
            # Two sewn triangles, opposite lining and two extra rim corners.
            front = [[0, 1, 2], [3, 4, 5]]
            recipe = [dict(vertices=[[]]*6, triangles=front)]
            recipe += [dict(pattern=dict(slot=i, formed=i in (3, 4, 5)), vertices=[], triangles=[])
                       for i in range(1, 7)]
            self.assertEqual(tailor_pose_fit.formed_sections(recipe),
                             {'cloth_footwear', 'cloth_headwear', 'cloth_gloves'})
            (author.root/'tailoring.json').write_text(json.dumps(recipe))
            tri = np.array(front+[[6, 8, 7], [9, 11, 10], [12, 13, 1]])
            v = np.zeros((14, 12), float)
            v[:6, :3] = [[.20, 0., .006], [.23, 0., .006], [.23, .03, .006],
                         [.20, 0., .006], [.23, .03, .006], [.20, .03, .006]]
            v[6:12, :2] = v[:6, :2]
            v[12:] = v[[0, 6]]
            skin = np.zeros(len(v), face_graft.SKIN)
            skin['j'][:, :2] = [2, 3]
            skin['w'][:, 1] = np.where(v[:, 0] > .21, .9, .1)
            skin['w'][:, 0] = 1.-skin['w'][:, 1]
            part = tailor_fit.Section('cloth_trial', 0, np.arange(len(v)), tri, v, skin)
            bind = np.tile(np.eye(4)[:3], (len(target.names), 1, 1))
            fold = bind.copy()
            fold[3, 0, 3] = -.05
            obstacle = np.array([[[-1., -1., -.1], [1., -1., -.1], [0., 1., -.1]]])
            before = skin.copy()
            fitted, report = tailor_pose_fit.fit_shell(author, target, part, v, skin,
                                                        [fold, bind], lambda _: obstacle)
            self.assertGreater(report['adjusted'], 0)
            self.assertEqual(report['poses'][0]['before']['outer'], 2)
            for pose in report['poses']:
                self.assertEqual(pose['after']['outer']+pose['after']['lining'], 0)
            np.testing.assert_array_equal(skin, before)
            np.testing.assert_array_equal(fitted['j'], before['j'])
            np.testing.assert_allclose(fitted['w'].sum(1), 1., atol=1.e-6)
            np.testing.assert_array_equal(fitted[:6], fitted[6:12])
            np.testing.assert_array_equal(fitted[[0, 0, 0, 2]], fitted[[3, 12, 13, 4]])
            self.assertTrue((fitted['w'] >= 0.).all())
            skin['j'][:, 1] = 4
            fold[4] = fold[3]
            locked, info = tailor_pose_fit.fit_shell(author, target, part, v, skin, [fold], lambda _: None)
            self.assertEqual(info['adjusted'], 0)
            np.testing.assert_array_equal(locked, skin)
            with self.assertRaisesRegex(ValueError, 'matching recipe'):
                part.faces[3, 2] = 1
                tailor_pose_fit.shell_pairing(author, part)

    def test_pose_palette_guards(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            target = face_graft.Model(self.model('dst', True))
            values = np.eye(4)[:3].ravel().tolist()
            pose = dict(label='bend', skin={name: values for name in reversed(target.names)})
            self.assertEqual(tailor_pose_fit.palettes([pose], target)[0].shape, (len(target.names), 3, 4))
            for invalid in ([pose, pose], [pose]*9, [dict(pose, skin={})],
                            [dict(pose, skin=dict(pose['skin'], Root=[np.nan]*12))],
                            [dict(pose, skin=dict(pose['skin'], Root=[0.]*12))]):
                with self.assertRaises(ValueError):
                    tailor_pose_fit.palettes(invalid, target)
            metric = dict(outer=3, lining=2, edge_mm=30., peak=1.5, p95=1.1)
            improved = dict(metric, outer=0)
            for worse in (dict(metric, lining=3), dict(metric, outer=4), dict(metric, edge_mm=36.),
                          dict(metric, peak=1.9), dict(metric, p95=1.4)):
                self.assertFalse(tailor_pose_fit.accept([metric]*2, [improved, worse]))

    def test_pose_contacts_match_strict_triangle_checks(self):
        a = np.array([[0., 0., 0.], [1., 0., 0.], [0., 1., 0.]])
        b = np.array([[.25, .25, 1.], [.25, .25, -1.], [.75, .25, -1.]])
        surfaces = np.array([a+i*2. for i in range(5)])
        queries = np.array([b, a, a*.75, b+1., b+8., b+20., b+[0., 0., 1.]])
        np.testing.assert_array_equal(Surface(surfaces).crossings(queries),
                                      [True, False, False, False, True, False, False])
        self.assertTrue(Surface(b[None]).crossings(a[None])[0])
        self.assertFalse(Surface(None).crossings(queries).any())

    def test_contact_layers_and_welded_neighbours(self):
        a = [[0., 0., 0.], [1., 0., 0.], [0., 1., 0.]]
        b = [[.25, .25, 1.], [.25, .25, -1.], [.75, .25, -1.]]
        triangles = np.array([a, b]*4)
        weld = np.arange(24).reshape(-1, 3)
        # Two faces per sheet, four around the rim. Count each pair once.
        hits = shell_crossings(triangles, weld, 2)
        self.assertEqual(list(map(len, hits)), [1, 2, 4, 1, 4, 4])
        weld[1, 0] = weld[0, 0]
        self.assertFalse(len(shell_crossings(triangles, weld, 2)[0]))

    def test_weight_update_checks_both_contact_surfaces(self):
        vertices = np.array([[0., 0., .02], [1., 0., .02], [0., 1., .02],
                             [0., 0., 0.], [1., 0., 0.], [0., 1., 0.]])
        triangles = np.array([[0, 1, 2], [3, 5, 4]])
        pose = np.tile(np.eye(4)[:3], (2, 1, 1))
        pose[1, 0, 3] = .5
        skin = np.zeros(6, face_graft.SKIN)
        skin['j'][:, 1] = 1
        skin['w'][:, :2] = .5
        part = tailor_fit.Section('cloth_a', 0, np.arange(6), triangles, vertices, skin)
        layout = (np.arange(3), np.arange(3, 6), triangles[:1], np.arange(6) % 3)
        edges = np.array([[0, 1], [0, 2], [1, 2]])
        proposed = np.tile([0., 1., 0., 0.], (3, 1))
        walls = np.array([[[x, .04, -1.], [x, .04, 1.], [x, .16, -1.]] for x in (.64, 1.32)])

        def adjust(obstacles):
            return tailor_pose_fit.contact_guard(
                skin, proposed, part, vertices, layout, [pose], [Surface(obstacles)],
                np.array([True]), edges, np.array([1., 1., np.sqrt(2.)]))[0]

        # The same two cloth faces hit the first wall throughout. Even
        # unchanged cloth counts must not conceal a new hit on wall two.
        np.testing.assert_array_equal(adjust(walls[:1]), proposed)
        np.testing.assert_array_equal(adjust(walls), skin['w'][:3])

        # If a neighbouring piece moves later, the report must describe
        # the final outfit. Initial and final entries may share a baseline.
        shared = dict(contacts=dict(outer=1, lining=1, rim=0, self_pairs=[0]*6))
        rows = [dict(fold_fit=dict(faces_per_layer=1, poses=[dict(before=shared, after=shared)])), {}]
        wall_skin = skin[:3].copy()
        wall_skin['w'][:, :2] = [1., 0.]
        wall = tailor_fit.Section('cloth_b', 1, np.arange(3), triangles[:1], walls[0], wall_skin)
        initial = [(part, 'a', None, vertices, skin, False), (wall, 'b', None, walls[0], wall_skin, False)]
        shifted = wall_skin.copy()
        shifted['w'][:, :2] = [0., 1.]
        final = [initial[0], (wall, 'b', None, walls[0], shifted, False)]
        skin['w'][:, :2] = [1., 0.]
        pose[1, 0, 3] = 1.9
        target = SimpleNamespace(doc={'submeshes': []})
        tailor_pose_fit.report_contacts(target, initial, final, rows, [pose])
        values = rows[0]['fold_fit']['poses'][0]
        self.assertEqual(values['before']['contacts']['outer'], 1)
        self.assertEqual(values['after']['contacts']['outer'], 0)
        self.assertEqual(values['after']['contacts']['lining'], 0)

    def test_calibrated_update_keeps_target_data(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            source, reference, target = self.model('src', z=.004), self.model('base'), self.model('dst', True)
            old = face_graft.Model(target)
            before = {p: p.read_bytes() for p in Path('.').glob('*/*')}
            result = tailor_transfer.transfer(dict(source=source, reference=reference, target=target,
                                                   source_materials=True, link=dict(source='src')))
            self.assertEqual(result['common'], 4)
            self.assertEqual(result['sections'][0]['changed'], 6)
            self.assertEqual(result['sections'][0]['seam_mm'], 0)
            self.assertEqual(result['sections'][0]['side_swaps'], 0)
            after = face_graft.Model(Path('graft/studio.naneasset.json'))
            self.assertEqual(old.records, after.records)
            np.testing.assert_array_equal(after.weights, old.weights)
            np.testing.assert_array_equal(after.v[6:], old.v[6:])
            np.testing.assert_allclose(after.v[:6, 2], .004, atol=1.e-6)
            np.testing.assert_array_equal(after.indices, old.indices)
            self.assertEqual(after.doc['studio_transfer']['sections'], {'cloth_outer': 'fitted'})
            self.assertEqual(Path('graft/idle.naneanim').read_bytes(), b'original motion')
            self.assertTrue(all(p.read_bytes() == data for p, data in before.items()))

    def test_uncut_wardrobe_is_a_distinct_reusable_bind(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            source = face_graft.Model(self.model('src'))
            base = face_graft.Model(self.model('base', True))
            plan, _ = tailor_transfer.prepare({}, source, base)
            tailor_transfer.build_model(base, source, plan, Path('intact'), uncut=True)
            reopened = face_graft.Model(Path('intact/studio.naneasset.json'))
            self.assertEqual(reopened.doc['mesh'], 'uncut.nanemesh')
            self.assertEqual(reopened.doc['skeleton'], 'uncut.naneskin')
            self.assertEqual(reopened.records, base.records)
            np.testing.assert_array_equal(reopened.indices, base.indices)
            np.testing.assert_array_equal(reopened.weights, base.weights)

    def test_restoring_a_portrait_keeps_calibration(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            dst = face_graft.Model(self.model('dst', True))
            previous = face_graft.Model(self.model('previous', True))
            previous.names.append('morph:blink')
            previous.records.append(b'control')
            previous.doc['morphs'] = 'face.nanemorph'
            (previous.root/'face.nanemorph').write_bytes(
                struct.pack('<4sIII', b'NMR1', 1, 1, len(dst.names)) + bytes(12))
            self.assertTrue(tailor_transfer.same_bind(previous, dst))
            self.assertTrue(tailor_transfer.same_bind(dst, previous))
            previous.records[1] += b'different bind'
            self.assertFalse(tailor_transfer.same_bind(previous, dst))
            previous.weights = previous.weights.copy()
            previous.weights['j'][0, 0] = len(dst.names)
            with self.assertRaisesRegex(ValueError, 'skin joint'):
                tailor_transfer.same_bind(previous, dst)

    def test_bind_transfer_and_rejections(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            src = face_graft.Model(self.model('src'))
            dst = face_graft.Model(self.model('dst', True))
            garment = tailor_fit.section(src, 0)
            v, w, r = tailor_fit.fit(src, dst, garment)
            self.assertEqual(r['fallback_joints'], {'Finger': 'Tip'})
            self.assertEqual(np.count_nonzero(w['w'][1]), 1)
            np.testing.assert_allclose(v[:, :3], dst.v[:6, :3], atol=1.e-6)
            np.testing.assert_allclose(v[:, 8:11], dst.v[:6, 8:11], atol=1.e-6)
            for row, issue in [(0, 'split seam'), (1, 'stretched edge')]:
                bad = v.copy()
                bad[row, 1] += .6
                with self.assertRaisesRegex(ValueError, issue):
                    tailor_fit.audit(src, dst, garment, bad, w, 'test')
            for joint, issue in [(1, 'switched sides'), (99, 'invalid weight')]:
                bad = w.copy()
                bad['j'][1, 0] = joint
                with self.assertRaisesRegex(ValueError, issue):
                    tailor_fit.audit(src, dst, garment, v, bad, 'test')
            shared = face_graft.Model(self.model('shared', True, shared=True))
            plan, _ = tailor_transfer.prepare(dict(mode='bones'), src, shared)
            with self.assertRaisesRegex(ValueError, 'protected section'):
                tailor_transfer.build_model(shared, src, plan, Path('out'))
            self.assertFalse(Path('out').exists())

    def test_trimmed_target_keeps_its_openings(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            src = face_graft.Model(self.model('src'))
            src.doc.update(gnm_body={}, studio_tailoring='tailoring.json')
            src.doc['submeshes'][0]['name'] = 'surface'
            indices = src.tris(0).ravel().tolist()
            source = tailor_fit.section(src, 0, src.tris(0)[1:])
            recipe = src.root/'tailoring.json'
            recipe.write_text(json.dumps([dict(body_surface=indices)]))
            full = tailor_transfer.full_surface(src, source)
            target = tailor_fit.section(src, 0, src.tris(0)[:1, [1, 2, 0]])
            same = tailor_transfer.trimmed_cut(full, target)
            np.testing.assert_array_equal(same.ids, target.ids)
            np.testing.assert_array_equal(same.v, target.v)
            target.faces = target.faces[:, ::-1]
            with self.assertRaisesRegex(ValueError, 'target faces'):
                tailor_transfer.trimmed_cut(full, target)
            full.v[5, 6:8] = full.v[0, 6:8]
            with self.assertRaisesRegex(ValueError, 'ambiguous UV'):
                tailor_transfer.trimmed_cut(full, target)
            indices[0] = len(src.v)
            recipe.write_text(json.dumps([dict(body_surface=indices)]))
            with self.assertRaisesRegex(ValueError, 'body vertex'):
                tailor_transfer.full_surface(src, source)

    def test_conflicting_map_aborts_before_replacement(self):
        with tempfile.TemporaryDirectory() as folder, chdir(folder):
            source, target = self.model('src'), self.model('dst', True)
            for parent, part, key in [('src', 'cloth_outer', 'map'), ('dst', 'protected', 'transfer_0_base_color')]:
                root = Path(parent)
                (root/(part+'.nanematerial.json')).write_text(
                    json.dumps(dict(textures=dict(base_color=key+'.nanetexture.json'))))
                (root/(key+'.nanetexture.json')).write_text(json.dumps(dict(source=key+'.png')))
                (root/(key+'.png')).write_bytes(part.encode())
            original = {p: p.read_bytes() for p in Path('.').glob('*/*')}
            with self.assertRaisesRegex(ValueError, 'Conflicting model file'):
                tailor_transfer.transfer(dict(source=source, target=target, mode='bones', source_materials=True))
            self.assertTrue(all(p.read_bytes() == data for p, data in original.items()))
            self.assertEqual(Path('graft/transfer_0_base_color.png').read_bytes(), b'protected')
            self.assertFalse(Path('graft/studio.naneasset.json').exists())


if __name__ == '__main__':
    unittest.main()
