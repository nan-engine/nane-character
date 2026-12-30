"""Windows offscreen end-to-end Tailor check. Pass the Studio executable."""
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def run(exe, root, model, *steps):
    commands = [dict(jsonrpc="2.0", id=i, method=name, params=params) for i, (name, params)
                in enumerate((*steps, ("request_quit", {"discard_changes": True})))]
    process = subprocess.run(
        [exe, "--project", root, "--character", model, "--offline", "--mcp-stdio", "--validation"],
        cwd=root, env=dict(os.environ, NANE_OFFSCREEN_CAPTURE="1", SDL_AUDIODRIVER="dummy"),
        input="".join(json.dumps(c)+"\n" for c in commands).encode(), capture_output=True,
        creationflags=subprocess.CREATE_NO_WINDOW, timeout=150)
    stderr = process.stderr.decode(errors="replace")
    assert process.returncode == 0 and "VUID-" not in stderr, (process.returncode, stderr[-4000:])
    assert "Live GPU allocations: 0 (0 bytes)" in stderr, stderr[-1000:]
    replies = [json.loads(row) for row in process.stdout.splitlines() if row.startswith(b"{")]
    assert len(replies) == len(commands), (len(replies), stderr[-1000:])
    for i, reply in enumerate(replies):
        assert reply["id"] == i and "result" in reply, (i, reply.get("error"))
    return [reply["result"] for reply in replies[:-1]]


def tailor(action, **params):
    return "tailoring", dict(action=action, **params)


def check(exe, root, model, game, gnm):
    if gnm:
        source = json.loads(model.read_bytes())
        morphs = (model.parent/source["morphs"]).read_bytes()
    first, = run(exe, root, model, tailor("open", style="Vest", point=0))
    pattern = first["pattern"]
    pattern["panels"][0]["rings"].append([[-.03,-.21],[.03,-.21],[.03,-.25],[-.03,-.25]])
    front = pattern["panels"][0]
    rim = front["rings"][0]
    hem = rim[10][1]
    rim[11:11] = [[.11,hem],[.10,hem+.12],[.09,hem]]
    for s in pattern["seams"]:
        for edge in (s["a"], s["b"]):
            if edge[0] == 0 and edge[2] > 10:
                edge[2] += 3
    front.update(binding=.009, topstitch=True)
    pattern["panels"][1]["fabric"].update(weave="Plaid", color=[.47,.19,.09])
    initial, recut, fitted, pull, baked, saved = run(exe, root, model,
        tailor("open", style="Vest", steps=60, point=0), tailor("recut", pattern=pattern, point=0),
        tailor("step",steps=45),
        tailor("grab", point=0, target=first["position"], steps=6),
        tailor("bake"), ("save_character", {}))
    assert math.dist(initial["position"],recut["position"]) < .001
    assert len(recut["pattern"]["panels"][0]["rings"]) == 2
    assert pull["points"] == fitted["points"] and fitted["points"] > first["points"] - 50
    assert baked["garments"] == 1 and saved["saved"]
    meta = json.loads(game.read_bytes())
    slots = [part["name"] for part in meta["submeshes"]]
    assert slots.count("cloth_upper") == 1 and (game.parent / meta["mesh"]).is_file()
    material = json.loads((game.parent/meta["materials"][slots.index("cloth_upper")]).read_bytes())
    assert material["double_sided"] and "normal" in material["textures"]
    if gnm:
        assert (game.parent/meta["morphs"]).read_bytes() == morphs
        assert meta["gnm_body"] == source["gnm_body"]
        profile = json.loads((game.parent/(game.stem.split(".")[0]+".studio.json")).read_bytes())
        assert ((game.parent/profile["active"]).parent/"tailoring.json").is_file()
    else:
        outfit = json.loads(model.read_bytes())["wardrobe"]["tailored"]
        assert len(outfit[0]["vertices"]) == pull["points"]
    reopened, _, _ = run(exe, root, model, tailor("open", slot=0, point=0), tailor("bake"), ("save_character", {}))
    assert reopened["position"] == pull["position"] and reopened["pattern"] == pull["pattern"]
    assert json.loads(game.read_bytes())["geometry"] == meta["geometry"]
    _, removed, _ = run(exe, root, model, tailor("open"), tailor("remove"), ("save_character", {}))
    assert removed["garments"] == 0
    assert all(part["name"] != "cloth_upper" for part in json.loads(game.read_bytes())["submeshes"])
    if gnm:
        restored = json.loads(game.read_bytes())
        assert restored["geometry"] == source["geometry"]
        assert [m["index_count"] for m in restored["submeshes"]] == [m["index_count"] for m in source["submeshes"]]
    print("GNM Body" if gnm else "Template", "cut, fit, bake, save, reopen, replace, remove OK")


def compare_skin(before, after):
    assert not before["drape"] and not after["drape"]
    assert before["pose"] == after["pose"]
    for field in ("inside", "centers_inside", "shell_crossings", "shell_body_crossings", "shell_support_crossings"):
        assert after[field] <= before[field], (before["pose"], field, before[field], after[field])
    assert after["depth_mm"] <= before["depth_mm"] + .005


def poses(exe, root, model, gnm):
    save = ("save_character", {})
    leg = 22 if gnm else 23
    arm = 11 if gnm else 8
    fit, squat_raw, squat, raw, physical, learned, alternate, painted, bind, baked, saved = run(
        exe, root, model, tailor("open", style="Jeans", steps=110, point=1),
        tailor("pose", pose="Squat", check=True),
        tailor("pose", pose="Squat", drape=True, steps=145, check=True),
        tailor("pose", pose="Sitting", point=1, drape=False, check=True),
        tailor("pose", pose="Sitting", drape=True, steps=100, check=True),
        tailor("learn", strength=.6, check=True),
        tailor("pose", pose="Squat", drape=False, check=True),
        tailor("weights", bone=leg, point=1, mode="Set", radius=.032, strength=1., target=.28),
        tailor("fit", point=1), tailor("bake"), save)
    assert len(fit["pattern"]["panels"]) == 6 and len(fit["pattern"]["seams"]) >= 32
    assert squat["depth_mm"] < 2 and squat["body_crossings"] <= squat_raw["body_crossings"], (squat["depth_mm"], squat["body_crossings"])
    assert squat["shell_triangles"] > 2*squat["triangles"]
    assert math.dist(raw["position"], fit["position"]) > .15
    assert physical["steps"] == 100 and physical["drape"] and physical["depth_mm"] < 2
    assert learned["manual_weights"]
    stats = learned["learn_report"]
    assert stats["changed"] == sum(p["changed"] for p in stats["panels"]) > 0
    assert stats["points"] == sum(p["points"] for p in stats["panels"])
    assert stats["poses"] >= 4 and stats["rejected"] <= sum(stats["reasons"].values())
    for phase, sample in (("before", raw), ("cloth", physical), ("after", learned)):
        for key, value in stats[phase].items():
            assert sample[key] == value, (phase, key, sample[key], value)
        assert sum(sample["shell_pairs"].values()) == sample["shell_crossings"]
        assert sum(sample["body_by_surface"].values()) == sample["shell_body_crossings"]
        link = sample["peak_link"]
        assert math.isclose(link["length_mm"]/link["rest_mm"]-1, sample["max_strain"], abs_tol=1.e-5)
    compare_skin(raw, learned)
    compare_skin(squat_raw, alternate)
    assert math.isclose(painted["influence"], .28, abs_tol=1.e-5)
    assert math.isclose(sum(painted["weights"]), 1., abs_tol=1.e-5)
    assert bind["position"] == fit["position"] and bind["weights"] == painted["weights"]
    assert baked["garments"] == 1 and saved["saved"]
    reread, top, raised, drape, baked, saved = run(
        exe, root, model, tailor("open", slot=1, point=1),
        tailor("open", style="Hooded jacket", steps=115, point=0),
        tailor("pose", pose="Arms up", bone=arm, heat=True, check=True),
        tailor("pose", pose="Arms up", drape=True, steps=105, check=True),
        tailor("bake"), save)
    assert reread["manual_weights"] and reread["weights"] == bind["weights"] and reread["joints"] == bind["joints"]
    assert len(top["pattern"]["panels"]) == 10 and len(top["pattern"]["seams"]) >= 50
    assert raised["bone"] == arm and raised["pose"] == "Arms up"
    assert drape["depth_mm"] < 2 and drape["drape"]
    assert drape["underlayers"] == 1 and drape["under_depth_mm"] < 2
    assert baked["garments"] == 2 and saved["saved"]
    shirt, jeans = run(exe, root, model, tailor("open", slot=2, point=0), tailor("open", slot=1, point=1))
    assert shirt["position"] == top["position"] and jeans["weights"] == bind["weights"]
    if not gnm:
        _, start, raw_run, cloth_run, adjusted, restored, original = run(
            exe, root, model, tailor("open", slot=2, point=0),
            tailor("pose", clip="run", time=.06, point=0),
            tailor("pose", clip="run", time=.31, point=0, check=True, surface=True),
            tailor("pose", clip="run", time=.31, drape=True, steps=135, check=True),
            tailor("pose", clip="run", time=.31, drape=False, arm_spread=12, point=0, check=True, surface=True),
            tailor("pose", clip="run", time=.31, drape=False, arm_spread=0, point=0, check=True, surface=True),
            tailor("fit", point=0))
        assert raw_run["pose"] == "Clip frame" and raw_run["clip"] == "run"
        assert math.isclose(raw_run["time"], .31, abs_tol=1.e-5) and start["position"] != raw_run["position"]
        assert cloth_run["depth_mm"] < raw_run["depth_mm"] and cloth_run["underlayers"] == 1
        assert cloth_run["under_depth_mm"] < raw_run["under_depth_mm"]
        assert adjusted["arm_spread"] == 12 and adjusted["hand_body_crossings"] <= raw_run["hand_body_crossings"]
        assert restored["position"] == raw_run["position"] and restored["arm_spread"] == raw_run["arm_spread"] == 0
        assert max(math.dist(a, b) for a, b in zip(adjusted["surface"], raw_run["surface"])) > .01
        assert restored["surface"] == raw_run["surface"] and restored["exterior"] == raw_run["exterior"]
        assert restored["hand_body_crossings"] == raw_run["hand_body_crossings"]
        assert original["position"] == top["position"]
        print("Layered run frame, body contacts and return to bind OK")
    print("GNM Body" if gnm else "Template", "jeans and hood, seated, arms up, weight paint and bind bake OK")


def material_response(exe, root, model):
    # Compare the actual sheet, before normals, shading or thickness are
    # applied. Identical cut, anchors, weights, body, time and pose.
    def sample(preset):
        base, fit, bent = run(
            exe, root, model, tailor("open", slot=1, point=1),
            tailor("fabric", fabric=preset, length_ease=.035, point=1, steps=110),
            tailor("pose", pose="Squat", drape=True, steps=145, check=True, surface=True))
        assert base["weights"] == fit["weights"] and base["joints"] == fit["joints"]
        assert base["manual_weights"] and fit["manual_weights"]
        assert [p["rings"] for p in base["pattern"]["panels"]] == [p["rings"] for p in fit["pattern"]["panels"]]
        assert bent["depth_mm"] < 2, (preset,bent["depth_mm"])
        assert bent["shell_crossings"] >= bent["self_crossings"]
        assert bent["shell_body_crossings"] >= bent["body_crossings"]
        assert bool(bent["crossing_points"]) == bool(bent["shell_body_crossings"] or bent["shell_support_crossings"])
        assert bool(bent["fold_points"]) == bool(bent["shell_crossings"])
        for point_list in ("crossing_points", "fold_points", "penetrating_points"):
            assert all(0 <= i < bent["points"] for i in bent[point_list])
        assert len(bent["surface"]) == len(bent["exterior"]) == fit["points"]
        return bent
    light, heavy = sample("Cotton"), sample("Heavy denim")
    assert light["faces"] == heavy["faces"] and light["vertices"] == heavy["vertices"]
    assert heavy["max_textile_mm"] > 1.7 * light["max_textile_mm"]
    assert all(math.isclose(p["fabric"]["length_ease"], .035, abs_tol=1.e-6)
               for p in heavy["pattern"]["panels"])
    delta = math.sqrt(sum(math.dist(x,y)**2 for x,y in zip(light["surface"],heavy["surface"])) / heavy["points"])
    assert .001 < delta < .15, delta
    print(f"Same cut and paint, cotton vs heavy denim in squat, sheet RMS {delta*1000:.2f} mm",flush=True)


def volume(exe, root, model, game):
    garment, winter, lifted, captured, _, _ = run(
        exe, root, model, tailor("open", slot=2),
        tailor("fabric", fabric="Quilted", ease=-.085, steps=140, point=0, check=True),
        tailor("pose", pose="Arms up", drape=True, steps=120, check=True, thickness_map=True, surface=True),
        tailor("capture", check=True, surface=True),
        tailor("bake", full_body=True, pose_clips=True), ("save_character", {}))
    assert captured["corrected"] and not captured["drape"] and captured["steps"] == 0
    assert captured["captures"][0]["weight"] == 1
    for face in ("surface", "exterior"):
        assert max(math.dist(a, b) for a,b in zip(lifted[face], captured[face])) < .00001
    document = json.loads(game.read_bytes())
    assert (game.parent/document["morphs"]).is_file()
    assert document["animations"]
    assert garment["points"] == winter["points"]
    assert [p["rings"] for p in garment["pattern"]["panels"]] == [p["rings"] for p in winter["pattern"]["panels"]]
    assert all(p["fabric"]["lining"] > 0 for p in winter["pattern"]["panels"])
    assert 0 <= winter["min_fill_mm"] < winter["max_fill_mm"] <= 34.01
    assert lifted["underlayers"] == 1 and lifted["max_fill_mm"] > 10
    assert lifted["thickness_map"] and 0 < lifted["min_thickness_mm"] < lifted["max_thickness_mm"]
    assert lifted["max_fill_mm"] < lifted["max_thickness_mm"] <= 36.71
    assert lifted["depth_mm"] < 2, lifted["depth_mm"]
    sections = json.loads(game.read_bytes())["submeshes"]
    assert next(m["index_count"] for m in sections if m["name"] == "cloth_outer") == 3*winter["shell_triangles"]
    reopened, replay, bent, base, _, learned, other = run(
        exe, root, model, tailor("open",slot=2,point=0),
        tailor("pose",pose="Arms up",drape=False,corrected=True,surface=True,check=True),
        tailor("pose",pose="Sitting",drape=False,corrected=False,check=True),
        tailor("pose",pose="Arms up",drape=False,check=True),
        tailor("pose",pose="Arms up",drape=True,steps=120,check=True),
        tailor("learn",strength=.65,check=True),
        tailor("pose",pose="Sitting",drape=False,check=True))
    assert replay["surface"] == captured["surface"] and replay["exterior"] == captured["exterior"]
    assert len(reopened["captures"]) == 1
    compare_skin(base, learned)
    compare_skin(bent, other)
    for item in ("position","pattern","weights","max_fill_mm","min_fill_mm","min_textile_mm",
                 "max_textile_mm","min_thickness_mm","max_thickness_mm","shell_vertices","shell_triangles"):
        assert reopened[item] == winter[item], item
    print("Quilted layers, unchanged pattern, posed contact, cooked shell and restored thickness OK", flush=True)


def full_skirt(exe,root,model):
    _, sitting, squat = run(
        exe,root,model,tailor("open",style="Ball gown",steps=155),
        tailor("pose",pose="Sitting",drape=True,steps=165,check=True),
        tailor("pose",pose="Squat",drape=True,steps=165,check=True))
    assert 0 <= sitting["seat_gap_mm"] < 50 and "seat_gap_mm" not in squat
    for fit in (sitting,squat):
        assert fit["depth_mm"] < 2, (fit["pose"], fit["depth_mm"])
        assert fit["support_crossings"] == 0, (fit["pose"], fit["support_crossings"])
    print("Full skirt, seat and squat OK", flush=True)


def winter_layers(exe, root, model):
    garments = [("Winter boots", 0), ("Jeans", 66), ("Gloves", 0), ("Knit beanie", 0),
                ("Hooded jacket", 68), ("Scarf", 105), ("Trapper hat", 0), ("Hooded jacket", 94)]
    steps = []
    for style, count in garments:
        steps.extend([tailor("open", style=style, steps=count, check=True), tailor("bake")])
    replies = run(exe, root, model, *steps, ("save_character", {}))
    for (style, _), state in zip(garments, replies[::2]):
        assert state["inside"] == state["shell_body_crossings"] == 0, style
        assert state["shell_support_crossings"] == state["shell_crossings"] == 0, style
    assert replies[-2]["garments"] == 6 and replies[-1]["saved"]
    print("Both winter hats fit under a hood with boots, jeans, gloves and scarf")


def accessories(exe, root, model, game, gnm):
    pieces = [("Winter boots", "footwear", {"sole": 24, "shaft": 110}),
              ("Trapper hat", "headwear", {"flap": 92}),
              ("Gloves", "gloves", {"cuff": 72}),
              ("Scarf", "neckwear", {"drop": 332})]
    # Change both meshes through the editor, then resize, pose, bake and reopen.
    options = dict(lacing=2, pairs=6, cord=3.8, tie=False, spread=36, lace=[.6,.42,.24],
                   tread=2, rows=12, gap=4, depth=7, bevel=1.2, compact=True)
    commands = []
    for style, _, dimensions in pieces:
        commands += [tailor("open", style=style),
                     tailor("measure", dimensions=dimensions, check=True, steps=80 if style=="Scarf" else 0),
                     tailor("pose", pose="Step", drape=False, check=True),
                     tailor("fit"), tailor("bake")]
    commands.insert(1, tailor("footwear", footwear=options))
    result = run(exe, root, model, *commands, ("save_character", {}))
    assert result[-1]["saved"]
    default = result.pop(0)
    assert 0 < result[0]["detail_triangles"] < default["detail_triangles"]
    assert result[0]["footwear"] == result[1]["footwear"] == result[2]["footwear"]
    assert result[1]["footwear"]["pairs"] == 6 and result[1]["footwear"]["compact"]
    meta = json.loads(game.read_bytes())
    sections = [s["name"] for s in meta["submeshes"]]
    shoe = meta["submeshes"][sections.index("cloth_footwear")]
    assert shoe["index_count"] == 3*(result[1]["shell_triangles"]+result[1]["detail_triangles"])
    for i, (style, slot, dims) in enumerate(pieces):
        fit, step = result[5*i+1:5*i+3]
        print(style, fit["points"], "inside / shell contacts / folds / depth (bind, step)",
              [(x["inside"], x["shell_body_crossings"], x["shell_crossings"], round(x["depth_mm"], 2)) for x in [fit,step]])
        for state in (fit,step):
            assert state["inside"] == state["shell_body_crossings"] == state["shell_crossings"] == 0, style
        assert sections.count("cloth_"+slot)==1 and result[5*i+4]["garments"]==i+1
        if "detail_triangles" in fit:
            part = meta["submeshes"][sections.index("cloth_"+slot)]
            assert fit["detail_triangles"] > 0
            assert part["index_count"] == 3*(fit["shell_triangles"]+fit["detail_triangles"]), slot
        assert dims.items() <= fit["pattern"]["dimensions"].items()
    calls = []
    for i in range(4):
        calls += [tailor("open", slot=i+3), tailor("cancel")]
    reopened = run(exe, root, model, *calls)
    for i in range(4):
        assert reopened[2*i]["pattern"] == result[5*i+1]["pattern"]
    if gnm:
        from groom_workflow import session
        import time
        with session(exe,root,model) as rpc:
            rpc("edit_gnm_body", params={"face_seed": 71})
            for _ in range(1800):
                s = rpc("animation_state")
                if not s["busy"]:
                    break
                time.sleep(.05)
            assert not s["busy"] and not s["error"] and s["gnm_body"]["face_seed"] == 71, s
            assert rpc("save_character")["saved"]
        after = json.loads(game.read_bytes())
        assert [s["name"] for s in after["submeshes"]] == sections
        assert after["submeshes"][sections.index("cloth_footwear")]["index_count"] == shoe["index_count"]
    print("GNM" if gnm else "Template", "accessories saved together and reopened")


def main(exe):
    with tempfile.TemporaryDirectory(prefix="nane-tailoring-test-") as folder:
        root = Path(folder)
        assets = root/"assets/characters"
        model = root/"characters/warden_kane.nanechar.json"
        model.parent.mkdir()
        shutil.copyfile(exe.parent/"character_studio/examples/characters"/model.name,model)
        game=assets/"warden_kane/warden_kane.naneasset.json"
        if "--accessories" in sys.argv:
            accessories(exe,root,model,game,False)
            layered = model.with_name("winter.nanechar.json")
            shutil.copyfile(exe.parent/"character_studio/examples/characters"/model.name,layered)
            winter_layers(exe,root,layered)
        else:
            check(exe,root,model,game,False)
            full_skirt(exe,root,model)
            poses(exe,root,model,False)
            material_response(exe,root,model)
            volume(exe,root,model,game)
        home = Path(os.environ.get("NANE_FACE_HOME") or Path.home()/".nane/CharacterStudio/face-v4")
        if not all((home/f).is_file() for f in ("gnm_body.npz","gnm_head.npz","gnm_openxr_head.npz")):
            print("GNM Body test skipped, model files unavailable")
            return
        worker = exe.parent/"character_studio/motion"
        subprocess.run([worker/"python/python.exe", "-I", "-B", "-X", "utf8", "-c",
                        "import sys;sys.path.insert(0,sys.argv[1]);import studio;"
                        "studio.run(dict(action='body',params=dict(seed=31)))", worker],
                       cwd=root, creationflags=subprocess.CREATE_NO_WINDOW, check=True, timeout=120)
        folder = assets/"fitting"
        (root/"portrait").rename(folder)
        model = folder/"fitting.naneasset.json"
        (folder/"body.naneasset.json").rename(model)
        (folder/"fitting.studio.json").write_text('{"name":"Fitting"}')
        if "--accessories" in sys.argv:
            accessories(exe,root,model,model,True)
            return
        check(exe,root,model,model,True)
        full_skirt(exe,root,model)
        poses(exe,root,model,True)
        material_response(exe,root,model)
        volume(exe,root,model,model)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
