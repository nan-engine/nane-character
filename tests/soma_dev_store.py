"""Windows offscreen test with a synthetic rig, no project or model downloads."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from groom_workflow import session
from soma_workflow import run


def actor(model):
    # Minimal skinned triangle. One extra face channel lets the test check a
    # named facial recording with no dependency on a local video or GNM model.
    rig = json.loads((Path(__file__).parents[1] / 'scripts/motion/soma30.json').read_bytes())
    rig['offsets'][0][1] = 1.04
    bones = list(zip(rig['names'], rig['parent'], rig['offsets']))
    bones.append(('morph:jaw_drop', -1, [0., 0., 0.]))
    folder = model.parent
    folder.mkdir(parents=True)
    with (folder / 'test.naneskin').open('xb') as f:
        f.write(struct.pack('<8sIIIiII', b'VCRSKIN', 1, len(bones), 3, 0, 0, 0))
        positions = []
        for name, parent, offset in bones:
            f.write(struct.pack('<I', len(name)) + name.encode())
            f.write(struct.pack('<i10f', parent, *offset, 0, 0, 0, 1, 1, 1, 1))
            pos = offset if parent < 0 else [a+b for a, b in zip(offset, positions[parent])]
            positions.append(pos)
            f.write(struct.pack('<16f', 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, *[-v for v in pos], 1))
        f.write(struct.pack('<4H4f', 0, 0, 0, 0, 1, 0, 0, 0) * 3)
    with (folder / 'test.nanemesh').open('xb') as f:
        f.write(struct.pack('<8sIIQQII', b'VCRMESH', 1, 48, 3, 3, 1, 0))
        f.write(struct.pack('<QQII', 0, 3, 0, 0))
        for x, y in [(-.3, 0), (.3, 0), (0, 1.8)]:
            f.write(struct.pack('<12f', x, y, 0, 0, 0, 1, x+.5, y/2, 1, 0, 0, 1))
        f.write(struct.pack('<III', 0, 1, 2))
    material = 'test.nanematerial.json'
    (folder / material).write_text(json.dumps(dict(schema='nane.asset', version=1, kind='material', name='test',
        textures={}, pbr=dict(model='standard', base_color=[1, 1, 1, 1], metallic=0., roughness=.6, ambient_occlusion=1.))))
    model.write_text(json.dumps(dict(schema='nane.asset', version=1, kind='model', name='test',
        mesh='test.nanemesh', skeleton='test.naneskin', generate_lods=False,
        geometry=dict(vertex_count=3, index_count=3, index_type='uint32', primitive='triangles', vertex_stride=48),
        materials=[material], submeshes=[dict(name='test', material=material, material_index=0,
                                             first_index=0, index_count=3)])))


def facial_take(folder):
    folder.mkdir(parents=True)
    with (folder / 'take.naneanim').open('xb') as f:
        f.write(struct.pack('<8sIffIIII', b'VCRANIM', 1, .5, 2, 0, 1, 0, 0))
        for name in (b'face', b'morph:jaw_drop'):
            f.write(struct.pack('<I', len(name)) + name)
        f.write(struct.pack('<iIII8f', -1, 2, 0, 0, 0, 0, 0, 0, .5, .7, 0, 0))
    (folder / 'settings.studio.json').write_text(json.dumps(dict(action='face_video',
        name='face', tracking=dict(samples=2, missed=0))))


def check(exe, cooker, project):
    assets = project / 'assets'
    store = assets / 'store.nane'
    model = Path('actors/test.naneasset.json')
    character = assets / model
    library = Path('characters/motion/models/actors/test')
    actor(character)

    def studio(*commands):
        return run(exe, project, list(commands), character=character)[:-1]

    def catalog(action='--verify'):
        proc = subprocess.run([cooker, '--migrate-storage', project, action], cwd=project, capture_output=True,
                              timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
        if proc.returncode:
            raise RuntimeError((proc.stdout, proc.stderr))
        return json.loads(proc.stdout)['generation']

    # Stage one existing take under its old path and one migrated copy.
    studio(dict(action='new', frames=13, fps=24), dict(action='event', frame=4, name='before'),
           dict(action='save', name='legacy'), dict(action='close'))
    old = project / library / 'legacy'
    original = {p.name: p.read_bytes() for p in old.iterdir()}
    migrated = assets / library / 'migrated'
    migrated.mkdir(parents=True)
    for name, data in original.items():
        if name == 'soma77.f32':
            (migrated / 'soma77.studio.json').write_text(json.dumps(dict(xyzw_f32le_hex=data.hex())))
        else:
            (migrated / name.replace('.json', '.studio.json')).write_bytes(data)
    facial_take(assets / library / 'face')
    info = dict(format='nane_project', version=2, name='SOMA test', storage={'mode': 'dev'},
                startup_scene='scenes/editor_scene.json')
    (project / 'project.naneproject.json').write_text(json.dumps(info))
    (project / 'pack_rules.json').write_text('{"version":1,"native_access":"vfs","chunks":[]}')
    (assets / 'scenes').mkdir()
    (assets / info['startup_scene']).write_text('{"format":"nane_scene","version":1,"nodes":[]}')
    generation = catalog('--binary')
    # All input files below belong exclusively to this synthetic project.
    for folder in ('actors', 'characters', 'scenes'):
        (assets / folder).rename(project.parent / folder)
    assert catalog() == generation

    def clean():
        assert not character.exists()
        assert not [p for p in assets.rglob('*') if p.is_file() and store not in p.parents]
        assert not list((project / '.nane/work').glob('import-*'))
        if old.is_relative_to(project):
            assert {p.name for p in (project / library).iterdir()} == {'legacy'}
        else:
            assert not (project / 'characters/motion').exists()
        assert {p.name: p.read_bytes() for p in old.iterdir()} == original

    state, preview, opened, _, other, loaded, _, face = studio(
        ('animation_state', {}), ('preview_animation', dict(name='Saved / legacy')), dict(action='open'),
        dict(action='close'), ('preview_animation', dict(name='Saved / migrated')), dict(action='open'),
        dict(action='close'), ('preview_animation', dict(name='Saved / face')))
    assert not state['busy'] and not state['error'], state
    assert Path(state['document']) == character and Path(state['asset']) == model
    assert preview['playing'] and other['playing'] and opened['events'] == loaded['events'] == 1
    assert face['playing'] and face['face_tracking']['samples'] == 2, face
    clean()
    print('Both legacy and migrated takes and the face clip reopened', flush=True)

    label = 'Saved / Дубль'
    *_, before, saved, closed, reopened, _, again, _, copy, removed = studio(
        dict(action='new', frames=13, fps=24), dict(action='add', name='Accent', additive=True),
        dict(action='key', frame=6, joint='Chest', degrees=[0, 10, 0]),
        dict(action='grip', side=0, frame=6, close=.65, spread=.1),
        dict(action='cleanup', enabled=True, placement=.75, lock=.9),
        dict(action='event', name='latch', frame=6, kind=2, payload='test'),
        dict(action='seek', frame=6), dict(action='save', name='Дубль'), dict(action='close'),
        dict(action='open'), dict(action='seek', frame=6), dict(action='save', name='Дубль'),
        dict(action='close'), ('save_take', dict(name='legacy')), ('remove_animation', dict(name=label+'_2')))
    assert closed['selected'] == saved['saved'] == label and not closed['editing']
    assert reopened['keys'] == saved['keys'] > 0 and reopened['layers'] == saved['layers']
    assert reopened['soma_joints'] == 77 and any(row['name'] == 'Accent' for row in reopened['layers'])
    assert again['saved'] == label+'_2' and copy['selected'] == 'Saved / legacy_2'
    assert removed['removed_clips'] == [label+'_2'] and catalog() == generation+4
    clean()
    index = (store / 'catalog.naneidx').read_bytes()
    for key in ('settings.studio.json', 'layers.soma.studio.json', 'take.naneanim', 'soma77.studio.json'):
        assert (library / 'Дубль' / key).as_posix().encode() in index
    print('Published layered takes, details, copy and list in Dev V2', flush=True)

    # The last process must not depend on the existence of a physical library.
    (project / 'characters/motion').rename(project.parent / 'old_motion')
    old = project.parent / 'old_motion/models/actors/test/legacy'
    state, preview, opened, pose, events, settings, mixed, _, restored, selected, flat = studio(
        ('animation_state', {}), ('preview_animation', dict(name=label)), dict(action='open'),
        dict(action='seek', frame=6), dict(action='inspect', section='events'),
        dict(action='inspect', section='settings'), dict(action='mix', name='Saved / legacy_2', first=0, last=12),
        dict(action='close', discard_changes=True), ('restore_animation', dict(name=label+'_2')),
        ('preview_animation', dict(name='Saved / legacy_2')), dict(action='unbake'))
    assert 'Saved / legacy' not in state['clips']
    assert state['clips'].count(label) == 1 and label+'_2' not in state['clips']
    assert preview['selected'] == label and preview['playing'] and preview['soma_joints'] == 77
    assert not preview['error'] and opened['layers'] == saved['layers'] and opened['keys'] == saved['keys']
    assert pose['positions'] == before['positions'] and pose['contacts'] == before['contacts']
    assert events['items'][0]['name'] == 'latch' and events['items'][0]['payload'] == 'test'
    assert settings['cleanup']['placement'] == .75 and len(mixed['layers']) > len(opened['layers'])
    assert label+'_2' in restored['clips'] and selected['playing'] and flat['events'] == 1
    assert catalog() == generation+5
    clean()
    print('Restart, poses, settings, events, SOMA-77, mixing and restore passed')

    # Remove write eligibility after Studio has opened the synthetic project.
    # A failed publication must discard staging and leave the edit recoverable.
    manifest = project / 'project.naneproject.json'
    paused = project.parent / 'paused.json'
    with session(exe, project, character) as rpc:
        rpc('soma_animation', action='new', frames=13, fps=24)
        edited = rpc('soma_animation', action='key', frame=5, joint='Chest', degrees=[0, 5, 0])
        manifest.rename(paused)
        try:
            error = rpc('soma_animation', action='save', reject=True)
            assert 'publish motion take' in error['message'], error
        finally:
            paused.rename(manifest)
        assert rpc('soma_animation', action='state')['dirty'] and edited['dirty']
        assert catalog() == generation+5
        clean()
        rpc('soma_animation', action='close', discard_changes=True)
    print('Failed publication left catalog, workspace and edit intact')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='nane-soma-store-') as tmp:
        check(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(tmp).resolve() / 'project')
