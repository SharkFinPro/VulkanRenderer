#ifndef VKE_SKY_GLSL
#define VKE_SKY_GLSL

#include "SkyModel.glsl"

// The sky of the view being drawn, in set 0: binding 7 of the ray tracing set, or what the includer defines
#ifndef VKE_SKY_BINDING
#define VKE_SKY_BINDING 7
#endif

layout(std140, set = 0, binding = VKE_SKY_BINDING) uniform SkyUniform {
  SkyParams sky;
};

// The background for rays that hit nothing; the ray tracing shaders and the raster sky pass both use it.
vec3 skyColor(vec3 direction)
{
  return skyRadiance(sky, direction);
}

#endif
