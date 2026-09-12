// The sample pattern and bias shared by both shadow paths.
//
// Only the *pattern* lives here. The comparisons stay at the call site, because
// the shadow maps are bindless arrays indexed with nonuniformEXT, and that
// qualifier does not reliably survive being passed into a function -- the same
// trap PBR.glsl documents, and the same silent GPU death.

const int SHADOW_SAMPLES = 16;

// How wide the filter is at the receiver, in metres. A point light has no size,
// so this stands in for the area a real key light covers.
const float SHADOW_FILTER_RADIUS = 0.02;

// The projective maps are filtered in texel space instead: a spot light's map
// has no single world-space scale, since a texel covers more ground the further
// down the cone it lands.
const float SHADOW_FILTER_TEXELS = 4.0;

// Radius of the disc a punctual light is treated as when rays sample it, which
// is what makes the ray traced penumbra widen with occluder-to-receiver
// distance -- the one thing a fixed filter width cannot express. Sized so a
// self-shadow at figure scale lands near SHADOW_FILTER_RADIUS, keeping the two
// paths reading as the same lighting rig.
const float SHADOW_LIGHT_RADIUS = 0.15;

// Far fewer taps than the disc above, because each one is a traced ray rather
// than a texture fetch. The per-pixel rotation spends what is left as grain.
const int SHADOW_RAY_SAMPLES = 8;

// A Vogel disc: uniform density, no lattice for banding to line up along.
//
// `count` spreads the taps out to fill the disc, so it must be the number the
// caller actually takes -- the two paths take different numbers, and the wrong
// one crowds every tap into the middle, quietly narrowing the penumbra.
vec2 shadowDiscOffset(int index, int count, float rotation)
{
  const float GOLDEN_ANGLE = 2.39996323;

  float radius = sqrt((float(index) + 0.5) / float(count));
  float theta = float(index) * GOLDEN_ANGLE + rotation;

  return radius * vec2(cos(theta), sin(theta));
}

// Interleaved gradient noise. Turning each pixel's disc by a different angle
// spends the banding a fixed pattern leaves across a penumbra as fine dither
// instead, which reads as grain rather than contour lines.
float shadowRotation(vec2 pixel)
{
  return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715)))) * 6.28318531;
}

// An orthonormal pair spanning the plane perpendicular to `direction`, so a cube
// map lookup can be pushed sideways without changing how far away it points.
void shadowBasis(vec3 direction, out vec3 u, out vec3 v)
{
  vec3 axis = normalize(direction);

  // Any reference that is not nearly parallel to the axis will do; the choice
  // only fixes where the disc's zero angle sits, which the rotation above
  // scrambles anyway.
  vec3 reference = abs(axis.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);

  u = normalize(cross(reference, axis));
  v = cross(axis, u);
}

// Where to sample from, rather than what depth to accept.
//
// A filter of radius r reads a patch r across, so on a tilted surface the far
// half of that patch reports itself shadowed. A constant depth bias big enough
// to cover it lifts every shadow off its caster everywhere else; offsetting
// along the normal costs exactly what the tilt does and leaves the comparison
// honest.
vec3 shadowNormalOffset(vec3 position, vec3 N, vec3 L, float radius)
{
  float NdotL = clamp(dot(N, L), 0.0, 1.0);

  // sin(theta) between the surface and the light.
  float slope = sqrt(1.0 - NdotL * NdotL);

  // The constant term covers texel quantisation, which does not vanish when the
  // surface faces the light head on.
  return position + N * radius * (slope + 0.25);
}
