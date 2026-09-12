#!/usr/bin/env python3
"""Measures every junction on the body, blended field against plain union.

The question at each junction is not "does it look smooth" but "how much tissue
is there, and does it stop where it should". Both halves matter: a junction with
no tissue is a notch, and a junction whose tissue never stops is a mitten. The
hand prototype needed exactly this to tell the two apart, because the fingers
there are 20 mm apart and 21 mm across, so asking whether a midpoint is "inside"
answers nothing.

The measurement is the outermost surface crossing along a probe direction, taken
from the line joining two landmarks. Run against the union as a control, the
difference between the two columns is the tissue the blend added -- and where
that difference is ~0, `smin` has failed to bridge the gap and a membrane is
needed instead.

Usage:
    python tools/measure_body.py [--stations 7]
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import body_field as bf  # noqa: E402
import generate_humanoid as hm  # noqa: E402

Vec3 = tuple[float, float, float]


def surface_height(field, origins: np.ndarray, direction: np.ndarray,
                   far: float = 0.09, steps: int = 400) -> np.ndarray:
    """Distance from each origin out along `direction` to the surface.

    Marched inward from `far` so the *outermost* crossing is the one found.
    Between two forms the interesting question is how far out the skin bridges,
    and a ray started at the origin would find the near wall of whichever form
    it began inside. NaN where the ray never enters the surface at all, which is
    the signature of an open gap.
    """
    direction = np.asarray(direction, dtype=float)
    direction = direction / np.linalg.norm(direction)

    ts = np.linspace(far, 0.0, steps)
    samples = np.empty((len(origins), steps))

    for index, t in enumerate(ts):
        samples[:, index] = field(origins + direction * t)

    inside = samples < 0.0
    any_inside = inside.any(axis=1)
    first = np.argmax(inside, axis=1)

    height = np.full(len(origins), np.nan)
    valid = any_inside & (first > 0)

    if valid.any():
        rows = np.nonzero(valid)[0]
        near = first[rows]
        a = samples[rows, near - 1]
        b = samples[rows, near]
        ta, tb = ts[near - 1], ts[near]

        # Linear crossing between the last outside sample and the first inside.
        fraction = a / np.where(np.abs(a - b) < 1e-12, 1.0, a - b)
        height[rows] = ta + (tb - ta) * fraction

    # A ray that starts inside was never outside to begin with: report the far
    # limit rather than a crossing, so it cannot be mistaken for thin tissue.
    height[any_inside & (first == 0)] = far

    return height


class Junction:
    """Two landmarks, a sweep axis along the joining form, and a probe direction.

    `probe` is the direction the gap opens in -- for two fingers that is the
    palm normal, for an arm against a chest it is forward. Measuring along it
    from the line joining the landmarks is what separates "skin bridges the gap"
    from "the two forms happen to touch".
    """

    def __init__(self, name: str, a: Vec3, b: Vec3, axis: Vec3, probe: Vec3,
                 stations: tuple[float, ...]) -> None:
        self.name = name
        self.a = np.asarray(a, dtype=float)
        self.b = np.asarray(b, dtype=float)
        self.axis = np.asarray(hm.normalise(axis), dtype=float)
        self.probe = np.asarray(hm.normalise(probe), dtype=float)
        self.stations = stations

    def origins(self) -> np.ndarray:
        midpoint = (self.a + self.b) * 0.5

        return midpoint + np.outer(np.asarray(self.stations), self.axis)

    def gap(self) -> float:
        return float(np.linalg.norm(self.b - self.a))


def junctions(side: str = "L") -> list[Junction]:
    def at(name: str) -> Vec3:
        return hm.SKELETON[name][1]

    sign = 1.0 if side == "L" else -1.0
    _forward, _anterior, palm_normal = hm.hand_frame(side, sign)

    metres = (-0.006, 0.0, 0.006, 0.012, 0.018, 0.026, 0.034)

    out = [
        # The control: proven to produce a web that stops by 26 mm.
        Junction(f"index-middle ({side})", at(f"index.{side}"), at(f"middle.{side}"),
                 hm.sub(at(f"index2.{side}"), at(f"index.{side}")), palm_normal, metres),
        # Known to fail with smin alone: 62 mm apart, so no fillet can bridge it.
        Junction(f"thumb-index ({side})", at(f"thumb.{side}"), at(f"index.{side}"),
                 hm.sub(at(f"thumb2.{side}"), at(f"thumb.{side}")), palm_normal, metres),
    ]

    # Axilla: the upper arm against the side of the chest. The gap opens
    # forward, and the sweep runs down the arm from the shoulder.
    out.append(Junction(
        f"axilla ({side})", at(f"shoulder.{side}"), at("chest"),
        hm.sub(at(f"elbow.{side}"), at(f"shoulder.{side}")), (0.0, 0.0, 1.0),
        (0.0, 0.02, 0.04, 0.06, 0.09, 0.12, 0.16)))

    # Neck into the shoulder -- the trapezius sweep, which on a union is a step.
    out.append(Junction(
        f"neck-shoulder ({side})", at("neck"), at(f"clavicle.{side}"),
        hm.sub(at(f"clavicle.{side}"), at("neck")), (0.0, 0.0, 1.0),
        (-0.02, 0.0, 0.02, 0.04, 0.06, 0.08, 0.10)))

    # Groin: the two thighs against the pelvis.
    out.append(Junction(
        "groin", at("hip.L"), at("hip.R"),
        hm.sub(at("knee.L"), at("hip.L")), (0.0, 0.0, 1.0),
        (-0.02, 0.0, 0.02, 0.05, 0.08, 0.12, 0.16)))

    # Ankle and wrist, where a separately-built form plugs into a limb.
    out.append(Junction(
        f"wrist ({side})", at(f"wrist.{side}"), at(f"palm.{side}"),
        hm.sub(at(f"palm.{side}"), at(f"wrist.{side}")), palm_normal,
        (-0.02, -0.01, 0.0, 0.01, 0.02, 0.03, 0.04)))

    return out


def fill_volume(union, blended, centre: Vec3, reach: float,
                resolution: float = 0.004, threshold: float = 0.0005) -> dict:
    """How much tissue the blend added near a junction, and over what span.

    The ray probe above answers the finger case well and is how the hand
    prototype's numbers were taken, but it cannot be pointed at a shoulder: the
    landmarks there are 200 mm apart, so the midpoint between them lies *inside*
    the torso and the ray never leaves solid material. Those junctions reported
    a flat 90.00 mm, which was the far clamp rather than a measurement.

    Subtracting the two fields sidesteps the geometry entirely. A smooth minimum
    only ever lowers the field, and lowering a distance function by d moves its
    surface outward by d, so `union - blended` *is* the thickness of tissue the
    blend introduced at that point -- no rays, no inside/outside test, and no
    way for a landmark in the wrong place to fake a result.
    """
    centre = np.asarray(centre, dtype=float)

    steps = int(2 * reach / resolution) + 1
    axis = np.linspace(-reach, reach, steps)
    gx, gy, gz = np.meshgrid(axis, axis, axis, indexing="ij")

    points = centre + np.stack([gx.ravel(), gy.ravel(), gz.ravel()], axis=1)

    straight = union(points)
    added = straight - blended(points)

    # Only *on* the union surface. The field difference is non-zero deep inside
    # the solid as well -- smin lowers the value everywhere the two forms are
    # within k, including well below the skin -- and counting that reports the
    # sample box's own diagonal as the span of the web. What matters is how far
    # the blend moved the surface, so restrict to where the surface is.
    on_surface = np.abs(straight) < 2.0 * resolution

    hit = on_surface & (added > threshold)
    if not hit.any():
        return {"peak": 0.0, "span": 0.0, "at": None}

    where = points[hit]
    best = np.where(hit, added, -np.inf)

    # `span` is the extent of *all* blending inside the sample box, not of one
    # junction: a box around two knuckles also contains the palm and the
    # neighbouring digits, each with its own blend running. Read `peak` for
    # whether a junction bridged at all -- that is what this is for -- and use
    # the ray probe for the shape of an individual web.
    return {
        "peak": float(added[hit].max()),
        "span": float(np.linalg.norm(where.max(axis=0) - where.min(axis=0))),
        "at": points[int(np.argmax(best))],
    }


# (label, landmarks, sample reach, whether a junction is expected there).
# The last two are negative controls: a knee and an elbow sit in the middle of a
# single continuous sweep, so there is no junction to bridge and the blend must
# leave them completely alone. A non-zero reading there would mean a taper is
# leaking into surface it has no business touching.
SITES = [
    ("index-middle web (L)", ("index.L", "middle.L"), 0.030, True),
    ("thenar web (L)", ("thumb.L", "index.L"), 0.055, True),
    ("axilla (L)", ("shoulder.L",), 0.070, True),
    ("neck-shoulder (L)", ("clavicle.L",), 0.070, True),
    ("hip-thigh (L)", ("hip.L",), 0.070, True),
    ("wrist (L)", ("wrist.L",), 0.045, True),
    ("ankle (L)", ("ankle.L",), 0.045, True),
    ("neck-jaw", ("neck",), 0.060, True),
    ("knee (L) [control]", ("knee.L",), 0.055, False),
    ("elbow (L) [control]", ("elbow.L",), 0.050, False),
]


def report_fill() -> None:
    """Tissue added at every junction. Near-zero means smin could not bridge it
    and a membrane is wanted instead."""
    blended, _ = bf.build_field(blend=True, relief=False)
    union, _ = bf.build_field(blend=False, relief=False)

    print(f"{'junction':>22}  {'peak fill':>10}  {'span':>8}")

    for name, joints, reach, expected in SITES:
        points = [hm.SKELETON[j][1] for j in joints]
        centre = tuple(sum(p[i] for p in points) / len(points) for i in range(3))

        result = fill_volume(union, blended, centre, reach)
        bridged = result["peak"] > 0.0015

        if expected and not bridged:
            verdict = "   <- no bridge; wants a membrane"
        elif not expected and bridged:
            verdict = "   <- blend leaking into mid-sweep surface"
        else:
            verdict = ""

        print(f"{name:>22}  {result['peak'] * 1000:7.2f} mm  "
              f"{result['span'] * 1000:5.0f} mm{verdict}")

    print()


def report(stations: int = 7) -> None:
    blended, blends = bf.build_field(blend=True, relief=False)
    union, _ = bf.build_field(blend=False, relief=False)

    print(f"{len(blends)} pieces\n")

    for junction in junctions("L"):
        origins = junction.origins()

        straight = surface_height(union, origins, junction.probe)
        curved = surface_height(blended, origins, junction.probe)

        print(f"{junction.name} -- landmarks {junction.gap() * 1000:.0f} mm apart")
        print(f"    {'along':>8}  {'union':>9}  {'blended':>9}  {'added':>9}")

        for index, offset in enumerate(junction.stations):
            a, b = straight[index], curved[index]

            def show(v):
                return "    open" if np.isnan(v) else f"{v * 1000:6.2f} mm"

            added = "      --" if (np.isnan(a) or np.isnan(b)) else f"{(b - a) * 1000:+6.2f} mm"
            print(f"    {offset * 1000:+6.0f} mm  {show(a):>9}  {show(b):>9}  {added:>9}")

        print()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stations", type=int, default=7)
    parser.add_argument("--rays", action="store_true",
                        help="also run the ray probe (meaningful between digits only)")
    args = parser.parse_args()

    report_fill()

    if args.rays:
        report(args.stations)


if __name__ == "__main__":
    main()
