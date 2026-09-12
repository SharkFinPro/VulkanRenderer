# AGENTS.md — authoring tools

> **Scope: `tools/`.** These are standalone scripts for authoring the humanoid asset: how it is generated,
> what shapes it, and the ways each of those has been got wrong. For the engine that renders it, see the
> [root AGENTS.md](../AGENTS.md); for the app that poses it,
> [`tests/human/AGENTS.md`](../tests/human/AGENTS.md).
>
> **Nothing here is required to build or run the engine.** The engine computes every shading table it
> needs at runtime (`components/assets/textures/GeneratedTextures.h`) and ships no generated binaries, so
> this directory can live entirely outside the repository. Keep it that way: a script that becomes a build
> step, or an artifact checked in without the script that made it, is a regression.

## What is here

| Script | Purpose |
|---|---|
| `generate_humanoid.py` | Writes the rigged humanoid asset set (`humanoid.gltf` + `.bin` + skin and eye base-colour/normal/ORM maps). Owns the skeleton definition and the skin weights. |
| `weld_body.py` | Unions the generator's shells into one manifold. **The second half of the asset pipeline, not an optional pass.** |
| `measure_body.py`, `measure_creases.py`, `compare_head.py`, `preview_body.py` | Verification helpers. They import `body_field.py` / `sdf.py`, which is the only reason those two survive. |
| `decimate.py` | Triangle reduction. |
| `body_field.py`, `export_body.py`, `sdf.py`, `prototype_hand_sdf.py` | **Not in the pipeline.** An earlier SDF-based attempt, kept for reference. See the warning under Continuous skin. |

An exported mesh is a normal artifact to ship without its authoring tool — nobody expects Blender in a
repository either. A derived shading constant is not, because its meaning cannot be recovered without the
script that produced it. That is the line: `humanoid.gltf` may be committed; a baked lookup table may not.

Dependencies: mostly stdlib. `weld_body.py` needs `numpy` + `manifold3d` (`pip install numpy manifold3d`).

## The pipeline is two steps, and the second is not optional

```
python tools/generate_humanoid.py
python tools/weld_body.py
```

`generate_humanoid.py` emits 45.7k vertices / 88.6k triangles over 54 joints as **32 separate closed shells**, and self-checks that ~100% of triangles wind outward and that nothing sits below y=0 before writing anything. `weld_body.py` then unions those shells into one genus-0 manifold (48.1k vertices / 74.4k triangles, one connected component, zero boundary and non-manifold edges).

Regenerated assets do not reach `bin/assets/` without a CMake reconfigure or a manual copy.

## Continuous skin — why the weld exists

The generator authors the body as separate swept and lofted forms sharing no topology. That is right for authoring and wrong for posing: surfaces that share no vertices cannot stretch across the joint between them, so an elbow was two tubes pivoting inside one another rather than skin bending. The engine's Delta Mush pass needs a Laplacian, which is defined over neighbours, and 32 shells have none across their seams.

**Why a boolean rather than a rebuild:** a union's surface is a *subset* of its inputs' surfaces, so a vertex either survives untouched or is cut in along an intersection curve — and a cut point lies on an original triangle by construction. Measured, every output vertex is within **0.05 µm** of the original surface and 26.2k of 32.2k surviving the union are bit-exact.

This replaced an earlier attempt (`body_field.py` / `export_body.py` / `sdf.py`) that rebuilt the whole body as one SDF and polygonised it — which also produces one manifold, and resamples every surface onto a grid and fillets every junction on the way, so the figure that came out was not the figure that went in. **Do not reach for the field path to fix a topology problem.**

### What `weld_body.py` does beyond the union

All four are confined to a narrow band around the seams, because a repair that reaches further than the seam is the failure above.

- **Slivers** from the cut are collapsed with `simplify(0.02 mm)` — harmless to raster and ray tracing, which only ask a triangle for its plane, and *not* harmless to the Laplacian the runtime takes over this mesh, where a near-zero edge is a near-infinite weight.
- **A fillet**, since a union meets at a hard dihedral. Taubin's λ|μ smoother, not a plain Laplacian: a plain one shrinks every curved surface it touches whether or not there is a crease there, and measured it drove the *median* displacement onto the clamp with 52% of moved vertices pinned — a shelf of the clamp's radius rather than a radius. Under Taubin the median is 0.84 mm against a hard 2 mm clamp, with 5.8% at the clamp. **If a tuning change puts the median back on the clamp, the band is being sculpted rather than relaxed.**
- **Weight diffusion**, wider than the fillet (20 mm against 8 mm), because a weight discontinuity is a kink in the *deformation* and shows at a larger scale than the geometry carrying it. Expanded to one column per bone first — smoothing the packed four-slot form averages slot 0 against slot 0 regardless of which bones they name. Blended vertices go from 41% to 49%.
- **Normal relaxation** over the fillet band. Normals are recomputed uniformly (the authored ones already *are* area-weighted face normals to a median of 0.005°), then relaxed. Two dead ends worth not repeating: blending recomputed against authored normals needs a guard where they disagree, and that guard is itself a discontinuity that renders as a jagged stair-stepped line down the shoulder — a seam produced by the repair for the seam. And widening the fillet to kill that line is sculpting. Relaxing *normals* fixes the shading without moving a single vertex.
- **Vertex-colour diffusion** (`relax_field`), over the *weight* band rather than the fillet's. See below — this one masqueraded as torn shoulders for a long time.

### The vertex-colour trap

`bake_occlusion` runs in the generator, on the authored shells, weighting each capsule's solid angle by the cosine against the **vertex normal** — so two points a millimetre apart on opposite sides of a limb root belong to different shells, have wildly different normals (one along the arm, one out of the chest) and bake to genuinely different occlusion. Correct for the shells; wrong for the single surface they become. The union then cuts vertices in along the intersection, each interpolating its colour from whichever shell's triangle it landed on, and the result is a hard sawtooth in the AO field running exactly along the seam.

It renders as a ragged, stair-stepped crease down every shoulder and hip and it survives every geometric repair, because there is nothing wrong with the geometry: measured against a plane through the two-ring, the shoulder seam is *no bumpier in millimetres* than a knee (0.74 mm median against 0.86 mm).

**Rendering a preview with AO disabled is the test that finds it** — a shoulder that looked shredded comes out clean. Smoothing it is safe in a way smoothing geometry never is: AO here is a deliberately broad, low-frequency term, so a band of relaxation removes the discontinuity and nothing else, and it cannot move a vertex. The flex response in the green channel is baked per shell the same way and gets the same treatment, or a bent joint creases along the seam.

Before reaching for the fillet at a ragged seam, check the vertex colours. Widening the band, constraining its steps to the surface normal, clamping each vertex to its own edge length, and letting the boolean's cut-in vertices move further than the authored ones were all tried against that line and none of them touched it. The normal-constrained variant is actively wrong, and instructively so: tangential motion is *how* a Laplacian relaxes a concave crease without folding it, and without it 1.4% of the body came out inside out.

**A dark bar under the seat is one of three different faults**, and they need different fixes. Test in this order, cheapest first:

1. **Baked occlusion.** Render with `COLOR_0.r` forced to 1 and see if it survives (write the flattened copy straight into `bin/assets`, no re-weld needed).
2. **A valley between two surfaces.** Matching the trunk and the thigh in *value* at the handover is not enough: an ellipsoidal relief falls off faster than the trunk's profile grows, so the union leaves a horizontal groove between them — 14 mm deep at x = 85, running diagonally up and out, and it reads exactly like a seam. It takes a second, broader relief on the thigh to carry the ramp while the first makes the fold.
3. **The end cap.** Three rings pinching in both axes at once is a surface a boolean cannot cut cleanly, and it is also a surface with no UVs. `CAP_PELVIS_RINGS` is 9 for the first reason.

**Measure this with a ray probe, not by picking the deepest vertex in a window.** Wherever the boolean has cut new vertices in, neighbouring heights get picked from different columns and the profile zigzags whether or not the surface does — that false signal cost a full diagnosis here, reporting normal turns of 27° on a surface whose real worst curvature was under a millimetre.

## UVs

**UVs are re-derived per triangle, and vertices split where that disagrees.** `assign_uvs` gives every welded triangle all three of its UVs from the *single* source triangle it came from, extrapolating that one parametrisation over it rather than interpolating between two. Where neighbouring triangles then want different UVs at a shared vertex, the vertex is copied — same position, normal, weights and colour, differing only in UV. That handles both seams without knowing the difference between them: between shells (torso and thigh are unwrapped against their own axes and share no frame), and down the closing column of every tube where `u` returns from the full circumference to zero. Measured at the crotch, UV density went from **1352× the median to 1×**; body-wide, triangles over 10× fell to 2.6%, covering 0.5% of surface area.

**This is only safe because the engine welds smoothing adjacency by position.** `buildWeldedIndices` maps every vertex to the point it *is*, and both compute passes index their adjacency through that table. Split the UVs without it and a Laplacian sees one-sided surfaces meeting at nothing and smooths them apart — a real tear, not a texture one.

**Both halves of the UV have to be arc length, and every surface has to have one.** Two faults here made the leg read as a different material from the body, and neither is visible as a "seam" in the geometry:

- `add_swept` measured `v` as the *station index* normalised to 0..1 while `add_loft` measured it as metres travelled. A leg is 0.8 m long, so its `v` ran at 1.8 per metre against the trunk's 6 — every limb sampled the skin maps at a third of the trunk's density, which stretched the pore noise into streaks down each limb and changed the texture scale threefold across the hip.
- Every cap — `_cap_swept` and `_cap_ring` alike — handed all of its vertices `(0, 0)`. A whole dome sampling one texel is a flat untextured patch with a hard edge, invisible while the cap is buried and glaring when it is not: the thigh's cap rises 80 mm above the hip joint and ~15 mm of it stands proud at the trochanter, which is where a pale bar was showing. The head's crown is the same cap and had the same bug.

Fixed, body-wide texel density is 0.92–0.99 of the median everywhere (it was 0.85 on the trunk against 0.31 on the thigh), and the weld's own report went from p99 20× / max 8927× to **p99 2× / max 89×**. What is left is the two apex fans, 4 cm² between them, at the perineum and the crown.

The generator emits the closing column itself (`segments + 1` per ring, the last repeating the first with `u` at the full circumference), so its output has no wrap seam. The boolean undoes it — `manifold3d` will not accept a shell that does not close by index, so `weld_positions` collapses the repeat before the union — which is why `assign_uvs` has to restore it afterwards.

## Tessellation is a deformation parameter, not just a detail one

The generator originally sampled the limbs far more coarsely than the lofted head and hands, on the sound reasoning that a limb carries no relief and so needs no density to *shape* it. That is true and it is not the whole requirement once the skin has to *bend*: measured on the old asset, a knee had a median edge of 41 mm and roughly three vertex rings across the entire joint, so a 90° bend had nothing to fold with and tore. `RADIAL_SEGMENTS` (16 → 28), `LIMB_SUBDIVISIONS` (5 → 16) and `TORSO_SEGMENTS`/`TORSO_SUBDIVISIONS` (32/4 → 48/10) bring the joints to 8–13 mm — knee 41.3 → 12.8 mm, elbow 27.1 → 8.7 mm — and the share of surface area carried by triangles with a 20 mm edge falls from 80% to 43%.

Two consequences that are easy to miss:

- **`DeltaMushPipeline`'s iteration count is coupled to this.** It counts passes, so its reach is in vertices, not metres — about sqrt(n) rings. Tripling the density silently cut its physical reach threefold, which tightens a fold back into a crease. **Retessellating the asset means revisiting that number** (it is a constructor parameter on the engine side, defaulting to 30).
- Raising the segment count moves the surface slightly *outward*: a polygon is inscribed in the ellipse it approximates, so more segments converge on the true swept form. Measured, the bind-pose silhouette grows by **0.135%** in area (about 0.07 mm on a limb). That is convergence toward the authored surface rather than a distortion of it, but it is not nothing.

## Skin weights

Skin weights must be **continuous across a joint**. Wherever two surfaces overlap — a limb sweep and the hand it disappears into, the neck and the jaw — a disagreement about weights moves them at different rates under a pose and the hand visibly slides off its own wrist. `JOINT_SHARE` is a property of the *joint* rather than of either surface so both agree by construction, and `chain_weights` reuses the very ramp (`limb_weights`, spanning `BLEND_SPAN` of each bone) that the hand, foot and torso were built against. `LIMB_SUBDIVISIONS` gives each bone ten rings so that handover concentrates near the joints instead of smearing across the whole segment.

## Shape

### Lofts and sweeps

The torso and head are **lofted from cross-section tables** (`TORSO_STATIONS` / `HEAD_STATIONS`), not built from tubes and joint spheres: a stack of capsules reads as a bumpy caterpillar no matter how the radii are tuned.

`add_loft` takes (height, half-width, half-depth, Z centre) and closes both ends with a dome of `CAP_RINGS` rings following a quarter ellipse — fanning straight to a single apex makes a cone, which on the head reads as a pointed skull no matter how the stations below are tuned. Two traps in the loft itself: the ring basis must be **right-handed about +Y** (Z takes the cosine, not X) or every quad winds inward, and each station's normal has to account for how fast the profile is opening out or the surface bands at every station.

`add_swept` is the general form of `add_loft`, taking a path of (centre, half-across, half-up) with the frame from `basis_for()` at each station. **Which of the two half-extents is width and which is thickness depends on the path direction**, since `basis_for` derives the frame from the axis — for the Z-swept foot they are X and Y, for the palm they are the palm normal and the across-palm axis.

**A limb is one swept surface, not a tube per bone with a sphere at each joint.** `LIMB_CHAINS` lists the joints of an arm (clavicle → shoulder → elbow → wrist) or a leg (hip → knee → ankle) with a radius and a flatten factor at each, and `add_limb` sweeps the whole chain in a single `add_swept`. This replaced a tube-plus-blob arrangement that could not be tuned out of trouble: the blob was a millimetre wider than the tube it capped, so the two surfaces crossed at a few degrees, and a near-tangential intersection between a 16-segment tube and a 12×16 sphere is a broad scalloped seam — a dark notch at each elbow, a line straight across each knee, a chain of bumps over each shoulder. Widening the blobs traded that for a ball bearing under the skin; narrowing them opened a real annular hole. **The union was the problem, not the radius.** A form the eye should read as continuous has to *be* one surface.

What is left is one deliberate intersection per limb root, and the chains start *inside* the torso so it lands where a real body creases — a deltoid growing out of the trunk rather than a ball parked against it. The far ends taper into what they plug into: a wrist and an ankle are much flatter than round, and left circular at the old blob's radius the forearm arrived 54 mm thick into a 38 mm palm and the calf sat on the foot as a peg in a shoe.

### End caps

Four things about the end cap are load-bearing, and the head has broken on all four:

- Its height is `CAP_RISE` × the end ring's smaller half-extent, which is very nearly a hemisphere. Right for a limb or a foot; wrong for a crown, which is an oblate dome, so the head passes `CAP_HEAD_RISE` instead. A hemispherical crown adds 5 cm of skull that has to come out of the cranium somewhere.
- The dome starts off at whatever slope the last station hands it, and that lean is clamped to `CAP_LEAN`. The bound is derived, not tuned: past about −0.765 the profile's slope stops steepening on its way to the pole, and **a dome whose slope shallows as it closes is a spike**.
- **A cap handed a steep arrival is pinched over its whole height, not just at the join.** `_cap_ring` shapes the dome as `half × (cos a + L·sin a·cos a)`, and for a profile that arrives narrowing, `L` is negative — so the lean term *subtracts* radius at every angle. Matching the incoming slope is not the same as continuing the form.
- Therefore the profile has to be *finished* in the table, and the cap left with almost nothing to do. `HEAD_STATIONS` is widest at the parietal eminence (above and behind the ear, **not** at the cheekbone or the eye line — that is what made the skull an egg on its small end), then carries the cranium up an ellipsoid to 1.793 where only 33 mm of radius is left. It used to stop at 1.772 still 56 mm wide and plunging at −1.1, leaving the cap to shed all 56 mm over 28 mm of height: measured `dX/dh` went −1.25 and then **−3.29** in the next 5 mm band, and that corner is what read as a cone.

The **torso runs up the neck past `HEAD_SEAM`**, to 1.605. It has to: capped at the seam, the neck's own dome was wider than the chin above it and surfaced through the jaw as a collar right around the throat. That leaves the neck and the jaw sharing six centimetres of volume, the only place on the body where two surfaces overlap for any distance, so `torso_weights` delegates to `head_weights` above the seam — two vertices at the same height then carry *identical* palettes and cannot move relative to each other under any pose. The head loft is anchored so its weights at `HEAD_SEAM` exactly equal the torso's there, then hand over to the head joint by `HEAD_BLEND_TOP` — otherwise the jaw tears away from the neck when the head turns. The `head` joint sits at the skull base rather than the chin, which is both where a head pivots and what keeps the jaw above the joint driving it.

### Relief

Faces and bodies are shaped by `apply_relief`, which **displaces the surface already there** rather than unioning primitives onto it. Two intersecting ellipsoids meet along a hard ridge, so several in a row read as a screw thread — the trap the nose fell into. Displacement cannot produce a ridge at all (overlapping features simply *add*, so two blend into one form), and it carves as well as swells, which is what an eye socket, a nostril and the line between two lips need.

`Relief` takes a centre, per-axis radii, a signed amount, an optional push direction (for a nose tip, where the normal points the wrong way), `mirror` for paired forms, and an optional **`frame`** so the radii can be measured along a limb's own axes — a finger points down and out, and an axis-aligned box around a fingernail swallows the whole fingertip. Normals are recomputed from the faces afterwards, so the displacement actually shades.

Three constraints follow, and all three fail quietly:

- **A relief only acts where its ellipsoid actually contains surface.** Authored at a centre buried under the skin it does nothing at all — no error, no warning, just a form missing from the figure. This is the single most common way a table entry here is silently dead, and it had claimed several: the trapezius delivered 2.2 mm of the 6 mm it asked for (centred 57 mm inside a trunk 115 mm wide there), the iliac crest 0.6 mm of 4 mm, and the foot's five extensor tendons **zero** — centred 19 mm under a dorsum that falls away at a slope of −0.5, so one fixed height is under the skin at one end of the run and out in the air at the other. A form that follows a sloping surface needs a `frame`, not a bigger radius. Check reach by measuring, not by reading: monkeypatch `relief_falloff` during `build()` and record the maximum strength each feature reaches.
- **A feature is only as sharp as the mesh under it.** Every radius wants to be at least twice the local vertex spacing. The head samples ~3.5 mm around a ring near the face and ~2.4 mm up it, so a nostril authored 6 mm across and 7 mm deep asked four vertices to describe a cliff and came back as folded, speckled triangles. Widen and shallow; do not push harder.
- Anything carrying relief is therefore **resampled first** — `resample_stations` for the lofts, `resample_swept` for palms and digits. Hand-written stations are 20 mm apart and a palm crease is 4 mm wide: unresampled it lands between them and does not exist at all.

`recompute_normals` sums face normals **per point, not per vertex**. Every ring closes with a repeated column — one point carrying two indices, differing only in UV — and each copy is touched only by the faces on its own side, so a per-vertex sum hands the same spot two different half-sided normals. Harmless while a piece takes one relief pass; not harmless under two, because the second displaces the copies along those different normals and splits the column open. That is a 0.02 mm crack, twelve boundary edges and a shell `manifold3d` rejects outright, and it is what surfaced the moment the foot gained a second pass.

**A positive `Relief.amount` displaces *along* the normal**, so on the underside of a foot every pad pushes the sole **down**. Authored at the 4 mm sole line the pads overlapped and summed to ~5 mm of descent, putting 78 vertices below y=0 — the figure standing *in* the floor, which reads as a wrong ground height rather than as a foot bug. `foot_stations` therefore authors the sole at 8 mm with the half-heights pulled in by the same amount. Both scripts **fail on any vertex below y=0**; the second check is not redundant, because the weld's fillet moves vertices by up to its 2 mm clamp after the generator has signed the surface off.

### Muscles and pose response

Limb tubes are shaped by `MUSCLES`, a table of (position along the bone, spread, swell, anatomical direction). A muscle pushes the surface out *only on the side it faces*, falling off as a gaussian along the bone — a uniform radial bulge is the single thing that keeps a tapered tube reading as a tube. Directions resolve per side via `muscle_direction`, so `lateral`/`medial` mirror automatically.

Note anterior and posterior swells on the same limb are often similar (a biceps and a triceps); the asymmetry to check is muscled-vs-unmuscled, e.g. the upper arm reaches 59 mm from the bone anteriorly at the biceps against 47 mm laterally, and the calf 63 mm posteriorly against 48 mm anteriorly. Measure that in the ring's own plane: the bones are not axis-aligned, so a world-axis probe misses the cross-section entirely and reports zero.

`COLOR_0.g` carries a **signed pose response** baked per vertex: positive on a muscle belly, negative inside a crease (`FOLD_JOINTS` names which joints fold and which way). The engine consumes it via `applyFlex`; see the root AGENTS.md.

### Ambient occlusion

AO is baked per vertex into `COLOR_0.r`. `bake_occlusion` accumulates solid angle against the same **capsules the mesh was generated from** rather than raycasting 37k triangles: AO is a broad low-frequency term, and a vertex on a capsule's own surface sees that capsule's axis directly behind it, so self-occlusion cancels via the cosine term without a special case.

Those capsules are all convex, so they cannot represent a hollow — and a hollow is the one thing occlusion has to get right, an eye socket without a shadow in it being a dent rather than an eye. Carved relief therefore contributes its own occlusion directly, scaled by `CAVITY_DENSITY`, which is why `MeshBuilder` keeps the expanded relief list around after applying it.

### The pelvis and the seat

**A major soft-tissue mass belongs in the loft, not in relief.** The pelvis is the case that proves it: the table used to give the seat the same 104 mm depth as the waist with an 8 mm bump laid on the back of it, which delivered 5.4 mm once its falloff was counted, and the figure had no backside at all. The depth is added *backwards*: each station's Z centre moves back by half of what its half-depth gains, so the front stays within a few millimetres and a deeper pelvis does not become a belly. What is left to relief is the shaping a loft cannot do, because its cross-section is one ellipse and a backside is two — the crown of each buttock and the cleft. The same argument puts a deltoid bed on the trunk at the shoulder: a limb has to leave a body that rises to meet it.

**The seat is split across two surfaces.** A loft's lower edge sits at one height the whole way round and a body's does not: the perineum is at 0.485 of stature and the gluteal fold at 0.43, so a buttock hangs some 80 mm *below* the point where the legs separate. `TORSO_STATIONS` therefore runs down to 0.790 — the fold — and `leg_relief` finishes the last 25 mm on the thigh. Below the crotch that is not a workaround but the correct decomposition: slice a standing figure at mid-buttock height and you get two sections, not three, each of them quadriceps, femur, hamstring and gluteus together. It is authored as relief rather than as a `MUSCLES` entry because `limb_shape` damps every swell by `sin(pi t)` to keep joints slim, which is exactly zero at the top of the first bone.

The two surfaces are tuned against **one** depth profile, so the union crosses at 0.78 where they already agree to within 2 mm. Getting that wrong has three distinct signatures:

| what the table does at the bottom | what it looks like |
|---|---|
| stops at 0.862, cap closes it | the cap keeps the ring's depth, so an 89 mm lobe hangs between the thighs — a **sac**; and the seat, carried entirely by `leg_relief`, stands proud of the trunk and the boolean cuts a **hard ledge** across both buttocks |
| tapers narrow as it descends | same ledge: an ellipse 58 mm wide cannot be 130 mm deep at x = 60 without being 165 mm deep at the midline, which is a tail, not a cleft |
| stays wide and stops at 0.808 | the underside is a horizontal disc 260 mm across with nothing under it — a **shelf**, with the thigh's swell poking out below it as two knobs |

Three further constraints, each of which bites from a different side:

- **The front cannot go behind about z = 0 at the lowest stations.** The thighs are 19 mm from the midline there, so a trunk set further back than their own back surface stops touching them and the union leaves a hole beside the crotch.
- **Every millimetre the table descends takes the perineum with it**, because an ellipse always contains x = 0. `CAP_PELVIS_RISE` is 0.20 for the same reason `CAP_HEAD_RISE` is 0.21 — the table finishes the form and the cap only closes it.
- **The half-widths through the trochanter are set by what they have to bury, not by the silhouette.** Each thigh sweep is capped with a dome rising 80 mm above the hip joint, and wherever the trunk is narrower than 180 mm that dome surfaces beside it as a knob. Narrowing the trunk to 134 exposed 50 mm more of it per side — two tabs standing off the hips, much worse than the seam it fixed. Widening past 168 is the opposite failure: the trunk's own flank surfaces as a flange.

Measured on the 1800 mm figure: crown 154 mm behind the axis, buttock depth 244 mm (0.135 H, the anthropometric figure), the fold's steepest descent at 0.775–0.79 (0.43 H).

### Hands and feet

The hand is a flattened `add_swept` palm plus **one continuous sweep per digit**, its knuckles authored as waisted stations rather than built from two tubes and three spheres: sixty spheres were three quarters of the model's triangles and left two hard ridges down every 7 cm finger, the same screw-thread failure the head taught. Each digit still has three joints (`index`/`index2`/`index3`) so fingers curl at two knuckles — 30 of the skeleton's 54 joints are digits. Two flexing knuckles cannot close a fist all the way: the tip traces an arc that bottoms out ~30 mm clear of the palm, so a `Fist` preset is a tight claw. That is the rig, not the pose.

Digit placement is *derived* from the wrist frame (`hand_frame` → forward / anterior / palm-normal) rather than written out by hand, so both hands stay mirrored automatically. **The palm faces medially in the bind pose** — against the thigh, as an arm hangs at rest — not the palms-forward anatomical position. That is not cosmetic: it puts the fingers front-to-back rather than side-to-side (correct for a hanging hand), and it makes **world Z the curl axis**, since Z is then perpendicular to both the finger direction and the palm normal. With a palms-forward frame the same Z rotation splays the fingers *across* the palm instead of closing them into it. If you change the frame, check `dot(curled_finger, palm_normal)` is near 1 — measured on the **proximal** phalanx after its own rotation (0.964 today), since by the second knuckle the chain has deliberately curled past the palm normal. Not that a screenshot looks right. Moving a knuckle's *position* does not touch this: a finger's direction comes from the frame and its `splay` alone.

The foot is one swept path from heel through arch to ball, with five toes weighted to the single `toe` joint — per-toe joints would double the pose UI for something almost never articulated.

#### Digits have two opposite failure modes and the gap between them is under a millimetre

| | fingers | toes |
|---|---|---|
| too much overlap | four fingers union into **one paddle** with grooves cut in it | — |
| ~0 clearance | — | near-tangential union, **scalloped sawtooth** seam |
| any real clearance | baked occlusion fills the gap with black; an open palm reads as a **rake** | five **prongs** off the front of the foot |

Fingers are tuned to *just touch* at the knuckle (−0.2 mm) because they must also splay and taper; toes are given a frank **2.5 mm overlap** because they neither splay nor need to move independently, and an overlap that large cuts well away from tangency. **Never leave either at a small positive clearance** — that is the one setting that looks wrong from every angle.

Three second-order rules follow from the same place, all learned by shipping the opposite:

- **Splay is small** (0.036 / −0.012 / −0.036 / −0.080). It was three times that, which is invisible while digits interpenetrate and opens a knuckle-to-tip slot the moment they do not.
- **The proximal phalanx stays nearly parallel-sided** (0.97 of the knuckle, not 0.92). A waist just past the knuckle is exactly where neighbours are already diverging, so it opens the slot from the other side.
- **Tips are blunt** — 0.70 of the knuckle width for a finger, 0.82 for a toe. A fingertip is a dome that carries a nail, not a point.

#### The palm

**`palm_stations`' last two entries narrow *and* thin, and both the start and the amount matter.** Held at full width the end dome is a slab crossing each finger at a shallow angle, and the union leaves a scalloped rim across the back of the hand — hidden while the digits were fat, exposed the moment they were slimmed. Necked in too early (at 0.080) the palm is narrower than the finger span in front of it, so the hand pinches at the knuckles and the palm reads as a separate pad behind them. The taper starts behind the knuckle line and is still wide where the fingers leave, letting the **fingers** carry the knuckle width — which is what a metacarpal head is anyway.

`knuckle_relief` is applied **after the digits, over palm and fingers together**, because a metacarpal head is the joint where the palm becomes the finger. Authored on the palm alone it landed at or past the palm's own end cap, where there were either no vertices to displace or ones about to be buried, and the back of the hand came out flat.

`FINGERS`' knuckle distances set the palm's length as much as the finger's, so `palm_stations` has to follow them out — it stops ~13 mm short of the nearest knuckle so its end dome lands where the webbing belongs.

#### The toes are webbed by a base flare, not by extra surface

Packing them at a *constant* 2.5 mm overlap unions five cylinders into five cylinders: the cleft between two of them is exactly as deep at the ball as at the tip, so every toe is a free digit over its whole visible length and the row reads as sausages laid on a block. `TOE_WEB_CREST` / `TOE_WEB_SPAN` fade a `TOE_WEB_SPREAD` widening of each toe's base out over the first 30 mm, so neighbours overlap ~9 mm where they leave the foot and 2.5 mm on the shaft — measured, a 1.6 mm notch at the base against 3.1 mm out — and the web is the union's own cut, with nothing added between the toes. The vertical share (`TOE_WEB_RISE`) is applied as a lift of the centre *and* the half-extent together, so a flared base grows upward into a metatarsal head and leaves the sole line where `TOES` put it.

Two consequences: the little toe never fully separates (correct — a fifth toe is a bump on the side of a foot), and the flare is what makes the toe-to-foot union cut deep instead of grazing, which is what removed the crinkled rim across the front of the dorsum.

That flare has to be sampled by *distance forward of the ball*, not by fraction of the toe — the five differ in length by a factor of two, so a shared list of fractions resolves the web four times on the hallux and not at all on the little toe.

Toes also **curl progressively** — the hallux nearly straight, each lesser toe further down, since five straight toes fanned flat is a duck's foot. The multiplier is capped well below what the shape alone suggests: the drops are measured from each toe's own centre line, so a curl steep enough to look right on the little toe in isolation puts its tip through the floor.

#### The forefoot

**It was too tall to meet the toes.** Measured up the middle, the old dorsum ran 47 mm above the floor at the ball where a real one is 32–34, and still had to reach the toes' 22 mm crowns, so the last of the descent was crammed into the end cap: an 8 mm drop over 8 mm of length. The toes hung *under* the front of the foot rather than in front of it, and no tuning of the toes themselves could answer it — they were on a ledge. At 35 mm and 25 mm the descent is a ramp of about −0.45 the whole way, the cap is small enough to bury inside the flared bases, and the hallux stands proud of the dorsum beside it, which is where a first metatarsal head belongs.

`ball_relief` is the foot's `knuckle_relief` and was missing for the same reason the hand's once was: it runs **after the toes**, over forefoot and toes together, because an MTP head is the joint where the foot becomes the toe and no single surface carries it until both exist. `foot_relief` runs before any toe is added and `toe_relief` runs inside one toe, so nothing had ever touched the join. It also needs the foot sampled far more finely than a limb (`FOOT_SEGMENTS`, `FOOT_SUBDIVISIONS`): at 28 segments the ball's ring spaced vertices 6.6 mm apart while an extensor cord is 11 mm wide, and every cord came out as a facet.

**The foot carries relief like every other major form, and it is the one place that was missing it.** `foot_relief` is the difference between a foot and a rounded block: staggered malleoli (medial higher and further forward), the Achilles tendon and its two hollows, five extensor cords over the instep, the navicular bump, heel and metatarsal pads, and — the one that matters most — the **medial longitudinal arch**, carved into the sole rather than lofted, because the sole's normal points down and subtracting along it lifts one border while the other stays on the floor. Measured across the midfoot the sole now runs 17.5 mm medially against 5.6 mm laterally; before it was a symmetric 15.6 / 5.5 / 5.5 / 15.6, which is a flat foot and reads as a shoe.

#### Proportions are checked against stature, not eyeballed

Both hand and foot were badly undersized and it did not show as "small", it showed as *shape*: a hand of the right width and the wrong length reads as a work glove, and a foot three quarters of its length reads as a boot. Against the 1796 mm figure, the useful ratios are hand length ≈ 10.8% of stature, palm width ≈ 4.6%, foot length ≈ 15%, foot breadth ≈ 0.4 × foot length. Two derived checks catch more than the absolute numbers do:

- **A finger's length/width ratio should be 3.8–4.1.** At 3.4 it is a sausage, and the fix is the radius, not the length.
- **Two neighbouring `FINGER_RADII` must sum to *just about* the gap between their knuckles.** Index+middle against a 19.6 mm gap is the tightest pair, and it wants to land within a few tenths of a millimetre of touching.

Current numbers on the 1796 mm figure: hand 185 mm, foot 247 × 90 mm.

**Judge hands and feet in a pose, not in bind.** Bind hides exactly the defects that matter: the digits are straight, parallel to the camera and mutually occluding, so gaps between them do not read. An open palm face-on at full extension is the harshest view — the finger-slot and palm-rim failures above were both invisible in bind-pose turntable renders and obvious in one such capture.

### Ears

Each ear is a thin blade swept **backward**, not upward, then given its form by `EAR_RELIEF`. The axis is the whole design: swept up Y every cross-section sits the same distance from the midline, so the blade is a plane parallel to the skull and can only either stand proud with a slot all round it or attach and read as a flat plate. Swept backward the path moves outward as it goes, so the front root is buried under the temple and the back edge stands ~11 mm clear of the skull — measured, the ear widens the head's front silhouette from 80 mm to 91 mm half-width.

The path is **level** (every station at `EAR_Y`) and `EAR_REFERENCE` is passed explicitly: with the axis in the XZ plane `basis_for` returns v = +Y exactly, so `half_v` stays the ear's half height. Letting the path rise even 6 mm turns the axis far enough out of plane that the cross-section tips with it and the back of the helix comes out as a twisted spike.

### Eyes

The eye is a sphere in a socket carved out of a *continuous* skin surface — there is no hole in the skin — so what reads as the eye is only whatever part of the ball stands in front of the socket floor, and its depth is the one number here that has to be measured rather than eyeballed. The socket floor sits 3.9 mm in front of the eye centre, so a ball of radius 13.5 mm placed at z = 0.0635 put 9.6 mm of itself outside the face: a white bead stuck to the cheek from any three-quarter view, and a broken brow silhouette in profile — while still looking plausible from dead front, which is the only angle anyone had checked. At 0.0575 the cornea is 3.6 mm proud with an aperture about 16 × 6 mm.

The lateral corner relief is deliberately wider, stronger and set 4 mm further in than its medial twin: the cranium falls away fast on the temple side, so a symmetric pair leaves the aperture running from −20° to +58° about the eye's own axis, with the 24° iris jammed against the medial end and bare sclera filling the rest — which reads as both eyes looking at the nose.

## Guidelines

- Read this file before changing any generator table. Most constants here have a failure mode on both sides.
- **Measure, do not eyeball.** Almost every entry above records a defect that looked fine from one angle. The verification scripts and the engine's screenshot capture exist for this.
- Run both steps of the pipeline. A generator change that is not welded has not been tested.
- Keep engine-side tuning out of here and asset-side tuning out of the engine. Where the two are genuinely coupled — tessellation and the Delta Mush iteration count — say so in both files.
