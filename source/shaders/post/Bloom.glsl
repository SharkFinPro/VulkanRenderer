// Mirrored in C++ by renderingManager/Bloom.h (the headless check "bloom" reads the defines)
#include "Exposure.glsl"

// Keeps divisions by a brightness or a knee of 0 finite
#define BLOOM_EPSILON 0.00001

// The bloom's values stay below this, so no sum of levels reaches infinity in a half float
#define BLOOM_MAX_VALUE 16384.0

// The 13 tap downsample: the four taps around the center weigh CENTER_WEIGHT together, each of the four overlapping
// 2 x 2 groups at the corners CORNER_WEIGHT
#define BLOOM_CENTER_WEIGHT 0.5
#define BLOOM_CORNER_WEIGHT 0.125

// The 3 x 3 tent of the upsample: 1 2 1 / 2 4 2 / 1 2 1, over 16
#define BLOOM_TENT_CORNER 0.0625
#define BLOOM_TENT_EDGE 0.125
#define BLOOM_TENT_CENTER 0.25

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
  vec3 a = texture(src, uv + texel * vec2(-2.0, 2.0)).rgb;
  vec3 b = texture(src, uv + texel * vec2(0.0, 2.0)).rgb;
  vec3 c = texture(src, uv + texel * vec2(2.0, 2.0)).rgb;
  vec3 d = texture(src, uv + texel * vec2(-2.0, 0.0)).rgb;
  vec3 e = texture(src, uv).rgb;
  vec3 f = texture(src, uv + texel * vec2(2.0, 0.0)).rgb;
  vec3 g = texture(src, uv + texel * vec2(-2.0, -2.0)).rgb;
  vec3 h = texture(src, uv + texel * vec2(0.0, -2.0)).rgb;
  vec3 i = texture(src, uv + texel * vec2(2.0, -2.0)).rgb;
  vec3 j = texture(src, uv + texel * vec2(-1.0, 1.0)).rgb;
  vec3 k = texture(src, uv + texel * vec2(1.0, 1.0)).rgb;
  vec3 l = texture(src, uv + texel * vec2(-1.0, -1.0)).rgb;
  vec3 m = texture(src, uv + texel * vec2(1.0, -1.0)).rgb;

  return (j + k + l + m) * (0.25 * BLOOM_CENTER_WEIGHT)
    + (a + b + d + e) * (0.25 * BLOOM_CORNER_WEIGHT)
    + (b + c + e + f) * (0.25 * BLOOM_CORNER_WEIGHT)
    + (d + e + g + h) * (0.25 * BLOOM_CORNER_WEIGHT)
    + (e + f + h + i) * (0.25 * BLOOM_CORNER_WEIGHT);
}

// The 3 x 3 tent of src around uv, texel being the size of a texel of src times the radius
vec3 bloomUpsampleTent(sampler2D src, vec2 uv, vec2 texel)
{
  vec3 sum = texture(src, uv).rgb * BLOOM_TENT_CENTER;

  sum += (texture(src, uv + texel * vec2(-1.0, 0.0)).rgb + texture(src, uv + texel * vec2(1.0, 0.0)).rgb
          + texture(src, uv + texel * vec2(0.0, -1.0)).rgb + texture(src, uv + texel * vec2(0.0, 1.0)).rgb)
         * BLOOM_TENT_EDGE;

  sum += (texture(src, uv + texel * vec2(-1.0, -1.0)).rgb + texture(src, uv + texel * vec2(1.0, -1.0)).rgb
          + texture(src, uv + texel * vec2(-1.0, 1.0)).rgb + texture(src, uv + texel * vec2(1.0, 1.0)).rgb)
         * BLOOM_TENT_CORNER;

  return sum;
}
