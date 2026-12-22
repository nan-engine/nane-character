# SOMA animation in Character Studio

Kimodo's [SOMA model](https://github.com/nv-tlabs/kimodo/blob/main/docs/source/key_concepts/skeleton.md)
generates the 30-joint body. Its [77-joint export](https://github.com/nv-tlabs/kimodo/blob/main/docs/source/user_guide/output_formats.md)
can fill missing fingers with a [relaxed pose](https://github.com/nv-tlabs/kimodo/blob/main/kimodo/skeleton/definitions.py#L236-L245).
Changing the joint count alone does not add movement. Use the extra channels for
captured fingers or to animate a grasp. Use the contact, IK and timing tools to
improve a walk.

## MCP workflow

If already connected, call `soma_animation` with `{"action":"help"}` for this
workflow. For the command table use `{"action":"help","topic":"commands"}`.
For canonical joint names use `{"action":"help","topic":"joints"}`. Help
does not require an open character or animation.

Start one Studio process per editing session. Use absolute paths. Set
`NANE_OFFSCREEN_CAPTURE=1` and `SDL_AUDIODRIVER=dummy` in the child environment for
an unattended session with no interactive window. The local models must already
be installed when using `--offline`.

```powershell
& "C:/GDF/nane-character/build/windows-release/bin/nane_character_studio.exe" --project "C:/path/to/project" --character "C:/path/to/body.naneasset.json" --offline --animations --mcp-stdio
```

Connect an MCP client over stdio. Let it initialize the session and list tools.
For a raw transport, use [MCP initialization](https://modelcontextprotocol.io/specification/2024-11-05/basic/lifecycle)
and one JSON-RPC message per line. A [tool call](https://modelcontextprotocol.io/specification/2024-11-05/server/tools)
looks like this.

```json
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"soma_animation","arguments":{"action":"state"}}}
```

Decode the JSON in `result.content[0].text`. Check for JSON-RPC errors or
`isError` first. The examples below show only tool arguments. Send one call at
a time and read its response before choosing the next command.

### Choose a source

1. Check `get_character_summary`. To switch actors, use `list_project_characters`
   and `load_character` with `path`. Check `soma_animation` with `{"action":"state"}`.
   Outside the editor expect `editing=false` and `supported=true`. If a document
   is already open, inspect it before making changes.
2. Read `animation_state`. Use one of the following starting points.

| Starting point | Tool | Arguments |
|---|---|---|
| Library | `preview_animation` | `{"name":"<exact label from clips>"}` |
| Local Kimodo | `generate_take` | `{"name":"walk","prompt":"A person walks forward naturally, then comes to a stop.","model":"rp","frames":90,"steps":32,"seed":42}` |
| SOMA-30 or SOMA-77 | `import_soma` | `{"name":"capture","source":"C:/path/to/motion.npz"}` |
| Empty timeline | `soma_animation` | `{"action":"new","frames":61,"fps":30,"name":"reach"}` |

Kimodo accepts `rp` or `seed`, 30–300 frames and 1–200 steps. For generation,
import and export, poll `animation_state` until `busy=false`. Stop on a nonempty
`error` or a timeout. Check `selected` before editing. Do not resubmit a pending job.

For a selected clip, call `soma_animation` with `{"action":"unbake"}`. This
keeps root travel unless you pass `in_place=true`. For an existing layered take,
use `{"action":"open"}` to resume it. A `new` document is already open.

### Edit, verify and save

The following sequence assumes at least 22 frames and a moving body. Check the
baseline `contacts`, `before`, `after`, `frames`, `fps` and `soma_joints`.
Each line is a separate call to `soma_animation`.

```jsonl
{"action":"add","name":"Torso accent","additive":true}
{"action":"key","frame":15,"joint":"Chest","degrees":[0,12,0],"radius":6}
{"action":"cleanup","enabled":true,"placement":1,"lock":1}
{"action":"event","frame":15,"name":"latch","kind":2}
{"action":"seek","frame":15}
```

Compare the resulting `positions` with `compare` using `source=true`, then
restore `source=false`. Check `after.slide_m_s`, `penetration_m`, `ik_error_m`,
`support_error_m` and `gravity_error_m_s2` against the baseline. Seek to the
corresponding peak frames. A slide speed of zero with no `planted_frames`
does not establish a good foot lock. For loops also check `seam`. Use `undo`
to revert a bad edit. See [what the checks measure](#what-the-checks-measure).

```jsonl
{"action":"save","name":"walk_accent"}
{"action":"close"}
{"action":"open"}
{"action":"seek","frame":15}
{"action":"close"}
```

1. Record `saved` from the save response. It is the exact new library label.
   Check `dirty=false` and that `close` returns the same label in `selected`.
2. On reopening, verify the layer names, frame count, rate, events, joint count,
   target positions and contact intervals. Compare the same frame with the
   pre-save result. To reopen in a new session, first pass the saved label to
   `preview_animation`. Use `open` to retain the layers.
3. After closing, check `animation_state.selected` again. To write a portable
   clip, call `export_soma` with `{}`, poll to completion and record `soma_output`.
   Confirm that the rotation matrix shape, frame rate and foot contacts match the
   intended take. Keep the native folder for future edits.
4. Call `request_quit` with `{}` when finished with a private process. A dirty
   document blocks closing. Only use `discard_changes=true` for deliberate disposal.

### Command reference

All rows below use `soma_animation`. Frames, layer numbers and indices start at
zero. Ranges include both ends. `frame`, `layer` and `joint` default to the
current selection. For repeatable edits pass them explicitly. Read back
`layer` after adding or reordering, and refresh indices after removal or retiming.
Use [canonical body names](../scripts/motion/soma30.json). Distances are metres,
+Y is up, fades are seconds and quaternions are XYZW.

| Action | Arguments and effects |
|---|---|
| `help` | Choose a `topic` from `workflow`, `commands`, `inspection`, `joints`, `editing`, `checks`, `loops`, `storage`, `verification` or `all`. The joint lists group names by body and detail. SOMA-77 NPZ files interleave these groups. |
| `state`, `select`, `seek` | Get a summary, select a `layer`, `joint` and `frame`, or sample one `frame`. `positions` are in model space. |
| `inspect` | Read one `section` without moving the playhead or changing the selection. See the examples below. |
| `play`, `compare`, `view` | Set `playing` or `source`. View flags include `rig`, `path`, `follow`, `ghost`, `com`, `quad` and `graph`. `focus_hand` selects left (0) or right (1). |
| `add`, `duplicate`, `order`, `remove` | Optional `name` and `additive` for new layers. `order` moves the chosen layer to index `to`. |
| `layer`, `move_fade` | Set `name`, `weight` (0–1), `mute`, `solo`, `additive`, `interpolation` (0 linear, 1 ease, 2 hold), `key_weight` at `frame` or `remove_weight=true`. Move a fade from `frame` to `to`. |
| `key`, `move_key`, `delete_key` | Local `degrees` as XYZ or `rotation` as XYZW. `position` applies to Hips. `radius` is 0–120 frames. Move to `to`. |
| `grip`, `pose` | Hand `side` 0 left or 1 right, `close` 0–1, `spread` −1 to 1. Pose accepts `mirror`, `name`, and `current=true` to key an existing override layer. |
| `extract_ik` | Use `first`, `last` and `joint` (LeftHand, RightHand, LeftFoot or RightFoot) or `all=true` for all four. Creates a new layer. |
| `goal`, `move_target`, `delete_target`, `delete_goal` | Omit `index` to create an interval for a hand or foot at `frame`. Set `first`, `last`, `fade`, `weight`, model-space `target`, `pole` direction, `hold_rotation` or XYZ `degrees`. Reuse `index` from the layer's `targets` for edits. Move a key from `frame` to `to`. |
| `warp` | `first`, `last`, Hips `target` at the end, relative `yaw` in degrees and `enabled`. |
| `cleanup` | `enabled`, `contact_mode` (0 detected, 1 recorded, 2 agreement), `height`, `slope_x`, `slope_z`, `clearance`, `speed`, `travel_x`, `travel_z` in m/s for velocities. Strengths `smooth`, `placement`, `lock`, `balance`, `flight`, `pull` range from 0 to 1. |
| `contact`, `delete_contact` | `foot` 0 left or 1 right, `first`, `last`, `planted`. Delete by manual edit `index`. Detected contact indices are separate. |
| `platform`, `delete_platform` | Set `center`, `width`, `length`, `slope_x`, `slope_z`. Omit `index` to add or pass it to update or delete. |
| `reduce`, `retime` | Reduce a layer or `all=true` with `mm` and scalar `degrees`. Retime the range `first` through `last` to end at `to`. |
| `match`, `mix` | Exact clip `name`, `fade`, `mask` (−1 full, 0 root, 1 spine, 2 head, 3/4 left/right arm, 5/6 left/right leg). Match at `frame` with local `x`, `z` in m/s and `turn` in rad/s. Mix over `first`, `last` with optional `additive`. |
| `loop`, `close_loop` | Set playback `enabled`, or match the seam using `tail` frames and `preserve_turn`. |
| `event`, `move_event`, `delete_event` | `frame`, `name`, `payload` string, numeric `value`, `kind` (0 generic, 1 footstep, 2 sound, 3/4 hitbox begin/end). Move event `index` to `to` or delete by index. |
| `undo`, `redo` | Restore the preceding or following document revision. |

### Inspect a saved edit

Use `state.layers` to find the index of the correction layer. The first new
layer on a standard seven-layer take is 7. A take with finger data can have
more layers. Inspect the layer before querying its curves.

```jsonl
{"action":"inspect","section":"layer","layer":7}
{"action":"inspect","section":"rotation","layer":7,"joint":"Chest","frame":15,"offset":0,"limit":8}
{"action":"inspect","section":"events"}
{"action":"inspect","section":"contacts"}
{"action":"inspect","section":"settings"}
```

`layer` lists channels and IK intervals. `settings` returns warp and cleanup
parameters. `contacts` lists manual edits, while `state.contacts` lists the
resulting stances. Curve sections are `rotation`, `translation`, `fade`,
`target` and `orientation`. Pass the interval `index` for either IK curve.
`value` samples the layer at the requested frame, including additive offsets.
An unkeyed channel has zero items even if its fallback value is nonzero.
Use `state.positions` after seeking to check the final solved pose.

Curves, events and manual contacts return `items`, `total`, `offset` and
`next`. Pass the returned `next` as `offset` until it is null. The default
page size is 32 and `limit` accepts 1–128. Keys include seconds for subframe
samples. Keep indices from the same revision.

For automated scenarios see the [offscreen workflow test](../tests/soma_workflow.py).

## Interactive editing

1. Open a **GNM Body** or a character with the 30 joint names and parent indices in
   [soma30.json](../scripts/motion/soma30.json). The body must be the first 30 joints.
   Studio keeps additional tracks, including OpenXR morphs, in the native clip.
2. In **Animations**, generate a Kimodo take or select a clip in **Properties**.
   **Import take...** accepts a SOMA NPZ or a compatible Nane animation. With no
   source, use **New SOMA animation**. For example, 61 samples at 30 fps span two seconds.
3. Use **Unbake & edit**. The start, end, playback speed and loop setting apply.
   The library's **In place** preview hides horizontal travel. The editor restores that
   travel for contact detection. Use **Follow** to keep a moving body in view.
4. For a small correction, choose **+ Add**. Click the chest, then drag to rotate it.
   Use **Falloff** to spread the change over nearby frames. Zero edits a single key.
   With one key on an otherwise empty channel the value holds for the entire layer.
   Set fade keys at 0, 1 and 0 around the interval to blend the correction in and out.
5. Use **Source** to compare at the playhead, or **Ghost** to overlay the source skeleton.
   **Save new take** writes a new version. Return to **Library** to select it. Open
   the saved take with **Open layers** to continue. **Unbake trimmed copy** starts
   a separate edit of the flattened playback result.

### Keys and layers

Studio splits the body into Root, Spine, Head, Left arm, Right arm, Left leg and
Right leg. It keeps the authored channels. It cannot infer an earlier tool's
controls or layer boundaries from baked samples. **Reduce layer** and **All**
remove interior keys within the local translation and shortest-arc rotation
tolerances, keeping both endpoints. Check the resulting foot and hand positions.
Errors in parent rotations compound along a chain.

Layers evaluate top to bottom. Override replaces keyed channels. Additive applies
local offsets. Layer weight multiplies the animated **Fade** envelope. **M** mutes,
**S** solos. Rename, reorder, duplicate and remove layers in the left panel.
Choose linear interpolation with quaternion SLERP, ease in/out or hold. Hold
changes pose at the next key. Preview and runtime playback sample the baked frames.

Drag a key on its row to move a joint, IK target, fade or event in time.
Dropping on an existing joint key replaces that key. Use **Curves** to drag
rotation channels, hip translation, IK position or layer fade vertically.
Drag the ruler to scrub. Euler angles
can wrap near 180 degrees. The saved rotations are quaternions. **Capture FK pose
as layer** records the composed forward-kinematic pose before cleanup, warp and IK.
**Key pose** and **Mirror pose** insert a full pose into the active override layer.
Mirroring swaps left and right while keeping the hip position.

| Control | Action |
|---|---|
| Space, Left / Right, Home / End | Play or pause, step, jump to boundaries |
| K, Delete | Set or remove the selected joint key |
| Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z | Undo, redo |
| Ctrl+S, Esc | Save a new take, return to the library with an unsaved-edit prompt |
| Right drag, middle drag, wheel, F | Orbit, pan, zoom, frame the body |
| Left drag, Shift + drag | Move hips or an IK target in the view plane, adjust depth |
| Mouse wheel on timeline | Zoom around the pointer |

### Directing the motion

* **Pose**. Use FK for local rotation and Hips for translation. In **IK / Pin**,
  choose a hand or foot and set the first and last frame. **Pin here** holds
  its current position and orientation. **One frame** places a target with
  eased influence around one frame. Drag the effector or use the XYZ fields.
  Move to another frame within the interval and key a different position for a
  moving target. Drag the square to select a target even when the limb cannot
  reach it. Alt-drag a wrist or ankle for FK. Moving an IK key past the end of
  its interval extends that interval. A one-frame pin follows its key.
  Adjust the pole to steer the knee or elbow. **Body pull**
  distributes reach to the pelvis, spine and clavicles before solving the limbs.
  Check the residual in millimetres. A distant goal can remain out of reach.
  **Extract IK path** samples the selected wrist or ankle in model space over
  the range. **All four** extracts both hands and feet on a new layer. Reduce
  the position and orientation keys, then move a target to reshape that path.
* **Hands**. In **Pose → FK / Rotate → SOMA-77 hands**, choose the left or right
  hand, then **Focus**. Add **Open hand** at the start of the reach. At contact,
  set **Grip** and spread, then click **Key grip**. Add an open key at release.
  Select individual finger joints for finer changes. A 77-joint import adds
  Left fingers, Right fingers and End joints to the seven body layers. A new
  grip can also extend a 30-joint take. On GNM hands with shorter chains, the
  first two rotations of each long finger combine at its first knuckle. Studio
  keeps them separate for interchange. Joints missing on the character can
  still be edited and exported, but cannot deform the preview or runtime mesh.
* **Warp**. Set an interval and target position for Hips at its end. The yaw is
  relative to the original motion. The remaining trajectory follows the new
  heading. For a door handle, warp the approach first, then pin the hand during
  contact. For a jump, adjust the root landing point and check both feet.
* **Clean**. Set the ground height, slopes and contact thresholds. For a take
  already stripped of root travel, supply its estimated controller velocity.
  The two foot rows show detected stances. Select a contact to set the range.
  If the input includes heel and toe labels, choose **Recorded contacts** to
  follow them or **Recorded and detected** to require agreement with the motion.
  **Detect by motion** uses joint speed and distance to the ground.
  Override an interval with **Plant** or **Release** before applying foot lock.
  The latest overlapping edit wins. Release allows intentional sliding.
  **Plant feet** enables both horizontal locking and vertical placement.
  Smooth filters local rotations and hip noise. Balance shifts the estimated
  center of mass toward support in slow poses. Flight fits an arc under gravity
  between supported poses for short flights. Select a peak error to seek to it.
* **Match**. Select a saved or embedded take. Specify desired local X/Z velocity,
  turn rate, blend time and region. **Match and add layer** searches the incoming
  take using the engine's motion index, comparing both feet, their velocities
  and future trajectories. It aligns heading and horizontal travel and crossfades
  from the playhead. This is an offline transition with an editable fade.
  **Mix override** and **Mix additive** instead fit the entire second performance
  into a range. Additive uses its first pose as the reference. The arm masks
  include fingers when the incoming take contains SOMA-77 detail. Full-body
  overrides take over the contact labels at 50% effective weight. Muting the
  layer restores the earlier labels. Missing labels fall back to detection.
* **Time**. Set the first and last frame, change **New end** and press
  **Retime selection**. Keys, hand and foot targets, manual contacts, warp,
  extended tracks and events move together. The remainder shifts by the same
  number of frames. Contact detection runs again at the new speed. Place named
  generic, footstep, sound or hitbox events with a payload at the playhead.
  They appear on the last row and travel in the native clip.

### What the checks measure

Distances are in metres, +Y is up. IK goals and ground geometry use model space.
Set a base plane and add up to 32 rectangular surfaces in **Clean → Steps and ramps**.
Choose the foot at the playhead, adjust the center height, X/Z dimensions and
gradients, then turn on placement. Heights are absolute. The highest surface
under each heel, ball or toe pad determines clearance. The wireframes follow
the virtual controller for in-place motion.
Slide measures horizontal ankle speed in detected stance, including any supplied
controller velocity. Depth measures the lowest pad below the plane. Support is the
horizontal distance of an estimated mass center outside a short radius around
the support segment. Running can naturally exceed this static support estimate.
Flight compares estimated airborne acceleration to gravity. Cleanup reports use
the same detected contact windows before and after correction. They do not test
mesh collisions, momentum exchange with props or anatomical joint limits.

The passes run in this order. Compose keyed layers, smooth, warp root motion,
detect contacts, estimate support and flight, then solve foot and user targets.
A manual IK target takes precedence over automatic planting. The Studio importer
may already have adjusted bind pose, hip height and sole clearance for GNM.
**Source** refers to that imported motion, or to the last saved bake when
reopening a layered take.

### Looping a walk, run or idle

Trim the take in the library so that the first and last frames represent
similar phases of the movement. In **Time → Loop seam**, set the length of the
blend in frames. Keep **Keep turn** enabled to preserve a turn in the path.
**Blend end to start** adds a removable additive layer matching the first pose
and its first frame of motion at the end of the take. This preserves total
horizontal travel. The ordinary **Loop** button only changes playback.

Check the largest joint angle gap, vertical hip gap and root velocity mismatch.
The measurements include cleanup and IK, which can reopen a seam after the FK
correction. These values account for a change in root heading. Use
`{"action":"close_loop","tail":8,"preserve_turn":true}` over MCP.

### Storage and interchange

The character motion directory receives a fresh folder on every save. It contains
`layers.soma.json` for editing, `settings.json` for the library and a baked
`take.naneanim` for runtime use. A SOMA-77 take also stores `soma77.f32` with
47 local XYZW rotations per sample in the remaining SOMA joint order. Keep the
folder together. A standalone native clip only carries the joints mapped to the
character, with combined knuckle rotations on shorter chains.
Changes to proportions require a fresh unbake
when the stored bind check fails. Editing a take never replaces the game's
animation references. The active document supports 32 layers, 96 IK intervals,
18,000 samples, 600 seconds and 1–480 fps. Save before leaving the editor.

**Export SOMA NPZ** in the library writes the selected take in the SOMA
reference arm bind and hip height convention. Choose **Open folder** to locate
`motion.npz`. The file has `root_positions` (N, 3), `local_rot_mats`
(N, 30 or 77, 3, 3), a 30-joint body copy in `local_rotations_xyzw` (N, 30, 4),
`foot_contacts` (N, 4), `fps`, `looping` and `nane_bind_offsets`. A reader that
needs the fingers should use the matrices. Layers, events, and facial morphs
live in the native files. Studio does not re-export model latents or prompts.

A motion capture pipeline can supply root positions in metres and either local
matrices or XYZW quaternions in the [SOMA order](../scripts/motion/soma_npz.py).
The importer accepts 30 or 77 joints, prefers matrices if both are present,
and supports an optional leading batch dimension of one. The default is 30 fps.
Optional `foot_contacts` or `contacts` columns list left heel, left toe, right
heel and right toe. Values above 0.5 count as contact. Studio also reads
[Kimodo's six-column layout](https://github.com/nv-tlabs/kimodo/blob/main/kimodo/skeleton/definitions.py#L252-L269)
and combines toe-base and toe-end contacts on each foot. Export uses four columns.

## Verification

From a Windows source checkout, run CTest and, with the GNM Body models
installed, the separate offscreen test. The latter creates a disposable actor,
initializes MCP, discovers schemas, saves and reopens a layered take, checks
curve queries and verifies SOMA-77 export. An optional final argument supplies
an existing SOMA-30 locomotion NPZ instead of the built-in fixture.

```powershell
ctest --test-dir build/windows-release --output-on-failure
$bin = "build/windows-release/bin"
& "$bin/character_studio/motion/python/python.exe" -I -B -X utf8 tests/soma_workflow.py "$bin/nane_character_studio.exe"
```
