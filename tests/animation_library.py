"""Offscreen Windows smoke test. Pass the path to nane_character_studio.exe."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def run_studio(exe, project, *actions):
    calls = [*actions, ("request_quit", {"discard_changes": True})]
    requests = []
    for i, (method, args) in enumerate(calls):
        if isinstance(args, str):
            args = {"name": args}
        requests.append(json.dumps(dict(id=i, jsonrpc="2.0", method=method, params=args)))
    result = subprocess.run(
        [exe, "--project", project, "--animations", "--offline", "--validation", "--mcp-stdio"],
        env=dict(os.environ, NANE_OFFSCREEN_CAPTURE="1", SDL_AUDIODRIVER="dummy"),
        cwd=project, input=("\n".join(requests) + "\n").encode(), stdout=subprocess.PIPE,
        creationflags=subprocess.CREATE_NO_WINDOW, check=True, timeout=90)
    replies = [json.loads(line) for line in result.stdout.splitlines() if line.startswith(b"{")]
    assert [reply["id"] for reply in replies] == list(range(len(calls))), replies
    assert replies[-1]["result"]["quitting"]
    return replies[:-1]


def check(exe, project):
    examples = exe.parent / "character_studio/examples/characters"
    actor = project / "characters/warden_kane.nanechar.json"
    actor.parent.mkdir()
    shutil.copyfile(examples / actor.name, actor)
    label = "Saved / test_walk"

    selected, saved, other, removed, invalid = run_studio(exe, project,
        ("preview_animation", "walk"), ("save_take", "test_walk"), ("remove_animation", "walk"),
        ("remove_animation", label), ("remove_animation", "../unknown"))
    assert selected["result"]["selected"] == "walk"
    assert saved["result"]["selected"] == label
    assert other["result"]["playing"] and other["result"]["selected"] == label
    state = removed["result"]
    assert not state["playing"] and not state["selected"] and state["time"] == 0
    assert set(state["removed_clips"]) == {"walk", label}
    assert not set(state["clips"]).intersection(state["removed_clips"])
    assert "error" in invalid
    folder = Path(state["directory"]) / "test_walk"
    assert folder.is_relative_to(project)
    originals = {p: p.read_bytes() for p in (actor, folder / "take.naneanim", folder / "settings.json")}

    reopened, missing, restored, playing, done = run_studio(exe, project,
        ("animation_state", {}), ("preview_animation", label), ("restore_animation", label),
        ("preview_animation", label), ("restore_animation", "walk"))
    assert reopened["result"]["removed_clips"] == state["removed_clips"]
    assert label not in reopened["result"]["clips"] and "error" in missing
    assert label in restored["result"]["clips"] and playing["result"]["playing"]
    assert done["result"]["selected"] == label and "walk" in done["result"]["clips"]
    assert not done["result"]["removed_clips"]
    assert all(p.read_bytes() == data for p, data in originals.items())
    assert actor.read_bytes() == (examples / actor.name).read_bytes()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="nane-animation-library-") as root:
        check(Path(sys.argv[1]).resolve(), Path(root).resolve())
