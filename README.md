# Character Studio (`nane_character_studio`)

Unified Vulkan 1.3 character creation, wardrobe, surface painting, animation/voice/dialogue authoring, and engine asset cooking application for **nane**.

## Create a character with GNM Body

**+ New** or **Ctrl+N** opens the character generator. **GNM Body v4** is the default.
Choose a name and independent body and face seeds. **Create** installs the three
pinned GNM files on first use (up to 166 MB), then builds the character locally.
Google's [GNM v4 Body preview](https://huggingface.co/google/gnm-v4) supplies the
joint and vertex identity bases and skin weights. Studio fits a SOMA-30 skeleton,
retains articulated fingers and transfers 71 facial controls using shared expression
vertices. The default finish uses a 2048 px body atlas, a separate 1536 px
face atlas and a 512 px iris texture. Skin, hands, the cropped hair base and
body surface have tangent-space normal and packed occlusion/roughness maps.
On an older GNM Body use **Character → Rebuild default materials** and save.
The finish is part of the surface material. This workflow has no wardrobe fitting.

* **Character** controls height, torso, neck, shoulders and pelvis. **Properties**
  adjusts regional volume, limb lengths, hands and feet. The presets preserve height
  and seeds. Use **Body PCA offsets** for the 100 individual body coefficients.
* **Face → Properties** controls the separate face seed, variation, head size,
  skin, hair and eye colors, and 100 face coefficients on the native Body head.
* **Face → GNM Head on Body** accepts a frontal photo, a video frame or a
  previously saved Studio `head.naneasset.json`. Install the face models in
  **Google face models / v4** for photo fitting. Set **Neutral at** before
  choosing a video. **Use photo colors** bakes projected color into the skin.
  For already saved heads, Studio copies the portrait materials and fit.
* With GNM Head attached, **GNM identity** edits the seed blend and 253 Head
  coefficients relative to the original fit. **Original shape** resets edits
  to that fit. **Restore original head** returns to the native Body head.
  The face uses the Head UV layout and a verified correspondence of 17,821
  vertices. The neck transitions to the existing skinned body at the shoulder
  ring. Reshaping the body preserves the attached face and textures.
  Save with **Ctrl+S**. The resulting character includes the identity recipe
  and any baked appearance, so the original image is no longer required.
* Release a slider or finish entering a number to rebuild the preview. **Ctrl+S**
  publishes the current shape to the same model path. **Undo saved shape** reopens
  the previous revision. Keep the model, adjacent `.studio.json` and
  `_studio_versions` together. The recipe is stored in the model's `gnm_body` field.
* For walking and talking, generate a take in **Animations**, import a video in
  **Face**, then reselect the body take and choose **Layer face video…**. The takes
  start together. Expressions hold at the last sample if the video ends first.
  **Save as copy** writes a combined clip without changing either source.
  Studio rebases hip height when reopening a saved Kimodo take on edited proportions.
  The foot adjustment estimates sole contact on a flat floor. It does not lock feet.

MCP `new_character` defaults to `base_model="gnm_body"` and accepts `params` such as
`{"seed":103,"height":1.88,"face_seed":73,"shoulders":0.63}`. Poll `animation_state`
until `busy` is false and check `error`. Use `edit_gnm_body` with partial `params`,
then `save_character`. Use `create_gnm_head` with a photo, video or saved Studio
portrait in `path`, then `edit_gnm_identity` or `restore_original_head`. Poll
`animation_state` after each job. Its `gnm_portrait` flag identifies an attached
Head. Use `preview_animation`, `layer_face` with a saved face take
name, and `save_take` to keep the combined performance. Specify a template base
such as `classic` for the original package workflow.

## Studio templates

All character workflows live in a single native executable (`nane_character_studio.exe` on Windows) sharing one Vulkan 1.3 viewport for skin, eyes and strand hair, tier-specific character rig with optional hair bones, and non-destructive `.nanechar.json` package state:

| Tab | Workspace (`--tab` / `--workspace`) | Capabilities |
| :--- | :--- | :--- |
| **1. Anatomy & Groom** | `gen` / `anatomy` / `1` | Full-character AI generator, body AI, gender (`female`/`male`), archetype, stature morphs, micro-sculpt brush (Add/Subtract/Smooth/Flatten) via triangle-exact raycast, skin & eye PBR controls, strand-groom hair & stubble parameters |
| **2. Wardrobe & Paint** | `outfit` / `wardrobe` / `paint` / `2` | Wardrobe stylist AI, layered garments (top, bottom, footwear, studio underwear, cape, pauldrons, gloves, belt), fabric presets & 4-slot palette, 3D surface Vertex Paint brush (`Albedo`/`Roughness`/`Metallic`), interior-body occlusion culling toggle |
| **3. Acting, Voice & Dialogue** | `act` / `acting` / `dialogue` / `3` | Acting AI, locomotion & temperament controls, procedural keyframe clip inspector (`idle`, `walk`, `run`, `greet`, `alert`), FACS facial expression preview (`neutral`, `friendly`, `suspicious`, `happy`, `angry`, `focused`), bilingual EN/RU formant voice synthesizer + real-time SDL audio playback & WAV export, branching dialogue node & choice editor |
| **4. Cook & Verify** | `cook` / `export` / `verify` / `4` | Live package dependency & topology summary, tier-native texture resolution or an explicit size up to 4096, selective output toggles (`--no-voice`, `--no-prefabs`, `--no-loc`), publish into `<project>/assets/` (model, materials, textures, animation clips, voice, dialogue, prefabs and localization), and loader round-trip verification (`VERIFIED`) |

## Project characters and animations

Select a project in Launcher and open **Character Studio**, or start
`nane_character_studio.exe --project "D:\Projects\My Game" --animations --layout quad`.
The project browser finds character packages and skinned humanoids under
`assets`. It groups LODs with the primary asset. Use **+ New** to create a package,
**Import .blend** for a saved Human Generator character, or choose a character from the list.

To delete the selected character, save any edits, click **Delete...** in **Project
characters**, check the path and confirm **Move to Trash**. Click **Trash** and
select a path to restore it. Studio refuses to overwrite an existing document.

- Studio moves an editable package or a generated GNM Body model document to
  `characters/.trash` in the project. Game references to that GNM model will be
  unavailable until you restore it. A package's separately cooked assets remain available.
- Other imported models are hidden from the project list. The game files stay
  in place. In all cases, Studio keeps materials, versions and animation takes.

**2 x 2** shows Orbit, Front, Side and Back at the same playhead. Drag with the
right button in Orbit. Double-click a view to inspect that angle individually.
In **Animations**, select a take in Properties and use the timeline to play or scrub.
Adjust start, end, speed, looping and in-place playback. **Save as copy** writes a
new take. **Import take...** previews SOMA NPZ or Nane animation files for saving.
An imported animated FBX produces a new take immediately.

To remove a clip from the current character's list, select it and click **Remove**
below the list, or right-click its row and choose **Remove from list**. Click
**Removed** beside the search box and select a clip to restore it. Studio saves
the list in `removed_clips.json` in that character's motion folder. The animation
files, prompts, shared game clips and Cascadeur exchanges stay on disk.

### Local motion generation

1. Enable **Kimodo**. Pick RP or SEED. Auto chooses the largest eligible CUDA GPU
   with at least 17 GiB for all-GPU inference, or the CPU build of kimodo.cpp.
2. Under **Model location & download**, use **Download** or browse to an existing
   model. For kimodo.cpp v1.1 select the SOMA F32 GGUF. Keep
   `Llama-3-Kimodo-Q8_0.gguf` and `tokenizer.gguf` beside it or in
   `%LOCALAPPDATA%\Kimodo\75ed52d2\weights`. Downloads verify SHA-256 and reuse
   existing files. RP and SEED share the encoder. A custom `KIMODO_HOME` replaces
   the versioned root. Studio stores choices in
   `%LOCALAPPDATA%\nane\CharacterStudio\kimodo.json`. If apps have separate
   views of LocalAppData, Studio prefers an existing
   `%USERPROFILE%\.nane\CharacterStudio\kimodo.json`. A sibling `weights` folder
   is used for detection and downloads unless `KIMODO_HOME` is set.
3. Enter a motion prompt, take name, frames, steps and seed. **Generate & play**
   shows an animated activity bar, stage and elapsed time. **Cancel generation**
   stops the worker. On success Studio plays the new take and saves its NPZ
   and settings. **Reuse prompt and settings**
   restores the parameters of a selected generation.

The [NVIDIA runtime](https://research.nvidia.com/labs/sil/projects/kimodo/docs/getting_started/installation.html)
supports RP v1, v1.1 and v1.2 and SEED v1 and v1.1. Before using Download, accept
the Llama 3 access conditions on Hugging Face and sign in locally or set
`HF_TOKEN`. Download prepares a private CUDA environment for the selected account.
An existing native checkpoint can be selected through its own
`Kimodo-SOMA-<RP|SEED>-<version>/config.yaml` after runtime setup.
Credentials and model weights stay outside the project.

### Blender, revisions and Cascadeur

* Save the scene in Blender. Choose a rig if Studio finds several. Human Generator
  armatures are fitted to SOMA-30 with their bound clothing. Existing SOMA rigs
  retain their joint positions. Studio bakes an approximation of the material
  colors, base textures and visible particle strands. Custom node graphs,
  simulation and facial controls remain in Blender.
* **Blender** opens the original scene. After saving in Blender, press **Update**
  in Studio. The `.studio.json` sidecar points to a new model under
  `_studio_versions`. **Undo update** restores the previous model. Both operations
  keep the take library and compatible preview edits. **Relink...** changes the source.
* **Cascadeur** exports the selected pose or clip and skin, then opens a separate
  scene through Cascadeur's local MCP server. It creates `edit.fbx`, `edit.blend`,
  `rest.json` and `edit.casc` in a fresh exchange directory. Save the scene in
  Cascadeur to retain your edits. Activate the matching tab and choose **Pull edits**
  to save a new Studio take. Choose a previous exchange and press **Reopen**
  to continue it. Keep the skeleton names and rest data with the FBX.
  **Export FBX** and **FBX...** support manual exchange.
* Install Blender and Cascadeur in their Windows locations or set `BLENDER_EXE`
  and `CASCADEUR_EXE`. Studio starts Blender in the background with auto-execution
  disabled. If Cascadeur is already open, enable its local MCP server
  (default port 8765, configurable with `CASCADEUR_MCP_PORT`).

The project owns takes and exchanges in `characters/motion/{models,packages}`.
The optional `art/characters/studio.json` manifest supplies an asset-relative
`preferred` model and `sources` map from asset paths to Blender paths and rig names.
Project-relative `takes` and `libraries` folders contain `takes.json` and SOMA
NPZs. `key_arrays` lists packed key arrays with source path, key, fps and loop
settings. `cascadeur` lists existing reference scenes. Studio reads these sources
as data. Previewing or editing a take leaves game assets and runtime IK unchanged.

## Face editor and video capture

Open a project character and select **Face** next to **Character** and **Animations**.
Use `--face` to start in that panel. Expand **Google face models / v4** and choose
**Install all models** once. The package includes the CPU interpreter and video decoder.
The installer downloads about 2.07 GB of pinned weights to
`%USERPROFILE%\.nane\CharacterStudio\face-v4`. Set `NANE_FACE_HOME` to an absolute
path for a different location. **Verify models** checks the files against SHA-256
digests. After installation you can disconnect from the network. Images and videos
are processed locally.

1. On an editable `.nanechar.json` character, choose **New GNM head** for a neutral
   starting shape or **From photo or video frame...** for a fitted head. Use one
   well-lit frontal face in a JPEG, PNG, WebP, BMP or supported video. **Neutral at**
   selects the video frame in seconds. Zero finds the first clear face near the start.
   **Use photo colors** projects facial detail onto the skin. Lighting can affect
   the result. The character supplies eye and hair colors and the hairstyle.
2. Adjust **Head shape** in Properties. **Reset shape** clears the eleven manual
   adjustments while keeping the fitted identity. **Save** stores a link to the
   new head under `characters/heads`. Previously saved heads stay in place.
3. Under **Facial animation from video** enter a take name, set **Neutral at** to
   a relaxed frame, adjust **Intensity** and choose **Import video & play...**.
   Supported containers are MP4, MOV, M4V, AVI, MKV and WebM. The codec must be
   readable by the bundled FFmpeg decoder. H.264 MP4 is a good default. Use one
   actor per shot, up to ten minutes and 18,000 samples. High frame rates are
   sampled down. Short tracking gaps are interpolated and longer gaps fade to rest.
4. **Animations** opens the saved take for playback, trimming and speed changes.
   **Save as copy** preserves the original. On an editable character **Include in
   Cook & Verify** controls export. Studio includes the initial capture by default.
   **Save** persists the relative `face_takes` links and writes the selected
   `Face / <take folder>` clips into the game model. Runtime playback needs no models
   or Python. The take stores facial weights and timing only. Audio, head motion and
   webcam input are outside this workflow.

[GMR](https://huggingface.co/google/gmr-v4) estimates neutral identity from the face
crop. [GNM](https://huggingface.co/google/gnm-v4) supplies geometry and OpenXR
expression shapes. YuNet finds the face and [GLR Small](https://huggingface.co/google/glr-v4)
returns 729 landmarks and their uncertainty. Studio separates camera motion, calibrates
the neutral frame and fits expression weights and gaze to the visible skin and eye
landmarks. The fit does not independently track the tongue. A Studio character without
a GNM head previews and exports a reduced set of expressions on its facial bones.
The saved take retains the full channels for later reuse with a GNM head.

### Editing an existing GNM identity

In **Face → Properties → GNM identity**, enter a **Seed** and press Enter or
click **New seed**. **Seed blend** mixes the original shape at 0 with the seeded
shape at 1. A small blend keeps the likeness close to the source. Each change
starts from the original fit. Repeating a seed with the same blend and offsets
reproduces the shape. Studio uses NumPy PCG64 to generate a bounded vector in
GNM's identity basis. The character's body seed and facial performance stay separate.

Expand **GNM coefficients** to adjust the 170 head, 3 eye and 80 dental coefficients.
These are offsets on top of the blend. **Clear offsets** preserves the seed.
**Original shape** resets both the variation and the offsets. The separate
**Head shape** sliders still apply. Release the slider to rebuild the preview.
**Save** or **Cook & Verify** publishes the current version together with its
`gnm_identity.json` recipe. Other variations are temporary. Keep the recipe and
portrait files together when moving the character.

Open an older Studio-generated `characters/heads/<character>/gnm*/head.naneasset.json`
in its project to edit it. Studio opens the linked character when available or creates
an unsaved editable character for the portrait. The first edit recovers the original
coefficients from the rest mesh and reuses its UV textures. This requires the
original Studio topology. It uses no source video, portrait file or GMR inference.

The MCP methods `setup_face_models`, `create_gnm_head` (optional `path`, `seed`,
`photo_color` and `neutral_seconds`) and `import_face_video` (`path`, `name`,
optional `neutral_seconds` and `gain`) run asynchronously. Poll `animation_state`
until `busy` clears, then check `error`, `face_models` and `face_tracking`.
Use `edit_gnm_identity` with `seed`, `blend`, a single `index` and `offset`, or
`reset`. Read `gnm_identity` in `animation_state` after the preview finishes.

## Save a character to the game

**Ctrl+S**, **Save & update game** and MCP `save_character` update the character in the project. Scenes keep their model path. An already loaded scene may need a reload.

* For a project `.nanechar.json`, Studio saves the editable document and verifies the generated model, materials and clips under `assets/characters/<slug>` in one transaction. **Cook & Verify** also publishes dialogue, voice files, localization and prefabs. Ordinary saves leave those files in place.
* For a GNM replacement on an imported body, Studio updates the existing game `.naneasset.json` and records the editable revision beside it. Keep the adjacent `.studio.json` and `_studio_versions` folder with the asset. Either the original model path or the active revision's game path opens the editable character.
* An ordinary headless CLI save updates the model too. `--dry-run` still writes nothing.

## Link a fitted GNM head to an editable character

Open an ordinary `.nanechar.json` package and select **Character → Link GNM Head**. Choose a fitted GNM v4 portrait with the OpenXR NMR1 palette, Head and Chest joints and sibling material files. Save the package next to the project. Keep the source portrait and its dependencies in place. The package stores a relative `gnm_head` path. A project with `assets/hero.naneasset.json` and `characters/hero.nanechar.json` also opens the linked package when the selected portrait matches the saved reference.

Anatomy controls deform the linked head on the native body. Wardrobe controls regenerate the clothes. Short Crop uses the portrait hair. For portraits with a ribbed shirt, **Knit collar** adds it to the jacket, coat or hoodie. The **Acting & Dialogue** workspace lists portrait takes alongside locomotion. Expand **OpenXR facial channels** to pin individual weights. Save persists the pins and bakes them into exported clips. The original portrait is unchanged. Automatic LOD remapping is disabled for these models because the morph stream depends on original vertex order. Ordinary unlinked characters keep their regular LOD pipeline.

The editor joins the head and body along a shared neck contour. For a two-view fit with stretched color under the chin, set `"gnm_two_view": true` in the package next to `gnm_head`. This rebuilds the underside of the chin from the portrait's skin detail during preview and cooking. Linking a different head resets the option.

## Replace the head of an imported humanoid

Open the original skinned character in the project's `assets` folder. In **Face → Replace head**, choose **New GNM head**, **From photo or video frame**, or **Use saved GNM head**. The last option reads a Studio `head.naneasset.json` with its sibling files. You can also start from **GNM identity → New seed**. The preview follows the selected body animation. Each edit starts with the same imported body and original identity fit.

**Ctrl+S** saves a changed head under `_studio_versions/<character>/gnm*`. On first save, Studio keeps a copy of the original model and its dependencies so later edits always start with an intact neck. An older GNM revision can be published by saving once without refitting. Editing the identity retains the fitted materials and portrait maps. **Restore original head** previews the original body, including any Blender revision used before replacement. Save to restore it in the game. **Undo update** switches the game and Studio together.

* `studio.naneasset.json` uses the original rig followed by 71 OpenXR control slots. The Face panel can record a take from a local video and pin individual expressions.
* `game.naneasset.json` shares the geometry and retains the original bone count, bind transforms, vertex weights on clothes and embedded clips. The head follows the body animation. This version omits OpenXR expressions. **Copy game model path** copies the project model path after publication.

The fitter expects an upright Y-up, +Z-facing humanoid in metres, Head and Neck joints, and a continuous neck section separate from clothing. The 256-slot palette leaves room for up to 185 original joints. Existing morph streams and external geometry LODs require the original body before fitting. Inline baked LODs keep their body sections and use the same GNM head across levels.

For MCP, use `create_gnm_head` or `edit_gnm_identity` and poll `animation_state`. On success, `get_character_summary` exposes `rig_bones`, `gnm_head`, `studio_model` and `game_model`. Preview paths are temporary until `save_character`. Use `restore_original_head` to return to the imported head.

## Open a cooked character in the editor

Use **File → Open or import**, **Ctrl+O**, or drop a skinned `.naneasset.json` onto the studio window. Keep its mesh, skeleton, animations, materials, textures and optional NMR1 file in the original asset tree. You can also launch directly with `nane_character_studio.exe --project C:\Game --character C:\Game\assets\actors\hero.naneasset.json --focus-face`. Use a NaneTools SDK with `load_model_with_morphs` and the NMR1 skinning shader.

The editor shows the original geometry, material slots, clips and available morph controls. Right-drag to orbit, middle-drag to pan, use the wheel to zoom, **F** to frame the mesh and **G** to focus on the face. Select a clip, press **Space** or drag the timeline. Moving a morph slider pins its weight over the animation. Uncheck it to resume following the clip. For imports without a GNM replacement, **Save pose** or **Ctrl+S** saves pins beside the model in `hero.nanepose.json`. The editor restores those pins on open. This leaves game assets unchanged. Procedural generation, sculpting, painting and cooking require the source `.nanechar.json` package. Separate performance voice tracks play in performance mode.

With `--mcp-stdio`, call `load_character` with the model path, inspect `get_character_summary`, then call `set_morph` with a name and a weight between -1 and 1 (or null to release). `save_character` returns the pose or revision path and includes `game_model` when the model is published.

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
- `Ctrl+S` saves the editable character and updates the game model, or saves a pose on a morph-only import.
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

**Cook & Verify** loads the staged model, textures, audio, dialogue, localization and prefabs through the engine loaders before publishing them. A failed replacement restores the previous cooked outputs as a set. If the studio exits during publication, exporting the same character again first restores the previous set. Each character has its own writer lock. Its temporary files and recovery journal live beside the project or its asset root. A multi-file update completes when the cook reports success. A failed preview cook keeps the previous model resident in the viewport.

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
- Pass the exact `active_character` path from `list_project_characters` as `path` to `delete_character`. Use a `path` from the returned `trash` list with `restore_character`.
- `animation_state` returns `clips` and `removed_clips`. Pass an exact label as `name` to `preview_animation`, `remove_animation` or `restore_animation`.
- Workspace & project management: `list_project_characters`, `load_character`, `new_character`, `set_workspace_tab`, `cook_character`, `get_character_summary`, `save_character`, `request_quit`
- AI generators: `ai_generate_full_character`, `ai_generate_body`, `ai_generate_outfit`, `ai_generate_acting`
- `edit_brush_history` takes `layer` (`sculpt` or `paint`) and `action` (`undo`, `redo` or `clear`). The result includes the sample count and availability of undo and redo.

## Build and distribution

The Windows x64 ZIP includes the runtime. Extract the entire archive and start `nane_character_studio.exe` or install it from Nain Launcher.

Source builds require Visual Studio 2022 Desktop development with C++, CMake and the Release NaneTools SDK with [NMR1 morph support](https://github.com/nan-engine/nane/blob/ba7576242b5d8589c47b0519c61115bb8e03a407/docs/CHARACTER_MORPHS.md). Character Studio 0.1.4 uses [NaneTools 0.1.18](https://github.com/nan-engine/nane/releases/tag/0.1.18). With the matching engine checkout built in a sibling `nane` directory, run these commands from the Character Studio repository in a Windows command prompt.

```cmd
cmake --install ..\nane\build\windows-release --component NaneTools --prefix "%LOCALAPPDATA%\nane\SDK\0.1.18\windows-release"
set "NaneTools_DIR=%LOCALAPPDATA%\nane\SDK\0.1.18\windows-release\cmake"
scripts\build_windows.cmd
```

The application and its private runtime are in `build\windows-release\bin`.

On a Windows machine with Vulkan, run `python -B tests\animation_library.py build\windows-release\bin\nane_character_studio.exe`
to check removal, reopening and restoration on a temporary copy of a bundled character.

To distribute a tagged build, put the application EXE, DLLs, resource directories and licenses at the root of `nane-character-windows-x64.zip` and attach it to the matching GitHub Release.
