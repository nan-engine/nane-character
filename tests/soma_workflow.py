"""Offline end-to-end test. Run with Studio Python, installed GNM models and optional Kimodo NPZ."""
from contextlib import chdir
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import threading


def fixture(project, take):
    import numpy as np
    import studio
    folder = project / 'assets/characters/body'
    folder.parent.mkdir(parents=True)
    with chdir(project):
        studio.run(dict(action='body', params=dict(seed=42)))
        Path('portrait').rename(folder)
    bones = []
    with (folder / 'body.naneskin').open('rb') as f:
        f.seek(32)
        for i in range(30):
            name = f.read(struct.unpack('<I', f.read(4))[0]).decode()
            parent, *offset = struct.unpack('<i3f', f.read(16))
            f.seek(92, 1)
            bones.append(dict(name=name, parent=parent, offset=offset))
    assert [b['name'] for b in bones] == studio.SOMA['names']
    hip = bones[0]['offset'][1]
    dest = project / 'characters/motion/models/characters/body/body/kimodo'
    dest.mkdir(parents=True)
    with chdir(dest):
        if not take:
            rotations = np.zeros((61, 30, 4))
            rotations[:, :, 3] = 1
            positions = np.zeros((61, 3))
            positions[:, 1] = 1.04
            positions[:, 2] = np.linspace(0, .15, 61)
            take = dest / 'input.npz'
            np.savez(take, root_positions=positions, local_rotations_xyzw=rotations)
        studio.run(dict(action='npz', bones=bones, name='kimodo', source=str(take), gnm_hip_m=hip))
        Path('settings.json').write_text(json.dumps(dict(action='generate', gnm_hip_m=hip)))
    return dest / 'take.naneanim'


def run(exe, project, commands, screenshot=None, *, character=None):
    calls = [('soma_animation', c) if isinstance(c, dict) else c for c in commands]
    args = [exe, '--project', project, '--offline', '--validation', '--animations', '--mcp-stdio']
    if character:
        args.extend(['--character', character])
    if screenshot:
        args.extend(['--screenshot', screenshot, '--width', '1440', '--height', '900'])
    else:
        calls.append(('request_quit', dict(discard_changes=True)))
    lines = [json.dumps(dict(id=i, jsonrpc='2.0', method=m, params=a)) for i,(m,a) in enumerate(calls)]
    result = subprocess.run(args, env=dict(os.environ, NANE_OFFSCREEN_CAPTURE='1', SDL_AUDIODRIVER='dummy'),
        cwd=project, input=('\n'.join(lines)+'\n').encode(), capture_output=True,
        creationflags=subprocess.CREATE_NO_WINDOW, timeout=120)
    log = result.stderr.decode(errors='replace')
    replies = [json.loads(line) for line in result.stdout.splitlines() if line.startswith(b'{')]
    if result.returncode or 'VUID-' in log or 'Validation Error' in log or len(replies) != len(calls):
        raise RuntimeError((result.returncode,log[-3000:],len(replies)))
    for cmd,r in zip(calls,replies):
        if 'error' in r and not cmd[1].get('expect_error'):
            raise RuntimeError((cmd, r))
        if cmd[1].get('expect_error'):
            assert 'error' in r, cmd
    print('Studio validation OK', [v for v in log.splitlines() if 'live' in v.lower()][-2:])
    return [r.get('result') for r in replies]


def check_full_rig(exe, project):
    """Exercise the asynchronous worker, the articulated GNM rig and a fresh load."""
    import numpy as np
    # Build rotations independently of Studio's quaternion conversion.
    frames = 41
    angle = np.linspace(0, .15, frames)[:, None] * np.linspace(-1, 1, 77)[None]
    angle[:, 20] = np.linspace(0, -.85, frames)  # LeftHandIndex2
    m = np.broadcast_to(np.eye(3), (frames, 77, 3, 3)).copy()
    m[..., 0, 0] = m[..., 1, 1] = np.cos(angle)
    m[..., 0, 1], m[..., 1, 0] = -np.sin(angle), np.sin(angle)
    root = np.zeros((frames, 3))
    root[:, 1] = 1.04
    contacts = np.zeros((frames, 4), dtype=bool)
    contacts[2:14, :2] = True
    contacts[19:29, 3] = True
    source = project / 'source_77.npz'
    np.savez_compressed(source, local_rot_mats=m, root_positions=root,
                        foot_contacts=contacts[:, [0, 1, 1, 2, 3, 3]], fps=24.)
    original = source.read_bytes()
    log_file = project / 'studio77.log'
    with log_file.open('wb') as log:
        process = subprocess.Popen([exe, '--project', project, '--offline', '--validation', '--animations', '--mcp-stdio'],
            cwd=project, env=dict(os.environ, NANE_OFFSCREEN_CAPTURE='1', SDL_AUDIODRIVER='dummy'),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW)
        timeout = threading.Timer(100, process.kill)

        request_id = 0

        def rpc(method, params, notify=False):
            nonlocal request_id
            request_id += 1
            request = dict(jsonrpc='2.0', method=method, params=params)
            if not notify:
                request['id'] = request_id
            line = json.dumps(request)+'\n'
            process.stdin.write(line.encode())
            process.stdin.flush()
            if notify:
                return
            reply = json.loads(process.stdout.readline())
            assert reply['id'] == request_id and 'error' not in reply, (method, params, reply)
            return reply['result']

        def send(method='soma_animation', **args):
            schema = schemas[method]
            assert set(args) <= set(schema['properties']), (method, args)
            if method == 'soma_animation':
                assert args['action'] in schema['properties']['action']['enum']
            raw = rpc('tools/call', dict(name=method, arguments=args))
            assert not raw.get('isError') and raw['content'][0]['type'] == 'text'
            return json.loads(raw['content'][0]['text'])

        def worker(method, **args):
            state = send(method, **args)
            while state['busy']:
                time.sleep(.05)
                state = send('animation_state')
            assert not state['error'], state['error']
            return state

        try:
            timeout.start()
            hello = rpc('initialize', dict(protocolVersion='2024-11-05', capabilities={},
                                             clientInfo=dict(name='soma-test', version='1')))
            assert 'tools' in hello['capabilities']
            rpc('notifications/initialized', {}, notify=True)
            assert rpc('ping', {}) == {}
            schemas = {t['name']: t['inputSchema'] for t in rpc('tools/list', {})['tools']}
            assert all(s['type'] == 'object' for s in schemas.values())
            assert schemas['generate_take']['required'] == ['prompt']
            guide = send(action='help')
            assert 'generate_take' in guide['markdown'] and guide['topic'] == 'workflow'
            assert guide['topics'] == schemas['soma_animation']['properties']['topic']['enum']
            for topic in guide['topics']:
                page = send(action='help', topic=topic)
                if topic == 'joints':
                    assert len(page['body_joints']) == 30 and len(page['detail_joints']) == 47
                    assert 'LeftHandIndex2' in page['detail_joints']
                elif topic == 'all':
                    assert page['markdown'] == (Path(__file__).parents[1]/'docs/SOMA_ANIMATION.md').read_bytes().decode()
                else:
                    assert page['markdown'].startswith('##') and len(page['markdown']) > 100
            assert send(action='state')['supported']
            state = worker('import_soma', name='fingers', source=str(source))
            assert state['soma_joints'] == 77 and state['soma_contacts'] == frames
            edit = send(action='unbake')
            assert edit['soma_joints'] == 77 and edit['frames'] == frames
            assert len(edit['layers']) == 10 and 'LeftHandIndex4' in edit['positions']
            assert edit['fps'] == 24 and edit['recorded_contacts'] == frames
            stance = send(action='cleanup', contact_mode=1)
            assert stance['contacts'] == [['LeftFoot', 2, 13], ['RightFoot', 19, 28]]
            send(action='save', name='full')
            send(action='close')
            path = Path(worker('export_soma')['soma_output'])
            assert path.is_relative_to(project)
            with np.load(path, allow_pickle=False) as saved:
                np.testing.assert_allclose(saved['local_rot_mats'], m, atol=2e-6)
                np.testing.assert_array_equal(saved['foot_contacts'], contacts)
            check_mcp_edits(send)
            send('request_quit', discard_changes=True)
            assert process.wait(20) == 0
        finally:
            timeout.cancel()
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdout.close()
            process.stdin.close()
    log = log_file.read_text(errors='replace')
    assert 'VUID-' not in log and 'Validation Error' not in log and 'Live GPU allocations: 0' in log, log[-500:]
    result = run(exe, project, [('preview_animation', dict(name='Saved / full')), dict(action='open'),
        dict(action='seek',frame=20), dict(action='key',layer=7,joint='LeftHandIndex2',degrees=[0,0,10]),
        dict(action='undo'), dict(action='grip',layer=8,side=1,close=.8,spread=.15),
        dict(action='retime',first=8,last=18,to=29), dict(action='save',name='grip'), dict(action='close'),
        dict(action='open'), dict(action='seek',frame=31),
        dict(action='mix',name='Saved / full',mask=3,first=0,last=40),
        dict(action='match',name='Saved / full',frame=20),
        dict(action='close_loop',tail=8), dict(action='undo')])
    assert result[2]['positions']['LeftHandIndex4'] != result[3]['positions']['LeftHandIndex4']
    assert result[2]['positions'] == result[4]['positions']
    assert result[5]['positions']['RightHandIndex4'] != result[2]['positions']['RightHandIndex4']
    assert result[6]['frames'] == frames + 11 and result[6]['positions'] == result[10]['positions']
    assert result[11]['layers'][-1]['tracks'] == 6+22
    assert result[12]['layers'][-1]['tracks'] == 77
    assert result[13]['loop'] and result[13]['layers'][-1]['additive']
    assert result[13]['seam']['angle_deg'] < .001 and result[13]['seam']['velocity_m_s'] < .001
    assert result[14]['seam'] == result[12]['seam']
    assert source.read_bytes()==original
    print('SOMA-77 matrices, animated fingers and foot contacts passed')


def check_mcp_edits(send):
    """Verify saved keys, channels and events with read-only MCP calls."""
    send('preview_animation', name='Saved / kimodo')
    send(action='unbake')
    layer = send(action='add', name='Torso accent', additive=True)['layer']
    send(action='key', frame=15, joint='Chest', degrees=[0, 12, 0], radius=6)
    send(action='cleanup', enabled=True, placement=1, lock=1)
    send(action='event', frame=15, name='latch', kind=2)
    send(action='layer', frame=10, key_weight=.75)
    send(action='contact', first=3, last=7, foot=0, planted=False)
    send(action='goal', joint='RightHand', frame=13, first=11, last=18, degrees=[0, 10, 0])
    before = send(action='seek', frame=15)
    take = send(action='save', name='walk_accent')
    assert not take['dirty'] and send(action='close')['selected'] == take['saved']
    send(action='open')
    reopened = send(action='seek', frame=15)
    assert reopened['positions'] == before['positions'] and not reopened['dirty']
    assert reopened['contacts'] == before['contacts']

    def inspect(section, **args):
        return send(action='inspect', section=section, layer=layer, **args)

    assert inspect('layer')['goals'][0]['joint'] == 'RightHand'
    assert inspect('events')['items'][0]['name'] == 'latch'
    assert inspect('contacts')['items'] == [dict(index=0, first=3, last=7, foot=0, planted=False)]
    assert inspect('settings')['cleanup']['placement'] == 1
    assert inspect('fade')['items'][0]['value'] == .75
    assert inspect('orientation', index=0)['items'][0]['frame'] == 13
    assert inspect('target', index=0)['total'] == 1
    assert inspect('translation', joint='Hips')['total'] == 0
    head = inspect('rotation', joint='Chest', frame=14, limit=8)
    tail = inspect('rotation', joint='Chest', frame=15, offset=head['next'])
    assert head['total'] == 13 and head['next'] == 8 and tail['next'] is None
    assert [k['frame'] for k in head['items']+tail['items']] == list(range(9, 22))
    assert head['items'][6]['value'] == tail['value']
    after = send(action='state')
    for k in ('dirty', 'layer', 'joint', 'positions', 'frame', 'keys'):
        assert reopened[k] == after[k], k
    send(action='close')
    print('MCP discovery, edit, save, reopen and read-only curve inspection passed')


def check(exe,project,take=None,screenshot=None):
    src = fixture(project,take)
    old = src.read_bytes()
    select = ('preview_animation',dict(name='Saved / kimodo'))
    opening = [select,dict(action='unbake')]
    actions = [
        *opening, dict(action='reduce',all=True,mm=1,degrees=.3),
        dict(action='add',name="Torso"), dict(action='key',frame=0,joint='Chest',degrees=[0,0,0]),
        dict(action='key',frame=12,joint='Chest',degrees=[2,15,0]),
        dict(action='layer',key_weight=.8),dict(action='undo'),dict(action='redo'),
        dict(action='goal',joint='RightHand',frame=12,first=9,last=16),
        dict(action='goal',index=0,frame=13,target=[-.38,1.1,.2]),
        dict(action='cleanup',lock=1,placement=1),
        dict(action='warp',first=0,last=20,target=[0,1,1.2],yaw=10),
        dict(action='event',name='reload',frame=9,kind=2,payload='magazine'),
        dict(action='close',expect_error=True),dict(action='key',joint='Face',expect_error=True),
        dict(action='save',name='edited'),dict(action='close')]
    replies=run(exe,project,actions)
    initial = replies[1]
    assert len(initial['layers'])==7 and initial['keys']>30
    assert replies[2]['keys']<initial['keys']
    assert replies[11]['after']['slide_m_s'] < replies[11]['before']['slide_m_s']
    assert replies[11]['after']['penetration_m'] < .001
    assert replies[7]['keys']+1==replies[8]['keys']
    assert replies[16]['events']==1 and not replies[16]['dirty']
    assert replies[17]['selected']=='Saved / edited'
    assert src.read_bytes()==old
    print('Keys',initial['keys'],'->',replies[2]['keys'],'contact intervals',len(initial['contacts']))
    print('Cleanup',replies[11]['before'],replies[11]['after'])
    saved = src.parent.parent/'edited'
    snapshot = {p:p.read_bytes() for p in saved.iterdir()}
    reopened=run(exe,project,[
        ('preview_animation',dict(name='Saved / edited')),dict(action='open'),dict(action='seek',frame=9),
        dict(action='match',name='Saved / kimodo',frame=10),dict(action='close',discard_changes=True),
        dict(action='new',fps=24,frames=49),dict(action='key',joint='Hips',position=[0,1,0],frame=0),
        dict(action='key',joint='Hips',position=[0,1,.5],frame=48),dict(action='seek',frame=24),
        dict(action='save',name='edited'),dict(action='close')])
    assert reopened[1]['keys']==replies[16]['keys'] and reopened[1]['events']==1
    assert reopened[2]['positions']==replies[16]['positions']
    assert len(reopened[3]['layers'])==9
    assert abs(reopened[8]['positions']['Hips'][2]-.25)<1e-5 and reopened[9]['saved']=='Saved / edited_2'
    assert src.read_bytes()==old and all(p.read_bytes()==v for p,v in snapshot.items())
    edits=run(exe,project,[*opening,dict(action='contact',first=0,last=3,foot=0,planted=False),
        dict(action='mix',name='Saved / edited',mask=4,additive=True,first=6,last=24),
        dict(action='pose',mirror=True),dict(action='layer',interpolation=1),
        dict(action='key',joint='LeftHand',degrees=[10,5,2],frame=10),
        dict(action='move_key',frame=10,to=14),dict(action='undo'),dict(action='redo'),
        dict(action='seek',frame=14),dict(action='view',page=1,com=True),
        dict(action='key',joint='Hips',position=[.25,1,.6],radius=4,frame=21),
        dict(action='seek',frame=19),dict(action='undo'),dict(action='redo'),
        dict(action='platform',foot=1),dict(action='platform',index=0,slope_z=.12),
        dict(action='platform',index=0,width=-1,expect_error=True),dict(action='delete_platform',index=0),
        dict(action='retime',first=10,last=25,to=40),dict(action='undo'),dict(action='redo'),
        dict(action='save',name='retimed'),dict(action='close'),dict(action='open'),dict(action='seek',frame=28),
        dict(action='extract_ik',all=True,first=3,last=28),dict(action='goal',index=0,degrees=[5,7,0],frame=15),
        dict(action='move_target',index=0,frame=15,to=33),dict(action='layer',key_weight=.7,frame=4),
        dict(action='move_fade',frame=4,to=9),dict(action='event',frame=7,name='latch'),
        dict(action='move_event',index=0,to=11),
        dict(action='goal',joint='RightHand',frame=8),
        dict(action='move_target',index=4,frame=8,to=17)])
    assert edits[3]['layers'][-1]['tracks']==6 and edits[3]['layers'][-1]['additive']
    assert edits[5]['layers'][-1]['interpolation']==1
    assert edits[9]['positions']==edits[10]['positions']
    assert edits[13]['positions']!=edits[14]['positions'] and edits[13]['positions']==edits[15]['positions']
    assert abs(edits[17]['platforms'][0]['slope_z']-.12)<1e-6 and not edits[19]['platforms']
    assert edits[20]['frame']==28 and edits[20]['frames']==edits[21]['frames']+15
    assert edits[20]['positions']==edits[22]['positions']==edits[26]['positions']
    assert len(edits[27]['targets'])==4 and edits[27]['targets'][0]['orientations']==26
    assert edits[29]['frame']==33 and edits[31]['frame']==9 and edits[33]['frame']==11
    assert edits[29]['targets'][0]['last']==33
    assert edits[35]['targets'][4]['first']==edits[35]['targets'][4]['last']==17
    if screenshot:
        run(exe,project,[*opening,dict(action='reduce',all=True),dict(action='seek',frame=14),
            dict(action='cleanup',lock=1,placement=1),dict(action='view',page=1,com=True)],screenshot)
    check_full_rig(exe,project)
    print('SOMA workflow passed')


if __name__=='__main__':
    exe=Path(sys.argv[1]).resolve()
    sys.path.insert(0,str(exe.parent/'character_studio/motion'))
    with tempfile.TemporaryDirectory(prefix='nane-soma-test-') as tmp:
        check(exe,Path(tmp).resolve(),Path(sys.argv[2]).resolve() if len(sys.argv)>2 else None,
              Path(sys.argv[3]).resolve() if len(sys.argv)>3 else None)
