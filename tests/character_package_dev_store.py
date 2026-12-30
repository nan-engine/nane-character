"""Native CLI Save/Cook, a template portrait and repeat publication in a disposable Dev V2 project."""
import json
from pathlib import Path
import subprocess
from gnm_dev_store import disposable_project, finished
from groom_workflow import session


def check(exe, cooker, project):
    assets = project / "assets"
    scene = assets / "scenes/editor_scene.json"
    scene.parent.mkdir(parents=True)
    scene.write_text('{"format":"nane_scene","version":1,"nodes":[]}')
    (project / "project.naneproject.json").write_text(json.dumps(dict(
        format="nane_project", version=2, name="Template test", storage={"mode": "dev"},
        startup_scene="scenes/editor_scene.json")))
    (project / "pack_rules.json").write_text('{"version":1,"native_access":"vfs","chunks":[]}')

    def run(*args, ok=True):
        proc = subprocess.run(args, cwd=project, capture_output=True, timeout=180,
                              creationflags=subprocess.CREATE_NO_WINDOW)
        assert (proc.returncode == 0) == ok, (args, proc.stdout[-1000:], proc.stderr[-1000:])
        return json.loads(proc.stdout) if ok else proc.stderr.decode(errors="replace")

    def verify():
        assert not [p for p in assets.rglob("*") if p.is_file() and assets / "store.nane" not in p.parents]
        for pattern in ("*.naneasset.json", "*.nanetexture.json", "*.nanematerial.json", "*.png",
                        "*.nanemesh", "*.naneskin", "*.pending-*", "import-*"):
            assert not list(project.rglob(pattern)), pattern
        return run(cooker, "--migrate-storage", project, "--verify")["generation"]

    initial = run(cooker, "--migrate-storage", project, "--binary")["generation"]
    scene.unlink(missing_ok=True)
    cmd = [exe, "--project", project, "--character", "template", "--cli", "--offline", "--json"]
    package = project / "characters/template.nanechar.json"
    assert run(*cmd, "--name", "Template")["saved"]
    assert verify() == initial + 1
    cooked = run(*cmd, "--cook", "--verify", "--tex-res", "256")
    assert cooked["verified"] and cooked["audio_clips"] and cooked["npc_prefab"]
    assert verify() == initial + 2
    assert run(*cmd, "--name", "Edited")["saved"]
    assert verify() == initial + 3
    assert "Dev V2" in run(*cmd, "--export-wav", assets / "audio/bad.wav", ok=False)
    assert "Dev V2" in run(exe, "--project", project, "--cli", "--character",
                           assets / "bad.nanechar.json", "--offline", ok=False)
    assert verify() == initial + 3
    print("Template Save, full Cook & Verify, repeat Save and blocked raw outputs passed", flush=True)

    with session(exe, project, package) as rpc:
        rpc("create_gnm_head", seed=64)
        assert finished(rpc)["gnm_identity"]["editable"]
        assert rpc("save_character")["saved"]
    assert verify() == initial + 4
    assert json.loads(package.read_bytes())["gnm_head"].endswith(".naneportrait")
    with session(exe, project, assets / cooked["model_asset"]) as rpc:
        assert finished(rpc)["gnm_identity"]["seed"] == 64
        rpc("edit_gnm_identity", seed=74)
        assert finished(rpc)["gnm_identity"]["seed"] == 74
        assert rpc("save_character")["saved"]
    assert verify() == initial + 5
    with session(exe, project, package) as rpc:
        assert finished(rpc)["gnm_identity"]["seed"] == 74
    print("Template portraits, identity edits and reopen passed")


if __name__ == "__main__":
    disposable_project(check)
