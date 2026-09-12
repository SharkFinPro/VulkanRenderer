#!/usr/bin/env python3
"""Signed distance fields and polygonisation, with no knowledge of anatomy.

`generate_humanoid.py` builds bodies out of swept elliptical sections. Sweeping
one form is fine; the trouble has always been joining two, because a union of
two surfaces leaves a crease and there is no radius that removes it. Worse, the
junctions that remain are *branching* -- a trunk with five limbs, a palm with
five digits -- and a swept tube has two ends, so no amount of further sweeping
reaches them.

A field has no such limit. The same sections become distance functions, a smooth
minimum joins them with a fillet instead of a crease, and polygonising the whole
field at once yields a single connected manifold: there is no second surface, so
there is no seam to tune. The fillet is also where webbing comes from -- an
interdigital web is what a smooth union of radius k *is*, and it costs no
modelling.

What lives here is the machinery. What each form is, and which junction gets
which radius, stays with the anatomy in generate_humanoid.py.

Three things in here are load-bearing and were all learnt the hard way on a hand
prototype; each is commented where it appears:

  - a smooth minimum is not a distance function, so anything reading the field
    as metres has to normalise by its gradient first;
  - culling has to return the *same* field, never a cheaper approximation of it,
    or the substitution puts a step in the field which becomes a crack in the
    mesh;
  - the surface-net quad winding needs *cyclic* axis pairs, or a third of the
    surface comes out inside-out.

A fourth, which cost the skull its banding: every quantity a section is built
from has to be C1 along the piece, and that includes the *centre line*. The
radii were splined and the centre was left a polyline, so grad(t) -- and with it
the plane each ellipse stands in -- stepped by the polyline's own turn at every
station. See Piece._foot.

Known and not fixed, because it is a limit of the model rather than a slip in
it: `distance` chooses a span by nearest centre line and then reports that
span's section, so choice and value switch on different quantities. Where two
spans are equidistant and disagree -- up the inside of a bend -- the field
steps. It only reaches outside the surface where a centre line curves tighter
than its own section is wide, which on this body happens only at the crown: the
centre line's radius of curvature there is 40 mm against a 50 mm half-depth. The
result is a 0.14 mm ridge, 0.08 mm tall, on the front and back meridians of the
skull, and it is invisible at any resolution the body is exported at -- a 4 mm
grid does not have a sample inside it. Measured with tools/, not assumed.
"""

from __future__ import annotations

import math

import numpy as np

Vec3 = tuple[float, float, float]


# ---------------------------------------------------------------------------
# Operators
# ---------------------------------------------------------------------------

def smin(a, b, k):
    """Polynomial smooth minimum: min(a, b) with a fillet of radius ~k.

    Beyond k apart this is exactly min, so a blend only ever acts near an
    intersection. That locality is what lets one operator serve every junction
    on a body without the tuning of one leaking into another.

    `k` may be an array, which is what makes a *variable* radius possible -- and
    a variable radius is what separates a web from a mitten, since a fillet wide
    enough to bridge two knuckles would fuse the fingers along their whole
    length if it did not shrink away from the palm.
    """
    k = np.maximum(k, 1e-9)
    h = np.maximum(k - np.abs(a - b), 0.0) / k

    return np.minimum(a, b) - h * h * k * 0.25


def metric_distance(field, points: np.ndarray, eps: float = 4e-4) -> np.ndarray:
    """The field rescaled by its own gradient, so it reads in metres.

    A smooth minimum lowers the field by up to k/4 exactly where two pieces
    blend, so anything treating the value as a distance -- sphere tracing, the
    occlusion bake, sizing a narrow band -- reports the blend region as nearer
    than it is. Dividing by the gradient magnitude is the standard first-order
    correction, and skipping it draws a dark seam along every join: the precise
    artefact this module exists to remove, reintroduced by the measurement.
    """
    value = field(points)

    gradient = np.empty_like(points)
    for axis in range(3):
        step = np.zeros(3)
        step[axis] = eps
        gradient[:, axis] = field(points + step) - field(points - step)

    magnitude = np.linalg.norm(gradient, axis=1) / (2.0 * eps)

    return np.where(magnitude < 1e-6, value, value / np.maximum(magnitude, 1e-12))


def gradient(field, points: np.ndarray, eps: float = 4e-4) -> np.ndarray:
    """Outward unit normals, straight off the field.

    Better than anything recovered from the polygonised triangles: it describes
    the surface the field defines rather than the facets the polygoniser
    happened to place on it.
    """
    out = np.empty_like(points)
    for axis in range(3):
        step = np.zeros(3)
        step[axis] = eps
        out[:, axis] = field(points + step) - field(points - step)

    length = np.linalg.norm(out, axis=1, keepdims=True)

    return np.divide(out, length, out=np.zeros_like(out), where=length > 1e-20)


# ---------------------------------------------------------------------------
# Primitives
# ---------------------------------------------------------------------------

def _catmull(control: np.ndarray, knots: np.ndarray, t: np.ndarray) -> np.ndarray:
    """Catmull-Rom through four control values, C1 in *arc length*.

    The uniform form -- tangents of (p2 - p0)/2 in each span's own normalised
    parameter -- is C1 only if every span is the same length. They are not:
    resampling preserves the authored station spacing, which on the head varies
    from 10 mm to 7 mm, so the radius' slope with respect to height still jumped
    at every original station. That is a slope break in the surface every few
    millimetres, and while the loft hides its identical piecewise profile behind
    vertex normals averaged across each ring, a field's gradient shows it: the
    skull sides and jaw came out finely banded.

    Scaling each tangent by the actual spacing removes it. `knots` is the three
    interval lengths around this span.
    """
    p0, p1, p2, p3 = control
    d0, d1, d2 = knots

    m1 = (p2 - p0) / max(d0 + d1, 1e-9) * d1
    m2 = (p3 - p1) / max(d1 + d2, 1e-9) * d1

    t2 = t * t
    t3 = t2 * t

    return ((2.0 * t3 - 3.0 * t2 + 1.0) * p1
            + (t3 - 2.0 * t2 + t) * m1
            + (-2.0 * t3 + 3.0 * t2) * p2
            + (t3 - t2) * m2)


def _hermite_poly(control: np.ndarray, knots: np.ndarray) -> np.ndarray:
    """`_catmull` rewritten as plain polynomial coefficients, a + bt + ct^2 + dt^3.

    Identical curve. The coefficients do not depend on t, so the Newton
    iteration in `Piece.distance` can read the curve and its first two
    derivatives off the same four numbers instead of rebuilding the tangents at
    every step.
    """
    p0, p1, p2, p3 = control
    d0, d1, d2 = knots

    m1 = (p2 - p0) / max(d0 + d1, 1e-9) * d1
    m2 = (p3 - p1) / max(d1 + d2, 1e-9) * d1

    return np.array([p1,
                     m1,
                     -3.0 * p1 - 2.0 * m1 + 3.0 * p2 - m2,
                     2.0 * p1 + m1 - 2.0 * p2 + m2])


def _normalise(v: np.ndarray) -> np.ndarray:
    length = float(np.linalg.norm(v))

    return np.array([0.0, 1.0, 0.0]) if length < 1e-9 else v / length


def _basis_for(axis: np.ndarray, reference: Vec3 | None) -> tuple[np.ndarray, np.ndarray]:
    """Two unit vectors u, v with u x v == axis, right-handed.

    This must reproduce generate_humanoid.basis_for *exactly*, degenerate cases
    included: the roll it picks decides which of a station's two half-extents is
    width and which is thickness, so a frame that differs by so much as the
    default reference gives a differently-oriented ellipse at every station. It
    is duplicated rather than imported only to keep this module free of any
    dependency on the anatomy that uses it.
    """
    if reference is None:
        reference = (0.0, 0.0, 1.0) if abs(axis[1]) > 0.99 else (0.0, 1.0, 0.0)

    u = _normalise(np.cross(np.asarray(reference, dtype=float), axis))
    v = _normalise(np.cross(axis, u))

    return u, v


class Piece:
    """A swept elliptical section along a polyline, as a distance field.

    The zero set is the surface `add_swept` would have lofted from the same
    stations. What changes is that a field can be blended and a mesh cannot.
    """

    def __init__(self, name: str, stations: list[tuple[Vec3, float, float]],
                 reference: Vec3 | None = None, span_blend: float = 0.0,
                 shape=None, max_swell: float = 0.0,
                 cap_rise: tuple[float, float] = (0.9, 0.9),
                 frame: tuple[Vec3, Vec3] | None = None) -> None:
        self.name = name
        self.span_blend = span_blend

        # One (u, v) basis for the whole piece, instead of one per span.
        #
        # `basis_for` derives the basis from each span's own direction, so where
        # a centre line wanders the ellipse rotates slightly from span to span.
        # On a circular section that is invisible -- a circle does not care how
        # it is rolled -- but a head is 80 mm wide and 86 mm deep, and that
        # rotation puts a crease at every span boundary. It shows as fine
        # banding, and it is identifiable because the normal-to-normal turn per
        # *millimetre* rises as the grid gets finer (2.59, 3.31, 4.80 at 3, 2
        # and 1.2 mm): a crease contributes a fixed angle however short the edge
        # across it, while real curvature would hold steady.
        #
        # Lofts define their half-extents against world X and Z, so that is the
        # frame they must be measured in.
        self.frame = None if frame is None else (
            _normalise(np.asarray(frame[0], dtype=float)),
            _normalise(np.asarray(frame[1], dtype=float)))

        # NOTE: sections are perpendicular to the local centre line, not to a
        # fixed axis. Ringing them horizontally, as add_loft literally does, was
        # tried and is badly wrong *for a field*: the radial term then measures
        # horizontal distance to the section rather than perpendicular distance
        # to the surface, and wherever the profile tapers -- the crown, the jaw
        # -- those are not the same thing. Measured on a wavy centre line it
        # took the mesh's normal-to-normal variation from 1.09 to 10.39 degrees
        # per edge, and on the real head from 4.43 to 17.88.

        # How far each end's dome rises, as a fraction of the end section's
        # smaller half-extent -- the same quantity add_loft's `_cap_ring` and
        # add_swept's `_cap_swept` take. A capsule's own end is a hemisphere,
        # which is a rise of 1.0, and using that on a head adds most of a
        # section radius of extra skull: the authored crown rises only 0.21 of
        # it, so the difference came out as a pointed egg about 24 mm too tall.
        self.cap_rise = cap_rise

        # Direction-dependent swelling, given (centre points, outward unit
        # directions) and returning a fraction of the section radius. A muscle
        # is not a uniform thickening -- that is the single thing that makes a
        # tapered sweep read as a pipe -- so a biceps has to push forward and a
        # calf backward, and neither is expressible as an ellipse.
        self.shape = shape

        starts, axes, units, us, vs = [], [], [], [], []
        half_a, half_b = [], []

        for index in range(len(stations) - 1):
            a, a_u, a_v = stations[index]
            b, b_u, b_v = stations[index + 1]

            axis = np.asarray(b, dtype=float) - np.asarray(a, dtype=float)
            length = np.linalg.norm(axis)
            if length < 1e-7:
                continue

            unit = axis / length
            u, v = self.frame if self.frame is not None else _basis_for(unit, reference)

            starts.append(a)
            axes.append(axis)
            units.append(unit)
            us.append(u)
            vs.append(v)
            half_a.append((a_u, a_v))
            half_b.append((b_u, b_v))

        self.start = np.asarray(starts, dtype=float)          # (S, 3)
        self.axis = np.asarray(axes, dtype=float)
        self.unit = np.asarray(units, dtype=float)
        self.u = np.asarray(us, dtype=float)
        self.v = np.asarray(vs, dtype=float)
        self.half_a = np.asarray(half_a, dtype=float)         # (S, 2)
        self.half_b = np.asarray(half_b, dtype=float)
        self.axis_sq = np.einsum("ij,ij->i", self.axis, self.axis)

        # Four control radii per span for the C1 section above: the station
        # before, the span's own two, and the one after.
        count = len(self.half_a)
        before = np.clip(np.arange(count) - 1, 0, count - 1)
        after = np.clip(np.arange(count) + 1, 0, count - 1)

        self.control_u = np.stack([self.half_a[before, 0], self.half_a[:, 0],
                                   self.half_b[:, 0], self.half_b[after, 0]], axis=1)
        self.control_v = np.stack([self.half_a[before, 1], self.half_a[:, 1],
                                   self.half_b[:, 1], self.half_b[after, 1]], axis=1)

        # The three interval lengths around each span, so the spline can be C1
        # in arc length rather than in each span's own normalised parameter.
        lengths = np.sqrt(self.axis_sq)
        self.knots = np.stack([lengths[before], lengths, lengths[after]], axis=1)

        # The centre line gets the same spline the radii get, for the same
        # reason and by the same construction.
        #
        # Leaving it a polyline was the whole of the banding. The radial term
        # reads a point's height along the span from `t`, and `t` is the foot
        # parameter on the centre line, so grad(t) points along that line: a
        # polyline's tangent is piecewise *constant*, so grad(t) -- and with it
        # the plane each ellipse is erected in -- jumps by the polyline's own
        # turn at every station. Measured on the crown meridian the surface
        # normal steps by
        #
        #     turn * |dhalf/ds| / sqrt(1 + (dhalf/ds)^2)
        #
        # at every span boundary, matching prediction to within 3% over 21
        # consecutive boundaries. The taper is the amplifier: on the upper skull
        # dhalf/ds is 0.02 and the factor kills the step, at the crown it
        # reaches 2.0 and the factor is 0.90, so essentially the entire turn of
        # the centre line arrives in the normal. That is why the top 13 mm band
        # and the jaw band and nothing in between.
        #
        # Splining the centre makes its tangent continuous, so grad(t) is
        # continuous and the steps go away. The curve still passes through every
        # authored station -- Catmull-Rom interpolates -- so no silhouette moves.
        ends = self.start + self.axis
        control_c = np.stack([self.start[before], self.start,
                              ends, ends[after]], axis=1)      # (S, 4, 3)

        # The outermost control point is reflected, not repeated.
        #
        # Repeating it -- which is what clipping the index does -- does not make
        # the curve "run straight out there", it halves the end tangent: with
        # p0 = p1 the Catmull-Rom tangent (p2 - p0)/2 is half the chord's. On
        # the crown that flattened the profile from -1.93 to -0.97 over the last
        # 0.4 mm span, turning the normal 19 degrees in that distance for no
        # authored reason, and it left the field disagreeing with the loft,
        # which draws its last span straight. Reflecting p0 to p1 - (p2 - p1)
        # gives the tangent the chord actually has.
        if count:
            self.control_u[0, 0] = 2.0 * self.half_a[0, 0] - self.half_b[0, 0]
            self.control_v[0, 0] = 2.0 * self.half_a[0, 1] - self.half_b[0, 1]
            self.control_u[-1, 3] = 2.0 * self.half_b[-1, 0] - self.half_a[-1, 0]
            self.control_v[-1, 3] = 2.0 * self.half_b[-1, 1] - self.half_a[-1, 1]

            control_c[0, 0] = self.start[0] - self.axis[0]
            control_c[-1, 3] = ends[-1] + self.axis[-1]

        self.centre_poly = np.array([_hermite_poly(control_c[s], self.knots[s])
                                     for s in range(count)])   # (S, 4, 3)

        # How far a span's curve ever gets from its own chord, and which spans
        # bend at all. A digit, a toe, an ear and every straight run of a limb
        # are authored on colinear stations, where the spline *is* the chord and
        # the refinement in _foot cannot move anything; skipping those keeps the
        # extra cost on the few hundred spans that bend.
        #
        # `sway` is load-bearing beyond bookkeeping: distance to a curve and
        # distance to its chord cannot differ by more than the two are apart, so
        # this is what lets `distance` bound which spans could possibly own a
        # point from the chords alone. Sampled at 33 points a span and doubled,
        # against a quantity that is smooth and single-humped over a span.
        probe = np.linspace(0.0, 1.0, 33)
        curve = np.einsum("sdi,td->sti", self.centre_poly,
                          np.stack([probe ** power for power in range(4)], axis=1))
        chord = self.start[:, None, :] + probe[None, :, None] * self.axis[:, None, :]

        apart = np.linalg.norm(curve - chord, axis=2)      # (S, 33)

        self.curved = apart.max(axis=1) > 1e-9
        self.sway = 2.0 * float(apart.max()) if count else 0.0

        # The single normalised-radius-to-metres factor; see Piece.distance.
        self.scale = float(min(self.half_a.min(), self.half_b.min()))

        # ------------------------------------------------------------------
        # The end domes, sized to leave the profile at the slope it arrives
        # with.
        #
        # _cap_ring in generate_humanoid already fought this and says so: "A
        # plain quarter ellipse leaves the ring travelling straight up, though,
        # while the loft arrives at it already narrowing fast -- so the crown
        # carried a hard crease right around it." Unioning a plain ellipsoid
        # here put that crease straight back, because an ellipsoid's equator is
        # vertical by construction whatever its radii. Measured on the crown it
        # is 58.8 degrees -- by a wide margin the largest defect on the head,
        # sixty times the banding, and the shelf visible right round the skull.
        #
        # An ellipsoid can be given any base slope by sliding its equator below
        # the end plane and keeping only what is above. Writing `lean` for the
        # loft's own quantity -- the base slope in units of half per rise -- and
        # `s` for that offset in units of the axial radius,
        #
        #     s = -lean / (1 + lean)      C = rise / (1 - s)
        #     A = half / sqrt(1 - s^2)
        #
        # puts the dome through the end section, tangent to the arriving
        # profile, with its pole still exactly `rise` beyond. lean = 0 gives
        # s = 0, C = rise, A = half: the plain ellipsoid back, unchanged.
        #
        # One lean serves both axes, from their mean. A single ellipsoid cannot
        # hold two: sliding the equator changes the base slope by the same
        # factor in u and v whatever A is. It costs nothing where it matters --
        # the crown arrives at -0.405 and -0.400, a fingertip at -0.343 and
        # -0.343 -- and the ends whose two axes really do differ (an ear at
        # -0.099 and -0.346, the torso's underside, a palm at the wrist) are all
        # buried inside a junction fillet.
        #
        # The lean is then backed off until the half of the ellipsoid that lands
        # *inside* the chain actually fits there, because the union has no mask
        # and anything of it that reaches past the profile becomes surface. It
        # is not a small effect at the limit: 1/(1 - s) runs away as the lean
        # approaches -0.5, and the torso's underside -- arriving at -0.702
        # against a 85 mm rise -- asked for an ellipsoid 209 mm across and
        # 470 mm tall, whose equator sat 385 mm up inside a chest 70 mm wide.
        # It inflated the whole torso and put 15,000 extra vertices in the
        # export before this check existed.
        self.cap_radii = np.zeros((2, 3))
        self.cap_shift = np.zeros(2)

        for end in (0, 1):
            index = 0 if end == 0 else count - 1
            half = self.half_a[0] if end == 0 else self.half_b[-1]
            rise = max(cap_rise[end] * float(min(half)), 1e-4)

            # Outward slope of the profile at the end, off the same spline the
            # surface follows, so the dome is tangent to what is actually there
            # rather than to the station table.
            t = float(end)
            poly = np.array([_hermite_poly(self.control_u[index], self.knots[index]),
                             _hermite_poly(self.control_v[index], self.knots[index])])
            slope = poly[:, 1] + t * (2.0 * poly[:, 2] + 3.0 * t * poly[:, 3])
            slope = slope * (1.0 if end else -1.0) / max(lengths[index], 1e-12)

            # The mean of the two axes, not the shallower of them. Taking the
            # shallower never over-leans either axis and sounds safer, and it
            # measures worse nearly everywhere it differs: an ear went 28.3 to
            # 30.8 degrees, a palm 17.7 to 19.4, the front of a foot 6.1 to 8.7.
            # Splitting the error between the two axes beats being exact on one
            # and wrong on the other by twice as much.
            lean = float(np.mean(slope * rise / np.maximum(half, 1e-9)))
            lean = min(0.9, max(-0.49, lean))

            depth, profile = self._profile_inward(end)

            def reach(value: float):
                """(u, v) radius of the dome at each sampled depth."""
                s = -value / (1.0 + value)
                axial = rise / (1.0 - s)
                radii = half / np.sqrt(max(1.0 - s * s, 1e-9))

                # Past the far pole the ellipsoid has ended, and clipping w to
                # the unit interval gives it a radius of zero there.
                w = np.clip((axial * s - depth) / axial, -1.0, 1.0)

                return np.sqrt(1.0 - w * w)[:, None] * radii[None, :], radii, axial, s

            # Measured against what a plain ellipsoid already does, not against
            # the profile alone. On a form that swells inward from its own end
            # -- an ear, the heel of a palm -- even the unleant dome pushes
            # through the chain a little, and refusing to lean cannot fix that
            # because the lean is not what causes it. The test that belongs here
            # is only that leaning must not make the protrusion worse.
            allowed = np.maximum(profile, reach(0.0)[0])

            for _ in range(40):
                shape, radii, axial, s = reach(lean)

                if lean >= 0.0 or np.all(shape <= allowed + 1e-9):
                    break

                lean *= 0.8

            self.cap_radii[end] = (radii[0], radii[1], axial)
            self.cap_shift[end] = axial * s

        # Inflated by the most a muscle can swell the section, or the bound in
        # lower_bound stops bounding and the cull starts removing real surface.
        # A leaning dome is wider at its equator than the section it caps, so it
        # has its own claim on this.
        widest = max(float(max(self.half_a.max(), self.half_b.max())) * (1.0 + max_swell),
                     float(self.cap_radii[:, :2].max()))
        centres = np.vstack([self.start, np.asarray(stations[-1][0], dtype=float),
                             curve.reshape(-1, 3)])

        # The box has to hold the *curve*, not just the stations it passes
        # through: a spline through them bows outside their hull, and
        # lower_bound is only a bound if the box it measures from contains
        # everything a point can be near. `sway` already measures exactly that
        # departure, and on the whole body it is under a hundredth of a
        # millimetre against a `widest` of centimetres -- but a bound that is
        # nearly sound is not a bound, and assert_cull_is_exact is what would
        # report it, days later, as a crack.
        pad = self.sway

        self.widest = widest
        self.core_lo = centres.min(axis=0) - pad
        self.core_hi = centres.max(axis=0) + pad
        self.lo = self.core_lo - widest
        self.hi = self.core_hi + widest

        # How far this field falls short of true distance. Squashing an ellipse
        # to a circle of its smaller half-extent keeps the zero set exact but
        # compresses everything outside it by this ratio -- on a palm 41 mm wide
        # and 15 mm thick, to about a third of a metre per metre.
        smaller = np.minimum(self.half_a, self.half_b).min(axis=1)
        larger = np.maximum(self.half_a, self.half_b).max(axis=1)
        # The end domes are flatter than any section -- a crown rises only a
        # fifth of its own radius -- so they under-report distance by more than
        # the sections do. The bound has to cover them as well, or the cull
        # starts skipping pieces whose dome would have won the minimum.
        #
        # Measured on the dome as built rather than from cap_rise. Leaning one
        # out usually makes it rounder than cap_rise suggests, which would leave
        # this needlessly slack, but an end whose profile *widens* into its cap
        # -- a hip, at +0.06 -- tips the other way, and there the old expression
        # was not a bound at all.
        dome = self.cap_radii[:, 2] / np.maximum(self.cap_radii[:, :2].max(axis=1), 1e-12)

        self.squash = float(min(np.min(smaller / larger), float(dome.min()), 1.0))

    def _profile_inward(self, end: int, samples: int = 96):
        """(depth, half extents) walking in from one end along the chain.

        Build-time only, and only so a cap can check that it fits inside the
        form it is closing. Depth is measured in chord length, which is what
        `knots` calls arc length everywhere else here.
        """
        lengths = np.sqrt(self.axis_sq)
        edges = np.concatenate([[0.0], np.cumsum(lengths)])
        total = float(edges[-1])

        depth = np.linspace(0.0, total, samples)
        along = depth if end == 0 else total - depth

        span = np.clip(np.searchsorted(edges, along, side="right") - 1,
                       0, len(lengths) - 1)

        profile = np.empty((samples, 2))
        for i, s in enumerate(span):
            t = np.array([(along[i] - edges[s]) / max(lengths[s], 1e-12)])
            profile[i] = (_catmull(self.control_u[s], self.knots[s], t)[0],
                          _catmull(self.control_v[s], self.knots[s], t)[0])

        return depth, profile

    def _foot(self, s: int, points: np.ndarray, t: np.ndarray) -> np.ndarray:
        """Offset from span `s`'s splined centre line to each point.

        This is the whole of the crease fix. `t` has to be the parameter where
        (p - c(t)) . c'(t) vanishes on the *curve*, because grad(t) then follows
        c', which is continuous across a span boundary; taken on the chord it
        follows the chord, which is not, and the surface normal picks up the
        polyline's turn as a step. `t` arrives here as the chord's own
        projection, which is a good starting guess -- the curve leaves its chord
        by microns over a span -- so three Gauss-Newton steps land it.

        The curvature term in the derivative is deliberately clamped rather than
        used raw. For a point out at the far side of the bounding box,
        (p - c) . c'' can exceed |c'|^2 and flip the step's sign, and an
        iteration that wandered there would put a step in the field far from any
        surface -- which worst_slope would catch and nothing else would.
        Clamping only rescales the step; the fixed point is unchanged.
        """
        a, b, c, d = self.centre_poly[s]

        for _ in range(3):
            u = t[:, None]
            centre = a + u * (b + u * (c + u * d))
            tangent = b + u * (2.0 * c + u * (3.0 * d))
            bend = 2.0 * c + u * (6.0 * d)

            offset = points - centre
            speed = np.maximum(np.einsum("ij,ij->i", tangent, tangent), 1e-18)

            slope = np.einsum("ij,ij->i", offset, tangent)
            curvature = np.einsum("ij,ij->i", offset, bend) - speed

            t = np.clip(t - slope / np.clip(curvature, -2.0 * speed, -0.5 * speed),
                        0.0, 1.0)

        u = t[:, None]

        return points - (a + u * (b + u * (c + u * d)))

    def distance(self, points: np.ndarray) -> np.ndarray:
        """Signed distance to this piece, negative inside. Points is (N, 3)."""
        spans = len(self.start)

        # Which span describes a point is decided by *which centre line it is
        # nearest*, and only that span's section contributes the distance.
        #
        # Two earlier attempts got this wrong in instructive ways. Treating a
        # span as a solid with flat caps and taking the union caps the reported
        # interior distance at the span's own half-length -- and these spans are
        # ~2 mm after resampling, so the field peaked at -0.36 mm deep inside
        # the skull, and relief carving a few millimetres flipped its sign and
        # hung surfaces in mid-skull. Selecting on "the projection lands within
        # this span" instead leaves a wedge at every bend of the polyline that
        # belongs to no span at all, and those points fell through to the
        # chain's ends.
        #
        # Nearest-centre-line has neither hole: every point is nearest to
        # exactly one segment, joints and ends included.
        #
        # Chosen on the refined foot and evaluated afterwards, in three passes,
        # because everything below the choice -- the Catmull-Rom radii, the
        # muscle swell -- is more expensive than the choice and is used for one
        # span in a hundred and twenty. Done in a single loop it is all computed
        # for every span and then thrown away.
        #
        # Selecting on the *chord* foot instead, which is nearly free and looks
        # like it should be indistinguishable, is not: the choice and the value
        # would then switch on different quantities, and where two spans meet at
        # a bend they report different sections at the same point. Measured, it
        # moved the surface by up to 3.0 mm on a clavicle and 0.6 mm on the
        # head, along the seam that runs up the inside of every bend.
        #
        # So the chord is used only to *bound* the search. A refined foot lies
        # on the curve, and the curve is nowhere more than `sway` from its own
        # chord, so distances to the two differ by at most that: a span whose
        # chord is more than 2 * sway worse than the best chord cannot own the
        # point, whatever refinement does. `sway` is microns, so this leaves one
        # candidate almost everywhere and two along a seam.
        chord = []
        best_chord = None

        for s in range(spans):
            pa = points - self.start[s]
            projected = pa @ self.axis[s]

            t = np.clip(projected / self.axis_sq[s], 0.0, 1.0)

            # |pa - t * axis|^2, without building the (N, 3) difference. Floored
            # at zero: the three terms cancel to nearly nothing for a point
            # sitting on the centre line, and cancellation there lands a few
            # ulps below it, which the square root two lines down turns into a
            # nan and a bound that admits no spans at all.
            gap = np.maximum(np.einsum("ij,ij->i", pa, pa) - 2.0 * t * projected
                             + t * t * self.axis_sq[s], 0.0)

            chord.append((t, gap))
            best_chord = gap if best_chord is None else np.minimum(best_chord, gap)

        # The bound, squared: (sqrt(best) + 2 * sway)^2.
        limit = (best_chord + 4.0 * self.sway * np.sqrt(best_chord)
                 + 4.0 * self.sway * self.sway)

        owner = np.zeros(len(points), dtype=np.int32)
        best_gap = np.full(len(points), np.inf)

        for s in range(spans):
            t, gap = chord[s]

            if not self.curved[s]:
                closer = gap < best_gap
                best_gap = np.where(closer, gap, best_gap)
                owner[closer] = s
                continue

            near = np.flatnonzero(gap <= limit)
            if not len(near):
                continue

            refined = self._foot(s, points[near], t[near])
            gap = np.einsum("ij,ij->i", refined, refined)

            closer = gap < best_gap[near]
            hit = near[closer]

            best_gap[hit] = gap[closer]
            owner[hit] = s

        # Sorted rather than masked, so each span's points are one contiguous
        # slice and the last pass never touches the other N - k of them.
        order = np.argsort(owner, kind="stable")
        edges = np.searchsorted(owner[order], np.arange(spans + 1))

        best = np.empty(len(points))

        for s in range(spans):
            take = order[edges[s]:edges[s + 1]]
            if not len(take):
                continue

            mine = points[take]
            pa = mine - self.start[s]

            t = np.clip(pa @ self.axis[s] / self.axis_sq[s], 0.0, 1.0)

            if self.curved[s]:
                q = self._foot(s, mine, t)
            else:
                q = pa - np.outer(t, self.axis[s])

            # Catmull-Rom through the neighbouring stations, not a straight lerp
            # between this span's own two.
            #
            # A lerp keeps the radius continuous but only C0: its slope jumps at
            # every station. After resampling the stations sit ~2 mm apart, so
            # the surface picked up a slope break every 2 mm, and the broad,
            # gently curved areas -- the crown of the skull, the underside of
            # the jaw -- came out finely banded at exactly that spacing.
            # Smoothing the mesh afterwards does not touch it, because the kink
            # is in the field and the vertices get projected straight back onto it.
            half_u = _catmull(self.control_u[s], self.knots[s], t)
            half_v = _catmull(self.control_v[s], self.knots[s], t)

            # Offset from the centre line, in the section's own frame.
            q_u = q @ self.u[s]
            q_v = q @ self.v[s]

            if self.shape is not None:
                # The outward direction at this point, which is what a muscle's
                # facing is measured against. add_swept asks its shape callback
                # about the *station centre* rather than the surface point, so
                # the swell follows the bone; the closest point on the centre
                # line is the same thing here, and `q` is the offset from it.
                centre = mine - q
                radius = np.linalg.norm(q, axis=1, keepdims=True)
                outward = np.divide(q, radius, out=np.zeros_like(q), where=radius > 1e-12)

                swollen = 1.0 + np.asarray(self.shape(centre, outward), dtype=float)
                half_u = half_u * swollen
                half_v = half_v * swollen

            # One constant for the whole piece.
            #
            # This factor only converts a normalised radius into metres: the
            # zero set is wherever the normalised radius is 1, whatever it is
            # scaled by. But it must not *vary*, and getting that wrong twice
            # produced two different artefacts. Letting it track the local
            # section makes it multiply the large (rho - 1) term far from the
            # piece and carry its own gradient, which took the field's slope to
            # 7 hundreds of millimetres away. Making it constant per *span*
            # instead makes the field's scale jump at every span boundary -- a
            # crease per station, and with stations 2 mm apart after resampling,
            # a finely banded skull.
            smaller = self.scale

            # The section interpolated between the two stations, which is the
            # surface of revolution the loft rings out -- *not* a capsule.
            #
            # A capsule with a lerped radius carries a sphere at every station,
            # and where a profile narrows quickly those spheres swallow the
            # sections above them. On the skull the parietal eminence -- 81 mm
            # at y=1.722, the widest point on the head -- still measured 64 mm
            # up at the crown, where the authored profile has come down to
            # 34 mm. That one error produced all three of the head's faults at
            # once: a boxy cranium, no chin, and a crown no amount of cap tuning
            # could rescue.
            # Sideways to the section, scaled into metres.
            #
            # Measuring perpendicular to the *slanted* profile instead is more
            # obviously correct -- on a steep taper the two differ by a factor
            # of two, and the gradient directions differ too -- and it was tried
            # and made the crown markedly worse (11.78 degrees per edge against
            # 6.32). Whatever is creasing the steeply tapering region, it is not
            # this; see the note in the module docstring.
            # Plain assignment between spans of one piece, never a smin.
            #
            # Consecutive frusta share their section exactly, so their union is
            # already continuous and needs no fillet. Blending them anyway
            # subtracts up to k/4 wherever two spans overlap -- which is at every
            # station -- and that put a raised ring on the surface at each one:
            # the whole skull came out terraced in concentric bands. `smin`
            # belongs between *pieces*, where there is a real crease to remove.
            best[take] = (np.hypot(q_u / half_u, q_v / half_v) - 1.0) * smaller

        return self._close_ends(points, best)

    def _close_ends(self, points: np.ndarray, best: np.ndarray) -> np.ndarray:
        """Cuts the chain off at its own end planes and puts the authored dome on.

        A chain of capsules carries a sphere at *every* station, not just the
        last, and where the profile narrows toward a tip those interior spheres
        reach past the end of the chain. On the head that was worth 40 mm: the
        crown landed at 1.834, which is exactly the 1.776 station plus its own
        58 mm radius -- a station four below the top, bulging straight through
        it and turning the skull into a pointed egg.

        Done as two exact set operations rather than by blending fields. An
        intersection with the half-space below the end plane removes the
        escaping spheres and leaves a flat cap; a union with an ellipsoid of the
        end section's half-extents, `cap_rise` tall, replaces that flat cap with
        the dome `_cap_ring` and `_cap_swept` author. Both operations are max
        and min of continuous fields, so the result stays continuous.

        The first attempt faded between the chain and the dome over a band, and
        that band had to be wide to keep the slope down -- 2x the section radius,
        which at the head is 66 mm. It pulled the entire upper skull and the
        whole jaw in toward the end section's width: the crown came out as a
        spout, the cranium as flat facets, and the chin disappeared entirely.
        A blend between two fields is not a shape operation, and it showed.
        """
        for end, (index, direction) in enumerate(((0, -1.0), (len(self.start) - 1, 1.0))):
            base = self.start[index] if end == 0 else self.start[index] + self.axis[index]
            axis = self.unit[index] * direction

            offset = points - base
            beyond = offset @ axis

            # Intersect: nothing of this piece may sit past its own end plane.
            best = np.maximum(best, beyond)

            # Union: the dome that belongs there, sized in __init__ to leave the
            # end section at the slope the profile arrives with. Its equator
            # sits `cap_shift` *below* the end plane, and everything below there
            # lies inside the section it caps, so the union still needs no
            # masking.
            radii = self.cap_radii[end]

            local = np.stack([offset @ self.u[index],
                              offset @ self.v[index],
                              beyond + self.cap_shift[end]], axis=1)

            # (k0 - 1) * min(radii) is the obvious ellipsoid distance and is
            # badly wrong away from the surface: at the crown the axial radius
            # is a fifth of the radial one, so it under-reported by five times
            # and the union dragged the whole field down with it -- the cull
            # stopped being exact and the slope reached 64. Scaling by the
            # gradient instead keeps it close to metric at any distance.
            k0 = np.linalg.norm(local / radii, axis=1)
            k1 = np.linalg.norm(local / (radii * radii), axis=1)

            dome = np.where(k1 > 1e-12, k0 * (k0 - 1.0) / np.maximum(k1, 1e-12),
                            -float(radii.min()))

            best = np.minimum(best, dome)

        return best

    def parametrise(self, points: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        """Where each point sits on this piece: along it, around it, and how far
        around a full turn is.

        This is the parametrisation `add_swept` textured with, recovered for a
        surface that no longer has rings. It matters because the detail map is a
        *tiling* texture rather than an unwrap: projected on a world plane it
        repeats every 167 mm of world space and stripes every surface running
        parallel to that plane, which on an arm is most of the arm.
        """
        best = None
        along = np.zeros(len(points))
        around = np.zeros(len(points))
        girth = np.zeros(len(points))

        spans = len(self.start)

        for s in range(spans):
            pa = points - self.start[s]
            t = np.clip(pa @ self.axis[s] / self.axis_sq[s], 0.0, 1.0)
            q = pa - np.outer(t, self.axis[s])
            distance = np.linalg.norm(q, axis=1)

            half_u = self.half_a[s, 0] + (self.half_b[s, 0] - self.half_a[s, 0]) * t
            half_v = self.half_a[s, 1] + (self.half_b[s, 1] - self.half_a[s, 1]) * t

            # Angle in the section's own frame, so the seam follows the sweep
            # rather than a world axis.
            angle = np.arctan2(q @ self.v[s], q @ self.u[s]) / (2.0 * np.pi)

            take = distance < best if best is not None else np.ones(len(points), bool)

            along = np.where(take, (s + t) / spans, along)
            around = np.where(take, angle, around)
            girth = np.where(take, np.pi * (half_u + half_v), girth)
            best = distance if best is None else np.where(take, distance, best)

        return along, around, girth

    def lower_bound(self, points: np.ndarray) -> np.ndarray:
        """A value this piece's field provably never falls below.

        Each span contributes sqrt(radial^2 + axial^2) - half, and the squash
        only shrinks `radial`, so the contribution is at least
        squash * |p - centreline| - half. Bounding the centre line by its own
        box and `half` by the widest section gives this.

        The `- widest` term is the one an earlier attempt dropped, and dropping
        it turns a lower bound into something that can *exceed* the true value
        by a factor of two. That is not a slow cull, it is a different field:
        substituted past a threshold it steps the value, and a step survives
        into the mesh as a crack and into the occlusion as a dark seam.
        `assert_cull_is_exact` exists because this is too easy to get wrong.
        """
        gap = np.maximum(self.core_lo - points, points - self.core_hi)
        outside = np.linalg.norm(np.maximum(gap, 0.0), axis=1)

        return self.squash * outside - self.widest - 0.25 * self.span_blend


class Membrane:
    """A thin ruled sheet spanning two polylines.

    A smooth minimum fillets forms that already touch; it cannot bridge a gap.
    Measured on the hand prototype, the thumb and index knuckles are 62 mm apart
    and the blend put at most 0.32 mm of tissue between them, leaving the first
    web space open past 12 mm -- while a radius wide enough to close it inflated
    the thumb base into a blob instead. A thenar web is a sheet of tissue, not a
    fillet, and so is an axilla and so is the skin between neck and shoulder.

    So: take the nearest point on each curve, and measure to the segment joining
    them. `taper` fades the sheet out along its own span, which is what keeps a
    web from becoming a paddle.
    """

    def __init__(self, name: str, first: list[Vec3], second: list[Vec3],
                 thickness: float, taper: tuple[float, float] = (0.0, 1.0)) -> None:
        self.name = name
        self.first = np.asarray(first, dtype=float)
        self.second = np.asarray(second, dtype=float)
        self.thickness = thickness
        self.taper = taper

        points = np.vstack([self.first, self.second])
        self.core_lo = points.min(axis=0)
        self.core_hi = points.max(axis=0)
        self.widest = thickness
        self.squash = 1.0
        self.lo = self.core_lo - thickness
        self.hi = self.core_hi + thickness

    @staticmethod
    def _closest(curve: np.ndarray, points: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        """Nearest point on a polyline, and how far along it that lands, 0 to 1."""
        segments = len(curve) - 1

        best = None
        best_d = None
        best_t = None

        for i in range(segments):
            a, b = curve[i], curve[i + 1]
            ab = b - a
            denom = float(ab @ ab)
            t = np.clip((points - a) @ ab / max(denom, 1e-12), 0.0, 1.0)
            on = a + np.outer(t, ab)
            d = np.linalg.norm(points - on, axis=1)
            along = (i + t) / segments

            if best is None:
                best, best_d, best_t = on, d, along
            else:
                take = d < best_d
                best = np.where(take[:, None], on, best)
                best_t = np.where(take, along, best_t)
                best_d = np.where(take, d, best_d)

        return best, best_t

    def distance(self, points: np.ndarray) -> np.ndarray:
        a, along_a = self._closest(self.first, points)
        b, along_b = self._closest(self.second, points)

        ab = b - a
        denom = np.einsum("ij,ij->i", ab, ab)
        t = np.clip(np.einsum("ij,ij->i", points - a, ab) / np.maximum(denom, 1e-12), 0.0, 1.0)

        on = a + ab * t[:, None]
        d = np.linalg.norm(points - on, axis=1)

        # Fade on how far along *the two curves* the sheet has reached, not on
        # how far across it. Across is the wrong axis: a web is roughly as thick
        # in the middle as at either edge, and what actually ends it is running
        # out of proximal phalanx. Fading across instead produces a sheet welded
        # to one digit and tapering to nothing at the other.
        low, high = self.taper
        reach = np.maximum(along_a, along_b)
        fade = np.clip((high - reach) / max(high - low, 1e-6), 0.0, 1.0)

        # Squared so the free edge leaves at a tangent rather than a corner.
        return d - self.thickness * fade * fade

    def parametrise(self, points: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        """Along the two curves, across between them, and a nominal girth.

        A sheet has no section to go around, so `around` is the fraction across
        it instead. Same shape of answer as Piece.parametrise so the texturing
        code needs no special case; the girth is the span it bridges, which
        keeps texel density in the web close to the digits either side of it.
        """
        a, along_a = self._closest(self.first, points)
        b, along_b = self._closest(self.second, points)

        ab = b - a
        denom = np.einsum("ij,ij->i", ab, ab)
        across = np.clip(np.einsum("ij,ij->i", points - a, ab) / np.maximum(denom, 1e-12), 0.0, 1.0)

        return (along_a + along_b) * 0.5, across, np.sqrt(denom)

    def lower_bound(self, points: np.ndarray) -> np.ndarray:
        gap = np.maximum(self.core_lo - points, points - self.core_hi)
        outside = np.linalg.norm(np.maximum(gap, 0.0), axis=1)

        return outside - self.thickness


# ---------------------------------------------------------------------------
# Combining
# ---------------------------------------------------------------------------

class Blend:
    """One piece folded into the accumulating field.

    `radius` is either a constant or a callable given the sample points and
    returning a per-point fillet radius -- the variable case being what a web
    needs. `blend=False` reduces the whole assembly to a plain union, which is
    kept permanently as the control every measurement is taken against.
    """

    def __init__(self, piece, radius=0.0) -> None:
        self.piece = piece
        self.radius = radius

    def radius_at(self, points: np.ndarray) -> np.ndarray:
        if callable(self.radius):
            return np.asarray(self.radius(points), dtype=float)

        return np.full(len(points), float(self.radius))


def make_field(blends: list[Blend], blend: bool = True):
    """Folds a list of Blends into one field callable.

    Pieces are folded in one at a time, which is what produces webbing *between*
    neighbours as well as to the trunk: by the time the middle finger is
    blended, the index is already part of what it blends against.
    """
    def field(points: np.ndarray) -> np.ndarray:
        points = np.atleast_2d(np.asarray(points, dtype=float))
        d = None

        for entry in blends:
            k = entry.radius_at(points) if blend else np.zeros(len(points))

            if d is None:
                d = entry.piece.distance(points)
                continue

            # A piece whose field provably cannot come within k of the running
            # value cannot move it, so it can be skipped -- and skipping on a
            # *bound* rather than on an approximation is what makes this a
            # speed-up and not a change to the surface.
            reach = entry.piece.lower_bound(points) - d
            mask = reach <= k
            if not mask.any():
                continue

            candidate = entry.piece.distance(points[mask])
            d[mask] = smin(d[mask], candidate, k[mask])

        return d

    return field


class ReliefField:
    """A field with anatomical relief displaced into it.

    `apply_relief` moved mesh vertices along their authored normals. A field
    does the same thing more directly and more robustly: subtracting a scalar
    from a distance function displaces its zero set along the normal by exactly
    that much, with no dependence on how the surface happens to be tessellated.
    That removes the resolution coupling the mesh version had -- "a displacement
    is only as smooth as the mesh carrying it" -- because now the displacement
    exists before there is a mesh at all.

    Features that name a direction warp the sample point instead, which is the
    field equivalent of pushing along that direction rather than along the
    normal. Both accumulate additively, so overlapping features blend into one
    form exactly as they did before.

    Each feature is (centre, radii, amount, direction or None, frame or None),
    already mirror-expanded by the caller.
    """

    def __init__(self, base, features: list) -> None:
        self.base = base

        self.centre = np.array([f[0] for f in features], dtype=float)
        self.radii = np.array([f[1] for f in features], dtype=float)
        self.amount = np.array([f[2] for f in features], dtype=float)

        self.direction = np.array([f[3] if f[3] is not None else (0.0, 0.0, 0.0)
                                   for f in features], dtype=float)
        self.directed = np.array([f[3] is not None for f in features])

        self.frame = np.array([f[4] if f[4] is not None
                               else ((1, 0, 0), (0, 1, 0), (0, 0, 1))
                               for f in features], dtype=float)

        self.reach = float(np.max(self.radii)) if len(features) else 0.0

    def falloff(self, points: np.ndarray) -> np.ndarray:
        """(N, F) strengths. (1 - d^2)^2, zero in value *and* slope at the rim,
        so a feature fades out instead of ending at a step."""
        offset = points[:, None, :] - self.centre[None, :, :]

        # Measured in each feature's own frame; world axes unless one was given.
        local = np.einsum("nfi,fai->nfa", offset, self.frame)

        spread = np.sum((local / self.radii[None, :, :]) ** 2, axis=2)

        return np.where(spread >= 1.0, 0.0, (1.0 - np.minimum(spread, 1.0)) ** 2)

    def __call__(self, points: np.ndarray, chunk: int = 80000) -> np.ndarray:
        points = np.atleast_2d(np.asarray(points, dtype=float))

        if len(self.amount) == 0:
            return self.base(points)

        # Chunked because falloff is (N, F, 3) intermediate: at a 250k sample
        # band and a hundred features that is 600 MB of temporaries for what is
        # otherwise a cheap evaluation.
        if len(points) > chunk:
            out = np.empty(len(points))
            for start in range(0, len(points), chunk):
                out[start:start + chunk] = self(points[start:start + chunk], chunk)
            return out

        strength = self.falloff(points) * self.amount[None, :]

        warp = np.zeros_like(points)
        if self.directed.any():
            warp = (strength[:, self.directed, None]
                    * self.direction[self.directed][None, :, :]).sum(axis=1)

        scalar = np.where(self.directed[None, :], 0.0, strength).sum(axis=1)

        return self.base(points - warp) - scalar


def assert_cull_is_exact(blends: list[Blend], lo, hi, samples: int = 20000,
                         seed: int = 11, near: float = 0.005) -> float:
    """Checks the culled field against the same field with culling disabled,
    within `near` metres of the surface.

    Kept as a hard check rather than a comment because a cull that is subtly
    wrong does not look wrong -- it looks like a modelling problem somewhere
    else entirely.

    Restricted to the surface neighbourhood deliberately. A piece's field is a
    good distance estimate near its own surface and a rough one far away, so far
    out the bound occasionally culls a piece whose value would have been a little
    lower -- measured, up to 43 mm, at points 300 mm from any geometry, where
    every blend radius is inert and the minimum is decided by something else
    entirely. What has to be identical is the zero set and the band around it
    that the polygoniser reads, and that is what this now measures.
    """
    rng = np.random.default_rng(seed)
    points = rng.uniform(np.asarray(lo), np.asarray(hi), size=(samples, 3))

    fast = make_field(blends, True)(points)

    slow = None
    for entry in blends:
        k = entry.radius_at(points)
        value = entry.piece.distance(points)
        slow = value if slow is None else smin(slow, value, k)

    surface = np.abs(slow) < near
    if not surface.any():
        return 0.0

    return float(np.max(np.abs(fast[surface] - slow[surface])))


def worst_slope(field, lo, hi, lines: int = 60, steps: int = 300,
                seed: int = 7) -> float:
    """Largest |dF/ds| found along random axis-aligned sweeps.

    A distance function cannot exceed 1, and the squash legitimately puts it
    below. Anything far above 1 is a step, and a step in the field becomes a
    crack in the mesh -- this is the check that caught two bad culls.
    """
    rng = np.random.default_rng(seed)
    lo = np.asarray(lo, dtype=float)
    hi = np.asarray(hi, dtype=float)
    worst = 0.0

    for _ in range(lines):
        axis = int(rng.integers(3))
        origin = rng.uniform(lo, hi)

        points = np.repeat(origin[None, :], steps, axis=0)
        points[:, axis] = np.linspace(lo[axis], hi[axis], steps)

        values = field(points)
        ds = (hi[axis] - lo[axis]) / (steps - 1)

        # Only where the sweep is actually near the surface. Far from every
        # piece the field is a rough estimate rather than a distance, and its
        # slope there tells us nothing: what a step would damage is the narrow
        # band and the edge interpolation, both of which live at the zero set.
        close = np.abs(values[:-1]) < 0.01
        if not close.any():
            continue

        worst = max(worst, float(np.max(np.abs(np.diff(values))[close]) / ds))

    return worst


# ---------------------------------------------------------------------------
# Polygonisation -- naive surface nets over a narrow band
# ---------------------------------------------------------------------------
#
# Surface nets rather than marching cubes for two reasons that both matter on an
# organic surface: no 256-case table, and one vertex per cell rather than up to
# four, which gives far better-shaped triangles. Manifoldness is structural --
# one quad per sign-changing grid edge -- which is the property being bought.
#
# The band is found coarse-to-fine because a 2 mm grid over a body is ~100
# million cells and virtually all of them are empty.

_CORNERS = np.array([(0, 0, 0), (1, 0, 0), (0, 1, 0), (1, 1, 0),
                     (0, 0, 1), (1, 0, 1), (0, 1, 1), (1, 1, 1)])

_EDGES = [(0, 1), (2, 3), (4, 5), (6, 7),
          (0, 2), (1, 3), (4, 6), (5, 7),
          (0, 4), (1, 5), (2, 6), (3, 7)]


def _evaluate(field, points: np.ndarray, chunk: int = 250000) -> np.ndarray:
    if len(points) <= chunk:
        return field(points)

    out = np.empty(len(points))
    for start in range(0, len(points), chunk):
        out[start:start + chunk] = field(points[start:start + chunk])

    return out


def surface_nets(field, lo, hi, h: float, coarse: int = 4, band: float = 0.0,
                 verbose: bool = False):
    """Polygonises the zero set of `field`. Returns (vertices, quads).

    `band` is an extra safety pad on the block-occupancy test, and should be 0
    for any field that never over-reports distance -- which is all of the ones
    here. See the margin below for why.
    """
    lo = np.asarray(lo, dtype=float)
    hi = np.asarray(hi, dtype=float)

    dims = np.ceil((hi - lo) / h).astype(int) + 1
    nx, ny, nz = (int(v) for v in dims)

    step = coarse * h
    cdims = np.ceil((hi - lo) / step).astype(int) + 1
    cnx, cny, cnz = (int(v) for v in cdims)

    # Sampled on the block *lattice*, not eight corners per block: every corner
    # is shared by eight blocks, so the obvious loop does the same evaluation
    # eight times over.
    ci, cj, ck = np.meshgrid(np.arange(cnx), np.arange(cny), np.arange(cnz), indexing="ij")
    coarse_points = np.stack([lo[0] + ci * step, lo[1] + cj * step, lo[2] + ck * step], axis=-1)
    coarse_values = _evaluate(field, coarse_points.reshape(-1, 3)).reshape(cnx, cny, cnz)

    # A block is kept when any corner could be within reach of the surface, so
    # the margin only has to cover the block's own diagonal.
    #
    # It used to add the widest blend radius on top, on the theory that a smooth
    # minimum can pull the surface toward a piece from that far. That reasoning
    # is backwards: smin only ever *lowers* the field, so a corner near a blend
    # reports a smaller value and is more likely to be kept, not less. The same
    # goes for the elliptical squash, which also under-reports. The field never
    # over-reports, so nothing can hide behind an inflated value -- and the extra
    # 38 mm was doubling the active block count and most of the polygonisation
    # cost with it.
    margin = step * math.sqrt(3.0) * 1.25 + h + band
    near = np.abs(coarse_values) < margin

    active = np.zeros((cnx - 1, cny - 1, cnz - 1), dtype=bool)
    for dx, dy, dz in _CORNERS:
        active |= near[dx:cnx - 1 + dx, dy:cny - 1 + dy, dz:cnz - 1 + dz]

    bi, bj, bk = np.nonzero(active)
    if verbose:
        print(f"    coarse {cnx}x{cny}x{cnz}, {len(bi)} active blocks of "
              f"{active.size} ({len(bi) / active.size:.1%})")

    # Fine cells inside those blocks.
    offsets = np.arange(coarse)
    oi, oj, ok = np.meshgrid(offsets, offsets, offsets, indexing="ij")
    oi, oj, ok = oi.ravel(), oj.ravel(), ok.ravel()

    cell_i = (bi[:, None] * coarse + oi[None, :]).ravel()
    cell_j = (bj[:, None] * coarse + oj[None, :]).ravel()
    cell_k = (bk[:, None] * coarse + ok[None, :]).ravel()

    keep = (cell_i < nx - 1) & (cell_j < ny - 1) & (cell_k < nz - 1)
    cell_i, cell_j, cell_k = cell_i[keep], cell_j[keep], cell_k[keep]

    cells = np.stack([cell_i, cell_j, cell_k], axis=1)
    cells = np.unique(cells, axis=0)
    if verbose:
        print(f"    {len(cells)} candidate cells")

    # Corner values, evaluated once per distinct corner.
    corner_index = (cells[:, None, :] + _CORNERS[None, :, :]).reshape(-1, 3)
    linear = (corner_index[:, 0] * ny + corner_index[:, 1]) * nz + corner_index[:, 2]

    unique, inverse = np.unique(linear, return_inverse=True)
    ui = unique // (ny * nz)
    uj = (unique // nz) % ny
    uk = unique % nz
    corner_points = np.stack([lo[0] + ui * h, lo[1] + uj * h, lo[2] + uk * h], axis=-1)

    if verbose:
        print(f"    {len(unique)} distinct corners to evaluate")
    corner_values = _evaluate(field, corner_points)

    values = corner_values[inverse].reshape(len(cells), 8)

    inside = values < 0.0
    count = inside.sum(axis=1)
    crossing = (count > 0) & (count < 8)

    cells = cells[crossing]
    values = values[crossing]

    # One vertex per sign-changing cell, at the mean of its edge crossings.
    total = np.zeros((len(cells), 3))
    hits = np.zeros(len(cells))

    for a, b in _EDGES:
        va, vb = values[:, a], values[:, b]
        differs = (va < 0.0) != (vb < 0.0)
        if not differs.any():
            continue

        # The zero of va + t(vb - va) is t = va / (va - vb). Writing the
        # denominator the other way round negates it and pushes every crossing
        # outside its own edge.
        denom = va - vb
        flat = np.abs(denom) < 1e-12
        t = np.where(flat, 0.5, va / np.where(flat, 1.0, denom))

        pa, pb = _CORNERS[a], _CORNERS[b]
        point = pa[None, :] + (pb - pa)[None, :] * t[:, None]

        total += np.where(differs[:, None], point, 0.0)
        hits += differs

    vertices = (lo[None, :] + (cells + total / hits[:, None]) * h)

    # Quads: one per sign-changing grid edge, joining the four cells around it.
    order = np.lexsort((cells[:, 2], cells[:, 1], cells[:, 0]))
    sorted_keys = ((cells[order][:, 0] * ny + cells[order][:, 1]) * nz
                   + cells[order][:, 2])

    def lookup(index: np.ndarray) -> np.ndarray:
        """Vertex index for a cell, or -1 if that cell holds no vertex.

        `order[slot]` is the cell's position in `cells`, and `vertices` was
        built in that same order, so it *is* the vertex index. Mapping through
        a second permutation here returns the sorted position instead, which
        stitches the quads to the wrong corners.
        """
        key = (index[:, 0] * ny + index[:, 1]) * nz + index[:, 2]
        slot = np.clip(np.searchsorted(sorted_keys, key), 0, len(sorted_keys) - 1)

        return np.where(sorted_keys[slot] == key, order[slot], -1)

    # The two axes each quad is walked in, in *cyclic* order. Writing the middle
    # pair as (0, 2) is the obvious thing and is wrong: x cross z is -y, so that
    # one pair is left-handed and every quad on it comes out inside-out. It
    # shows up as a third of the surface shading black, not as an error.
    others = {0: (1, 2), 1: (2, 0), 2: (0, 1)}

    quads: list[np.ndarray] = []

    base_inside = values[:, 0] < 0.0

    for axis in range(3):
        # The corner opposite along this axis is corner index 1, 2 or 4.
        opposite = {0: 1, 1: 2, 2: 4}[axis]
        differs = base_inside != (values[:, opposite] < 0.0)

        a, b = others[axis]
        ring = []
        for da, db in ((0, 0), (0, -1), (-1, 0), (-1, -1)):
            neighbour = cells.copy()
            neighbour[:, a] += da
            neighbour[:, b] += db
            ring.append(lookup(neighbour))

        complete = differs & (ring[0] >= 0) & (ring[1] >= 0) & (ring[2] >= 0) & (ring[3] >= 0)
        if not complete.any():
            continue

        r0, r1, r2, r3 = (r[complete] for r in ring)
        outward = ~base_inside[complete]

        quad = np.stack([r0, r1, r3, r2], axis=1)
        flipped = quad[:, ::-1]

        quads.append(np.where(outward[:, None], quad, flipped))

    return vertices, (np.vstack(quads) if quads else np.zeros((0, 4), dtype=np.int64))


# ---------------------------------------------------------------------------
# Mesh checks
# ---------------------------------------------------------------------------

def project(field, vertices: np.ndarray, iterations: int = 4) -> np.ndarray:
    """Newton steps along the gradient, putting every vertex on the zero set.

    Surface nets locates a crossing by interpolating the field linearly along a
    cell edge, which is only accurate when the field is close to linear over a
    cell. Ours is not: the section is an ellipse in normalised coordinates and
    the pieces are combined with minima, so a cell edge can cross a curved or
    creased region and the interpolated crossing lands off the surface.
    Measured on the head at a 2 mm grid, vertices sat a mean of 146 um and as
    much as 7 mm from the zero set -- against 16 um for an analytic sphere
    through the same polygoniser, which is what showed the polygoniser itself
    was fine.

    A vertex off the surface gets its normal from wherever it actually is, so
    neighbouring vertices disagreed by 17 degrees on average and the surface
    rendered as dense speckle. Stepping each one back onto the isosurface fixes
    the positions and the normals together.
    """
    vertices = vertices.copy()

    for _ in range(iterations):
        offset = metric_distance(field, vertices)
        vertices = vertices - gradient(field, vertices) * offset[:, None]

    return vertices


def relax(field, vertices: np.ndarray, faces: np.ndarray,
          iterations: int = 4, strength: float = 0.5) -> np.ndarray:
    """Laplacian smoothing with re-projection back onto the zero set.

    Surface nets places one vertex per cell from the crossings on that cell's
    edges, and those crossings are found by linear interpolation -- which is
    only exact if the field is metric. Ours is not quite: blends, muscle swell
    and the section scaling leave it around twice as steep as a distance
    function near the surface in the worst places, so the crossings land a
    little off and the surface comes out finely terraced at the grid spacing.
    It reads as banding across any broad, gently curved area, which on a body
    means the cranium and the chest.

    Smoothing alone would shrink the form, so each pass is followed by pushing
    every vertex back onto the surface along the field's own gradient. The
    banding goes and the shape stays.
    """
    vertices = vertices.copy()

    edges = np.vstack([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    edges = np.vstack([edges, edges[:, ::-1]])

    counts = np.bincount(edges[:, 0], minlength=len(vertices)).astype(float)
    counts[counts == 0] = 1.0

    for _ in range(iterations):
        total = np.zeros_like(vertices)
        np.add.at(total, edges[:, 0], vertices[edges[:, 1]])

        smoothed = vertices + strength * (total / counts[:, None] - vertices)

        # Back to the surface. metric_distance is what makes this a projection
        # rather than a shrink: the raw field would move each vertex by the
        # wrong amount wherever it is not metric, which is exactly where the
        # terracing came from.
        offset = metric_distance(field, smoothed)
        vertices = smoothed - gradient(field, smoothed) * offset[:, None]

    return vertices


def triangulate(quads: np.ndarray) -> np.ndarray:
    return np.vstack([quads[:, [0, 1, 2]], quads[:, [0, 2, 3]]])


def mesh_report(vertices: np.ndarray, faces: np.ndarray) -> dict:
    """Components, open boundary and non-manifold edges.

    The three numbers this whole approach is bought for: one component means the
    skin really is one surface, and the other two mean it is a surface at all.
    """
    used = np.unique(faces)

    parent = np.arange(len(vertices))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for a, b, c in faces:
        for first, second in ((a, b), (b, c)):
            ra, rb = find(first), find(second)
            if ra != rb:
                parent[ra] = rb

    components = len({find(int(v)) for v in used})

    edges = np.vstack([faces[:, [0, 1]], faces[:, [1, 2]], faces[:, [2, 0]]])
    edges = np.sort(edges, axis=1)
    _, counts = np.unique(edges, axis=0, return_counts=True)

    return {
        "vertices": int(len(used)),
        "triangles": int(len(faces)),
        "components": components,
        "boundary_edges": int((counts == 1).sum()),
        "nonmanifold_edges": int((counts > 2).sum()),
    }


def outward_fraction(field, vertices: np.ndarray, faces: np.ndarray,
                     sample: int | None = None, seed: int = 3) -> float:
    """Fraction of triangles whose winding agrees with the field gradient.

    Against the gradient rather than against a centroid: the gradient is the
    true outward direction everywhere, which a body -- not being star-shaped --
    cannot be assumed to agree with.

    Every face by default, where this used to sample 4000 of them. The body sits
    right on top of the threshold export_body applies -- a few faces in a
    thousand come out wound the wrong way at a pinch, whatever the field does --
    and at 4000 faces the standard error on that estimate is about half the
    threshold itself. Two fields measured 0.0767% and 0.1458% wrong over the
    full mesh, a factor of two apart and either side of the limit, yet the
    sampled figures were 0.125% and 0.025%: it called the worse of the two the
    winner. Exact costs about fifteen seconds against a three-minute export.
    """
    tri = faces
    if sample is not None and sample < len(faces):
        tri = faces[np.random.default_rng(seed).choice(len(faces), size=sample,
                                                       replace=False)]

    a, b, c = vertices[tri[:, 0]], vertices[tri[:, 1]], vertices[tri[:, 2]]
    normal = np.cross(b - a, c - a)
    centre = (a + b + c) / 3.0

    return float(np.mean(np.einsum("ij,ij->i", normal, gradient(field, centre)) > 0.0))
