#version 450
#extension GL_GOOGLE_include_directive : require
#include "FoliageShading.glsl"

// Shared by every foliage kind's raster pipeline (FoliagePipeline)
layout(set = 0, binding = 1) uniform sampler2D leafTexture;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec3 fragPos;

layout(location = 0) out vec4 outColor;

void main()
{
  const vec4 texColor = texture(leafTexture, fragTexCoord);

  // The rest blend and set coverage by their alpha
  if (texColor.a < FOLIAGE_DISCARD_ALPHA)
  {
    discard;
  }

  outColor = vec4(foliageLighting(texColor.rgb, fragPos), texColor.a);
}
