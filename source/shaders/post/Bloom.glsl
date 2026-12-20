// Mirrored in C++ by renderingManager/Bloom.h (the headless check "bloom" reads the defines)
#include "Exposure.glsl"

// Keeps divisions by a brightness or a knee of 0 finite
#define BLOOM_EPSILON 0.00001

// The bloom's values stay at or below this. The upsample adds up to six levels, so a texel holds at most 6 * 8192 =
// 49152, under the 64512 B10G11R11 holds and the 65504 of a half float.
#define BLOOM_MAX_VALUE 8192.0

// The 13 tap downsample: the four taps around the center weigh CENTER_WEIGHT together, each of the four overlapping
// 2 x 2 groups at the corners CORNER_WEIGHT
#define BLOOM_CENTER_WEIGHT 0.5
#define BLOOM_CORNER_WEIGHT 0.125

// The 3 x 3 tent of the upsample: 1 2 1 / 2 4 2 / 1 2 1, over 16
#define BLOOM_TENT_CORNER 0.0625
#define BLOOM_TENT_EDGE 0.125
#define BLOOM_TENT_CENTER 0.25

// The 13 taps of the downsample, in texels: a b c / d e f / g h i on the 2 texel grid, then j k / l m between them,
// and the share of the result each has (the weights of the five groups it is in); mirrored in Bloom.h
const vec2 BLOOM_DOWNSAMPLE_OFFSETS[13] = vec2[13](
  vec2(-2.0, 2.0), vec2(0.0, 2.0), vec2(2.0, 2.0),
  vec2(-2.0, 0.0), vec2(0.0, 0.0), vec2(2.0, 0.0),
  vec2(-2.0, -2.0), vec2(0.0, -2.0), vec2(2.0, -2.0),
  vec2(-1.0, 1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, -1.0)
);

const float BLOOM_DOWNSAMPLE_WEIGHTS[13] = float[13](
  0.03125, 0.0625, 0.03125,
  0.0625, 0.125, 0.0625,
  0.03125, 0.0625, 0.03125,
  0.125, 0.125, 0.125, 0.125
);

// The 9 taps of the tent upsample, in texels times the radius: the center, the four edges, the four corners
const vec2 BLOOM_TENT_OFFSETS[9] = vec2[9](
  vec2(0.0, 0.0),
  vec2(-1.0, 0.0), vec2(1.0, 0.0), vec2(0.0, -1.0), vec2(0.0, 1.0),
  vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0)
);

const float BLOOM_TENT_WEIGHTS[9] = float[9](
  0.25,
  0.125, 0.125, 0.125, 0.125,
  0.0625, 0.0625, 0.0625, 0.0625
);

// Rec. 709 luminance of a linear color
float bloomLuma(vec3 color)
{
  return dot(color, vec3(EXPOSURE_LUMINANCE_WEIGHT_R, EXPOSURE_LUMINANCE_WEIGHT_G, EXPOSURE_LUMINANCE_WEIGHT_B));
}

// The weight of a group of taps in the first downsample (Karis average)
float bloomKarisWeight(float luma)
{
  return 1.0 / (1.0 + luma);
}

// The share of a color of this brightness (its largest component) that glows
float bloomThresholdWeight(float brightness, float threshold, float knee)
{
  float softKnee = knee * threshold;
  float soft = clamp(brightness - threshold + softKnee, 0.0, 2.0 * softKnee);

  soft = soft * soft / (4.0 * softKnee + BLOOM_EPSILON);

  return max(soft, brightness - threshold) / max(brightness, BLOOM_EPSILON);
}

// NaN as 0, the rest within [0, BLOOM_MAX_VALUE]
vec3 bloomSanitize(vec3 color)
{
  return clamp(mix(color, vec3(0.0), isnan(color)), 0.0, BLOOM_MAX_VALUE);
}

// The 13 tap downsample of the level around uv, texel being the size of a texel of src
vec3 bloomDownsample13(sampler2D src, vec2 uv, vec2 texel)
{
  vec3 sum = vec3(0.0);

  for (int i = 0; i < 13; ++i)
  {
    sum += texture(src, uv + texel * BLOOM_DOWNSAMPLE_OFFSETS[i]).rgb * BLOOM_DOWNSAMPLE_WEIGHTS[i];
  }

  return sum;
}

// The 3 x 3 tent of src around uv, texel being the size of a texel of src times the radius
vec3 bloomUpsampleTent(sampler2D src, vec2 uv, vec2 texel)
{
  vec3 sum = vec3(0.0);

  for (int i = 0; i < 9; ++i)
  {
    sum += texture(src, uv + texel * BLOOM_TENT_OFFSETS[i]).rgb * BLOOM_TENT_WEIGHTS[i];
  }

  return sum;
}
