#ifndef VKE_HIT_LIGHTS_GLSL
#define VKE_HIT_LIGHTS_GLSL

// The point and spot lights of a ray hit, shared by the closest hit shaders. A hit can lie anywhere, so the light tiles
// do not serve it. While neither type has more lights than there are cull entries (lightsFitCullEntries), a shader
// takes the lights by their index, testing the entries or every light; past that the lights come from the light
// hierarchy (common/LightHierarchy.glsl):
//
//   LightTypeWalk walk = startHitLights(spot);
//   for (int i = nextHitLight(walk, position); i >= 0; i = nextHitLight(walk, position))
//
// which gives every light that reaches the position, and no invocation the light of another. The includer enables
// GL_EXT_buffer_reference and GL_EXT_buffer_reference_uvec2, and includes ../common/Lighting.glsl. A hit takes only the
// lights of the view it is traced for (litAtHit).
#include "../common/LightHierarchy.glsl"

const int lightCulls = 64; // s_lightCulls

// LightMetadataUniform (lights/LightUniforms.h). The cull arrays hold each light's position (xyz) and squared range (w)
// packed, for testing every light from the constant cache: traced frames take longer when a hit reads them from a
// storage buffer instead, and longer still when it walks the hierarchy for so few.
layout(set = 1, binding = 0) uniform PointLightsMetadata {
  int numPointLights;
  int numSpotLights;
  int numDirectionalLights;
  int metadataPadding;
  uvec2 lightHierarchyAddress; // 0 when the frame has no hierarchy, and every count below with it
  uint pointLightNodes;
  uint spotLightNodes;
  uint rangelessPointLights;
  uint rangelessSpotLights;
  uvec2 lightHierarchyPadding;
  vec4 pointLightCull[64];
  vec4 spotLightCull[64];
};

// CameraUniform (lights/LightUniforms.h), recorded for each view. Named apart from the ray tracing camera block.
layout(set = 1, binding = 3) uniform ViewCamera {
  vec3 position;
  uint lightTileBase;
  uint shadowFilterSamples;
  uint specularHighlights;
  uint viewMask;
  uint padding;
} viewCamera;

// An includer that knows when no light is left out of a view defines this, and the tests below compile away
#ifndef VKE_MASKED_LIGHTS
#define VKE_MASKED_LIGHTS true
#endif

bool litAtHit(uint lightViewMask)
{
  return !VKE_MASKED_LIGHTS || lightsView(lightViewMask, viewCamera.viewMask);
}

// The cull mask of a shadow ray toward the light; without masked lights every one is bit 7 (s_shadowCasterInstanceMask)
uint hitShadowCullMask(int shadowMapIndex)
{
  return VKE_MASKED_LIGHTS ? shadowCullMaskOf(shadowMapIndex) : 0x80u;
}

bool lightsFitCullEntries()
{
  return numPointLights <= lightCulls && numSpotLights <= lightCulls;
}

LightTypeWalk startHitLights(bool spot)
{
  return startLightTypeWalk(pointLightNodes, spotLightNodes, rangelessPointLights, rangelessSpotLights, spot);
}

int nextHitLight(inout LightTypeWalk walk, vec3 position)
{
  return nextLightOfType(LightNodes(lightHierarchyAddress), LightWords(lightHierarchyAddress), pointLightNodes,
                         spotLightNodes, rangelessPointLights, walk, position);
}

#endif
