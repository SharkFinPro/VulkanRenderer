#include "ObjectMaterial.glsl"
#include "../common/GBufferOutput.glsl"
#include "../common/TwoSided.glsl"

// The surface objects.frag lights, written instead of lit

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) in vec3 fragNormal;
#ifdef VKE_GBUFFER_REFLECTIVITY
layout(location = 4) flat in float fragReflectivity;
#endif

void main()
{
  vec3 texColor;
  vec3 specColor;
  sampleObjectMaterial(fragTexCoord, texColor, specColor);

  writeGBuffer(velocityFromClip(currentClip, previousClip), texColor, specColor,
               normalize(twoSidedFragmentNormal(fragNormal)));
#ifdef VKE_GBUFFER_REFLECTIVITY
  // The specular color's alpha, which deferred lighting does not read
  outSpecular.a = fragReflectivity;
#endif
}
