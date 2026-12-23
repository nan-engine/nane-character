# Clothing in motion

## What ships today

[Character Studio](../README.md#tailor) solves cloth during fitting. The default
bake exports the fitted shell, lining, edges, materials and up to four bone
weights per point. **Fit weights to drape** shows the residual error after
skinning. If a pose needs more than bones can express, **Capture drape** records
a second part of the deformation. A model without captures keeps its ordinary
skinned export. Both workflows run without game cloth physics.

A capture stores the joint palette and the settled position, textile depth and
loft at each sewn point. A single pose can include several garments. Captures
share immutable geometry across the editor's undo history. Recuts and bind
refits invalidate the affected samples. Weight edits regenerate their deltas.
**Refine in-between** reconstructs the shell at an intermediate pose and checks
the result against the body, other layers and itself. Check intermediate frames
again after an edit. Interpolating two clear poses can still give a collision.

The [pose driver](../src/tailoring_shapes.cpp) measures parent-relative rotation
vectors, ignores world motion and joints unused by all samples, interpolates
between nearby poses and fades outside the sampled region. Bind is a zero
correction. The [baker](../src/tailoring_export.cpp) applies the inverse blended
skin transform to the displacement before writing NMR1. Two half-float position
planes share a weight to keep compressed layers apart at sub-millimetre scales.
Face controls and their vertex prefix are preserved. Garments with the same
driver sequence share controls. A capture adds two entries per distinct driver
in that sequence. The limits are 16 captures per garment, 256 palette entries
and 96 MiB of combined morph data.

Studio evaluates the driver offline for each exported clip, up to 600 seconds
long. The sample interval is at most 1/60 s and an off-grid capture time adds
an exact key. Nane reads the existing animation tracks and morph format.
Template cooking drives the package clips. For GNM Body, include a selected
animation or generate pose test clips in Tailor. Without those tracks an
external animation sees the bind fitting and skin weights. An imported target
with a fixed palette keeps its own animation system. Refit and validate poses
on that rig before adding any new controls.

For an independent check of a GNM publication, use the native test executable
with an editable Studio revision, its published model and a sample rate from
1 to 60. Both files must share the same rig and vertex correspondence.

```powershell
& .\build\windows-release\bin\nane_tailoring_tests.exe --playback $editable $published 60
```

Each JSON line reports a time and the measured layers. The CPU check reads the
published skin, NMR1 and clip keys, reconstructs the skinned shell, measures
drift from preview and tests contacts against the full body. The six pair
counts cover exterior/exterior, exterior/lining, exterior/rim, lining/lining,
lining/rim and rim/rim, in that order. Sampled distances, true intersections
and coincident seam positions answer different questions. Inspect the actual
render too, especially when the posed body intersects itself.

## Fitting a fixed target rig

An imported character may have a fixed bone count, different joint axes and
custom controls. [Transfer a wardrobe](../README.md#transfer-a-wardrobe-to-an-imported-rig)
to this character first. In **Game model → Fit folds to poses**, add up to
eight poses from its own animation preview. MCP can also supply the target's
final skin matrices after motion matching, IK and secondary controls. Choose
motions that stress different parts of the garment and inspect other frames
after the fit. Save publishes ordinary bone weights. Only the Studio revision
stores the sample matrices.

The [offline fit](../scripts/motion/tailor_pose_fit.py) requires a complete
Tailor shell and its matching recipe. It pairs the exterior with the lining,
welds seam and rim copies, and changes only weights in occupied slots. A
target-only helper, a protected attachment, mismatched copies or separately
weighted layers can lock a point. The optimizer balances edge stretch, local
orientation and smoothness of motion over all selected poses. The bind
geometry stays fixed during this pass.

**Pose checks** distinguishes three kinds of failure.

* A flip means a triangle turned against the direction from lining to exterior
  relative to its bind fitting. This can expose the lining.
* Other mesh crossings count faces of the garment that intersect at least one
  triangle of the surrounding model. A previously clear face is protected on
  both sides of each update. The final report compares complete outfits.
* Self-intersections count pairs using the same six layer combinations as the
  playback check. The [intersection test](../scripts/motion/tailor_contacts.py)
  skips shared corners, including seam duplicates, and tests strict crossings.
  Touching or coplanar faces can require visual inspection.

The worker reduces conflicting changes locally and can keep the original
weights for a whole garment. On each sampled frame it checks exterior and
lining flips, exterior/exterior pairs, total self-intersections and edge
lengths. A lower total can still hide an individual fold. Review **Preview fit**
on the target animation, especially frames outside the selection. Existing
intersections and arbitrary cloth motion can exceed what four fixed influences
can express. The resulting weights are independent of clip names and work
without a runtime pose driver.

## Options if gameplay needs more detail

### Runtime pose driving after motion matching

A future runtime driver could evaluate the same capture library from the final
joint rotations after motion matching, blending and IK. Replace the baked track
weights on those controls to avoid applying the same correction twice. Select
relevant joints per piece so an arm gesture leaves the knees alone. Keep the
sample count flexible and fade back to skinning outside the sampled range.
In Nane, trace the final pose through `modules/content/motion_matching.cpp` and
`Renderer::set_skinned_model_pose`. Rebuild samples if a recut changes vertex
correspondence or the bind fitting changes.

This can reproduce familiar folds. The same skeleton pose may occur over a seat
or in midair. Pose alone cannot detect a new surface, wind or momentum.

### Motion and contacts through Nane physics

Give each garment an independent setting in the engine. Allow **Off**, **Selected
regions** and **Whole garment**, with a separate global switch for the outfit.
Preserve the selections when disabled. Whole-garment simulation still needs
anchors so the clothing stays attached.

Author the regions in Studio on the sewn sheet, independently of bone weights.
A mask from 0 to 1 can keep a bodice animated, ease into a moving hem, free a
hood around its neckline or let only the ends of a scarf swing. Carry the mask,
anchors and correspondence to the exterior, lining and rims through baking.
Use the shared `Point::weld` for seams and follow `ClothShell::source` in
[the mesh bake](../src/tailoring_bake.cpp) to map render vertices back to the sheet.
Use the animated surface, including any pose correction, as the target for
attachments. Blend toward simulated positions once to avoid double displacement.

In Nane, check `src/nane_physics.h`, `src/physics_simulation.hpp` and
`plugins/jolt/jolt_simulation.cpp`. The optional `NanePhysicsV1` pair
`add_curtain` / `cloth_vertices` handles a rectangular grid pinned at the top.
A garment needs an optional service for a sewn triangle mesh, moving anchors
and contacts with the animated body, other layers and the scene. Keep a valid
skinned result for older assets, disabled physics and unavailable providers.

## How to verify future work

Use several body shapes and cuts. Compare the original skinning, the Studio
simulation and the actual saved game asset from matching views. Inspect the
transitions into and out of a seat, a squat, a step and raised arms, including
frames between samples and changes of clip. Check both sides of seams, layer
contacts, the fixed side of each mask and resets after a teleport or LOD change.
Test one moving region, a whole garment and multiple garments independently.
Measure the runtime cost before choosing a default.
