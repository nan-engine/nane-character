"""Use Cascadeur's own local script server. Never replace the current scene."""
import http.client
import json
import os
from pathlib import Path
import subprocess
import time

PORT = int(os.environ.get('CASCADEUR_MCP_PORT', '8765'))


def rpc(method, params, timeout=65):
    client = http.client.HTTPConnection('127.0.0.1', PORT, timeout=timeout)
    try:
        body = json.dumps(dict(jsonrpc='2.0', id=1, method=method, params=params))
        client.request('POST', '/mcp', body, {'Content-Type':'application/json'})
        response = client.getresponse()
        data = json.loads(response.read(4 << 20))
    finally:
        client.close()
    if 'error' in data:
        raise RuntimeError(str(data['error']))
    return data['result']


def call(name, **arguments):
    while True:
        raw = rpc('tools/call', dict(name=name, arguments=arguments))
        reply = json.loads(raw['content'][0]['text'])
        if reply.get('job') and reply.get('status') in ('pending','running','queued'):
            name, arguments = 'get_result', dict(job=reply['job'], wait=15)
            continue
        if raw.get('isError') or not reply.get('ok', True):
            raise RuntimeError(str(reply.get('error') or reply.get('errors') or reply)[:1200])
        return reply


def available():
    try:
        result = rpc('tools/list', {}, 2)
        return {'run_script','scene_info','save_scene'}.issubset(t['name'] for t in result['tools'])
    except OSError:
        return False


def connect(launch):
    if available():
        return
    if not launch:
        raise RuntimeError('Open your Cascadeur scene, then use Pull edits.')
    exe = os.environ.get('CASCADEUR_EXE') or Path(os.environ['ProgramFiles']) / 'Cascadeur/cascadeur.exe'
    app = subprocess.Popen([exe], cwd=Path(exe).parent, env=dict(os.environ, CASCADEUR_MCP_AUTOSTART='1'),
                           stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(90):
        time.sleep(.6)
        if available():
            return
        if app.poll() is not None:
            break
    raise RuntimeError('Enable Launch MCP server in Cascadeur startup settings, then click Reopen.')


IMPORT = """
from pycsc.general.fbx import import_fbx, FbxFilterType
from pathlib import Path
target = Path(ARGS["target"])
if target.exists():
    raise ValueError("Scene already exists")
import_fbx(ARGS["source"], FbxFilterType.SCENE, new_scene=True)
tab = app.get_scene_manager().current_scene()
tab.save(str(target))
result = {"scene": tab.name(), "file": tab.get_path_name()}
"""
REOPEN = """
from pathlib import Path
manager = app.get_scene_manager()
target = Path(ARGS["source"]).resolve()
for tab in manager.scenes():
    if tab.get_path_name() and Path(tab.get_path_name()).resolve() == target:
        manager.set_current_scene(tab)
        break
else:
    manager.set_current_scene(manager.create_application_scene())
    if not app.get_data_source_manager().load_scene(str(target)):
        raise ValueError("Cannot open the Cascadeur scene")
result = manager.current_scene().get_path_name()
"""
EXPORT = """
from pycsc.general.fbx import export_fbx, FbxFilterType
from pathlib import Path
tab = app.get_scene_manager().current_scene()
if Path(tab.get_path_name()).resolve() != Path(ARGS["source"]).resolve():
    raise ValueError("Select the matching edit.casc tab in Cascadeur first.")
export_fbx(ARGS["target"], FbxFilterType.SCENE)
result = tab.name()
"""


def exchange(fbx, pull=False, launch=True):
    fbx = Path(fbx).resolve()
    scene = fbx.with_suffix('.casc')
    connect(launch and not pull)
    if pull:
        target = Path('edited.fbx').resolve()
        call('run_script', code=EXPORT, args=dict(source=str(scene),target=str(target)),timeout=45)
    elif scene.exists():
        call('run_script', code=REOPEN, args=dict(source=str(scene)),timeout=45)
        target = scene
    else:
        target = scene
        call('run_script', code=IMPORT, args=dict(source=str(fbx),target=str(target)),timeout=45)
    if not target.is_file() or not target.stat().st_size:
        raise RuntimeError('Cascadeur did not write ' + str(target))
    return target
