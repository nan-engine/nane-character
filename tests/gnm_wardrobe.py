"""Offscreen Windows check using Studio's private Python and installed GNM Body models."""
from contextlib import chdir
import json
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from animation_library import run_studio


def check(exe, project):
    import studio
    import face_models
    for name in ('gnm_body.npz', 'gnm_head.npz', 'gnm_openxr_head.npz'):
        if not (face_models.HOME / name).is_file():
            raise RuntimeError('Install GNM Body in Studio before running this offline test.')
    folder = project / 'assets/characters/body'
    folder.parent.mkdir(parents=True)
    with chdir(project):
        studio.run(dict(action='body', params=dict(seed=42)))
        Path('portrait').rename(folder)

    def active_outfit():
        profile = json.loads((folder / 'body.studio.json').read_bytes())
        revision = (folder / profile['active']).parent
        return json.loads((revision / 'tailoring.json').read_bytes())

    tab = ('set_workspace_tab', {'workspace': 'outfit'})
    summary = ('get_character_summary', {})
    save = ('save_character', {})
    replies = run_studio(exe, project, tab, summary,
                         ('tailoring', dict(action='open', style='Tunic', steps=65)),
                         ('tailoring', dict(action='bake')), save)
    for r in replies:
        assert 'error' not in r, r
    before = replies[1]['result']
    assert before['workspace'] == 'outfit'
    assert replies[3]['result']['garments'] == 1
    original, = active_outfit()

    tint = [.75, .25, .125]
    invalid = ('tailoring', dict(action='material', slot=0, tint=[-1, 0, 0]))
    change = ('tailoring', dict(action='material', slot=0, tint=tint, fabric='Denim'))
    _, refused, clean, edited, after, saved = run_studio(exe, project, tab, invalid, summary, change, summary, save)
    assert 'error' in refused and not clean['result']['dirty']
    assert edited['result']['dirty'] and saved['result']['saved']
    assert after['result']['submesh_count'] == before['submesh_count'] + 1
    assert after['result']['morphs'] == before['morphs'] and before['morphs']
    assert after['result']['bone_count'] == before['bone_count']
    updated, = active_outfit()
    assert original['vertices'] == updated['vertices']
    assert original['triangles'] == updated['triangles']
    for panel in updated['pattern']['panels']:
        assert panel['fabric']['color'] == tint and panel['fabric']['weave'] == 'Denim'

    opened, removed, final, saved = run_studio(exe, project,
        ('tailoring', dict(action='open', slot=0)), ('tailoring', dict(action='remove')), summary, save)
    assert opened['result']['pattern'] == updated['pattern']
    assert removed['result']['garments'] == 0
    assert final['result']['submesh_count'] == before['submesh_count'] and saved['result']['saved']


if __name__ == '__main__':
    executable = Path(sys.argv[1]).resolve()
    sys.path.insert(0, str(executable.parent / 'character_studio/motion'))
    with tempfile.TemporaryDirectory(prefix='nane-gnm-wardrobe-') as tmp:
        check(executable, Path(tmp).resolve())
