# AGENTS.md — the `human` test

> **Scope: `tests/human/`.** The staging ground for character rendering: a pose GUI, a set of animation
> clips, a limb-collision solver, and the environment flags that drive scripted capture. For the engine
> underneath, see the [root AGENTS.md](../../AGENTS.md); for the asset itself,
> [`tools/AGENTS.md`](../../tools/AGENTS.md).

## What this app is

`human` is the one test that is more than a `main.cpp`. It loads the rigged humanoid, lights it, and gives
it a pose — from a preset table, from a slider panel, or from a clip. It is also the one test that opts out
of ray tracing by default (`.rendering { .rayTracingEnabled = false }`), so it exercises the rasterized
object pipeline unless told otherwise.

| File | Responsibility |
|---|---|
| `main.cpp` | Engine setup, lights, the turntable and pose GUIs, the preset table, capture flag handling. |
| `AnimationPlayer.{h,cpp}` | The clips and the fixed-timestep player. |
| `LimbCollision.{h,cpp}` | Keeps the figure from putting one limb through another. |

## Animation is test-side, and deliberately so

The engine has no animation system and gaining one is not a goal. Everything here reaches the engine only
through `RenderObject::setJointRotationEuler` and `setPosition` — the same public calls the pose GUI makes.
Nothing plays unless an animation is picked from its own button row (or `HUMAN_ANIMATE`); every still pose
leaves the player inert. **Keep new animation work behind that seam rather than growing it into the engine.**

Inside, it is a fixed-timestep loop: a clip advances in fixed steps so it runs at the same speed on any
framerate, and the pose drawn each frame is interpolated between the last two steps.

### A clip is a table, not code

Four keys per joint sampled by phase, a mirror partner reading the same track either alongside it (a
symmetric clip) or half a cycle later (a stride), plus a per-clip **position offset track**. That offset is
not decoration: the figure is posed from the pelvis down, so bending or spreading the legs lifts the feet
rather than lowering the body, and every clip puts that back by hand.

**That offset is written in the figure's own frame and must be rotated by its orientation before it becomes
a position.** `getModelMatrix` is `translate * rotate * scale`, so `setPosition` lands *outside* the
turntable's rotation — an unrotated offset points wherever the figure happened to start. Straight up and
down is the only offset that does not care, which is why the run never showed this and the squat did: its
24 cm of sit-back pointed at the camera, and moving toward a camera that looks slightly down reads as
*rising*. **A side-on capture cannot show this** — there the error points into the screen — so check
anything fore-aft from the front.

For the same reason `hold()` is a state that re-applies every frame rather than a one-shot write: a pose
held while the turntable turns has to re-derive its position, and a one-shot `hold` silently reports the
*unrotated* result to every capture taken through it.

A clip that means to stay on the floor sets `groundFeet` instead, and the drop is then **solved every frame**
from the pose being drawn — forward kinematics down one leg (thigh 0.390 m, shin 0.425, the only asset
measurements in the file) placing the lower ankle back at the height it stood. **Do not author that
compensation as keys.** It was, and the keys were individually correct; the correction follows the cosine of
the joint angles while a track between two keys is a cubic through them, so it was right four times a cycle
and wrong everywhere else — measured on the squat, 15 mm of sink and 14 mm of fore-aft slip at the phases in
between, which reads as the feet bouncing. What is left in `offset` is then only motion the clip *means* to
have: a jump, the run's bob, a breath.

A clip writes **every** joint the figure has, bind-posing what it says nothing about, so it cannot inherit
the head and clavicles of whatever preset preceded it. That is also what makes phase 0 of `Run` and the
still `Run` preset the same pose rather than nearly the same pose (they differ only by the 5 cm flight bob).

Poses the clips borrow (`Star`'s arms for the top of a jumping jack, `Sit`'s for the bottom of a squat,
`Fist`'s for an arm at rest) are **copied, not shared**: those triples were solved from where the limb points
and which way the palm faces, which is work worth reusing, but a clip does not have to follow if a preset is
later retuned. The one thing that does have to stay in step is a clip and the still stance it starts from,
and only `Run` has one.

### Pose transitions

The pose GUI's **"Animate between poses"** checkbox is on the same side of the seam: preset and animation
clicks ease into the new pose over `1 / speed` seconds instead of snapping, interpolating the Euler triples
the pose table is written in (a slerp would have to decompose back to them for the sliders every frame). It
is **off by default** so `HUMAN_POSE` and every scripted capture still land on the pose in one frame, and it
starts a move out of a playing clip from `AnimationPlayer::currentPose()` — the slider map holds what was
last written by hand, not what the clip is showing.

## Limb collision

Interpolating between two poses moves every joint along its own straight line, and nothing in that says the
limbs may not share the same space on the way: measured on the preset table, a move into `Arms crossed`
drives the two forearms 46 mm into each other — their axes meet exactly — and they come out the far side. A
real forearm cannot do that, and what makes it look wrong is not the frame where they overlap but the fact
that they swap sides at all.

So `LimbCollision` sits between whoever is writing a pose and the figure. It is given the pose that was asked
for and writes the nearest one it can that does not have a limb inside another — a correction of a few degrees
at a handful of joints, and nothing at all for a pose that was already possible. Nearly everything already
authored is possible and stays untouched: all eleven presets and seven of the eight clips render identically
to the byte with this on and off, at eight phases each. The one that does not is the bottom of the squat,
where the arms were already inside the thighs.

It lives on the test side with `AnimationPlayer`, and for the same reason: the engine has no physics and this
is not the start of one. There are no rigid bodies, no velocities and no forces — it is a geometric constraint
solved per frame on the pose about to be drawn. It measures the body from the model's own skin weights, so
the capsules track the asset rather than a table of numbers that goes stale when the generator changes; a
model with no skeleton, or one whose joints are named differently, gets no capsules and `apply()` becomes a
pass-through.

**What it is not.** The limbs are capsules, not the mesh: a hand is one rounded box whether it is open or in
a fist, so a hand closing on an arm still closes through its surface. The trunk does not move — it is what
everything else is pushed out of — so the figure cannot lean a limb out of the way. And nothing routes a limb
*around* an obstacle, only out of it. A pose only reachable by passing through something therefore stays
unreachable: moving into `Arms crossed` from a pose whose forearms have to swap sides arrives with the arms
folded the other way round and held there, which is not a shortfall but the whole of what was asked for.

## Scripted capture

The app reads these from the environment. Unset, every capture frames the figure exactly as it always did.

| Variable | Effect |
|---|---|
| `HUMAN_SCREENSHOT=<path>` | Renders eight frames, writes the PNG and exits. |
| `HUMAN_POSE=<name>` | Applies a still preset. |
| `HUMAN_ANIMATE=<clip>` | Plays a clip instead of holding a pose (`1` still means the run). |
| `HUMAN_PHASE=<0..1>` | Writes one frame of the clip at that phase and holds it. |
| `HUMAN_ANGLE=<degrees>` | Turns the figure; 90 is a side view. |
| `HUMAN_CAMERA=x,y,z` | Moves the camera, which looks down +Z from wherever it is put. |
| `HUMAN_RAYTRACE=1` | Enables ray tracing, which this test otherwise opts out of. |

Four things about using these are worth knowing:

- **`HUMAN_ANIMATE` and `HUMAN_POSE=Run` are deliberately separate.** An animated capture lands at whatever
  phase eight frames took, so it verifies that the cycle drives the figure, not what a given pose looks like.
  Stance captures stay reproducible only through `HUMAN_POSE`. For the same reason an animated capture is
  **not** byte-reproducible run to run — the player is driven by a wall clock — so do not use one as a
  regression baseline. A still pose, raster or ray traced, is deterministic and is the right baseline.
- **`HUMAN_PHASE` is how you capture a clip's interior.** The poses worth checking are all inside a cycle
  (the bottom of a squat, the landing of a jump) and none of them are phase 0. `HUMAN_ANIMATE=Squat
  HUMAN_PHASE=0.5` is the bottom of a squat every run.
- **Use `HUMAN_ANGLE` for anything about a pose or a deformation.** A limb swung toward the default front-on
  camera is foreshortened into the body, and that view cannot show whether the joint behind it is right —
  the same blind spot that let the mirroring bugs through.
- **Anything about an anatomical form needs `HUMAN_CAMERA`.** A whole-body capture gives the pelvis about
  sixty pixels, and a form that reads wrong does so well below that scale.

Animating a skinned figure re-skins geometry and refits its acceleration structures **every frame** under ray
tracing, which a static pose never exercises — check `HUMAN_RAYTRACE=1 HUMAN_ANIMATE=1` after touching
`SkinnedGeometry`.

## Lighting

Lighting intensities are not interchangeable between the PBR and Phong pipelines: PBR's diffuse divides by
pi, so Phong-tuned values come out roughly 3x too dark, and PBR-tuned values fed to a Phong shader blow out
to white — which is how the ray tracing path once ended up washed out after this test's lights were raised.

Subsurface scattering only shows around the terminator, so **an evenly lit figure hides it entirely**. The key
light dominates here for exactly that reason. Baked AO is likewise what keeps the figure from reading flat;
if a seam looks torn, render with AO off before suspecting the geometry — see `tools/AGENTS.md`.

## Guidelines

- This test consumes the public engine API only. If something here needs an engine change, that is a signal
  worth questioning, not a licence to reach into internals.
- New animation, IK, or physics work stays on this side of the seam.
- When adding a capture flag, add it to the table above.
