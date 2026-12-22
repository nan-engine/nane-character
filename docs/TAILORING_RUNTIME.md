# Clothing in motion

## What ships today

[Character Studio](../README.md#tailor) solves cloth during fitting. In **Pose & weights**,
compare **Skin only** and **Cloth** at the same pose. **Fit weights to drape** adjusts
the bone weights and checks other poses. **Bake & return** exports the bind fitting,
including the shell, lining, edges and skin weights. It does not export a library
of poses or run a cloth solver in the game. A wide skirt can still intersect bent
knees in **Skin only** even when the simulated fitting clears them.

## Options if gameplay needs more detail

Choose the simplest approach that passes the visual checks. These options can
coexist on one character. Neither is implemented in the current clothing export.

### Repeatable folds without game physics

Capture several settled poses per garment, for example standing, halfway down,
squatting and sitting. Keep the same topology and store each pose's displacement
from ordinary skinning in a consistent local frame. Use the final joint rotations
after motion matching and animation blending to mix nearby corrections smoothly.
Select relevant joints per piece so an arm gesture leaves the knees alone. Keep
the sample count flexible and fade back to skinning outside the sampled range.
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
