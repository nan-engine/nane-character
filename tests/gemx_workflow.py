"""Opt-in Windows video test. Installs GEM-X on first use. Use a short full-body clip."""

import argparse
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from groom_workflow import session
from soma_dev_store import actor
from soma_workflow import fixture, run


def check(args, project):
    exe = args.exe.resolve()
    sys.path.insert(0, str(exe.parent / 'character_studio/motion'))
    assets = project / 'assets'
    if args.cooker:
        character = assets / 'actors/test.naneasset.json'
        actor(character)
        info = {
            'format': 'nane_project',
            'version': 2,
            'name': 'GEM-X test',
            'storage': {'mode': 'dev'},
            'startup_scene': 'scenes/editor_scene.json',
        }
        (project / 'project.naneproject.json').write_text(json.dumps(info))
        (project / 'pack_rules.json').write_text('{"version":1,"native_access":"vfs","chunks":[]}')
        (assets / 'scenes').mkdir()
        (assets / info['startup_scene']).write_text('{"format":"nane_scene","version":1,"nodes":[]}')

        def catalog(action):
            subprocess.run(
                [args.cooker.resolve(), '--migrate-storage', project, action],
                cwd=project,
                check=True,
                capture_output=True,
                timeout=90,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )

        catalog('--binary')
        for folder in ('actors', 'scenes'):
            (assets / folder).rename(project.parent / folder)
    else:
        fixture(project, None)
        character = assets / 'characters/body/body.naneasset.json'

    with session(exe, project, character) as rpc:
        tools = {tool['name'] for tool in rpc('tools/list')['tools']}
        assert {'capture_gemx', 'setup_gemx', 'cancel_gemx'} <= tools
        initial = rpc('animation_state')['gemx']
        print('Adapters', initial, flush=True)
        if not initial['cuda']:
            assert 'CUDA' in rpc('setup_gemx', backend='cuda', reject=True)['message']
        rpc('capture_gemx', source=str(args.video.resolve()), duration=61, reject=True)
        if args.cancel:
            state = rpc('capture_gemx', source=str(args.video.resolve()), backend=args.backend)
            assert state['gemx']['busy']
            time.sleep(0.5)
            stopped = rpc('cancel_gemx')
            assert not stopped['busy'] and stopped['clips'] == state['clips']
            print('Cancelled before publication', flush=True)

        def worker(method, **kwargs):
            previous = ''
            state = rpc(method, backend=args.backend, **kwargs)
            while state['busy']:
                if state['notice'] != previous:
                    previous = state['notice']
                    print(previous, flush=True)
                time.sleep(0.25)
                state = rpc('animation_state')
            assert not state['error'], state['error']
            return state

        if args.setup:
            worker('setup_gemx')
        state = worker(
            'capture_gemx',
            source=str(args.video.resolve()),
            duration=args.duration,
            start=args.start,
            camera=args.camera,
            edit=not args.preview,
        )
        report = state['gemx']['selected']
        print('Captured', state['selected'], report, flush=True)
        frames = report['frames']
        assert args.backend in ('auto', report['device'])
        assert 0 < report['tracked'] <= frames and state['soma_contacts'] == frames
        assert state['soma_joints'] == 77 and state['gemx']['editing'] == (not args.preview)
        doc = rpc('soma_animation', action='unbake' if args.preview else 'state')
        assert len(doc['layers']) == 10 and doc['soma_joints'] == 77
        assert doc['frames'] == doc['recorded_contacts'] == frames
        assert doc['fps'] == 30 and not doc['loop'] and doc['contact_mode'] == 1
        print('Foot cleanup', doc['before'], doc['after'], flush=True)
        curve = {
            'action': 'inspect',
            'section': 'rotation',
            'layer': 7,
            'joint': 'LeftHandIndex2',
            'frame': frames // 2,
            'limit': 5,
        }
        before = rpc('soma_animation', **curve)['value']
        edit = rpc(
            'soma_animation',
            action='key',
            layer=7,
            frame=frames // 2,
            joint='LeftHandIndex2',
            degrees=[0, 0, 10],
        )
        after = rpc('soma_animation', **curve)['value']
        assert edit['dirty'] and after != before, (edit['dirty'], before, after)
        saved = rpc('soma_animation', action='save')['saved']
        assert saved != state['selected']
        rpc('soma_animation', action='close')

    source, original, old_curve, _, edited, reopened, new_curve, _ = run(
        exe,
        project,
        [
            ('preview_animation', {'name': state['selected']}),
            {'action': 'unbake'},
            curve,
            {'action': 'close'},
            ('preview_animation', {'name': saved}),
            {'action': 'open'},
            curve,
            {'action': 'close'},
        ],
        character=character,
    )[:-1]
    assert source['gemx']['selected'] == report and original['keys'] == doc['keys']
    import numpy as np

    np.testing.assert_allclose(old_curve['value'], before, atol=1e-6)
    np.testing.assert_allclose(new_curve['value'], after, atol=1e-6)
    assert reopened['keys'] == edit['keys'] and reopened['recorded_contacts'] == frames
    assert reopened['soma_joints'] == edited['soma_joints'] == 77
    if args.cooker:
        catalog('--verify')
        assert not [p for p in assets.rglob('*') if p.is_file() and assets / 'store.nane' not in p.parents]
        assert not (project / 'characters/motion').exists()
    else:
        with np.load(next(project.rglob('source.npz')), allow_pickle=False) as data:
            assert data['local_rot_mats'].shape == (frames, 77, 3, 3)
            assert data['gemx_raw_body_pose'].shape[1] == frames
            assert data['foot_contacts'].shape == (frames, 4)
    print('Reopened source and edited SOMA take in a fresh Studio process')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exe', type=Path)
    parser.add_argument('video', type=Path)
    parser.add_argument('--backend', default='auto')
    parser.add_argument('--camera', default='static')
    parser.add_argument('--start', type=float, default=0.0)
    parser.add_argument('--duration', type=float, default=0.0)
    parser.add_argument('--setup', action='store_true')
    parser.add_argument('--cancel', action='store_true')
    parser.add_argument('--preview', action='store_true')
    parser.add_argument('--cooker', type=Path, help='Test a binary Dev V2 actor instead of GNM')
    with tempfile.TemporaryDirectory(prefix='nane-gemx-test-') as root:
        check(parser.parse_args(), Path(root) / 'project')
