#!/usr/bin/env python3
"""Builds the humanoid from the field and writes it as glTF.

The replacement for `generate_humanoid.build()`. Same authoring tables, same
skeleton, same weight rules, same glTF writer -- what changes is that the body
arrives as one polygonised field rather than as 32 interpenetrating shells.

Every vertex attribute is *re-evaluated* on the final positions rather than
carried through polygonisation and decimation. That is not a shortcut, it is the
main structural benefit of building from a field: weights, normals, occlusion
and flex response are all functions of position already, so there is nothing to
interpolate and nothing to smear. A decimated character normally loses its
skinning weights to exactly that smearing.

Usage:
    python tools/export_body.py -o tests/assets/models/humanoid.gltf
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import body_field as bf  # noqa: E402
import decimate as dec  # noqa: E402
import generate_humanoid as hm  # noqa: E402
import sdf  # noqa: E402

# How sharply weights hand over between pieces where two overlap. A few
# millimetres, matching the scale the fillets themselves form over.
WEIGHT_TAU = 0.004

# A piece further than this behind the nearest one cannot influence a vertex's
# weights enough to matter, and is skipped. exp(-0.02/0.004) is under 1e-2.
WEIGHT_REACH = 0.020


def piece_weight_functions(side_pieces) -> list:
    """Pairs every piece in the field with the positional weight rule it was
    built against, so an isosurface vertex is weighted by exactly the call a
    lofted ring would have made."""
    return side_pieces


def weight_rules() -> list:
    """(piece name prefix, callable(point) -> Weights) for every piece."""
    rules: dict[str, object] = {}

    rules["torso"] = lambda p: hm.torso_weights(p[1])
    rules["head"] = lambda p: hm.head_weights(p[1])
    rules["ear+1"] = lambda p: hm.head_weights(p[1])
    rules["ear-1"] = lambda p: hm.head_weights(p[1])

    for _sign, chain in hm.LIMB_CHAINS:
        joints = [name for name, _r, _f, _g, _b in chain]
        rules[f"limb:{joints[0]}"] = (lambda js: lambda p: hm.chain_weights(js, p))(joints)

    for side in ("L", "R"):
        rules[f"palm.{side}"] = (lambda s: lambda p: hm.limb_weights(
            f"wrist.{s}", f"palm.{s}", hm.hand_parameter(s, p)))(side)

        for name in [f[0] for f in hm.FINGERS] + ["thumb"]:
            rules[f"{name}.{side}"] = (lambda n, s: lambda p: hm.digit_weights(n, s, p))(name, side)

        # The thenar sheet belongs to the joint it spans from, split with the
        # palm so it cannot tear away from either digit it connects.
        rules[f"thenar.{side}"] = (lambda s: lambda p: hm.merge_weights(
            [(f"thumb.{s}", 0.5)] + [(n, w * 0.5) for n, w in
                                     hm.limb_weights(f"wrist.{s}", f"palm.{s}",
                                                     hm.hand_parameter(s, p))]))(side)

        def foot_rule(p, s=side):
            span = hm.SKELETON[f"toe.{s}"][1][2] - (-0.058)
            t = max(0.0, min(1.0, (p[2] + 0.058) / span))
            return hm.limb_weights(f"ankle.{s}", f"toe.{s}", t)

        rules[f"foot.{side}"] = foot_rule

        for index in range(len(hm.TOES)):
            rules[f"toe{index}.{side}"] = (lambda s: lambda p: hm.joint_weights(f"toe.{s}"))(side)

    return rules


def vertex_weights(points: np.ndarray, blends, rules) -> list:
    """Skin weights for every vertex, blended across pieces by field proximity.

    A softmax over the piece distances rather than a nearest-piece pick. The
    difference matters exactly at the junctions this whole exercise is about: a
    hard pick puts a weight discontinuity along the very seam the geometry no
    longer has, and the surface would tear there under a pose even though it is
    continuous at rest.
    """
    distances = np.stack([b.piece.distance(points) for b in blends], axis=1)
    nearest = distances.min(axis=1)

    names = [b.piece.name for b in blends]
    functions = [rules.get(name) for name in names]

    missing = {name for name, fn in zip(names, functions) if fn is None}
    if missing:
        raise SystemExit(f"no weight rule for pieces: {sorted(missing)}")

    out: list = []
    within = distances - nearest[:, None] < WEIGHT_REACH

    for index in range(len(points)):
        point = tuple(points[index])
        entries: list = []
        total = 0.0

        for piece in np.nonzero(within[index])[0]:
            share = float(np.exp(-(distances[index, piece] - nearest[index]) / WEIGHT_TAU))
            total += share

            for name, amount in functions[piece](point):
                entries.append((name, amount * share))

        out.append(hm.merge_weights([(n, a / total) for n, a in entries]))

    return out


def apply_relief(vertices: np.ndarray, normals: np.ndarray, features: list,
                 faces: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Displaces the meshed surface by the relief tables, as add_loft does.

    Relief used to be folded into the field, which seemed strictly better --
    subtract a scalar from a distance function and its zero set moves by that
    much, with no dependence on tessellation. That is only true for a *metric*
    field. Ours under-reports: the elliptical section is squashed to a circle of
    its smaller half-extent, so at the face the gradient is about 0.44 and every
    feature displaced 1/0.44 as far as it asked for. Stacked with its
    neighbours, an eye socket authored at 4.7 mm came out 23.4 mm deep, which is
    what turned the face into hollows.

    Correcting it inside the field would mean a gradient evaluation per sample
    -- six extra field calls at every grid corner -- for a displacement that
    only ever needs to exist at vertices. Doing it here instead is cheaper,
    exactly reproduces the amounts the tables were authored against, and is what
    the tables were tuned on in the first place.
    """
    if not features:
        return vertices, normals

    centres = np.array([f[0] for f in features], dtype=float)
    radii = np.array([f[1] for f in features], dtype=float)
    amounts = np.array([f[2] for f in features], dtype=float)
    directed = np.array([f[3] is not None for f in features])
    directions = np.array([f[3] if f[3] is not None else (0.0, 0.0, 0.0)
                           for f in features], dtype=float)
    frames = np.array([f[4] if f[4] is not None else ((1, 0, 0), (0, 1, 0), (0, 0, 1))
                       for f in features], dtype=float)

    moved = vertices.copy()

    # Chunked: the falloff is (N, F, 3) and both counts are large.
    for start in range(0, len(vertices), 8000):
        stop = min(start + 8000, len(vertices))
        here = vertices[start:stop]

        offset = here[:, None, :] - centres[None, :, :]
        local = np.einsum("nfi,fai->nfa", offset, frames)
        spread = np.sum((local / radii[None, :, :]) ** 2, axis=2)

        # (1 - d^2)^2 reaches zero in value *and* slope at the rim, so a feature
        # fades into the surface instead of ending at a step.
        strength = np.where(spread >= 1.0, 0.0, (1.0 - np.minimum(spread, 1.0)) ** 2)
        strength = strength * amounts[None, :]

        along_normal = np.where(directed[None, :], 0.0, strength).sum(axis=1)
        moved[start:stop] += normals[start:stop] * along_normal[:, None]

        if directed.any():
            moved[start:stop] += (strength[:, directed, None]
                                  * directions[directed][None, :, :]).sum(axis=1)

    return moved, mesh_normals(moved, faces, normals)


def mesh_normals(vertices: np.ndarray, faces: np.ndarray,
                 fallback: np.ndarray | None = None) -> np.ndarray:
    """Area-weighted vertex normals, the construction the asset's own use.

    Needed once the mesh has been displaced off the field, because the field no
    longer describes where the skin is.
    """
    a, b, c = vertices[faces[:, 0]], vertices[faces[:, 1]], vertices[faces[:, 2]]
    face = np.cross(b - a, c - a)

    fresh = np.zeros_like(vertices)
    for corner in range(3):
        np.add.at(fresh, faces[:, corner], face)

    length = np.linalg.norm(fresh, axis=1, keepdims=True)
    seed = np.zeros_like(vertices) if fallback is None else fallback.copy()

    return np.divide(fresh, length, out=seed, where=length > 1e-20)


def smooth_weights(weights: list, faces: np.ndarray, vertex_count: int,
                   iterations: int = 12, rate: float = 0.5) -> list:
    """Diffuses skin weights over the surface, across junctions included.

    The analytic rules are deliberately piecewise: `limb_weights` hands over
    within BLEND_SPAN of each joint and leaves the span between rigid to its own
    bone. That is right for a lofted body made of separate shells, because there
    is nowhere for influence to travel *between* pieces -- an upper arm and the
    ribcage beside it share no edges, so no amount of blending could couple them.

    Measured on the shipped body, the median vertex had an effective bone count
    of 1.00: the skin moved rigidly with whichever bone owned it, and neighbouring
    limbs deformed independently. That is what reads as a mannequin assembled
    from separate pieces of skin rather than one organism.

    A connected manifold changes what is possible. Laplacian diffusion over the
    mesh lets influence cross every junction the blends produced, so the skin
    over an armpit is driven partly by the arm and partly by the chest and has
    to fold when they close. This is the payoff of the geometry work: it is not
    an approximation of cohesion, it is cohesion the old topology could not
    express.

    Weights are renormalised every step, so the partition of unity the palette
    relies on is preserved exactly.
    """
    joints = sorted({name for entry in weights for name, _amount in entry})
    index = {name: i for i, name in enumerate(joints)}

    dense = np.zeros((vertex_count, len(joints)))
    for vertex, entry in enumerate(weights):
        for name, amount in entry:
            dense[vertex, index[name]] = amount

    edges = np.vstack([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    edges = np.vstack([edges, edges[:, ::-1]])

    # Sorted by source once, so each iteration is a contiguous segment sum
    # rather than a scatter. np.add.at is roughly ten times slower here, and at
    # 900k edges by 54 joints by 12 iterations that was most of the export.
    order = np.argsort(edges[:, 0], kind="stable")
    source = edges[order, 0]
    target = edges[order, 1]

    degree = np.bincount(source, minlength=vertex_count).astype(float)
    starts = np.concatenate([[0], np.cumsum(degree).astype(np.int64)[:-1]])
    present = degree > 0
    degree[~present] = 1.0

    for _ in range(iterations):
        summed = np.add.reduceat(dense[target], starts, axis=0)
        gathered = np.zeros_like(dense)
        gathered[present] = summed[present]
        gathered /= degree[:, None]

        dense = (1.0 - rate) * dense + rate * gathered
        dense /= np.maximum(dense.sum(axis=1, keepdims=True), 1e-12)

    # Back to sparse lists, keeping only what survives the 4-influence limit.
    out = []
    for vertex in range(vertex_count):
        row = dense[vertex]
        keep = np.argsort(row)[::-1][:hm.MAX_INFLUENCES]
        keep = [k for k in keep if row[k] > 1e-4]

        total = float(row[keep].sum())
        out.append([(joints[k], float(row[k]) / total) for k in keep])

    return out


def vertex_uvs(points: np.ndarray, blends) -> np.ndarray:
    """Texture coordinates from the nearest piece's own sweep parametrisation.

    The same scheme add_swept used -- distance around the section for u,
    distance along the sweep for v -- reconstructed for a surface that is no
    longer made of rings. Each vertex takes the parametrisation of whichever
    piece it is nearest, which is well defined everywhere and continuous except
    where the nearest piece changes, and that happens inside the creases the
    blends produce.

    A world-plane projection was tried first and is much worse than it sounds:
    the skin map tiles every 167 mm of world space, so every surface running
    parallel to the projection plane came out in horizontal stripes.
    """
    distances = np.stack([b.piece.distance(points) for b in blends], axis=1)
    nearest = np.argmin(distances, axis=1)

    uvs = np.zeros((len(points), 2))

    for index, blend in enumerate(blends):
        here = nearest == index
        if not here.any():
            continue

        along, around, girth = blend.piece.parametrise(points[here])

        uvs[here, 0] = around * girth * hm.DETAIL_DENSITY
        uvs[here, 1] = along * hm.DETAIL_DENSITY * 0.25

    return uvs


def vertex_flex(points: np.ndarray, normals: np.ndarray, blends) -> np.ndarray:
    """Signed pose response: positive on a muscle belly, negative in a crease.

    Same two contributions generate_humanoid bakes -- the muscle term from the
    limb shaping callbacks, the fold term from bake_creases -- both of which are
    positional and so transfer without interpolation.
    """
    flex = np.zeros(len(points))

    for blend in blends:
        piece = blend.piece
        if not piece.name.startswith("limb:") or piece.shape is None:
            continue

        # Only where this limb is the nearest surface, so an arm's muscles do
        # not swell the ribs it passes.
        distance = piece.distance(points)
        near = distance < 0.02
        if not near.any():
            continue

        here = points[near]
        centre = np.zeros_like(here)
        outward = np.zeros_like(here)

        # Closest point on the limb's centre line, and the outward direction.
        best = None
        for s in range(len(piece.start)):
            pa = here - piece.start[s]
            t = np.clip(pa @ piece.axis[s] / piece.axis_sq[s], 0.0, 1.0)
            on = piece.start[s] + np.outer(t, piece.axis[s])
            gap = np.linalg.norm(here - on, axis=1)

            if best is None:
                best, centre = gap, on
            else:
                take = gap < best
                centre = np.where(take[:, None], on, centre)
                best = np.where(take, gap, best)

        offset = here - centre
        length = np.linalg.norm(offset, axis=1, keepdims=True)
        outward = np.divide(offset, length, out=np.zeros_like(offset), where=length > 1e-12)

        flex[near] += piece.shape(centre, outward) * hm.MUSCLE_FLEX_GAIN

    # Creases, from bake_creases: skin gathers on the inside of a closing joint.
    for name, token in hm.FOLD_JOINTS.items():
        centre = np.asarray(hm.SKELETON[name][1], dtype=float)
        pull = np.asarray(hm.muscle_direction(token, 1.0 if name.endswith(".L") else -1.0))

        offset = points - centre
        distance = np.linalg.norm(offset, axis=1)
        near = distance < hm.FOLD_RADIUS
        if not near.any():
            continue

        falloff = 1.0 - (distance / hm.FOLD_RADIUS) ** 2
        facing = np.maximum(normals @ pull, 0.0)

        crease = np.where(near, falloff * facing * facing, 0.0)
        flex -= crease * hm.FOLD_DEPTH

    return np.clip(flex, -1.0, 1.0)


def occlusion_of(field, points: np.ndarray, normals: np.ndarray) -> np.ndarray:
    """SDF ambient occlusion, gradient-corrected.

    The correction is not optional. A smooth minimum undershoots true distance
    by up to k/4 exactly in the blend region, so an uncorrected march reads
    every fillet as a cavity and bakes a dark seam along precisely the junctions
    this whole approach exists to make continuous.
    """
    total = np.zeros(len(points))
    weight = 1.0

    for step in range(1, 6):
        distance = 0.004 * step
        total += weight * (distance - sdf.metric_distance(field, points + normals * distance))
        weight *= 0.65

    return np.clip(1.0 - 1.6 * total, 0.0, 1.0)


def build(resolution: float, target: int, relief: bool = True, verbose: bool = True):
    """Field -> polygonised -> decimated -> attributed MeshBuilder."""
    stamp = time.perf_counter()

    def note(message: str) -> None:
        if verbose:
            print(f"  [{time.perf_counter() - stamp:6.1f}s] {message}")

    # The field carries the body's *forms* only. Relief is applied to the mesh
    # afterwards, for the reason apply_relief explains.
    blends = bf.build_blends()
    field = sdf.make_field(blends, True)
    note(f"{len(blends)} pieces")

    lo, hi = bf.bounds(blends, pad=bf.BLEND_CEILING + 0.01)
    vertices, quads = sdf.surface_nets(field, lo, hi, resolution, band=0.0)
    faces = sdf.triangulate(quads)
    note(f"polygonised: {sdf.mesh_report(vertices, faces)}")

    # Measured on the dense mesh, before relief moves anything off the field.
    offset = np.abs(sdf.metric_distance(field, vertices))
    note(f"deviation from field: mean {offset.mean() * 1000:.3f} mm, "
         f"p99 {np.percentile(offset, 99) * 1000:.3f} mm, "
         f"max {offset.max() * 1000:.2f} mm ({int((offset > 0.005).sum())} over 5 mm)")

    # Relief goes on *before* decimation, and the order is the whole point.
    #
    # Applied afterwards it lands on whatever vertices survived the budget, and
    # the budget is spread over a whole body: the face ended up with a fraction
    # of the density the loft gives it -- 8130 vertices on its head alone -- so
    # a nose and an eye socket had nothing to be carved into and the face came
    # out blank. Applied here it displaces the full-resolution surface, and
    # because quadric decimation is curvature-aware it then *protects* the
    # features it finds rather than averaging them away.
    if relief:
        normals = sdf.gradient(field, vertices)
        vertices, normals = apply_relief(vertices, normals, bf.relief_features(), faces)
        note("relief displaced onto the dense mesh")

    vertices, faces = dec.decimate(vertices, faces, target,
                                   importance=bf.detail_importance(vertices))
    note(f"decimated:   {sdf.mesh_report(vertices, faces)}")

    # From the mesh, not the field: relief has moved the surface away from it.
    normals = mesh_normals(vertices, faces)

    occlusion = occlusion_of(field, vertices, normals)
    flex = vertex_flex(vertices, normals, blends)
    note("normals, occlusion and flex response evaluated")

    weights = vertex_weights(vertices, blends, weight_rules())
    note("skin weights evaluated")

    weights = smooth_weights(weights, faces, len(vertices))

    effective = np.array([1.0 / max(sum(a * a for _n, a in w), 1e-9) for w in weights])
    note(f"weights diffused across junctions: effective bones per vertex "
         f"mean {effective.mean():.2f}, median {np.median(effective):.2f}")

    mesh = hm.MeshBuilder()
    mesh.begin_part("body", "skin")

    uvs = vertex_uvs(vertices, blends)

    for index in range(len(vertices)):
        slot = mesh.add_vertex(tuple(vertices[index]), tuple(normals[index]),
                               tuple(uvs[index]), weights[index], float(flex[index]))
        mesh.occlusion[slot] = float(occlusion[index])

    for a, b, c in faces:
        mesh.faces.append((int(a), int(b), int(c)))

    mesh.begin_part("eyes", "eye")

    # Eyes stay separate geometry, and correctly so: they are separate organs,
    # not skin, and blending them into the lids would weld the eyeball shut.
    for centre in hm.EYE_CENTRES:
        mesh.add_sphere(centre, hm.EYE_RADIUS, (1.0, 1.0, 1.0), [("head", 1.0)],
                        hm.EYE_RINGS, hm.EYE_SEGMENTS)

    mesh.end_part()
    note("mesh assembled")

    return mesh, field, vertices, faces


def main() -> None:
    assets = Path(__file__).resolve().parent.parent / "tests" / "assets"

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, default=assets / "models" / "humanoid.gltf")
    parser.add_argument("--resolution", type=float, default=0.0025)
    parser.add_argument("--target", type=int, default=150000)
    parser.add_argument("--no-relief", action="store_true")
    args = parser.parse_args()

    mesh, field, vertices, faces = build(args.resolution, args.target,
                                         relief=not args.no_relief)

    outward = sdf.outward_fraction(field, vertices, faces)
    if outward < 0.999:
        raise SystemExit(f"winding self-check failed: {outward:.1%} outward-facing")

    report = sdf.mesh_report(vertices, faces)
    if report["components"] != 1:
        raise SystemExit(f"body is {report['components']} components, expected 1")
    if report["boundary_edges"]:
        raise SystemExit(f"{report['boundary_edges']} open boundary edges")

    # Naive surface nets places one vertex per cell, so a cell the surface
    # passes through twice produces a non-manifold edge. It is rare -- a handful
    # in a million, and fewer as resolution rises, since a pinch that fits
    # inside one cell usually does not fit inside a smaller one -- and it is
    # harmless to both raster and ray tracing, which never ask about edge
    # neighbourhoods. It is *not* harmless to the Laplacian that Delta Mush
    # needs, so it is bounded here rather than ignored. The real fix is manifold
    # dual contouring, which emits two vertices for such a cell.
    edges = 3 * report["triangles"] // 2
    if report["nonmanifold_edges"] > max(64, edges // 10000):
        raise SystemExit(f"{report['nonmanifold_edges']} non-manifold edges of ~{edges} "
                         "-- too many to treat as isolated pinches")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    hm.export_gltf(mesh, args.output, {
        "skin": hm.MaterialMaps("../textures/skin.png", "../textures/skinNormal.png",
                                "../textures/skinOrm.png", roughness=1.0),
        "eye": hm.MaterialMaps("../textures/eye.png", None,
                               "../textures/eyeOrm.png", roughness=1.0),
    })

    # How far decimation moved the surface off the field it came from.
    #
    # Measured on the body vertices only. The eyes are separate organs sitting
    # in their sockets, so they are legitimately nowhere near the skin's zero
    # set -- and because both glTF primitives share one POSITION accessor, a
    # measurement taken over the accessor silently includes them and reports
    # ~28 mm of "error" that is really just an eyeball.
    influences = mesh.packed_influences()[1]
    blended = sum(1 for w in influences if w[1] > 0.0)

    print(f"Wrote {args.output} (+ .bin)")
    print(f"  {len(mesh.positions)} vertices, {len(mesh.faces)} triangles")
    print(f"  {outward:.1%} outward-facing, {report['nonmanifold_edges']} non-manifold edges")
    print(f"  {blended}/{len(influences)} vertices blended across more than one bone")


if __name__ == "__main__":
    main()
