#include "../common/SceneColor.glsl"

// Mirrored in C++ by renderingManager/Exposure.h and PostProcess.h (the headless check "exposure" reads the defines)
#define TONEMAP_CLAMP 0u
#define TONEMAP_REINHARD 1u
#define TONEMAP_ACES_FITTED 2u
#define TONEMAP_KHRONOS_PBR_NEUTRAL 3u

// Colors past what a half float holds are brought back so no operator divides infinity by infinity
#define TONEMAP_MAX_INPUT 65504.0

// Narkowicz 2015: (x (A x + B)) / (x (C x + D) + E)
#define ACES_A 2.51
#define ACES_B 0.03
#define ACES_C 2.43
#define ACES_D 0.59
#define ACES_E 0.14

// The Khronos PBR Neutral operator: below TOE_START the offset follows a quadratic toe, else it is OFFSET
#define NEUTRAL_TOE_START 0.08
#define NEUTRAL_TOE_SCALE 6.25
#define NEUTRAL_OFFSET 0.04
#define NEUTRAL_START_COMPRESSION 0.76
#define NEUTRAL_DESATURATION 0.15

// Narkowicz 2015, a fit of the ACES curve
vec3 tonemapAcesFitted(vec3 x)
{
  return clamp((x * (ACES_A * x + ACES_B)) / (x * (ACES_C * x + ACES_D) + ACES_E), 0.0, 1.0);
}

// The Khronos PBR Neutral operator
vec3 tonemapKhronosPbrNeutral(vec3 color)
{
  float lowest = min(color.r, min(color.g, color.b));
  float offset = lowest < NEUTRAL_TOE_START ? lowest - NEUTRAL_TOE_SCALE * lowest * lowest : NEUTRAL_OFFSET;
  color -= offset;

  float peak = max(color.r, max(color.g, color.b));

  if (peak < NEUTRAL_START_COMPRESSION)
  {
    return color;
  }

  float d = 1.0 - NEUTRAL_START_COMPRESSION;
  float newPeak = 1.0 - d * d / (peak + d - NEUTRAL_START_COMPRESSION);
  color *= newPeak / peak;

  float g = 1.0 - 1.0 / (NEUTRAL_DESATURATION * (peak - newPeak) + 1.0);

  return mix(color, vec3(newPeak), g);
}

// Maps a non-negative linear color to the display range [0, 1]
vec3 tonemap(uint op, vec3 color)
{
  if (op == TONEMAP_CLAMP)
  {
    return clamp(color, 0.0, 1.0);
  }

  color = clamp(color, 0.0, TONEMAP_MAX_INPUT);

  switch (op)
  {
    case TONEMAP_REINHARD:
      return color / (1.0 + color);
    case TONEMAP_ACES_FITTED:
      return tonemapAcesFitted(color);
    default:
      return clamp(tonemapKhronosPbrNeutral(color), 0.0, 1.0);
  }
}

// Maps the color as an 8-bit target stores it: NaN as 0, the rest clamped to [0,1]. The result is the image the UI
// draws alpha blended, so it is opaque whatever alpha the scene holds. Linear light is encoded here, once.
vec4 tonemapToDisplay(uint op, vec4 color)
{
  vec3 rgb = mix(color.rgb, vec3(0.0), isnan(color.rgb));

  return vec4(displayColor(tonemap(op, rgb)), 1.0);
}
