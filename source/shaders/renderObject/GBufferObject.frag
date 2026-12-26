#version 450
#extension GL_GOOGLE_include_directive : require
#include "ObjectMaterial.glsl"
#include "../common/GBufferOutput.glsl"

// The surface objects.frag lights, written instead of lit

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) in vec3 fragNormal;

void main()
{
  vec3 texColor;
  vec3 specColor;
  sampleObjectMaterial(fragTexCoord, texColor, specColor);

  writeGBuffer(velocityFromClip(currentClip, previousClip), texColor, specColor, normalize(fragNormal));
}
