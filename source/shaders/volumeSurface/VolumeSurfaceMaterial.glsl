// The surface of a volume surface fragment, as the forward and the G-buffer fragment shaders read it: the palette
// (set 1) sampled triplanar and blended by the vertex weights, and the normal of the side in view.
#include "../common/VolumeMaterial.glsl"

layout(set = 1, binding = 0) uniform sampler2DArray albedoArray;
layout(set = 1, binding = 1) uniform sampler2DArray specularArray;

layout(set = 1, binding = 2) uniform VolumePalette
{
  vec4 textureScales[maxVolumeMaterials];
  uint materialCount;
} palette;

// Call from uniform control flow: it takes the derivatives of position
void sampleVolumeMaterial(vec3 position, vec3 shadingNormal, uvec4 materials, vec4 weights,
                          out vec3 albedo, out vec3 specColor)
{
  // Before any branch, so the derivatives are well defined; the sampling below uses explicit gradients
  const vec3 dPdx = dFdx(position);
  const vec3 dPdy = dFdy(position);

  const vec3 axisWeights = triplanarWeights(normalize(shadingNormal));

  albedo = vec3(0.0);
  specColor = vec3(0.0);
  float totalWeight = 0.0;

  for (int slot = 0; slot < 4; slot++)
  {
    const float materialWeight = weights[slot];
    if (materialWeight <= 0.0)
    {
      continue;
    }

    const float layer = float(materials[slot] % palette.materialCount);
    const float scale = palette.textureScales[int(layer)].x;

    for (int axis = 0; axis < 3; axis++)
    {
      if (axisWeights[axis] <= 0.0)
      {
        continue;
      }

      const vec2 uv = projectAxis(axis, position) * scale;
      const vec2 gradX = projectAxis(axis, dPdx) * scale;
      const vec2 gradY = projectAxis(axis, dPdy) * scale;
      const float weight = materialWeight * axisWeights[axis];

      albedo += weight * textureGrad(albedoArray, vec3(uv, layer), gradX, gradY).rgb;
      specColor += weight * textureGrad(specularArray, vec3(uv, layer), gradX, gradY).rgb;
    }

    totalWeight += materialWeight;
  }

  // A vertex with no weight at all (not produced by the extractor) falls back to white
  albedo = totalWeight > 0.0 ? albedo / totalWeight : vec3(1.0);
  specColor = totalWeight > 0.0 ? specColor / totalWeight : vec3(1.0);
}

// Drawn double-sided, so a back face (the surface seen from inside the solid) is lit as its other side. Which side is
// in view is the rasterizer's to say: the meshes wind consistently, outward faces front. Judging it from the shading
// normal instead misfires where that normal leans away from the camera on a face that is in front of it (a thin lip,
// whose interpolated normals bend around it): the normal was flipped to face away from every light, which left a line
// of ambient-only, nearly black pixels along the lip.
vec3 volumeShadingNormal(vec3 shadingNormal)
{
  const vec3 normal = normalize(shadingNormal);

  return gl_FrontFacing ? normal : -normal;
}
