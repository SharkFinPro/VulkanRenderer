// Colors in the lighting space the engine was started with (EngineConfig::Rendering::lightingSpace), which every
// pipeline sets as specialization constant 16 (pipelines/LightingSpecialization.h)
#ifndef VKE_SCENE_COLOR_GLSL
#define VKE_SCENE_COLOR_GLSL

#include "SrgbTransfer.glsl"

layout(constant_id = 16) const bool lightsInLinearSpace = false;

// An sRGB color as the scene holds it
vec3 sceneColor(vec3 srgb)
{
  return lightsInLinearSpace ? linearFromSrgb(srgb) : srgb;
}

// Display values with light past white, such as a sky's glow: each channel keeps what it has above 1, so it clips where
// it does in the display space
vec3 sceneColorPastWhite(vec3 srgb)
{
  vec3 shown = min(srgb, vec3(1.0f));

  return sceneColor(shown) + (srgb - shown);
}

// A color of the scene as the display takes it
vec3 displayColor(vec3 color)
{
  return lightsInLinearSpace ? srgbFromLinear(color) : color;
}

// Two colors of the scene mixed in display values, for a blend whose share was chosen by how it looks
vec3 mixAsDisplayed(vec3 from, vec3 to, float share)
{
  vec3 shownFrom = min(from, vec3(1.0f));
  vec3 shownTo = min(to, vec3(1.0f));

  return sceneColor(mix(displayColor(shownFrom), displayColor(shownTo), share))
         + mix(from - shownFrom, to - shownTo, share);
}

#endif
