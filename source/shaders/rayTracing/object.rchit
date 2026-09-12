#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier  : require
#include "../common/Lighting.glsl"
#include "../common/PBR.glsl"
#include "../common/Shadows.glsl"
#include "../common/VertexData.glsl"

struct RayPayload {
  vec3 color;
  int depth;
};

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

layout(location = 1) rayPayloadEXT bool isShadowed;

hitAttributeEXT vec2 barycentrics;

// Must mirror vke::MeshInfo in RayTracer.h, read with scalar block layout.
struct MeshInfo {
  uint vertexOffset;
  uint indexOffset;
  uint baseColorIndex;
  uint normalIndex;
  uint ormIndex;
  uint skinLutIndex;
  float metallicFactor;
  float roughnessFactor;
  vec4 baseColorFactor;
  float subsurfaceStrength;
  float reflectivity;
  float refractivity;
  float indexOfRefraction;
};

layout(binding = 3, set = 0) readonly buffer VertexBuffer {
  Vertex vertices[];
};

layout(binding = 4, set = 0) readonly buffer IndexBuffer {
  uint indices[];
};

layout(binding = 5, set = 0) readonly buffer MeshInfoBuffer {
  MeshInfo meshInfos[];
};

layout(binding = 7, set = 0) uniform sampler2D textures[];

layout(set = 1, binding = 0) uniform PointLightsMetadata {
  int numPointLights;
  int numSpotLights;
};

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 3) uniform Camera {
  vec3 position;
} camera;

// How much of the light's disc this point can see. Declared here rather than in
// Shadows.glsl because it needs the scene's acceleration structure and the
// shadow payload, both of which are this shader's own bindings.
//
// A single ray gives a binary answer and therefore a hard edge. Spreading the
// rays over the light's area instead makes the penumbra a property of the light,
// which is what the rasterised path's filter disc is imitating -- except that
// here it comes out right for free at every distance.
float lightVisibility(vec3 position, vec3 lightPosition, float rotation)
{
  vec3 u, v;
  shadowBasis(lightPosition - position, u, v);

  float visible = 0.0;

  for (int s = 0; s < SHADOW_RAY_SAMPLES; s++)
  {
    vec2 disc = shadowDiscOffset(s, SHADOW_RAY_SAMPLES, rotation) * SHADOW_LIGHT_RADIUS;

    vec3 toSample = lightPosition + u * disc.x + v * disc.y - position;
    float sampleDistance = length(toSample);

    isShadowed = true;
    traceRayEXT(
      tlas,
      gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
      0xFF,
      0,
      0,
      1,
      position,
      0.001,
      toSample / sampleDistance,
      sampleDistance - 0.001,
      1
    );

    visible += isShadowed ? 0.0 : 1.0;
  }

  return visible / float(SHADOW_RAY_SAMPLES);
}

void main()
{
  vec3 bary = vec3(1.0 - barycentrics.x - barycentrics.y,
  barycentrics.x,
  barycentrics.y);

  MeshInfo info = meshInfos[gl_InstanceCustomIndexEXT];

  uint i0 = indices[info.indexOffset + gl_PrimitiveID * 3 + 0];
  uint i1 = indices[info.indexOffset + gl_PrimitiveID * 3 + 1];
  uint i2 = indices[info.indexOffset + gl_PrimitiveID * 3 + 2];

  Vertex v0 = vertices[info.vertexOffset + i0];
  Vertex v1 = vertices[info.vertexOffset + i1];
  Vertex v2 = vertices[info.vertexOffset + i2];

  vec3 normal = normalize(bary.x * v0.normal   + bary.y * v1.normal   + bary.z * v2.normal);
  vec2 texCoord = bary.x * v0.texCoord + bary.y * v1.texCoord + bary.z * v2.texCoord;

  vec4 tangent = bary.x * v0.tangent + bary.y * v1.tangent + bary.z * v2.tangent;
  float bakedOcclusion = bary.x * v0.occlusion + bary.y * v1.occlusion + bary.z * v2.occlusion;

  // Same material interpretation as the raster path: base colour is authored in
  // sRGB and has to be decoded, and the "specular" slot is really the glTF
  // occlusion/roughness/metallic packing.
  vec3 albedo = toLinear(texture(textures[nonuniformEXT(info.baseColorIndex)], texCoord).rgb)
              * toLinear(info.baseColorFactor.rgb);

  vec3 orm = texture(textures[nonuniformEXT(info.ormIndex)], texCoord).rgb;
  float roughness = clamp(orm.g * info.roughnessFactor, 0.04, 1.0);
  float metallic = clamp(orm.b * info.metallicFactor, 0.0, 1.0);
  float occlusion = orm.r * clamp(bakedOcclusion, 0.0, 1.0);

  vec3 localPos = bary.x * v0.pos + bary.y * v1.pos + bary.z * v2.pos;
  vec3 fragPos = vec3(gl_ObjectToWorldEXT * vec4(localPos, 1.0));

  vec3 fragNormal = normalize(normal * mat3(gl_WorldToObjectEXT));

  // Normal mapping, which this path previously had none of -- the single
  // biggest reason it read as smooth plastic beside the raster view.
  vec3 worldTangent = normalize(mat3(gl_ObjectToWorldEXT) * tangent.xyz);

  fragNormal = applyNormalMap(texture(textures[nonuniformEXT(info.normalIndex)], texCoord).rgb,
                              fragNormal, vec4(worldTangent, tangent.w));

  vec3 view = normalize(camera.position - fragPos);
  vec3 ambient = iblAmbient(fragNormal, view, albedo, metallic, roughness) * occlusion;

  // Ray tracing stages have no screen-space derivatives, so the curvature that
  // selects a row of the skin lookup cannot be measured as the fragment shader
  // measures it. A fixed mid-range value stands in: light still wraps past the
  // terminator and reddens, it just does not tighten on small features.
  const float RT_SKIN_CURVATURE = 0.21;

  // One rotation for the whole hit, reused by every light -- the same trick
  // Pbr.frag uses, and for the same reason: it costs nothing and keeps the
  // dither from correlating between lights.
  float shadowAngle = shadowRotation(vec2(gl_LaunchIDEXT.xy));

  // Linear, un-tonemapped radiance. The raygen shader tonemaps once at the end
  // rather than each hit doing it, or a reflection would be tonemapped twice.
  vec3 result = vec3(0);
  for (int i = 0; i < numPointLights; i++)
  {
    PointLight light = pointLights[i];

    float visibility = lightVisibility(fragPos, light.position, shadowAngle);

    result += light.ambient * light.color * ambient;

    if (visibility > 0.0)
    {
      vec3 L = normalize(light.position - fragPos);

      result += visibility * pbrDirectSkin(fragNormal, view, L, light.color * light.diffuse,
                                           albedo, metallic, roughness,
                                           texture(textures[nonuniformEXT(info.skinLutIndex)],
                                                   skinLutCoord(fragNormal, L, RT_SKIN_CURVATURE)).rgb,
                                           info.subsurfaceStrength);
    }
  }

  for (int i = 0; i < numSpotLights; i++)
  {
    SpotLight light = spotLights[i];

    float visibility = lightVisibility(fragPos, light.position, shadowAngle);

    result += light.ambient * light.color * ambient;

    if (visibility > 0.0 && isInSpotlight(light, fragPos))
    {
      vec3 L = normalize(light.position - fragPos);

      result += visibility * pbrDirectSkin(fragNormal, view, L, light.color * light.diffuse,
                                           albedo, metallic, roughness,
                                           texture(textures[nonuniformEXT(info.skinLutIndex)],
                                                   skinLutCoord(fragNormal, L, RT_SKIN_CURVATURE)).rgb,
                                           info.subsurfaceStrength);
    }
  }

  int MAX_DEPTH = 5;

  int currentDepth = payload.depth;

  if (info.reflectivity > 0.0 && currentDepth < MAX_DEPTH)
  {
    vec3 reflectDir = reflect(gl_WorldRayDirectionEXT, fragNormal);

    payload.depth = currentDepth + 1;
    traceRayEXT(
      tlas,
      gl_RayFlagsOpaqueEXT | gl_RayFlagsCullBackFacingTrianglesEXT,
      0xFF,
      0,
      0,
      0,
      fragPos,
      0.1,
      reflectDir,
      10000.0,
      0
    );

    result = mix(result, payload.color, info.reflectivity);
  }

  if (info.refractivity > 0.0 && currentDepth < MAX_DEPTH)
  {
    float eta = gl_HitKindEXT == gl_HitKindFrontFacingTriangleEXT
                ? (1.0 / info.indexOfRefraction)   // entering the object
                : info.indexOfRefraction;          // exiting the object

    vec3 refractNormal = gl_HitKindEXT == gl_HitKindFrontFacingTriangleEXT ? fragNormal : -fragNormal;

    vec3 refractDir = refract(gl_WorldRayDirectionEXT, refractNormal, eta);

    if (length(refractDir) < 0.001)
    {
      refractDir = reflect(gl_WorldRayDirectionEXT, refractNormal);
    }

    payload.depth = currentDepth + 1;
    traceRayEXT(
      tlas,
      gl_RayFlagsOpaqueEXT | gl_RayFlagsCullBackFacingTrianglesEXT,
      0xFF,
      0,
      0,
      0,
      fragPos,
      0.01,
      refractDir,
      10000.0,
      0
    );

    result = mix(result, payload.color, info.refractivity);
  }

  payload.color = result;
  payload.depth = currentDepth;
}