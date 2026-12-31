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

// A color of the scene as the display takes it
vec3 displayColor(vec3 color)
{
  return lightsInLinearSpace ? srgbFromLinear(color) : color;
}

#endif
