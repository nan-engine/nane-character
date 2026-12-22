# Hair and facial groom

## Design and acceptance plan

1. **Authoring.** Store a versioned, deterministic recipe with the Studio character.
   A layer owns a growth region, seed, length, fibre diameter, pigment, density,
   direction, shape and physical settings. Split the scalp into regions, part it,
   gather locks at ties or weave them along editable paths. Allow agents to change
   individual guides without rebuilding the style by hand. Keep the old generator
   available for existing characters.
2. **Simulation.** Attach roots on the actual bind surface. Solve a limited set of
   guide curves with pinned roots, rest lengths, bending, gravity, styling targets
   and collision contacts. A braid has three bundles with alternating crossings
   and a constrained centre line. Preserve the pattern while fitting it. Rebuild
   a reproducible rest shape when the recipe or head changes.
3. **Face.** Use separate growth regions for brows, upper and lower lashes,
   moustache, cheeks, sideburns and chin. Follow the eyelids, lips and jaw through
   skin weights or a matching extension of the NMR1 facial vertex prefix.
   Check closure, smiles and jaw movement, including mixed expressions.
4. **Bake.** Generate tapered textured locks and fine contour fibres. Spend more
   geometry on bends and crossings. Export ordinary skinned mesh, texture atlas
   and strand hair material. Keep the authoring solver in Studio. Export
   runtime guide settings for the TressFX pass in Nane. Reuse the Studio
   LOD pipeline on ordinary rigs and keep fixed topology on morph rigs.
5. **Edit and verify.** Expose the same settings to MCP and the inspector. Inspect
   the actual cooked result in the viewport. Make re-baking, cancellation,
   changing clothes, saving and reopening safe. Check offscreen Vulkan views
   from the front, profile, crown and nape on disposable Windows projects.

## Start in Studio

Use a native Studio template (`.nanechar.json`) or an editable GNM Body.
Select **Groom** in the toolbar. Generic imported models without the named
skin, eyes and editable character data do not supply the required anchors.

1. Choose a style or add a region. **Layer** controls density, thickness,
   length, lock width, colour, shape and which parts of the style are enabled.
   A preset replaces the draft, including the facial regions.
2. **Simulate** fits the guides. **Auto** repeats the fit after an edit.
   Show **Guides** and click a visible guide. In **Local edit** choose the
   position along the curve, offset, scale, width and optional pin. Use
   **Apply edit**. **Undo** and **Redo** keep up to 32 changes.
3. Under **Simulation & bake**, pick Draft, Standard or Fine. Start with
   Standard. **Preview** cooks a temporary model. Turn off guides, rotate
   the lighting, check the part and the nape, then check the profile.
   **Original** returns to the previous model and keeps the draft. Update
   the preview after changing a control.
4. **Bake & return** applies the style to the working character. **Ctrl+S**
   saves the recipe and publishes the game asset. **Cancel** discards the
   draft. **Remove**, then save, restores the original hair system.

An absent region leaves its original template region alone. A disabled
region explicitly suppresses it. On a GNM Body the imported scalp stays in
the Studio revision to support removal. The original face texture is kept
separately so repeated bakes do not keep darkening the same skin. A baked
portrait can already contain hair in its colour image. Editing geometry
cannot reliably recover skin hidden in the source photograph.

## MCP session

Start the native executable with `--project C:\Game --character <path>
--offline --mcp-stdio`. In a background session use `NANE_OFFSCREEN_CAPTURE=1`
and `SDL_AUDIODRIVER=dummy`. Call `tools/call` with `name` equal to `groom`.
For instance, this JSON-RPC message reads the live schema.

```json
{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"groom","arguments":{"action":"schema"}}}
```

The following lines are successive `arguments` objects. Inspect the actual
guide IDs before a local edit. In this preset the first braid driver is 100000.

```jsonl
{"action":"open","preset":"twin_braids"}
{"action":"set","layer":"scalp","settings":{"length_mm":145,"radius_mm":13,"pitch_mm":92,"flyaways":0.1}}
{"action":"set","layer":"upper_lashes","settings":{"attached_fibers":1,"thickness_um":69}}
{"action":"set","settings":{"quality":1,"collisions":true,"relief_mm":1.1,"tressfx":true,"tressfx_points":16,"followers":1,"fibers":10,"fiber_distance_m":2,"wind":2}}
{"action":"simulate","steps":16}
{"action":"inspect","layer":"scalp","guide":100000}
{"action":"edit","layer":"scalp","edit":{"guide":100000,"at":0.93,"offset_mm":[12,5,-4],"pin":true}}
{"action":"simulate"}
{"action":"preview"}
{"action":"view","panel":"simulation","yaw":154,"pitch":7,"distance":0.72,"focus":[0,1.55,0.005],"lighting":"portrait","overlay":false}
{"action":"capture","include_ui":false}
{"action":"capture_state"}
```

Poll `capture_state` until `pending` is false, check `ready` and copy `path`
to the desired destination before another capture or shutdown. Set
`include_ui` to true for a screenshot of the inspector. Use `lighting` values
`studio`, `portrait` or `rim` and `light_yaw` in degrees. Review lights are
temporary. `view.focus` is a world point in metres, so adjust it for the
character. Below a requested orbit distance of 0.35 m Studio reduces
the vertical field of view to keep the near plane out of the face.
`camera_distance` and `vertical_fov` return the actual lens settings.
The example uses the GNM Body at seed 42.

### Compare game quality in the preview

After `preview`, use **Preview only** in the right panel or call `groom`
with each of the following arguments. Capture the same view after each
change. No new simulation or bake is needed.

```jsonl
{"action":"display","mode":"mesh"}
{"action":"display","mode":"motion"}
{"action":"display","mode":"full","fiber_fraction":0.5}
{"action":"display","mode":"full"}
```

**Mesh** shows the skinned bake and root relief. **Motion** enables
TressFX on free locks. **Full** adds the individual GPU hairs, including
attached hairs on the face. **GPU detail** sets their fraction from 0
to 100 percent, rounded per character. The equivalent MCP field accepts
0 to 1 and defaults to 1. Read `state.display` after a frame to inspect
`simulated_nodes`, `guides` and `fibers`. These are draw and simulation
counts before GPU occlusion. The camera must be close enough for the
configured distances. The preview setting leaves the recipe and undo
history intact and resets on leaving Groom.

To keep the settings in the asset, configure **TressFX in game**,
**Fibers per guide** and **Facial fibers** before baking. In a running
game call `render.set_hair` with the same `mode` and optional
`fiber_fraction` fields, omitting `action`. Inspect `debug.get_state`
at `render.hair`. Use a game build with the matching SDK.

### Continue editing or save

* For more edits use `restore`, `set`, `edit`, `undo`, `redo` or `preset`.
  `replace` accepts an entire `design`. `state` returns the current design,
  preview flags and history availability. `open` with no preset loads the
  existing recipe, or starts with no layers.
* To continue, use `{"action":"bake"}` and call the separate `save_character`
  tool with empty arguments. `bake` marks the character dirty. It never writes
  a game revision on its own. Use `cancel` to discard a draft or `remove`
  to remove a previous bake. Use `drop` to delete only the named layer.
* `simulate` reports contact corrections, maximum relative segment stretch,
  last-step motion and the eye midpoint. A contact count is a count of
  solver corrections. Remaining penetrations need visual inspection. `inspect` accepts
  `start`, `limit` up to 128, `layer` and `guide`. It returns points in local
  millimetres. +X is character left, +Y up, +Z forward. The physical scale
  is `metres_per_unit`. Re-query IDs after changing the seed, growth regions,
  preset or sampling quality.

### Layer examples

To add a short moustache without replacing a template's scalp, start with
an empty draft. Append this layer. In a preset with `moustache` already
present, use `set` with `layer` equal to `moustache` and enable it.

```json
{"action":"add","settings":{"zone":"moustache","id":"lip","length_mm":10,"thickness_um":65,"curl_mm":0.6,"color":[0.20,0.15,0.12]}}
```

A brush edit selects nearby roots and fades to zero at its radius.
A zero scale cuts the selected guide. A custom path has 2 to 64 points.
Its first point is subtracted to preserve the skin attachment.

```jsonl
{"action":"edit","layer":"scalp","edit":{"center_mm":[0,85,-90],"radius_mm":35,"scale":1.2,"width":0.86}}
{"action":"edit","layer":"scalp","edit":{"guide":100000,"path_mm":[[0,0,0],[6,-22,-17],[12,-76,-26],[22,-132,-38]]}}
```

For a woven braid use local offsets on its free tail to preserve the scalp
path. A guide-level `path_mm` replaces the full curve including attached
points. For a layer-level `path_mm`, a ponytail or braid starts at its tie.
Use disjoint `min_mm` and `max_mm` boxes to author multiple scalp regions.
Avoid overlapping scalp carriers. They share one projected root chart.

| Purpose | Controls |
| --- | --- |
| Regions | `scalp`, `brows`, `upper_lashes`, `lower_lashes`, `moustache`, `beard`, `sideburns`, `chin` |
| Starting designs | `side_part`, `brushed_back`, `low_pony`, `high_pony`, `single_braid`, `twin_braids`, `waves`, `top_knot`, `crop`, `buzz`, `bare` |
| Scalp forms | `swept`, `part`, `loose`, `ponytail`, `braid`, `bun`, `crop` |
| Shape | `length_mm`, `lift_mm`, `sweep`, `part`, `turns`, `curl_mm`, `clump`, `flyaways`, `whorl`, `hairline_mm`, `fade_mm`, `undercut` |
| Pigment and fibres | `density`, `width`, `thickness_um`, `color`, `tip`, `dye` |
| Ties | `lanes` (1 to 12), `tie`, `radius_mm`, `pitch_mm`, `woven` |
| Fitting | `stiffness`, `gravity`, `collisions`, `steps` (0 to 120), `seed` |
| Output | `quality` (0 to 2), `surface_only`, `texture_only` per layer, `relief_mm` (0 to 4) |
| Runtime | `tressfx`, `tressfx_points` (auto 0, 8, 16 or 32), `followers` (0 to 4), `wind`, `damping`, `simulation_distance_m` |
| Nearby fibre detail | `fibers` (0 to 32 per guide or plait surface strip), `fiber_distance_m` (0.25 to 20) |
| Facial layers | `attached_fibers` (0 to 8 per facial guide) |

Read `schema` for numeric bounds. Up to 20 layers, 256 edits per layer,
512 total edits, 12000 guides and 180000 fitting points are accepted.
A shape can hit the vertex or atlas budget before reaching these limits.
Reduce quality, followers, density or the number of regions and re-preview.

## What ships

A bake projects fine fibres onto a direction field and uses anisotropic
Gaussian footprints in the texture atlas. It stores colour and coverage,
normal, occlusion, roughness, flow, shaft variation and relief in compressed
texture blocks with mips. The fibres projected into those maps exist during
the bake only. Nane can generate a separate set of fine hairs at draw time.
There is no splat cloud or view-dependent 3D Gaussian renderer in the game.

* `groom_roots` covers the scalp and, where needed, a chart on the jaw and
  lips. Masked silhouette parallax occlusion mapping (SPOM) samples this
  surface. The skin texture underneath also receives partial coverage.
  Where matching roughness and colour maps are available, taller locks
  reduce the skin reflection immediately beneath them. Sampling opposite
  sides of a parting leaves the exposed forehead alone. Crop and buzz
  styles keep the original skin response.
  `buzz` uses only a scalp carrier. Zero `relief_mm` disables displacement.
* `groom` holds groups of tapered ribbons, ties, curved plait sections and
  silhouette wisps. `surface_only` or layer `texture_only` removes free
  fibre ribbons. Ties, braids and long gathered volumes still need a shape
  to preserve their silhouette. For a short cut with no long volumes use
  `buzz`. The six index levels progressively thin and simplify the locks
  while preserving the root coverage and morph indices. Root shells keep
  their complete topology for LOD0 and LOD1. At LOD2 through LOD5 the
  simplifier locks the hairline by vertex ID and limits surface error.
* The baked asset includes `tressfx` when there are eligible moving
  strips or attached detail. Free lengths and tails use guide strips. Every plait uses one
  driver and a range of attached vertices to preserve the weave. Eyelids,
  brows and facial hair use skin and available face morphs. Short cuts and
  close stubble need no GPU strand integration. Old recipes without the
  switch keep static behaviour.
* Place the saved model on a visible actor with an **Animator** in Nane,
  or supply skinning matrices from the game. The bind pose is enough for
  an actor without clips. A static prop with no submitted pose displays
  the baked hair only. The game and Studio must use matching engine builds.
  Set `NANE_TRESSFX_DETAIL=0` before launching the game to keep the motion
  and omit additional individual hairs. `NANE_TRESSFX=0` selects the baked
  version alone. Both options leave the saved character unchanged.
* `followers` adds skinned strips to the rest mesh. `fibers` adds individual
  hairs at render time. They follow the deformed strip or a row of rings
  on a braid, with a different curl and taper per hair. No vertices for
  those hairs are serialized. Their radius comes from the layer thickness.
  The count is capped for large styles. Inspect `runtime_fibers` after
  preview to see the actual maximum. The high-detail pass fades over the
  last 40% of its range, by default 1.2 to 2 m from the character bounds
  centre. Motion defaults to 6 m with 10% exit hysteresis. The rest mesh
  keeps its bone animation and LODs outside this range.
* Enable **TressFX in game** and set **Facial fibers** separately on a
  brow, eyelash, moustache or beard layer. Those hairs use the current
  skin and morph pose without gravity or wind. A facial-only style can
  have zero simulated guides. **Bake this layer into maps** suppresses
  its strips and individual rendered hairs. Fine stubble below 2.2 mm
  stays on the skin chart. `attached_fibers` in the preview metrics counts
  facial hairs and is included in the total `runtime_fibers`.
* A template saves `wardrobe.hair_design`. GNM Body stores `studio_groom`
  and the original skin colour in its editable revision. When the bake
  edits a compatible local metallic-roughness map, `roughness_base`
  records that `groom_source_roughness.png` is available for restoring it.
  Repeated bakes start from the pristine inputs. The published game model
  omits Studio authoring data and the replaced original scalp. Keep the
  editable revision for subsequent work.

Use the preview metrics to check triangles, guide and particle counts,
surface triangles, projected fibres, moving guides, samples per guide,
followers and compressed block bytes including mips. Texture block bytes
exclude mesh buffers, skin texture, face morphs and dynamic history.
Check both CPU fitting and game motion. With **Collisions** enabled, locks
below the nape also follow the chest as they pass over the collar. This
affects the baked pose even with runtime simulation disabled. Studio fits
up to 32 spheres to the neck, shoulders, torso or clothes beneath the
moving locks. `tressfx_colliders` reports their count. `contacts` counts
offline corrections. In the game the spheres follow current skinned
vertices and supplement the local contact planes. Changing the outfit of
a GNM Body refits the saved design against the new clothes. Large changes
of pose can still intersect a lock. Inspect yaw, pitch and roll in motion.

## SDK and verification

Use a matching NaneTools SDK built from the Nane engine with masked SPOM,
the TressFX model contract including plait bands, `tressfx.comp.spv`,
`tressfx.vert.spv` and `tressfx_aa.vert.spv`. The engine includes the
[AMD MIT notice](https://github.com/GPUOpen-Effects/TressFX/blob/v4.1.0/license.txt)
in `LICENSES/TressFX.txt`. Keep the engine notices with any distribution of
the app. The linked engine's `docs/TRESSFX.md` describes the GPU pass and
benchmark. No TressFX plugin or separate AMD installer is needed.

In an x64 MSVC developer PowerShell with both repositories checked out and
the native Release build tree configured, export a matched tools SDK and
build Studio.

```powershell
$engine = 'C:\GDF\nane'
$sdk = "$env:LOCALAPPDATA\nane\SDK\studio-groom\windows-release"
cmake --build "$engine\build\windows-release"
cmake --install "$engine\build\windows-release" --component NaneTools --prefix $sdk
$env:NaneTools_DIR = "$sdk\cmake"
Set-Location C:\GDF\nane-character
.\scripts\build_windows.cmd
ctest --test-dir build/windows-release -R nane_groom --output-on-failure
```

Use matching configuration names and SDKs for Debug and ASan. A development
build without installed GNM data skips the GNM integration test with code 77.
The tests use disposable projects and offscreen Vulkan. The MCP tests exercise
guide edits, preview and cancellation, undo, save, reopen and removal. On GNM
they also publish clothing, change the body seed and check that the clean
skin colour and metallic-roughness maps are restored byte-for-byte.
