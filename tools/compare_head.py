#!/usr/bin/env python3
"""Renders the head from a glTF beside the head from the field, same camera.

Built for one job: the field-built head has to be judged against the loft-built
one it replaces, at the same scale and lighting, or "looks off" cannot be turned
into a list of specific things to fix.

It polygonises the field with ReliefField switched *on*, and export_body does
not -- the asset carries forms in the field and displaces relief onto the mesh
afterwards, precisely because the field is not metric at the face. So the face
in the right-hand panel is not the face the asset ships: its features come out
roughly twice as deep. Judge silhouette, continuity and banding here; judge
features by rendering the exported .gltf.

Usage:
    python tools/compare_head.py -o out.png [--gltf tests/assets/models/humanoid.gltf]
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import body_field as bf  # noqa: E402
import preview_body as pv  # noqa: E402
import sdf  # noqa: E402


def load_gltf(path: Path):
    """Positions, normals and triangles of the first primitive."""
    gltf = json.loads(path.read_text())

    # Prefer a .bin named after this .gltf. A renamed copy still carries the
    # original URI, and if a *different* file happens to sit at that name the
    # accessors read it happily and hand back garbage indices rather than
    # failing -- which is exactly what a backup called humanoid_lofted.gltf
    # sitting beside an unrelated humanoid.bin does.
    sibling = path.with_suffix(".bin")
    source = sibling if sibling.exists() else path.parent / gltf["buffers"][0]["uri"]

    buffer = source.read_bytes()

    if len(buffer) != gltf["buffers"][0]["byteLength"]:
        raise SystemExit(f"{source.name} is {len(buffer)} bytes, "
                         f"but {path.name} expects {gltf['buffers'][0]['byteLength']}")

    def accessor(index: int) -> np.ndarray:
        entry = gltf["accessors"][index]
        view = gltf["bufferViews"][entry["bufferView"]]
        offset = view.get("byteOffset", 0) + entry.get("byteOffset", 0)

        components = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[entry["type"]]
        kind = {5126: "f", 5123: "H", 5125: "I", 5121: "B"}[entry["componentType"]]
        stride = view.get("byteStride") or components * struct.calcsize(kind)

        return np.array([struct.unpack_from("<" + kind * components, buffer, offset + i * stride)
                         for i in range(entry["count"])])

    primitive = gltf["meshes"][0]["primitives"][0]

    positions = accessor(primitive["attributes"]["POSITION"])
    normals = accessor(primitive["attributes"]["NORMAL"])
    indices = accessor(primitive["indices"]).ravel().astype(int)

    return positions, normals, indices.reshape(-1, 3)


def crop(positions, normals, faces, lo, hi):
    """Keeps only the triangles wholly inside a box, so the head can be shown
    without the shoulders filling the frame."""
    inside = np.all((positions >= lo) & (positions <= hi), axis=1)
    keep = inside[faces].all(axis=1)

    return positions, normals, faces[keep]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--gltf", type=Path,
                        default=Path("tests/assets/models/humanoid.gltf"))
    parser.add_argument("--resolution", type=float, default=0.002)
    args = parser.parse_args()

    lo = np.array([-0.14, 1.50, -0.16])
    hi = np.array([0.14, 1.86, 0.17])

    panels = []

    positions, normals, faces = load_gltf(args.gltf)
    positions, normals, faces = crop(positions, normals, faces, lo, hi)
    panels.append((f"gltf {args.gltf.name}", positions, normals,
                   np.ones(len(positions)), faces))

    field, _blends = bf.build_field(blend=True, relief=True)
    vertices, quads = sdf.surface_nets(field, lo, hi, args.resolution,
                                       band=0.0)
    faces2 = sdf.triangulate(quads)
    vertices = sdf.relax(field, sdf.project(field, vertices), faces2, iterations=2)
    normals2 = sdf.gradient(field, vertices)
    panels.append(("field", vertices, normals2,
                   pv.occlusion_of(field, vertices, normals2), faces2))

    x = np.array([1.0, 0.0, 0.0])
    y = np.array([0.0, 1.0, 0.0])
    z = np.array([0.0, 0.0, 1.0])

    centre = np.array([0.0, 1.68, 0.0])
    views = [("front", x, y, -z), ("side", z, y, x), ("three quarter",
              (x + z) / np.sqrt(2.0), y, (x - z) / np.sqrt(2.0))]

    size = 320
    columns = len(views)
    rows = len(panels)

    image = np.full((size * rows, size * columns, 3), (16, 17, 20), dtype=np.uint8)

    for row, (label, verts, norms, occl, tris) in enumerate(panels):
        print(f"  {label}: {len(tris)} triangles")
        for column, (_name, right, up, into) in enumerate(views):
            panel = pv.render(verts, norms, occl, tris, size, size,
                              right, up, into, centre, 0.34)
            image[row * size:(row + 1) * size, column * size:(column + 1) * size] = panel

    for column in range(1, columns):
        image[:, column * size] = (80, 82, 90)
    image[size] = (80, 82, 90)

    pv.write_png(args.output, size * columns, size * rows, image)
    print(f"wrote {args.output}  (top row: {panels[0][0]}, bottom row: field)")


if __name__ == "__main__":
    main()
