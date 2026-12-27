#version 450
#extension GL_GOOGLE_include_directive : require
#include "VolumeSurfaceMaterial.glsl"
#include "../common/GBufferOutput.glsl"

// The surface VolumeSurface.frag lights, written instead of lit

layout(location = 0) in vec4 currentClip;
layout(location = 1) in vec4 previousClip;
layout(location = 2) in vec3 fragPos;
layout(location = 3) in vec3 fragNormal;
layout(location = 4) flat in uvec4 fragMaterials;
layout(location = 5) in vec4 fragWeights;

void main()
{
  vec3 albedo;
  vec3 specColor;
  sampleVolumeMaterial(fragPos, fragNormal, fragMaterials, fragWeights, albedo, specColor);

  writeGBuffer(velocityFromClip(currentClip, previousClip), albedo, specColor, volumeShadingNormal(fragNormal));
  // What a traced view reads besides: any color alpha from 0.5 marks a surface, and this one tells a volume surface,
  // whose shadow rays start off it. The specular alpha is the reflectivity.
  outColor.a = 0.75;
  outSpecular.a = 0.0;
}
