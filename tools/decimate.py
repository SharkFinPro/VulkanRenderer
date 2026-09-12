#!/usr/bin/env python3
"""Quadric error decimation, with a per-vertex density weight.

Polygonising a body fine enough for fingers gives far more triangles than the
runtime wants -- at 2.5 mm the field yields ~766k, against a budget of ~150k --
and the excess is not evenly distributed. A thigh is a nearly developable
surface that a handful of triangles describes exactly; a knuckle, an ear and a
web are not. Uniform decimation would spend the budget in proportion to *area*,
which is precisely backwards.

So each vertex carries an importance multiplier, and collapsing near an
important vertex costs more. The budget then flows to where curvature and
anatomy actually are.

Nothing here interpolates vertex attributes through a collapse, which is the
usual source of skinning-weight mush in a decimated character. It does not have
to: every attribute in this pipeline -- weights, normals, occlusion, flex
response -- is a function of position, so they are simply re-evaluated on the
decimated positions afterwards.
"""

from __future__ import annotations

import heapq

import numpy as np


def face_quadrics(vertices: np.ndarray, faces: np.ndarray) -> np.ndarray:
    """Accumulates the plane quadric of every incident face onto each vertex.

    Stored as the ten unique entries of the symmetric 4x4, in the order
    (xx, xy, xz, xw, yy, yz, yw, zz, zw, ww).
    """
    a, b, c = vertices[faces[:, 0]], vertices[faces[:, 1]], vertices[faces[:, 2]]

    normal = np.cross(b - a, c - a)
    length = np.linalg.norm(normal, axis=1, keepdims=True)
    normal = np.divide(normal, length, out=np.zeros_like(normal), where=length > 1e-20)

    offset = -np.einsum("ij,ij->i", normal, a)
    plane = np.concatenate([normal, offset[:, None]], axis=1)

    pairs = [(0, 0), (0, 1), (0, 2), (0, 3), (1, 1), (1, 2), (1, 3), (2, 2), (2, 3), (3, 3)]
    entries = np.stack([plane[:, i] * plane[:, j] for i, j in pairs], axis=1)

    quadrics = np.zeros((len(vertices), 10))
    for corner in range(3):
        np.add.at(quadrics, faces[:, corner], entries)

    return quadrics


def _matrix(q: np.ndarray) -> np.ndarray:
    return np.array([
        [q[0], q[1], q[2], q[3]],
        [q[1], q[4], q[5], q[6]],
        [q[2], q[5], q[7], q[8]],
        [q[3], q[6], q[8], q[9]],
    ])


def _best_position(q: np.ndarray, a: np.ndarray, b: np.ndarray) -> tuple[np.ndarray, float]:
    """Position minimising v^T Q v, falling back when the system is singular."""
    matrix = _matrix(q)

    try:
        solved = np.linalg.solve(matrix[:3, :3], -matrix[:3, 3])
        candidates = [solved, (a + b) * 0.5, a, b]
    except np.linalg.LinAlgError:
        candidates = [(a + b) * 0.5, a, b]

    best, best_cost = None, None
    for point in candidates:
        v = np.array([point[0], point[1], point[2], 1.0])
        cost = float(v @ matrix @ v)
        if best_cost is None or cost < best_cost:
            best, best_cost = point, cost

    return best, max(best_cost, 0.0)


def decimate(vertices: np.ndarray, faces: np.ndarray, target: int,
             importance: np.ndarray | None = None, max_error: float = 0.0015,
             verbose: bool = False):
    """Collapses edges until `target` triangles remain. Returns (vertices, faces).

    Half-edge collapses with two guards. Flipped triangles are rejected, which
    is the cheap check and catches most damage. The link condition is also
    enforced -- an edge may only collapse when exactly the two vertices opposite
    it are shared by both endpoints' neighbourhoods -- because without it a
    collapse can weld two sheets that merely pass close to one another, and this
    surface has plenty of those: a finger beside a finger, an arm beside a ribcage.
    """
    vertices = vertices.copy()
    faces = faces.copy()

    count = len(vertices)
    if importance is None:
        importance = np.ones(count)

    quadrics = face_quadrics(vertices, faces)

    incident: list[set[int]] = [set() for _ in range(count)]
    for index, (a, b, c) in enumerate(faces):
        incident[a].add(index)
        incident[b].add(index)
        incident[c].add(index)

    neighbours: list[set[int]] = [set() for _ in range(count)]
    for a, b, c in faces:
        neighbours[a].update((b, c))
        neighbours[b].update((a, c))
        neighbours[c].update((a, b))

    alive_face = np.ones(len(faces), dtype=bool)
    alive_vertex = np.ones(count, dtype=bool)
    version = np.zeros(count, dtype=np.int64)

    def cost_of(u: int, v: int) -> tuple[float, np.ndarray, float]:
        point, error = _best_position(quadrics[u] + quadrics[v], vertices[u], vertices[v])

        # Importance multiplies the error, so a collapse in a dense region has
        # to be far cheaper geometrically before it is taken. The raw error is
        # returned alongside because importance biases *which* collapse happens
        # while the ceiling below has to bound how far the surface actually
        # moves -- weighting alone does not, and a single bad collapse on a
        # 21 mm finger moved a vertex 18.6 mm, clean across the digit.
        return error * max(importance[u], importance[v]), point, error

    heap: list[tuple[float, int, int, int, int]] = []
    seen: set[tuple[int, int]] = set()
    for a, b, c in faces:
        for u, v in ((int(a), int(b)), (int(b), int(c)), (int(c), int(a))):
            edge = (u, v) if u < v else (v, u)
            if edge in seen:
                continue
            seen.add(edge)
            error, _, _ = cost_of(*edge)
            heap.append((error, edge[0], edge[1], 0, 0))
    heapq.heapify(heap)
    del seen

    # Stale entries are never removed from the heap, only skipped when popped,
    # and every collapse pushes one per neighbour -- so on a body-sized mesh the
    # heap grows faster than the mesh shrinks. Left alone it reached 6.5 GB and
    # was killed before finishing. Compacting whenever it outgrows this bound
    # keeps it proportional to the surviving mesh.
    compact_at = max(200000, 4 * len(heap))

    live = int(alive_face.sum())

    def link(x: int) -> set[int]:
        return neighbours[x]

    while live > target and heap:
        error, u, v, vu, vv = heapq.heappop(heap)

        if not alive_vertex[u] or not alive_vertex[v]:
            continue
        if version[u] != vu or version[v] != vv:
            continue
        if v not in neighbours[u]:
            continue

        shared = link(u) & link(v)

        # The two vertices opposite the edge, and no others. More than two means
        # collapsing would pinch the surface into a non-manifold seam.
        opposite = set()
        for face in incident[u] & incident[v]:
            opposite.update(set(faces[face]) - {u, v})

        if len(shared) != len(opposite) or shared != opposite:
            continue

        _, point, raw = cost_of(u, v)

        # Bound how far the surface may move, regardless of how attractive the
        # collapse looked. The quadric error is a sum of squared plane
        # distances, so this bounds every one of them by max_error.
        if raw > max_error * max_error:
            continue

        # Reject collapses that turn a triangle inside out.
        moved = [f for f in (incident[u] | incident[v]) if alive_face[f]]
        flipped = False
        for face in moved:
            tri = faces[face]
            if u in tri and v in tri:
                continue

            corners = vertices[tri].copy()
            before = np.cross(corners[1] - corners[0], corners[2] - corners[0])

            replaced = corners.copy()
            for slot in range(3):
                if tri[slot] in (u, v):
                    replaced[slot] = point
            after = np.cross(replaced[1] - replaced[0], replaced[2] - replaced[0])

            if float(before @ after) <= 0.0:
                flipped = True
                break

        if flipped:
            continue

        # Commit: v folds into u.
        vertices[u] = point
        quadrics[u] = quadrics[u] + quadrics[v]
        importance[u] = max(importance[u], importance[v])

        for face in list(incident[u] & incident[v]):
            if alive_face[face]:
                alive_face[face] = False
                live -= 1
                for corner in faces[face]:
                    incident[corner].discard(face)

        for face in list(incident[v]):
            # Mutated in place: np.where here allocates a fresh three-element
            # array per incident face per collapse, which on this mesh is
            # millions of throwaway arrays.
            row = faces[face]
            for slot in range(3):
                if row[slot] == v:
                    row[slot] = u
            incident[u].add(face)

        incident[v].clear()
        alive_vertex[v] = False

        neighbours[u].update(neighbours[v])
        neighbours[u].discard(u)
        neighbours[u].discard(v)
        for other in neighbours[v]:
            neighbours[other].discard(v)
            if other != u:
                neighbours[other].add(u)
        neighbours[v].clear()

        version[u] += 1

        for other in neighbours[u]:
            if not alive_vertex[other]:
                continue
            fresh, _, _ = cost_of(u, other)
            heapq.heappush(heap, (fresh, u, other, version[u], version[other]))

        if len(heap) > compact_at:
            heap = [entry for entry in heap
                    if alive_vertex[entry[1]] and alive_vertex[entry[2]]
                    and version[entry[1]] == entry[3] and version[entry[2]] == entry[4]]
            heapq.heapify(heap)
            compact_at = max(200000, 4 * len(heap))

        if verbose and live % 50000 < 2:
            print(f"    {live} triangles")

    keep = np.nonzero(alive_face)[0]
    faces = faces[keep]

    used, faces = np.unique(faces, return_inverse=True)

    return vertices[used], faces.reshape(-1, 3)
