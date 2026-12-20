// Mirrored in C++ by renderingManager/Exposure.h and PostProcess.h (the headless check "exposure" reads the defines)
#define TONEMAP_CLAMP 0u
#define TONEMAP_REINHARD 1u
#define TONEMAP_ACES_FITTED 2u
#define TONEMAP_KHRONOS_PBR_NEUTRAL 3u

// Colors past what a half float holds are brought back so no operator divides infinity by infinity
#define TONEMAP_MAX_INPUT 65504.0
#define NEUTRAL_START_COMPRESSION 0.76
#define NEUTRAL_DESATURATION 0.15

// Narkowicz 2015, a fit of the ACES curve
vec3 tonemapAcesFitted(vec3 x)
{
  return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

// The Khronos PBR Neutral operator
vec3 tonemapKhronosPbrNeutral(vec3 color)
{
  float lowest = min(color.r, min(color.g, color.b));
  float offset = lowest < 0.08 ? lowest - 6.25 * lowest * lowest : 0.04;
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
