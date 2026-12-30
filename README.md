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
The base finish is part of the surface material.

* **Wardrobe** (shortcut **2**) opens clothing controls next to **Face**. On a
  GNM Body, pick a pattern to open **Tailor**, adjust the fit and choose
  **Bake & return**. **Properties** lists the equipped pieces. Change **Tint**
  or **Fabric** to update an entire piece while keeping the cut and fit.
  **Edit fit** reopens the saved pattern. Use **Remove...** to take a piece off.
  **Base layer** changes the top and leggings colors even before adding a garment.
  Press **Apply base colors** to refresh the underlying body material.
  Press **Ctrl+S** in Studio to save the outfit with the body.
* On a template, the same button opens **Wardrobe & Paint**, including the
  original garment, shoe and accessory library. Those meshes use the template rig.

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
  the previous revision. Keep the [Dev source archive](#dev-v2-character-sources)
  or, for loose projects, the model, adjacent `.studio.json` and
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

Use **Groom** for guided hair, braids, ponytails, brows, lashes and facial hair
on native templates and GNM Body. [Groom workflow and MCP examples](docs/GROOM.md)
cover simulation, cutout relief, in-game TressFX and the matching NaneTools SDK.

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

On a SOMA-30 or GNM Body rig, **Unbake & edit** opens the [SOMA animation editor](docs/SOMA_ANIMATION.md).
For agent-driven editing, start with the [MCP workflow and command reference](docs/SOMA_ANIMATION.md#mcp-workflow).
Start from GEM-X video capture, Kimodo, a SOMA-30/77 NPZ, or **New SOMA animation**. Edit body and finger layers,
extract IK paths, match takes, warp root motion and check foot contacts before saving a
new playable clip. Choose **Open layers** on the saved take to continue editing.
**Export SOMA NPZ** writes the selected motion with its rate, root travel, contacts and any
SOMA-77 detail. **FBX / Cascadeur** contains the optional external exchange tools.

To remove a clip from the current character's list, select it and click **Remove**
below the list, or right-click its row and choose **Remove from list**. Click
**Removed** beside the search box and select a clip to restore it. Studio saves
the list in `removed_clips.json` in that character's motion folder or in
`removed_clips.studio.json` in the Dev V2 store for imported models. Removing a
listing preserves the animation, prompt, shared clips and Cascadeur exchanges.

### Local video motion capture

Open a GNM Body or SOMA-30 character. In **Animations → Motion Capture / GEM-X**
choose a video with one full-body performer. Set a start and length in seconds.
Length zero uses the remainder up to 60 seconds. Use **Estimate camera rotation**
for pans with visible background detail. Click **Capture & edit**. Studio saves
the original take, then opens 30 fps SOMA-77 layers. Save edits under a new name.
For a preview first, clear **Open in SOMA editor** and use **Unbake & edit** later.

**Auto** prefers a compatible NVIDIA CUDA device, then a hardware DXGI adapter
for DirectML, then CPU. A failed accelerator can trigger a CPU retry in Auto.
Explicit choices return errors if the selected accelerator cannot run.
DirectML accelerates the person detector and both DINOv3 encoders. The pose
heads and temporal model run on CPU in this mode. CUDA uses PyTorch for the
pose and temporal models with CPU person detection. All modes run the SOMA
contact solver on CPU. This workflow processes recorded video locally.

First capture installs missing dependencies. **Install / verify GEM-X** prepares
the selected device ahead of time. Allow roughly 16 GiB for the models, shared
CPU/DirectML environment and DirectML cache, plus download and temporary space.
CUDA uses a separate environment and shares the model files. The default root
is `%USERPROFILE%\.nane\CharacterStudio\gem-x\v1`. To change it, set
`NANE_GEMX_HOME` to an absolute directory before launching Studio. The installer
adds `v1`. **Cancel** stops the background job and keeps completed downloads.
The models stay outside the project and Studio distribution. See the
[GEM-X code and notices](https://github.com/NVlabs/GEM-X/tree/4aef1452e5df171deff4f293c08e643eb450981e),
[GEM-X weights](https://huggingface.co/nvidia/GEM-X),
[SOMA-X assets](https://huggingface.co/nvidia/SOMA-X) and
[detector setup](https://github.com/NVlabs/GEM-X/blob/main/docs/PRETRAINED_MODELS.md)
for upstream terms and credits.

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
  in Studio. The `.studio.json` profile (inside the source archive in Dev V2) points to a new model under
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
For imported models in binary Dev V2, [saved takes and their editable layers](docs/SOMA_ANIMATION.md#storage-and-interchange)
use virtual paths under `characters/motion/models` in `assets/store.nane`.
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

* For a project `.nanechar.json`, Studio saves the editable document and verifies the generated model, materials and clips. **Cook & Verify** also publishes dialogue, voice files, localization and prefabs. Dev V2 replaces the owned package as a whole. Subsequent saves rebuild the optional outputs enabled by the last cook.
* For a GNM replacement on an imported body, Studio updates the existing game model and records an editable revision. Loose projects keep the profile beside the model. Dev V2 keeps the profile and all versions inside the archive.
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

### Dev V2 character sources

In a project with `assets/store.nane`, scenes use the logical path
`characters/<slug>/<slug>.naneasset.json`. Studio opens that path through
`--project <root> --character <slug>`, an explicit logical model path or MCP
`load_character`. The model path need not exist on disk. Never unpack the
character into the project or copy worker output to `assets`. The raw
`scripts/motion/studio.py` worker refuses working directories anywhere inside
a Dev V2 project. Use a private temporary directory for standalone worker tests.

* Use MCP `new_character`, wait for `animation_state.busy` to clear and check
  `error`. Creation publishes the body. After Tailor **Bake & return**, use
  **Save & update game** or `save_character`. A pose-only save changes the archive.
* Keep `art/studio/characters/<slug>.nanestudio` in source control with the Dev
  store. This single ZIP archive holds the original, profile, portrait, pins,
  licenses, materials, Tailor recipes and revision history. Studio opens it in
  a private temporary workspace. The game reads the typed package through VFS.
  Without the archive Studio can preview the game model and animate it. To edit
  the body again, restore the matching archive.
* Template recipes remain in `characters/*.nanechar.json`. Studio-generated
  template portraits use `.naneportrait` archives. Keep any linked original
  photos, Blender scenes and Cascadeur projects with their source files.
* For publication, `StudioAssetPublication::begin` reserves the private import
  directory. `publish_binary_package` verifies ownership and replaces the
  runtime dependencies in one catalog update. The prior implementation used
  `begin_editable` with loose local entries under the project asset root. That
  also committed the unpacked source tree. The new writer only promotes the
  source archive after the catalog switches. Reopening recovers a pending
  archive when its revision matches the store.

#### Bring an existing Studio folder into Dev V2

Close Studio. From the Character Studio checkout run the first command for a
dry run and the second to migrate a dedicated character folder.

```powershell
python -B scripts\migrate_character_sources.py C:\Game hero
python -B scripts\migrate_character_sources.py C:\Game hero --apply
```

The tool verifies every archived file against the original, then moves the
whole original folder outside the project to `C:\Game-studio-backups\hero`.
Use `--backup <unused-folder>` on the same volume to change the destination.
For a folder already rescued outside the project, run
`python -B scripts\migrate_character_sources.py C:\Game hero --source C:\Rescued\hero --apply`.
That folder stays in place.
Existing archives, conflicting folders, linked paths and missing revisions
stop the operation. The tool leaves the store untouched. Reopen the model
and save in Studio to publish an unpublished worker result. Keep the backup
until the model, earlier versions and Tailor patterns have been verified.

### Tailor

Open **Wardrobe → New garment** or **Tailor** on a character template or GNM Body. The `--tailor` flag opens the fitting room directly. Each of **Upper**, **Lower**, **Outer**, **Footwear**, **Headwear**, **Gloves** and **Neckwear** stores one editable garment or pair. Draft **Jeans** first, choose **Bake & return**, then draft **Hooded jacket**. The lower layer participates in the jacket fitting. **Ball gown** has separate bodice, sash and skirt pieces. **Blank** starts a custom cut.

1. In **Split** or **Pattern**, drag corners and add points. Open or save a portable `.pattern.json` file. Measurements use metres internally. **Open** adjusts a measured pattern to the current body. Hold Shift while clicking **Open** to keep the original proportions and scale by height alone. **3D fit** shows the same panels on the mannequin. Use the wheel to zoom, right drag to orbit and middle drag to pan.
2. Draw a **Hole** inside a panel or drag a **Slit** from an edge. Both tools also work on the 3D surface. Refine the opening in the pattern. Select **Sew**, click two edges and use **Reverse** to change which endpoints meet. The arrows show stitch direction. **Unpick** releases a pair. Splitting a stitched edge opens that seam.
3. Change **Fabric** per piece or enable **Edit all panels**. Adjust the tint, weave, imported print, physical thickness, mass, stretch, bend stiffness, spring back and damping. The print is stored as a repeating 256 × 256 RGB swatch. **Binding & stitches** controls hems, thread and surface details. Pocket outlines, zipper teeth and belt loops are texture details. **Volume & cut** controls the skirt sweep, initial gathers and optional hoop support.
4. Press **Space** to start or pause. **Step** advances 1/180 second. Drag with **Pull**, scroll while holding to change depth and release with Shift to pin. **Pin** toggles an attachment. Use **Reset fit** to start from placement guides. Ctrl+Z and Ctrl+Y restore edits. A recut interpolates the previous fit and painted weights in panel coordinates.
5. Open **Pose & weights** to compare **Bind**, **Sitting**, **Arms up**, **Step** and **Squat**. If Studio has a selected animation, **Clip frame** lets you scrub or step through it. Adjust **Pose blend** and release the slider. **Arm spread** rotates both arms out for this preview. Use **Original pose** to undo the offset. The animation and bind fitting stay unchanged. **Skin only** shows linear skinning. **Cloth** settles the sheet and underlying garments on the posed body with a floor and, for **Sitting**, a seat. Each change of pose starts a fresh test from the bind fitting.
6. Enable **Weights**. Ctrl-click picks the strongest bone. Choose a bone by name and paint with **Set**, **Add**, **Erase** or **Smooth**. Holding Shift smooths. The brush follows sewn edges, respects slits and normalises up to four influences. Use **Set on point** to enter an exact weight between 0 and 1 for one vertex and its sewn copies. **Fit weights to drape** uses the current physical test and captured poses. The **Weight fit** table compares skinning before the edit, Cloth and the resulting weights. Expand **Limits & panel errors** to see rejected changes and the remaining error in each pattern piece. Use **Undo** or **Reset to auto** to discard weight edits.
7. To retain folds that bones cannot reproduce, settle **Cloth**, then choose **Capture drape**. This includes supporting garments in the same undo operation. Switch between **Skin only** and **Baked poses** with simulation off. Scrub the transition and use **Refine in-between** where the lining or fill needs adjustment. If that fit fails, settle Cloth at that angle and capture it. Repeating a pose replaces its capture. **Remove** frees matching lower-layer captures too. Shift-click to remove only the current garment's key. Bind remains the zero pose. Recutting or refitting in bind clears the affected captures.
8. **Bake & return** builds a skinned mesh with UVs, hem thickness, material maps and the edited weights. On GNM Body, **Keep full body** preserves all skin triangles for inspection. **Include selected animation** adds the current take and **Include pose test clips** generates a round trip for each capture. Ctrl+S in the main Studio saves the character and updates its game model. Ctrl+S inside Tailor saves the pattern alone. Reopen the garment's slot to edit the fitting. [Clothing in motion](docs/TAILORING_RUNTIME.md) covers export limits, playback checks and possible future support for runtime pose driving and local physics.

**Check clipping** pauses the simulation. Red points mark vertices or triangle centres more than 1 mm inside the body. Pink rings mark triangles that cross the body, another garment underneath or the seat. Amber points mark triangles that cross another triangle in the active garment. **Body overlap** counts arm and hand faces crossing the rest of the body before dressing. Expand **Most stretched edge** for the panel, seam, rest length and current length. The crossing report separates exterior, lining and rim pairs. When the source animation leaves no gap, test **Arm spread** and check the original pose separately. Both tests include the full exterior, lining and exposed edges. Use **Focus deepest**, **Focus contact** and **Focus crossing** to inspect them. The underlayer counts refer to the body. The samples can miss a thin intersection, and the crossing test excludes touching and coplanar faces. **Strain** shows stretched edges. Review both sides and the side view, particularly where a sleeve meets the torso or a thigh meets the waistband.

#### Shoes and winter accessories

Start in **Wardrobe → New garment**. Use **Custom fit** before sculpting. Measurements are millimetres on a 178 cm reference body and scale with stature. The contours also use local measurements from the actual character. Changing measurements recuts the pattern, keeping edits to the outlines, sections and materials. A recut from the guides replaces freehand 3D pulls. Save the fitted garment with **Bake & return** and Ctrl+S in Studio.

| Pattern | Fitting and construction |
| --- | --- |
| Shoes / Winter boots | Each foot has a measured last, an upper with nine cross sections, and a closed outsole. The heel counter and toe box widen independently. Adjust sole height, collar height above the ankle, side and instep ease, toe room and extra heel thickness. Heel thickness raises the back of the sole wall. The sole curves up at the toe and the chevron layout leaves room under the arch. Select a panel and use **Both soles** or **Both uppers** to edit the pair. Uncheck to change one piece. The sole follows the foot bone and the shaft blends into the shin. Open **Lacing** and **Outsole tread** to model the hardware and contact surface. **View upper** and **View sole** frame the selected design. |
| Knit beanie / Trapper hat | Adjust the forehead drop, hair allowance, crown rise, turn-up and optional ear flaps. Four gores shape the crown and the turned band. Use **Binding & stitches → Details** to choose rib knit, shearling or waxed hide. The trapper has separate chin tabs. Check the result with the intended hairstyle in Studio. The allowance does not simulate hair compression. |
| Gloves | The hand panel traces the character's fingers on both sides of the hand. Its contour trims both faces together at mesh resolution. Use finger ease, cuff length, wrist ease and the open fingertip cut. Each ribbed cuff has two sewn panels. |
| Scarf | Two folded panels wrap around the neck. The two ends are sewn to the front edge. Use **Wool tartan** under **Weave** and adjust the pattern repeat. Select an end and set **Binding & stitches → Fringe mm** to change the yarn length or set it to zero. Set wrap height, neck ease, width and lengths. Bake the jacket first, settle the scarf with **Simulate**, then check contact. |

### Shoe construction

- **Lacing** follows the fitted vamp. Choose criss-cross or straight bars. Set the number, diameter and spacing of the eyelets, length of the laced area, cord diameter, tied bow and cord and hardware colours. **None** removes the facing, tongue and hardware.
- **Outsole tread** fits the front and heel of each foot independently. Choose chevrons, staggered blocks or a smooth sole. Set the row count, depth below the outsole, channel gap, bevel and rubber colour. Check ground clearance with the intended foot placement in the game. Increasing depth adds material below the sole and leaves the skeleton unchanged.
- **Cuff** and **Welt** control the rolled collar and stitched rim. Set either to zero to omit it. Lengths use reference millimetres at 178 cm. **Fewer segments** reduces subdivisions on the laces, eyelets and leather strips. **Spacing** changes the density of the underlying physical shell. The inspector gives the triangle count for the whole pair.
- The attachments use the fitted surface and its skin weights, including painted weights. They share the garment's material atlas and mesh section. Inspect the silhouette in **Pose & weights**. They follow the rig without a separate cord simulation. Outer layers reserve space for the trim using its projection above the fitted surface. The fitting report counts shell intersections. Check loose ends in the exported mesh too.

For a freehand shoe start with **Blank**, select **Footwear** under **Bake into**, enable **Hold shape**, remove the original pins and choose the panel's **Attachment**. Use **Placement** and **Add shape sections** to bend a flat panel into a last. Under **Shape sections**, move the five XYZ control points in each row. Add or duplicate panels, join the edges and assign each sole to the corresponding foot. **Frame selected piece** zooms to the work area. The measured patterns expose the same section editor. Use **Toe quarter** to assign the two front halves of each upper and outsole to the negative and positive transverse sides of the last. Front sections run from the side to the centre toe seam. Use at least five rows from collar to base. Lacing reach is measured along the centre seam down to the penultimate row. For a sole the third row marks the perimeter where the sidewall turns under the foot. Rear halves run from the centre heel seam to the side.

For a panel with sections, **Volume & cut → Smooth guides** rounds the transition between measured contours. On flexible cloth, **Set folds from guides** uses the initial drape for rest lengths and bend angles. Set the material crease retention to zero to keep the initial folds through simulation. The scarf uses this option. Fringe attaches to free edges along the last section. Its yarn follows the hem through rig motion and captured drapes. The collision report covers the cloth shell and excludes attached yarn.

Formed pieces keep their shape while fitting. Use **Pull** to sculpt, **Pose & weights → Skin only** to check motion and **Weights** to edit individual influences. The scarf uses the cloth solver and supports captured drapes. Check clipping after changing dimensions and for the specific motions to ship.

The MCP action `footwear` updates a subset of the current shoe settings. For example, send `{"action":"footwear","footwear":{"lacing":1,"pairs":8,"cord":4.5,"tie":true,"tread":2,"rows":9,"depth":7,"compact":true}}`. Use `lacing` values 0, 1 and 2 for none, criss-cross and straight bars, and `tread` values 0, 1 and 2 for smooth, chevron and staggered blocks. State includes `footwear`, `shell_triangles` and `detail_triangles`.

The MCP action `measure` accepts a `dimensions` object with any subset of keys returned in `pattern.dimensions`. For example, after opening `Winter boots`, send `{"action":"measure","dimensions":{"sole":24,"shaft":110}}`. The Windows test `python tests/tailoring_workflow.py build/windows-release/bin/nane_character_studio.exe --accessories` checks the assembled outfit, saved sections and reopen, including a subsequent GNM face edit when the local models are installed.

#### Thickness and folds

In **Fabric**, enable **Edit all panels** for an entire piece of clothing, or select a panel to give it a separate construction. Try **Insulated** for a smooth shell or **Quilted** for stitched channels. **Lining & insulation** controls lining thickness and tint, filling depth, compressibility and quilting pitch. A zero filling depth gives a plain textile with optional lining. The displayed depth is the relaxed value. **Thickness map** shows the compressed depth in millimetres on the pattern and 3D surface. Hover over the garment in 3D to read the total, combined textile and lining, and remaining fill. Sewn edges, pressure between facing surfaces, stretch and tight bends reduce the local depth. The solver treats these layers as bonded. They share in-plane movement and have one compressible filling depth per sewn point. An independent garment in another slot can slide against this one.

On a filled panel, the lining wraps around the exposed edge and the fill tapers toward it. The bend constraint follows the turns in the pattern and keeps pinned samples fixed during that pass. For a smooth padded rim, leave room between pins. To inspect a saved fit from an earlier build, run **Check clipping** before and after **Simulate**. Reopening the slot keeps the previous positions, so resettle the fabric and choose **Bake & return** to update it.

**Width ease %** controls the relaxed width across the grain. A small negative value draws the garment in. **Length ease %** adds or removes length along the grain, which affects how much fabric can gather at a cuff or bend. Check strain after large adjustments. **Warp stretch** and **Weft stretch** control lengthwise and crosswise compliance. Uncheck **Match weft to warp** to set these independently.

The **Jeans** draft uses **Denim**. For a heavier fabric, enable **Edit all panels** and choose **Heavy denim** (3.2 mm, 550 g/m²). To compare materials, switch between **Cotton** and **Heavy denim** on the same saved cut. Refit, then use **Pose & weights → Squat → Cloth**. The solver samples the two yarn directions and both diagonals of each triangle. Compressive strain drives buckling, **Crease retention** controls how much of a fold persists, and **Spring back** controls recovery. The smallest visible fold depends on the particle spacing.

The bake uses the same exterior, reverse side and closed edge strips as the fitting room. The lining can have its own region of the UV atlas. Every expanded vertex inherits the skin weights of the sewn point. The saved garment keeps both the settled filling depth and the local textile thickness after compression. Saving a portable pattern keeps the uncompressed material settings.

A portable drawing based on a measured draft includes its original reference contours. On import, Studio remeasures the destination body, maps the outline, holes and slit points by their distances to the reference edges and moves the placement guides and pins. The authored materials, sewing and manual pin offsets stay with the pieces. Newly added panels without reference contours and older drawings scale by height. Use **Check clipping** after changing the wearer. Skin weights and the settled shape live with the character, separate from the portable drawing. In MCP, use `action="pattern"` with the exported `pattern` object. Set `"grade":false` for height scaling only. The `recut` action always edits the current fit.

The previous wardrobe library in `assets/character_templates/wardrobe` remains available for existing outfits, shoes and accessories. A tailored top or bottom takes precedence over the library selection for its slot. Source credits ship with Studio and in each cooked model that uses the library. Use **Cook & Verify** to publish a template character.

For an isolated Windows workflow test, run `tests/tailoring_workflow.py` with the path to the Studio executable. MCP exposes the `tailoring` tool. For example, open a jacket with `{"action":"open","style":"Hooded jacket","steps":180}`, then test with `{"action":"pose","pose":"Arms up","drape":true,"steps":120,"check":true}`. The `weights` action accepts a bone name or index, a point index, brush mode, radius in metres, strength and target. The `learn` action adjusts weights from the current physical test. Use `fit` to resume the bind fitting and `bake` to apply it. The result includes `learn_report` after learning. To inspect the same pose without simulation use `{"action":"pose","pose":"Squat","blend":0.5,"drape":false,"corrected":true,"check":true}`. Use `capture` on a settled pose, `refine` on a baked transition and `remove_capture` with a zero-based `sample` index and optional `with_layers:false`. On a GNM Body the optional bake flags `full_body`, `pose_clips` and `include_clip` default to off for a new character.

#### Transfer a wardrobe to an imported rig

Open the **target** character in the same project's assets. In **Game model**, choose a saved wardrobe source. The source and the target keep separate editable documents. Saving the source makes a linked target out of date. Review the new fit and save the target to update its public model.

* For a cut already fitted to the target, select **Source reference...** and choose the source revision corresponding to that fitting. Studio transfers differences in each local surface frame. The initial source defaults to the current revision. With an unchanged cut this preserves the existing custom fit. **Keep target weights** retains helper bones. The original calibration is reused on later exports.
* For a new cut or changed topology, select **Fit to bones**. Studio follows matching bone names and ancestor chains. Check the result against the actual target clips, especially wrists, neck and footwear. This mode estimates a new fit and can require adjustment.
* **Choose sections...** selects which meshes to move, including the body if needed. By default only tailored sections are considered. **Use source materials** copies their maps into the target revision. Otherwise the existing compatible materials stay in place. **Compare rigs** runs the checks without modifying the preview. Review hierarchy, bind differences, left/right assignments, edge lengths and seams. **Preview fit** stages the result. Ctrl+S publishes it. **Check version** displays the path, active revision, time and source status. **Undo saved revision** rolls the public model and editor profile back together.

If the target animation folds a thick garment inside out, pause on the affected frames. In **Game model → Fit folds to poses**, use **Add current pose** for up to eight distinct frames on the target rig. Include different motions and an ordinary standing pose. **Start with target weights** keeps the fitted rig as the starting point. Run **Compare rigs**, expand **Pose checks** for each garment and compare the layers. Then use **Preview fit** and inspect the animation between the selected frames. This optional [weight fitting pass](docs/TAILORING_RUNTIME.md#fitting-a-fixed-target-rig) adds no bones or runtime simulation. Remove all frames to skip the pass on the next transfer.

MCP exposes `fit_target`. For example, `{"source":"characters/source/source.naneasset.json","mode":"calibrated","sections":{"cloth_outer":"coat"},"keep_weights":true,"source_materials":true,"inspect":true}`. Paths are relative to project assets or absolute within them. Use `reference` for the source baseline, `mode:"bones"` for an initial bone fit and `inspect:false` to stage the result. Wait for `animation_state` to finish, inspect `transfer` and `publication`, then call `save_character`. Reuse the saved link by omitting the source. The target keeps its own skeleton and clips. Captured drapes on a different rig are not transferable as animation controls.

An optional `fold_poses` array accepts a `label` and a `skin` object per frame. Map **every target skin joint name** to the first three rows of its model-space skin matrix (global pose times inverse bind), twelve row-major numbers. Omit trailing `morph:` controls. The saved link retains the samples in the editable revision. Pass `"fold_poses":[]` to clear them. See `transfer.sections[].fold_fit` for adjusted point counts and the measurements for each pose.

Pass `"radius":0` for an exact point edit. For an animation sample use `{"action":"pose","clip":"run","time":0.31,"drape":true,"steps":135,"check":true}` on a character with that clip. Use `yaw`, `pitch`, `zoom` and an optional world-space `focus` vector for close comparisons. For a pose test, `arm_spread` accepts 0 to 30 degrees. Set it to 0 to restore the sample. An explicit clipping check returns `hand_body_crossings` for the input pose. Include `"surface":true` only when inspecting the full geometry. It returns the sheet and exterior positions, triangle indices, panel identifiers, welded point indices and local coordinates. With `check` enabled, `body_crossings`, `support_crossings` and `self_crossings` describe the simulated sheet. Their `shell_` counterparts cover the complete mesh including the lining and sealed edges. Compare against `shell_crossings` for the full self-intersection count. When both `surface` and `check` are set, `penetrating_points`, `crossing_points` and `fold_points` give the corresponding zero-based indices on the sheet. These match the red, pink and amber markers in the editor.

With the fitting room open, `{"action":"fabric","fabric":"Quilted","fill":0.034,"lining":0.0011,"quilt":0.125,"ease":-0.085,"steps":175}` applies the same construction to all panels. Pass a zero-based `panel` for one piece. Lengths use metres. Pass `"thickness_map":true` for a measured comparison. The reply includes `min_thickness_mm` and `max_thickness_mm`. A seated clipping check also reports `seat_gap_mm` for the closest point above the seat footprint. Both `ease` and `length_ease` are fractions. Select `Heavy denim`, `Cotton` or another preset to compare the same cut under different loads.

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
- [SOMA animation over MCP](docs/SOMA_ANIMATION.md#mcp-workflow) covers generation, unbaking, layer and IK edits, validation, versioned saves and NPZ exchange. Call `soma_animation` with `{"action":"help"}` to read the installed guide.
- Workspace & project management: `list_project_characters`, `load_character`, `new_character`, `set_workspace_tab`, `cook_character`, `get_character_summary`, `save_character`, `request_quit`
- AI generators: `ai_generate_full_character`, `ai_generate_body`, `ai_generate_outfit`, `ai_generate_acting`
- `edit_brush_history` takes `layer` (`sculpt` or `paint`) and `action` (`undo`, `redo` or `clear`). The result includes the sample count and availability of undo and redo.

## Build and distribution

The Windows x64 ZIP includes the runtime. Extract the entire archive and start `nane_character_studio.exe` or install it from Nain Launcher.

Source builds require Visual Studio 2022 Desktop development with C++, CMake and a Release NaneTools SDK with [NMR1 morph support](https://github.com/nan-engine/nane/blob/ba7576242b5d8589c47b0519c61115bb8e03a407/docs/CHARACTER_MORPHS.md), TressFX and `publish_binary_package`. With the matching engine checkout built in a sibling `nane` directory, run these commands from the Character Studio repository in a Windows command prompt.

```cmd
cmake --install ..\nane\build\windows-release --component NaneTools --prefix "%LOCALAPPDATA%\nane\SDK\studio-dev\windows-release"
set "NaneTools_DIR=%LOCALAPPDATA%\nane\SDK\studio-dev\windows-release\cmake"
scripts\build_windows.cmd
```

The application and its private runtime are in `build\windows-release\bin`.

On a Windows machine with Vulkan, run `python -B tests\animation_library.py build\windows-release\bin\nane_character_studio.exe`
to check removal, reopening and restoration on a temporary copy of a bundled character.

To check layered SOMA editing on a synthetic Dev V2 project, run
`python -B -X utf8 tests\soma_dev_store.py build\windows-release\bin\nane_character_studio.exe ..\nane\build\windows-release\bin\nane_content_cooker.exe`.
The test creates its own rig and removes the project on exit.

To check GNM creation, outfit replacement, portrait editing and store-only reopening through offscreen MCP, install the GNM models and run
`python -B tests\gnm_dev_store.py build\windows-release\bin\nane_character_studio.exe ..\nane\build\windows-release\bin\nane_content_cooker.exe`.
The test creates and removes a temporary Dev V2 project.
Run `tests\character_package_dev_store.py` with the same arguments for template
Save, Cook & Verify, repeat publication, blocked output paths and portrait edits.

With the GNM Body models installed, run
`build\windows-release\bin\character_studio\motion\python\python.exe -I -B tests\gnm_wardrobe.py build\windows-release\bin\nane_character_studio.exe`
to verify fitting, material changes, saving, reopening and removal on a disposable body.

To distribute a tagged build, put the application EXE, DLLs, resource directories and licenses at the root of `nane-character-windows-x64.zip` and attach it to the matching GitHub Release.
