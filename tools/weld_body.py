#!/usr/bin/env python3
"""Welds the generated humanoid's separate shells into one continuous skin.

`generate_humanoid.py` authors the body as a set of swept and lofted forms and
leaves them as separate closed shells -- measured on the shipped asset, 32 of
them, sharing no topology and welding into nothing. Every seam is the
intersection curve of two solids that were never joined. That is fine for a
static figure and wrong for a posed one: two surfaces that share no vertices
cannot stretch across the joint between them, so an elbow is not skin bending,
it is two tubes pivoting inside one another.

This is the second attempt at fixing that. The first rebuilt the whole body as
one signed distance field and polygonised it (`body_field.py`, `export_body.py`),
which does produce one manifold -- and resamples every surface onto a grid and
adds a fillet at every junction on the way, so the figure that came out was not
the figure that went in. The shape was the thing that mattered and the shape was
what it changed.

So this does not rebuild anything. It takes the shells the generator already
authored and runs an exact boolean union over them. A union's surface is a
*subset* of its inputs' surfaces: a vertex either survives untouched or is a new
one cut in along an intersection curve, and a point cut in along a curve lies on
an original triangle by construction. Nothing is resampled and nothing is
refitted. Measured on the output, every vertex sits within 0.05 um of the
original surface -- float32 round-off on a 1.76 m figure, which is to say the
authored shape survives to seven significant figures. What changes is only that
the interior geometry buried inside the body is gone and the outer surface is now
one connected manifold: 32 components in, one genus-0 shell out.

Two things then have to be repaired, and both are deliberately confined to a
narrow band around the seams, because a change that reaches further than the
seam is the failure mode described above:

  - A union meets at a hard dihedral. Real skin does not, so the seam band is
    relaxed into a fillet under a hard per-vertex displacement clamp.
  - The two shells were weighted independently, so their weights disagree across
    the new seam and the surface would deform with a kink in it. The weight field
    is diffused across the band.

Run after `generate_humanoid.py`, over its output:

    python tools/generate_humanoid.py
    python tools/weld_body.py

Needs `numpy` and `manifold3d` (`pip install numpy manifold3d`) -- an exact mesh
boolean is not something to hand-roll, and manifold3d is the one Blender and
OpenSCAD both build on.
"""

from __future__ import annotations

import argparse
import heapq
import json
from collections import defaultdict
from pathlib import Path

import numpy as np

try:
    import manifold3d as m3d
except ImportError:  # pragma: no cover
    raise SystemExit("weld_body needs manifold3d: pip install manifold3d")


# ---------------------------------------------------------------------------
# Tuning. Every length is in metres, on a figure 1.76 m tall.
# ---------------------------------------------------------------------------

# Slivers are what an exact boolean leaves along an intersection curve: a cut
# runs through a triangle wherever it happens to, so the two pieces either side
# can be arbitrarily thin. They are harmless to raster and to ray tracing, which
# only ever ask a triangle for its plane -- and they are not harmless at all to
# the Laplacian the runtime smoothing takes over this mesh, where a near-zero
# edge is a near-infinite weight. Collapsed under a tolerance well below what a
# float32 vertex buffer can even represent at these coordinates: measured, this
# removes ~1100 triangles for a volume change of -0.00003%.
SIMPLIFY_TOLERANCE = 2.0e-5

# How far the fillet reaches from the seam curve, and the most any one vertex is
# allowed to move.
#
# The smoothing is Taubin's, not a plain Laplacian, and that is the difference
# between a fillet and a dent. A plain Laplacian shrinks every curved surface it
# touches whether or not there is a crease there, because the average of a ring
# of neighbours on a convex form lies inside that form. Run in an 8 mm band it
# does not round the seam so much as swage a groove along it: measured, it drove
# the *median* displacement onto the 2 mm clamp with 52% of the moved vertices
# pinned against it, which is a shelf of the clamp's own radius rather than a
# radius. Taubin alternates a positive step with a slightly larger negative one,
# which passes low frequencies through untouched and removes only the high ones
# -- and a crease is exactly a high frequency on an otherwise smooth limb.
#
# The clamp is then a bound and not a shaping mechanism, which is the state it
# has to be in. If a tuning change ever puts the median back on the clamp, the
# band is being sculpted rather than relaxed.
FILLET_BAND = 0.008
FILLET_CLAMP = 0.002
FILLET_PASSES = 8
TAUBIN_LAMBDA = 0.5
# Paired with lambda so the pass band sits just below the mesh's own sampling
# frequency. The usual construction: mu = 1 / (kpb - 1 / lambda) with kpb = 0.1.
TAUBIN_MU = -0.5263

# Weights are diffused further than the surface is moved, and deliberately. A
# fillet is a cosmetic radius and wants to stay tight; a weight discontinuity is
# a *kink in the deformation*, which shows up under pose at a much larger scale
# than the geometry that carries it.
WEIGHT_BAND = 0.020
WEIGHT_ITERATIONS = 24
WEIGHT_RATE = 0.5

# A limb root gets a second, much wider pass of the same diffusion, and it is
# aimed at a different defect from the one above.
#
# The generator weights a point by the bone nearest it. Along a limb that is
# unambiguous, and handover_ramp shapes a clean ramp: measured on the shipped
# body, two vertices the same distance along the shin differ in weight by 0.05.
# At a limb *root* several bones are all comparable distances away -- at the
# shoulder the clavicle, the humerus and the trunk -- so which one wins flips
# from vertex to vertex, and the field picks up a large jitter *around* the limb
# that no anatomy asked for. The same measurement around the deltoid: 0.43.
#
# That jitter is invisible at rest, which is why it survived this long, and it
# tears the surface open under pose. What it costs scales with the joint's angle:
# a 0.4 weight difference across a 10 mm edge is 0.4 * 165 = 66 degrees of
# differential rotation once the shoulder is overhead, and at deltoid radius that
# throws the two ends of that edge 110 mm apart. Reach shredded the deltoid into
# loose shards with sky visible between them; the squat did the same to the
# buttock, where the hip is the root and the angle is 85.
#
# The seam pass above cannot reach it. That one is a 20 mm band around the union,
# because a seam discontinuity is 20 mm wide; this is the whole limb root, and
# the band has to cover it. Diffusion is the right instrument for exactly the
# reason the defect is a defect: a Laplacian removes what varies from neighbour
# to neighbour and passes a smooth ramp through untouched, so this erases the
# jitter and leaves the handover it is riding on. Measured: the left deltoid's
# girth moves 0.09 mm out of 280 -- it does not deflate the shoulder, and the
# 5-influence count stays at zero, so nothing spills past the four slots.
LIMB_ROOT_JOINTS = ("shoulder.L", "shoulder.R", "hip.L", "hip.R")
LIMB_ROOT_BAND = 0.18
LIMB_ROOT_ITERATIONS = 200
LIMB_ROOT_RATE = 0.6

# Shading normals are relaxed over the fillet's band and rather harder than the
# geometry is, because nothing here can move a vertex: this only changes what the
# surface looks like, never where it is.
NORMAL_ITERATIONS = 10
NORMAL_RATE = 0.6

# Baked occlusion and flex response are diffused over the *weight* band, for the
# same reason the weights are: both are shading and deformation terms rather than
# shape, so a discontinuity in them reads across far more skin than the geometry
# carrying it. See relax_field for what this fixes -- it is the one that was
# masquerading as torn shoulders.
COLOUR_ITERATIONS = 20
COLOUR_RATE = 0.5

MAX_INFLUENCES = 4

FLOAT = 5126
UNSIGNED_BYTE = 5121
UNSIGNED_INT = 5125
ARRAY_BUFFER = 34962
ELEMENT_ARRAY_BUFFER = 34963


# ---------------------------------------------------------------------------
# glTF in
# ---------------------------------------------------------------------------

COMPONENT_DTYPE = {5126: "f4", 5125: "u4", 5123: "u2", 5121: "u1"}
TYPE_WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def read_accessor(gltf: dict, blob: bytes, index: int) -> np.ndarray:
    accessor = gltf["accessors"][index]
    view = gltf["bufferViews"][accessor["bufferView"]]

    offset = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
    width = TYPE_WIDTH[accessor["type"]]
    dtype = np.dtype("<" + COMPONENT_DTYPE[accessor["componentType"]])

    flat = np.frombuffer(blob, dtype=dtype, count=accessor["count"] * width,
                         offset=offset)

    return flat.reshape(accessor["count"], width) if width > 1 else flat


class Attributes:
    """Everything a vertex carries besides its position."""

    def __init__(self, normal, uv, joints, weights, colour):
        self.normal = normal
        self.uv = uv
        self.joints = joints
        self.weights = weights
        self.colour = colour

    def take(self, index: np.ndarray) -> "Attributes":
        return Attributes(self.normal[index], self.uv[index], self.joints[index],
                          self.weights[index], self.colour[index])

    def concat(self, other: "Attributes") -> "Attributes":
        return Attributes(*[np.concatenate([a, b]) for a, b in (
            (self.normal, other.normal), (self.uv, other.uv),
            (self.joints, other.joints), (self.weights, other.weights),
            (self.colour, other.colour))])


# ---------------------------------------------------------------------------
# Shells
# ---------------------------------------------------------------------------

def weld_positions(positions: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """(one position per distinct point, vertex -> which one).

    The generator emits several vertices at a point wherever an attribute has to
    be discontinuous there -- the closing column of every tube, where the ring's
    first vertex is repeated carrying u at the full circumference so the texture
    does not run backwards across one quad. Those copies are the same point, and
    everything topological here has to see them that way. `manifold3d` in
    particular rejects the shell outright as non-manifold otherwise, since by
    index the tube never closes.
    """
    key = np.round(positions * 1e5).astype(np.int64)
    unique, inverse = np.unique(key, axis=0, return_inverse=True)

    welded = np.zeros((len(unique), 3), dtype=float)
    welded[inverse] = positions

    return welded, inverse


def label_shells(inverse: np.ndarray, count: int, faces: np.ndarray) -> np.ndarray:
    """Which connected component each triangle belongs to, welding by position.

    By position rather than by index because the question being asked is whether
    two triangles share a *point*, and a generator that emits one vertex per ring
    sample answers that differently from one that shares them.
    """
    parent = np.arange(count)

    def find(x: int) -> int:
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    welded = inverse[faces]

    for triangle in welded:
        for a, b in ((triangle[0], triangle[1]), (triangle[1], triangle[2])):
            root_a, root_b = find(int(a)), find(int(b))
            if root_a != root_b:
                parent[root_a] = root_b

    roots = np.array([find(int(t[0])) for t in welded])
    _labels, packed = np.unique(roots, return_inverse=True)

    return packed


# ---------------------------------------------------------------------------
# Nearest point on the original surface
# ---------------------------------------------------------------------------

class SurfaceLookup:
    """Closest point on a triangle set, with the barycentric coordinates.

    A uniform grid rather than a tree: the triangles are all roughly one size
    here, which is the case a grid is best at and a tree is no better at.
    """

    CELL = 0.02

    def __init__(self, positions: np.ndarray, faces: np.ndarray, shells: np.ndarray):
        self.a = positions[faces[:, 0]]
        self.b = positions[faces[:, 1]]
        self.c = positions[faces[:, 2]]
        self.faces = faces
        self.shells = shells

        low = np.minimum(np.minimum(self.a, self.b), self.c)
        high = np.maximum(np.maximum(self.a, self.b), self.c)

        self.origin = positions.min(axis=0) - 1e-6
        self.grid: dict[tuple[int, int, int], list[int]] = defaultdict(list)

        first = np.floor((low - self.origin) / self.CELL).astype(int)
        last = np.floor((high - self.origin) / self.CELL).astype(int)

        for triangle in range(len(faces)):
            for x in range(first[triangle, 0], last[triangle, 0] + 1):
                for y in range(first[triangle, 1], last[triangle, 1] + 1):
                    for z in range(first[triangle, 2], last[triangle, 2] + 1):
                        self.grid[(x, y, z)].append(triangle)

    def _candidates(self, point: np.ndarray, radius: int) -> np.ndarray:
        cell = np.floor((point - self.origin) / self.CELL).astype(int)

        found: list[int] = []
        for x in range(cell[0] - radius, cell[0] + radius + 1):
            for y in range(cell[1] - radius, cell[1] + radius + 1):
                for z in range(cell[2] - radius, cell[2] + radius + 1):
                    found.extend(self.grid.get((x, y, z), ()))

        return np.array(found, dtype=np.int64)

    def closest(self, point: np.ndarray, shell: int | None = None):
        """(triangle, barycentric) of the closest point, optionally within one shell.

        Restricting to a shell is not an optimisation, it is correctness. A
        vertex on the outside of a wrist is a couple of millimetres from the
        forearm sweep buried inside it, so an unrestricted query happily returns
        a triangle belonging to the wrong form and hands the vertex that form's
        skin weights -- which is a hand that slides off its own arm.
        """
        for radius in (1, 2, 4, 8):
            candidates = self._candidates(point, radius)

            if shell is not None and len(candidates):
                candidates = candidates[self.shells[candidates] == shell]

            if len(candidates):
                break
        else:
            candidates = np.arange(len(self.faces))
            if shell is not None:
                candidates = candidates[self.shells[candidates] == shell]

        distances, barycentric = self._distance(point, candidates)
        best = int(np.argmin(distances))

        return int(candidates[best]), barycentric[best]

    def _distance(self, point: np.ndarray, triangles: np.ndarray):
        """Squared distance to each triangle, and where on it the closest point is."""
        a, b, c = self.a[triangles], self.b[triangles], self.c[triangles]

        ab, ac, ap = b - a, c - a, point - a

        d00 = np.einsum("ij,ij->i", ab, ab)
        d01 = np.einsum("ij,ij->i", ab, ac)
        d11 = np.einsum("ij,ij->i", ac, ac)
        d20 = np.einsum("ij,ij->i", ap, ab)
        d21 = np.einsum("ij,ij->i", ap, ac)

        denominator = d00 * d11 - d01 * d01
        denominator = np.where(np.abs(denominator) < 1e-24, 1e-24, denominator)

        v = (d11 * d20 - d01 * d21) / denominator
        w = (d00 * d21 - d01 * d20) / denominator

        # Clamped into the triangle. Projecting onto each edge separately would
        # be exact; this is the standard cheap clamp and it is only ever asked
        # about points that are already on or beside the triangle.
        v = np.clip(v, 0.0, 1.0)
        w = np.clip(w, 0.0, 1.0)

        over = v + w > 1.0
        scale = np.where(over, v + w, 1.0)
        v, w = v / scale, w / scale

        closest = a + ab * v[:, None] + ac * w[:, None]
        offset = closest - point

        barycentric = np.stack([1.0 - v - w, v, w], axis=1)

        return np.einsum("ij,ij->i", offset, offset), barycentric


# ---------------------------------------------------------------------------
# Attribute transfer
# ---------------------------------------------------------------------------

def blend_influences(joints: np.ndarray, weights: np.ndarray,
                     barycentric: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Three corners' influences into one vertex's four slots.

    Joint *indices* cannot be interpolated -- averaging bone 7 and bone 9 gives
    bone 8, which is some unrelated part of the body. So the corners' influences
    are accumulated per bone and the four heaviest survive, which is the same
    thing the generator does when a vertex is driven by more than four joints.
    """
    totals: dict[int, float] = defaultdict(float)

    for corner in range(3):
        share = float(barycentric[corner])
        if share <= 0.0:
            continue

        for slot in range(MAX_INFLUENCES):
            weight = float(weights[corner, slot])
            if weight > 0.0:
                totals[int(joints[corner, slot])] += share * weight

    if not totals:
        return np.zeros(MAX_INFLUENCES, np.uint8), np.zeros(MAX_INFLUENCES, np.float32)

    ranked = sorted(totals.items(), key=lambda item: -item[1])[:MAX_INFLUENCES]
    total = sum(weight for _joint, weight in ranked)

    out_joints = np.zeros(MAX_INFLUENCES, np.uint8)
    out_weights = np.zeros(MAX_INFLUENCES, np.float32)

    for slot, (joint, weight) in enumerate(ranked):
        out_joints[slot] = joint
        out_weights[slot] = weight / total

    return out_joints, out_weights


def transfer_attributes(welded: np.ndarray, welded_faces: np.ndarray,
                        triangle_shell: np.ndarray,
                        source: np.ndarray, source_faces: np.ndarray,
                        lookup: SurfaceLookup,
                        attributes: Attributes) -> tuple[Attributes, np.ndarray]:
    """Carries every vertex attribute onto the welded mesh.

    A vertex that survived the boolean is looked up by position and copied
    outright, which is most of them. One cut in along an intersection curve is
    interpolated from the triangle it was cut into -- and *which* triangle is
    resolved through the shell its own faces came from, since manifold tracks
    that through the boolean.
    """
    exact = {tuple(key): index for index, key
             in enumerate(np.round(source * 1e5).astype(np.int64))}

    # The shell a welded vertex belongs to, by majority of its own faces. A seam
    # vertex genuinely belongs to two, and either answer is right -- both shells
    # pass through that point, which is what made it a seam.
    votes: list[defaultdict] = [defaultdict(int) for _ in range(len(welded))]
    for triangle, corners in enumerate(welded_faces):
        for corner in corners:
            votes[corner][int(triangle_shell[triangle])] += 1

    normal = np.zeros((len(welded), 3), np.float32)
    uv = np.zeros((len(welded), 2), np.float32)
    joints = np.zeros((len(welded), MAX_INFLUENCES), np.uint8)
    weights = np.zeros((len(welded), MAX_INFLUENCES), np.float32)
    colour = np.zeros((len(welded), 4), np.float32)

    interpolated = np.zeros(len(welded), bool)

    for index, point in enumerate(welded):
        direct = exact.get(tuple(np.round(point * 1e5).astype(np.int64)))

        if direct is not None:
            normal[index] = attributes.normal[direct]
            uv[index] = attributes.uv[direct]
            joints[index] = attributes.joints[direct]
            weights[index] = attributes.weights[direct]
            colour[index] = attributes.colour[direct]
            continue

        interpolated[index] = True

        shell = max(votes[index].items(), key=lambda item: item[1])[0] if votes[index] else None
        triangle, barycentric = lookup.closest(point, shell)

        corners = source_faces[triangle]

        normal[index] = barycentric @ attributes.normal[corners]
        uv[index] = barycentric @ attributes.uv[corners]
        colour[index] = barycentric @ attributes.colour[corners]

        joints[index], weights[index] = blend_influences(
            attributes.joints[corners], attributes.weights[corners], barycentric)

    lengths = np.linalg.norm(normal, axis=1)
    safe = lengths > 1e-12
    normal[safe] /= lengths[safe][:, None]

    return Attributes(normal, uv, joints, weights, colour), interpolated


# ---------------------------------------------------------------------------
# Seams
# ---------------------------------------------------------------------------

def seam_vertices(faces: np.ndarray, triangle_shell: np.ndarray,
                  vertex_count: int) -> np.ndarray:
    """Vertices on an edge whose two triangles came from different shells.

    This is the union's own record of where it cut, rather than a guess from
    dihedral angle -- which would also flag every genuinely sharp authored
    feature, an eyelid and a nostril among them.
    """
    owners: dict[tuple[int, int], set[int]] = defaultdict(set)

    for triangle, corners in enumerate(faces):
        shell = int(triangle_shell[triangle])
        for a, b in ((corners[0], corners[1]), (corners[1], corners[2]),
                     (corners[2], corners[0])):
            owners[(min(a, b), max(a, b))].add(shell)

    marked = np.zeros(vertex_count, bool)

    for (a, b), shells in owners.items():
        if len(shells) > 1:
            marked[a] = True
            marked[b] = True

    return marked


def geodesic_band(positions: np.ndarray, faces: np.ndarray,
                  sources: np.ndarray, reach: float) -> np.ndarray:
    """Distance from the nearest seam vertex, along the surface, capped at `reach`.

    Along the surface rather than through space: two points either side of an
    armpit are millimetres apart in a straight line and a long way apart across
    the skin, and a fillet that reached through the gap would pull the arm and
    the ribs toward each other.
    """
    neighbours: list[set[int]] = [set() for _ in range(len(positions))]

    for corners in faces:
        for a, b in ((corners[0], corners[1]), (corners[1], corners[2]),
                     (corners[2], corners[0])):
            neighbours[a].add(int(b))
            neighbours[b].add(int(a))

    distance = np.full(len(positions), np.inf)
    queue: list[tuple[float, int]] = []

    for index in np.flatnonzero(sources):
        distance[index] = 0.0
        queue.append((0.0, int(index)))

    heapq.heapify(queue)

    while queue:
        here, index = heapq.heappop(queue)

        if here > distance[index]:
            continue

        for other in neighbours[index]:
            step = here + float(np.linalg.norm(positions[other] - positions[index]))

            if step < distance[other] and step <= reach:
                distance[other] = step
                heapq.heappush(queue, (step, other))

    return distance


def build_neighbours(faces: np.ndarray, vertex_count: int) -> list[np.ndarray]:
    sets: list[set[int]] = [set() for _ in range(vertex_count)]

    for corners in faces:
        for a, b in ((corners[0], corners[1]), (corners[1], corners[2]),
                     (corners[2], corners[0])):
            sets[a].add(int(b))
            sets[b].add(int(a))

    return [np.fromiter(s, dtype=np.int64, count=len(s)) for s in sets]


def relax_weights(joints: np.ndarray, weights: np.ndarray,
                  neighbours: list[np.ndarray], strength: np.ndarray,
                  bone_count: int,
                  iterations: int = WEIGHT_ITERATIONS,
                  rate: float = WEIGHT_RATE) -> tuple[np.ndarray, np.ndarray]:
    """Diffuses the weight field across the seam.

    Expanded to one column per bone first. Smoothing the packed four-slot form
    directly would average slot 0 against slot 0 regardless of which bones they
    name, which mixes an elbow into a knee wherever two vertices happen to order
    their influences differently.

    Run twice by the caller, over two different bands: once tightly around the
    union seam, and once across the whole of each limb root. See LIMB_ROOT_BAND
    for what the second pass is for -- it is a different defect, not more of the
    same one.
    """
    dense = np.zeros((len(joints), bone_count), np.float64)

    for slot in range(MAX_INFLUENCES):
        np.add.at(dense, (np.arange(len(joints)), joints[:, slot].astype(np.int64)),
                  weights[:, slot])

    moving = np.flatnonzero(strength > 0.0)

    # A vertex with no ring has nothing to average and stays where it is.
    ring_sizes = np.array([len(neighbours[index]) for index in moving], np.int64)
    moving = moving[ring_sizes > 0]
    ring_sizes = ring_sizes[ring_sizes > 0]

    if len(moving):
        # The one-ring averages as one segmented reduction rather than a Python
        # loop over vertices. `moving` is sorted, so each vertex's neighbours are
        # already a contiguous run of `ring` and reduceat can sum them in place.
        # Same arithmetic as a per-vertex mean; the limb-root pass below runs 200
        # iterations over ten thousand vertices, and at a mean each it is minutes
        # rather than seconds.
        ring = np.concatenate([neighbours[index] for index in moving])
        offsets = np.concatenate([[0], np.cumsum(ring_sizes)[:-1]])

        step = (rate * strength[moving])[:, None]

        for _ in range(iterations):
            average = np.add.reduceat(dense[ring], offsets, axis=0) / ring_sizes[:, None]

            # Assigned in one shot from a sum taken before any of it was written,
            # so every vertex sees the previous iteration -- the same Jacobi step
            # the loop this replaces took.
            dense[moving] = dense[moving] * (1.0 - step) + average * step

    order = np.argsort(-dense, axis=1)[:, :MAX_INFLUENCES]
    picked = np.take_along_axis(dense, order, axis=1)

    totals = picked.sum(axis=1, keepdims=True)
    totals[totals <= 0.0] = 1.0

    return order.astype(np.uint8), (picked / totals).astype(np.float32)


def limb_root_strength(positions: np.ndarray, gltf: dict,
                       inverse_binds: np.ndarray) -> np.ndarray:
    """Falls from 1 at each limb root to 0 LIMB_ROOT_BAND away from it.

    The joint centres come from the inverse bind matrices rather than by walking
    the node hierarchy: an inverse bind is by definition the inverse of the
    joint's bind world transform, so one inversion each hands back where the
    shoulders and hips actually are, with no accumulation to get wrong.

    Straight-line distance, not geodesic. It only sets how hard each vertex is
    diffused -- the diffusion itself runs over the one-ring, so it can only ever
    travel along the surface, and the arm cannot trade weights with the ribs
    across the gap under it however near they sit in space.
    """
    names = [gltf["nodes"][node].get("name") for node in gltf["skins"][0]["joints"]]

    strength = np.zeros(len(positions))

    for joint in LIMB_ROOT_JOINTS:
        if joint not in names:
            raise SystemExit(f"skeleton has no joint named {joint!r} -- "
                             "LIMB_ROOT_JOINTS is out of step with the generator")

        # Flat as it arrives, and left that way because it is written straight
        # back out. glTF stores a matrix column-major, hence the transpose.
        matrix = inverse_binds.reshape(-1, 16)[names.index(joint)].reshape(4, 4).T

        bind = np.linalg.inv(matrix)
        centre = bind[:3, 3]

        distance = np.linalg.norm(positions - centre, axis=1)

        strength = np.maximum(strength, np.clip(1.0 - distance / LIMB_ROOT_BAND,
                                                0.0, 1.0))

    return strength


def fillet_seams(positions: np.ndarray, neighbours: list[np.ndarray],
                 strength: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Relaxes the seam band into a fillet, under a hard displacement clamp.

    The clamp is applied against the *original* position after every half step
    rather than accumulated per step, so no sequence of iterations can walk a
    vertex further than FILLET_CLAMP from where the generator put it. That bound
    is what makes this safe to run on an asset whose shape is the thing being
    protected -- it is not a tuning parameter, it is the guarantee.

    Worth knowing what this pass is *not* responsible for. The ragged line that
    used to run down every shoulder and hip looked exactly like a fillet failure
    and is not one -- it is a discontinuity in the baked occlusion, see
    relax_field. Widening this band, constraining its steps to the surface
    normal, clamping each vertex to its own edge length and letting the
    boolean's own cut-in vertices move further than the authored ones were all
    tried against it, and none of them touched it, because none of them were
    aimed at it. Measured, the seam's geometry is no bumpier in millimetres than
    a knee's. Check the vertex colours before reaching for this function.
    """
    original = positions.copy()
    current = positions.copy()

    moving = np.flatnonzero(strength > 0.0)

    # Flattened once. Per-vertex ring lookups inside the iteration were most of
    # the runtime, and the rings never change.
    ring_of = [neighbours[index] for index in moving]

    def step(rate: float, points: np.ndarray) -> np.ndarray:
        updated = points.copy()

        for slot, index in enumerate(moving):
            ring = ring_of[slot]
            if not len(ring):
                continue

            delta = points[ring].mean(axis=0) - points[index]
            updated[index] = points[index] + delta * (rate * strength[index])

        offset = updated - original
        travelled = np.linalg.norm(offset, axis=1)

        excess = travelled > FILLET_CLAMP
        if excess.any():
            offset[excess] *= (FILLET_CLAMP / travelled[excess])[:, None]

        return original + offset

    for _ in range(FILLET_PASSES):
        current = step(TAUBIN_LAMBDA, current)
        current = step(TAUBIN_MU, current)

    return current, np.linalg.norm(current - original, axis=1)


def relax_field(values: np.ndarray, neighbours: list[np.ndarray],
                strength: np.ndarray, iterations: int, rate: float) -> np.ndarray:
    """Smooths a per-vertex scalar field across the seam, moving nothing.

    This is what the ragged line down every shoulder, hip and limb root actually
    was, after the geometry had been measured and cleared: **the baked vertex
    colours**, not the surface under them.

    `bake_occlusion` runs in the generator, on the authored shells, and weights
    each capsule's solid angle by the cosine against the *vertex normal*. Two
    points a millimetre apart on opposite sides of a limb root belong to
    different shells there and have wildly different normals -- one facing along
    the arm, one facing out of the chest -- so they bake to genuinely different
    occlusion. That is correct for the shells and wrong for the single surface
    they become: the union then cuts vertices in along the intersection, each
    interpolating its colour from whichever shell's triangle it landed on, and
    the result is a hard sawtooth in the AO field running exactly along the
    seam. It renders as a torn, stair-stepped crease and it survives every
    geometric repair, because there is nothing wrong with the geometry.
    Disabling AO in a preview makes a shoulder that looked shredded come out
    clean, which is the test that found it.

    Smoothing it is safe in a way that smoothing geometry never is. AO here is a
    deliberately broad, low-frequency term -- the generator accumulates it
    against a dozen capsules rather than raycasting the mesh, precisely because
    it is not meant to carry detail -- so a band of relaxation across the seam
    removes the discontinuity and nothing else. And it cannot move a vertex.

    The flex response in the green channel is baked the same way, per shell, and
    gets the same treatment for the same reason: it drives a displacement under
    pose, and a sawtooth in it would crease the skin along the seam whenever a
    joint bends.
    """
    current = values.astype(np.float64).copy()
    moving = np.flatnonzero(strength > 0.0)
    ring_of = [neighbours[index] for index in moving]

    for _ in range(iterations):
        updated = current.copy()

        for slot, index in enumerate(moving):
            ring = ring_of[slot]
            if not len(ring):
                continue

            updated[index] = (current[index]
                              + (current[ring].mean(axis=0) - current[index])
                              * (rate * strength[index]))

        current = updated

    return current


def relax_normals(normals: np.ndarray, neighbours: list[np.ndarray],
                  strength: np.ndarray) -> np.ndarray:
    """Smooths the shading normals across the seam, without moving anything.

    The fillet rounds the seam but cannot round it away: it is bounded to two
    millimetres, and at a grazing view a crease that shallow still reads as a
    line, because the sliver triangles an exact boolean leaves along its cut have
    erratic normals and a near-edge-on surface turns a small normal variation
    into a large shading one. Rendered, that is a stair-stepped line down the
    arm-to-trunk seam.

    Widening the fillet would fix it by sculpting, which is the one thing this
    tool exists not to do. Normals are not geometry: relaxing them changes what
    the surface looks like without changing where the surface is, so the silhouette,
    the volume and every vertex position stay exactly as measured. It is the same
    trade the asset already makes everywhere else -- a smooth normal on a faceted
    mesh is a lie about the surface, and the useful kind.
    """
    current = normals.copy()

    moving = np.flatnonzero(strength > 0.0)
    rings = [neighbours[index] for index in moving]

    for _ in range(NORMAL_ITERATIONS):
        updated = current.copy()

        for slot, index in enumerate(moving):
            ring = rings[slot]
            if not len(ring):
                continue

            average = current[ring].mean(axis=0)
            rate = NORMAL_RATE * strength[index]

            updated[index] = current[index] * (1.0 - rate) + average * rate

        lengths = np.linalg.norm(updated, axis=1)
        safe = lengths > 1e-12
        updated[safe] /= lengths[safe][:, None]
        updated[~safe] = current[~safe]

        current = updated

    return current


def face_normals(positions: np.ndarray, faces: np.ndarray) -> np.ndarray:
    """Area-weighted vertex normals -- the construction the generator itself uses.

    Left unnormalised per face on purpose: the cross product's length is twice
    the triangle's area, which is the weighting a smooth normal wants.
    """
    face = np.cross(positions[faces[:, 1]] - positions[faces[:, 0]],
                    positions[faces[:, 2]] - positions[faces[:, 0]])

    accumulated = np.zeros_like(positions)
    for corner in range(3):
        np.add.at(accumulated, faces[:, corner], face)

    lengths = np.linalg.norm(accumulated, axis=1)
    safe = lengths > 1e-12
    accumulated[safe] /= lengths[safe][:, None]

    return accumulated


def assign_uvs(positions: np.ndarray, attributes: Attributes,
               faces: np.ndarray, triangle_shell: np.ndarray,
               lookup: SurfaceLookup, source_faces: np.ndarray,
               source_uv: np.ndarray, report) -> tuple[np.ndarray, Attributes, np.ndarray]:
    """Re-derives every triangle's UVs from the one source triangle it came from,
    splitting vertices wherever that leaves neighbouring triangles disagreeing.

    Taking all three corners from a *single* source triangle is the whole idea.
    UV is piecewise linear across a shell, so extrapolating one source triangle's
    parametrisation over a union triangle reproduces it wherever the two agree --
    and where they do not agree is precisely a seam, which is exactly where a
    triangle must not interpolate between two parametrisations. There are two
    such seams and this handles both without knowing the difference:

      - Between shells. The torso and the thigh are unwrapped against their own
        axes and share no frame at all, and welding makes them share the vertices
        along their join.
      - Within a shell, down the closing column of every tube, where u returns
        from the full circumference to zero. The generator now repeats that
        column so the seam does not exist in its output -- but the boolean welds
        by position, because `manifold3d` will not accept a shell that does not
        close by index, so the repeat is undone by the time the union is built
        and has to be restored here.

    Measured before this, the crotch reached 1352x the median UV density and
    rendered as the skin texture smeared into horizontal streaks across a splayed
    pose. Nothing was ever torn: the surface is closed and watertight throughout,
    and it was only ever the texture that was.

    Copies are given **identical position, normal, weights and colour** -- they
    are the same point and the only thing they may disagree about is where they
    sample the texture. That keeps the split invisible to shading and skinning.

    It does not keep it invisible to a Laplacian, which is defined over
    neighbours and would now see one-sided surfaces meeting at nothing. The
    engine side is the position-weld that DeltaMush.comp and SmoothNormals.comp
    index their adjacency through, so the smoothing still treats these copies as
    the single vertex they geometrically are. **Split here without that remap and
    the seam tears for real.**
    """
    corner_uv = np.zeros((len(faces), 3, 2))

    for triangle, corners in enumerate(faces):
        shell = int(triangle_shell[triangle])

        source, _barycentric = lookup.closest(positions[corners].mean(axis=0), shell)

        a, b, c = lookup.a[source], lookup.b[source], lookup.c[source]
        reference = source_uv[source_faces[source]]

        for slot, corner in enumerate(corners):
            corner_uv[triangle, slot] = barycentric_unclamped(positions[corner], a, b, c) @ reference

    # A vertex needs one copy per distinct UV asked of it. Rounded, so two
    # triangles that agree to floating-point noise do not split a vertex for it.
    wanted: dict[tuple[int, int, int], int] = {}

    rewritten = faces.copy()

    extra_uv: list[np.ndarray] = []
    extra_source: list[int] = []

    for triangle, corners in enumerate(faces):
        for slot, corner in enumerate(corners):
            uv = corner_uv[triangle, slot]
            key = (int(corner), int(round(uv[0] * 1000)), int(round(uv[1] * 1000)))

            index = wanted.get(key)

            if index is None:
                if not any(k[0] == int(corner) for k in wanted):
                    # First claim on this vertex keeps its own slot.
                    index = int(corner)
                    attributes.uv[corner] = uv
                else:
                    index = len(positions) + len(extra_uv)
                    extra_uv.append(uv)
                    extra_source.append(int(corner))

                wanted[key] = index

            rewritten[triangle, slot] = index

    if not extra_uv:
        report("  no UV seams needed splitting")
        return positions, attributes, faces

    source_of = np.array(extra_source, dtype=np.int64)

    grown = Attributes(
        normal=np.concatenate([attributes.normal, attributes.normal[source_of]]),
        uv=np.concatenate([attributes.uv, np.array(extra_uv, dtype=float).reshape(-1, 2)]),
        joints=np.concatenate([attributes.joints, attributes.joints[source_of]]),
        weights=np.concatenate([attributes.weights, attributes.weights[source_of]]),
        colour=np.concatenate([attributes.colour, attributes.colour[source_of]]),
    )

    report(f"  {len(set(extra_source))} seam vertices split into "
           f"{len(set(extra_source)) + len(extra_uv)} copies so each side keeps its own UV")

    return (np.concatenate([positions, positions[source_of]]), grown, rewritten)


def barycentric_unclamped(point: np.ndarray, a: np.ndarray, b: np.ndarray,
                          c: np.ndarray) -> np.ndarray:
    """Barycentric coordinates, allowed outside the triangle.

    Unclamped on purpose: a union triangle is not the source triangle it came
    from and its corners routinely sit a little outside it. Clamping would fold
    those corners onto an edge and reintroduce a small seam of its own.
    """
    ab, ac, ap = b - a, c - a, point - a

    d00 = float(ab @ ab)
    d01 = float(ab @ ac)
    d11 = float(ac @ ac)
    d20 = float(ap @ ab)
    d21 = float(ap @ ac)

    denominator = d00 * d11 - d01 * d01
    if abs(denominator) < 1e-24:
        return np.array([1.0, 0.0, 0.0])

    v = (d11 * d20 - d01 * d21) / denominator
    w = (d00 * d21 - d01 * d20) / denominator

    return np.array([1.0 - v - w, v, w])



def uv_stretch(positions: np.ndarray, uv: np.ndarray, faces: np.ndarray) -> np.ndarray:
    """UV area per unit world area, per triangle. The number the streaking is."""
    a, b, c = positions[faces[:, 0]], positions[faces[:, 1]], positions[faces[:, 2]]
    ua, ub, uc = uv[faces[:, 0]], uv[faces[:, 1]], uv[faces[:, 2]]

    world = 0.5 * np.linalg.norm(np.cross(b - a, c - a), axis=1)

    first, second = ub - ua, uc - ua
    texture = 0.5 * np.abs(first[:, 0] * second[:, 1] - first[:, 1] * second[:, 0])

    return texture / np.maximum(world, 1e-12)


# ---------------------------------------------------------------------------
# glTF out
# ---------------------------------------------------------------------------

class BufferWriter:
    def __init__(self):
        self.blob = bytearray()
        self.views: list[dict] = []

    def add(self, payload: bytes, target: int | None) -> int:
        # Four-byte alignment, which every accessor here needs and glTF requires.
        while len(self.blob) % 4:
            self.blob.append(0)

        view = {"buffer": 0, "byteOffset": len(self.blob), "byteLength": len(payload)}
        if target is not None:
            view["target"] = target

        self.blob.extend(payload)
        self.views.append(view)

        return len(self.views) - 1


def write_gltf(gltf: dict, path: Path, positions: np.ndarray, attributes: Attributes,
               body_faces: np.ndarray, eye_faces: np.ndarray,
               inverse_binds: np.ndarray) -> None:
    """Rewrites the asset around the new geometry, leaving the rig alone.

    Nodes, skin, materials, textures and samplers are carried over untouched --
    the weld changes the skin's topology and nothing about the skeleton driving
    it, and rewriting the parts that did not change is how a rig quietly loses a
    joint.
    """
    writer = BufferWriter()

    position_view = writer.add(positions.astype("<f4").tobytes(), ARRAY_BUFFER)
    normal_view = writer.add(attributes.normal.astype("<f4").tobytes(), ARRAY_BUFFER)
    uv_view = writer.add(attributes.uv.astype("<f4").tobytes(), ARRAY_BUFFER)
    joint_view = writer.add(attributes.joints.astype("<u1").tobytes(), ARRAY_BUFFER)
    colour_view = writer.add(attributes.colour.astype("<f4").tobytes(), ARRAY_BUFFER)
    weight_view = writer.add(attributes.weights.astype("<f4").tobytes(), ARRAY_BUFFER)
    bind_view = writer.add(inverse_binds.astype("<f4").tobytes(), None)
    body_view = writer.add(body_faces.astype("<u4").tobytes(), ELEMENT_ARRAY_BUFFER)
    eye_view = writer.add(eye_faces.astype("<u4").tobytes(), ELEMENT_ARRAY_BUFFER)

    count = len(positions)

    accessors = [
        {"bufferView": position_view, "componentType": FLOAT, "count": count,
         "type": "VEC3",
         "min": [float(v) for v in positions.min(axis=0)],
         "max": [float(v) for v in positions.max(axis=0)]},
        {"bufferView": normal_view, "componentType": FLOAT, "count": count, "type": "VEC3"},
        {"bufferView": uv_view, "componentType": FLOAT, "count": count, "type": "VEC2"},
        {"bufferView": joint_view, "componentType": UNSIGNED_BYTE, "count": count, "type": "VEC4"},
        {"bufferView": colour_view, "componentType": FLOAT, "count": count, "type": "VEC4"},
        {"bufferView": weight_view, "componentType": FLOAT, "count": count, "type": "VEC4"},
        {"bufferView": bind_view, "componentType": FLOAT, "count": len(inverse_binds) // 16,
         "type": "MAT4"},
        {"bufferView": body_view, "componentType": UNSIGNED_INT,
         "count": body_faces.size, "type": "SCALAR"},
        {"bufferView": eye_view, "componentType": UNSIGNED_INT,
         "count": eye_faces.size, "type": "SCALAR"},
    ]

    attribute_map = {
        "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2,
        "JOINTS_0": 3, "WEIGHTS_0": 5, "COLOR_0": 4,
    }

    out = dict(gltf)
    out["asset"] = dict(gltf["asset"], generator="tools/generate_humanoid.py + tools/weld_body.py")
    out["accessors"] = accessors
    out["bufferViews"] = writer.views
    out["buffers"] = [{"uri": path.with_suffix(".bin").name, "byteLength": len(writer.blob)}]

    out["meshes"] = [dict(gltf["meshes"][0], primitives=[
        {"attributes": dict(attribute_map), "indices": 7, "material": 0},
        {"attributes": dict(attribute_map), "indices": 8, "material": 1},
    ])]

    out["skins"] = [dict(gltf["skins"][0], inverseBindMatrices=6)]

    path.write_text(json.dumps(out, indent=1), encoding="utf-8")
    path.with_suffix(".bin").write_bytes(bytes(writer.blob))


# ---------------------------------------------------------------------------

def outward_fraction(positions: np.ndarray, normals: np.ndarray,
                     faces: np.ndarray) -> float:
    """Share of triangles whose winding agrees with their own vertex normals.

    The same test `generate_humanoid.outward_fraction` makes, and for the same
    reason: the engine culls back faces with a counter-clockwise front face, so
    this has to be ~1.0 or the figure renders inside out.

    Against the vertex normals rather than against the enclosed volume. A signed
    tetrahedron volume is only meaningful *summed* -- per triangle it measures
    which side of the origin the face sits on, and the origin here is on the
    ground between the feet, so two thirds of the body reports the wrong sign
    while being perfectly wound. That is a check failing, not a mesh failing.
    """
    a, b, c = positions[faces[:, 0]], positions[faces[:, 1]], positions[faces[:, 2]]

    face = np.cross(b - a, c - a)

    # Zero-area faces have no winding to agree with and cannot be culled either
    # way, so they would only muddy the ratio.
    real = np.einsum("ij,ij->i", face, face) > 1e-24

    authored = (normals[faces[:, 0]] + normals[faces[:, 1]] + normals[faces[:, 2]]) / 3.0
    agreeing = np.einsum("ij,ij->i", face[real], authored[real]) > 0.0

    return float(agreeing.mean()) if real.any() else 1.0


def enclosed_volume(positions: np.ndarray, faces: np.ndarray) -> float:
    """Signed volume, as a second opinion on the winding. Positive is outward."""
    a, b, c = positions[faces[:, 0]], positions[faces[:, 1]], positions[faces[:, 2]]

    return float(np.einsum("ij,ij->i", a, np.cross(b, c)).sum() / 6.0)


def weld(gltf: dict, blob: bytes, report=print):
    positions = read_accessor(gltf, blob, 0).astype(np.float64)
    attributes = Attributes(
        normal=read_accessor(gltf, blob, 1).astype(np.float64),
        uv=read_accessor(gltf, blob, 2).astype(np.float64),
        joints=read_accessor(gltf, blob, 3).astype(np.int64),
        weights=read_accessor(gltf, blob, 5).astype(np.float64),
        colour=read_accessor(gltf, blob, 4).astype(np.float64),
    )

    body_faces = read_accessor(gltf, blob, 7).reshape(-1, 3).astype(np.int64)
    eye_faces = read_accessor(gltf, blob, 8).reshape(-1, 3).astype(np.int64)
    inverse_binds = read_accessor(gltf, blob, 6).reshape(-1)

    bone_count = len(gltf["skins"][0]["joints"])

    # One position per distinct point, and the map onto it. The boolean works in
    # this space; attribute lookup afterwards still uses the original vertices,
    # which is where the UVs that differ between copies live.
    welded_positions, welded_index = weld_positions(positions)
    welded_body_faces = welded_index[body_faces]

    shells = label_shells(welded_index, len(welded_positions), body_faces)
    shell_count = int(shells.max()) + 1
    report(f"  body arrives as {shell_count} separate shells, "
           f"{len(body_faces)} triangles")

    # Welding an already-welded body is not harmful but it is not free either:
    # there is nothing left to union, and the simplify pass would take another
    # 0.02 mm bite out of a mesh that has already had one. Refused rather than
    # made harmless, so a doubled pipeline step is visible instead of silent.
    if shell_count == 1:
        raise SystemExit(
            "  body is already one shell -- nothing to weld. Re-run "
            "generate_humanoid.py first if you meant to start over.")

    # --- union -----------------------------------------------------------
    solids = []
    for shell in range(shell_count):
        faces = welded_body_faces[shells == shell]
        used, remapped = np.unique(faces, return_inverse=True)

        mesh = m3d.Mesh(vert_properties=welded_positions[used].astype(np.float32),
                        tri_verts=remapped.reshape(-1, 3).astype(np.uint32))

        solid = m3d.Manifold(mesh).as_original()
        if solid.status() != m3d.Error.NoError:
            raise SystemExit(f"shell {shell} is not a valid solid: {solid.status()}")

        solids.append(solid)

    identities = {int(solid.original_id()): index for index, solid in enumerate(solids)}

    united = m3d.Manifold.batch_boolean(solids, m3d.OpType.Add)
    if united.status() != m3d.Error.NoError:
        raise SystemExit(f"union failed: {united.status()}")

    united = united.simplify(SIMPLIFY_TOLERANCE)

    if united.genus() != 0:
        raise SystemExit(f"union has genus {united.genus()}, expected 0 -- "
                         "a handle means two forms closed a loop around something")

    result = united.to_mesh()

    welded = np.asarray(result.vert_properties, dtype=np.float64)[:, :3]
    welded_faces = np.asarray(result.tri_verts).astype(np.int64)

    run_start = np.asarray(result.run_index)
    run_identity = np.asarray(result.run_original_id)

    triangle_shell = np.zeros(len(welded_faces), np.int64)
    for run in range(len(run_identity)):
        first, last = run_start[run] // 3, run_start[run + 1] // 3
        triangle_shell[first:last] = identities[int(run_identity[run])]

    report(f"  united into 1 shell, {len(welded)} vertices, "
           f"{len(welded_faces)} triangles")

    # --- attributes ------------------------------------------------------
    lookup = SurfaceLookup(positions, body_faces, shells)

    welded_attributes, interpolated = transfer_attributes(
        welded, welded_faces, triangle_shell, positions, body_faces, lookup, attributes)

    report(f"  {int(interpolated.sum())} vertices cut in along seams and "
           f"interpolated, {len(welded) - int(interpolated.sum())} copied intact")

    # --- seam repair -----------------------------------------------------
    seams = seam_vertices(welded_faces, triangle_shell, len(welded))
    neighbours = build_neighbours(welded_faces, len(welded))

    report(f"  {int(seams.sum())} vertices sit on a seam")

    weight_distance = geodesic_band(welded, welded_faces, seams, WEIGHT_BAND)
    weight_strength = np.where(np.isfinite(weight_distance),
                               np.clip(1.0 - weight_distance / WEIGHT_BAND, 0.0, 1.0), 0.0)

    welded_attributes.joints, welded_attributes.weights = relax_weights(
        welded_attributes.joints.astype(np.int64), welded_attributes.weights,
        neighbours, weight_strength, bone_count)

    # Then again over each limb root, which the seam band above cannot reach.
    root_strength = limb_root_strength(welded, gltf, inverse_binds)

    welded_attributes.joints, welded_attributes.weights = relax_weights(
        welded_attributes.joints.astype(np.int64), welded_attributes.weights,
        neighbours, root_strength, bone_count,
        LIMB_ROOT_ITERATIONS, LIMB_ROOT_RATE)

    report(f"  {int((root_strength > 0.0).sum())} vertices sit in a limb root, "
           f"relaxed over {LIMB_ROOT_BAND * 100:.0f} cm")

    fillet_distance = geodesic_band(welded, welded_faces, seams, FILLET_BAND)
    fillet_strength = np.where(np.isfinite(fillet_distance),
                               np.clip(1.0 - fillet_distance / FILLET_BAND, 0.0, 1.0), 0.0)
    # Squared, so the band leaves the untouched surface tangentially instead of
    # with a ridge of its own at the outer edge -- which is a seam again, just
    # moved 8 mm sideways.
    fillet_strength = fillet_strength ** 2

    filleted, travelled = fillet_seams(welded, neighbours, fillet_strength)

    # The number that decides whether this is a fillet or a reshape, so it is
    # reported in full rather than as a maximum. A max sitting exactly on
    # FILLET_CLAMP means the relaxation is still pulling when the clamp stops it,
    # and a clamp that is doing the shaping produces a shelf at its own radius
    # instead of a radius -- the band has to converge inside the bound on its own.
    moved = travelled > 1e-9

    if moved.any():
        report(f"  fillet moved {int(moved.sum())} vertices "
               f"({int(moved.sum()) / len(welded):.1%} of the skin), "
               f"leaving {int((~moved).sum())} bit-exact")
        report(f"    displacement mm: median {np.median(travelled[moved]) * 1000:.2f}"
               f"  p90 {np.percentile(travelled[moved], 90) * 1000:.2f}"
               f"  max {travelled.max() * 1000:.2f}"
               f"  (clamp {FILLET_CLAMP * 1000:.2f})")

        at_clamp = int((travelled > FILLET_CLAMP * 0.999).sum())
        report(f"    {at_clamp} vertices against the clamp"
               f" ({at_clamp / max(1, int(moved.sum())):.1%} of those moved)")
    else:
        report("  fillet moved nothing")

    # --- normals ---------------------------------------------------------
    # Recomputed only where the weld changed the surface. Away from a seam the
    # authored normal and the face-averaged one already agree to a median of
    # 0.005 degrees, so recomputing everywhere would be nearly a no-op -- but
    # only nearly, and the relief features are exactly where "nearly" is not
    # good enough. Inside the band the authored normal is the one belonging to a
    # shell that no longer ends there, and it has to go.
    # Recomputed for every vertex, not blended toward the authored value inside
    # the band and away from it outside.
    #
    # Blending was tried first and is worse, for a reason worth recording. The
    # two normals disagree sharply exactly at a deep seam, where the authored one
    # is not a poorer estimate of the same surface but the correct normal of a
    # *different* one -- the shell that used to end at that vertex. Guarding
    # against averaging two opposed directions means switching the blend off
    # where they disagree, and that guard is itself a discontinuity: the mix
    # factor jumps from a smooth falloff to 1 along a curve that wanders through
    # the triangles. Rendered, it is a jagged stair-stepped line down the
    # shoulder -- a seam produced by the repair for the seam.
    #
    # A single uniform rule has no such boundary anywhere. It costs very little:
    # measured against the generator's own output, the authored normals already
    # *are* area-weighted face normals to a median of 0.005 degrees, because
    # apply_relief recomputes them that way. Where they were not -- the cap rings
    # closing each shell -- the shell no longer ends there and the authored value
    # was describing geometry that has been deleted.
    welded_attributes.normal = relax_normals(
        face_normals(filleted, welded_faces), neighbours, fillet_strength)

    # The vertex colours carry baked occlusion and flex response, both baked per
    # shell against per-shell normals, and both arrive across the seam as a
    # sawtooth. Diffused over the weight band rather than the fillet's: like a
    # weight discontinuity and unlike a crease, this shows at a scale much larger
    # than the geometry carrying it -- it is a shading term, so a 2 mm ridge in
    # it paints a centimetre of skin. See relax_field.
    before_colour = welded_attributes.colour[:, :2].copy()
    welded_attributes.colour[:, :2] = relax_field(
        welded_attributes.colour[:, :2], neighbours, weight_strength,
        COLOUR_ITERATIONS, COLOUR_RATE)

    shifted = np.abs(welded_attributes.colour[:, 0] - before_colour[:, 0])
    report(f"  occlusion smoothed across the seam: {int((shifted > 0.01).sum())} "
           f"vertices moved by more than 1%, max {shifted.max():.2f}")

    # --- UV seams --------------------------------------------------------
    before = uv_stretch(filleted, welded_attributes.uv, welded_faces)
    typical = np.median(before)

    filleted, welded_attributes, welded_faces = assign_uvs(
        filleted, welded_attributes, welded_faces, triangle_shell,
        lookup, body_faces, attributes.uv, report)

    after = uv_stretch(filleted, welded_attributes.uv, welded_faces)

    report(f"  UV density over median: was p99 {np.percentile(before, 99) / typical:.0f}x "
           f"max {before.max() / typical:.0f}x, "
           f"now p99 {np.percentile(after, 99) / typical:.0f}x "
           f"max {after.max() / typical:.0f}x")

    # --- eyes, carried over untouched ------------------------------------
    eye_used = np.unique(eye_faces)
    eye_remap = np.full(len(positions), -1, np.int64)
    eye_remap[eye_used] = np.arange(len(eye_used)) + len(filleted)

    final_positions = np.concatenate([filleted, positions[eye_used]])
    final_attributes = welded_attributes.concat(attributes.take(eye_used))
    final_eye_faces = eye_remap[eye_faces]

    report(f"  eyes carried over unchanged: {len(eye_used)} vertices, "
           f"{len(eye_faces)} triangles")

    # `filleted` rather than `welded`: the UV split grew the body's vertex count,
    # and the caller uses this to know where the skin ends and the eyes begin.
    return (final_positions, final_attributes, welded_faces.astype(np.uint32),
            final_eye_faces.astype(np.uint32), inverse_binds, filleted, positions,
            body_faces)


def main() -> None:
    assets = Path(__file__).resolve().parent.parent / "tests" / "assets"

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-i", "--input", type=Path, default=assets / "models" / "humanoid.gltf")
    parser.add_argument("-o", "--output", type=Path, default=None)
    args = parser.parse_args()

    output = args.output or args.input

    gltf = json.loads(args.input.read_text(encoding="utf-8"))
    blob = (args.input.parent / gltf["buffers"][0]["uri"]).read_bytes()

    print(f"Welding {args.input}")

    (positions, attributes, body_faces, eye_faces,
     inverse_binds, body, source, source_faces) = weld(gltf, blob)

    body_count = len(body)

    # --- self-checks, before anything is written -------------------------
    # Welded by position, not by index. Splitting the UV seams deliberately gives
    # one point several indices, so index-adjacency reports a boundary edge along
    # every seam while the surface is closed -- the copies are the same point.
    # Position is the invariant that actually matters here, and it is the one the
    # engine's smoothing passes reconstruct too.
    key = np.round(positions[:body_count] * 1e5).astype(np.int64)
    _unique, canonical = np.unique(key, axis=0, return_inverse=True)

    edges: dict[tuple[int, int], int] = defaultdict(int)
    for corners in canonical[body_faces]:
        for a, b in ((corners[0], corners[1]), (corners[1], corners[2]),
                     (corners[2], corners[0])):
            edges[(min(a, b), max(a, b))] += 1

    boundary = sum(1 for hits in edges.values() if hits == 1)
    nonmanifold = sum(1 for hits in edges.values() if hits > 2)

    if boundary or nonmanifold:
        raise SystemExit(f"welded body is not closed: {boundary} boundary edges, "
                         f"{nonmanifold} non-manifold edges")

    outward = outward_fraction(positions, attributes.normal, body_faces)
    if outward < 0.99:
        raise SystemExit(f"winding self-check failed: {outward:.1%} outward-facing. "
                         "The engine culls back faces, so this would render inside out.")

    volume = enclosed_volume(positions, body_faces)
    if volume <= 0.0:
        raise SystemExit(f"welded body encloses {volume:.5f} m3 -- wound inside out")

    # The generator checks this too, but it checks the surface it authored. The
    # fillet below moves vertices by up to its 2 mm clamp, and a sole authored
    # with less clearance than that can be relaxed straight through the floor
    # after the generator has already signed it off.
    lowest = float(positions[:body_count, 1].min())
    if lowest < 0.0:
        below = int((positions[:body_count, 1] < 0.0).sum())
        raise SystemExit(f"{below} welded vertices sit below y=0, the lowest at "
                         f"{lowest * 1000:.2f} mm -- the figure would stand in "
                         "the floor rather than on it.")

    totals = attributes.weights.sum(axis=1)
    if not np.allclose(totals[:body_count], 1.0, atol=1e-4):
        worst = np.abs(totals[:body_count] - 1.0).max()
        raise SystemExit(f"skin weights do not sum to one (worst {worst:.5f})")

    output.parent.mkdir(parents=True, exist_ok=True)
    write_gltf(gltf, output, positions, attributes, body_faces, eye_faces, inverse_binds)

    print(f"Wrote {output} (+ .bin)")
    print(f"  {len(positions)} vertices, "
          f"{len(body_faces) + len(eye_faces)} triangles, one connected skin")
    print(f"  {outward:.1%} outward-facing, 0 boundary edges, 0 non-manifold edges")


if __name__ == "__main__":
    main()
