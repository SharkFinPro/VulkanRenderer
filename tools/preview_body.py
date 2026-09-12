#!/usr/bin/env python3
"""Renders the body field beside the plain union of the same forms.

The control is deliberately the *identical* set of authored forms combined with
a hard min. That is the surface generate_humanoid currently describes -- it
leaves its pieces as separate shells rather than even unioning them, but the
visible result at each junction is the same crease, because a crease is what an
intersection is. Anything that differs between the two panels is attributable to
the operator and to nothing else.

Usage:
    python tools/preview_body.py -o out.png [--resolution 0.005]
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

import body_field as bf  # noqa: E402
import sdf  # noqa: E402


def write_png(path: Path, width: int, height: int, pixels: np.ndarray) -> None:
    raw = bytearray()
    flat = pixels.reshape(height, width * 3)
    for row in range(height):
        raw.append(0)
        raw += flat[row].tobytes()

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return (struct.pack(">I", len(payload)) + tag + payload
                + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF))

    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", struct.pack(">2I5B", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
                     + chunk(b"IEND", b""))


def occlusion_of(field, points: np.ndarray, normals: np.ndarray) -> np.ndarray:
    """SDF ambient occlusion, gradient-corrected.

    The correction is not optional: a smooth minimum undershoots true distance
    by up to k/4 exactly in the blend region, so an uncorrected march reads
    every fillet as a cavity and draws a dark seam along precisely the junctions
    this is meant to show as continuous.
    """
    total = np.zeros(len(points))
    weight = 1.0

    for step in range(1, 6):
        distance = 0.004 * step
        sampled = sdf.metric_distance(field, points + normals * distance)
        total += weight * (distance - sampled)
        weight *= 0.65

    return np.clip(1.0 - 1.6 * total, 0.0, 1.0)


def render(vertices, normals, occlusion, faces, width, height,
           right, up, into, centre, span, tint=(1.0, 0.86, 0.76)):
    pixels = np.full((height * width, 3), (16, 17, 20), dtype=np.uint8)
    depth = np.full(height * width, 1e9)

    scale = min(width, height) / span
    light = np.array([0.45, 0.6, -0.65])
    light = light / np.linalg.norm(light)

    delta = vertices - centre
    sx = width * 0.5 + (delta @ right) * scale
    sy = height * 0.5 - (delta @ up) * scale
    sz = delta @ into

    for tri in faces:
        a, b, c = tri
        ax, ay, bx, by, cx, cy = sx[a], sy[a], sx[b], sy[b], sx[c], sy[c]

        area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
        if abs(area) < 1e-9:
            continue

        lo_x = max(0, int(min(ax, bx, cx)))
        hi_x = min(width - 1, int(max(ax, bx, cx)) + 1)
        lo_y = max(0, int(min(ay, by, cy)))
        hi_y = min(height - 1, int(max(ay, by, cy)) + 1)
        if hi_x < lo_x or hi_y < lo_y:
            continue

        xs = np.arange(lo_x, hi_x + 1) + 0.5
        ys = np.arange(lo_y, hi_y + 1) + 0.5
        px, py = np.meshgrid(xs, ys)

        w0 = ((bx - ax) * (py - ay) - (by - ay) * (px - ax)) / area
        w1 = ((px - ax) * (cy - ay) - (py - ay) * (cx - ax)) / area
        w2 = 1.0 - w0 - w1

        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        if not inside.any():
            continue

        z = sz[a] * w2 + sz[b] * w1 + sz[c] * w0

        rows = (np.arange(lo_y, hi_y + 1)[:, None] * width
                + np.arange(lo_x, hi_x + 1)[None, :])

        take = inside & (z < depth[rows])
        if not take.any():
            continue

        normal = (normals[a] * w2[..., None] + normals[b] * w1[..., None]
                  + normals[c] * w0[..., None])
        normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-12)

        ao = occlusion[a] * w2 + occlusion[b] * w1 + occlusion[c] * w0

        key = np.maximum(normal @ light, 0.0)
        fill = 0.5 + 0.5 * (normal @ up)
        shade = ao * (0.16 + 0.72 * key + 0.20 * fill)

        colour = np.clip(shade[..., None] * np.asarray(tint) * 255.0, 0, 255).astype(np.uint8)

        depth[rows[take]] = z[take]
        pixels[rows[take]] = colour[take]

    return pixels.reshape(height, width, 3)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("--resolution", type=float, default=0.005)
    parser.add_argument("--relief", action="store_true")
    parser.add_argument("--focus", default="shoulder.L",
                        help="joint the close-up panels centre on")
    parser.add_argument("--focus-span", type=float, default=0.42)
    args = parser.parse_args()

    width, height = 300, 720
    close = 300

    panels = []
    for blend in (False, True):
        field, blends = bf.build_field(blend=blend, relief=args.relief)
        lo, hi = bf.bounds(blends, pad=bf.BLEND_CEILING + 0.01)

        vertices, quads = sdf.surface_nets(field, lo, hi, args.resolution,
                                           band=0.0)
        faces = sdf.triangulate(quads)
        normals = sdf.gradient(field, vertices)
        occlusion = occlusion_of(field, vertices, normals)

        report = sdf.mesh_report(vertices, faces)
        print(f"  {'blended' if blend else 'union  '}: {report}")

        panels.append((vertices, normals, occlusion, faces))

    x = np.array([1.0, 0.0, 0.0])
    y = np.array([0.0, 1.0, 0.0])
    z = np.array([0.0, 0.0, 1.0])

    body_centre = np.array([0.0, 0.95, 0.0])
    shoulder = np.array(bf.joint(args.focus), dtype=float)

    columns = []
    for vertices, normals, occlusion, faces in panels:
        columns.append(render(vertices, normals, occlusion, faces, width, height,
                              x, y, -z, body_centre, 2.0))

    closeups = []
    for vertices, normals, occlusion, faces in panels:
        closeups.append(render(vertices, normals, occlusion, faces, close, close,
                               x, y, -z, shoulder, args.focus_span))

    total_width = width * 2 + close * 2
    image = np.full((height, total_width, 3), (16, 17, 20), dtype=np.uint8)

    image[:, 0:width] = columns[0]
    image[:, width:width * 2] = columns[1]
    top = (height - close) // 2
    image[top:top + close, width * 2:width * 2 + close] = closeups[0]
    image[top:top + close, width * 2 + close:] = closeups[1]

    for edge in (width, width * 2, width * 2 + close):
        image[:, edge] = (80, 82, 90)

    write_png(args.output, total_width, height, image)
    print(f"wrote {args.output}  (union | blended | shoulder union | shoulder blended)")


if __name__ == "__main__":
    main()
