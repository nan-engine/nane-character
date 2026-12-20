# Character Studio (`nane_character_studio`)

Unified Vulkan 1.3 character creation, wardrobe, surface painting, animation/voice/dialogue authoring, and engine asset cooking application for **nane**.

## Overview

All character workflows live in a single native executable (`nane_character_studio.exe` on Windows) sharing one Vulkan 1.3 viewport for skin, eyes and strand hair, tier-specific character rig with optional hair bones, and non-destructive `.nanechar.json` package state:

| Tab | Workspace (`--tab` / `--workspace`) | Capabilities |
| :--- | :--- | :--- |
| **1. Anatomy & Groom** | `gen` / `anatomy` / `1` | Full-character AI generator, body AI, gender (`female`/`male`), archetype, stature morphs, micro-sculpt brush (Add/Subtract/Smooth/Flatten) via triangle-exact raycast, skin & eye PBR controls, strand-groom hair & stubble parameters |
| **2. Wardrobe & Paint** | `outfit` / `wardrobe` / `paint` / `2` | Wardrobe stylist AI, layered garments (top, bottom, footwear, studio underwear, cape, pauldrons, gloves, belt), fabric presets & 4-slot palette, 3D surface Vertex Paint brush (`Albedo`/`Roughness`/`Metallic`), interior-body occlusion culling toggle |
| **3. Acting, Voice & Dialogue** | `act` / `acting` / `dialogue` / `3` | Acting AI, locomotion & temperament controls, procedural keyframe clip inspector (`idle`, `walk`, `run`, `greet`, `alert`), FACS facial expression preview (`neutral`, `friendly`, `suspicious`, `happy`, `angry`, `focused`), bilingual EN/RU formant voice synthesizer + real-time SDL audio playback & WAV export, branching dialogue node & choice editor |
| **4. Cook & Verify** | `cook` / `export` / `verify` / `4` | Live package dependency & topology summary, tier-native texture resolution or an explicit size up to 4096, selective output toggles (`--no-voice`, `--no-prefabs`, `--no-loc`), publish into `<project>/assets/` (model, materials, textures, animation clips, voice, dialogue, prefabs and localization), and loader round-trip verification (`VERIFIED`) |

## Link a fitted GNM head to an editable character

Open an ordinary `.nanechar.json` package and select **Character → Link GNM Head**. Choose a fitted GNM v4 portrait with the OpenXR NMR1 palette, Head and Chest joints and sibling material files. Save the package next to the project. Keep the source portrait and its dependencies in place. The package stores a relative `gnm_head` path. A project with `assets/hero.naneasset.json` and `characters/hero.nanechar.json` also opens the linked package when the selected portrait matches the saved reference.

Anatomy controls deform the linked head on the native body. Wardrobe controls regenerate the clothes. Short Crop uses the portrait hair. For portraits with a ribbed shirt, **Knit collar** adds it to the jacket, coat or hoodie. The **Acting & Dialogue** workspace lists portrait takes alongside locomotion. Expand **OpenXR facial channels** to pin individual weights. Save persists the pins and Cook bakes them into exported clips. The original portrait is unchanged. Automatic LOD remapping is disabled for these models because the morph stream depends on original vertex order. Ordinary unlinked characters keep their regular LOD pipeline.

The editor joins the head and body along a shared neck contour. For a two-view fit with stretched color under the chin, set `"gnm_two_view": true` in the package next to `gnm_head`. This rebuilds the underside of the chin from the portrait's skin detail during preview and cooking. Linking a different head resets the option.

## Open a cooked character in the editor

Use **File → Open or import**, **Ctrl+O**, or drop a skinned `.naneasset.json` onto the studio window. Keep its mesh, skeleton, animations, materials, textures and optional NMR1 file in the original asset tree. You can also launch directly with `nane_character_studio.exe --project C:\Game --character C:\Game\assets\actors\hero.naneasset.json --focus-face`. Use a NaneTools SDK with `load_model_with_morphs` and the NMR1 skinning shader.

The editor shows the original geometry, material slots, clips and available morph controls. Right-drag to orbit, middle-drag to pan, use the wheel to zoom, **F** to frame the mesh and **G** to focus on the face. Select a clip, press **Space** or drag the timeline. Moving a morph slider pins its weight over the animation. Uncheck it to resume following the clip. **Save Pose** or **Ctrl+S** saves pins beside the model in `hero.nanepose.json`. The editor restores those pins on open. This leaves game assets unchanged. Procedural generation, sculpting, painting and cooking require the source `.nanechar.json` package. Separate performance voice tracks play in performance mode.

With `--mcp-stdio`, call `load_character` with the model path, inspect `get_character_summary`, then call `set_morph` with a name and a weight between -1 and 1 (or null to release). `save_character` returns the pose path for imported models.

## Performance playback

Use a NaneTools SDK built with the NMR1 skinning shader and loader for performances that use morph targets. Start a cooked performance with `nane_character_studio.exe --performance scene.json`. Paths for `model` and optional `voice` are relative to an `assets` directory next to the scene. The player selects `clip` by name and uses the first clip if omitted. This scene plays a single voice line.

```json
{
  "model": "actor.naneasset.json",
  "clip": "Take",
  "voice": "take.wav",
  "target": [0, 1.6, 0.08],
  "distance": 0.8,
  "fov": 31,
  "lights": [{"at": [0.7, 2.1, 0.65], "power": 9, "color": [1, 0.86, 0.75]}]
}
```

Space pauses, R restarts, left-drag orbits, the wheel zooms and Esc closes the player. The optional camera `push` in metres and `arc` in degrees ease in and return over the clip. Use `--once` for one pass, `--mute` to silence the voice bus and `--validation` for Vulkan diagnostics. Use `--frames-dir <empty-directory> --frames 30 --start 0 --scale 2` for a silent offscreen PNG sequence sampled at the scene's `fps` (default 30). Capture uses the same animated model and camera as playback. It supports integer scales from 1 to 3 up to 4096 pixels per axis. Mux the original voice separately. This mode opens cooked assets independently of the editable character packages.

## Quick Launch

```cmd
scripts\run_character_studio_windows.cmd --project . --character lyra_vance
```

Shortcuts in the GUI:
- `1`–`4`: Switch workspace tab (`Anatomy & Groom`, `Wardrobe & Paint`, `Acting, Voice & Dialogue`, `Cook & Verify`)
- `Ctrl+S`: Save `.nanechar.json`
- `Ctrl+Z` undoes the last brush gesture in the active sculpt or paint workspace. `Ctrl+Y` or `Ctrl+Shift+Z` redoes it. Clear is also reversible. The studio remembers 32 gestures per layer. On reopening a package each saved dab can be removed individually.
- `Ctrl+N`: Create New Character modal
- `F` frames the full body.
- `G` frames the face. Editable characters open in the full-body view by default.
- `Space`: Play/Pause shared clip playback

The top toolbar selects the character and workspace, controls **Skeleton** and **Bind pose**, and starts **Cook & Verify**. The right-hand **Character** and **Properties** panels are dockable. **View → Reset layout** restores the default arrangement. Expand **Local AI settings** in Properties to configure Ollama.

Use **Grid** or **View → Studio grid** to toggle the studio floor. The 10 cm grid has fine 5 cm subdivisions, stronger marks every 50 cm and 1 m and fades into the background at the edges. The studio creates this stage in a temporary preview folder. Saving or cooking a character leaves it out of the project.

Choose a clip below the viewport. Drag the time ruler to pause and scrub the pose, or use **Reset** to return to the start. The ruler shows 30 divisions per second independently of rendering speed. Motion matching drives the playhead automatically until you select a clip.

In **Anatomy & Groom**, **Randomize** picks a new seed and previews a new face, body proportions, skin tone and hairstyle for the selected gender and archetype. **Save** stores the result in the current character package. Editing **Seed** directly refreshes procedural details while preserving the authored appearance settings.

Sculpt supports 2,048 samples per character and surface paint supports 4,096. Both use the same limits as the package format. Editing or switching characters during background AI generation keeps the newer work. The status bar reports a discarded result.

You can paint or sculpt while an animation is playing or paused. The brush picks the nearest triangle in the displayed pose. Paint follows its material and UVs. Sculpt edits use the corresponding point and surface normal on the reference mesh, so the edit follows the character when the pose changes. Hovering the viewport with a brush enabled shows the full-resolution editing surface.

With `3D brush on skin` enabled, `Skin Radius (m)` sets the dab size on the reference mesh. A dab continues across UV seams and leaves distant body parts untouched even where their texture islands are adjacent. `Mirror Skin Across X` also paints the opposite side of the character. Ctrl-drag restores the original skin color, normal and material response under the brush. The saved UV anchors the dab when body proportions or sculpt edits change.

Clothing, hair, existing UV strokes and the explicit UV skin mode use `UV Radius` and `Mirror U`. These brushes paint the material texture, including repeated or neighboring UV islands within the dab.

**Wardrobe & Paint** loads authored meshes for tops, bottoms, shoes, underwear and accessories. Fit follows the selected body proportions. Linen, denim and tactical weave use matte presets. The wardrobe library is in `assets/character_templates/wardrobe`. Source credits ship with the Studio and in each cooked clothed model. Existing outfit selections load automatically. Previously saved UV paint can land in a different place on the new meshes. Use **Cook & Verify** to publish a character with the new wardrobe.

During a drag, gold dots follow the edited surface while the studio bakes the mesh and textures in the background. Long gestures update the model as bakes finish. Releasing the button submits any remaining edits. Save and Cook use the current brush strokes even while the viewport is catching up. MCP reports this in `get_character_summary.preview_render.pending`, with bake failures in `preview_render.error`.

### Base model and detail tier

**New** and **Anatomy & Groom** offer Classic, Arden, Kai and Ellis with male and female anatomy. Arden has a broader angular face, Kai an oval face with softer eyelid folds, and Ellis a mature face with asymmetric cheeks and under-eye folds. Body proportions, sculpt, wardrobe and appearance controls work on each base. Older recipes open as Classic Medium.

| Detail tier | Geometry and deformation | Native skin atlas |
| --- | --- | --- |
| Low | Original control mesh, lighter scalp groom, 50-bone rig | 1024 |
| Medium | Original Studio surface subdivision and groom, 50-bone rig | 2048 |
| High | Additional curvature refinement on the face and hands, scan-derived face shape and relief, articulated dental arches and tongue, lower eyelids and cheeks, 54-bone rig | 4096 |

These tiers are authoring choices stored in `body.detail_tier` and `body.base_model`. Preview and export share the same geometry and materials. Hair physics adds three bones on compatible hairstyles. The default cook uses the tier's native atlas size. An explicit resolution is capped at that tier's budget. Low uses a dedicated complexion atlas with broad skin color zones and a simplified iris. Medium uses the original complexion and iris maps. High adds registered scan relief, portrait pigmentation, a distinct iris response and an oral atlas. Low clothing bakes at up to 512, Medium at 1024 and High at 2048. Low scalp hair uses a shorter root-to-tip map and wider, softer highlights. The head uses UV-aligned complexion, lip and roughness detail with the recipe’s skin tone. The iris follows the eye color control. The studio light panels appear in reflections as the camera orbits. Cooked materials use the lighting in the destination scene.

**Cook & Verify** loads the staged model, textures, audio, dialogue, localization and prefabs through the engine loaders before publishing them. A failed replacement restores the previous cooked outputs as a set. If the studio exits during publication, exporting the same character again first restores the previous set. Each character has its own writer lock. Its temporary files and recovery journal live beside the project's asset root. A multi-file update completes when the cook reports success. A failed preview cook keeps the previous model resident in the viewport.

## Motion matching

In **Acting, Voice & Dialogue**, enable **Preview motion matching** and change **Forward speed** (m/s) or **Turn rate** (rad/s). The readout shows the selected clip and its current time. **Pause** holds the pose. Selecting a clip returns to manual playback. **Use in cooked prefabs** saves the choice in the character's acting settings and enables matching on the exported player and NPC.

Walk and run cycles use the authored velocity and the character's leg length to place the feet. The pelvis transfers weight over the support leg while the trunk counter-rotates. Elbows and wrists follow the arm swing with a short delay. Idle breathing, glances and blink intervals are baked alongside the body clips.

The Studio indexes idle, walk, run and both turn cycles. The authored walk and run speeds describe these in-place animations. Jump, landing, dialogue and other action clips remain available for explicit playback. To preview running from the command line, use `--tab act --motion-matching --motion-speed 4.9`. For a headless export, add `--motion-matching` to `--cli --cook --verify`.

In the engine, select **Motion Matching** on the Animator. Parameter X is forward speed in m/s and parameter Y is yaw rate in rad/s (positive turns right). Game code can also supply local X/Z velocity through `MotionIntent`. For a custom model, add `"motion_matching": {}` to each participating entry in its `.naneasset.json` animations array to sample its root trajectory. For in-place clips, supply `forward_mps`, `strafe_mps` or `yaw_rad_s` inside that object. Other entries are excluded. A model without indexed clips plays the Animator's primary clip.

At model load the engine samples the bound clips at 30 Hz and records root-relative foot positions, foot velocities, and the trajectory at 0.2 and 0.5 seconds. Foot features recognize names such as `Foot_L`, `LeftFoot`, `L_Foot` and `Foot.L` and their right-side equivalents. Missing feet contribute zero to the pose cost. Matched poses keep horizontal root travel in the controller or the optional root-motion sink. Each character periodically searches the shared frames, continues the current clip while it is a good match, and crossfades for 0.12 seconds after a jump to a new frame.

## Headless CLI (`--cli` / `--dry-run`)

Single-command end-to-end creation, modification, cooking, and verification without opening a window:

```cmd
nane_character_studio.exe --cli --project C:\MyGame --character hero_01 --name "Lyra" --full-prompt "athletic crimson scout" --cook --verify --json
```

Key options:
- `--project <dir>`: Target project root
- `--character <path|slug>` (alias `--input <path>`): Package file or slug under `<project>/characters/`
- `--tab <gen|outfit|act|cook>` (alias `--workspace`) & `--stage <gen|outfit|act|all>`
- `--prompt <text>`, `--full-prompt <text>`, `--body-prompt <text>`, `--outfit-prompt <text>`, `--act-prompt <text>`, `--offline` (deterministic offline fallback instead of local Ollama)
- Morph / identity / wardrobe / acting flags: `--name`, `--role`, `--seed`, `--gender`, `--archetype`, `--base-model <classic|arden|kai|ellis>`, `--detail-tier <low|medium|high>`, `--height`, `--musculature`, `--skin`, `--top`, `--bottom`, `--footwear`, `--hair`, `--material`, `--secondary-material`, `--primary-color`, `--secondary-color`, `--accent-color`, `--footwear-color`, `--hair-color`, `--[no-]cape`, `--[no-]belt`, `--[no-]gloves`, `--[no-]pauldrons`, `--[no-]beard`, `--[no-]studio-underwear`, `--[no-]occlude-body`, `--temperament`, `--pitch`, `--rate`, `--walk-speed`, `--run-speed`, `--add-node <id:sp:en[:ru]>`
- Output & verification: `--export-wav <path>`, `--cook`, `--tex-res <256|512|1024|2048|4096>`, `--no-voice`, `--no-prefabs`, `--no-loc`, `--verify`, `--dry-run`, `--json`

For reproducible face previews use `--focus-face --clip idle --anim-time 0` and set `--jaw-open` or `--eye-blink` from zero to one. MCP `new_character` accepts `base_model` and `detail_tier`. Both values are returned by `get_character_summary`.

### Groom controls

The **Anatomy & Groom** inspector saves these scalp settings in the package's `wardrobe` object.
They are also available as CLI and GUI preview flags. Existing packages use the defaults below.

| Inspector | Flag / JSON key | Range | Default |
| :--- | :--- | :--- | ---: |
| Hair Physics | `--hair-physics` / `--no-hair-physics` / `hair_physics` | Secondary motion of scalp hair | off |
| Hair Density | `--hair-density` / `hair_density` | 0.15–1.5 of the style strand budget | 1.0 |
| Hair Length | `--hair-length` / `hair_length` | 0.6–1.4 of style length (ponytail: hanging tail) | 1.0 |
| Hair Width | `--hair-width` / `hair_width` | 0.5–1.5 of ribbon width | 1.0 |
| Hair Clumping | `--hair-clumping` / `hair_clumping` | 0–1 attraction toward compatible guides | 0.35 |
| Hair Flyaways | `--hair-flyaways` / `hair_flyaways` | 0–1 loose-fiber amount for bob/ponytail scalp | 0.15 |
| Hair Part | `--hair-part` / `hair_part` | −1–1 lateral bob part position | 0.25 |
| Tip Dye Color | `--hair-tip-color` / `hair_tip_color` | sRGB hex on the CLI, RGB triple in the package | warm amber |
| Tip Dye Strength | `--hair-tip-dye` / `hair_tip_dye` | 0–1 pigment blend at scalp strand tips | 0 |
| Tip Dye Start | `--hair-tip-start` / `hair_tip_start` | 0–0.95 fraction of strand length before the gradient begins | 0.5 |

Select **Hair Physics** in **Anatomy & Groom** and play a clip to see the loose ends follow head movement. Save the package to keep the setting. Three head-attached springs drive the left, right and rear sections. The roots stay pinned. The cook samples the same spring response into the generated animation clips, including their loop boundaries.

The five stock hairstyles use fitted Blender surfaces, tapered Bézier locks and a
fiber atlas (up to 2048 × 2048 at High, 1024 × 1024 at Medium and 512 × 512 at Low). A smaller explicit texture budget also limits the hair atlas. The exporter evaluates the subdivision and polygon-reduction
modifiers, then stores each vertex's attachment to the neutral head. Preview and
publish fit these attachments to the sculpted character and check clearance.
High adds a separate `hair_detail` section. Its screen-space error controls
when the finest fibers disappear independently of the main hairstyle, body and clothes.
The color pass writes the dense cores and blends partially covered edge pixels.

To rebuild the library, download the CC0 MakeHuman system archive listed in
`LICENSES/HAIR_MODELS.txt` and run the following from
the engine root. The last argument is the editable Blender file to write.

```powershell
blender --background --factory-startup -noaudio --python-exit-code 1 -P scripts/bake_hair_styles.py -- PACK.zip assets/character_templates assets/character_templates/hair Hairstyles.blend
```

Edit the control surfaces and Bézier handles in the saved library, then run the
same command with `--rebake` to export those edits. The library stays editable
and the regenerated meshes retain their attachments to the base head.

The Studio distribution includes the fitted meshes and fiber maps. The runtime
loads the ordinary cooked character assets. Existing character recipes can be
republished without converting them in Blender.

Set `NANE_PROFILE_HAIR=1` before launching the Vulkan runtime to report
`gpu_hair_color_ms` in `debug.get_metrics` and benchmark JSON. It times the
depth-writing hair color draws, including masked cards and the opaque fiber cores.
Transparent edges, shadow draws and skinning are outside this interval. Profiling
groups those draws together. Use identical profiling settings in both comparisons.

For unattended viewport capture on Windows, `NANE_OFFSCREEN_CAPTURE=1` renders to
one native GPU color/depth target per in-flight frame. The runtime reports
`OFFSCREEN` and supports ordinary screenshots and GPU timestamps. Compare two
runs in this mode to measure rendering with window presentation excluded.

Slider changes rebuild the preview on release. Density adjusts optical coverage on
fitted locks and the emitted strand count on the procedural fallback. Brows, lashes
and beard retain their own budgets and deterministic random streams.
Numeric settings are finite-checked and clamped when loading and cooking.

On the procedural groom, scalp and beard roots attach to the subdivided skin after sculpting. Scalp density fades
at the forehead, temples, ear arches and nape. Exposed scalp keeps the character's skin tone,
including between sparse strands. Boundary triangles are sampled per follicle. Area-weighted root normals
and four integration substeps per guide segment reduce polygon-shaped growth patches and large
collision jumps. Above density 1.0, short overlapping fibers fill the part and crown beneath the outer strands. The bob allocates more samples near its curved roots. A 72×51 contact field follows the upper skull and horizontal sections
of the jaw and neck, with analytic fallbacks for open surfaces. The final ribbons are sampled along their length against the sculpted head triangles. Their width and the local clearance limit how far the springs can move them.

Preview and export bake the sculpted skin, joints and wardrobe into a compact game mesh.
Scalp locks use a masked fiber atlas with the groom's pigment, tip dye, occlusion and
along-strand lighting. Fine brows and eyelashes keep analytic subpixel coverage in their
own material. The mesh file stores six distance levels and the matching weights, including
separate LOD ranges for the hair, face and clothes. At gameplay distances the renderer
can select coarse locks while keeping the portrait mesh at full detail.

## MCP Automation Server (`--mcp-stdio`)

Pass `--mcp-stdio` to expose JSON-RPC 2.0 MCP tools on stdin/stdout (`serverInfo.name = "nane_character_studio"`), including:
- Workspace & project management: `list_project_characters`, `load_character`, `new_character`, `set_workspace_tab`, `cook_character`, `get_character_summary`, `save_character`, `request_quit`
- AI generators: `ai_generate_full_character`, `ai_generate_body`, `ai_generate_outfit`, `ai_generate_acting`
- `edit_brush_history` takes `layer` (`sculpt` or `paint`) and `action` (`undo`, `redo` or `clear`). The result includes the sample count and availability of undo and redo.

## Build and distribution

The Windows x64 ZIP includes the runtime. Extract the entire archive and start `nane_character_studio.exe` or install it from Nain Launcher.

Source builds require Visual Studio 2022 Desktop development with C++, CMake and the Release NaneTools SDK with [NMR1 morph support](https://github.com/nan-engine/nane/blob/ba7576242b5d8589c47b0519c61115bb8e03a407/docs/CHARACTER_MORPHS.md). Character Studio 0.1.3 uses [NaneTools 0.1.17](https://github.com/nan-engine/nane/releases/tag/0.1.17). With the matching engine checkout built in a sibling `nane` directory, run these commands from the Character Studio repository in a Windows command prompt.

```cmd
cmake --install ..\nane\build\windows-release --component NaneTools --prefix "%LOCALAPPDATA%\nane\SDK\0.1.17\windows-release"
set "NaneTools_DIR=%LOCALAPPDATA%\nane\SDK\0.1.17\windows-release\cmake"
scripts\build_windows.cmd
```

The application and its private runtime are in `build\windows-release\bin`.

To distribute a tagged build, put the application EXE, DLLs, resource directories and licenses at the root of `nane-character-windows-x64.zip` and attach it to the matching GitHub Release.
