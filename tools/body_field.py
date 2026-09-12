#!/usr/bin/env python3
"""The whole humanoid as one distance field.

`generate_humanoid.py` authors the body as a set of swept and lofted forms and
then leaves them as separate closed shells -- measured on the shipped asset, 32
of them, sharing no topology, welding into nothing. Every seam is the
intersection curve of two solids that were never joined.

This assembles the *same* authored forms into one field. Nothing anatomical is
restated: the stations, the muscle groups, the relief tables and the skeleton
all come from generate_humanoid, and only the way they are combined changes --
`smin` in place of leaving them to intersect. What comes out is a single
connected manifold with a fillet at every junction, and the fillets are the
webbing: an interdigital web is what a smooth union of radius k *is*.

The blend radii below are the genuinely new authoring, and they are tapered
rather than constant. A shoulder needs a 30 mm fillet where the arm leaves the
trunk and none at all by the elbow; left constant it would simply fatten the
whole arm. `taper` is that falloff, and it is the same device that keeps
webbed fingers from becoming a mitten.
"""

from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import generate_humanoid as hm  # noqa: E402
import sdf  # noqa: E402

Vec3 = tuple[float, float, float]


# ---------------------------------------------------------------------------
# Junction radii. Each is (fillet radius, how far along the joining form the
# fillet is still forming). Sized from the joint they sit on: a shoulder really
# does carry more soft tissue across it than a wrist does.
# ---------------------------------------------------------------------------

# Sized to soften a junction, not to sculpt one. The first pass used radii up
# to 38 mm on the theory that a bigger fillet reads as more continuous. It does
# the opposite: a fillet that large stops being a transition and becomes a form
# of its own, and because its taper falls off along the joining limb the amount
# of material it adds rises and falls as it goes. Measured up the hip that came
# out as 1, 2, 10, 17, 9, 12, 18, 8 mm -- a raised ring around the body rather
# than a hip. Kept to roughly a third of the section they join, the junctions
# read as skin again.
JUNCTIONS = {
    "head":   (0.014, 0.055),
    "ear":    (0.005, 0.018),
    "arm":    (0.016, 0.080),
    "leg":    (0.018, 0.090),
    "hand":   (0.010, 0.035),
    "foot":   (0.012, 0.040),
    "digit":  (0.008, 0.010),
    "toe":    (0.006, 0.012),
}

# Widest fillet anywhere, which sets how far the narrow band has to reach: a
# smooth minimum can pull the surface toward a piece from this distance.
BLEND_CEILING = max(r for r, _ in JUNCTIONS.values())

# The most any muscle group swells a section, from MUSCLES. Piece needs it to
# keep its cull bound sound.
MAX_SWELL = max(amount for group in hm.MUSCLES.values() for _c, _s, amount, _t in group)


def taper(anchor: Vec3, axis: Vec3, radius: float, reach: float,
          along: bool = False):
    """A fillet radius that is full strength at a junction and gone `reach` away.

    By straight-line distance from the joint, not by travel along the joining
    limb. The along-axis form seems more anatomical -- it keeps a shoulder
    fillet off the ribs beside it -- but it is not monotonic in the thing that
    matters. A point on the pelvis 40 mm out from the hip and a point on the
    thigh 40 mm down both sit at similar radii, yet the axial measure gives them
    very different blend strengths, so the material the fillet adds rises and
    falls as it works around the joint. Measured up the hip that came out as
    1, 2, 10, 17, 9, 12, 18, 8 mm -- a raised ring rather than a hip.

    Distance from the joint is monotonic by construction, so the fillet can only
    fade outwards. `along=True` keeps the old behaviour for the digits, where
    the point really is to span *across* to a neighbour rather than to close
    around the finger.
    """
    anchor = np.asarray(anchor, dtype=float)
    axis = np.asarray(hm.normalise(axis), dtype=float)

    def radius_at(points: np.ndarray) -> np.ndarray:
        offset = points - anchor

        if along:
            measure = np.maximum(offset @ axis, 0.0)
        else:
            measure = np.linalg.norm(offset, axis=1)

        return radius * np.exp(-(measure / reach) ** 2)

    return radius_at


def joint(name: str) -> Vec3:
    return hm.SKELETON[name][1]


def direction(a: str, b: str) -> Vec3:
    return hm.normalise(hm.sub(joint(b), joint(a)))


# ---------------------------------------------------------------------------
# Pieces, each from the table generate_humanoid already authors
# ---------------------------------------------------------------------------

# The basis a loft's half-extents are written against: half_u across X, half_v
# through Z, matching what basis_for((0, 1, 0)) returns. Fixed for the whole
# piece so a wandering Z centre cannot roll the ellipse between spans.
LOFT_FRAME = ((-1.0, 0.0, 0.0), (0.0, 0.0, 1.0))


def loft_stations(stations) -> list[tuple[Vec3, float, float]]:
    """(height, half X, half Z, Z centre) -> the swept form on the Y axis.

    basis_for((0, 1, 0)) returns u along -X and v along +Z, so half_u is the
    width and half_v the depth -- the same ellipse add_loft rings, just
    parametrised from a different starting angle, which a field cannot see.
    """
    return [((0.0, height, offset_z), half_x, half_z)
            for height, half_x, half_z, offset_z in stations]


def torso_piece() -> sdf.Piece:
    return sdf.Piece("torso", loft_stations(
        hm.resample_stations(hm.TORSO_STATIONS, hm.TORSO_SUBDIVISIONS)),
        cap_rise=(hm.CAP_RISE, hm.CAP_RISE), frame=LOFT_FRAME)


def head_piece() -> sdf.Piece:
    # CAP_HEAD_RISE, not the default: the head's stations already carry the
    # profile almost to the crown, so its dome only has to close the last few
    # millimetres. Capping it like a capsule instead adds a whole section radius
    # of skull and turns the head into a pointed egg -- which is the exact
    # failure the comments beside HEAD_STATIONS describe fighting.
    return sdf.Piece("head", loft_stations(
        hm.resample_stations(hm.HEAD_STATIONS, hm.HEAD_SUBDIVISIONS)),
        cap_rise=hm.CAP_HEAD_RISE, frame=LOFT_FRAME)


def ear_piece(sign: float) -> sdf.Piece:
    stations = [((centre[0] * sign, centre[1], centre[2]), half_u, half_v)
                for centre, half_u, half_v in hm.EAR_STATIONS]

    return sdf.Piece(f"ear{sign:+.0f}", stations)


def limb_shape(chain, sign: float):
    """Vectorised `hm.limb_shape`: muscle swell for many points at once.

    A transliteration of the scalar version rather than a reinterpretation --
    same nearest-bone parameter, same gaussian along the bone, same squared
    facing term, same sin(pi t) seam that vanishes the swell at both ends of a
    bone so neighbouring segments never disagree about where the surface is.

    It has to be vectorised because it is called once per span per piece over
    the whole sample band. Called per point in a Python loop instead, the body
    does not finish polygonising at all -- which is how this was found.
    """
    joints = [name for name, _r, _f, _g, _b in chain]

    starts = np.array([joint(name) for name in joints[:-1]], dtype=float)
    ends = np.array([joint(name) for name in joints[1:]], dtype=float)
    spans = ends - starts
    span_sq = np.einsum("ij,ij->i", spans, spans)

    # Muscle group of the bone *leaving* each joint, matching chain[index][3].
    groups = [chain[index][3] for index in range(len(joints) - 1)]

    def shape(centres: np.ndarray, outward: np.ndarray) -> np.ndarray:
        count = len(centres)

        distances = np.empty((count, len(starts)))
        parameters = np.empty((count, len(starts)))

        for bone in range(len(starts)):
            t = np.clip((centres - starts[bone]) @ spans[bone] / span_sq[bone], 0.0, 1.0)
            gap = centres - (starts[bone] + np.outer(t, spans[bone]))

            distances[:, bone] = np.einsum("ij,ij->i", gap, gap)
            parameters[:, bone] = t

        # Nearest bone, not cumulative distance along the chain: a limb bends,
        # so the outside of an elbow is further along the polyline than the
        # inside of the same cross-section.
        nearest = np.argmin(distances, axis=1)
        t = parameters[np.arange(count), nearest]
        seam = np.sin(np.pi * t)

        swell = np.zeros(count)

        for bone in range(len(starts)):
            here = nearest == bone
            if not here.any():
                continue

            for centre_t, spread, amount, token in hm.MUSCLES.get(groups[bone], []):
                facing = np.maximum(outward[here] @ np.asarray(hm.muscle_direction(token, sign)), 0.0)
                falloff = np.exp(-((t[here] - centre_t) / spread) ** 2)

                swell[here] += amount * falloff * facing * facing * seam[here]

        return swell

    return shape


def limb_piece(sign: float, chain) -> sdf.Piece:
    """One arm or leg, with its muscles, exactly as add_limb shapes it."""
    joints = [name for name, _r, _f, _g, _b in chain]
    points = [joint(name) for name in joints]

    stations: list[tuple[Vec3, float, float]] = []
    for index, (_name, radius, flatten, _group, bulge) in enumerate(chain):
        stations.append((points[index], radius, radius * flatten))

        if index + 1 < len(chain):
            ahead = points[index + 1]
            mid = tuple((points[index][i] + ahead[i]) * 0.5 for i in range(3))
            swollen = (radius + chain[index + 1][1]) * 0.5 * (1.0 + bulge)
            halfway = (flatten + chain[index + 1][2]) * 0.5
            stations.append((mid, swollen, swollen * halfway))

    # A leg's bones sit right on basis_for's automatic pole switch, so the
    # reference is passed explicitly or the frame flips part-way down the chain.
    return sdf.Piece(
        f"limb:{joints[0]}",
        hm.resample_swept(stations, hm.LIMB_SUBDIVISIONS),
        reference=(0.0, 0.0, 1.0) if joints[0].startswith("hip") else None,
        shape=limb_shape(chain, sign),
        max_swell=MAX_SWELL,
    )


# The four below take their stations straight from generate_humanoid rather than
# restating them. They used to hold their own copies, which is how they came to
# describe a hand and a foot the generator had stopped building: the tables were
# retuned in one place only, and nothing errored -- the field path simply
# polygonised the older figure. `toe_piece` was the exception that made it
# visible, because TOES gained a column and the copy here failed to unpack.


def palm_piece(side: str, sign: float) -> sdf.Piece:
    return sdf.Piece(f"palm.{side}",
                     hm.resample_swept(hm.palm_stations(side, sign),
                                       hm.PALM_SUBDIVISIONS))


def digit_piece(name: str, side: str, sign: float) -> sdf.Piece:
    _forward, _anterior, palm_normal = hm.hand_frame(side, sign)

    return sdf.Piece(f"{name}.{side}",
                     hm.resample_swept(hm.digit_stations(name, side),
                                       hm.DIGIT_SUBDIVISIONS),
                     reference=palm_normal)


def foot_piece(side: str, sign: float) -> sdf.Piece:
    return sdf.Piece(f"foot.{side}",
                     hm.resample_swept(hm.foot_stations(side),
                                       hm.FOOT_SUBDIVISIONS))


def toe_piece(side: str, sign: float, index: int) -> sdf.Piece:
    return sdf.Piece(f"toe{index}.{side}",
                     hm.resample_swept(hm.toe_stations(index, side, sign),
                                       hm.TOE_SUBDIVISIONS))


# ---------------------------------------------------------------------------
# Assembly
# ---------------------------------------------------------------------------

# Membranes, for the junctions a fillet provably cannot reach. Measured on the
# hand prototype, the thumb and index knuckles are 62 mm apart and `smin` put at
# most 0.12 mm of tissue between them, leaving the first web space open past
# 12 mm -- while a radius wide enough to close it inflated the thumb base into a
# blob. A thenar web is a sheet, not a fillet.
#
# (name, first curve joints, second curve joints, thickness, taper, fillet).
MEMBRANES = [
    # Taper ends at 0.6 rather than 1.0: run the full length of the phalanges
    # and the sheet stops being a web and starts being a mitten. A commissure
    # reaches about a third of the way down the proximal phalanx.
    ("thenar", ("thumb.{s}", "thumb2.{s}"), ("index.{s}", "index2.{s}"), 0.009, (0.0, 0.6), 0.008),
]


def membrane_blends(side: str) -> list[sdf.Blend]:
    out = []

    for name, first, second, thickness, taper_range, fillet in MEMBRANES:
        sheet = sdf.Membrane(
            f"{name}.{side}",
            [joint(j.format(s=side)) for j in first],
            [joint(j.format(s=side)) for j in second],
            thickness,
            taper_range,
        )
        out.append(sdf.Blend(sheet, fillet))

    return out


def build_blends() -> list[sdf.Blend]:
    """The whole body, folded in one form at a time.

    Order is anatomical and it matters: each form blends against everything
    already accumulated, so by the time the middle finger is folded in the index
    is part of what it blends against -- which is where finger-to-finger webbing
    comes from, as opposed to each finger merely webbing to the palm.
    """
    blends = [sdf.Blend(torso_piece())]

    radius, reach = JUNCTIONS["head"]
    blends.append(sdf.Blend(head_piece(),
                            taper(joint("neck"), direction("neck", "head"), radius, reach)))

    radius, reach = JUNCTIONS["ear"]
    for sign in (1.0, -1.0):
        anchor = (hm.EAR_STATIONS[0][0][0] * sign, hm.EAR_STATIONS[0][0][1], hm.EAR_STATIONS[0][0][2])
        blends.append(sdf.Blend(ear_piece(sign), taper(anchor, (sign, 0.0, 0.0), radius, reach)))

    for sign, chain in hm.LIMB_CHAINS:
        joints = [name for name, _r, _f, _g, _b in chain]
        leg = joints[0].startswith("hip")
        radius, reach = JUNCTIONS["leg" if leg else "arm"]
        blends.append(sdf.Blend(limb_piece(sign, chain),
                                taper(joint(joints[0]), direction(joints[0], joints[1]),
                                      radius, reach)))

    for side, sign in (("L", 1.0), ("R", -1.0)):
        forward, _a, _n = hm.hand_frame(side, sign)

        radius, reach = JUNCTIONS["hand"]
        blends.append(sdf.Blend(palm_piece(side, sign),
                                taper(joint(f"wrist.{side}"), forward, radius, reach)))

        radius, reach = JUNCTIONS["digit"]
        for name in [f[0] for f in hm.FINGERS] + ["thumb"]:
            axis = direction(f"{name}.{side}", f"{name}2.{side}")
            blends.append(sdf.Blend(digit_piece(name, side, sign),
                                    taper(joint(f"{name}.{side}"), axis, radius, reach,
                                          along=True)))

        # After the digits, so the sheet blends against digits already present.
        blends += membrane_blends(side)

        radius, reach = JUNCTIONS["foot"]
        blends.append(sdf.Blend(foot_piece(side, sign),
                                taper(joint(f"ankle.{side}"), (0.0, 0.0, 1.0), radius, reach)))

        radius, reach = JUNCTIONS["toe"]
        for index in range(len(hm.TOES)):
            blends.append(sdf.Blend(toe_piece(side, sign, index),
                                    taper(joint(f"toe.{side}"), (0.0, 0.0, 1.0), radius, reach)))

    return blends


def relief_features() -> list:
    """Every relief table, mirror-expanded, as plain tuples for ReliefField."""
    features = []

    for table in (hm.TORSO_RELIEF, hm.HEAD_RELIEF):
        for f in hm.expand_relief(table):
            features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

    for sign in (1.0, -1.0):
        for f in hm.expand_relief(hm.ear_relief(sign) if hasattr(hm, "ear_relief")
                                  else []):
            features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

    for side, sign in (("L", 1.0), ("R", -1.0)):
        for f in hm.expand_relief(hm.palm_relief(side, sign)):
            features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

        for f in hm.expand_relief(hm.knuckle_relief(side, sign)):
            features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

        for name in [f[0] for f in hm.FINGERS] + ["thumb"]:
            for f in hm.expand_relief(hm.digit_relief(name, side, sign)):
                features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

        for f in hm.expand_relief(hm.foot_relief(side, sign)):
            features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

        for index in range(len(hm.TOES)):
            for f in hm.expand_relief(hm.toe_relief(index, side, sign)):
                features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

        # Applied over forefoot and toes together, as knuckle_relief is over palm
        # and fingers. Listed here for the same reason everything else is: a
        # table this path forgets is a form the field quietly stops describing.
        for f in hm.expand_relief(hm.ball_relief(side, sign)):
            features.append((f.centre, f.radii, f.amount, f.direction, f.frame))

    return features


def build_field(blend: bool = True, relief: bool = True):
    blends = build_blends()
    field = sdf.make_field(blends, blend)

    if relief:
        field = sdf.ReliefField(field, relief_features())

    return field, blends


# Where triangles are worth more than their area suggests: (landmark, radius,
# extra weight). Decimation spends a budget in proportion to area unless told
# otherwise, and area is exactly the wrong measure here -- a thigh is nearly
# developable and a knuckle is not.
DETAIL_SITES = [
    ("head", 0.13, 7.0),
    ("neck", 0.07, 2.0),
]


def detail_importance(points: np.ndarray) -> np.ndarray:
    """Per-vertex resistance to collapse. 1 is ordinary skin."""
    weight = np.ones(len(points))

    sites = [(joint(name), radius, amount) for name, radius, amount in DETAIL_SITES]

    for side in ("L", "R"):
        sites.append((joint(f"palm.{side}"), 0.075, 8.0))
        for name in [f[0] for f in hm.FINGERS] + ["thumb"]:
            for suffix in ("", "2", "3"):
                sites.append((joint(f"{name}{suffix}.{side}"), 0.028, 10.0))
        sites.append((joint(f"toe.{side}"), 0.055, 4.0))
        sites.append((joint(f"ankle.{side}"), 0.055, 2.0))

    for centre, radius, amount in sites:
        offset = points - np.asarray(centre, dtype=float)
        falloff = np.exp(-(np.einsum("ij,ij->i", offset, offset) / (radius * radius)))
        weight += amount * falloff

    return weight


def bounds(blends: list[sdf.Blend], pad: float = 0.0) -> tuple[np.ndarray, np.ndarray]:
    lo = np.min([b.piece.lo for b in blends], axis=0) - pad
    hi = np.max([b.piece.hi for b in blends], axis=0) + pad

    return lo, hi
