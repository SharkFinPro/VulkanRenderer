#include "ObjectMaterial.glsl"
#include "../common/GBufferOutput.glsl"
#include "../common/TwoSided.glsl"
#include "../common/AlphaCutoff.glsl"
#ifdef VKE_GBUFFER_REFLECTIVITY
#include "../common/LodError.glsl"
#endif

// The surface objects.frag lights, written instead of lit

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) in vec3 fragNormal;
#ifdef VKE_GBUFFER_REFLECTIVITY
layout(location = 4) flat in float fragReflectivity;
layout(location = 6) flat in float fragLodError;
#endif
layout(location = 5) flat in float fragAlphaCutoff;

void main()
{
  vec3 texColor;
  vec3 specColor;
  sampleObjectMaterial(fragTexCoord, texColor, specColor);

  // As objects.frag cuts it out
  if (isAlphaCutout && texture(texSampler, fragTexCoord).a < fragAlphaCutoff)
  {
    discard;
  }

  writeGBuffer(velocityFromClip(currentClip, previousClip), texColor, specColor,
               normalize(twoSidedFragmentNormal(fragNormal)));
#ifdef VKE_GBUFFER_REFLECTIVITY
  // The specular color's alpha, which deferred lighting does not read
  outSpecular.a = fragReflectivity;
  // Over the view depth, a share of half the view's height
  outColor.a = encodeLodError(fragLodError * gl_FragCoord.w);
#endif
}
