"""Run Character Studio via its public MCP stdio transport on disposable models."""
from contextlib import chdir, contextmanager
from pathlib import Path
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time


@contextmanager
def session(exe, project, actor):
    args = [exe, '--project', project, '--character', actor, '--offline',
            '--mcp-stdio', '--width', '1440', '--height', '900', '--validation']
    env = dict(os.environ, NANE_OFFSCREEN_CAPTURE='1', SDL_AUDIODRIVER='dummy',
               VK_LAYER_ENABLES='VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT')
    with tempfile.TemporaryFile() as log, subprocess.Popen(
            args, cwd=project, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
            creationflags=subprocess.CREATE_NO_WINDOW, env=env) as process:
        sequence = 0

        def rpc(name='groom', reject=False, **arguments):
            nonlocal sequence
            sequence += 1
            message = dict(jsonrpc='2.0', id=sequence, method='tools/call',
                           params=dict(name=name, arguments=arguments))
            if name == 'tools/list':
                message.update(method=name, params={})
            process.stdin.write(json.dumps(message).encode()+b'\n')
            process.stdin.flush()
            for line in process.stdout:
                if line.startswith(b'{'):
                    reply = json.loads(line)
                    assert sequence == reply['id'], reply
                    assert ('error' in reply) == reject, (name, arguments, str(reply)[:700])
                    return reply['error' if reject else 'result']
            raise RuntimeError(f'Studio stopped during {arguments.get("action", name)}')

        watchdog = threading.Timer(350, process.kill)
        watchdog.start()
        try:
            yield rpc
            assert rpc('request_quit', discard_changes=True)['quitting']
            assert process.wait(45) == 0
        finally:
            watchdog.cancel()
            watchdog.join()
            if process.poll() is None:
                process.kill()
                process.wait()
            log.seek(0)
            text = log.read().decode(errors='replace')
            if process.returncode:
                print(text[-2400:], file=sys.stderr)
            for line in text.splitlines():
                assert 'VUID-' not in line and 'Validation Error' not in line, line
                if 'Live GPU allocations:' in line:
                    assert 'Live GPU allocations: 0 ' in line, line


def edit(exe, project, actor):
    original = actor.read_bytes()
    with session(exe, project, actor) as rpc:
        assert 'groom' in [t['name'] for t in rpc('tools/list')['tools']]
        assert 'upper_lashes' in rpc(action='schema')['zones']
        assert rpc(action='state')['design'] is None
        rpc(action='open', preset='side_part')
        rpc(action='add', settings=dict(id='extra', zone='moustache', length_mm=11))
        rpc(action='drop', layer='extra')
        rpc(action='set', settings=dict(quality=0, followers=0))
        base = rpc(action='state')['design']
        rpc(action='set', reject=True, layer='scalp', settings=dict(density=-1))
        assert rpc(action='state')['design'] == base
        r = rpc(action='inspect', layer='scalp', limit=2)
        assert r['matched'] > 20 and len(r['guides']) == 2
        guide = r['guides'][0]
        patch = dict(guide=guide['guide'], offset_mm=[3, 6, 1], width=1.4, pin=True)
        changed = rpc(action='edit', layer='scalp', edit=patch)['design']
        assert rpc(action='undo')['design'] == base
        assert rpc(action='redo')['design'] == changed
        g, = rpc(action='inspect', layer='scalp', guide=patch['guide'])['guides']
        assert g['root_mm'] == guide['root_mm'] and g['width_mm'] > guide['width_mm']
        assert rpc(action='cancel')['cancelled']
        assert actor.read_bytes() == original
        # Tied locks pin both ends. Catch residual stretching near the
        # root on both the template and the fitted Body head.
        rpc(action='open', preset='low_pony')
        fitted = rpc(action='simulate', steps=16)
        assert fitted['max_stretch'] < .01, fitted['max_stretch']
        assert rpc(action='inspect', layer='scalp', guide=100000)['guides'][0]['kind'] == 'tail'
        rpc(action='set',settings={'fibers':7,'fiber_distance_m':2.4,'tressfx':True})
        moving=rpc(action='preview')['metrics']
        assert moving['runtime_fibers']==moving['tressfx_guides']*7+moving['attached_fibers']>0
        macro=rpc(action='view',distance=.18)
        assert abs(macro['distance']-.18)<.001 and macro['camera_distance']>.34 and macro['vertical_fov']<24
        assert abs(rpc(action='view',distance=.65)['vertical_fov']-34)<.001
        assert rpc(action='cancel')['cancelled']
        rpc(action='open', preset='single_braid')
        rpc(action='set', settings=dict(quality=0, wind=5, tressfx=True))
        result = rpc(action='simulate')
        assert result['counts']['scalp'] and result['counts']['chin'] and result['contacts']
        preview = rpc(action='preview')
        assert preview['metrics']['tressfx_guides'] == 1 and not preview['published']
        assert preview['metrics']['attached_fibers']>0
        assert rpc(action='state')['preview_current']
        kept = rpc(action='state')
        for mode in ['mesh', 'motion', 'full']:
            assert rpc(action='display', mode=mode, fiber_fraction=.5)['preview_current']
            stage = rpc(action='state')
            assert stage['display']['mode']==mode and stage['display']['fiber_fraction']==.5
            assert stage['design']==kept['design'] and stage['can_undo']==kept['can_undo']
        rpc(action='display', mode='unknown', reject=True)
        rpc(action='display', mode='mesh', fiber_fraction=-1, reject=True)
        rpc(action='display', mode='full', fiber_fraction=1.5, reject=True)
        assert rpc(action='display', mode='full')['fiber_fraction']==1
        rpc(action='view', reject=True, lighting='missing')
        rpc(action='view', reject=True, panel='unknown')
        view = rpc(action='view', focus=result['origin_m'], yaw=141, distance=.68,
                   lighting='rim', light_yaw=38, overlay=False, panel='simulation')
        assert view['panel'] == 'simulation'
        assert view['light_yaw'] == 38 and view['lighting'] == 'rim'
        frame = rpc(action='capture')
        for _ in range(300):
            if not frame['pending']:
                break
            time.sleep(.04)
            frame = rpc(action='capture_state')
        assert frame['ready'], frame
        shot = Path(frame['path'])
        assert shot.read_bytes().startswith(b'\x89PNG')
        assert actor.read_bytes() == original
        assert not rpc(action='restore')['preview']
        design = rpc(action='set', layer='scalp', settings=dict(pitch_mm=110))['design']
        stats = rpc(action='bake')
        assert rpc(action='view')['lighting'] == 'studio'
        assert stats['baked'] and not stats['published'] and stats['metrics']['texture_block_bytes']
        assert actor.read_bytes() == original
        assert rpc('save_character')['saved']
    assert not shot.exists()
    return design


def template(exe, project):
    actor = project/'characters/warden_kane.nanechar.json'
    actor.parent.mkdir()
    shutil.copyfile(exe.parent/'character_studio/examples/characters'/actor.name, actor)
    saved = edit(exe, project, actor)
    with session(exe, project, actor) as rpc:
        assert rpc(action='open')['design'] == saved
        assert not rpc(action='remove')['baked']
        assert rpc('save_character')['saved']
        assert rpc(action='state')['design'] is None


def body(exe, project):
    sys.path.insert(0, str(exe.parent/'character_studio/motion'))
    import face_models
    if any(not (face_models.HOME/name).is_file() for name in
           ('gnm_body.npz', 'gnm_head.npz', 'gnm_openxr_head.npz')):
        print('GNM Body models are not installed. This offline check requires those models.')
        return 77
    import studio
    folder = project/'assets/characters/body'
    folder.parent.mkdir(parents=True)
    with chdir(project):
        studio.run(dict(action='body', params=dict(seed=42)))
        Path('portrait').rename(folder)
    actor = folder/'body.naneasset.json'
    saved = edit(exe, project, actor)

    def game():
        model = json.loads(actor.read_bytes())
        assert 'studio_groom' not in model
        assert 'groom_source_' not in json.dumps(model)
        assert (folder/model['mesh']).is_file() and (folder/model['skeleton']).is_file()
        fx = model.get('tressfx', {})
        if fx.get('bindings'):
            assert 0 < len(fx['contacts']) <= 32
            first = fx['bindings'][0]['first_vertex']
            stop = fx['first_vertex'] + fx['guides'] * fx['particles'] * 2 * (1 + fx['followers'])
            for sphere in fx['contacts']:
                assert 0 <= sphere['vertex'] < model['geometry']['vertex_count']
                assert not first <= sphere['vertex'] < stop
                assert 0 <= sphere['inset'] <= sphere['radius'] <= .5
        return model

    def studio_path():
        return folder/json.loads((folder/'body.studio.json').read_bytes())['active']

    before = game()
    orm = 'portrait_skin_metallic_roughness.png'
    roughness_source = 'groom_source_roughness.png'
    assert json.loads(studio_path().read_bytes())['studio_groom']['roughness_base']
    assert (studio_path().parent/roughness_source).read_bytes() != (studio_path().parent/orm).read_bytes()
    assert len(before['tressfx']['bindings']) == 1 and before['prebaked_lods']
    assert len(before['tressfx']['bindings'][0]['bands']) == 3 and before['tressfx']['fibers']>0
    assert before['tressfx']['attached'][0]['fibers']>0
    assert before['geometry']['vertex_count'] < json.loads(studio_path().read_bytes())['geometry']['vertex_count']
    with session(exe, project, actor) as rpc:
        assert rpc(action='state')['design'] == saved
        rpc('tailoring', action='open', style='Tunic', steps=65)
        assert rpc('tailoring', action='bake')['garments'] == 1
        assert rpc('save_character')['saved']
        assert game()['tressfx']['contacts'] != before['tressfx']['contacts']
        assert rpc(action='state')['design'] == saved
        rpc('edit_gnm_body', params=dict(seed=87))
        for _ in range(1200):
            s = rpc('animation_state')
            if not s['busy']:
                break
            time.sleep(.05)
        assert not s['busy'] and not s['error'] and s['gnm_body']['seed'] == 87, s
        assert rpc('save_character')['saved']
        assert rpc(action='state')['design'] == saved
        assert 'tressfx' in game()
        assert (studio_path().parent/'tailoring.json').exists()
        original_skin = (studio_path().parent/'groom_source_skin.png').read_bytes()
        original_roughness = (studio_path().parent/roughness_source).read_bytes()
        assert (studio_path().parent/orm).read_bytes() != original_roughness
        rpc(action='open', preset='buzz')
        rpc(action='set', settings=dict(quality=0))
        stat = rpc(action='bake')['metrics']
        assert stat['triangles'] == stat['surface_triangles'] > 0
        assert rpc('save_character')['saved']
        assert 'tressfx' not in game()
        assert not (studio_path().parent/roughness_source).exists()
        assert (studio_path().parent/orm).read_bytes() == original_roughness
        rpc(action='open')
        rpc(action='remove')
        assert rpc('save_character')['saved']
        after = game()
        assert all(not p['name'].startswith('groom') for p in after['submeshes'])
        assert 'tressfx' not in after and rpc(action='state')['design'] is None
        assert (studio_path().parent/'portrait_skin.png').read_bytes() == original_skin
        assert (studio_path().parent/orm).read_bytes() == original_roughness
        assert (studio_path().parent/'tailoring.json').exists()


if __name__ == '__main__':
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix='nane-groom-workflow-') as temp:
        test = body if '--gnm' in sys.argv else template
        sys.exit(test(executable, Path(temp).resolve()))
