#!/usr/bin/env python3
"""Generate a rigged humanoid mannequin as glTF 2.0.

The body is built from a handful of continuous surfaces -- a torso, a head, a
limb per arm and leg, a hand and a foot per side -- each swept or lofted through
the skeleton, which is the single source of truth for joint placement.

Everything here follows from one rule: a union of two surfaces leaves a crease,
so a form the eye should read as continuous has to *be* one surface. The head
learnt it first (ellipsoids laid on a skull met along ridges and turned a face
into a screw thread), then the digits, then the limbs. What is left is a small
number of deliberate intersections, each somewhere a real body creases too: an
arm leaving the trunk, a hand at the wrist, a foot at the ankle.

Because the mesh is generated *from* the skeleton, skin weights are assigned
analytically rather than by the usual distance heuristics. A span of surface is
driven by the joint at its proximal end -- the forearm follows the elbow, not
the wrist -- and hands over to the neighbouring joint at *both* ends.

Handing over at both ends is what keeps the surfaces that do meet attached. A
limb sweep and the hand it disappears into overlap for a few centimetres, and if
they disagree about their weights, posing pulls them apart at different rates
and the hand slides off its own wrist. JOINT_SHARE is therefore a property of
the joint, not of either surface, so both agree by construction.

Outputs humanoid.gltf + humanoid.bin plus the skin/eye textures. glTF is used
rather than OBJ because OBJ cannot carry a skeleton or vertex weights.

Usage:
    python tools/generate_humanoid.py [-o tests/assets/models/humanoid.gltf]
"""

from __future__ import annotations

import argparse
import base64
import json
import math
import struct
import zlib
from collections.abc import Callable
from pathlib import Path
from typing import NamedTuple

Vec3 = tuple[float, float, float]
Weights = list[tuple[str, float]]

MAX_INFLUENCES = 4

# ---------------------------------------------------------------------------
# Skeleton -- joint name -> (parent, rest position). Relaxed A-pose, Y up,
# Z forward, roughly 1.76 m tall so one world unit is one metre.
# ---------------------------------------------------------------------------

SKELETON: dict[str, tuple[str | None, Vec3]] = {
    "hips":       (None,         (0.000, 0.950,  0.000)),
    "spine":      ("hips",       (0.000, 1.120,  0.000)),
    "chest":      ("spine",      (0.000, 1.300,  0.000)),
    "neck":       ("chest",      (0.000, 1.500,  0.000)),
    # Sits at the base of the skull rather than the chin, which is where a head
    # actually pivots -- and it keeps the jaw above the joint driving it.
    "head":       ("neck",       (0.000, 1.560,  0.000)),
    "headTop":    ("head",       (0.000, 1.780,  0.000)),

    "clavicle.L": ("chest",      (0.045, 1.440,  0.000)),
    "shoulder.L": ("clavicle.L", (0.170, 1.420,  0.000)),
    "elbow.L":    ("shoulder.L", (0.330, 1.180,  0.000)),
    "wrist.L":    ("elbow.L",    (0.470, 0.960,  0.000)),
    "palm.L":     ("wrist.L",    (0.513, 0.883,  0.000)),

    "clavicle.R": ("chest",      (-0.045, 1.440, 0.000)),
    "shoulder.R": ("clavicle.R", (-0.170, 1.420, 0.000)),
    "elbow.R":    ("shoulder.R", (-0.330, 1.180, 0.000)),
    "wrist.R":    ("elbow.R",    (-0.470, 0.960, 0.000)),
    "palm.R":     ("wrist.R",    (-0.513, 0.883, 0.000)),

    "hip.L":      ("hips",       (0.095, 0.900,  0.000)),
    "knee.L":     ("hip.L",      (0.105, 0.510,  0.000)),
    "ankle.L":    ("knee.L",     (0.110, 0.085,  0.000)),
    "toe.L":      ("ankle.L",    (0.110, 0.020,  0.094)),

    "hip.R":      ("hips",       (-0.095, 0.900, 0.000)),
    "knee.R":     ("hip.R",      (-0.105, 0.510, 0.000)),
    "ankle.R":    ("knee.R",     (-0.110, 0.085, 0.000)),
    "toe.R":      ("ankle.R",    (-0.110, 0.020, 0.094)),
}

# Fingers: (name, offset along the hand axis, offset toward the front of the
# body, splay, total length). The bind pose rests the palms against the thighs,
# so the fingers lie front-to-back rather than side-to-side: the index sits
# anterior and the little finger posterior. Knuckle offsets are staggered
# because the knuckle line arches.
# Knuckle distances are measured from the wrist, and they set the palm's length
# as much as the finger's. Against a 1796 mm figure the hand was 174 mm long on
# an 82 mm palm -- a length/width ratio of 2.12 where a real hand is 2.34, which
# is the proportion of a work glove rather than a hand. The width was already
# right, so the correction is entirely in the length, and it is split between a
# palm 8 mm longer and fingers 3 mm longer rather than taken out of either
# alone: lengthening only the fingers gives a spider hand, and only the palm a
# paddle. See `palm_stations`, which has to follow the knuckles out.
# Splay is deliberately small. It was 0.06/-0.02/-0.06/-0.13, which fans the
# index and middle apart by 6 mm over the length of the finger -- invisible
# while the digits were fat enough to interpenetrate, and the moment they were
# slimmed to touch at the knuckle instead, that divergence opened a gap that ran
# from the knuckle to the tip. Baked occlusion draws it as a black slot, and an
# open palm reads as a rake. A relaxed hand's fingers rest against each other
# along the proximal phalanx and part only near the tips.
FINGERS: list[tuple[str, float, float, float, float]] = [
    ("index",  0.098,  0.028,  0.036, 0.075),
    ("middle", 0.103,  0.009, -0.012, 0.082),
    ("ring",   0.099, -0.010, -0.036, 0.077),
    ("pinky",  0.089, -0.026, -0.080, 0.060),
]

# The thumb leaves the palm much earlier and swings out of its plane, which is
# exactly what makes a hand read as a hand rather than a mitten. It sits at the
# anterior edge, ahead of the index finger.
THUMB_ALONG = 0.032
THUMB_ANTERIOR = 0.040
THUMB_LENGTH = 0.065

# Fraction of a digit's length taken by its first segment.
DIGIT_SPLIT = 0.55

# Half-widths at the knuckle. These are sized against the *gap to the next
# knuckle*, not by eye, and that is the whole of the tuning: the index and
# middle knuckles are 19.6 mm apart, so an index of 10.5 mm and a middle of
# 11.0 mm put 21.5 mm of finger into a 19.6 mm gap. Adjacent fingers then
# interpenetrate by 2 mm before any webbing is added, the union buries the
# facing third of each shaft, and the four of them read as one paddle split by
# grooves -- which is exactly how the shipped asset looked from the palm side.
#
# Sized so the sum of two neighbours just reaches the gap between them, the
# fingers touch and no more, and the length/width ratio lands at the 3.8-4.1 a
# real finger has instead of the 3.4 that made these read as sausages.
FINGER_RADII = {"index": 0.0097, "middle": 0.0101, "ring": 0.0093, "pinky": 0.0081,
                "thumb": 0.0114}

# Toes are geometry only, weighted to the single toe joint: five more joints per
# foot would double the pose UI for something almost never articulated.
#
# (across offset, tip Z, radius, centre height), medial (big toe) first. Offsets
# are signed so that negative is medial on either foot; `add_foot` multiplies by
# the side's sign.
#
# The old table gave the five toes 91 mm of summed width to sit on a foot 74 mm
# across, so they overlapped each other and the foot both, and it started them
# 4 mm behind the last foot station -- which is 20 mm behind where that
# station's end cap actually finishes. Two thirds of every toe was therefore
# inside the foot, and what surfaced was the row of five nubs the shipped asset
# shows. Started at the ball and sized to the widened forefoot, they clear it.
#
# Heights are per toe rather than shared: the toes rest on the ground, so a
# lesser toe with half the hallux's radius has to sit lower to reach it. A row
# of toes hanging in the air above the floor is the same tell as a floating
# heel.
# Centres are laid out by packing: each toe's edge, then a deliberate 2.5 mm
# *overlap*, then the next toe's radius. The sign of that number is the whole
# tuning, and both wrong answers have been shipped:
#
#   ~0 mm  -- two swept tubes meeting at a few degrees, the scalloped
#             near-tangential seam the limb blobs taught, which came out along
#             the toe row as a crinkled sawtooth.
#   +1.6 mm clearance -- no seam, but five toes that touch nothing, so baked
#             occlusion fills the gaps with black and the forefoot reads as a
#             rake. This is what "the toes look like prongs" was.
#
# A frank overlap gives neither: the union cuts a clean curve well away from
# tangency, and what is left between two toes is a groove rather than a slot.
# Real toes rest against each other.
#
# Heights are `0.005 + radius * TOE_FLATTEN`, which puts every toe's pad on the
# sole line the rest of the foot sits on once `toe_relief`'s pad has pushed it
# back down -- see `foot_stations` on why the authored line sits above the one
# that ships.
TOES: list[tuple[float, float, float, float]] = [
    (-0.0300, 0.160, 0.0105, 0.0159),
    (-0.0130, 0.154, 0.0090, 0.0144),
    ( 0.0017, 0.147, 0.0082, 0.0135),
    ( 0.0147, 0.139, 0.0073, 0.0126),
    ( 0.0259, 0.130, 0.0064, 0.0117),
]

# Where the toes leave the ball of the foot. Behind the forefoot's last station
# so each toe starts inside solid foot and the union has something to cut into.
TOE_ROOT = 0.100


def hand_frame(side: str, sign: float) -> tuple[Vec3, Vec3, Vec3]:
    """The hand's forward, anterior and palm-normal axes.

    The palm faces *medially* -- against the thigh -- which is how an arm hangs
    at rest, rather than the palms-forward anatomical position. That choice
    decides two things beyond the look of the bind pose. Fingers end up spread
    front to back, which is what a hanging hand actually does. And the curl axis
    becomes world Z, since Z is then perpendicular to both the finger direction
    and the palm normal -- so a Z rotation closes the fingers into the palm
    instead of splaying them across it.
    """
    wrist = SKELETON[f"wrist.{side}"][1]
    palm = SKELETON[f"palm.{side}"][1]

    forward = normalise(sub(palm, wrist))

    # Anterior is anterior for both hands; only the palm normal mirrors.
    anterior = (0.0, 0.0, 1.0)

    normal = cross(anterior, forward)
    normal = normalise((normal[0] * -sign, normal[1] * -sign, normal[2] * -sign))

    return forward, anterior, normal


def _digit(base: Vec3, direction: Vec3, length: float) -> tuple[Vec3, Vec3]:
    mid = (base[0] + direction[0] * length * DIGIT_SPLIT,
           base[1] + direction[1] * length * DIGIT_SPLIT,
           base[2] + direction[2] * length * DIGIT_SPLIT)
    tip = (base[0] + direction[0] * length,
           base[1] + direction[1] * length,
           base[2] + direction[2] * length)
    return mid, tip


def extend_skeleton_with_digits() -> None:
    """Adds three joints per finger so fingers can curl at two knuckles."""
    for side, sign in (("L", 1.0), ("R", -1.0)):
        wrist = SKELETON[f"wrist.{side}"][1]
        forward, anterior, normal = hand_frame(side, sign)

        digits: list[tuple[str, Vec3, Vec3, float]] = []

        for name, along, front, splay, length in FINGERS:
            base = (wrist[0] + forward[0] * along + anterior[0] * front,
                    wrist[1] + forward[1] * along + anterior[1] * front,
                    wrist[2] + forward[2] * along + anterior[2] * front)

            direction = normalise((forward[0] + anterior[0] * splay,
                                   forward[1] + anterior[1] * splay,
                                   forward[2] + anterior[2] * splay))

            digits.append((name, base, direction, length))

        # Ahead of the index finger and a little onto the palm side.
        thumb_base = (wrist[0] + forward[0] * THUMB_ALONG + anterior[0] * THUMB_ANTERIOR + normal[0] * 0.012,
                      wrist[1] + forward[1] * THUMB_ALONG + anterior[1] * THUMB_ANTERIOR + normal[1] * 0.012,
                      wrist[2] + forward[2] * THUMB_ALONG + anterior[2] * THUMB_ANTERIOR + normal[2] * 0.012)

        thumb_direction = normalise((forward[0] * 0.50 + anterior[0] * 0.62 + normal[0] * 0.28,
                                     forward[1] * 0.50 + anterior[1] * 0.62 + normal[1] * 0.28,
                                     forward[2] * 0.50 + anterior[2] * 0.62 + normal[2] * 0.28))

        digits.append(("thumb", thumb_base, thumb_direction, THUMB_LENGTH))

        for name, base, direction, length in digits:
            mid, tip = _digit(base, direction, length)

            SKELETON[f"{name}.{side}"] = (f"palm.{side}", base)
            SKELETON[f"{name}2.{side}"] = (f"{name}.{side}", mid)
            SKELETON[f"{name}3.{side}"] = (f"{name}2.{side}", tip)



# Limb chains. Each is swept as ONE continuous surface through all its joints,
# rather than a tapered tube per bone with a filler sphere at every joint.
#
# The sphere-per-joint arrangement is the screw-thread failure the head and then
# the digits already taught, and the limbs were the last place still doing it.
# The trouble is not that a blob is the wrong size -- it is that unioning two
# surfaces always leaves a crease, and here the two crossed at a few degrees,
# because the blob was a millimetre wider than the tube it capped. A nearly
# tangential intersection between a 16-segment tube and a 12x16 sphere is a
# broad scalloped seam that no radius tuning removes: it showed as a dark notch
# at each elbow, a line straight across each knee, and a chain of bumps over the
# shoulder where tube, blob and torso all met. Widening the blobs only trades it
# for the ball-bearing-under-the-skin look, and narrowing them opens a real
# annular hole, so the tuning had no good answer -- the union did.
#
# One sweep has no seam to tune, because there is no second surface. What is
# left is a single intersection where each limb leaves the torso, which is the
# same branch-from-a-trunk join the fingers already make with the palm.
#
# The chains start *inside* the torso for that reason. An arm begins at the
# clavicle, buried under the chest loft, so the deltoid grows out of the trunk
# instead of being a ball parked against it; the clavicle bone that used to be
# its own tube is now just the chain's first span. A leg begins at the hip, up
# inside the pelvis, for the same reason.
#
# (joint, radius there, how flat the section is, muscle group of the bone
# *leaving* it, its mid-span bulge). The radius at a joint is the old blob's,
# not the old tube rim's: a joint really is a little wider than the shaft either
# side of it. The trailing two fields of the last entry are unused -- no bone
# leaves the end of a chain.
#
# `flatten` scales the section's second half-extent, and the two ends of a chain
# are where it earns its keep. A wrist and an ankle are both far flatter than
# round, and both are also where the sweep has to disappear into a hand or a
# foot that was built separately. Left circular at the old blob's radius the
# forearm arrived 54 mm thick into a palm 38 mm thick and stood proud of it all
# round, and the calf sat on the foot as a peg in a shoe -- the two junctions
# that survived removing the joint spheres. Tapered to the section the hand and
# foot actually start with, each limb ends *inside* what it plugs into.
LIMB_CHAINS: list[tuple[float, list[tuple[str, float, float, str, float]]]] = [
    (1.0, [("clavicle.L", 0.048, 1.00, "",         0.02),
           ("shoulder.L", 0.052, 1.00, "upperArm", 0.04),
           ("elbow.L",    0.037, 1.00, "forearm",  0.04),
           ("wrist.L",    0.024, 0.72, "",         0.00)]),

    (-1.0, [("clavicle.R", 0.048, 1.00, "",         0.02),
            ("shoulder.R", 0.052, 1.00, "upperArm", 0.04),
            ("elbow.R",    0.037, 1.00, "forearm",  0.04),
            ("wrist.R",    0.024, 0.72, "",         0.00)]),

    (1.0, [("hip.L",   0.086, 1.00, "thigh", 0.04),
           ("knee.L",  0.053, 1.00, "calf",  0.04),
           ("ankle.L", 0.030, 0.85, "",      0.00)]),

    (-1.0, [("hip.R",   0.086, 1.00, "thigh", 0.04),
            ("knee.R",  0.053, 1.00, "calf",  0.04),
            ("ankle.R", 0.030, 0.85, "",      0.00)]),
]

# Stations generated between each pair of authored ones along a chain. Two are
# authored per bone (the joint and its mid-span bulge), so 16 gives thirty-two
# rings per bone -- enough to shape the weight ramp near a joint while leaving
# the middle of the span rigid to its own bone.
#
# It was 5, which gave ten. Ten rings is plenty to *shape* a limb and nowhere
# near enough to *bend* one: the shin is 425 mm long, so ten rings put a vertex
# every 42 mm, and a knee closing to 90 degrees had three of them to fold with.
# See RADIAL_SEGMENTS for the same change around the tube.
LIMB_SUBDIVISIONS = 16

# Muscle groups laid over a limb: (centre along the bone, spread, how far it
# swells as a fraction of radius, which way it faces).
#
# A muscle is not a uniform swelling -- that is the single thing that makes a
# tapered tube read as a tube. A calf bulges backwards and high, a biceps
# forwards, a deltoid outwards at the shoulder. Each entry pushes the surface
# out only on the side it faces, falling off as a gaussian along the bone.
MUSCLES: dict[str, list[tuple[float, float, float, str]]] = {
    "upperArm": [
        (0.44, 0.26, 0.30, "anterior"),    # biceps
        (0.40, 0.30, 0.24, "posterior"),   # triceps
        (0.08, 0.22, 0.34, "lateral"),     # deltoid
    ],
    "forearm": [
        (0.20, 0.24, 0.30, "anterior"),    # flexor mass, thick just below the elbow
        (0.18, 0.26, 0.20, "posterior"),   # extensors
    ],
    "thigh": [
        (0.34, 0.30, 0.24, "anterior"),    # quadriceps
        (0.28, 0.28, 0.22, "posterior"),   # hamstrings
        (0.22, 0.26, 0.16, "medial"),      # adductors
    ],
    "calf": [
        (0.26, 0.20, 0.42, "posterior"),   # gastrocnemius, high and to the back
        (0.30, 0.26, 0.12, "lateral"),     # peroneals
    ],
}


# Joints that crease when they close, and which way the fold faces. An elbow
# folds on the front, a knee on the back. Vertices there are pulled in as the
# joint flexes; vertices on a muscle belly are pushed out. Both are driven from
# a single signed weight per vertex, so it costs no extra vertex storage.
FOLD_JOINTS: dict[str, str] = {
    "shoulder.L": "anterior", "elbow.L": "anterior", "wrist.L": "anterior",
    "shoulder.R": "anterior", "elbow.R": "anterior", "wrist.R": "anterior",
    "hip.L": "anterior", "knee.L": "posterior",
    "hip.R": "anterior", "knee.R": "posterior",
}

FOLD_RADIUS = 0.07
FOLD_DEPTH = 0.9

# How much of a muscle's static swell is also applied dynamically on flex.
MUSCLE_FLEX_GAIN = 1.4


def muscle_direction(token: str, sign: float) -> Vec3:
    """Resolves an anatomical direction for one side of the body."""
    return {
        "anterior": (0.0, 0.0, 1.0),
        "posterior": (0.0, 0.0, -1.0),
        "lateral": (sign, 0.0, 0.0),
        "medial": (-sign, 0.0, 0.0),
    }[token]


# The spine chain, used to weight the torso loft by height.
SPINE_CHAIN: list[tuple[str, str]] = [
    ("hips", "spine"), ("spine", "chest"), ("chest", "neck"), ("neck", "head"),
]


class Relief(NamedTuple):
    """One anatomical form, as a displacement of a surface already there.

    Laying ellipsoids over a loft was the obvious way to add a nose and a brow,
    and it is why the old face read as a mannequin wearing parts: two
    intersecting surfaces meet along a hard ridge, so several small ones in a
    row turn into a screw thread. Displacing the single surface cannot produce a
    ridge at all -- overlapping features simply *add*, so two of them blend into
    one form -- and it can carve as well as swell, which is what an eye socket,
    a nostril and the line between two lips need. None of those are lumps.

    The cost is resolution: a displacement is only as smooth as the mesh
    carrying it, which is why the lofts below are resampled before it runs.
    """
    centre: Vec3
    # Half-extents of the ellipsoidal falloff, per world axis.
    radii: Vec3
    # Metres of displacement at the centre. Positive swells, negative carves.
    amount: float
    # World direction to push along. None follows the surface normal, which is
    # what nearly everything wants; a direction is only needed where the normal
    # points the wrong way, as at the tip of a nose, which has to go forward
    # rather than outward from a skull already curving away underneath it.
    direction: Vec3 | None = None
    # Emit the twin mirrored about X as well, so each table lists one side and
    # the two can never drift apart.
    mirror: bool = False
    # Orthonormal axes the three radii are measured along. World axes by
    # default, which is right for anything laid on a torso or a face: those
    # forms are roughly axis-aligned, and a table of world coordinates is
    # readable. A finger is not axis-aligned -- it points down and outward -- so
    # an axis-aligned box around a fingernail has to be several times the nail's
    # size to contain it, and swallows the whole fingertip. Features derived
    # from a limb's own frame pass it here instead.
    frame: tuple[Vec3, Vec3, Vec3] | None = None

# Torso cross-sections: (height, half-width in X, half-depth in Z, Z centre).
# Wider than deep throughout, because a person's ribcage is not a cylinder. The
# Z offsets carry the belly forward and tuck the shoulders back.
TORSO_STATIONS: list[tuple[float, float, float, float]] = [
    # The pelvis carries the buttock in the *loft*, not in relief, and it has to.
    # A buttock is a major form -- the largest single soft-tissue mass on the
    # body -- and the old table gave the seat the same 104 mm depth as the waist
    # with an 8 mm bump laid on the back of it, which measured 5.4 mm once its
    # falloff was taken into account. A person projects 130-140 mm behind the
    # body axis there. The figure had, in profile, no backside at all: the lumbar
    # curve ran straight down into the thighs, and the only thing marking where
    # the trunk ended was the seam the legs cut through it.
    #
    # The depth is added *backwards*. Each station's Z centre moves back by half
    # of what its half-depth gains, which leaves the front within a few
    # millimetres of where it was -- a deeper pelvis must not become a belly.
    #
    # The four stations below 0.862 are the seat below the belt line. A loft's
    # lower edge sits at one height the whole way round and a body's does not --
    # the perineum is at 0.485 of stature and the gluteal fold at 0.43 -- so the
    # table has to run down to the fold and hand over to `leg_relief` there.
    # Getting that wrong has a distinct signature each time, and all three of
    # these were built:
    #
    #  - Stop at 0.862 and let the end cap close it. A cap is three rings and a
    #    pole and it keeps whatever depth the ring above had, so a 117 mm
    #    half-depth hung a smooth 89 mm lobe down between the thighs. They are
    #    28 mm apart there, so nothing buried it: it read as a sac. The seat
    #    above it then had to come entirely from `leg_relief`, whose swell stood
    #    proud of the trunk and got cut by the boolean into a hard ledge right
    #    across both buttocks.
    #  - Taper narrow on the way down. Same ledge, because an ellipse 58 mm wide
    #    cannot be 130 mm deep at x = 60 without being 165 mm deep at the
    #    midline, which is a tail rather than a cleft.
    #  - Stay wide and *stop* at 0.808. The underside is then a horizontal disc
    #    260 mm across sitting behind the thighs with nothing under it -- a
    #    shelf, with the thigh's swell poking out below it as two knobs.
    #
    # What works is carrying the ellipse all the way down to the gluteal fold at
    # 0.790, widening and deepening as it rises, so the trunk *is* the buttock
    # and the thigh only has to finish the last 25 mm below the fold. The union
    # then crosses at 0.78, where both surfaces are within 2 mm of each other --
    # which is where a body creases anyway.
    #
    # Two constraints bound the table from either side and both bite:
    #
    #  - The front cannot go behind about z = 0 at the lowest stations. The
    #    thighs are only 19 mm from the midline there, so a trunk set further
    #    back than their own back surface stops touching them near the midline
    #    and the union leaves a hole beside the crotch.
    #  - Every millimetre the table descends takes the perineum with it, because
    #    an ellipse always contains x = 0. 0.790 plus a 20 mm cap puts it at
    #    0.770, which is where it already was. The seat is worth that; going
    #    lower for a fuller one is not.
    #
    # The half-widths above the crotch are set by what they have to *bury*, not
    # by the silhouette. Each thigh sweep is capped with a dome that rises to
    # 0.982 -- 80 mm above the hip joint, inside the trunk -- and wherever the
    # trunk is narrower than 0.181 that dome surfaces beside it as a rounded
    # knob at the hip. Narrowing the trunk to 0.134 was tried, to make its own
    # crossing with the thigh steeper, and it exposed 50 mm more of that dome on
    # each side: two tabs standing off the hips, much worse than the seam it
    # fixed. 0.162 through the trochanter buries it without the trunk's own
    # flank surfacing, which is what widening past 0.168 does.
    #
    # The lowest stations are wider and deeper than the seat's own profile
    # needs, and that is about the handover rather than the shape. Where the
    # thigh's swell peaks and starts falling, the trunk has to have already
    # arrived at that depth *at the same x*; if it has not, the union leaves a
    # horizontal valley between the two forms. Measured against a ray probe,
    # narrow lower stations left a groove 14 mm deep at x = 85 and 15 mm at
    # x = 110, running diagonally up and out across the seat -- which is exactly
    # a seam under the buttock, and it is neither the geometry being rough nor
    # the occlusion being wrong. Widened, it is 2 mm.
    (0.790, 0.118, 0.078, -0.058),
    (0.808, 0.144, 0.098, -0.052),
    (0.826, 0.152, 0.104, -0.048),
    (0.844, 0.155, 0.106, -0.045),
    (0.862, 0.155, 0.112, -0.032),
    (0.890, 0.162, 0.118, -0.020),
    (0.922, 0.162, 0.119, -0.017),
    (0.950, 0.158, 0.118, -0.014),
    (1.018, 0.142, 0.108, -0.003),
    (1.088, 0.129, 0.096,  0.006),
    (1.158, 0.134, 0.097,  0.004),
    (1.235, 0.153, 0.104, -0.002),
    (1.305, 0.168, 0.108, -0.006),
    (1.378, 0.172, 0.104, -0.010),
    (1.432, 0.158, 0.096, -0.012),
    (1.472, 0.104, 0.078, -0.008),
    (1.508, 0.062, 0.062, -0.002),
    (1.545, 0.056, 0.058,  0.002),
    # The neck carries on past the jawline at 1.545, and has to. add_loft closes
    # an end with a dome as tall as the ring is wide, so a torso finishing at the
    # jawline put a 5 cm ball on top of the neck -- wider than the chin above it
    # and sticking out through the jaw as a collar right around the throat.
    # Running the neck up to 1.605 first leaves that dome entirely inside the
    # skull. The jaw then overhangs the neck rather than growing out of a ring,
    # which is what a jaw does.
    (1.575, 0.053, 0.056,  0.006),
    (1.605, 0.050, 0.054,  0.010),
]

# Dome heights for the torso loft's two ends -- (crotch, top of the neck) -- as
# a fraction of the end ring's smaller half-extent (see CAP_RISE).
#
# The default 0.95 is very nearly a hemisphere, which is right for a limb end
# and quite wrong here: the ring used to be 111 mm deep, so the crotch hung 89
# mm below the last station, putting the perineum at 0.43 of stature where a
# real one is at 0.485. That is not a small error -- it is a hand's breadth of
# extra groin, and it reads as short legs rather than as a low crotch.
#
# The table now finishes the seat itself and leaves the cap only the perineum,
# exactly as HEAD_STATIONS does at the crown -- 0.30 of a 67 mm ring is a 20 mm
# dome, landing the pole at 0.770 with the legs parting just above it.
#
# The top is left alone: it closes inside the skull, where nothing can see it.
CAP_PELVIS_RISE = (0.30, 0.95)

# Rings in the pelvis cap, against CAP_RINGS' three everywhere else.
#
# Three is plenty for a dome nobody cuts, and not plenty for one a boolean has
# to cut *through*. A cap pinches in both axes at once, so along a line of
# constant x the trunk's surface swung 23 mm between two adjacent cap rings, and
# where the union crossed that band it corrugated -- the normal turned 27, 23
# and 27 degrees in consecutive 4 mm steps against 1-5 degrees everywhere else.
# It renders under the seat as a hard dark bar: a seam, or a patch of some other
# material. `leg_relief` buries most of the cap now; this makes what is still
# showing between the buttocks smooth enough to cut.
CAP_PELVIS_RINGS = 9

# Torso relief. Heights follow the table above: the crotch is at 0.862, the
# navel 1.088, the nipple line 1.340, the collarbones 1.437 and the neck 1.545.
# The front of the trunk sits near z = +0.10 from the waist to the chest and the
# back near z = -0.10, so a feature meant to lie on the skin is placed there.
#
# Left side only where a form is paired; mirror=True supplies the other.
TORSO_RELIEF: list[Relief] = [
    # Collarbones, in two spans because the bone arcs: it leaves the sternum
    # pointing forward and ends up pointing sideways at the shoulder, which one
    # axis-aligned ellipsoid cannot follow.
    Relief((0.032, 1.442, 0.072), (0.046, 0.011, 0.030), 0.005, mirror=True),
    Relief((0.098, 1.430, 0.048), (0.055, 0.013, 0.038), 0.005, mirror=True),
    # The hollow above them. Without it the collarbone is a tube lying on a flat
    # chest rather than the ridge between two dips.
    Relief((0.062, 1.458, 0.052), (0.050, 0.015, 0.036), -0.005, mirror=True),

    # Trapezius, filling the slope from neck to shoulder, and the deltoid shelf
    # the arm leaves from.
    #
    # Both were authored well under the skin and delivered almost nothing: the
    # trapezius reached 2.2 mm of the 6 mm it asked for, because a relief only
    # acts where its ellipsoid contains surface and this one was centred 57 mm
    # inside a trunk 115 mm wide at that height. So the neck ran into a bare
    # shoulder slope, and the arm emerged from a trunk with no shoulder mass on
    # it at all -- which is most of why the two surfaces grazed each other
    # instead of crossing, and grazing is what the torn seam is.
    Relief((0.100, 1.455, -0.030), (0.072, 0.046, 0.062), 0.010, mirror=True),
    # The deltoid's own bed. The arm carries the muscle (see MUSCLES), but a
    # deltoid originates on the clavicle, the acromion and the scapular spine,
    # so the trunk has to rise to meet it or the arm is a tube pushed into a
    # flat wall.
    Relief((0.138, 1.428, -0.004), (0.052, 0.052, 0.072), 0.009, mirror=True),

    # Pectoral mass, and the fold under it that gives the chest an edge.
    Relief((0.062, 1.356, 0.082), (0.064, 0.052, 0.048), 0.008, mirror=True),
    Relief((0.058, 1.302, 0.084), (0.058, 0.016, 0.040), -0.004, mirror=True),
    # Sternum, between them.
    Relief((0.000, 1.368, 0.098), (0.016, 0.058, 0.024), -0.004),

    # Rectus abdominis: two columns either side of the linea alba, crossed by
    # the tendinous bands that make the blocks. The bands are what read as abs;
    # the columns alone are just a swollen belly.
    Relief((0.028, 1.170, 0.088), (0.034, 0.090, 0.044), 0.005, mirror=True),
    Relief((0.000, 1.160, 0.094), (0.010, 0.100, 0.032), -0.004),
    Relief((0.028, 1.238, 0.090), (0.040, 0.008, 0.034), -0.003, mirror=True),
    Relief((0.028, 1.196, 0.092), (0.040, 0.008, 0.034), -0.003, mirror=True),
    Relief((0.028, 1.150, 0.094), (0.038, 0.008, 0.032), -0.003, mirror=True),
    # Navel.
    Relief((0.000, 1.098, 0.096), (0.010, 0.013, 0.018), -0.006),

    # External oblique, wrapping the waist just above the hip.
    Relief((0.108, 1.100, 0.030), (0.040, 0.055, 0.060), 0.004, mirror=True),
    # Iliac crest. Moved out onto the skin: at x = 0.100 it sat 42 mm inside a
    # surface at 0.1425 with a 36 mm radius, so it never touched the body and
    # delivered 0.6 mm of the 4 mm it asked for.
    Relief((0.132, 0.978, 0.020), (0.030, 0.026, 0.070), 0.004, mirror=True),
    # Greater trochanter and the soft mass over it -- the widest point of the
    # hips, and the shelf the thigh leaves from. Same job at the hip that the
    # deltoid bed does at the shoulder.
    Relief((0.140, 0.912, -0.010), (0.040, 0.058, 0.062), 0.008, mirror=True),

    # Shoulder blades, and the furrow down the spine between them. The furrow
    # runs the length of the back, so it is long and shallow rather than deep.
    Relief((0.058, 1.360, -0.082), (0.052, 0.062, 0.040), 0.005, mirror=True),
    Relief((0.000, 1.240, -0.094), (0.014, 0.190, 0.034), -0.005),
    # Lumbar dimples, at the base of it. Moved out onto the skin for the reason
    # the iliac crest above was: at z = -0.088 they sat 35 mm inside a back that
    # is at -0.123 there and delivered exactly nothing.
    Relief((0.026, 0.986, -0.122), (0.016, 0.018, 0.026), -0.004, mirror=True),

    # Buttocks, with the cleft between them.
    #
    # The mass itself is in TORSO_STATIONS; what is left here is the shaping the
    # loft cannot do, because a loft's cross-section is one ellipse and a
    # backside is two. The crown of each is placed on the skin rather than under
    # it, so it reads at close to the amount it asks for.
    #
    # The crown sits at 0.888 rather than 0.906. A buttock's fullest point is
    # level with the pubic symphysis, roughly half stature, and the old height
    # put it up on the sacrum -- which is most of why the seat read as two lobes
    # stuck on the lower back with the legs starting underneath them.
    Relief((0.060, 0.870, -0.130), (0.062, 0.084, 0.052), 0.015, mirror=True),
    # The seat's outer quarter, over the gluteus medius. The crown above cannot
    # reach it and the thigh's relief is fading by there, so without it the two
    # met in a shallow band that ran diagonally out across each hip.
    Relief((0.098, 0.876, -0.098), (0.052, 0.066, 0.054), 0.009, mirror=True),
    # The cleft runs from the sacrum down, and it is long: cut only over the
    # crown it leaves the two masses merging into one below, which is what made
    # the seat read as a single pouch. It carries on between the thighs on its
    # own once the trunk ends, since nothing fills that gap.
    #
    # 46 mm across, not the 14 it asked for before. The torso is lofted at 48
    # segments, so its vertices are 15 mm apart around a ring here -- a feature
    # 28 mm wide had two of them to describe it and came back as a facet. The
    # depth is what makes a cleft read anyway; the width is set by the mesh.
    #
    # It runs 0.73 to 0.97, which is long, and the low end is the half that
    # matters: the trunk now fills the space between the thighs down to 0.772,
    # so without a cut that reaches there the two buttocks merge into one rounded
    # apron below the crotch however well the crowns above are shaped.
    Relief((0.000, 0.850, -0.126), (0.046, 0.120, 0.062), -0.020),
    # The gluteal fold is *not* here any more -- see `leg_relief`. Authored on
    # the trunk it landed at 0.862, which is the trunk's own lower edge, so it
    # cut a groove right along the seam where the thigh arrives and deepened the
    # step it was supposed to explain. A real fold is 80 mm lower than that, on
    # surface the trunk does not own.
]

# Head cross-sections, chin to crown. The jaw is narrower and pushed forward,
# the cranium wider and set back, which is most of what separates a head from
# an ellipsoid.
#
# Two things about the widths are deliberate. The widest point is the parietal
# eminence at 1.722, above and behind the ear -- not the cheekbone, and
# certainly not the eye line, which is where it used to sit and which is what
# made the skull read as an egg standing on its small end. And the profile is
# *finished* here rather than handed to the end cap still plunging.
#
# That second rule is the one the crown kept failing, and the reason is worth
# stating exactly because "the cap continues the slope it is given" is not the
# whole story. _cap_ring shapes its dome as half * (cos a + L sin a cos a) with
# L set from the incoming slope, and for a profile that arrives narrowing L is
# negative -- so the lean term *subtracts* radius at every angle, not just at
# the join. A cap handed a steep arrival is therefore pinched over its whole
# height, and the steeper the arrival the more pinched it is. The table used to
# run out at 1.772 still 5.6 cm wide and plunging at -1.1, leaving the cap to
# shed all 5.6 cm over 2.8 cm of height: measured dX/dh went -1.25, then -3.29
# in the next 5 mm band, and that corner is what read as a cone.
#
# So the table now carries the cranium up an ellipsoid centred on the eminence
# -- semi-axes 0.080 wide by 0.078 tall, which is very nearly hemispherical --
# and stops at 1.793, where only 3.3 cm of radius is left. What the cap does
# with the last 7 mm barely registers at that size, and CAP_HEAD_RISE closes it.
HEAD_STATIONS: list[tuple[float, float, float, float]] = [
    (1.558, 0.034, 0.040,  0.022),   # under the chin
    (1.576, 0.052, 0.062,  0.024),   # chin
    (1.598, 0.064, 0.077,  0.019),   # jaw, at the angle below the ear
    (1.622, 0.072, 0.086,  0.012),
    (1.648, 0.077, 0.091,  0.006),   # zygomatic arch, widest of the face
    (1.674, 0.079, 0.093,  0.000),   # eye line
    (1.700, 0.080, 0.091, -0.006),   # brow and temple
    (1.722, 0.080, 0.087, -0.011),   # parietal eminence, widest of the skull
    (1.744, 0.077, 0.084, -0.015),
    (1.762, 0.069, 0.075, -0.017),
    (1.776, 0.058, 0.063, -0.018),
    (1.786, 0.046, 0.050, -0.019),
    (1.793, 0.033, 0.036, -0.019),
]

# Dome heights for the head loft's two ends -- (under the chin, crown) -- as a
# fraction of that end ring's smaller half-extent (see CAP_RISE). Both are
# oblate: a crown is half again wider than it is tall, and the underside of a
# jaw is flatter still.
#
# The crown value is no longer shaping the skull, only closing it. The table
# above finishes the dome and hands over 3.3 cm of radius at 1.793, so 0.21
# lands the pole at y = 1.800 -- which keeps the eye line halfway up the head,
# the proportion the whole face table is placed against.
CAP_HEAD_RISE = (0.50, 0.21)

# Face relief. Heights follow HEAD_STATIONS: the chin bottom is at 1.558, the
# mouth 1.605, the nose base 1.640, the eyes 1.678 and the brow 1.700. The front
# of the skull runs from z = 0.100 at mouth height to z = 0.095 at the eyes and
# z = 0.085 at the brow, so a feature meant to lie on the skin follows that.
#
# The order below is roughly the order a sculptor works in: the big planes of
# the skull first, then the features cut into them.
#
# Every radius here is at least twice the mesh spacing under it, and that is a
# hard constraint rather than a preference. The head loft samples about 3.5 mm
# apart around a ring near the face and 2.4 mm up it, so a nostril authored 6 mm
# across and 7 mm deep asks four vertices to describe a cliff: the triangles
# fold through each other and the nose comes back speckled. Relief is only ever
# as sharp as the surface carrying it, so a feature that will not read has to be
# widened and shallowed, not pushed harder.
HEAD_RELIEF: list[Relief] = [
    # Cheekbone, and the hollow under it. This pair does more than any single
    # feature to stop the head reading as an egg -- it is what puts a plane
    # change on the side of the face.
    Relief((0.056, 1.660, 0.052), (0.034, 0.020, 0.038), 0.005, mirror=True),
    Relief((0.050, 1.622, 0.058), (0.028, 0.022, 0.030), -0.004, mirror=True),
    # Temple, above it.
    Relief((0.070, 1.708, 0.028), (0.024, 0.026, 0.030), -0.004, mirror=True),
    # Jaw, from the angle below the ear forward to the chin.
    Relief((0.052, 1.594, 0.018), (0.030, 0.024, 0.044), 0.005, mirror=True),
    Relief((0.000, 1.574, 0.062), (0.022, 0.020, 0.024), 0.007, (0.0, 0.0, 1.0)),

    # Brow ridge, and the dip at the bridge of the nose between the two. The dip
    # is what separates a brow from a shelf.
    Relief((0.036, 1.700, 0.074), (0.032, 0.011, 0.026), 0.006, mirror=True),
    Relief((0.000, 1.696, 0.082), (0.011, 0.010, 0.016), -0.004),

    # Eye sockets. Carved first so the lids below can be raised back out of
    # them: an eyelid is the rim of a hollow, and without the hollow it is a
    # sausage lying on a cheek.
    Relief((0.036, 1.680, 0.078), (0.038, 0.024, 0.032), -0.014, mirror=True),
    # Upper and lower lids, arcing over and under the eyeball. Their crowns come
    # back out far enough to stand in front of the ball at the top and bottom,
    # which is what leaves an almond of it showing rather than a full circle,
    # and stop short of it at the centre so the cornea stays the most forward
    # point of the eye -- the thing that makes it read as wet and round rather
    # than as a bead pressed into clay.
    #
    # The gap between these two centres is what the opening actually is, and it
    # has to be wider than it looks: relief *adds*, so wherever the two falloffs
    # overlap the skin gets both. At 15 mm apart with y-radii of 9.5 and 8.5 mm
    # they overlapped across the whole aperture and pushed skin out over the
    # pupil -- the eye measured 12.8 x 7.4 mm against a palpebral fissure that
    # should be nearer 26 x 10, and no amount of moving the ball forward fixed
    # it because the lids closed over whatever the ball gained. 22 mm apart
    # leaves a band in the middle that neither lid reaches.
    Relief((0.038, 1.6875, 0.079), (0.030, 0.0095, 0.026), 0.011, mirror=True),
    Relief((0.038, 1.6705, 0.079), (0.028, 0.0090, 0.024), 0.010, mirror=True),
    # The crease above the upper lid, and the corners either side, which pinch
    # the opening into an almond rather than a slot.
    #
    # The two corners are not symmetric, and that is the skull's doing rather
    # than a choice. The cranium falls away fast on the temple side, so the skin
    # there is already behind the ball and the opening runs on past it: measured
    # from the eye's own axis the exposed cap reached -20 to +58 degrees, with
    # the 24-degree iris sitting hard against the medial end and bare sclera
    # filling the rest. Two eyes built that way both read as looking at the
    # nose. The lateral corner is therefore wider, stronger and set 4 mm further
    # in than its medial twin, which brings the opening back to -20..+38.
    Relief((0.038, 1.6980, 0.072), (0.026, 0.0075, 0.022), -0.004, mirror=True),
    Relief((0.017, 1.6775, 0.076), (0.008, 0.009, 0.016), 0.004, mirror=True),
    Relief((0.057, 1.6795, 0.070), (0.012, 0.009, 0.016), 0.005, mirror=True),

    # Nose, in four parts that overlap and therefore blend: the bridge running
    # down from the brow, the ball of the tip, the wings either side of it and
    # the nostrils cut up into the underside. The bridge and tip push along +Z
    # rather than along the normal, because the skull is already curving away
    # under them and the normal would carry the nose off at an angle.
    Relief((0.000, 1.686, 0.086), (0.013, 0.030, 0.024), 0.008, (0.0, 0.0, 1.0)),
    Relief((0.000, 1.654, 0.094), (0.014, 0.017, 0.022), 0.012, (0.0, 0.0, 1.0)),
    Relief((0.015, 1.646, 0.090), (0.011, 0.011, 0.018), 0.007, mirror=True),
    Relief((0.011, 1.6395, 0.0945), (0.0075, 0.0095, 0.0155), -0.0048, mirror=True),

    # Mouth. Two lips with the line between them cut in, plus the philtrum above
    # and the crease under the lower lip; the lips alone read as a single blob.
    Relief((0.000, 1.613, 0.096), (0.026, 0.008, 0.020), 0.005),
    Relief((0.000, 1.600, 0.096), (0.024, 0.009, 0.020), 0.005),
    Relief((0.000, 1.607, 0.100), (0.028, 0.0055, 0.016), -0.0045),
    Relief((0.000, 1.625, 0.098), (0.008, 0.009, 0.014), -0.002),
    Relief((0.000, 1.589, 0.094), (0.018, 0.008, 0.018), -0.003),
    # Nasolabial folds, from the nose wings down past the mouth corners.
    Relief((0.024, 1.612, 0.086), (0.010, 0.022, 0.020), -0.003, mirror=True),

    # Back of the skull: an occiput and the hollow under it at the neck, so the
    # profile is not a plain arc from crown to shoulders.
    Relief((0.000, 1.706, -0.076), (0.052, 0.038, 0.028), 0.005),
    Relief((0.000, 1.640, -0.062), (0.040, 0.026, 0.026), -0.004),
]

# The ear: a thin blade swept from front to back, then given its form by relief.
#
# The sweep runs backward, not upward, and that is the whole design. Swept up
# the Y axis every cross-section sits at one distance from the midline, so the
# blade is a plane parallel to the side of the skull -- and then it can either
# be pushed out far enough to stand proud, leaving a slot all round it where it
# has left the head, or pulled in far enough to attach, leaving a flat plate
# half sunk in the skull. That trade is what the old vertical ear kept losing:
# it was set to attach, and read as a plate. Sweeping backward instead lets the
# path move *outward* as it goes, so the front root is buried under the temple
# and the back edge stands 10 mm clear -- an auriculocephalic angle of about 16
# degrees, which is the thing the eye actually reads as an ear.
#
# With this axis basis_for() gives u across the blade and v up it, so the two
# half-extents are the ear's thickness and its half height. The reference is
# passed explicitly rather than left to the automatic choice: the path leans,
# and a frame that switched part way along would swap those two meanings.
#
# The path is level -- every station at EAR_Y -- and that is worth more than it
# looks. With the axis in the XZ plane, basis_for hands back v = +Y exactly, at
# every station, so half_v is the ear's half height and stays that way. Letting
# the path rise even 6 mm between two stations turns the axis 43 degrees out of
# plane, and the cross-section there tips with it: the back of the helix came
# out as a twisted spike. Whatever asymmetry the outline needs -- the lobe hangs
# lower at the front than the back -- comes from EAR_RELIEF, which cannot rotate
# a frame by construction.
#
# Left ear (x > 0); add_ear mirrors it. (centre, half-thickness, half-height).
EAR_Y = 1.6695
EAR_STATIONS: list[tuple[Vec3, float, float]] = [
    ((0.0715, EAR_Y,  0.0140), 0.0040, 0.0115),   # root, under the temple
    ((0.0780, EAR_Y,  0.0060), 0.0052, 0.0235),   # at the skin, by the tragus
    ((0.0818, EAR_Y, -0.0020), 0.0052, 0.0285),   # tallest
    ((0.0828, EAR_Y, -0.0100), 0.0050, 0.0250),
    ((0.0808, EAR_Y, -0.0170), 0.0042, 0.0150),   # back of the helix
]

# Sweep direction, and the roll reference for its frame. Kept next to the
# stations because changing one without the other is what silently swaps the
# blade's thickness for its height.
EAR_REFERENCE: Vec3 = (0.0, 1.0, 0.0)

EAR_RELIEF: list[Relief] = [
    # Concha: the bowl in the middle. The one feature on an ear that has to bite
    # deep -- everything else is a ridge standing around it, and without the
    # bowl to stand around they read as scratches on a plate.
    Relief((0.0872, EAR_Y - 0.0020,  0.0000), (0.0080, 0.0115, 0.0100), -0.0075, mirror=True),
    # Helix: the rim rolled around the top and back of the outline, in three
    # overlapping swells because the rim follows an arc and one axis-aligned
    # ellipsoid cannot. They overlap on purpose: relief adds, so they blend into
    # a single ridge instead of meeting at the seams a union would leave.
    Relief((0.0845, EAR_Y + 0.0170,  0.0020), (0.0070, 0.0100, 0.0090), 0.0040, mirror=True),
    Relief((0.0862, EAR_Y + 0.0150, -0.0075), (0.0070, 0.0100, 0.0090), 0.0045, mirror=True),
    Relief((0.0866, EAR_Y + 0.0040, -0.0140), (0.0068, 0.0120, 0.0070), 0.0045, mirror=True),
    # Antihelix, the inner ridge between bowl and rim.
    Relief((0.0872, EAR_Y + 0.0075, -0.0060), (0.0062, 0.0085, 0.0062), 0.0040, mirror=True),
    # Tragus, the flap in front of the canal.
    Relief((0.0828, EAR_Y - 0.0055,  0.0060), (0.0055, 0.0070, 0.0055), 0.0040, mirror=True),
    # Lobe, hanging free below the bowl.
    Relief((0.0812, EAR_Y - 0.0215,  0.0010), (0.0070, 0.0090, 0.0100), 0.0035, mirror=True),
]

# The band over which the surface hands over from the spine chain to the head.
#
# A head is one rigid lump of bone: turn it and the chin, jaw and skull all go
# with it, unchanged. So the handover has to be *finished* by the underside of
# the chin -- the lowest ring of HEAD_STATIONS -- and every ring above it weighted
# to the head alone. Run the handover up through the face instead and the jaw
# ends up mostly driven by the neck, so turning the head shears the chin sideways
# and stretches the mouth: a rubber face on a skeleton that has no jaw joint.
#
# That puts the whole blend on the neck, which is where it belongs and what the
# neck's own six centimetres are for. The bottom is a little under the neck joint
# so the throat still follows the chest.
HEAD_BLEND_BOTTOM = 1.498
HEAD_BLEND_TOP = 1.558

# Fraction of the surface *at* a joint that follows that joint rather than its
# parent. 0.5 splits evenly and gives the most natural bend; lower values stop a
# heavy segment being dragged around by a small child joint -- the shoulders
# should not swing with the neck.
JOINT_SHARE: dict[str, float] = {
    "spine": 0.40,
    "chest": 0.40,
    "neck": 0.25,
    "clavicle.L": 0.30,
    "clavicle.R": 0.30,
}

# How far along a bone the handover to the neighbouring joint extends, as a
# fraction of its length. The middle of the span stays rigid to its own bone.
BLEND_SPAN = 0.32


def _joint_radii() -> dict[str, float]:
    """Half-width of the surface passing each joint.

    This is not decoration: it is what decides how fast a handover is allowed to
    ramp, so handover_ramp can spend the blend where the geometry has room for
    it. Read back out of the tables that already describe those surfaces rather
    than written out again, so the two cannot drift apart.
    """
    # The torso is a loft rather than a chain, so its sections are named by
    # height instead of by joint. Half-depths from TORSO_STATIONS at the height
    # of each spine joint, since a spine bends fore and aft far more than it
    # bends sideways.
    radii = {"hips": 0.104, "spine": 0.095, "chest": 0.108, "neck": 0.065,
             "head": 0.057}

    for _sign, chain in LIMB_CHAINS:
        for joint, radius, _flatten, _group, _bulge in chain:
            radii[joint] = radius

    for side in ("L", "R"):
        # Both ends of the palm sweep, which is what covers these two.
        radii[f"palm.{side}"] = 0.040
        radii[f"toe.{side}"] = 0.030

        for name, radius in FINGER_RADII.items():
            for segment in ("", "2", "3"):
                radii[f"{name}{segment}.{side}"] = radius

    return radii


JOINT_RADIUS: dict[str, float] = _joint_radii()

# Stand-in for a joint the table above misses. Deliberately large: handover_ramp
# degrades to a straight line as the radius grows, and a straight line is the
# safe way to be wrong here -- gentler than any ramp the geometry rules out.
DEFAULT_JOINT_RADIUS = 1.0

# Eyes form a second submesh with its own material, so the model exercises
# multi-mesh / multi-material loading. They sit *inside* the sockets HEAD_RELIEF
# carves, deep enough that the lids overlap them top and bottom and the skull
# hides their sides; only the front of the ball is ever visible.
#
# The depth is the one number here that has to be measured rather than guessed,
# because the skin is a continuous surface with no hole in it -- what reads as
# the eye is whatever part of the ball stands in front of the socket floor. It
# is a balance between two failures either side of it. Too far forward and the
# ball is a white bead glued to the cheek that breaks the brow's silhouette in
# profile; too far back and the lids close over it. This sat at 0.0575 for a
# long time on the theory that it left a 16 x 6 mm opening, and it did not: the
# aperture measured 12.8 x 7.4 mm, with barely a tenth of the ball's frontal
# disc visible. A palpebral fissure is nearer 26 x 10.
#
# 0.0600 leaves the cornea 7 mm proud of the socket floor and measures 20.6 x
# 11.1 mm, against a socket rim that runs z = 0.080 at the brow and 0.085 at the
# cheekbone -- so the ball still sits behind the rim, as one does.
#
# Measure it rather than judging by eye from the front, which is the one angle
# at which a buried eye still looks plausible: cast rays along -Z over the
# ball's frontal disc and ask, for each, whether the ball or the skin is in
# front. The lids are the other half of the answer, so a change here usually
# wants a matching one in HEAD_RELIEF.
EYE_CENTRES: tuple[Vec3, Vec3] = ((0.038, 1.679, 0.0600), (-0.038, 1.679, 0.0600))
EYE_RADIUS = 0.0135

# Around a limb tube. This used to be 16, on the reasoning below that a limb
# carries no relief and so needs far less sampling than a lofted head does.
# That reasoning was about static detail and it was right about static detail.
# It is wrong about deformation: once the body is welded into one skin and posed
# (see tools/weld_body.py and shaders/compute/DeltaMush.comp), a joint has to
# fold across the vertices that span it, and at 16 segments and 5 subdivisions a
# knee had a median edge of 41 mm -- two or three rings across the whole joint,
# which is not enough geometry to crease with no matter what deforms it.
RADIAL_SEGMENTS = 28
# Rings of the rounded dome closing each end of a loft.
CAP_RINGS = 3
# Height of that dome as a fraction of the end ring's smaller half-extent. 0.95
# is very nearly a hemisphere, which is what the end of a limb or a foot wants.
# A skull crown is not: it is an oblate dome, half again wider than it is tall,
# and closing it with a hemisphere adds 5 cm of height that has to come out of
# the cranium somewhere. add_loft takes a value per end so the head can pass
# something shallower.
CAP_RISE = 0.95
# Lower bound on the dome's opening lean -- see _cap_ring for why -0.765 is the
# point where the shape stops being a dome.
CAP_LEAN = -0.6
SPHERE_RINGS = 12
SPHERE_SEGMENTS = 16
EYE_RINGS = 9
EYE_SEGMENTS = 13
# Digits. Each is one sweep of DIGIT_SEGMENTS-sided rings rather than two tubes
# and three spheres; at ten digits a body that swap is worth about 3000
# vertices, which is roughly what the palm relief and the face cost.
# 12 was enough for a bare tapered sweep and is not enough for one carrying a
# nail and two rows of flexion creases: at 12 a 19 mm finger is sampled every
# 5 mm around, and an 8 mm nail is three vertices across, so the plate averaged
# out to nothing and only its cuticle groove survived. 18 puts it at six, which
# is what makes the nail a form rather than a smudge.
DIGIT_SEGMENTS = 18
PALM_SEGMENTS = 24
# ...and both are resampled before the relief pass, for the reason the lofts
# are: a nail is 12 mm long and a palm crease 4 mm wide, against authored
# stations two centimetres apart.
DIGIT_SUBDIVISIONS = 4
PALM_SUBDIVISIONS = 4
FOOT_SUBDIVISIONS = 8
# The foot carries as much relief as anything on the body outside the face --
# two malleoli, an Achilles, five extensor cords, the metatarsal heads and the
# furrows between them -- and it was sampled like a limb, which carries none.
# At 28 segments the ball's ring spaced vertices 6.6 mm apart while a tendon is
# 11 mm wide, so every cord on the dorsum came out as a facet rather than a
# cord and the whole forefoot read as hatched. Its own count, for the same
# reason the palm has one.
FOOT_SEGMENTS = 44
# A finger is wider across the hand than it is deep through it.
DIGIT_FLATTEN = 0.86
# Fingernail plate, as fractions of the finger radius and of the last phalanx.
#
# NAIL_WIDTH was 0.80 of the radius, which is 0.80 of the *half*-width: a plate
# 1.6 finger-radii across, wrapping most of the way round the fingertip. A real
# nail covers a little over half the width of the finger it sits on. At 0.55 it
# does, and the flesh either side of it is what a nail fold is.
NAIL_WIDTH = 0.55
NAIL_LENGTH = 0.34
NAIL_RISE = 0.0016
# Depth of the fold over a knuckle. Also what separates one phalanx from the
# next now that there is no sphere sitting between them.
KNUCKLE_CREASE = 0.0019
# Depth of a palmar flexion crease, and the rise of the pad between two of them.
# Deeper than the dorsal creases: on the back of a finger the skin only bunches,
# on the front it folds, and the fold is sharp enough to catch light along its
# whole length.
FLEXION_CREASE = 0.0024
DIGIT_PAD = 0.0011
# A toe is a coarser form than a finger and a fifth of the size, so it neither
# needs nor can carry the finger's ring count -- but two stations and a cone was
# too few to waist one at its joint or round its tip.
TOE_SEGMENTS = 14
TOE_SUBDIVISIONS = 3
# A toe is very slightly taller than it is wide; a finger is markedly wider than
# it is deep.
TOE_FLATTEN = 1.04
# The toenail is a quarter the area of a fingernail and only the hallux's is
# ever more than a few vertices across, so the plate is authored shallower and
# the groove around it proportionally deeper -- for the same reason the
# fingernail's is.
TOENAIL_RISE = 0.0011

# The interdigital web: how far forward of the ball the toe bases stay merged,
# and the distance over which that merge decays into five separate shafts.
#
# Its absence is the whole "the toes are tubed and disjoint from the foot"
# reading, and the cause is not the 2.5 mm overlap TOES is packed at -- it is
# that the overlap is *constant*. Five cylinders held a fixed distance apart
# union into five cylinders: the cleft between two of them is exactly as deep at
# the ball as it is at the tip, so every toe is a free digit over its whole
# visible length and the row reads as sausages laid on a block. A real toe is
# free for roughly its distal half and its base is buried in a continuous
# forefoot.
#
# Widening the base rather than moving the centres is what builds that web, and
# it builds it out of the union already there. Two circles overlapping by 9 mm
# meet in a shallow groove; the same two overlapping by 2.5 mm meet in a cleft;
# a radius that falls from the first to the second over TOE_WEB_SPAN is a web.
# Measured between the middle two toes, the notch runs 1.6 mm deep at the base
# against 3.1 mm out on the shaft, so the row is one mass where it leaves the
# foot and five toes at the tips with no extra surface in between.
#
# It also fixes the join to the foot, which was the same failure one form over:
# a toe tube crossing the forefoot's end cap at a few degrees is the
# near-tangential union the limb blobs taught, and it came out as the crinkled
# rim across the front of the dorsum. A base 40% wider cuts deep instead.
#
# The little toe's tip sits at the far end of the decay, so it never fully
# separates. That is correct rather than a shortfall: a fifth toe is a bump on
# the side of a foot, not a finger.
TOE_WEB_CREST = 0.012
TOE_WEB_SPAN = 0.018
# Extra half-width and half-height at the base, as fractions of the toe radius.
# Four times as much across as up, because the two directions are doing
# different jobs: the width is what closes the cleft between neighbours, while
# height only fattens a toe on its own. The vertical share is applied as a lift
# of the centre *and* of the half-extent together, so a flared base grows upward
# into a metatarsal head and leaves the sole line exactly where TOES put it --
# the underside of a forefoot is a weight-bearing pad and is flat.
TOE_WEB_SPREAD = 0.42
TOE_WEB_RISE = 0.10

# The lofted surfaces carry the relief pass, so they are sampled far more finely
# than a limb tube: a displacement is only as smooth as the mesh under it, and
# an eye socket cut into a 16-segment ring is a dent with corners. Stations come
# from resampling the authored tables, which stay short enough to read.
#
# HEAD_FRONT_BIAS bunches the ring samples toward +Z. Spacing them evenly spends
# as many on the back of a skull as on the face, and the back of a skull is a
# plain dome. At 0.55 the face is sampled a little over three times as densely
# as the occiput for no extra triangles at all.
# Raising TORSO_SUBDIVISIONS alone samples the trunk finely up its axis and
# leaves it coarse around: at 32 the chest ring was still 28 mm a side, which is
# the direction a spine twist actually shears. Both, or neither.
TORSO_SEGMENTS = 48
# Raised from 4 for the same reason as LIMB_SUBDIVISIONS: the spine, the hips
# and the shoulders all fold the trunk, and the trunk was the coarsest surface
# on the body by area -- 15% of its triangles carried 80% of its skin.
TORSO_SUBDIVISIONS = 10
HEAD_SEGMENTS = 64
HEAD_SUBDIVISIONS = 10
HEAD_FRONT_BIAS = 0.55
EAR_SEGMENTS = 18

# Ambient occlusion. Strength scales the accumulated occlusion before it is
# subtracted; the floor stops deep creases going fully black, which reads as a
# hole rather than a shadow.
AO_STRENGTH = 1.35
AO_FLOOR = 0.18
# Occlusion per metre of carved relief. The capsule set is convex and so cannot
# represent a hollow at all, and a hollow is the one thing occlusion has to
# get right: an eye socket without a shadow in it is a dent, not an eye.
CAVITY_DENSITY = 22.0

# Detail-map repeats per metre of surface, used to scale limb UVs. Spheres keep
# plain 0..1 coordinates because the eye texture is placed by UV.
DETAIL_DENSITY = 6.0


def sub(a: Vec3, b: Vec3) -> Vec3:
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a: Vec3, b: Vec3) -> Vec3:
    return (a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0])


def dot(a: Vec3, b: Vec3) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def closest_on_segment(point: Vec3, a: Vec3, b: Vec3) -> Vec3:
    axis = sub(b, a)
    length_sq = dot(axis, axis)
    if length_sq < 1e-12:
        return a

    t = max(0.0, min(1.0, dot(sub(point, a), axis) / length_sq))

    return (a[0] + axis[0] * t, a[1] + axis[1] * t, a[2] + axis[2] * t)


def normalise(v: Vec3) -> Vec3:
    length = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    if length < 1e-9:
        return (0.0, 1.0, 0.0)
    return (v[0] / length, v[1] / length, v[2] / length)


def basis_for(axis: Vec3, reference: Vec3 | None = None) -> tuple[Vec3, Vec3]:
    """Two unit vectors u, v with u x v == axis (right-handed).

    The reference decides how the frame is rolled about the axis. Picked
    automatically it has to switch near the poles, and a swept path that drifts
    across the switch gets a frame that flips part-way along -- which silently
    swaps which of a station's two half-extents is width and which is thickness.
    A caller whose path leans (the ear) passes its own reference instead, so the
    frame is stable over the whole sweep and the path is free to tilt.
    """
    if reference is None:
        reference = (0.0, 0.0, 1.0) if abs(axis[1]) > 0.99 else (0.0, 1.0, 0.0)
    u = normalise(cross(reference, axis))
    v = normalise(cross(axis, u))
    return u, v


def smoothstep(t: float) -> float:
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def ring_angles(segments: int, front_bias: float = 0.0) -> list[float]:
    """Angles around a loft ring, optionally bunched toward the front (+Z).

    theta = phi - bias * sin(phi) compresses the step near phi = 0 and stretches
    it at the back. It stays monotonic for bias < 1 and is exactly periodic, so
    the ring still closes on itself and the seam needs no special case.
    """
    return [phi - front_bias * math.sin(phi)
            for phi in (2.0 * math.pi * s / segments for s in range(segments))]


def resample_stations(stations: list[tuple[float, ...]],
                      subdivisions: int) -> list[tuple[float, ...]]:
    """Subdivides a cross-section table with a Catmull-Rom spline.

    The relief pass needs a much finer surface than a dozen hand-written
    cross-sections give it, but writing out sixty of them by hand would make the
    silhouette impossible to adjust. The spline passes through every authored
    station, so the table still says exactly what the shape is.

    The first and last come through untouched, since they anchor seams -- the
    head loft starts where the torso ends, and moving either separates them.
    """
    if subdivisions <= 1:
        return stations

    # Repeating the ends gives the spline the tangents it needs there without
    # inventing control points outside the authored range.
    padded = [stations[0]] + list(stations) + [stations[-1]]

    resampled: list[tuple[float, ...]] = []

    for index in range(len(stations) - 1):
        p0, p1, p2, p3 = padded[index:index + 4]

        for step in range(subdivisions):
            t = step / subdivisions
            resampled.append(tuple(
                0.5 * (2.0 * b
                       + (c - a) * t
                       + (2.0 * a - 5.0 * b + 4.0 * c - d) * t * t
                       + (3.0 * b - 3.0 * c + d - a) * t * t * t)
                for a, b, c, d in zip(p0, p1, p2, p3)))

    resampled.append(stations[-1])

    return resampled


def resample_swept(stations: list[tuple[Vec3, float, float]],
                   subdivisions: int) -> list[tuple[Vec3, float, float]]:
    """resample_stations for a swept path, whose centre is a vector.

    Same reason as the lofts: relief is only as smooth as the mesh carrying it,
    and a palm crease is 4 mm wide against hand-written stations 20 mm apart --
    it lands between them and does not exist at all. Flattening the centre into
    the tuple lets the same spline do the work.
    """
    flat = [(c[0], c[1], c[2], half_u, half_v) for c, half_u, half_v in stations]

    return [((s[0], s[1], s[2]), s[3], s[4])
            for s in resample_stations(flat, subdivisions)]


def expand_relief(features: list[Relief]) -> list[Relief]:
    """Adds the mirrored twin of every feature marked for it."""
    expanded: list[Relief] = []

    for feature in features:
        expanded.append(feature)

        if feature.mirror:
            centre = (-feature.centre[0], feature.centre[1], feature.centre[2])
            direction = feature.direction
            if direction is not None:
                direction = (-direction[0], direction[1], direction[2])

            frame = feature.frame
            if frame is not None:
                # Negating x on each axis reflects the frame with the body. It
                # also flips its handedness, which does not matter: the frame is
                # only ever used to measure distance along three directions.
                frame = tuple((-a[0], a[1], a[2]) for a in frame)

            expanded.append(feature._replace(centre=centre, direction=direction,
                                             frame=frame, mirror=False))

    return expanded


def relief_falloff(position: Vec3, feature: Relief) -> float:
    """How strongly a feature acts at a point, 1 at its centre and 0 outside.

    (1 - d^2)^2 reaches zero in value *and* slope at the boundary, so a feature
    fades into the surrounding surface instead of ending at a step -- which
    would put back exactly the ridge this whole approach exists to avoid.
    """
    offset = sub(position, feature.centre)

    if feature.frame is not None:
        offset = (dot(offset, feature.frame[0]),
                  dot(offset, feature.frame[1]),
                  dot(offset, feature.frame[2]))

    spread = sum((offset[axis] / feature.radii[axis]) ** 2 for axis in range(3))

    if spread >= 1.0:
        return 0.0

    return (1.0 - spread) ** 2


# Deferred until the vector helpers above exist, since the digit layout is
# derived from the wrist frame rather than written out by hand.
extend_skeleton_with_digits()

JOINT_ORDER: list[str] = list(SKELETON)
JOINT_INDEX: dict[str, int] = {name: i for i, name in enumerate(JOINT_ORDER)}


def joint_share(joint: str) -> float:
    return JOINT_SHARE.get(joint, 0.5)


def joint_weights(joint: str) -> Weights:
    """Weights for a piece rigid to one joint, split between the bone arriving
    at it and the bone leaving it so the surface bends instead of creasing.

    What limb_weights returns at either end of a bone, without the span in
    between -- for geometry small enough to sit entirely at a joint, which after
    the limbs became continuous sweeps means the toes and nothing else.
    """
    parent = SKELETON[joint][0]
    if parent is None:
        return [(joint, 1.0)]

    share = joint_share(joint)

    return [(parent, 1.0 - share), (joint, share)]


def joint_radius(joint: str) -> float:
    return JOINT_RADIUS.get(joint, DEFAULT_JOINT_RADIUS)


def bone_length(joint_a: str, joint_b: str) -> float:
    axis = sub(SKELETON[joint_b][1], SKELETON[joint_a][1])

    return math.sqrt(dot(axis, axis))


def handover_ramp(distance: float, span: float, radius: float) -> float:
    """Falls from 1 at a joint to 0 `span` further along the bone.

    Not a smoothstep, and the difference is the whole reason a bent knee used to
    grow a hook on its inside. Skinning rotates the surface *about the joint*,
    so a ring `distance` away can only absorb rotation as fast as it sweeps
    around that joint -- and that rate is radius / (radius^2 + distance^2),
    highest at the joint itself and falling off as the inverse square beyond it.
    A smoothstep does the opposite: flat where the surface could take the most,
    steepest half a span out where it can take the least. It outran the surface
    from about 60 degrees at every joint on the body, and by half as much again
    at 90 -- so the crease line rotated backwards for a station or two and the
    fold turned inside out into a spur. That spur is what a seated figure used
    to hang off the back of each knee.

    An arctangent is the ramp whose slope *is* that sweep rate, so the handover
    is spent where there is room for it. Rescaled to reach 0 exactly at `span`
    it stays inside the budget to roughly 135 degrees at a knee or an elbow and
    100 at a finger knuckle, against the 90 the sit pose asks of a knee, the 105
    the run cycle peaks at, and the 85 a fist asks of a knuckle.
    """
    limit = math.atan(span / radius)

    return 1.0 - math.atan(distance / radius) / limit


def limb_weights(joint_a: str, joint_b: str, t: float) -> Weights:
    """Weights at parameter t along the bone running joint_a -> joint_b.

    Both ends must agree with the joint sphere they sit inside. If they do not,
    posing slides the limb out of its own joint: rotating an elbow would swing
    the forearm's base through the full angle while the sphere covering it moved
    only half as far, opening a visible seam. So t=0 reproduces the sphere at
    joint_a exactly, t=1 the sphere at joint_b, and the span between them stays
    rigid to joint_a.

    The ramp between those fixed ends is handover_ramp's, which needs the span
    in metres rather than in t -- what a surface can follow depends on how far it
    actually is from the joint, not on what fraction of a bone that happens to be.
    """
    parent = SKELETON[joint_a][0]

    length = bone_length(joint_a, joint_b)
    span = BLEND_SPAN * length

    weights: Weights = []

    leadIn = 0.0
    if parent is not None and t < BLEND_SPAN:
        leadIn = (1.0 - joint_share(joint_a)) * handover_ramp(t * length, span,
                                                              joint_radius(joint_a))
        weights.append((parent, leadIn))

    leadOut = 0.0
    if t > 1.0 - BLEND_SPAN:
        leadOut = joint_share(joint_b) * handover_ramp((1.0 - t) * length, span,
                                                       joint_radius(joint_b))
        weights.append((joint_b, leadOut))

    weights.append((joint_a, 1.0 - leadIn - leadOut))

    return weights


def chain_parameter(joints: list[str], point: Vec3) -> tuple[int, float]:
    """Which bone of a limb chain a point belongs to, and how far along it.

    By nearest bone rather than by cumulative distance along the chain: a limb
    bends, so the ring at the outside of an elbow is further along the polyline
    than the ring at the inside of the same cross-section, and splitting on
    distance would tilt every station near a joint.
    """
    best: tuple[float, int, float] | None = None

    for index in range(len(joints) - 1):
        a = SKELETON[joints[index]][1]
        b = SKELETON[joints[index + 1]][1]

        axis = sub(b, a)
        length_sq = dot(axis, axis)
        t = 0.0 if length_sq < 1e-12 else dot(sub(point, a), axis) / length_sq
        t = max(0.0, min(1.0, t))

        gap = sub(point, (a[0] + axis[0] * t, a[1] + axis[1] * t, a[2] + axis[2] * t))
        distance = dot(gap, gap)

        if best is None or distance < best[0]:
            best = (distance, index, t)

    return best[1], best[2]


def chain_weights(joints: list[str], point: Vec3) -> Weights:
    """Weights for a point on a limb chain, from where it falls along it.

    The same ramp limb_weights gives a single bone, which is what keeps the
    sweep continuous with the torso it grows out of at one end and the hand or
    foot at the other -- both were built against that ramp.
    """
    index, t = chain_parameter(joints, point)

    return limb_weights(joints[index], joints[index + 1], t)


def merge_weights(entries: Weights) -> Weights:
    """Sums duplicate joints so a blend never lists the same bone twice."""
    combined: dict[str, float] = {}
    for name, weight in entries:
        combined[name] = combined.get(name, 0.0) + weight

    return [(name, weight) for name, weight in combined.items() if weight > 1e-6]


def spine_weights(height: float) -> Weights:
    """Weights for a torso cross-section at the given height, by locating it on
    the spine chain and reusing the same ramp the limb sweeps use."""
    for joint_a, joint_b in SPINE_CHAIN:
        bottom = SKELETON[joint_a][1][1]
        top = SKELETON[joint_b][1][1]

        if height <= bottom:
            return limb_weights(joint_a, joint_b, 0.0)

        if height <= top:
            return limb_weights(joint_a, joint_b, (height - bottom) / (top - bottom))

    return limb_weights(*SPINE_CHAIN[-1], 1.0)


def head_weights(height: float) -> Weights:
    """Weights at a given height on the neck or the head.

    The spine chain's own answer, faded into the head across the blend band and
    replaced by it entirely above the chin. The chain does hand some weight to
    the head by itself, but only the half share every mid-limb joint gets -- the
    right rule for an elbow, and the wrong one for the last joint in a chain
    carrying a rigid skull.

    The neck and the jaw overlap for six centimetres, which is the one place on
    the body where two separate surfaces share a volume for any distance. Both
    call this, so they cannot disagree and drag one through the other.
    """
    if height >= HEAD_BLEND_TOP:
        return [("head", 1.0)]

    if height <= HEAD_BLEND_BOTTOM:
        return spine_weights(height)

    handover = smoothstep((height - HEAD_BLEND_BOTTOM) / (HEAD_BLEND_TOP - HEAD_BLEND_BOTTOM))

    below = [(name, weight * (1.0 - handover)) for name, weight in spine_weights(height)]

    return merge_weights(below + [("head", handover)])


# The torso asks the same question the head does, at every height. Kept as a
# name of its own because the call sites read better for it.
torso_weights = head_weights


class MeshBuilder:
    """Accumulates positions, normals, UVs, skin weights and triangles."""

    def __init__(self) -> None:
        self.positions: list[Vec3] = []
        self.normals: list[Vec3] = []
        self.uvs: list[tuple[float, float]] = []
        self.weights: list[Weights] = []
        # Baked ambient occlusion, filled in by bake_occlusion once the whole
        # body exists. 1 is fully open, 0 fully enclosed.
        self.occlusion: list[float] = []
        # Signed response to the driving joint's flex: positive swells (muscle
        # belly), negative draws in (skin fold). One channel covers both because
        # no vertex is ever both.
        self.flex_response: list[float] = []
        self.faces: list[tuple[int, int, int]] = []
        # Every relief feature actually applied, mirrors expanded. The occlusion
        # bake reads it back: a hollow shades itself, and it is the only thing
        # that knows where the hollows ended up.
        self.relief: list[Relief] = []
        # (name, material, first face, last face + 1) -- becomes one glTF
        # primitive, which Assimp in turn reports as one mesh.
        self.parts: list[tuple[str, str, int, int]] = []
        self._open_part: tuple[str, str, int] | None = None

    def begin_part(self, name: str, material: str) -> None:
        self.end_part()
        self._open_part = (name, material, len(self.faces))

    def end_part(self) -> None:
        if self._open_part is None:
            return

        name, material, start = self._open_part
        if len(self.faces) > start:
            self.parts.append((name, material, start, len(self.faces)))

        self._open_part = None

    def add_vertex(self, position: Vec3, normal: Vec3, uv: tuple[float, float],
                   weights: Weights, flex: float = 0.0) -> int:
        self.positions.append(position)
        self.normals.append(normalise(normal))
        self.uvs.append(uv)
        self.weights.append(weights)
        self.occlusion.append(1.0)
        self.flex_response.append(flex)
        return len(self.positions) - 1

    def add_quad(self, a: int, b: int, c: int, d: int) -> None:
        self.faces.append((a, b, c))
        self.faces.append((a, c, d))

    def apply_relief(self, first_vertex: int, features: list[Relief]) -> None:
        """Displaces everything added since first_vertex by a relief field.

        Applied to a whole piece at once rather than while it is being built,
        because a feature has to be free to straddle several rings -- a
        collarbone crosses four of them -- and because the surface has to exist
        before it can be pushed around.
        """
        expanded = expand_relief(features)
        self.relief += expanded

        for index in range(first_vertex, len(self.positions)):
            position = self.positions[index]

            shift = [0.0, 0.0, 0.0]

            for feature in expanded:
                strength = relief_falloff(position, feature)
                if strength == 0.0:
                    continue

                # Along the surface normal unless the feature names a direction.
                # Note this is the *authored* normal: taking it before anything
                # moves keeps features independent of the order they are listed
                # in, which is what lets them be read as a sculptor's pass list.
                push = feature.direction or self.normals[index]

                for axis in range(3):
                    shift[axis] += push[axis] * feature.amount * strength

            self.positions[index] = (position[0] + shift[0],
                                     position[1] + shift[1],
                                     position[2] + shift[2])

        self.recompute_normals(first_vertex)

    def recompute_normals(self, first_vertex: int) -> None:
        """Rebuilds normals from the faces for everything added since
        first_vertex.

        The relief pass moves the surface, so the normals the loft authored no
        longer describe it -- and displacement whose shading does not follow it
        is very nearly invisible, which would defeat the whole pass. Summing the
        unnormalised face normals weights each by its triangle's area and, on a
        consistently wound surface, reproduces the outward direction, so the
        winding self-check still passes afterwards.

        The sum is keyed on the **position, not the vertex**. Every ring closes
        with a repeated column -- one point carrying two indices, differing only
        in UV -- and each copy is touched only by the faces on its own side, so
        a per-vertex sum hands the same spot two different half-sided normals.
        That is invisible while a piece takes one relief pass, since it only
        shades the closing column slightly wrong. It is not invisible under two:
        the second pass displaces the two copies along those different normals
        and splits the column open. Measured on a toe once `ball_relief` was
        added, a 0.02 mm crack, twelve boundary edges, and a shell manifold3d
        rejects outright. Keying on the position restores what add_swept
        promises about that column, and it is the rule the engine's smoothing
        passes already use -- `buildWeldedIndices` maps every vertex to the
        point it is.
        """
        totals = [[0.0, 0.0, 0.0] for _ in range(len(self.positions) - first_vertex)]

        for a, b, c in self.faces:
            # Faces are appended with the vertices they use, so this selects
            # exactly the piece that was added last.
            if a < first_vertex or b < first_vertex or c < first_vertex:
                continue

            face = cross(sub(self.positions[b], self.positions[a]),
                         sub(self.positions[c], self.positions[a]))

            for corner in (a, b, c):
                total = totals[corner - first_vertex]
                for axis in range(3):
                    total[axis] += face[axis]

        # Exact equality rather than a tolerance: the copies are produced by the
        # same expression from the same station and are bit-identical until
        # something splits them, which is the state this exists to preserve. A
        # tolerance here would start merging points that are merely close, which
        # at a fingertip is most of the cap.
        shared: dict[Vec3, list[float]] = {}
        for offset, total in enumerate(totals):
            bucket = shared.setdefault(self.positions[first_vertex + offset],
                                       [0.0, 0.0, 0.0])
            for axis in range(3):
                bucket[axis] += total[axis]

        for offset in range(len(totals)):
            total = shared[self.positions[first_vertex + offset]]
            if dot(total, total) > 1e-20:
                self.normals[first_vertex + offset] = normalise(tuple(total))

    def add_swept(self, stations: list[tuple[Vec3, float, float]],
                  weights_for: "Callable[[Vec3], Weights]",
                  cap_start: bool = True, cap_end: bool = True,
                  segments: int = RADIAL_SEGMENTS,
                  reference: Vec3 | None = None,
                  shape: "Callable[[Vec3, Vec3], tuple[float, float]] | None" = None) -> None:
        """Sweeps elliptical cross-sections along an arbitrary path.

        add_loft only runs up Y, which suits a torso but not a foot: a foot
        sweeps forward along Z with a cross-section that is wide and flat rather
        than round. Each station is (centre, half-extent across, half-extent up),
        measured in the frame basis_for() builds from the local path direction.

        `shape` is given a station centre and an outward unit direction and
        returns (radial swell, flex response) for that spot on the ring. It is
        what lets a limb be muscled: a swelling that depends on which way the
        surface faces is the whole difference between a cross-section that reads
        as an arm and one that reads as a pipe. Callers that pass it should
        follow with recompute_normals, since a ring that is no longer an ellipse
        is no longer described by the ellipse normal below.
        """
        count = len(stations)

        rings: list[list[int]] = []
        frames: list[tuple[Vec3, Vec3, Vec3]] = []
        travelled = 0.0

        for index, (centre, half_u, half_v) in enumerate(stations):
            if index > 0:
                travelled += math.dist(centre, stations[index - 1][0])

            # Average the incoming and outgoing directions so the sweep turns
            # smoothly rather than kinking at each station.
            if index == 0:
                axis = normalise(sub(stations[1][0], centre))
            elif index == count - 1:
                axis = normalise(sub(centre, stations[index - 1][0]))
            else:
                before = normalise(sub(centre, stations[index - 1][0]))
                after = normalise(sub(stations[index + 1][0], centre))
                axis = normalise((before[0] + after[0], before[1] + after[1], before[2] + after[2]))

            u, v = basis_for(axis, reference)
            frames.append((axis, u, v))

            circumference = math.pi * (half_u + half_v)
            weights = weights_for(centre)

            ring: list[int] = []
            # segments + 1, not segments. The last entry repeats the first
            # exactly -- same position, same normal, same weights -- and differs
            # only in carrying u at the full circumference instead of at zero.
            # See the note beside the quad loop below for why that column exists.
            for s in range(segments + 1):
                theta = 2.0 * math.pi * (s % segments) / segments
                cos_t, sin_t = math.cos(theta), math.sin(theta)

                offset = (u[0] * cos_t * half_u + v[0] * sin_t * half_v,
                          u[1] * cos_t * half_u + v[1] * sin_t * half_v,
                          u[2] * cos_t * half_u + v[2] * sin_t * half_v)

                swell, flex = shape(centre, normalise(offset)) if shape else (0.0, 0.0)
                shaped = 1.0 + swell

                position = (centre[0] + offset[0] * shaped,
                            centre[1] + offset[1] * shaped,
                            centre[2] + offset[2] * shaped)

                # Ellipse normal in the local frame, carried back to world.
                normal = normalise((u[0] * cos_t / half_u + v[0] * sin_t / half_v,
                                    u[1] * cos_t / half_u + v[1] * sin_t / half_v,
                                    u[2] * cos_t / half_u + v[2] * sin_t / half_v))

                # Arc length along the path, exactly as add_loft measures it --
                # not the station index. Normalised, v ran 0..1.5 over a leg
                # however long the leg was, which is 1.8 per metre against the
                # torso's 6, so every limb sampled the skin maps at a third of
                # the trunk's density. That is not a subtle difference: the pore
                # noise came out stretched into streaks down each limb, and at
                # the hip the scale changed by a factor of three across the
                # seam, which reads as the leg being a different material from
                # the body. Measured, thigh triangles carried 0.31 of the median
                # texel density against the trunk's 0.85.
                uv = (s / segments * circumference * DETAIL_DENSITY,
                      travelled * DETAIL_DENSITY)

                ring.append(self.add_vertex(position, normal, uv, weights, flex))
            rings.append(ring)

        # No modulo, because the ring already carries the closing column.
        #
        # Wrapping with `% segments` closes the tube by sending the last quad
        # back to the vertex u starts at, so that one column of quads runs the
        # texture backwards across its entire width in a couple of centimetres.
        # It is a hard seam down every limb and it renders as the skin smeared
        # into streaks -- most visible across the crotch in a splayed pose, where
        # the seams of both thighs and the trunk arrive together. Measured, those
        # quads reached 50x the median UV density with everything else under 10x.
        # A repeated column costs one ring of vertices per station and removes it
        # completely.
        for r in range(count - 1):
            for s in range(segments):
                n = s + 1
                self.add_quad(rings[r][s], rings[r][n], rings[r + 1][n], rings[r + 1][s])

        if cap_start:
            self._cap_swept(rings[0], stations[0], frames[0], weights_for, False,
                            segments, 0.0)
        if cap_end:
            self._cap_swept(rings[-1], stations[-1], frames[-1], weights_for, True,
                            segments, travelled)

    def _cap_swept(self, ring: list[int], station: tuple[Vec3, float, float],
                   frame: tuple[Vec3, Vec3, Vec3],
                   weights_for: "Callable[[Vec3], Weights]", outward: bool,
                   segments: int, travelled: float = 0.0) -> None:
        """Rounded dome closing one end of a swept path.

        `travelled` is the arc length the sweep had reached at this end, so the
        dome's own UVs carry on from the tube's instead of restarting. Every cap
        on the body used to hand each of its vertices (0, 0), which is a whole
        dome sampling one texel of the skin maps: a flat, untextured patch with
        a hard edge where it meets the surface it caps. That is invisible on a
        cap that is buried and glaring on one that is not -- the thigh's cap
        rises 80 mm above the hip joint and about 15 mm of it stands proud of
        the trunk at the trochanter, which is exactly where a pale bar was
        showing on the flank. The head's crown is the same cap and the same bug.
        """
        centre, half_u, half_v = station
        axis, u, v = frame

        direction = 1.0 if outward else -1.0
        rise = 0.9 * min(half_u, half_v)
        weights = weights_for(centre)

        previous = ring

        for step in range(1, CAP_RINGS + 1):
            angle = (step / (CAP_RINGS + 1)) * (math.pi * 0.5)
            shrink = math.cos(angle)
            lift = direction * rise * math.sin(angle)

            current: list[int] = []
            for s in range(segments):
                theta = 2.0 * math.pi * s / segments
                cos_t, sin_t = math.cos(theta), math.sin(theta)

                position = (centre[0] + u[0] * cos_t * half_u * shrink + v[0] * sin_t * half_v * shrink + axis[0] * lift,
                            centre[1] + u[1] * cos_t * half_u * shrink + v[1] * sin_t * half_v * shrink + axis[1] * lift,
                            centre[2] + u[2] * cos_t * half_u * shrink + v[2] * sin_t * half_v * shrink + axis[2] * lift)

                normal = normalise((u[0] * cos_t * shrink / half_u + v[0] * sin_t * shrink / half_v + axis[0] * direction * math.sin(angle) / max(rise, 1e-5),
                                    u[1] * cos_t * shrink / half_u + v[1] * sin_t * shrink / half_v + axis[1] * direction * math.sin(angle) / max(rise, 1e-5),
                                    u[2] * cos_t * shrink / half_u + v[2] * sin_t * shrink / half_v + axis[2] * direction * math.sin(angle) / max(rise, 1e-5)))

                uv = (s / segments * math.pi * (half_u + half_v) * shrink * DETAIL_DENSITY,
                      (travelled + lift) * DETAIL_DENSITY)

                current.append(self.add_vertex(position, normal, uv, weights))

            for s in range(segments):
                n = (s + 1) % segments
                if outward:
                    self.add_quad(previous[s], previous[n], current[n], current[s])
                else:
                    self.add_quad(previous[s], current[s], current[n], previous[n])

            previous = current

        apex = self.add_vertex((centre[0] + axis[0] * direction * rise,
                                centre[1] + axis[1] * direction * rise,
                                centre[2] + axis[2] * direction * rise),
                               (axis[0] * direction, axis[1] * direction, axis[2] * direction),
                               (0.0, (travelled + direction * rise) * DETAIL_DENSITY),
                               weights)

        for s in range(segments):
            n = (s + 1) % segments
            if outward:
                self.faces.append((apex, previous[s], previous[n]))
            else:
                self.faces.append((apex, previous[n], previous[s]))

    def add_loft(self, stations: list[tuple[float, float, float, float]],
                 weights_for: "Callable[[float], Weights]",
                 segments: int = RADIAL_SEGMENTS, front_bias: float = 0.0,
                 cap_rise: tuple[float, float] = (CAP_RISE, CAP_RISE),
                 cap_rings: int = CAP_RINGS) -> None:
        """Lofts elliptical cross-sections up the Y axis and caps both ends.

        Each station is (height, half-width X, half-depth Z, Z centre). This
        exists because the torso and head are continuous forms: building them
        from tubes and joint spheres leaves the surface visibly lumpy no matter
        how the radii are tuned.
        """
        angles = ring_angles(segments, front_bias)

        rings: list[list[int]] = []
        slopes: list[tuple[float, float]] = []
        travelled = 0.0

        for index, (height, half_x, half_z, offset_z) in enumerate(stations):
            if index > 0:
                previous = stations[index - 1]
                travelled += math.dist((0.0, height, offset_z),
                                       (0.0, previous[0], previous[3]))

            # The surface leans wherever the profile widens or narrows, so the
            # normal has to account for that slope or the shading bands at every
            # station.
            slope_x, slope_z = 0.0, 0.0
            if index + 1 < len(stations):
                ahead = stations[index + 1]
                rise = ahead[0] - height
                if rise > 1e-6:
                    slope_x = (ahead[1] - half_x) / rise
                    slope_z = (ahead[2] - half_z) / rise
            if index > 0:
                behind = stations[index - 1]
                rise = height - behind[0]
                if rise > 1e-6:
                    back_x = (half_x - behind[1]) / rise
                    back_z = (half_z - behind[2]) / rise
                    slope_x = back_x if index + 1 == len(stations) else (slope_x + back_x) * 0.5
                    slope_z = back_z if index + 1 == len(stations) else (slope_z + back_z) * 0.5

            circumference = math.pi * (half_x + half_z)
            weights = weights_for(height)
            slopes.append((slope_x, slope_z))

            ring: list[int] = []
            # segments + 1: the closing column, repeating the first vertex with u
            # at the full circumference. See the quad loop below.
            for s in range(segments + 1):
                theta = angles[s % segments]
                cos_t, sin_t = math.cos(theta), math.sin(theta)

                # Z takes the cosine, not X: the ring basis has to be
                # right-handed about +Y or every quad below winds inward and the
                # whole form renders inside out.
                position = (sin_t * half_x, height, offset_z + cos_t * half_z)

                # An ellipse's outward normal is (x/half_x^2, z/half_z^2), tilted
                # back by however fast the profile is opening out.
                normal = normalise((sin_t / half_x,
                                    -(sin_t * sin_t * slope_x + cos_t * cos_t * slope_z),
                                    cos_t / half_z))

                uv = (s / segments * circumference * DETAIL_DENSITY,
                      travelled * DETAIL_DENSITY)

                ring.append(self.add_vertex(position, normal, uv, weights))
            rings.append(ring)

        # No modulo: the ring carries its own closing column. See add_loft.
        for r in range(len(rings) - 1):
            for s in range(segments):
                n = s + 1
                self.add_quad(rings[r][s], rings[r][n], rings[r + 1][n], rings[r + 1][s])

        self._cap_ring(rings[0], stations[0], slopes[0], weights_for, True, angles,
                       cap_rise[0], cap_rings, 0.0)
        self._cap_ring(rings[-1], stations[-1], slopes[-1], weights_for, False, angles,
                       cap_rise[1], cap_rings, travelled)

    def _cap_ring(self, ring: list[int], station: tuple[float, float, float, float],
                  slope: tuple[float, float],
                  weights_for: "Callable[[float], Weights]", downward: bool,
                  angles: list[float], rise_scale: float = CAP_RISE,
                  rings_count: int = CAP_RINGS, travelled: float = 0.0) -> None:
        """Closes a loft end with a rounded dome.

        Fanning the ring straight to a single apex would make a cone, which on
        the head reads as a pointed skull however carefully the stations below
        it are tuned. Following a quarter ellipse instead gives a round crown.

        A plain quarter ellipse leaves the ring travelling straight up, though,
        while the loft arrives at it already narrowing fast -- so the crown
        carried a hard crease right around it. The extra sin*cos term below
        starts the dome off at whatever slope the last station had; it still
        reaches zero radius at the pole, so nothing else changes. This was
        invisible until the relief pass started deriving normals from the faces:
        before that the authored normals quietly shaded over it.
        """
        height, half_x, half_z, offset_z = station

        direction = -1.0 if downward else 1.0
        rise = rise_scale * min(half_x, half_z)
        weights = weights_for(height)

        # Matching the incoming slope means dr/dh at the ring, and the dome
        # covers `rise` of height while the radius falls from half to zero.
        #
        # Clamped to CAP_LEAN, and that bound is not arbitrary. With the lean at
        # L the dome's radius runs half * (cos a + L sin a cos a) against a
        # height of rise * sin a, so |dr/dh| at the ring, at 45 degrees and at
        # 67.5 degrees is L, 1 and 2.41 + 1.85 L in units of half/rise. Below
        # L = -0.765 the middle of those is no longer the largest, the profile
        # stops steepening on its way to the pole -- and a dome whose slope
        # *shallows* as it closes is a spike. That is exactly what the head hit:
        # its stations used to arrive at the cap still narrowing at -1.8, the
        # lean clamped at -0.9, and the crown came out pointed. Leaving margin
        # at -0.6 makes the geometry unable to express that shape at all.
        def lean_for(slope_value: float, half: float) -> float:
            return max(CAP_LEAN, min(0.9, direction * slope_value * rise / max(half, 1e-6)))

        tangent_x = lean_for(slope[0], half_x)
        tangent_z = lean_for(slope[1], half_z)

        previous = ring

        for step in range(1, rings_count + 1):
            angle = (step / (rings_count + 1)) * (math.pi * 0.5)
            shrink = math.cos(angle)
            lean = math.sin(angle) * math.cos(angle)

            shrink_x = max(0.0, shrink + tangent_x * lean)
            shrink_z = max(0.0, shrink + tangent_z * lean)

            level = height + direction * rise * math.sin(angle)

            circumference = math.pi * (half_x * shrink_x + half_z * shrink_z)

            current: list[int] = []
            for s, theta in enumerate(angles):
                cos_t, sin_t = math.cos(theta), math.sin(theta)

                position = (sin_t * half_x * shrink_x, level,
                            offset_z + cos_t * half_z * shrink_z)

                # Blend the ring's outward normal toward the pole as the dome
                # closes, so the cap shades continuously with the loft.
                normal = normalise((sin_t / half_x * shrink_x,
                                    direction * math.sin(angle) / max(rise, 1e-5),
                                    cos_t / half_z * shrink_z))

                # Carrying on from the loft's own arc length. See _cap_swept for
                # what a constant UV over a whole dome looks like once any part
                # of that dome is visible.
                uv = (s / len(angles) * circumference * DETAIL_DENSITY,
                      (travelled + direction * rise * math.sin(angle)) * DETAIL_DENSITY)

                current.append(self.add_vertex(position, normal, uv, weights))

            for s in range(len(angles)):
                n = (s + 1) % len(angles)
                if downward:
                    self.add_quad(previous[s], current[s], current[n], previous[n])
                else:
                    self.add_quad(previous[s], previous[n], current[n], current[s])

            previous = current

        apex = self.add_vertex((0.0, height + direction * rise, offset_z),
                               (0.0, direction, 0.0),
                               (0.0, (travelled + direction * rise) * DETAIL_DENSITY),
                               weights)

        for s in range(len(angles)):
            n = (s + 1) % len(angles)
            if downward:
                self.faces.append((apex, previous[n], previous[s]))
            else:
                self.faces.append((apex, previous[s], previous[n]))

    def add_sphere(self, centre: Vec3, radius: float, scale: Vec3,
                   weights: Weights, rings: int = SPHERE_RINGS,
                   segments: int = SPHERE_SEGMENTS) -> None:
        grid: list[list[int]] = []
        for ring in range(rings + 1):
            phi = math.pi * ring / rings
            row: list[int] = []
            for seg in range(segments + 1):
                theta = 2.0 * math.pi * seg / segments

                normal = (math.sin(phi) * math.cos(theta),
                          math.cos(phi),
                          math.sin(phi) * math.sin(theta))

                position = (centre[0] + normal[0] * radius * scale[0],
                            centre[1] + normal[1] * radius * scale[1],
                            centre[2] + normal[2] * radius * scale[2])

                # Scaling a surface transforms its normal by the inverse
                # transpose, which for a diagonal scale is a per-axis divide.
                shaped = (normal[0] / scale[0],
                          normal[1] / scale[1],
                          normal[2] / scale[2])

                row.append(self.add_vertex(position, shaped,
                                           (seg / segments, ring / rings),
                                           weights))
            grid.append(row)

        for ring in range(rings):
            for seg in range(segments):
                a = grid[ring][seg]
                b = grid[ring][seg + 1]
                c = grid[ring + 1][seg + 1]
                d = grid[ring + 1][seg]

                # The pole rings collapse to a single point, so one triangle of
                # each quad there would have zero area. Emit only the good half.
                if ring == 0:
                    self.faces.append((a, c, d))
                elif ring == rings - 1:
                    self.faces.append((a, b, c))
                else:
                    self.add_quad(a, b, c, d)

    def outward_fraction(self) -> float:
        """Fraction of triangles whose winding agrees with their authored
        normals. The engine culls back faces with a counter-clockwise front
        face, so this must be ~1.0 or the model renders inside out.

        This compares each face against its own vertex normals rather than
        against the mesh centroid: a humanoid is nowhere near convex, so a
        centroid test would report nonsense for limbs that stick out.
        """
        agreeing = 0
        considered = 0
        for a, b, c in self.faces:
            pa, pb, pc = self.positions[a], self.positions[b], self.positions[c]
            face_normal = cross(sub(pb, pa), sub(pc, pa))

            # Zero-area faces have no meaningful winding and cannot be culled
            # either way, so they would only muddy the ratio.
            if sum(n * n for n in face_normal) < 1e-24:
                continue

            na, nb, nc = self.normals[a], self.normals[b], self.normals[c]
            authored = ((na[0] + nb[0] + nc[0]) / 3.0,
                        (na[1] + nb[1] + nc[1]) / 3.0,
                        (na[2] + nb[2] + nc[2]) / 3.0)

            considered += 1
            if sum(face_normal[i] * authored[i] for i in range(3)) > 0.0:
                agreeing += 1

        return agreeing / considered

    def packed_influences(self) -> tuple[list[tuple[int, ...]], list[tuple[float, ...]]]:
        """Weights as fixed-width joint/weight pairs, normalised to sum to 1."""
        joints: list[tuple[int, ...]] = []
        amounts: list[tuple[float, ...]] = []

        for entry in self.weights:
            ranked = sorted((w for w in entry if w[1] > 0.0),
                            key=lambda w: w[1], reverse=True)[:MAX_INFLUENCES]

            total = sum(w for _, w in ranked)
            if total <= 0.0:
                ranked, total = [(JOINT_ORDER[0], 1.0)], 1.0

            padded = [(JOINT_INDEX[n], w / total) for n, w in ranked]
            padded += [(0, 0.0)] * (MAX_INFLUENCES - len(padded))

            joints.append(tuple(j for j, _ in padded))
            amounts.append(tuple(w for _, w in padded))

        return joints, amounts


def occluders() -> list[tuple[Vec3, Vec3, float]]:
    """The body approximated as capsules, for occlusion queries.

    Testing rays against the 10k triangles would be far slower for no visible
    gain: ambient occlusion is a broad, low-frequency term, and these capsules
    are the same volumes the mesh was generated from.
    """
    volumes: list[tuple[Vec3, Vec3, float]] = []

    for _sign, chain in LIMB_CHAINS:
        for index in range(len(chain) - 1):
            _name, r0, _flatten, group, bulge = chain[index]
            r1 = chain[index + 1][1]

            # Occlusion only needs the rough volume, so a muscled limb is
            # treated as a capsule of its average swollen radius.
            peak = max((amount for _, _, amount, _ in MUSCLES.get(group, [])), default=0.0)
            volumes.append((SKELETON[chain[index][0]][1], SKELETON[chain[index + 1][0]][1],
                            (r0 + r1) * 0.5 * (1.0 + bulge * 0.5 + peak * 0.4)))

    # Digits, so a curled hand shades its own palm and the toes shade each
    # other. Each phalanx is a capsule between consecutive digit joints.
    for side in ("L", "R"):
        for name in [f[0] for f in FINGERS] + ["thumb"]:
            radius = FINGER_RADII[name]
            volumes.append((SKELETON[f"{name}.{side}"][1], SKELETON[f"{name}2.{side}"][1], radius))
            volumes.append((SKELETON[f"{name}2.{side}"][1], SKELETON[f"{name}3.{side}"][1], radius * 0.8))

    # The ears, which shade the skull behind them. The rest of the face is
    # relief on a surface rather than a volume standing off it, and a swell is
    # convex -- it occludes nothing the cosine term does not already handle.
    # Hollows are the exception; bake_occlusion deals with those directly.
    for side in (1.0, -1.0):
        for centre, half_u, half_v in EAR_STATIONS:
            volumes.append(((centre[0] * side, centre[1], centre[2]),
                            (centre[0] * side, centre[1], centre[2]),
                            (half_u + half_v) * 0.5))

    for stations in (TORSO_STATIONS, HEAD_STATIONS):
        for lower, upper in zip(stations, stations[1:]):
            volumes.append(((0.0, lower[0], lower[3]),
                            (0.0, upper[0], upper[3]),
                            (lower[1] + lower[2] + upper[1] + upper[2]) * 0.25))

    return volumes


def bake_occlusion(mesh: MeshBuilder) -> None:
    """Accumulates how much of each vertex's hemisphere the body itself blocks.

    Each capsule contributes its solid angle as seen from the vertex, weighted
    by how far off-normal it sits. A vertex on a capsule's own surface sees that
    capsule's axis directly behind it, so the cosine term is negative and self
    occlusion cancels out without needing to be special-cased.
    """
    volumes = occluders()

    for index, (position, normal) in enumerate(zip(mesh.positions, mesh.normals)):
        occlusion = 0.0

        for start, end, radius in volumes:
            towards = sub(closest_on_segment(position, start, end), position)
            distance = math.sqrt(dot(towards, towards))

            if distance < 1e-5:
                continue

            cosine = dot(normal, (towards[0] / distance,
                                  towards[1] / distance,
                                  towards[2] / distance))
            if cosine <= 0.0:
                continue

            # Solid angle falls off with the square of distance; inside the
            # capsule it saturates.
            coverage = 1.0 if distance <= radius else (radius * radius) / (distance * distance)

            occlusion += cosine * coverage

        # Every volume above is convex, so none of them can represent a hollow.
        # Carved relief therefore contributes its own occlusion directly, which
        # is what puts a shadow inside an eye socket and under a nostril --
        # exactly where the eye reads depth first.
        for feature in mesh.relief:
            if feature.amount >= 0.0:
                continue

            occlusion += (-feature.amount) * CAVITY_DENSITY * relief_falloff(position, feature)

        mesh.occlusion[index] = max(AO_FLOOR, 1.0 - AO_STRENGTH * occlusion)


def digit_weights(name: str, side: str, point: Vec3) -> Weights:
    """Weights for a point on a digit, from where it falls along the chain.

    A digit is one continuous sweep now, so unlike the limbs there is no
    three-surfaces-meet-at-a-joint problem to solve here -- but the ramp still
    has to be the same one limb_weights produces, because the palm surface it
    grows out of was built with it.
    """
    base = SKELETON[f"{name}.{side}"][1]
    tip = SKELETON[f"{name}3.{side}"][1]

    axis = sub(tip, base)
    length_sq = dot(axis, axis)
    t = 0.0 if length_sq < 1e-12 else dot(sub(point, base), axis) / length_sq
    t = max(0.0, min(1.0, t))

    if t <= DIGIT_SPLIT:
        return limb_weights(f"{name}.{side}", f"{name}2.{side}", t / DIGIT_SPLIT)

    return limb_weights(f"{name}2.{side}", f"{name}3.{side}",
                        (t - DIGIT_SPLIT) / (1.0 - DIGIT_SPLIT))


def digit_stations(name: str, side: str) -> list[tuple[Vec3, float, float]]:
    """A finger's swept cross-sections, from inside the palm to past the tip.

    A finger is not a cone: it is widest at the knuckles and waisted between
    them, it narrows overall from the base to the tip, and the tip rounds off
    rather than coming to a point. half_u is measured across the splay direction
    and half_v through the palm, and a finger is slightly wider than it is deep.

    Shared with the field prototypes in `body_field.py` so the two cannot
    describe different fingers -- they restated this table when it was written
    out inside `add_digit`, and a change here silently missed them.
    """
    base = SKELETON[f"{name}.{side}"][1]
    mid = SKELETON[f"{name}2.{side}"][1]
    tip = SKELETON[f"{name}3.{side}"][1]

    proximal = sub(mid, base)
    distal = sub(tip, mid)
    radius = FINGER_RADII[name]

    def between(a: Vec3, delta: Vec3, t: float) -> Vec3:
        return (a[0] + delta[0] * t, a[1] + delta[1] * t, a[2] + delta[2] * t)

    # A real finger loses about a fifth of its width between the knuckle and the
    # nail bed, and it loses it steadily -- the old table held the middle
    # phalanx at 0.97 of the knuckle, so a finger was a parallel tube for two
    # thirds of its length and only rounded off at the end, which is a sausage.
    #
    # But the waist and the tip both have floors. At 0.92 just past the knuckle
    # the shaft pinches in 8% immediately, and since neighbouring fingers also
    # diverge there, the pinch is what opens the black slot between them; real
    # proximal phalanges stay nearly parallel-sided and in contact. And a tip at
    # 0.58 is a point -- a real fingertip is a blunt dome about three quarters
    # the width of the knuckle behind it, which is what carries the nail.
    profile = [
        (between(base, proximal, -0.35), 0.94),
        (base,                            1.04),
        (between(base, proximal, 0.50),   0.97),
        (mid,                             0.96),
        (between(mid, distal, 0.45),      0.86),
        (between(mid, distal, 0.86),      0.80),
        (between(mid, distal, 1.04),      0.70),
    ]

    return [(point, radius * scale, radius * scale * DIGIT_FLATTEN)
            for point, scale in profile]


def digit_relief(name: str, side: str, sign: float) -> list[Relief]:
    """The nail, the knuckles and the flexion creases of one finger.

    Every one of these is a small form lying across a finger that points down
    and out, so they are written in (across, dorsal, along) and handed to Relief
    as a frame rather than being fitted with world-axis ellipsoids.

    The palmar half of this list is new, and it is the half that does the work
    from the front. A finger's back is a smooth arc broken by two shallow
    bunches of skin; its front is three distinct pads separated by two sharp
    folds. With only the dorsal creases authored, a finger seen from the palm
    side -- which is most of how a hanging hand is seen -- was a featureless
    tube, and no amount of tuning on the back of it changed that.
    """
    _, _, palm_normal = hand_frame(side, sign)

    base = SKELETON[f"{name}.{side}"][1]
    mid = SKELETON[f"{name}2.{side}"][1]
    tip = SKELETON[f"{name}3.{side}"][1]

    along = normalise(sub(tip, base))
    dorsal = (-palm_normal[0], -palm_normal[1], -palm_normal[2])
    across = normalise(cross(dorsal, along))
    frame = (across, dorsal, along)

    radius = FINGER_RADII[name]
    distal = math.dist(mid, tip)

    def at(anchor: Vec3, forward: float, lift: float, side_step: float = 0.0) -> Vec3:
        return (anchor[0] + along[0] * forward + dorsal[0] * lift + across[0] * side_step,
                anchor[1] + along[1] * forward + dorsal[1] * lift + across[1] * side_step,
                anchor[2] + along[2] * forward + dorsal[2] * lift + across[2] * side_step)

    features = [
        # The nail: a plate on the back of the last phalanx, raised barely a
        # millimetre. The plate alone never reads at this scale -- what reads is
        # the groove around it, so the cuticle carve and the two fold grooves
        # below are doing most of the work and the plate is mainly there to give
        # them something to bound.
        Relief(at(tip, -distal * 0.34, radius * 0.56),
               (radius * NAIL_WIDTH, radius * 0.90, distal * NAIL_LENGTH),
               NAIL_RISE, frame=frame),
        # Cuticle groove across its base.
        Relief(at(tip, -distal * 0.60, radius * 0.56),
               (radius * (NAIL_WIDTH + 0.10), radius * 0.80, distal * 0.13),
               -NAIL_RISE * 1.6, frame=frame),
        # Nail folds down either side. Written out twice rather than mirrored:
        # Relief.mirror reflects about world X, which pairs a left hand with a
        # right one, not one edge of a nail with the other.
        Relief(at(tip, -distal * 0.34, radius * 0.54, radius * (NAIL_WIDTH + 0.16)),
               (radius * 0.22, radius * 0.70, distal * (NAIL_LENGTH + 0.04)),
               -NAIL_RISE * 1.1, frame=frame),
        Relief(at(tip, -distal * 0.34, radius * 0.54, -radius * (NAIL_WIDTH + 0.16)),
               (radius * 0.22, radius * 0.70, distal * (NAIL_LENGTH + 0.04)),
               -NAIL_RISE * 1.1, frame=frame),
        # Knuckle creases, on the back of each joint. Skin bunches there even
        # straight, and it is the only thing that tells one phalanx from the
        # next once the sphere knuckles are gone.
        Relief(at(mid, 0.0, radius * 0.50),
               (radius * 1.20, radius * 0.90, radius * 0.55),
               -KNUCKLE_CREASE, frame=frame),
        Relief(at(base, distal * 0.12, radius * 0.55),
               (radius * 1.30, radius * 0.95, radius * 0.62),
               -KNUCKLE_CREASE, frame=frame),
        # Palmar flexion creases: at the base of the finger, over the middle
        # joint, and over the last one. The middle one is the deepest, which is
        # why a relaxed finger looks hinged there.
        Relief(at(base, distal * 0.06, -radius * 0.54),
               (radius * 1.15, radius * 0.85, radius * 0.34),
               -FLEXION_CREASE, frame=frame),
        Relief(at(mid, -distal * 0.02, -radius * 0.52),
               (radius * 1.10, radius * 0.82, radius * 0.36),
               -FLEXION_CREASE * 1.15, frame=frame),
        Relief(at(mid, distal * 0.52, -radius * 0.48),
               (radius * 0.95, radius * 0.75, radius * 0.28),
               -FLEXION_CREASE * 0.75, frame=frame),
        # ...and the pads between them, which is what makes the creases read as
        # folds between soft forms rather than as scratches on a tube.
        Relief(at(base, distal * 0.55, -radius * 0.52),
               (radius * 0.90, radius * 0.70, distal * 0.40),
               DIGIT_PAD, frame=frame),
        Relief(at(mid, distal * 0.26, -radius * 0.50),
               (radius * 0.85, radius * 0.65, distal * 0.22),
               DIGIT_PAD * 0.85, frame=frame),
        # The fingertip pad. A real fingertip is not a hemisphere: the nail side
        # is nearly flat and the pulp under it bulges, and that asymmetry is
        # most of what tells a finger from a dowel end-on.
        Relief(at(tip, -distal * 0.14, -radius * 0.44),
               (radius * 0.80, radius * 0.66, distal * 0.30),
               DIGIT_PAD * 1.3, frame=frame),
    ]

    return features


def add_digit(mesh: MeshBuilder, name: str, side: str, sign: float) -> None:
    """One finger, swept as a single surface from inside the palm to the tip.

    It used to be two tapered tubes with a sphere at each of the three joints.
    That is the screw-thread failure the head already taught: three primitives
    unioned along a 7 cm form leave two ridges, and each sphere cost as much as
    a whole finger's worth of tube. Sixty of them were three quarters of the
    model's triangles. One sweep with the knuckles authored as stations is
    smooth, is a third of the vertices, and gives the relief pass a surface
    continuous enough to carry a nail.
    """
    _, _, palm_normal = hand_frame(side, sign)

    stations = digit_stations(name, side)

    first = len(mesh.positions)

    # The palm normal as the roll reference keeps half_u across the splay and
    # half_v through the palm for every digit including the thumb, which points
    # somewhere else entirely and would otherwise get a frame of its own.
    mesh.add_swept(resample_swept(stations, DIGIT_SUBDIVISIONS),
                   lambda p: digit_weights(name, side, p),
                   segments=DIGIT_SEGMENTS, reference=palm_normal)

    mesh.apply_relief(first, digit_relief(name, side, sign))


def limb_shape(chain: list[tuple[str, float, float, str, float]], sign: float,
               point: Vec3, outward: Vec3) -> tuple[float, float]:
    """Muscle swell and flex response at a point on a limb, facing `outward`.

    A muscle is not a uniform swelling -- that is the single thing that makes a
    tapered sweep read as a limb rather than a pipe. Each group pushes the
    surface out only on the side it faces, falling off as a gaussian along its
    own bone, and vanishing at both ends of that bone so a joint stays slim and
    neighbouring bones never disagree about where the surface is.
    """
    joints = [name for name, _radius, _flatten, _group, _bulge in chain]
    index, t = chain_parameter(joints, point)

    swell = 0.0
    seam = math.sin(math.pi * t)

    for centre_t, spread, amount, token in MUSCLES.get(chain[index][3], []):
        direction = muscle_direction(token, sign)
        falloff = math.exp(-((t - centre_t) / spread) ** 2)
        facing = max(0.0, dot(outward, direction))
        swell += amount * falloff * facing * facing * seam

    return swell, swell * MUSCLE_FLEX_GAIN


def leg_relief(root: str, sign: float) -> list[Relief]:
    """The seat below the crotch, and the fold that ends it.

    Most of the seat is in TORSO_STATIONS, which now runs down to the fold at
    0.790. This is the last 25 mm below it, and it has to be on the thigh: an
    ellipse always contains x = 0, so every further millimetre of table takes
    the perineum down with it, and the perineum is already 40 mm lower than it
    should be. Below the fold the mass belongs to the limb anyway -- slice a
    standing figure at mid-buttock height and you get two sections, not three,
    each one quadriceps, femur, hamstring and gluteus together.

    Not a MUSCLES entry, because `limb_shape` damps every swell by sin(pi t) so
    a joint stays slim between two bones -- right in the middle of a chain, and
    exactly zero at the top of the first bone, which is where this whole form
    lives.

    What it replaces: the trunk stopped at 0.862 with the thigh 50 mm in front
    of where it stopped, and the "gluteal fold" was authored at that same 0.862,
    cutting a groove along the seam it was meant to explain. From behind the
    seat read as a pouch hung off the hips with a black slot under it, and from
    the side there was no backside at all below the belt line.
    """
    if not root.startswith("hip"):
        return []

    def at(across: float, height: float, behind: float) -> Vec3:
        return (across * sign, height, -behind)

    return [
        # The mass. Pushed straight back rather than along the normal: the
        # thigh's normal at the crown points half medially, so following it
        # would close the gap between the legs before it filled the seat.
        #
        # It has to be deep enough to **bury the trunk's end cap**, and that is
        # the number that matters, not the shape of the fold. The cap is three
        # rings and a pole over the last 20 mm of the trunk, and it pinches in
        # both axes at once, so along a line of constant x the trunk's surface
        # swings 23 mm in the 4 mm between two of those rings. Where the union
        # cuts *through* that band the result is a corrugation: measured on the
        # crown line, the normal turned 27, 23 and 27 degrees in consecutive
        # 4 mm steps against 1-5 degrees everywhere else, and it renders as a
        # hard dark bar under the seat -- a seam, or a different material.
        #
        # At this depth the thigh is well behind the cap everywhere the cap
        # exists, so the union never touches it and the crossing lands at 0.790
        # on the trunk's lowest *station*, which is ordinary smooth loft.
        Relief(at(0.058, 0.782, 0.088), (0.090, 0.038, 0.110), 0.034,
               direction=(0.0, 0.0, -1.0)),
        # The ramp into the trunk. One ellipsoid cannot both make the fold and
        # carry the handover: a falloff tight enough to leave the hamstring
        # alone at 0.75 has dropped 10 mm by 0.80, which is faster than the
        # trunk's own profile grows, and the union left a valley between the two
        # -- a groove running up and out across the seat, at its worst out at
        # x = 85 to 110 where the trunk is thinnest. Centred higher and wider,
        # this fills that band and is buried inside the trunk above it.
        Relief(at(0.078, 0.812, 0.092), (0.105, 0.042, 0.120), 0.020,
               direction=(0.0, 0.0, -1.0)),
        # No separate carve for the gluteal fold. One was authored here and it
        # made the corrugation worse for a reason worth keeping: at a 20 mm
        # vertical radius on a thigh whose rings are 11.5 mm apart it had three
        # of them to describe a crease, which is under the rule that a feature
        # is only as sharp as the mesh beneath it. The overhang above -- 15 mm
        # of depth over 12 mm of height -- is what a fold actually is, and it
        # reads on its own.
        # No trochanteric hollow. It was authored here and taken out again: the
        # dent belongs on the flank at the trochanter, which is exactly where the
        # trunk and the thigh cross, and a 30 mm feature there sat on 3 vertices
        # (the thigh is 28 segments around, so 18 mm apart) and came back as a
        # facet on top of the seam. Both halves of that are disqualifying -- see
        # the note on feature size against mesh resolution under `Relief`.
    ]


def add_limb(mesh: MeshBuilder, sign: float,
             chain: list[tuple[str, float, float, str, float]]) -> None:
    """One arm or leg, swept as a single surface through every joint on it."""
    joints = [name for name, _radius, _flatten, _group, _bulge in chain]
    points = [SKELETON[name][1] for name in joints]

    # Two authored stations per bone: the joint itself, and a mid-span bulge so
    # the segment tapers like a calf rather than a plain cone. resample_swept
    # splines through them, which also rounds off the radius across each joint
    # -- a thigh running into a calf at a different rate would otherwise leave a
    # slope break exactly where the old blob used to sit.
    stations: list[tuple[Vec3, float, float]] = []

    for index, (_name, radius, flatten, _group, bulge) in enumerate(chain):
        stations.append((points[index], radius, radius * flatten))

        if index + 1 < len(chain):
            ahead = points[index + 1]
            mid = ((points[index][0] + ahead[0]) * 0.5,
                   (points[index][1] + ahead[1]) * 0.5,
                   (points[index][2] + ahead[2]) * 0.5)

            swollen = (radius + chain[index + 1][1]) * 0.5 * (1.0 + bulge)
            halfway = (flatten + chain[index + 1][2]) * 0.5
            stations.append((mid, swollen, swollen * halfway))

    first = len(mesh.positions)

    # A limb's sections are circular, so the frame's roll only decides how the
    # detail map lies. Passing it explicitly still matters: basis_for switches
    # its automatic reference near the poles, and a leg's bones sit right on
    # that switch -- the frame would flip part way down the chain.
    mesh.add_swept(resample_swept(stations, LIMB_SUBDIVISIONS),
                   lambda point: chain_weights(joints, point),
                   reference=(0.0, 0.0, 1.0) if joints[0].startswith("hip") else None,
                   shape=lambda point, outward: limb_shape(chain, sign, point, outward))

    # The muscles have moved the surface off the ellipse add_swept authored
    # normals for, and displacement whose shading does not follow it is very
    # nearly invisible.
    mesh.recompute_normals(first)

    # Relief on top of that, for the one form a swept tube cannot express: the
    # part of the seat that hangs below the crotch. Empty for an arm.
    if features := leg_relief(joints[0], sign):
        mesh.apply_relief(first, features)


def palm_stations(side: str, sign: float) -> list[tuple[Vec3, float, float]]:
    """The palm's swept cross-sections, out from just behind the wrist.

    basis_for() lands its first axis on the anterior direction and its second on
    the palm normal, so half_u is the palm's width and half_v its thickness. A
    hand is far wider than it is thick, so swapping these gives a palm turned
    ninety degrees -- easy to miss on a static pose.

    More stations than the shape strictly needs: the palm carries the creases
    and the thenar pad, and relief is only as smooth as the mesh under it.

    Stopping short of the knuckle line matters. add_swept closes an end with a
    dome as tall as the section's smaller half-extent, so a palm run all the way
    to the knuckles finishes with a 13 mm lip hanging over the fingers. Ending
    about 13 mm short of the nearest knuckle puts that dome exactly where the
    webbing belongs, and the finger bases grow out through it -- so this table's
    last station has to move whenever FINGERS does.

    The last two stations also **narrow and thin**, and that is a separate
    point from where the table stops. Held at the palm's full 80 mm width and
    15 mm thickness to the very end, the dome is a wide flat slab crossing each
    finger at a shallow angle, and the union leaves a scalloped rim right across
    the back of the hand. With the digits fat enough to fill it that was hidden;
    slimming them exposed it. Necking the end down to 68 mm lets the **fingers**
    carry the knuckle line, which is what a metacarpal head is anyway -- the
    width across a real hand's knuckles is the four finger bases, not a paddle
    behind them -- and shrinks the end dome to something the finger bases bury.

    Necking it too early is the opposite failure and looks just as wrong: pulled
    in at 0.080 the palm was narrower than the finger span in front of it, so
    the hand pinched at the knuckles and the palm read as a separate rounded pad
    sitting behind them. The taper has to start *behind* the knuckle line and
    still be wide where the fingers leave.

    Shared with `body_field.py` for the reason `digit_stations` is.
    """
    wrist = SKELETON[f"wrist.{side}"][1]
    forward, _, _ = hand_frame(side, sign)

    def along(distance: float) -> Vec3:
        return (wrist[0] + forward[0] * distance,
                wrist[1] + forward[1] * distance,
                wrist[2] + forward[2] * distance)

    return [
        (along(-0.006), 0.027, 0.019),
        (along(0.016), 0.034, 0.019),
        (along(0.038), 0.039, 0.018),
        (along(0.058), 0.041, 0.0170),
        (along(0.076), 0.040, 0.0150),
        (along(0.090), 0.034, 0.0110),
    ]


def add_hand(mesh: MeshBuilder, side: str, sign: float) -> None:
    """Palm as a flattened sweep, then one swept form per digit.

    The palm is swept rather than tubed because a hand is markedly wider than
    it is thick; a circular cross-section reads as a sausage.
    """
    first = len(mesh.positions)

    mesh.add_swept(resample_swept(palm_stations(side, sign), PALM_SUBDIVISIONS),
                   lambda p: limb_weights(f"wrist.{side}", f"palm.{side}",
                                          hand_parameter(side, p)),
                   segments=PALM_SEGMENTS)

    mesh.apply_relief(first, palm_relief(side, sign))

    for name in [f[0] for f in FINGERS] + ["thumb"]:
        add_digit(mesh, name, side, sign)

    # Over palm and digits together -- see knuckle_relief.
    mesh.apply_relief(first, knuckle_relief(side, sign))


def palm_relief(side: str, sign: float) -> list[Relief]:
    """The pads and creases of a palm, derived from the wrist frame.

    Written in the hand's own frame for the same reason the digits are: the arm
    hangs at an angle, so none of these forms line up with a world axis. The
    thenar pad is the important one -- without it the thumb leaves the palm as a
    tube stuck on the side, which is the single thing that reads as "mitten".
    """
    wrist = SKELETON[f"wrist.{side}"][1]
    forward, anterior, normal = hand_frame(side, sign)
    frame = (anterior, normal, forward)

    def at(distance: float, front: float, depth: float) -> Vec3:
        return (wrist[0] + forward[0] * distance + anterior[0] * front + normal[0] * depth,
                wrist[1] + forward[1] * distance + anterior[1] * front + normal[1] * depth,
                wrist[2] + forward[2] * distance + anterior[2] * front + normal[2] * depth)

    # Every `distance` here is measured from the wrist along the hand axis, so
    # all of them move when FINGERS does. The knuckle heads sit ~8 mm behind
    # their MCP joints, which is where a metacarpal actually ends, and the
    # distal crease sits ~20 mm behind the knuckle line.
    return [
        # Thenar eminence: the ball of the thumb, filling the wedge between the
        # thumb's base and the palm.
        Relief(at(0.032, 0.024, 0.014), (0.019, 0.012, 0.026), 0.0055,
               frame=frame),
        # Hypothenar, the softer pad down the little-finger edge.
        Relief(at(0.044, -0.030, 0.012), (0.014, 0.010, 0.030), 0.0035,
               frame=frame),
        # The hollow of the palm between them.
        Relief(at(0.053, -0.002, 0.017), (0.016, 0.010, 0.020), -0.0035,
               frame=frame),
        # Distal and proximal transverse creases, and the thenar crease curving
        # round the ball of the thumb.
        Relief(at(0.078, -0.004, 0.016), (0.030, 0.008, 0.0035), -0.0030,
               frame=frame),
        Relief(at(0.062, -0.006, 0.017), (0.026, 0.008, 0.0035), -0.0026,
               frame=frame),
        Relief(at(0.048, 0.012, 0.016), (0.0035, 0.008, 0.024), -0.0026,
               frame=frame),
        # The web of the thumb. The thumb leaves the palm ahead of its anterior
        # edge, so without this it starts in mid air and reads as a tube glued
        # on -- the mitten look the thenar pad alone does not fix.
        Relief(at(0.046, 0.030, 0.004), (0.016, 0.024, 0.028), 0.0050,
               frame=frame),
    ]


def knuckle_relief(side: str, sign: float) -> list[Relief]:
    """The metacarpal heads and the tendon furrows between them.

    Split out of `palm_relief` and applied **after the digits**, over palm and
    fingers together, because that is the surface a knuckle actually sits on. A
    metacarpal head is the joint where the palm becomes the finger; authored on
    the palm alone it landed at or past the palm's own end cap, where either
    there were no vertices to displace or the ones there were about to be buried
    by the finger growing through them. Either way the back of the hand came out
    flat, which is the one place a hand is not.
    """
    wrist = SKELETON[f"wrist.{side}"][1]
    forward, anterior, normal = hand_frame(side, sign)
    frame = (anterior, normal, forward)

    def at(distance: float, front: float, depth: float) -> Vec3:
        return (wrist[0] + forward[0] * distance + anterior[0] * front + normal[0] * depth,
                wrist[1] + forward[1] * distance + anterior[1] * front + normal[1] * depth,
                wrist[2] + forward[2] * distance + anterior[2] * front + normal[2] * depth)

    # Each sits ~6 mm behind its MCP joint, on the dorsal side.
    heads = [(0.092, 0.028, 0.0030), (0.097, 0.009, 0.0032),
             (0.093, -0.010, 0.0030), (0.083, -0.026, 0.0026)]

    features = [Relief(at(distance, front, -0.013), (0.010, 0.009, 0.013),
                       amount, frame=frame)
                for distance, front, amount in heads]

    # The furrows between them, which is what makes the knuckles read as
    # separate bones rather than as one lumpy ridge.
    for distance, front in ((0.079, 0.018), (0.078, 0.000), (0.074, -0.018)):
        features.append(Relief(at(distance, front, -0.013),
                               (0.005, 0.008, 0.022), -0.0020, frame=frame))

    return features


def hand_parameter(side: str, point: Vec3) -> float:
    """How far a palm station sits between the wrist and the palm joint."""
    wrist = SKELETON[f"wrist.{side}"][1]
    palm = SKELETON[f"palm.{side}"][1]

    axis = sub(palm, wrist)
    length_sq = dot(axis, axis)
    if length_sq < 1e-12:
        return 0.0

    return max(0.0, min(1.0, dot(sub(point, wrist), axis) / length_sq))


def foot_stations(side: str) -> list[tuple[Vec3, float, float]]:
    """Heel, arch and ball as one swept path along +Z.

    basis_for((0, 0, 1)) returns u along X and v along Y, so the two
    half-extents are the foot's half-width across and its half-height.

    Heights are chosen so the sole sits just above y=0 along its whole length,
    with the instep lifted. A heel left floating is the single most obvious tell
    that a foot was never checked against the ground.

    The authored sole is 8 mm up rather than the 4 mm the shape wants, and the
    half-heights are pulled in by the same 4 mm so the instep does not rise with
    it. That headroom is for `foot_relief`: a Relief displaces along the surface
    normal, the sole's normal points *down*, and so every positive amount there
    -- the heel pad, the two ball pads, the lateral border -- pushes the sole
    further down rather than filling it out. Authored at 4 mm the pads overlap
    and sum to about 5 mm of descent, and 78 vertices of the sole came out below
    y=0, standing the figure in the floor. `main` now measures this rather than
    trusting it.

    The instep runs high -- to within a few millimetres of what the leg arrives
    at -- and that is what the ankle junction is made of. A foot topping out
    lower leaves the calf finishing as a dome in mid air above it, and the union
    between them cuts a hard rim right round the ankle: the leg reads as a peg
    pushed into a shoe. Brought up to meet the leg, the two surfaces cross where
    an ankle actually creases.

    The forefoot is the part that changed. Measured against the 1796 mm figure,
    the foot was 210 mm long and 74 mm wide where the anthropometry for that
    stature is 270 x 100 -- three quarters the length and three quarters the
    width, which is why it read as a boot rather than a foot however it was
    shaded. The heel was already in the right place, so the whole correction is
    forward of the ankle: the ball moves out to z = 0.090 and widens to 96 mm,
    and the toes carry the remaining 75 mm.

    The last two stations also thin sharply -- 44 mm of section at the ball down
    to 32 mm at the toe line -- and that is not cosmetic. Held at the ball's
    thickness the dorsum ends in a cliff, and the toes, being a third that tall,
    hang off the bottom of it as a flat splayed plate: a duck's foot. A real
    dorsum slopes down into the toes over the last three centimetres, so the toe
    row leaves a surface already close to its own height.

    Thinning was not enough on its own, because the whole forefoot sat too high
    to begin with. Measured up the middle of the old foot the dorsum ran 47 mm
    above the floor at the ball where a real one is 32-34, and it still had to
    reach the toes' 22 mm crowns -- so the last of the descent was crammed into
    the end cap and came out as an 8 mm drop over 8 mm of length. That overhang
    is what put the toes *underneath* the front of the foot rather than in front
    of it, and no amount of tuning the toes themselves could answer it: they
    were hanging off a ledge. Brought down to 35 mm at the ball and 25 mm at the
    toe line, the same descent is a ramp of about -0.45 the whole way, the end
    cap is small enough to be buried inside the flared toe bases, and the
    hallux's own base now stands proud of the dorsum beside it, which is where a
    first metatarsal head belongs.

    The section stays symmetric about the ankle's X. A foot is not, but its
    asymmetry is the medial arch and the first metatarsal head, and both are
    one-sided *surface* features rather than a shift of the centre line --
    `foot_relief` carves them. Drifting the centre line instead would roll the
    sweep's frame, which is the banding trap `sdf.Piece` documents at length.
    """
    x = SKELETON[f"ankle.{side}"][1][0]

    return [
        ((x, 0.038, -0.054), 0.026,  0.030),
        ((x, 0.045, -0.026), 0.033,  0.037),
        ((x, 0.047,  0.006), 0.036,  0.039),
        ((x, 0.034,  0.045), 0.040,  0.026),
        ((x, 0.0215, 0.090), 0.045,  0.0135),
        ((x, 0.0155, 0.112), 0.0395, 0.0070),
    ]


def toe_stations(name_index: int, side: str, sign: float) -> list[tuple[Vec3, float, float]]:
    """One toe, swept from inside the ball of the foot out to past its tip.

    Waisted at the joint and rounded at the end for the reason a finger is: two
    stations and a linear taper is a cone, and a row of five cones is what made
    the old forefoot read as a paddle with grooves cut in it.

    The tip drops slightly below the base, which is what a relaxed toe does --
    the pad stays on the floor while the joint rides above it.

    The base is flared, and that flare is what makes the row a forefoot rather
    than five tubes -- see TOE_WEB_CREST for why it is authored as a radius
    rather than as extra surface between the toes.

    Stations through the web are placed by distance forward of the ball rather
    than by fraction of the toe. The web has to land in the same place on all
    five, and they differ in length by a factor of two, so a shared list of
    fractions samples it four times on the hallux and not at all on the little
    toe. The authored profile below is read at whatever `t` those distances land
    on.
    """
    across, tip_z, radius, lift = TOES[name_index]
    x = SKELETON[f"ankle.{side}"][1][0]

    # Effectively parallel. 1.10 was a hand's splay and it fanned the toes into
    # fingers; even 1.03 adds separation exactly where the taper is already
    # pulling them apart, and the gap that opens near the tips is what reads as
    # a rake.
    root_x = x + across * sign
    tip_x = x + across * 1.005 * sign

    length = tip_z - TOE_ROOT

    def at(t: float, drop: float = 0.0) -> Vec3:
        return (root_x + (tip_x - root_x) * t, lift + drop, TOE_ROOT + length * t)

    # The lesser toes claw: each one curls further down at the tip than the one
    # inboard of it, and by the little toe the pad has rolled almost under. The
    # hallux stays nearly straight. Five straight toes fanned out flat is the
    # single thing that makes a foot read as a duck's, and no amount of shaping
    # the individual toe fixes it.
    # Capped well below what the shape alone suggests: the drops are measured
    # from the toe's own centre line, so a multiplier steep enough to look right
    # on the little toe in isolation (2.7 at the tip, over 8 mm of descent) puts
    # its tip through the floor. A toe curls until its pad is on the ground and
    # then stops.
    curl = 0.5 + 0.30 * name_index

    # (t along the toe, radius scale, height offset before curl).
    #
    # The tip scales are blunter than a finger's -- 0.76 where a fingertip is
    # 0.58. A toe that tapers like a finger reads as one, which is what the
    # first pass at this produced: five fingers fanned off the front of a foot.
    profile = [
        (-0.10, 0.94,  0.0000),
        ( 0.16, 1.00,  0.0002),
        ( 0.52, 0.93, -0.0006),
        ( 0.84, 0.88, -0.0016),
        ( 1.00, 0.82, -0.0026),
        ( 1.06, 0.56, -0.0032),
    ]

    def taper(t: float) -> tuple[float, float]:
        """(radius scale, height offset) between the authored entries."""
        if t <= profile[0][0]:
            return profile[0][1], profile[0][2]

        for (t0, scale0, drop0), (t1, scale1, drop1) in zip(profile, profile[1:]):
            if t <= t1:
                f = (t - t0) / (t1 - t0)
                return scale0 + (scale1 - scale0) * f, drop0 + (drop1 - drop0) * f

        return profile[-1][1], profile[-1][2]

    def merged(t: float) -> float:
        """How much of the base flare survives at t: 1 at the ball, 0 past the
        web. Smooth at both ends, so the shaft neither steps out of the web nor
        creeps back into it."""
        forward = length * t - TOE_WEB_CREST
        if forward <= 0.0:
            return 1.0

        f = forward / TOE_WEB_SPAN
        if f >= 1.0:
            return 0.0

        return (1.0 - f) ** 2 * (1.0 + 2.0 * f)

    # The authored stations, plus enough through the web band to resolve it. The
    # spline in resample_swept only interpolates what it is given, so a flare
    # sampled at two stations comes out as a straight-sided cone.
    marks = [t for t, _scale, _drop in profile]
    for forward in (0.004, 0.010, 0.016, 0.022, 0.028):
        t = forward / length
        if t < profile[-1][0] and all(abs(t - mark) > 0.04 for mark in marks):
            marks.append(t)
    marks.sort()

    stations = []
    for t in marks:
        scale, drop = taper(t)
        web = merged(t)

        # Half the vertical flare goes into the centre and half into the extent,
        # which lifts the crown by the whole of it and leaves the sole alone.
        rise = radius * scale * TOE_FLATTEN * TOE_WEB_RISE * web

        stations.append((at(t, drop * curl + rise),
                         radius * scale * (1.0 + TOE_WEB_SPREAD * web),
                         radius * scale * TOE_FLATTEN + rise))

    return stations


def foot_relief(side: str, sign: float) -> list[Relief]:
    """The bones, tendons and pads of a foot, as displacements of the sweep.

    The shipped asset had none of this -- the foot was the only major form on
    the body carrying no relief at all, which is why it came out as a smooth
    rounded block. A foot is mostly *not* smooth: it has two ankle bones at
    different heights, a tendon up the back, five cords over the instep, and a
    sole that touches the ground along its outer edge and lifts away from it
    along the inner one.

    The medial arch is the one that matters most. It is authored as a carve on
    the sole rather than as a lifted centre line, because the sole's normal
    points down: subtracting along it lifts the surface, and doing it on one
    side only is what makes the two borders of the foot differ. Without it a
    foot prints as a full oval, which is a flat foot, and reads as a shoe.

    Offsets are signed so negative is medial on either foot, matching TOES.
    """
    x = SKELETON[f"ankle.{side}"][1][0]

    def at(across: float, height: float, forward: float) -> Vec3:
        return (x + across * sign, height, forward)

    features = [
        # Malleoli. The medial one is higher and further forward than the
        # lateral one, and getting that stagger right is most of what makes an
        # ankle read as an ankle rather than as a cylinder.
        Relief(at(-0.030, 0.076, -0.004), (0.014, 0.018, 0.020), 0.0045),
        Relief(at(0.031, 0.066, -0.013), (0.013, 0.020, 0.019), 0.0042),
        # The Achilles tendon and the hollows either side of it.
        Relief(at(0.000, 0.072, -0.048), (0.011, 0.030, 0.015), 0.0035),
        Relief(at(-0.021, 0.068, -0.044), (0.012, 0.024, 0.014), -0.0030),
        Relief(at(0.021, 0.068, -0.044), (0.012, 0.024, 0.014), -0.0030),
        # The medial longitudinal arch, carved out of the sole.
        Relief(at(-0.018, 0.006, 0.030), (0.026, 0.014, 0.050), -0.0110),
        # ...and the lateral border, which stays down. Slight, but it is the
        # contrast with the arch that reads, not either alone.
        Relief(at(0.030, 0.005, 0.030), (0.016, 0.010, 0.045), 0.0016),
        # Heel pad, flattened where it meets the floor.
        Relief(at(0.000, 0.006, -0.050), (0.026, 0.012, 0.024), 0.0020),
        # Pads under the metatarsal heads. The one under the big toe carries
        # most of the load and is much the largest.
        Relief(at(-0.024, 0.005, 0.096), (0.018, 0.010, 0.020), 0.0032),
        Relief(at(0.010, 0.005, 0.092), (0.026, 0.010, 0.018), 0.0022),
        # The navicular bump, high on the inside of the midfoot.
        Relief(at(-0.023, 0.047, 0.014), (0.016, 0.014, 0.024), 0.0028),
    ]

    # Extensor tendons over the instep, one running to each toe. On a real foot
    # these are the most legible thing about the dorsum, and they cost one
    # ellipsoid each.
    #
    # They are measured in the dorsum's own frame, and that is not a refinement
    # -- authored against world axes they did nothing whatsoever. A relief only
    # acts where its ellipsoid reaches the surface, the instep falls away at a
    # slope of about -0.5, and a 10 mm vertical radius centred at a fixed height
    # is under the skin at one end of its 68 mm run and out in the air at the
    # other. Measured on the shipped foot the centre sat 19 mm below the dorsum
    # at the midfoot -- nearly two radii -- so the falloff was zero along the
    # whole tendon and the dorsum came out as the featureless mound the toes
    # then appeared to be stuck onto. Tilted to follow the ramp, one ellipsoid
    # covers the run it was always meant to.
    slope = normalise((0.0, -0.52, 1.0))
    frame = ((1.0, 0.0, 0.0), normalise((0.0, 1.0, 0.52)), slope)

    for across, _tip_z, _radius, _lift in TOES:
        features.append(Relief(at(across * 0.75, 0.040, 0.078),
                               (0.0075, 0.011, 0.040), 0.0015, frame=frame))

    return features


def toe_relief(index: int, side: str, sign: float) -> list[Relief]:
    """A toenail and the joint bunch on one toe, in that toe's own frame.

    Only the hallux's nail is more than a couple of vertices across at this
    scale, so the four lesser ones are authored for consistency and are expected
    to read as little more than a softening at the tip.
    """
    stations = toe_stations(index, side, sign)
    root, tip = stations[0][0], stations[-1][0]

    along = normalise(sub(tip, root))
    across = normalise(cross((0.0, 1.0, 0.0), along))
    dorsal = normalise(cross(along, across))
    frame = (across, dorsal, along)

    _across, tip_z, radius, _lift = TOES[index]
    length = tip_z - TOE_ROOT
    end = stations[-2][0]

    def at(forward: float, lift: float, side_step: float = 0.0) -> Vec3:
        return (end[0] + along[0] * forward + dorsal[0] * lift + across[0] * side_step,
                end[1] + along[1] * forward + dorsal[1] * lift + across[1] * side_step,
                end[2] + along[2] * forward + dorsal[2] * lift + across[2] * side_step)

    return [
        # The nail plate and the groove around its base.
        Relief(at(-length * 0.07, radius * 0.52),
               (radius * 0.55, radius * 0.85, length * 0.11), TOENAIL_RISE,
               frame=frame),
        Relief(at(-length * 0.17, radius * 0.52),
               (radius * 0.65, radius * 0.75, length * 0.05),
               -TOENAIL_RISE * 1.7, frame=frame),
        # The knuckle, a third of the way out, and the pad under it.
        Relief(at(-length * 0.52, radius * 0.48),
               (radius * 1.15, radius * 0.85, length * 0.10),
               -KNUCKLE_CREASE * 0.8, frame=frame),
        Relief(at(-length * 0.30, -radius * 0.50),
               (radius * 0.85, radius * 0.70, length * 0.16),
               DIGIT_PAD * 0.8, frame=frame),
    ]


def toe_surface(index: int, side: str, sign: float,
                z: float) -> tuple[Vec3, float, float]:
    """Where one toe's dorsal crest sits at a given Z, and its half-extents.

    Read out of `toe_stations` rather than restated, so the ball relief below
    follows the toe table instead of drifting away from it the first time a
    radius is retuned. That drift is exactly how the extensor tendons ended up
    two centimetres under the skin.
    """
    stations = toe_stations(index, side, sign)

    for before, after in zip(stations, stations[1:]):
        if z <= after[0][2] or after is stations[-1]:
            span = after[0][2] - before[0][2]
            t = 0.0 if span < 1e-9 else max(0.0, min(1.0, (z - before[0][2]) / span))

            centre = tuple(before[0][axis] + (after[0][axis] - before[0][axis]) * t
                           for axis in range(3))
            half_u = before[1] + (after[1] - before[1]) * t
            half_v = before[2] + (after[2] - before[2]) * t

            return (centre[0], centre[1] + half_v, z), half_u, half_v

    raise AssertionError("toe has no stations")


def ball_relief(side: str, sign: float) -> list[Relief]:
    """The metatarsal heads, the furrows between them and the plantar crease.

    The foot's answer to `knuckle_relief`, and missing for the same reason the
    hand's once was: it is applied **after the toes**, over forefoot and toes
    together, because an MTP head is the joint where the foot becomes the toe
    and there is no single surface carrying it until both exist. `foot_relief`
    runs before any toe has been added and `toe_relief` runs inside one toe, so
    between them nothing had ever touched the join -- which is why the ball came
    out as a smooth block with five tubes leaving it.

    Heights are read off `toe_surface` rather than written down, so a retuned
    toe radius carries the relief with it.
    """
    x = SKELETON[f"ankle.{side}"][1][0]

    features: list[Relief] = []

    # One head per toe, centred on the toe's own crest where it leaves the foot
    # so the swell lifts foot and toe base together. The first and fifth are the
    # prominences a real forefoot is measured across; the middle three only have
    # to carry the dorsum out to the toes it was previously overhanging.
    heads = [(0.098, 0.0022), (0.104, 0.0020), (0.104, 0.0019),
             (0.104, 0.0019), (0.100, 0.0021)]

    for index, (z, amount) in enumerate(heads):
        centre, half_u, _half_v = toe_surface(index, side, sign, z)
        features.append(Relief(centre, (half_u * 0.95, 0.008, 0.014), amount))

    # The furrows between them. Without these the heads above merge into one
    # transverse ridge, which reads as a bar across the front of the foot --
    # the same failure the hand's metacarpal furrows exist to prevent.
    #
    # They run from behind the heads out along the web, so the line dividing two
    # toes starts on the dorsum and continues onto the toes themselves. That
    # continuity is most of what makes a toe read as growing out of the foot:
    # the eye follows a tendon in, not a silhouette.
    for index in range(len(TOES) - 1):
        inner, _u, _v = toe_surface(index, side, sign, 0.110)
        outer, _u, _v = toe_surface(index + 1, side, sign, 0.110)

        centre = ((inner[0] + outer[0]) * 0.5,
                  (inner[1] + outer[1]) * 0.5 - 0.0015,
                  0.112)

        features.append(Relief(centre, (0.0044, 0.008, 0.018), -0.0015))

    # The plantar crease under the toe bases. On a sole the normal points down,
    # so a negative amount lifts the surface -- see `foot_relief` on the arch.
    # This is the line a footprint shows between the ball and the toe pads, and
    # without it the sole runs unbroken from the heel to the toe tips.
    for across, _tip_z, radius, _lift in TOES:
        features.append(Relief((x + across * sign, 0.005, 0.1125),
                               (radius * 1.5, 0.005, 0.0040), -0.0013))

    return features


def add_foot(mesh: MeshBuilder, side: str, sign: float) -> None:
    """Heel, arch and ball as one sweep, plus five toes on the toe joint."""
    toe = SKELETON[f"toe.{side}"][1]

    def weights_at(point: Vec3) -> Weights:
        span = toe[2] - (-0.058)
        t = max(0.0, min(1.0, (point[2] + 0.058) / span))
        return limb_weights(f"ankle.{side}", f"toe.{side}", t)

    first = len(mesh.positions)

    # Resampled for the same reason the lofts are: the instep drops 40 mm over
    # the 44 mm from the ankle to the ball, and six stations describe that as a
    # chamfer rather than a curve -- and the relief below needs a surface fine
    # enough to carry a 14 mm ankle bone.
    mesh.add_swept(resample_swept(foot_stations(side), FOOT_SUBDIVISIONS),
                   weights_at, segments=FOOT_SEGMENTS)

    mesh.apply_relief(first, foot_relief(side, sign))

    for index in range(len(TOES)):
        toe_first = len(mesh.positions)

        mesh.add_swept(resample_swept(toe_stations(index, side, sign),
                                      TOE_SUBDIVISIONS),
                       lambda _p, s=side: joint_weights(f"toe.{s}"),
                       segments=TOE_SEGMENTS)

        mesh.apply_relief(toe_first, toe_relief(index, side, sign))

    # Over forefoot and toes together -- see ball_relief.
    mesh.apply_relief(first, ball_relief(side, sign))


def add_ear(mesh: MeshBuilder, sign: float) -> None:
    """One ear, as a thin vertical blade shaped afterwards by EAR_RELIEF."""
    stations = [((centre[0] * sign, centre[1], centre[2]), half_u, half_v)
                for centre, half_u, half_v in EAR_STATIONS]

    first = len(mesh.positions)

    mesh.add_swept(stations, lambda p: head_weights(p[1]), segments=EAR_SEGMENTS,
                   reference=EAR_REFERENCE)

    # Only this ear's half of the table, or the relief would reach across the
    # skull and dent the far ear as well.
    mesh.apply_relief(first, [feature for feature in expand_relief(EAR_RELIEF)
                              if feature.centre[0] * sign > 0.0])


def bake_creases(mesh: MeshBuilder) -> None:
    """Subtracts a fold weight from vertices sitting inside a flexing joint.

    Skin does not simply follow the bones: it gathers and creases on the inside
    of a bend and draws tight on the outside. This bakes where that happens; the
    vertex shader scales it by how far the joint has actually closed.
    """
    folds = [(SKELETON[joint][1], muscle_direction(token, 1.0 if joint.endswith(".L") else -1.0))
             for joint, token in FOLD_JOINTS.items()]

    for index, (position, normal) in enumerate(zip(mesh.positions, mesh.normals)):
        crease = 0.0

        for centre, direction in folds:
            offset = sub(position, centre)
            distance = math.sqrt(dot(offset, offset))
            if distance > FOLD_RADIUS:
                continue

            falloff = 1.0 - (distance / FOLD_RADIUS) ** 2
            facing = max(0.0, dot(normal, direction))

            crease = max(crease, falloff * facing * facing)

        if crease > 0.0:
            mesh.flex_response[index] -= crease * FOLD_DEPTH

        mesh.flex_response[index] = max(-1.0, min(1.0, mesh.flex_response[index]))


def build() -> MeshBuilder:
    mesh = MeshBuilder()

    mesh.begin_part("body", "skin")

    # The lofts are resampled before the relief pass and shaped straight after
    # it, one at a time, because apply_relief works on "everything added since"
    # -- it has no other way to tell the torso from the head.
    torso = len(mesh.positions)
    mesh.add_loft(resample_stations(TORSO_STATIONS, TORSO_SUBDIVISIONS),
                  torso_weights, TORSO_SEGMENTS, cap_rise=CAP_PELVIS_RISE,
                  cap_rings=CAP_PELVIS_RINGS)
    mesh.apply_relief(torso, TORSO_RELIEF)

    head = len(mesh.positions)
    mesh.add_loft(resample_stations(HEAD_STATIONS, HEAD_SUBDIVISIONS),
                  head_weights, HEAD_SEGMENTS, HEAD_FRONT_BIAS, CAP_HEAD_RISE)
    mesh.apply_relief(head, HEAD_RELIEF)

    for sign in (1.0, -1.0):
        add_ear(mesh, sign)

    for sign, chain in LIMB_CHAINS:
        add_limb(mesh, sign, chain)

    for side, sign in (("L", 1.0), ("R", -1.0)):
        add_hand(mesh, side, sign)
        add_foot(mesh, side, sign)

    mesh.begin_part("eyes", "eye")

    # Coarser than add_sphere's default: only the front cap of each ball is ever
    # out of its socket, and at 2.7 cm across that cap is a few pixels of
    # silhouette.
    for centre in EYE_CENTRES:
        mesh.add_sphere(centre, EYE_RADIUS, (1.0, 1.0, 1.0), [("head", 1.0)],
                        EYE_RINGS, EYE_SEGMENTS)

    mesh.end_part()

    bake_occlusion(mesh)
    bake_creases(mesh)

    return mesh


# ---------------------------------------------------------------------------
# glTF 2.0 export
# ---------------------------------------------------------------------------

class BufferBuilder:
    """Appends typed arrays to one binary blob, tracking bufferViews."""

    def __init__(self) -> None:
        self.data = bytearray()
        self.views: list[dict] = []

    def add_view(self, payload: bytes, target: int | None = None) -> int:
        # glTF requires each accessor's offset to be a multiple of its component
        # size; every component here is 4 bytes wide.
        while len(self.data) % 4 != 0:
            self.data.append(0)

        view = {"buffer": 0, "byteOffset": len(self.data), "byteLength": len(payload)}
        if target is not None:
            view["target"] = target

        self.data += payload
        self.views.append(view)

        return len(self.views) - 1


class MaterialMaps(NamedTuple):
    """The texture set and scalar factors for one glTF material."""
    base_color: str
    normal: str | None
    metallic_roughness: str | None
    metallic: float = 0.0
    roughness: float = 1.0


def export_gltf(mesh: MeshBuilder, path: Path, textures: dict[str, MaterialMaps]) -> None:
    mesh.end_part()

    buffers = BufferBuilder()
    accessors: list[dict] = []

    def add_accessor(view: int, component_type: int, count: int, kind: str,
                     extra: dict | None = None) -> int:
        accessor = {"bufferView": view, "componentType": component_type,
                    "count": count, "type": kind}
        if extra:
            accessor.update(extra)
        accessors.append(accessor)
        return len(accessors) - 1

    FLOAT, UNSIGNED_BYTE, UNSIGNED_INT = 5126, 5121, 5125
    ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963

    count = len(mesh.positions)
    joints, amounts = mesh.packed_influences()

    position_view = buffers.add_view(
        b"".join(struct.pack("<3f", *p) for p in mesh.positions), ARRAY_BUFFER)
    normal_view = buffers.add_view(
        b"".join(struct.pack("<3f", *n) for n in mesh.normals), ARRAY_BUFFER)
    uv_view = buffers.add_view(
        b"".join(struct.pack("<2f", *t) for t in mesh.uvs), ARRAY_BUFFER)
    joint_view = buffers.add_view(
        b"".join(struct.pack("<4B", *j) for j in joints), ARRAY_BUFFER)
    # COLOR_0 carries the baked per-vertex data: a standard glTF attribute, so
    # it survives the importer without a custom extension. R is occlusion, G is
    # the flex response remapped from [-1, 1] into [0, 1] because vertex colours
    # cannot be negative.
    occlusion_view = buffers.add_view(
        b"".join(struct.pack("<4f", ao, flex * 0.5 + 0.5, 0.0, 1.0)
                 for ao, flex in zip(mesh.occlusion, mesh.flex_response)), ARRAY_BUFFER)
    weight_view = buffers.add_view(
        b"".join(struct.pack("<4f", *w) for w in amounts), ARRAY_BUFFER)

    # POSITION is the one accessor glTF requires bounds on.
    lo = [min(p[i] for p in mesh.positions) for i in range(3)]
    hi = [max(p[i] for p in mesh.positions) for i in range(3)]

    position_accessor = add_accessor(position_view, FLOAT, count, "VEC3",
                                     {"min": lo, "max": hi})
    normal_accessor = add_accessor(normal_view, FLOAT, count, "VEC3")
    uv_accessor = add_accessor(uv_view, FLOAT, count, "VEC2")
    joint_accessor = add_accessor(joint_view, UNSIGNED_BYTE, count, "VEC4")
    occlusion_accessor = add_accessor(occlusion_view, FLOAT, count, "VEC4")
    weight_accessor = add_accessor(weight_view, FLOAT, count, "VEC4")

    # Joint nodes come first so their indices are stable and easy to reference;
    # the mesh node is appended after them.
    nodes: list[dict] = []
    for name in JOINT_ORDER:
        parent, position = SKELETON[name]
        origin = SKELETON[parent][1] if parent else (0.0, 0.0, 0.0)

        node = {"name": name,
                "translation": [position[0] - origin[0],
                                position[1] - origin[1],
                                position[2] - origin[2]]}

        children = [JOINT_INDEX[c] for c, (p, _) in SKELETON.items() if p == name]
        if children:
            node["children"] = sorted(children)

        nodes.append(node)

    # Rest pose is a pure translation per joint, so the inverse bind matrix is
    # just a translation by the negated world rest position. Column-major.
    inverse_bind = bytearray()
    for name in JOINT_ORDER:
        x, y, z = SKELETON[name][1]
        inverse_bind += struct.pack("<16f",
                                    1, 0, 0, 0,
                                    0, 1, 0, 0,
                                    0, 0, 1, 0,
                                    -x, -y, -z, 1)

    ibm_accessor = add_accessor(buffers.add_view(bytes(inverse_bind)),
                                FLOAT, len(JOINT_ORDER), "MAT4")

    materials: list[dict] = []
    images: list[dict] = []
    gltf_textures: list[dict] = []
    material_index: dict[str, int] = {}
    texture_index: dict[str, int] = {}

    def add_texture(uri: str) -> int:
        if uri not in texture_index:
            images.append({"uri": uri})
            gltf_textures.append({"source": len(images) - 1, "sampler": 0})
            texture_index[uri] = len(gltf_textures) - 1

        return texture_index[uri]

    for material_name, maps in textures.items():
        pbr: dict = {
            "baseColorTexture": {"index": add_texture(maps.base_color)},
            "metallicFactor": maps.metallic,
            "roughnessFactor": maps.roughness,
        }

        if maps.metallic_roughness:
            pbr["metallicRoughnessTexture"] = {"index": add_texture(maps.metallic_roughness)}

        material: dict = {"name": material_name, "pbrMetallicRoughness": pbr}

        if maps.normal:
            material["normalTexture"] = {"index": add_texture(maps.normal)}

        materials.append(material)
        material_index[material_name] = len(materials) - 1

    primitives: list[dict] = []
    for _, material_name, start, end in mesh.parts:
        indices = b"".join(struct.pack("<3I", *f) for f in mesh.faces[start:end])
        index_view = buffers.add_view(indices, ELEMENT_ARRAY_BUFFER)

        primitives.append({
            "attributes": {
                "POSITION": position_accessor,
                "NORMAL": normal_accessor,
                "TEXCOORD_0": uv_accessor,
                "JOINTS_0": joint_accessor,
                "WEIGHTS_0": weight_accessor,
                "COLOR_0": occlusion_accessor,
            },
            "indices": add_accessor(index_view, UNSIGNED_INT,
                                    (end - start) * 3, "SCALAR"),
            "material": material_index[material_name],
        })

    mesh_node = len(nodes)
    nodes.append({"name": "humanoid", "mesh": 0, "skin": 0})

    binary_name = path.with_suffix(".bin").name

    gltf = {
        "asset": {"version": "2.0", "generator": "tools/generate_humanoid.py"},
        "scene": 0,
        "scenes": [{"nodes": [JOINT_INDEX[JOINT_ORDER[0]], mesh_node]}],
        "nodes": nodes,
        "meshes": [{"name": "humanoid", "primitives": primitives}],
        "skins": [{
            "name": "humanoidSkin",
            "skeleton": JOINT_INDEX[JOINT_ORDER[0]],
            "joints": [JOINT_INDEX[n] for n in JOINT_ORDER],
            "inverseBindMatrices": ibm_accessor,
        }],
        "materials": materials,
        "textures": gltf_textures,
        "images": images,
        "samplers": [{"magFilter": 9729, "minFilter": 9987,
                      "wrapS": 10497, "wrapT": 10497}],
        "accessors": accessors,
        "bufferViews": buffers.views,
        "buffers": [{"uri": binary_name, "byteLength": len(buffers.data)}],
    }

    path.write_text(json.dumps(gltf, indent=1), encoding="utf-8")
    path.with_suffix(".bin").write_bytes(bytes(buffers.data))


# ---------------------------------------------------------------------------
# Textures
# ---------------------------------------------------------------------------

def write_png(path: Path, size: int, shade) -> None:
    """Minimal 8-bit RGB PNG writer, so texture generation needs no packages.

    `shade` maps (u, v) in [0, 1] to an (r, g, b) tuple of 0-255 ints.
    """
    rows = []
    for y in range(size):
        row = bytearray()
        for x in range(size):
            r, g, b = shade((x + 0.5) / size, (y + 0.5) / size)
            row += bytes((r, g, b))
        # Filter type 0 (None) at the start of every scanline.
        rows.append(b"\x00" + bytes(row))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 9))
    png += chunk(b"IEND", b"")

    path.write_bytes(png)


# Deeper and more saturated than a literal skin swatch. Subsurface scattering
# adds its own brightness near the terminator and the tonemapper lifts midtones,
# so a pale albedo ends up looking bleached.
SKIN_BASE = (208, 158, 132)

# How far the mottling swings each channel, in 0-255 steps. Nearly all of it is
# in red because skin varies in how much blood is under it, not in how much
# light it reflects -- shifting all three together just makes grey patches.
SKIN_MOTTLE = (15.0, 5.0, 1.0)


def skin_shade(u: float, v: float) -> tuple[int, int, int]:
    """Base colour: one flat tone plus mottling, and mottling only.

    The map is sampled with the same tiling coordinates as the detail maps --
    limb UVs run 0 to 5 across the model, measured in metres of surface times
    DETAIL_DENSITY. So this texture cannot carry a *gradient*: anything with a
    direction to it, or any feature bigger than the 17 cm a tile covers, comes
    back as a stripe every 17 cm. Ruddier knuckles and paler palms are exactly
    that kind of variation, which is why the map was left flat.

    Mottling is the variation that survives tiling. value_noise wraps on the
    texture, so the pattern is continuous across the seam rather than cut, and
    blotches two to four centimetres across have no direction for the eye to
    latch a repeat onto. Two octaves: dermal blotching, and a finer speckle
    over it.

    Regional tone still cannot be done here. It wants a value per vertex or a
    second, non-tiling UV set, and the vertex layout has room for neither --
    see AGENTS.md.
    """
    blotch = value_noise(u, v, 5.0, 11) - 0.5
    speckle = value_noise(u, v, 13.0, 12) - 0.5

    warm = blotch * 1.30 + speckle * 0.70

    return tuple(max(0, min(255, int(base + warm * swing)))
                 for base, swing in zip(SKIN_BASE, SKIN_MOTTLE))


def value_noise(u: float, v: float, frequency: float, seed: int) -> float:
    """Cheap hash-based value noise with bilinear interpolation, in [0, 1]."""
    x, y = u * frequency, v * frequency
    x0, y0 = int(math.floor(x)), int(math.floor(y))
    fx, fy = x - x0, y - y0

    def hashed(ix: int, iy: int) -> float:
        # Wrap so the pattern tiles with the texture rather than seaming.
        ix %= int(frequency)
        iy %= int(frequency)
        h = (ix * 374761393 + iy * 668265263 + seed * 1442695040888963407) & 0xFFFFFFFF
        h = (h ^ (h >> 13)) * 1274126177 & 0xFFFFFFFF
        return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0

    # Smoothstep the interpolant so the gradients stay continuous, otherwise the
    # derived normal map shows grid creases.
    sx, sy = smoothstep(fx), smoothstep(fy)

    top = hashed(x0, y0) * (1 - sx) + hashed(x0 + 1, y0) * sx
    bottom = hashed(x0, y0 + 1) * (1 - sx) + hashed(x0 + 1, y0 + 1) * sx

    return top * (1 - sy) + bottom * sy


def skin_height(u: float, v: float) -> float:
    """Fine pore-scale detail, two octaves."""
    return (value_noise(u, v, 32.0, 1) * 0.65
            + value_noise(u, v, 64.0, 2) * 0.35)


def skin_normal_shade(u: float, v: float) -> tuple[int, int, int]:
    # Central differences on the height field give the tangent-space normal.
    step = 1.0 / 256.0
    # Pores are shallow. Anything stronger reads as crumpled foil rather than
    # skin once it catches a specular highlight.
    strength = 0.35

    dx = (skin_height(u + step, v) - skin_height(u - step, v)) * strength
    dy = (skin_height(u, v + step) - skin_height(u, v - step)) * strength

    nx, ny, nz = -dx, -dy, 1.0
    length = math.sqrt(nx * nx + ny * ny + nz * nz)

    return (int((nx / length * 0.5 + 0.5) * 255),
            int((ny / length * 0.5 + 0.5) * 255),
            int((nz / length * 0.5 + 0.5) * 255))


def skin_orm_shade(u: float, v: float) -> tuple[int, int, int]:
    # glTF packing: R occlusion, G roughness, B metallic. Skin is a dielectric,
    # so metallic stays at zero; roughness varies so highlights break up instead
    # of reading as plastic.
    #
    # The low octave is tied to the same blotching the base colour uses, and
    # tied *inversely*: the flushed patches are the ones with more blood and
    # more oil under them, so they are the shinier ones. Correlating the two
    # maps is what stops the roughness reading as an unrelated layer of dirt.
    blotch = value_noise(u, v, 5.0, 11) - 0.5

    roughness = 0.52 + 0.09 * value_noise(u, v, 16.0, 3) - 0.07 * blotch

    return (255, int(max(0.0, min(1.0, roughness)) * 255), 0)


def eye_orm_shade(u: float, v: float) -> tuple[int, int, int]:
    # The cornea is wet and near-mirror smooth; the surrounding sclera less so.
    du = (u - 0.25) * 2.0 * math.pi * math.sin(v * math.pi)
    dv = (v - 0.5) * math.pi
    radius = math.hypot(du, dv)

    roughness = 0.08 if radius < 0.44 else 0.30

    return (255, int(roughness * 255), 0)


def eye_shade(u: float, v: float) -> tuple[int, int, int]:
    """Sclera, limbal ring, iris fibres and pupil.

    The sphere's UVs put +Z (forward) at u = 0.25 on the equator, so the iris is
    centred there and the eye looks straight ahead.

    The iris used to be one flat disc of blue, which is what made the eye read
    as a printed bead. Three things fix that and none of them is expensive: a
    dark limbal ring around the outside, radial fibres running in from it, and a
    pupil edge that is not a hard step. The fibres are what the eye's own
    resolution actually notices at conversational distance -- a flat iris looks
    dead however well the shape around it is modelled.
    """
    du = (u - 0.25) * 2.0 * math.pi * math.sin(v * math.pi)
    dv = (v - 0.5) * math.pi
    radius = math.hypot(du, dv)

    if radius >= 0.46:
        # Sclera, with the faintest warm cast toward the corners so it is not a
        # flat white ball.
        tint = min(1.0, (radius - 0.46) * 1.6)
        return (243 - int(6 * tint), 240 - int(11 * tint), 236 - int(13 * tint))

    if radius >= 0.42:
        return (34, 42, 54)          # limbal ring

    if radius <= 0.15:
        return (14, 14, 18)          # pupil

    # Iris: fibres radiating from the pupil, darkening toward the limbus.
    angle = math.atan2(dv, du)
    fibre = 0.5 + 0.5 * math.cos(angle * 34.0 + math.sin(angle * 7.0) * 1.7)
    depth = (radius - 0.15) / 0.27

    shade = 0.62 + 0.38 * fibre - 0.34 * depth * depth

    return (int(52 + 58 * shade), int(74 + 78 * shade), int(96 + 84 * shade))


def main() -> None:
    assets = Path(__file__).resolve().parent.parent / "tests" / "assets"
    default_out = assets / "models" / "humanoid.gltf"

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, default=default_out)
    args = parser.parse_args()

    mesh = build()

    outward = mesh.outward_fraction()
    if outward < 0.99:
        raise SystemExit(
            f"Winding self-check failed: only {outward:.1%} of triangles face "
            "outward. The engine culls back faces, so the model would render "
            "inside out."
        )

    # The figure stands on y=0, so nothing may reach below it.
    #
    # This is checked rather than assumed because the way it breaks is silent
    # and indirect. The sole is authored above the floor with room to spare, and
    # then `foot_relief` displaces it along the surface normal -- which on the
    # underside of a foot points *down*, so the pads that ought to fill the sole
    # out instead drive it through the ground. Nothing errors, the winding check
    # still passes, and the figure renders with its heels buried a millimetre
    # into whatever it is standing on, which reads as "the floor is too high"
    # rather than as a bug in the foot.
    lowest = min(p[1] for p in mesh.positions)
    if lowest < 0.0:
        below = sum(1 for p in mesh.positions if p[1] < 0.0)
        raise SystemExit(
            f"Ground self-check failed: {below} vertices sit below y=0, the "
            f"lowest at {lowest * 1000:.2f} mm. The figure would stand in the "
            "floor rather than on it."
        )

    models = args.output.parent
    texture_dir = models.parent / "textures"
    models.mkdir(parents=True, exist_ok=True)
    texture_dir.mkdir(parents=True, exist_ok=True)

    write_png(texture_dir / "skin.png", 128, skin_shade)
    write_png(texture_dir / "eye.png", 256, eye_shade)
    write_png(texture_dir / "skinNormal.png", 256, skin_normal_shade)
    write_png(texture_dir / "skinOrm.png", 192, skin_orm_shade)
    write_png(texture_dir / "eyeOrm.png", 128, eye_orm_shade)

    export_gltf(mesh, args.output, {
        "skin": MaterialMaps("../textures/skin.png",
                             "../textures/skinNormal.png",
                             "../textures/skinOrm.png",
                             roughness=1.0),
        "eye": MaterialMaps("../textures/eye.png",
                            None,
                            "../textures/eyeOrm.png",
                            roughness=1.0),
    })

    influences = mesh.packed_influences()[1]
    blended = sum(1 for w in influences if w[1] > 0.0)

    height = max(p[1] for p in mesh.positions) - min(p[1] for p in mesh.positions)
    print(f"Wrote {args.output} (+ .bin)")
    print(f"  {len(mesh.positions)} vertices, {len(mesh.faces)} triangles")
    print(f"  {outward:.1%} outward-facing, height {height:.3f} units")
    swelling = sum(1 for f in mesh.flex_response if f > 0.05)
    folding = sum(1 for f in mesh.flex_response if f < -0.05)
    print(f"  flex response: {swelling} vertices swell, {folding} crease")
    darkest = min(mesh.occlusion)
    average = sum(mesh.occlusion) / len(mesh.occlusion)
    print(f"  occlusion: min {darkest:.2f}, mean {average:.2f}")
    print(f"  {len(JOINT_ORDER)} joints, {blended} vertices blended across bones")
    print(f"  parts: {', '.join(f'{n} ({m})' for n, m, _, _ in mesh.parts)}")


if __name__ == "__main__":
    main()
