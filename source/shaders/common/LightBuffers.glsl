#ifndef VKE_LIGHT_BUFFERS_GLSL
#define VKE_LIGHT_BUFFERS_GLSL

// The frame's lights, for the shaders that bind the lighting set at set 1. The includer includes Lighting.glsl first.

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 6) readonly buffer DirectionalLights {
  DirectionalLight directionalLights[];
};

#endif
