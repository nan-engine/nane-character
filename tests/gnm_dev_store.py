"""Offscreen GNM/Tailor round trip. Pass Studio and nane_content_cooker executables."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import zipfile

from groom_workflow import session


def finished(rpc):
    deadline = time.monotonic() + 150
    while time.monotonic() < deadline:
        state = rpc("animation_state")
        if not state["busy"]:
            assert not state["error"], state["error"]
            return state
        time.sleep(.1)
    raise TimeoutError("Studio worker")


def check(exe, cooker, root):
    assets = root / "assets"
    (assets / "scenes").mkdir(parents=True)
    info = dict(format="nane_project", version=2, name="Studio test", storage={"mode": "dev"},
                startup_scene="scenes/editor_scene.json")
    (root / "project.naneproject.json").write_text(json.dumps(info))
    (root / "pack_rules.json").write_text('{"version":1,"native_access":"vfs","chunks":[]}')
    (assets / info["startup_scene"]).write_text('{"format":"nane_scene","version":1,"nodes":[]}')

    def catalog(action="--verify"):
        result = subprocess.run([cooker, "--migrate-storage", root, action], cwd=root, check=True,
                                capture_output=True, timeout=90, creationflags=subprocess.CREATE_NO_WINDOW)
        return json.loads(result.stdout)["generation"]

    generation = catalog("--binary")
    # --binary retains its input scene for migration rollback. Start the
    # Studio test with a verified, store-only synthetic project.
    (assets / info["startup_scene"]).unlink(missing_ok=True)
    assert catalog() == generation
    store = assets / "store.nane"
    def clean():
        assert not [p for p in assets.rglob("*") if p.is_file() and store not in p.parents]
        assert not (assets / "characters").exists()
        assert not list((root / ".nane/work").glob("import-*"))
        assert not list(root.rglob("*.pending-*"))
        for ext in ("*.naneasset.json", "*.nanematerial.json", "*.nanetexture.json", "*.nanemesh",
                    "*.naneskin", "*.png", "*.studio.json", "tailoring.json", "_studio_versions", "_game"):
            assert not list(root.rglob(ext)), list(root.rglob(ext))[:2]

    def sources(path):
        return root / "art/studio/characters" / (path.parent.name + ".nanestudio")

    def read(path):
        with zipfile.ZipFile(sources(model)) as z:
            return json.loads(z.read(path.relative_to(folder).as_posix()))

    def migration(*args, ok=True):
        tool = Path(__file__).resolve().parents[1] / "scripts/migrate_character_sources.py"
        result = subprocess.run([sys.executable, "-B", tool, root, "local", *args], cwd=root,
                                capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
        assert (result.returncode == 0) == ok, result.stderr
    worker = exe.parent / "character_studio/motion"
    python = worker / "python/python.exe"
    for directory in (assets, root / "art/studio/characters"):
        directory.mkdir(parents=True, exist_ok=True)
        rejected = subprocess.run([python, "-I", "-B", worker / "studio.py"], cwd=directory,
                                  capture_output=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert rejected.returncode and b"save_character" in rejected.stderr
        assert not (directory / "result.json").exists()
    scratch = root.parent / "legacy-worker"
    scratch.mkdir()
    subprocess.run([python, "-I", "-B", "-X", "utf8", "-c",
                    "import sys;sys.path.insert(0,sys.argv[1]);import studio;"
                    "studio.run(dict(action='body',params=dict(seed=31),portrait=dict(seed=39,blend=.6)))",
                    worker], cwd=scratch, check=True, timeout=120, creationflags=subprocess.CREATE_NO_WINDOW)
    folder = assets / "characters/local"
    folder.parent.mkdir(exist_ok=True)
    (scratch / "portrait").rename(folder)
    model = folder / "local.naneasset.json"
    (folder / "body.naneasset.json").rename(model)
    profile = folder / "local.studio.json"
    original = json.loads(model.read_bytes())
    (folder / "custom.license").write_bytes(b"keep this")
    with session(exe, root, "starter") as rpc:
        assert "migrate_character_sources.py" in rpc("load_character", path=str(model), reject=True)["message"]
    migration()
    assert model.exists() and not sources(model).exists()
    # The original goes outside the project and remains under test ownership.
    with tempfile.TemporaryDirectory(prefix="nane-gnm-backup-") as temp:
        backup = Path(temp) / "backup"
        migration("--apply", "--backup", backup)
        assert json.loads((backup / model.name).read_bytes()) == original
        migration("--source", backup, "--apply", ok=False)
    folder.parent.rmdir()
    clean()
    with session(exe, root, model) as rpc:
        assert finished(rpc)["gnm_identity"]["seed"] == 39
        saved = rpc("save_character")
        assert Path(saved["path"]) == sources(model) and Path(saved["game_model"]) == model
        assert finished(rpc)["publication"]["status"] == "current"
    generation += 1
    assert catalog() == generation

    def binary_only(path):
        # Remove access to every loose dependency, including the active pointer.
        clean()
        hidden = root / "disconnected"
        sources(path).rename(hidden)
        try:
            with session(exe, root, path) as rpc:
                assert Path(rpc("animation_state")["asset"]) == path.relative_to(assets)
                result = rpc("get_character_summary")
                assert result["workspace"] == "imported" and result["morphs"]
                assert ".nanestudio" in rpc("save_character", reject=True)["message"]
                if path != model:
                    assert rpc("load_character", path=str(model))["loaded"]
                    assert finished(rpc)["gnm_identity"]["seed"] == 41
                    assert rpc("tailoring", action="open", slot=0)["pattern"] == fitted
                return result
        finally:
            hidden.rename(sources(path))
            clean()

    for style in ("Vest", "Tunic"):
        with session(exe, root, model) as rpc:
            state = finished(rpc)
            assert state["gnm_identity"]["seed"] == 39 and state["gnm_identity"]["editable"]
            if style == "Tunic":
                assert rpc("tailoring", action="open", slot=0)["pattern"] == pattern
                rpc("tailoring", action="cancel")
            pattern = rpc("tailoring", action="open", style=style, steps=48)["pattern"]
            assert rpc("tailoring", action="bake")["garments"] == 1
            assert rpc("save_character")["saved"]
            assert finished(rpc)["publication"]["status"] == "current"
            expected = rpc("get_character_summary")
        generation += 1
        assert catalog() == generation
        revision = folder / read(profile)["active"]
        assert read(revision)["gnm_portrait"] == original["gnm_portrait"]
        assert read(revision.parent / "tailoring.json")
        with zipfile.ZipFile(sources(model)) as archive:
            assert archive.read("custom.license") == b"keep this"
            assert archive.read((revision.parent / "GOOGLE_GNM.txt").relative_to(folder).as_posix())
            assert not any("/_game/" in name for name in archive.namelist())
        actual = binary_only(model)
        for key in ("vertex_count", "triangle_count", "submesh_count", "bone_count"):
            assert actual[key] == expected[key], (key, actual[key], expected[key])
        print(style, "saved and loaded from V2", generation, flush=True)

    with session(exe, root, model) as rpc:
        assert rpc("tailoring", action="open", slot=0)["pattern"] == pattern
        rpc("tailoring", action="cancel")
        before = read(revision.parent / "tailoring.json")[0]["pattern"]
        rpc("edit_gnm_identity", seed=41, blend=.6)
        assert finished(rpc)["gnm_identity"]["seed"] == 41
        assert rpc("save_character")["saved"]
        # The fitting room grades a pattern to the displayed head-to-foot
        # height. A face edit must leave the actual saved recipe unchanged.
        active = folder / read(profile)["active"]
        stored = read(active.parent / "tailoring.json")[0]["pattern"]
        assert stored == before, [k for k in stored if stored[k] != before.get(k)]
        fitted = rpc("tailoring", action="open", slot=0)["pattern"]
        rpc("tailoring", action="cancel")
        rpc("new_character", slug="second", seed=42)
        second = Path(finished(rpc)["document"])
        assert second == assets / "characters/second/second.naneasset.json"
        rpc("tailoring", action="open", style="Vest", steps=32)
        rpc("tailoring", action="bake")
        assert rpc("save_character")["saved"]
    assert catalog() == generation + 3
    binary_only(second)
    with session(exe, root, model) as rpc:
        assert finished(rpc)["gnm_identity"]["seed"] == 41
        assert rpc("tailoring", action="open", slot=0)["pattern"] == fitted
    with session(exe, root, sources(second)) as rpc:
        assert finished(rpc)["gnm_body"]["seed"] == 42
        rpc("tailoring", action="open", slot=0)
        rpc("tailoring", action="cancel")
        assert rpc("undo_blend")["publication"]["status"] == "current"
    with session(exe, root, second) as rpc:
        assert not finished(rpc)["source"]["history"]
        rpc("new_character", slug="third", seed=73)
        third = Path(finished(rpc)["document"])
        assert third == assets / "characters/third/third.naneasset.json"
        rpc("edit_gnm_body", params={"height": 1.81})
        assert abs(finished(rpc)["gnm_body"]["height"] - 1.81) < .001
        third_pattern = rpc("tailoring", action="open", style="Tunic", steps=32)["pattern"]
        rpc("tailoring", action="bake")
        assert rpc("save_character")["saved"]
        committed = finished(rpc)["publication"]
        assert committed["archive_version"] == 1 and committed["status"] == "current"
    assert catalog() == generation + 6
    binary_only(third)
    # Simulate an interrupted promotion after the VFS catalog switch.
    archive = sources(third)
    archive.rename(archive.with_name(archive.name + ".pending-" + committed["store_revision"]))
    with session(exe, root, "third") as rpc:
        state = finished(rpc)
        assert archive.is_file() and state["publication"]["status"] == "current"
        assert state["gnm_body"]["seed"] == 73 and abs(state["gnm_body"]["height"] - 1.81) < .001
        assert Path(state["asset"]) == third.relative_to(assets)
        assert rpc("load_character", slug="third")["loaded"]
        assert rpc("load_character", path=third.relative_to(assets).as_posix())["loaded"]
        assert rpc("tailoring", action="open", slot=0)["pattern"] == third_pattern
        rpc("tailoring", action="cancel")
        # Another writer published the archive while this document was open.
        sources(third).touch()
        assert "Reopen" in rpc("save_character", reject=True)["message"]
    assert catalog() == generation + 6
    clean()
    print("Face edit, two new GNM bodies, Tailor, reopen, undo and stale write rejection passed")


def disposable_project(test):
    with tempfile.TemporaryDirectory(prefix="ncs-test-") as directory:
        base = Path(directory).resolve()
        temp = base / "temp"
        temp.mkdir()
        prior = {name: os.environ.get(name) for name in ("TEMP", "TMP")}
        try:
            os.environ.update(TEMP=str(temp), TMP=str(temp))
            test(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), base / "project")
            assert not list(temp.glob("ncs-*")), list(temp.iterdir())
        finally:
            for name, value in prior.items():
                if value is None:
                    os.environ.pop(name, None)
                else:
                    os.environ[name] = value


if __name__ == "__main__":
    disposable_project(check)
