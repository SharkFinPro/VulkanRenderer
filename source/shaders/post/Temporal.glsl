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

float temporalLuma(vec3 color)
{
  return dot(color, vec3(EXPOSURE_LUMINANCE_WEIGHT_R, EXPOSURE_LUMINANCE_WEIGHT_G, EXPOSURE_LUMINANCE_WEIGHT_B));
}

// The share of the current color in the result: currentWeight, scaled by how dark each side is
float temporalCurrentShare(vec3 current, vec3 history, float currentWeight)
{
  float currentTerm = currentWeight * temporalLumaWeight(temporalLuma(current));
  float historyTerm = (1.0 - currentWeight) * temporalLumaWeight(temporalLuma(history));

  return currentTerm / max(currentTerm + historyTerm, TEMPORAL_EPSILON);
}

// The camera motion of a pixel at uv and depth, from the push's two terms: cameraVelocity of Velocity.glsl in one
// matrix product. clipToPreviousClip is previous * inverse(current) of the unjittered view-projections and worldWRow
// the last row of inverse(current), the w the position has after the inverse.
vec2 reprojectedVelocity(vec2 uv, float depth, mat4 clipToPreviousClip, vec4 worldWRow)
{
  const vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
  const float worldW = dot(worldWRow, clip);

  if (!(abs(worldW) > VELOCITY_MIN_CLIP_W))
  {
    return vec2(0.0);
  }

  return velocityFromClip(clip, clipToPreviousClip * clip / worldW);
}
