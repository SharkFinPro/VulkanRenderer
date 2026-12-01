#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier  : require
#include "../common/Lighting.glsl"
#include "RayRecursion.glsl"

struct RayPayload {
  vec3 color;
  int depth;
  // Distance from the ray origin to the first surface hit, -1 where there is none.
  float hitDistance;
};

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

layout(location = 1) rayPayloadEXT bool isShadowed;

hitAttributeEXT vec2 barycentrics;

struct Vertex {
  vec3 pos;
  float padding1;
  vec3 normal;
  float padding2;
  vec2 texCoord;
  vec2 padding3;
};

struct MeshInfo {
  uint vertexOffset;
  uint indexOffset;
  uint textureIndex;
  uint specularIndex;
  float reflectivity;
  float refractivity;
  float indexOfRefraction;
  float padding;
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

layout(binding = 11, set = 0) uniform sampler2D textures[];

layout(set = 1, binding = 0) uniform PointLightsMetadata {
  int numPointLights;
  int numSpotLights;
  int numDirectionalLights;
};

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 6) readonly buffer DirectionalLights {
  DirectionalLight directionalLights[];
};

layout(set = 1, binding = 3) uniform Camera {
  vec3 position;
} camera;

// A directional light has no position: the ray along the light vector has no end
bool isOccludedAlongDirection(int depth, vec3 fragPos, vec3 toLight)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  isShadowed = true;
  traceRayEXT(
    tlas,
    gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
    0x02,
    0,
    0,
    1,
    fragPos,
    0.001,
    toLight,
    1.0e30,
    1
  );

  return isShadowed;
}

bool isOccluded(int depth, vec3 fragPos, vec3 lightPosition)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  vec3 toLight = lightPosition - fragPos;
  float lightDist = length(toLight);

  isShadowed = true;
  traceRayEXT(
    tlas,
    gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
    0x02,
    0,
    0,
    1,
    fragPos,
    0.001,
    normalize(toLight),
    lightDist - 0.001,
    1
  );

  return isShadowed;
}

void main()
{
  // The level this hit runs at, read before any trace below changes the payload
  const int depth = payload.depth;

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

  vec3 texColor = texture(textures[nonuniformEXT(info.textureIndex)], texCoord).rgb;
  vec3 specColor = texture(textures[nonuniformEXT(info.specularIndex)], texCoord).rgb;

  vec3 localPos = bary.x * v0.pos + bary.y * v1.pos + bary.z * v2.pos;
  vec3 fragPos = vec3(gl_ObjectToWorldEXT * vec4(localPos, 1.0));

  vec3 fragNormal = normalize(normal * mat3(gl_WorldToObjectEXT));

  vec3 result = vec3(0);
  for (int i = 0; i < numPointLights; i++)
  {
    PointLight light = pointLights[i];

    float attenuation = lightAttenuation(light.range, light.position, fragPos);
    if (attenuation <= 0.0)
    {
      continue;
    }

    if (facesLight(fragNormal, fragPos, light.position) && !isOccluded(depth, fragPos, light.position))
    {
      result += SpecularMapPointLightAffect(light, texColor, specColor, fragNormal, fragPos, camera.position, 32);
    }
    else
    {
      result += getStandardAmbient(light.ambient, texColor) * attenuation;
    }
  }

  for (int i = 0; i < numSpotLights; i++)
  {
    SpotLight light = spotLights[i];

    float attenuation = lightAttenuation(light.range, light.position, fragPos);
    if (attenuation <= 0.0)
    {
      continue;
    }

    if (facesLight(fragNormal, fragPos, light.position) && !isOccluded(depth, fragPos, light.position))
    {
      result += SpecularMapSpotLightAffect(light, texColor, specColor, fragNormal, fragPos, camera.position, 32);
    }
    else
    {
      result += getStandardAmbient(light.ambient, texColor) * attenuation;
    }
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    DirectionalLight light = directionalLights[i];

    if (facesDirectionalLight(fragNormal, light.direction) && !isOccludedAlongDirection(depth, fragPos, -light.direction))
    {
      result += SpecularMapDirectionalLightAffect(light, texColor, specColor, fragNormal, fragPos, camera.position, 32);
    }
    else
    {
      result += getStandardAmbient(light.ambient, texColor);
    }
  }

  if (info.reflectivity > 0.0 && canTraceFrom(depth))
  {
    vec3 reflectDir = reflect(gl_WorldRayDirectionEXT, fragNormal);

    payload.depth = depth + 1;
    traceRayEXT(
      tlas,
      gl_RayFlagsCullBackFacingTrianglesEXT,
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

  if (info.refractivity > 0.0 && canTraceFrom(depth))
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

    payload.depth = depth + 1;
    traceRayEXT(
      tlas,
      gl_RayFlagsCullBackFacingTrianglesEXT,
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
  payload.depth = depth;
  payload.hitDistance = gl_HitTEXT;
}