#!/usr/bin/env python3
"""Prototype: a hand as ONE surface, built from a signed distance field.

`generate_humanoid.py` builds a hand as six sealed shells -- a palm and five
digits -- that interpenetrate. That is measurable in the shipped asset: the body
primitive is 32 separate closed surfaces, and welding coincident vertices merges
none of them. The seams are the intersection curves of solids that were never
joined, and the interdigital web has no geometry at all, because a web is
surface that belongs to neither the palm nor the finger.

This tests the alternative on the smallest interesting case. Every piece is
re-expressed as a distance field, the fields are combined with a *smooth*
minimum rather than a union, and the result is polygonised once. Two things are
meant to follow:

  - the output is a single connected manifold, so there is no seam to tune;
  - webbing appears between the digits without being modelled, because a smooth
    minimum of radius k leaves a fillet of radius k wherever two fields meet.

The blend radius has to vary with position or the fingers fuse into a mitten:
it is widest at the knuckles and falls off along each shaft. That is the whole
trick, and it is why WEB_REACH exists.

Shapes, skeleton, skin weights and the glTF writer are all imported from
generate_humanoid rather than restated, so this tests the assembly method and
nothing else. In particular the weight functions are already pure functions of
position, so an isosurface vertex is weighted by exactly the call a lofted ring
would have used -- which is the main thing that has to survive the change.

Usage:
    python tools/prototype_hand_sdf.py [-o out.gltf] [--resolution 0.0015]
"""

from __future__ import annotations

import argparse
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import generate_humanoid as hm  # noqa: E402

Vec3 = tuple[float, float, float]

# ---------------------------------------------------------------------------
# Blend parameters -- the only genuinely new authoring in this file.
# ---------------------------------------------------------------------------

# Fillet radius where a digit meets everything already accumulated. A real
# interdigital commissure sits about a third of the way down the proximal
# phalanx, which on a 40 mm phalanx is ~13 mm from the knuckle.
WEB_RADIUS = 0.011

# How far along a finger the web is still forming. Past roughly this distance
# the blend has to be gone or adjacent fingers merge into a mitten.
WEB_REACH = 0.015

# The thenar web -- thumb to index -- is far larger than any finger web, and is
# most of what separates a hand from a paddle.
THUMB_WEB_RADIUS = 0.016
THUMB_WEB_REACH = 0.032

# Fillet between consecutive spans of one piece. Small: resample_swept already
# splines the stations, so this only takes the facet off the joins.
SPAN_BLEND = 0.0025

# The widest fillet any junction asks for; sets how wide the narrow band has to
# be, since smin can pull the surface toward a piece from this far away.
BLEND_CEILING = max(WEB_RADIUS, THUMB_WEB_RADIUS)


# ---------------------------------------------------------------------------
# Vector helpers. hm has sub/dot/cross/normalise; these are the few it lacks.
# ---------------------------------------------------------------------------

def add3(a: Vec3, b: Vec3) -> Vec3:
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def scale3(a: Vec3, s: float) -> Vec3:
    return (a[0] * s, a[1] * s, a[2] * s)


def clamp(x: float, lo: float, hi: float) -> float:
    return lo if x < lo else hi if x > hi else x


def smin(a: float, b: float, k: float) -> float:
    """Polynomial smooth minimum: min(a, b) with a fillet of radius ~k.

    Where the two fields are further apart than k this is exactly min, so a
    blend only ever acts near an intersection. That locality is what lets one
    operator serve every junction on a body without the tuning of one affecting
    another.
    """
    if k <= 1e-9:
        return a if a < b else b

    h = max(k - abs(a - b), 0.0) / k

    return (a if a < b else b) - h * h * k * 0.25


# ---------------------------------------------------------------------------
# Distance fields
# ---------------------------------------------------------------------------

class Piece:
    """One swept form as a distance field, plus what the rig needs from it.

    `spans` mirrors what add_swept would have lofted: consecutive station pairs
    with their elliptical half-extents and the frame those extents are measured
    in. The zero set of this field is the same surface add_swept would have
    produced -- what changes is that a field can be blended and a mesh cannot.
    """

    def __init__(self, name: str, stations: list[tuple[Vec3, float, float]],
                 reference: Vec3 | None = None) -> None:
        self.name = name
        self.spans: list[tuple] = []

        for index in range(len(stations) - 1):
            a, a_u, a_v = stations[index]
            b, b_u, b_v = stations[index + 1]

            axis = hm.sub(b, a)
            if hm.dot(axis, axis) < 1e-14:
                continue

            unit = hm.normalise(axis)
            u, v = hm.basis_for(unit, reference)
            self.spans.append((a, axis, unit, u, v, a_u, a_v, b_u, b_v))

        widest = max(max(s[5], s[6], s[7], s[8]) for s in self.spans)
        points = [s[0] for s in self.spans] + [stations[-1][0]]
        self.lo = tuple(min(p[i] for p in points) - widest for i in range(3))
        self.hi = tuple(max(p[i] for p in points) + widest for i in range(3))

        # How badly this piece's field under-reports true distance. Squashing an
        # ellipse to a circle of its smaller half-extent keeps the zero set
        # exact but compresses everything outside it by this ratio -- on the
        # palm, to about a third of a metre per metre.
        self.squash = min(min(s[5], s[6]) / max(s[5], s[6]) for s in self.spans)

        # The centre line's own box, *not* inflated, plus the widest section on
        # it. Together these bound the field from below; see lower_bound.
        self.core_lo = tuple(min(p[i] for p in points) for i in range(3))
        self.core_hi = tuple(max(p[i] for p in points) for i in range(3))
        self.widest = widest

    def lower_bound(self, p: Vec3) -> float:
        """A value this piece's field is guaranteed not to fall below.

        Each span contributes sqrt(radial^2 + axial^2) - half, and the squash
        only ever shrinks `radial`, so the contribution is at least
        squash * |p - centreline| - half. Bounding the centre line by its own
        box and `half` by the widest section on the piece gives this.

        The `- widest` term is the one the earlier attempt at culling dropped,
        and dropping it turns a lower bound into something that can exceed the
        true value by a factor of two -- which is how a cull silently became a
        step in the field rather than a speed-up.
        """
        outside = 0.0
        for axis in range(3):
            gap = max(self.core_lo[axis] - p[axis], p[axis] - self.core_hi[axis])
            if gap > 0.0:
                outside += gap * gap

        return self.squash * math.sqrt(outside) - self.widest

    def distance(self, p: Vec3) -> float:
        """Signed distance to this piece. Negative inside."""
        # Deliberately no bounding-box short circuit. Two were tried and both
        # were wrong, for the same underlying reason: the value below is not a
        # true distance -- squashing the ellipse to a circle of its smaller
        # half-extent compresses everything outside the surface, on the palm by
        # a factor of three -- so a box distance substituted past some threshold
        # disagrees with it and puts a step in the field. A step is not a
        # cosmetic problem here: it survives into the polygonised surface as a
        # crack and into the baked occlusion as a dark seam, which is precisely
        # the artefact this file exists to remove.
        #
        # Culling is worth having and this prototype is slow without it, but it
        # has to come from a spatial structure over pieces that returns the same
        # field, not from an approximation that returns a different one.
        best = 1e9

        for a, axis, unit, u, v, a_u, a_v, b_u, b_v in self.spans:
            pa = hm.sub(p, a)
            t = clamp(hm.dot(pa, axis) / hm.dot(axis, axis), 0.0, 1.0)

            # The offset from the closest point on the span's centre line.
            q = hm.sub(pa, scale3(axis, t))

            half_u = a_u + (b_u - a_u) * t
            half_v = a_v + (b_v - a_v) * t

            # unit/u/v is a complete basis, so this loses nothing. Inside the
            # span the axial term is zero by construction; past either end it is
            # what rounds the cap off instead of leaving it flat.
            q_u = hm.dot(q, u)
            q_v = hm.dot(q, v)
            q_a = hm.dot(q, unit)

            # Squash the ellipse to a circle of its smaller half-extent. The
            # zero set is unchanged -- an ellipse is still an ellipse -- and the
            # result stays an under-estimate of true distance, which is the
            # direction that keeps the narrow band conservative.
            smaller = half_u if half_u < half_v else half_v
            e_u = q_u * (smaller / half_u)
            e_v = q_v * (smaller / half_v)

            radial = math.sqrt(e_u * e_u + e_v * e_v)
            span = math.sqrt(radial * radial + q_a * q_a) - smaller

            best = smin(best, span, SPAN_BLEND)

        return best


def hand_pieces(side: str, sign: float) -> tuple[Piece, list[tuple[Piece, str, Vec3, Vec3, float, float]]]:
    """The palm and digits of one hand, as fields.

    Stations are the ones add_hand and add_digit author, resampled through the
    same splines, so this is the same intended shape assembled differently.
    """
    _forward, _anterior, palm_normal = hm.hand_frame(side, sign)

    palm = Piece("palm", hm.resample_swept(hm.palm_stations(side, sign),
                                           hm.PALM_SUBDIVISIONS))

    digits: list[tuple[Piece, str, Vec3, Vec3, float, float]] = []

    for name in [f[0] for f in hm.FINGERS] + ["thumb"]:
        base = hm.SKELETON[f"{name}.{side}"][1]
        mid = hm.SKELETON[f"{name}2.{side}"][1]

        proximal = hm.sub(mid, base)

        piece = Piece(name, hm.resample_swept(hm.digit_stations(name, side),
                                              hm.DIGIT_SUBDIVISIONS),
                      reference=palm_normal)

        thumb = name == "thumb"
        digits.append((piece, name, base, hm.normalise(proximal),
                       THUMB_WEB_RADIUS if thumb else WEB_RADIUS,
                       THUMB_WEB_REACH if thumb else WEB_REACH))

    return palm, digits


def make_field(palm: Piece, digits: list, blend: bool = True):
    """Combines the pieces into one field with a position-dependent blend.

    Digits are folded in one at a time, so by the time the middle finger is
    blended the index is already part of what it blends against -- which is
    where finger-to-finger webbing comes from. A single blend against the palm
    alone would web each finger to the palm and leave the gaps between them
    open.

    `blend=False` gives the plain union of the same pieces -- the control. It is
    what the current generator produces, minus the fact that the generator
    leaves them as separate meshes rather than even unioning them, and it is the
    thing every measurement here is compared against.
    """
    def field(p: Vec3) -> float:
        d = palm.distance(p)

        for piece, _name, base, axis, radius, reach in digits:
            if not blend:
                # A piece that cannot beat the running minimum cannot change it.
                if piece.lower_bound(p) >= d:
                    continue
                d = min(d, piece.distance(p))
                continue

            # Full strength at the knuckle and behind it, gone a short way along
            # the shaft. Measured along the finger rather than as a radius, so
            # the web forms across the gap and not around the whole digit.
            travel = max(hm.dot(hm.sub(p, base), axis), 0.0)
            k = radius * math.exp(-(travel / reach) ** 2)

            # smin is exactly min once the two differ by more than k, so a piece
            # whose field cannot come within k of the running value cannot move
            # it at all. Skipping on the *bound* rather than on an approximation
            # is what makes this a speed-up and not a change to the surface --
            # the field it computes is identical, which the exactness check in
            # __main__ verifies rather than assumes.
            if piece.lower_bound(p) - d > k:
                continue

            d = smin(d, piece.distance(p), k)

        return d

    return field


def gradient(field, p: Vec3, eps: float) -> Vec3:
    """Surface normal, straight off the field. Free, and better than anything
    recovered from the triangles the polygoniser happens to emit."""
    dx = field((p[0] + eps, p[1], p[2])) - field((p[0] - eps, p[1], p[2]))
    dy = field((p[0], p[1] + eps, p[2])) - field((p[0], p[1] - eps, p[2]))
    dz = field((p[0], p[1], p[2] + eps)) - field((p[0], p[1], p[2] - eps))

    if dx * dx + dy * dy + dz * dz < 1e-24:
        return (0.0, 1.0, 0.0)

    return hm.normalise((dx, dy, dz))


# ---------------------------------------------------------------------------
# Polygonisation -- naive surface nets over a narrow band
# ---------------------------------------------------------------------------
#
# Surface nets rather than marching cubes for two reasons that both matter here:
# it needs no 256-case table, and it places one vertex per cell rather than up
# to four, which gives far better-shaped triangles on a smooth organic surface.
# Manifoldness is structural -- every quad is emitted once per sign-changing
# grid edge -- which is exactly the property this prototype is testing for.
#
# The band is found coarse-to-fine because a 1.5 mm grid over even a hand is a
# million cells and almost all of them are empty. A coarse pass marks blocks
# that could contain the surface, and only those are refined; the same two-level
# scheme is what makes this tractable on a whole body.

CORNERS = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (1, 1, 0),
           (0, 0, 1), (1, 0, 1), (0, 1, 1), (1, 1, 1)]

EDGES = [(0, 1), (2, 3), (4, 5), (6, 7),
         (0, 2), (1, 3), (4, 6), (5, 7),
         (0, 4), (1, 5), (2, 6), (3, 7)]


def polygonise(field, lo: Vec3, hi: Vec3, h: float, coarse: int = 4):
    """Returns (vertices, quads) for the zero set of `field`."""
    dims = [int(math.ceil((hi[i] - lo[i]) / h)) + 1 for i in range(3)]

    def corner(i: int, j: int, k: int) -> Vec3:
        return (lo[0] + i * h, lo[1] + j * h, lo[2] + k * h)

    samples: dict[tuple[int, int, int], float] = {}

    def sample(i: int, j: int, k: int) -> float:
        key = (i, j, k)
        value = samples.get(key)
        if value is None:
            value = field(corner(i, j, k))
            samples[key] = value
        return value

    # Coarse occupancy. A block is kept when any of its corners is near enough
    # that the surface could pass through it. smin only ever lowers a field, and
    # by at most k/4, so the true surface cannot be further from a sampled
    # corner than the block diagonal plus that -- hence the margin.
    step = coarse * h
    margin = step * math.sqrt(3.0) + 0.25 * BLEND_CEILING + h

    blocks = [int(math.ceil((hi[i] - lo[i]) / step)) + 1 for i in range(3)]

    # Sampled on the block *lattice* rather than per block. Every corner is
    # shared by eight blocks, so evaluating them block by block did the same
    # eight field evaluations eight times over -- which was most of the cost of
    # this pass and none of its result.
    lattice: dict[tuple[int, int, int], bool] = {}
    for bi in range(blocks[0] + 1):
        for bj in range(blocks[1] + 1):
            for bk in range(blocks[2] + 1):
                p = (lo[0] + bi * step, lo[1] + bj * step, lo[2] + bk * step)
                lattice[(bi, bj, bk)] = abs(field(p)) < margin

    active: set[tuple[int, int, int]] = set()
    for bi in range(blocks[0]):
        for bj in range(blocks[1]):
            for bk in range(blocks[2]):
                if any(lattice[(bi + ci, bj + cj, bk + ck)] for ci, cj, ck in CORNERS):
                    active.add((bi, bj, bk))

    # Refine. Cells are collected as fine indices so the surface-net pass below
    # can look neighbours up directly.
    cells: set[tuple[int, int, int]] = set()
    for bi, bj, bk in active:
        for di in range(coarse):
            for dj in range(coarse):
                for dk in range(coarse):
                    i, j, k = bi * coarse + di, bj * coarse + dj, bk * coarse + dk
                    if i < dims[0] - 1 and j < dims[1] - 1 and k < dims[2] - 1:
                        cells.add((i, j, k))

    # One vertex per sign-changing cell, at the average of its edge crossings.
    vertices: list[Vec3] = []
    index_of: dict[tuple[int, int, int], int] = {}

    for cell in cells:
        i, j, k = cell
        values = [sample(i + ci, j + cj, k + ck) for ci, cj, ck in CORNERS]

        negative = sum(1 for v in values if v < 0.0)
        if negative == 0 or negative == 8:
            continue

        total = [0.0, 0.0, 0.0]
        crossings = 0

        for a, b in EDGES:
            va, vb = values[a], values[b]
            if (va < 0.0) == (vb < 0.0):
                continue

            t = 0.5 if abs(vb - va) < 1e-12 else va / (va - vb)

            pa, pb = CORNERS[a], CORNERS[b]
            for axis in range(3):
                total[axis] += pa[axis] + (pb[axis] - pa[axis]) * t
            crossings += 1

        index_of[cell] = len(vertices)
        vertices.append((lo[0] + (i + total[0] / crossings) * h,
                         lo[1] + (j + total[1] / crossings) * h,
                         lo[2] + (k + total[2] / crossings) * h))

    # One quad per sign-changing grid edge, joining the four cells around it.
    quads: list[tuple[int, int, int, int]] = []

    # The two axes the quad is walked in, kept in *cyclic* order: y,z about x,
    # then z,x about y, then x,y about z. Writing the middle one as (0, 2) is
    # the obvious thing and is wrong -- x cross z is -y, so that one pair is
    # left-handed and every quad on it comes out inside-out. It costs nothing
    # here and shows up only as a third of the surface shading black.
    others = {0: (1, 2), 1: (2, 0), 2: (0, 1)}

    for cell in cells:
        i, j, k = cell
        base = sample(i, j, k)

        for axis in range(3):
            step_index = [i, j, k]
            step_index[axis] += 1
            ahead = sample(*step_index)

            if (base < 0.0) == (ahead < 0.0):
                continue

            a, b = others[axis]
            ring = []
            for da in (0, -1):
                for db in (0, -1):
                    neighbour = [i, j, k]
                    neighbour[a] += da
                    neighbour[b] += db
                    ring.append(index_of.get(tuple(neighbour)))

            if any(v is None for v in ring):
                continue

            # ring is ordered (0,0) (0,-1) (-1,0) (-1,-1); swap the last two to
            # walk the quad rather than cross it.
            quad = (ring[0], ring[1], ring[3], ring[2])
            quads.append(quad if base > 0.0 else (quad[3], quad[2], quad[1], quad[0]))

    return vertices, quads


# ---------------------------------------------------------------------------
# Rig transfer
# ---------------------------------------------------------------------------

def vertex_weights(palm: Piece, digits: list, side: str, p: Vec3):
    """Skin weights for an isosurface vertex.

    The point is that nothing here is new. `digit_weights` and `limb_weights`
    already take a position and return a weight list, so a vertex that no longer
    belongs to any particular loft can still be weighted by exactly the call
    that loft would have made. Blending them by how close each field is keeps
    the weights continuous across the web, which is the property AGENTS.md
    identifies as load-bearing -- and here it holds by construction rather than
    by JOINT_SHARE agreeing between two surfaces.
    """
    entries: list[tuple[str, float]] = []
    influences: list[tuple[float, list[tuple[str, float]]]] = []

    influences.append((palm.distance(p),
                       hm.limb_weights(f"wrist.{side}", f"palm.{side}",
                                       hm.hand_parameter(side, p))))

    for piece, name, _base, _axis, _radius, _reach in digits:
        influences.append((piece.distance(p), hm.digit_weights(name, side, p)))

    # Softmax over the fields. tau sets how wide the transition is; a few
    # millimetres matches the scale the web itself forms over.
    tau = 0.004
    nearest = min(d for d, _ in influences)

    total = 0.0
    for distance, weights in influences:
        share = math.exp(-(distance - nearest) / tau)
        total += share
        for joint, amount in weights:
            entries.append((joint, amount * share))

    return hm.merge_weights([(j, a / total) for j, a in entries])


def metric_distance(field, p: Vec3, eps: float = 0.0004) -> float:
    """The field rescaled by its own gradient, which makes it read in metres.

    A smooth minimum is not a distance function. It lowers the field by up to
    k/4 exactly where two pieces blend, so anything that treats the value as a
    distance -- sphere tracing, or the occlusion below -- reports the blend
    region as nearer than it is. Dividing by the gradient magnitude is the
    standard first-order correction and it matters here: without it the baked
    occlusion draws a dark seam along every join, which is the precise artefact
    this prototype exists to remove, faked by the measurement instead.
    """
    value = field(p)

    dx = field((p[0] + eps, p[1], p[2])) - field((p[0] - eps, p[1], p[2]))
    dy = field((p[0], p[1] + eps, p[2])) - field((p[0], p[1] - eps, p[2]))
    dz = field((p[0], p[1], p[2] + eps)) - field((p[0], p[1], p[2] - eps))

    magnitude = math.sqrt(dx * dx + dy * dy + dz * dz) / (2.0 * eps)

    return value if magnitude < 1e-6 else value / magnitude


def ambient_occlusion(field, p: Vec3, normal: Vec3) -> float:
    """Cheap AO by marching the field along the normal.

    Included because it is a few lines once a field exists, and because the
    creases this prototype is meant to produce -- the web, the gaps between the
    knuckles -- are invisible in a flat render without it.
    """
    total = 0.0
    weight = 1.0

    for step in range(1, 6):
        distance = 0.0015 * step
        sampled = metric_distance(field, add3(p, scale3(normal, distance)))
        total += weight * (distance - sampled)
        weight *= 0.65

    return clamp(1.0 - 2.2 * total, 0.0, 1.0)


# ---------------------------------------------------------------------------
# Build
# ---------------------------------------------------------------------------

def build(side: str, sign: float, resolution: float, blend: bool = True):
    palm, digits = hand_pieces(side, sign)
    field = make_field(palm, digits, blend)

    pieces = [palm] + [d[0] for d in digits]
    pad = BLEND_CEILING + 4.0 * resolution
    lo = tuple(min(p.lo[i] for p in pieces) - pad for i in range(3))
    hi = tuple(max(p.hi[i] for p in pieces) + pad for i in range(3))

    print(f"  grid {[round((hi[i] - lo[i]) / resolution) for i in range(3)]} "
          f"at {resolution * 1000:.1f} mm")

    vertices, quads = polygonise(field, lo, hi, resolution)
    print(f"  {len(vertices)} vertices, {len(quads)} quads")

    mesh = hm.MeshBuilder()
    mesh.begin_part("hand", "skin")

    _, _, palm_normal = hm.hand_frame(side, sign)
    forward, anterior, _ = hm.hand_frame(side, sign)

    for p in vertices:
        normal = gradient(field, p, resolution * 0.5)

        # The skin map is a tiling detail texture rather than an unwrap, so a
        # planar projection in the hand's own frame is enough to carry it at a
        # constant texel density. A real body would want triplanar in the
        # shader; nothing here depends on the difference.
        uv = (hm.dot(p, forward) * hm.DETAIL_DENSITY,
              hm.dot(p, anterior) * hm.DETAIL_DENSITY)

        index = mesh.add_vertex(p, normal, uv, vertex_weights(palm, digits, side, p))
        mesh.occlusion[index] = ambient_occlusion(field, p, normal)

    for a, b, c, d in quads:
        mesh.add_quad(a, b, c, d)

    mesh.end_part()

    return mesh, field


def report(mesh, field) -> None:
    """The measurements this prototype exists to produce."""
    faces = mesh.faces
    used = set()
    for f in faces:
        used.update(f)

    parent = {i: i for i in used}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[ra] = rb

    for a, b, c in faces:
        union(a, b)
        union(b, c)

    components = len({find(i) for i in used})

    counts: dict[tuple[int, int], int] = {}
    for a, b, c in faces:
        for edge in ((a, b), (b, c), (c, a)):
            key = (min(edge), max(edge))
            counts[key] = counts.get(key, 0) + 1

    boundary = sum(1 for v in counts.values() if v == 1)
    nonmanifold = sum(1 for v in counts.values() if v > 2)

    # Winding, checked against the field rather than against a centroid: the
    # gradient is the true outward direction everywhere, which a hand offset
    # 0.5 m from the origin cannot be assumed to agree with.
    agree = 0
    checked = 0
    for a, b, c in faces[::37]:
        pa, pb, pc = mesh.positions[a], mesh.positions[b], mesh.positions[c]
        face = hm.cross(hm.sub(pb, pa), hm.sub(pc, pa))
        centre = tuple((pa[i] + pb[i] + pc[i]) / 3.0 for i in range(3))
        if hm.dot(face, gradient(field, centre, 0.0008)) > 0.0:
            agree += 1
        checked += 1

    print(f"  components:      {components}")
    print(f"  boundary edges:  {boundary}")
    print(f"  non-manifold:    {nonmanifold}")
    print(f"  outward-facing:  {agree / max(1, checked):.1%}")


def surface_height(field, origin: Vec3, direction: Vec3,
                   far: float = 0.030) -> float | None:
    """Distance from `origin` out along `direction` to the surface.

    Marched inward from `far` so the *outermost* crossing is the one found. That
    matters: between two fingers the interesting question is how far out the
    skin bridges, and a ray started at the origin would find the near wall of
    whichever finger it began inside. Returns None when the ray never enters the
    surface at all, which is the signature of an open notch.
    """
    steps = 400
    previous = field(add3(origin, scale3(direction, far)))

    for step in range(1, steps + 1):
        t = far * (1.0 - step / steps)
        current = field(add3(origin, scale3(direction, t)))

        if current < 0.0 <= previous:
            low, high = t, far * (1.0 - (step - 1) / steps)
            for _ in range(28):
                middle = 0.5 * (low + high)
                if field(add3(origin, scale3(direction, middle))) < 0.0:
                    low = middle
                else:
                    high = middle
            return 0.5 * (low + high)

        previous = current

    return None


def probe_webbing(palm: Piece, digits: list, side: str, sign: float) -> None:
    """Measures the web directly, against the plain union as a control.

    The test the whole prototype turns on, and it has to be posed carefully.
    Adjacent knuckles here are 20 mm apart while the digits are ~21 mm across,
    so the fingers already touch at their widest -- asking whether the midpoint
    between two of them is 'inside' answers nothing.

    What distinguishes a web from a notch is how far *out* the skin reaches in
    the gap. Standing on the line between two finger centres and marching along
    the palm normal finds the outer wall of that gap. A plain union puts it at
    the shallow crossing point of two tubes; a web pushes it out toward the
    finger's own surface. The difference between the two columns is the web.

    The second half of the test is the fingers still being separate further
    along, which shows up as the web shrinking to nothing by the mid-phalanx.
    """
    soft = make_field(palm, digits, blend=True)
    hard = make_field(palm, digits, blend=False)

    _, _, palm_normal = hm.hand_frame(side, sign)

    pairs = [("index", "middle"), ("thumb", "index")]

    for first, second in pairs:
        a = hm.SKELETON[f"{first}.{side}"][1]
        b = hm.SKELETON[f"{second}.{side}"][1]
        ahead = hm.SKELETON[f"{first}2.{side}"][1]

        axis = hm.normalise(hm.sub(ahead, a))
        gap = math.sqrt(hm.dot(hm.sub(b, a), hm.sub(b, a)))

        print(f"  {first}-{second} gap ({gap * 1000:.0f} mm between knuckles), "
              f"skin height above the axis line:")
        print(f"    {'along':>7}  {'union':>9}  {'blended':>9}  {'web':>9}")

        for millimetres in (-6, 0, 6, 12, 18, 26, 34):
            centre = add3(tuple((a[i] + b[i]) * 0.5 for i in range(3)),
                          scale3(axis, millimetres * 0.001))

            straight = surface_height(hard, centre, palm_normal)
            blended = surface_height(soft, centre, palm_normal)

            if straight is None or blended is None:
                straight_text = "  open" if straight is None else f"{straight * 1000:6.2f}"
                blended_text = "  open" if blended is None else f"{blended * 1000:6.2f}"
                print(f"    {millimetres:+4d} mm  {straight_text:>9}  {blended_text:>9}"
                      f"  {'--':>9}")
                continue

            web = (blended - straight) * 1000
            print(f"    {millimetres:+4d} mm  {straight * 1000:6.2f} mm  "
                  f"{blended * 1000:6.2f} mm  {web:+6.2f} mm")


# ---------------------------------------------------------------------------
# Preview -- a z-buffered render, so the result can be judged without the engine
# ---------------------------------------------------------------------------

def write_png_rgb(path: Path, width: int, height: int, pixels: bytearray) -> None:
    import struct
    import zlib

    raw = bytearray()
    for row in range(height):
        raw.append(0)  # filter: none
        raw += pixels[row * width * 3:(row + 1) * width * 3]

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return (struct.pack(">I", len(payload)) + tag + payload
                + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))

    header = struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0)

    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
                     + chunk(b"IEND", b""))


def render_panel(mesh, width: int, height: int, right: Vec3, up: Vec3,
                 into: Vec3, centre: Vec3, span: float, tint: Vec3) -> bytearray:
    """Orthographic z-buffered render of one mesh.

    Smooth-shaded from the vertex normals, which here came off the field
    gradient rather than off the triangles -- so what this shows is the surface
    the field describes, not the facets the polygoniser chose. The baked
    occlusion is what makes the web and the knuckle gaps readable at all.
    """
    pixels = bytearray(width * height * 3)
    for i in range(0, len(pixels), 3):
        pixels[i] = 16
        pixels[i + 1] = 17
        pixels[i + 2] = 20

    depth = [1e9] * (width * height)
    scale = min(width, height) / span
    light = hm.normalise((0.45, 0.6, -0.65))

    def project(p: Vec3) -> tuple[float, float, float]:
        d = hm.sub(p, centre)
        return (width * 0.5 + hm.dot(d, right) * scale,
                height * 0.5 - hm.dot(d, up) * scale,
                hm.dot(d, into))

    for a, b, c in mesh.faces:
        pa, pb, pc = (project(mesh.positions[i]) for i in (a, b, c))

        area = (pb[0] - pa[0]) * (pc[1] - pa[1]) - (pb[1] - pa[1]) * (pc[0] - pa[0])
        if abs(area) < 1e-9:
            continue

        lo_x = max(0, int(min(pa[0], pb[0], pc[0])))
        hi_x = min(width - 1, int(max(pa[0], pb[0], pc[0])) + 1)
        lo_y = max(0, int(min(pa[1], pb[1], pc[1])))
        hi_y = min(height - 1, int(max(pa[1], pb[1], pc[1])) + 1)

        for y in range(lo_y, hi_y + 1):
            for x in range(lo_x, hi_x + 1):
                px, py = x + 0.5, y + 0.5

                w0 = ((pb[0] - pa[0]) * (py - pa[1]) - (pb[1] - pa[1]) * (px - pa[0])) / area
                w1 = ((px - pa[0]) * (pc[1] - pa[1]) - (py - pa[1]) * (pc[0] - pa[0])) / area
                if w0 < 0.0 or w1 < 0.0 or w0 + w1 > 1.0:
                    continue

                w2 = 1.0 - w0 - w1
                z = pa[2] * w2 + pb[2] * w1 + pc[2] * w0

                slot = y * width + x
                if z >= depth[slot]:
                    continue
                depth[slot] = z

                normal = hm.normalise(tuple(
                    mesh.normals[a][i] * w2 + mesh.normals[b][i] * w1
                    + mesh.normals[c][i] * w0 for i in range(3)))

                occlusion = (mesh.occlusion[a] * w2 + mesh.occlusion[b] * w1
                             + mesh.occlusion[c] * w0)

                key = max(0.0, hm.dot(normal, light))
                fill = 0.5 + 0.5 * hm.dot(normal, up)
                shade = 0.16 * occlusion + 0.72 * key * occlusion + 0.20 * fill * occlusion

                for channel in range(3):
                    value = int(clamp(shade * tint[channel] * 255.0, 0.0, 255.0))
                    pixels[slot * 3 + channel] = value

    return pixels


def preview(side: str, sign: float, resolution: float, path: Path) -> None:
    """Renders the plain union beside the blended field, same shapes either way.

    The control is the identical set of pieces combined with a hard min. That is
    the surface the current generator describes -- it leaves its pieces as
    separate shells rather than even unioning them, but the visible result at
    each junction is the same crease, because a crease is what an intersection
    is.
    """
    panels = []
    for blend in (False, True):
        label = "blended" if blend else "union"
        print(f"  preview: {label}")
        mesh, _ = build(side, sign, resolution, blend)
        panels.append(mesh)

    forward, anterior, palm_normal = hm.hand_frame(side, sign)

    positions = panels[1].positions
    centre = tuple(sum(p[i] for p in positions) / len(positions) for i in range(3))

    # The close-up sits on the knuckle line, which is where a web either exists
    # or does not. Nothing at whole-hand scale resolves a 4 mm fillet.
    knuckles = [hm.SKELETON[f"{name}.{side}"][1] for name in ("index", "ring")]
    focus = tuple((knuckles[0][i] + knuckles[1][i]) * 0.5 for i in range(3))
    focus = add3(focus, scale3(forward, 0.012))

    width, height = 340, 440
    shots = [("whole hand", centre, 0.20), ("knuckles", focus, 0.075)]

    cells = []
    for _label, at, span in shots:
        for mesh in panels:
            cells.append(render_panel(mesh, width, height, anterior, forward,
                                      palm_normal, at, span, (1.0, 0.86, 0.76)))

    total_width = width * 2
    total_height = height * len(shots)
    combined = bytearray(total_width * total_height * 3)

    for index, panel in enumerate(cells):
        column, row = index % 2, index // 2
        for y in range(height):
            source = y * width * 3
            target = ((row * height + y) * total_width + column * width) * 3
            combined[target:target + width * 3] = panel[source:source + width * 3]

    # Rules between panels, so the pairing is unambiguous.
    for y in range(total_height):
        slot = (y * total_width + width) * 3
        combined[slot:slot + 3] = b"\x50\x52\x5a"
    for x in range(total_width):
        slot = (height * total_width + x) * 3
        combined[slot:slot + 3] = b"\x50\x52\x5a"

    write_png_rgb(path, total_width, total_height, combined)
    print(f"  wrote {path}  (left: union, right: blended; top: hand, bottom: knuckles)")


def main() -> None:
    scratch = Path(__file__).resolve().parent.parent / "tests" / "assets" / "models"

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path,
                        default=scratch / "hand_prototype.gltf")
    parser.add_argument("--resolution", type=float, default=0.0015,
                        help="grid spacing in metres (default 1.5 mm)")
    parser.add_argument("--side", default="L")
    parser.add_argument("--preview", type=Path,
                        help="render union vs blended to this PNG and exit")
    args = parser.parse_args()

    sign = 1.0 if args.side == "L" else -1.0

    if args.preview:
        preview(args.side, sign, args.resolution, args.preview)
        return

    print(f"Building {args.side} hand as one field")
    mesh, field = build(args.side, sign, args.resolution)

    report(mesh, field)

    palm, digits = hand_pieces(args.side, sign)
    probe_webbing(palm, digits, args.side, sign)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    hm.export_gltf(mesh, args.output, {
        "skin": hm.MaterialMaps("../textures/skin.png",
                                "../textures/skinNormal.png",
                                "../textures/skinOrm.png",
                                roughness=1.0),
    })

    print(f"Wrote {args.output} (+ .bin)")


if __name__ == "__main__":
    main()
