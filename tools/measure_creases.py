#!/usr/bin/env python3
"""Normal *discontinuity* at every span boundary and end cap of every piece.

This exists because the obvious measurement does not work. Mean normal turn per
edge scored a badly banded skull at 5.65 degrees against the loft's 6.22 -- it
rated the broken surface better, because a crease and a curve are both turn and
averaging cannot tell them apart. Total turn is no better: a crown genuinely
turns 50 degrees in 25 mm.

What separates them is that a crease is a *step*. So each boundary is sampled on
both sides, each side's trend is fitted and extrapolated to the boundary, and
what is reported is the difference between the two extrapolations. Curvature,
however fierce, cancels; a discontinuity does not.

Measured this way the same skull read 9.4 degrees of crease over 21 boundaries
at the crown, and a 58.8 degree crease where its cap met its last section.

Usage:
    python tools/measure_creases.py
    python tools/measure_creases.py --piece head --verbose
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import body_field as bf  # noqa: E402
import sdf  # noqa: E402

DEGREES = 180.0 / np.pi

# A crease this small is below what the polygonised surface can carry anyway,
# and below what the bisection and the finite difference here can resolve.
NEGLIGIBLE = 0.05


def _surface(field, origins: np.ndarray, directions: np.ndarray,
             near: float, far: float, steps: int = 64) -> np.ndarray:
    """Bisect out from each origin along its own direction."""
    lo = np.full(len(origins), near)
    hi = np.full(len(origins), far)

    inside = field(origins + directions * lo[:, None])

    for _ in range(steps):
        mid = 0.5 * (lo + hi)
        here = field(origins + directions * mid[:, None])

        same = (here < 0) == (inside < 0)
        lo = np.where(same, mid, lo)
        inside = np.where(same, here, inside)
        hi = np.where(same, hi, mid)

    return origins + directions * (0.5 * (lo + hi))[:, None]


def _normals(field, points: np.ndarray, eps: float = 2e-6) -> np.ndarray:
    """Off the field, with a step far below a span.

    sdf.gradient uses 4e-4, which at the crown is half a span -- it averages
    straight across the thing being looked for.
    """
    out = np.empty_like(points)
    for axis in range(3):
        step = np.zeros(3)
        step[axis] = eps
        out[:, axis] = field(points + step) - field(points - step)

    return out / np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-30)


def _extrapolate(normals: np.ndarray) -> np.ndarray:
    """Straight-line fit per component, evaluated at the boundary.

    normals is (sites, samples, 3), ordered outward from the boundary.
    """
    offsets = np.arange(1, normals.shape[1] + 1, dtype=float)

    slope, intercept = np.polyfit(offsets, normals.transpose(1, 0, 2)
                                  .reshape(len(offsets), -1), 1)

    at_boundary = intercept.reshape(len(normals), 3)

    return at_boundary / np.maximum(
        np.linalg.norm(at_boundary, axis=1, keepdims=True), 1e-30)


def creases(piece: sdf.Piece, rays: int = 8, samples: int = 5,
            gap: float = 8e-6) -> tuple[np.ndarray, np.ndarray]:
    """(boundary heights, crease in degrees) for every interior span boundary.

    Sampled on `rays` meridians around the section rather than one, because the
    meridian that shows the least is not the same one everywhere: where a centre
    line bends in a plane, a point out along the perpendicular to that plane
    projects onto both neighbouring spans at the shared station, so the two
    agree exactly and that meridian reports nothing.
    """
    boundaries = np.arange(1, len(piece.start))
    if not len(boundaries):
        return boundaries, np.zeros(0)

    angles = np.arange(rays) * (2.0 * np.pi / rays)
    offsets = np.arange(1, samples + 1) * gap

    station = piece.start[boundaries]                       # (B, 3)
    axis = piece.unit[boundaries]
    u, v = piece.u[boundaries], piece.v[boundaries]

    # (B, rays, 3): outward directions, and the axis to slide along.
    outward = (np.cos(angles)[None, :, None] * u[:, None, :]
               + np.sin(angles)[None, :, None] * v[:, None, :])

    reach = 2.5 * float(piece.widest)

    sides = []
    for sign in (-1.0, 1.0):
        # (B, 1, samples, 3) -- the same point serves every ray -- widened to
        # (B, rays, samples, 3) so it lines up with the directions.
        origin = (station[:, None, None, :]
                  + sign * offsets[None, None, :, None] * axis[:, None, None, :])
        origin = np.broadcast_to(origin, (len(boundaries), rays, samples, 3))

        flat = origin.reshape(-1, 3)
        direction = np.repeat(outward.reshape(-1, 3), samples, axis=0)

        points = _surface(piece.distance, flat, direction, 1e-4, reach)
        normal = _normals(piece.distance, points)

        sides.append(_extrapolate(normal.reshape(-1, samples, 3)))

    turn = np.arccos(np.clip(np.einsum("ij,ij->i", sides[0], sides[1]),
                             -1.0, 1.0)) * DEGREES

    return boundaries, turn.reshape(len(boundaries), rays).max(axis=1)


def cap_crease(piece: sdf.Piece, rays: int = 8, samples: int = 5,
               gap: float = 8e-6) -> tuple[float, float]:
    """The same measurement where each end section hands over to its dome."""
    out = []

    for end in (0, 1):
        index = 0 if end == 0 else len(piece.start) - 1
        base = piece.start[0] if end == 0 else piece.start[-1] + piece.axis[-1]
        axis = piece.unit[index] * (-1.0 if end == 0 else 1.0)

        angles = np.arange(rays) * (2.0 * np.pi / rays)
        outward = (np.cos(angles)[:, None] * piece.u[index][None, :]
                   + np.sin(angles)[:, None] * piece.v[index][None, :])

        offsets = np.arange(1, samples + 1) * gap
        reach = 2.5 * float(piece.widest)

        sides = []
        for sign in (-1.0, 1.0):
            origin = (base[None, None, :] + sign * offsets[None, :, None]
                      * axis[None, None, :])
            origin = np.repeat(origin, rays, axis=0)

            direction = np.repeat(outward, samples, axis=0)

            points = _surface(piece.distance, origin.reshape(-1, 3),
                              direction, 1e-4, reach)
            sides.append(_extrapolate(
                _normals(piece.distance, points).reshape(-1, samples, 3)))

        turn = np.arccos(np.clip(np.einsum("ij,ij->i", sides[0], sides[1]),
                                 -1.0, 1.0)) * DEGREES
        out.append(float(turn.max()))

    return out[0], out[1]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--piece", help="only this one, by name")
    parser.add_argument("--rays", type=int, default=8)
    parser.add_argument("--verbose", action="store_true",
                        help="every boundary over the negligible threshold")
    args = parser.parse_args()

    _field, blends = bf.build_field()

    pieces = [b.piece for b in blends if isinstance(b.piece, sdf.Piece)]
    if args.piece:
        pieces = [p for p in pieces if p.name == args.piece]
        if not pieces:
            raise SystemExit(f"no piece named {args.piece!r}")

    print(f"{'piece':>16} {'spans':>6} {'total':>9} {'worst':>8} "
          f"{'at':>6} {'cap 0':>8} {'cap 1':>8}")

    total_worst = 0.0

    for piece in pieces:
        boundaries, turn = creases(piece, args.rays)
        low, high = cap_crease(piece, args.rays)

        worst = float(turn.max()) if len(turn) else 0.0
        where = int(boundaries[int(np.argmax(turn))]) if len(turn) else -1

        total_worst = max(total_worst, worst, low, high)

        print(f"{piece.name:>16} {len(piece.start):>6} {turn.sum():>9.3f} "
              f"{worst:>8.3f} {where:>6} {low:>8.3f} {high:>8.3f}")

        if args.verbose:
            for boundary, value in zip(boundaries, turn):
                if value > NEGLIGIBLE:
                    print(f"{'':>16}   span {boundary:>4} at "
                          f"y={piece.start[boundary][1]:.5f}: {value:.3f} deg")

    print()
    print(f"  worst crease anywhere: {total_worst:.3f} deg "
          f"({'clean' if total_worst < 1.0 else 'LOOK AT THIS'})")


if __name__ == "__main__":
    main()
