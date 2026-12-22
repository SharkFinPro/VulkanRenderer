#version 450
#extension GL_GOOGLE_include_directive : require
#include "Temporal.glsl"

// The temporal anti-aliasing resolve, a pass of the post chain: the current frame blended with its history, which is
// reprojected with the velocity buffer, sampled with a Catmull-Rom filter and clipped to the colors around the pixel.
layout(set = 0, binding = 0) uniform sampler2D currentImage;
layout(set = 1, binding = 0) uniform sampler2D historyImage;
layout(set = 2, binding = 0) uniform sampler2D velocityImage;
layout(set = 2, binding = 1) uniform sampler2D depthImage;

// The exposure the average pass wrote; read only when pc.automaticExposure is set
layout(std430, set = 3, binding = 2) readonly buffer Exposure {
  float adaptedLogLuminance;
  float scale;
  uint initialized;
} exposure;

// Mirrors TemporalResolvePush in Temporal.h
layout(push_constant) uniform TemporalResolve {
  mat4 clipToPreviousDirection;
  vec4 worldWRow;
  float currentWeight;
  uint historyValid;
  uint automaticExposure;
  float exposureScale;
} pc;

layout(location = 0) out vec4 outColor;

// The history at uv with the optimized Catmull-Rom filter: five bilinear taps, the corners dropped and the rest
// normalized; the negative lobes can undershoot, which the sanitize brings back to 0
vec3 sampleHistory(vec2 uv)
{
  const vec2 size = vec2(textureSize(historyImage, 0));
  const vec2 samplePosition = uv * size;
  const vec2 firstCenter = floor(samplePosition - 0.5) + 0.5;
  const vec2 f = samplePosition - firstCenter;

  const vec4 weightsX = catmullRomWeights(f.x);
  const vec4 weightsY = catmullRomWeights(f.y);
  const vec2 middleWeights = vec2(weightsX.y + weightsX.z, weightsY.y + weightsY.z);
  const vec2 middleOffset = vec2(weightsX.z, weightsY.z) / middleWeights;

  const vec2 before = (firstCenter - 1.0) / size;
  const vec2 after = (firstCenter + 2.0) / size;
  const vec2 middle = (firstCenter + middleOffset) / size;

  const float centerWeight = middleWeights.x * middleWeights.y;
  const float upWeight = middleWeights.x * weightsY.x;
  const float leftWeight = weightsX.x * middleWeights.y;
  const float rightWeight = weightsX.w * middleWeights.y;
  const float downWeight = middleWeights.x * weightsY.w;

  vec3 sum = texture(historyImage, middle).rgb * centerWeight
    + texture(historyImage, vec2(middle.x, before.y)).rgb * upWeight
    + texture(historyImage, vec2(before.x, middle.y)).rgb * leftWeight
    + texture(historyImage, vec2(after.x, middle.y)).rgb * rightWeight
    + texture(historyImage, vec2(middle.x, after.y)).rgb * downWeight;

  return temporalSanitize(sum / (centerWeight + upWeight + leftWeight + rightWeight + downWeight));
}

// The mean and deviation in YCoCg of the 3 x 3 colors around the pixel, and the closest of their depths
struct Neighborhood {
  vec3 mean;
  vec3 sigma;
  float closestDepth;
  ivec2 closestTexel;
};

Neighborhood gatherNeighborhood(ivec2 texel, vec3 current)
{
  const ivec2 lastTexel = textureSize(currentImage, 0) - 1;
  const vec3 centerColor = rgbToYCoCg(current);
  vec3 sum = centerColor;
  vec3 sumOfSquares = centerColor * centerColor;
  float closestDepth = texelFetch(depthImage, texel, 0).x;
  ivec2 closestTexel = texel;

  for (int y = -1; y <= 1; ++y)
  {
    for (int x = -1; x <= 1; ++x)
    {
      if (x == 0 && y == 0)
      {
        continue;
      }

      const ivec2 tap = clamp(texel + ivec2(x, y), ivec2(0), lastTexel);
      const vec3 ycc = rgbToYCoCg(temporalSanitize(texelFetch(currentImage, tap, 0).rgb));
      const float depth = texelFetch(depthImage, tap, 0).x;

      sum += ycc;
      sumOfSquares += ycc * ycc;

      if (depth < closestDepth)
      {
        closestDepth = depth;
        closestTexel = tap;
      }
    }
  }

  const vec3 mean = sum / 9.0;
  const vec3 sigma = sqrt(max(sumOfSquares / 9.0 - mean * mean, vec3(0.0)));

  return Neighborhood(mean, sigma, closestDepth, closestTexel);
}

void main()
{
  const ivec2 texel = ivec2(gl_FragCoord.xy);
  const vec2 uv = (vec2(texel) + 0.5) / vec2(textureSize(currentImage, 0));

  const vec4 currentTexel = texelFetch(currentImage, texel, 0);
  const vec3 current = temporalSanitize(currentTexel.rgb);

  // Uniform across the draw: a history that holds no frame is not read
  if (pc.historyValid == 0u)
  {
    outColor = vec4(current, currentTexel.a);
    return;
  }

  const Neighborhood around = gatherNeighborhood(texel, current);

  // The motion of the closest surface in the neighborhood, so an edge keeps the motion of what is in front; with no
  // opaque surface around, the sky's, which only the camera's rotation moves
  const vec2 velocity = around.closestDepth < 1.0
    ? texelFetch(velocityImage, around.closestTexel, 0).xy
    : skyVelocity(uv, pc.clipToPreviousDirection, pc.worldWRow);
  const vec2 previousUv = uv - velocity;

  // Also false for a NaN
  if (!(all(greaterThanEqual(previousUv, vec2(0.0))) && all(lessThanEqual(previousUv, vec2(1.0)))))
  {
    outColor = vec4(current, currentTexel.a);
    return;
  }

  const vec3 history = yCoCgToRgb(clipToNeighborhood(rgbToYCoCg(sampleHistory(previousUv)), around.mean, around.sigma));
  const vec3 clippedHistory = max(history, vec3(0.0));

  // Uniform across the draw, so the branch costs no divergence
  const float scale = pc.automaticExposure != 0u ? exposure.scale : pc.exposureScale;

  outColor = vec4(mix(clippedHistory, current, temporalCurrentShare(current, clippedHistory, pc.currentWeight, scale)),
                  currentTexel.a);
}
