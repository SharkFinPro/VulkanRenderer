// Mirrored in C++ by renderingManager/Temporal.h (the headless check "temporal" reads the defines)
#include "Exposure.glsl"
#include "../common/Velocity.glsl"

// The values the resolve keeps stay within [0, TEMPORAL_MAX_VALUE], under the 65504 a half float holds
#define TEMPORAL_MAX_VALUE 60000.0

// Keeps the divisions by a deviation or a weight sum of 0 finite
#define TEMPORAL_EPSILON 0.00001

// The history is clipped into the box of the neighborhood's mean plus and minus this many deviations
#define TEMPORAL_CLIP_SIGMA 1.0

// NaN as 0, the rest within [0, TEMPORAL_MAX_VALUE]
vec3 temporalSanitize(vec3 color)
{
  return clamp(mix(color, vec3(0.0), isnan(color)), 0.0, TEMPORAL_MAX_VALUE);
}

// Y = (R + 2G + B) / 4, Co = (R - B) / 2, Cg = (2G - R - B) / 4
vec3 rgbToYCoCg(vec3 rgb)
{
  return vec3(0.25 * rgb.r + 0.5 * rgb.g + 0.25 * rgb.b,
              0.5 * rgb.r - 0.5 * rgb.b,
              -0.25 * rgb.r + 0.5 * rgb.g - 0.25 * rgb.b);
}

vec3 yCoCgToRgb(vec3 ycc)
{
  return vec3(ycc.x + ycc.y - ycc.z, ycc.x + ycc.z, ycc.x - ycc.y - ycc.z);
}

// The history pulled toward the mean until it sits on the box of mean plus and minus TEMPORAL_CLIP_SIGMA deviations, or
// unchanged when it is inside; along the line to the mean, not channel by channel, so its hue holds
vec3 clipToNeighborhood(vec3 history, vec3 mean, vec3 sigma)
{
  vec3 offset = history - mean;
  vec3 extent = sigma * TEMPORAL_CLIP_SIGMA + vec3(TEMPORAL_EPSILON);
  vec3 scaled = abs(offset / extent);
  float largest = max(scaled.x, max(scaled.y, scaled.z));

  return largest > 1.0 ? mean + offset / largest : history;
}

// The four Catmull-Rom weights of a sample at fraction f between the middle two texels; they sum to 1
vec4 catmullRomWeights(float f)
{
  return vec4(f * (-0.5 + f * (1.0 - 0.5 * f)),
              1.0 + f * f * (-2.5 + 1.5 * f),
              f * (0.5 + f * (2.0 - 1.5 * f)),
              f * f * (-0.5 + 0.5 * f));
}

// Dark values count more than bright ones, so a bright flicker does not win the blend
float temporalLumaWeight(float luma)
{
  return 1.0 / (1.0 + luma);
}

// The luminance of a color as the display sees it, after the view's exposure scale, so the blend does not depend on how
// bright the scene's units are
float temporalExposedLuma(vec3 color, float exposureScale)
{
  return dot(color, vec3(EXPOSURE_LUMINANCE_WEIGHT_R, EXPOSURE_LUMINANCE_WEIGHT_G, EXPOSURE_LUMINANCE_WEIGHT_B))
    * exposureScale;
}

// The share of the current color in the result: currentWeight, scaled by how dark each side is once exposed
float temporalCurrentShare(vec3 current, vec3 history, float currentWeight, float exposureScale)
{
  float currentTerm = currentWeight * temporalLumaWeight(temporalExposedLuma(current, exposureScale));
  float historyTerm = (1.0 - currentWeight) * temporalLumaWeight(temporalExposedLuma(history, exposureScale));

  return currentTerm / max(currentTerm + historyTerm, TEMPORAL_EPSILON);
}

// The motion of a pixel no opaque surface covers, which sits at infinity: only the camera's rotation moves it, never
// its translation. clipToPreviousDirection takes a clip position at depth 1 of this frame's unjittered view-projection
// to the previous frame's clip position of the same direction, up to the scale worldWRow gives: the last row of
// inverse(current), the w the position has after the inverse. The pixel's own current position is its uv, since a
// direction projects where the ray through the pixel does.
vec2 skyVelocity(vec2 uv, mat4 clipToPreviousDirection, vec4 worldWRow)
{
  const vec4 clip = vec4(uv * 2.0 - 1.0, 1.0, 1.0);
  const float worldW = dot(worldWRow, clip);

  if (!(abs(worldW) > VELOCITY_MIN_CLIP_W))
  {
    return vec2(0.0);
  }

  return velocityFromClip(clip, clipToPreviousDirection * clip / worldW);
}
