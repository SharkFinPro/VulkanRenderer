#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_control_flow_attributes : require
#extension GL_KHR_shader_subgroup_arithmetic : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_nonuniform_qualifier  : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "../common/Lighting.glsl"
#include "../common/Sky.glsl"
#include "InstanceMasks.glsl"
#include "RayCone.glsl"
#include "RayPayload.glsl"
#include "RayRecursion.glsl"
#include "Refraction.glsl"
#include "CloudDensity.glsl"
#include "CloudMarch.glsl"
#include "CloudShadow.glsl"

layout(binding = 0, set = 0) uniform accelerationStructureEXT tlas;

layout(location = 0) rayPayloadInEXT RayPayload payload;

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

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 6) readonly buffer DirectionalLights {
  DirectionalLight directionalLights[];
};

// Whether anything that casts traced shadows (instance mask bit shadowCasterMask) lies along the ray, as an inline ray
// query rather than a traced ray: no miss shader or payload, and no call, so the values this shader keeps across a
// shadow test stay in registers instead of being saved to and restored from local memory around it. Every instance with
// that bit is opaque (foliage, the one that is not, casts no traced shadow), so the query forces opaque and has no
// candidates to resolve. Past the recursion limit no solid shadows anything, as for a traced shadow ray.
bool isOccludedRay(int depth, vec3 origin, vec3 direction, float tMax)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, shadowCasterMask,
                        origin, 0.001, direction, tMax);

  while (rayQueryProceedEXT(query))
  {
  }

  return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// A directional light has no position: the ray along the light vector has no end
bool isOccludedAlongDirection(int depth, vec3 fragPos, vec3 toLight)
{
  return isOccludedRay(depth, fragPos, toLight, 1.0e30);
}

// A positional light: L is the unit vector from the fragment toward the light, lightDist the distance to it
bool isOccluded(int depth, vec3 fragPos, vec3 L, float lightDist)
{
  return isOccludedRay(depth, fragPos, L, lightDist - 0.001);
}

// The share of a positional light that reaches the fragment: none behind a solid, else what the cloud lets through
float litFraction(int depth, vec3 fragPos, vec3 L, float lightDist)
{
  return isOccluded(depth, fragPos, L, lightDist) ? 0.0 : cloudTransmittance(fragPos, L, lightDist);
}

// The same for a directional light
float litFractionAlongDirection(int depth, vec3 fragPos, vec3 toLight)
{
  return isOccludedAlongDirection(depth, fragPos, toLight) ? 0.0 : cloudTransmittance(fragPos, toLight, 1.0e30);
}

// A light that can add less than this to a channel (of 1) is lit without a shadow test: a traversal costs far more than
// an error below half of an 8-bit step, which is all the test could change. The bound is the light's strength times the
// brightest the diffuse and the specular terms get (the texture and specular map values are at most 1).
const float minShadowedContribution = 1.0 / 512.0;

bool isShadowWorthTesting(float attenuation, vec3 lightColor, float diffuse, float specular)
{
  return attenuation * max(lightColor.r, max(lightColor.g, lightColor.b)) * (diffuse + specular) >= minShadowedContribution;
}

// The shading of one light that reaches the fragment, from fields read out of the light buffer. attenuation is 1 for a
// light without a directional falloff, lit the share of the light that no shadow takes.
vec3 shadeLight(vec3 L, vec3 lightColor, float ambient, float diffuse, float specular, float attenuation, float lit,
                vec3 texColor, vec3 specColor, vec3 normal, vec3 fragPos)
{
  vec3 a = getStandardAmbient(ambient, texColor);
  vec3 d = getDiffuseFromDirection(L, diffuse, normal, texColor);
  // The viewer of a hit is the ray's origin: the camera for a primary ray, else the surface that sent it
  vec3 s = getSpecularFromDirection(L, specular, gl_WorldRayOriginEXT, fragPos, normal, 32.0) * specColor;

  return combineLight(a, d, s, lit, lightColor, attenuation);
}

// What the point and spot lights shade: the hit, and the level it runs at
struct Surface {
  int depth;
  vec3 position;
  vec3 normal;
  vec3 color;
  vec3 specular;
};

// What one point light adds at the surface
vec3 shadePointLight(int i, Surface surface)
{
  const int depth = surface.depth;
  const vec3 fragPos = surface.position;
  const vec3 fragNormal = surface.normal;
  const vec3 texColor = surface.color;
  const vec3 specColor = surface.specular;

  vec3 lightPosition = pointLights[i].position;

  float attenuation = lightAttenuation(pointLights[i].range, lightPosition, fragPos);
  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  vec3 lightColor = pointLights[i].color;
  float ambient = pointLights[i].ambient;

  vec3 toLight = lightPosition - fragPos;
  float lightDist = length(toLight);
  vec3 L = toLight / lightDist;

  float diffuse = pointLights[i].diffuse;
  float specular = pointLights[i].specular;

  float lit = 0.0;
  if (dot(fragNormal, L) > 0.0)
  {
    lit = pointLights[i].shadowMapIndex != noShadowsIndex &&
          isShadowWorthTesting(attenuation, lightColor, diffuse, specular)
          ? litFraction(depth, fragPos, L, lightDist)
          : 1.0;
  }

  if (lit > 0.0)
  {
    return shadeLight(L, lightColor, ambient, diffuse, specular, attenuation, lit,
                      texColor, specColor, fragNormal, fragPos);
  }
  else
  {
    return ambientLight(ambient, texColor, lightColor, attenuation);
  }
}

// What one spot light adds at the surface
vec3 shadeSpotLight(int i, Surface surface)
{
  const int depth = surface.depth;
  const vec3 fragPos = surface.position;
  const vec3 fragNormal = surface.normal;
  const vec3 texColor = surface.color;
  const vec3 specColor = surface.specular;

  vec3 lightPosition = spotLights[i].position;

  float attenuation = lightAttenuation(spotLights[i].range, lightPosition, fragPos);
  if (attenuation <= 0.0)
  {
    return vec3(0);
  }

  vec3 lightColor = spotLights[i].color;
  float ambient = spotLights[i].ambient;

  vec3 toLight = lightPosition - fragPos;
  float lightDist = length(toLight);
  vec3 L = toLight / lightDist;

  if (dot(fragNormal, L) <= 0.0)
  {
    return ambientLight(ambient, texColor, lightColor, attenuation);
  }

  // Outside the cone the light adds only ambient, so no shadow ray is needed to know that
  if (dot(-L, normalize(spotLights[i].direction)) < cos(spotLights[i].coneAngle))
  {
    return ambientLight(ambient, texColor, lightColor, attenuation);
  }

  float diffuse = spotLights[i].diffuse;
  float specular = spotLights[i].specular;

  const float lit = spotLights[i].shadowMapIndex != noShadowsIndex &&
                    isShadowWorthTesting(attenuation, lightColor, diffuse, specular)
                    ? litFraction(depth, fragPos, L, lightDist)
                    : 1.0;

  if (lit > 0.0)
  {
    return shadeLight(L, lightColor, ambient, diffuse, specular, attenuation, lit,
                      texColor, specColor, fragNormal, fragPos);
  }
  else
  {
    return ambientLight(ambient, texColor, lightColor, attenuation);
  }
}

#include "HitLights.glsl"

// What the hierarchy's lights of one type add. Each invocation walks the tree on its own, and shades its next light
// once no other invocation of the subgroup has one earlier in the walk, so nearby hits trace their shadow rays toward
// the same light together, as the loops over the cull masks do. Whichever invocations of the subgroup are here,
// each is given all of its own lights.
vec3 shadeHierarchyLights(bool spot, Surface surface)
{
  vec3 result = vec3(0);
  LightTypeWalk walk = startHitLights(spot);
  int i = nextHitLight(walk, surface.position);

  for (uint first = subgroupMin(walk.place); first != 0xFFFFFFFFu; first = subgroupMin(walk.place))
  {
    if (walk.place == first)
    {
      result += spot ? shadeSpotLight(i, surface) : shadePointLight(i, surface);
      i = nextHitLight(walk, surface.position);
    }
  }

  return result;
}

// Whether bit i of mask, of one bit per light in two words, is set
bool reachesLight(uvec2 mask, int i)
{
  return ((i < 32 ? mask.x : mask.y) & (1u << (i & 31))) != 0u;
}

// The next set bit of mask, cleared; -1 when none is left
int popLight(inout uvec2 mask)
{
  if (mask.x != 0u)
  {
    int i = findLSB(mask.x);
    mask.x &= mask.x - 1u;
    return i;
  }

  if (mask.y != 0u)
  {
    int i = 32 + findLSB(mask.y);
    mask.y &= mask.y - 1u;
    return i;
  }

  return -1;
}

// Whether a light (cull entry: position, squared range) lights pos: lightAttenuation is above 0 exactly inside the range,
// so the test is the sphere alone, without the falloff's divide. LightingManager.cpp gives a light without a range the
// largest float, and an unused entry 0, which nothing is closer than. pos is the point along the ray (not the
// interpolated fragment position the light is then shaded at), so the range gets a little slack: the exact
// lightAttenuation test follows for each light this lets through.
bool reaches(vec4 cull, vec3 pos)
{
  vec3 toLight = cull.xyz - pos;

  return dot(toLight, toLight) < cull.w * lightLeafSlack;
}

// Which lights reach pos, one bit per light, tested with no branch and no trace. Run on its own, the tests are
// independent loads the GPU keeps in flight together, where a loop that traces a shadow ray for the lights it keeps
// pays a memory round trip per light and saves its live values across every trace. The shading loops then visit only
// the set bits. This is a cull: a light lit by almost nothing at its range edge may be dropped.
//
// The arrays are read at constant indices: a chunk of 16 is unrolled with its base a literal at every call, so each
// entry is a constant-bank operand of the test rather than a load at an index computed in the shader, which waited on
// a short scoreboard per entry. Chunks past the light count are skipped (the count is the same for the whole draw);
// entries inside the last chunk past the count are zero and reach nowhere.
uint pointLightsChunk(int base, vec3 pos)
{
  uint bits = 0u;

  [[unroll]]
  for (int k = 0; k < 16; k++)
  {
    bits |= reaches(pointLightCull[base + k], pos) ? (1u << k) : 0u;
  }

  return bits;
}

uint spotLightsChunk(int base, vec3 pos)
{
  uint bits = 0u;

  [[unroll]]
  for (int k = 0; k < 16; k++)
  {
    bits |= reaches(spotLightCull[base + k], pos) ? (1u << k) : 0u;
  }

  return bits;
}

uvec2 pointLightsInRange(vec3 pos)
{
  uvec2 mask = uvec2(pointLightsChunk(0, pos), 0u);

  if (numPointLights > 16)
  {
    mask.x |= pointLightsChunk(16, pos) << 16;
  }

  if (numPointLights > 32)
  {
    mask.y = pointLightsChunk(32, pos);
  }

  if (numPointLights > 48)
  {
    mask.y |= pointLightsChunk(48, pos) << 16;
  }

  return mask;
}

uvec2 spotLightsInRange(vec3 pos)
{
  uvec2 mask = uvec2(spotLightsChunk(0, pos), 0u);

  if (numSpotLights > 16)
  {
    mask.x |= spotLightsChunk(16, pos) << 16;
  }

  if (numSpotLights > 32)
  {
    mask.y = spotLightsChunk(32, pos);
  }

  if (numSpotLights > 48)
  {
    mask.y |= spotLightsChunk(48, pos) << 16;
  }

  return mask;
}

// Whether a surface touches the glass where the ray leaves it. The two are in one plane, so which of them the ray hit is
// down to rounding: this lets the ray find the other surface either way. Foliage, the only geometry that is not opaque,
// does not count.
bool isTouched(int depth, vec3 position)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas,
                        gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsCullBackFacingTrianglesEXT | gl_RayFlagsCullNoOpaqueEXT,
                        payload.cullMask, position - gl_WorldRayDirectionEXT * glassRayOffset, 0.0,
                        gl_WorldRayDirectionEXT, 2.0 * glassRayOffset);

  while (rayQueryProceedEXT(query))
  {
  }

  return rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// Traces on from a glass surface into payload.color; the sky stands in past the recursion limit. coneWidth is the ray
// cone's width at the surface.
void traceThroughGlass(int depth, vec3 position, float coneWidth, Bend bend)
{
  if (!canTraceFrom(depth))
  {
    payload.color = skyColor(bend.direction);
    return;
  }

  payload.depth = depth + 1;
  payload.coneWidth = coneWidth;
  traceRayEXT(
    tlas,
    bend.insideGlass ? gl_RayFlagsNoneEXT : gl_RayFlagsCullBackFacingTrianglesEXT,
    payload.cullMask,
    0,
    0,
    0,
    glassRayOrigin(position, gl_WorldRayDirectionEXT, bend),
    0.0,
    bend.direction,
    10000.0,
    0
  );
}

void main()
{
  // The level this hit runs at, read before any trace below changes the payload
  const int depth = payload.depth;
  // The cone's width at the hit, also read now: it is the width where the secondary rays start
  const float hitWidth = coneWidthAt(payload.coneWidth, payload.coneSpread, gl_HitTEXT);

  vec3 bary = vec3(1.0 - barycentrics.x - barycentrics.y,
  barycentrics.x,
  barycentrics.y);

  MeshInfo info = meshInfos[gl_InstanceCustomIndexEXT];

  // The lights that reach the hit, found while the load above is in flight. The hit point from the ray is only for
  // this cull; the shading below uses the interpolated position and drops a light that does not reach it.
  const bool culled = lightsFitCullEntries();
  const vec3 cullPos = gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * gl_HitTEXT;
  const uvec2 pointMask = culled ? pointLightsInRange(cullPos) : uvec2(0u);
  const uvec2 spotMask = culled ? spotLightsInRange(cullPos) : uvec2(0u);

  // The light loops below step through every light any invocation of the subgroup reaches, in the same order, and an
  // invocation does nothing for a light it does not reach. Nearby hits then trace their shadow rays toward the same
  // light together, which are nearly the same ray, so the traversal finds its nodes in cache; and the light data is
  // read at one address for the subgroup.
  uvec2 pointToVisit = uvec2(subgroupOr(pointMask.x), subgroupOr(pointMask.y));
  uvec2 spotToVisit = uvec2(subgroupOr(spotMask.x), subgroupOr(spotMask.y));

  uint i0 = indices[info.indexOffset + gl_PrimitiveID * 3 + 0];
  uint i1 = indices[info.indexOffset + gl_PrimitiveID * 3 + 1];
  uint i2 = indices[info.indexOffset + gl_PrimitiveID * 3 + 2];

  Vertex v0 = vertices[info.vertexOffset + i0];
  Vertex v1 = vertices[info.vertexOffset + i1];
  Vertex v2 = vertices[info.vertexOffset + i2];

  vec3 normal = normalize(bary.x * v0.normal   + bary.y * v1.normal   + bary.z * v2.normal);
  vec2 texCoord = bary.x * v0.texCoord + bary.y * v1.texCoord + bary.z * v2.texCoord;

  // The pixel's footprint on the triangle, as texture gradients for the anisotropic filtering raster has
  const mat3 objectToWorld = mat3(gl_ObjectToWorldEXT);
  const vec3 edge1 = objectToWorld * (v1.pos - v0.pos);
  const vec3 edge2 = objectToWorld * (v2.pos - v0.pos);
  const vec3 faceNormal = normalize(cross(edge1, edge2));
  const vec3 across = coneAcrossAxis(gl_WorldRayDirectionEXT, faceNormal, hitWidth);
  const vec3 along = coneAlongAxis(gl_WorldRayDirectionEXT, faceNormal, hitWidth);
  const vec2 gradAcross = footprintGradient(across, edge1, edge2, v1.texCoord - v0.texCoord, v2.texCoord - v0.texCoord);
  const vec2 gradAlong = footprintGradient(along, edge1, edge2, v1.texCoord - v0.texCoord, v2.texCoord - v0.texCoord);

  vec3 texColor = textureGrad(textures[nonuniformEXT(info.textureIndex)], texCoord, gradAcross, gradAlong).rgb;
  vec3 specColor = textureGrad(textures[nonuniformEXT(info.specularIndex)], texCoord, gradAcross, gradAlong).rgb;

  vec3 localPos = bary.x * v0.pos + bary.y * v1.pos + bary.z * v2.pos;
  vec3 fragPos = vec3(gl_ObjectToWorldEXT * vec4(localPos, 1.0));

  vec3 fragNormal = normalize(normal * mat3(gl_WorldToObjectEXT));

  // Only a ray inside glass hits a back face, every other ray culls them
  if (gl_HitKindEXT == gl_HitKindBackFacingTriangleEXT)
  {
    fragNormal = -fragNormal;

    // Where the ray leaves the glass it only transmits: no lights, reflection or blend
    if (info.refractivity > 0.0)
    {
      const Bend bend = isTouched(depth, fragPos)
                        ? Bend(gl_WorldRayDirectionEXT, false)
                        : bendAtSurface(gl_WorldRayDirectionEXT, fragNormal, info.indexOfRefraction, false);
      traceThroughGlass(depth, fragPos, hitWidth, bend);

      payload.depth = depth;
      payload.hitDistance = gl_HitTEXT;
      return;
    }
  }

  const Surface surface = Surface(depth, fragPos, fragNormal, texColor, specColor);

  vec3 result = vec3(0);
  if (culled)
  {
    for (int i = popLight(pointToVisit); i >= 0; i = popLight(pointToVisit))
    {
      if (reachesLight(pointMask, i))
      {
        result += shadePointLight(i, surface);
      }
    }

    for (int i = popLight(spotToVisit); i >= 0; i = popLight(spotToVisit))
    {
      if (reachesLight(spotMask, i))
      {
        result += shadeSpotLight(i, surface);
      }
    }
  }
  else
  {
    result = shadeHierarchyLights(false, surface);
    result += shadeHierarchyLights(true, surface);
  }

  for (int i = 0; i < numDirectionalLights; i++)
  {
    vec3 direction = directionalLights[i].direction;
    float ambient = directionalLights[i].ambient;
    vec3 lightColor = directionalLights[i].color;

    float lit = 0.0;
    if (facesDirectionalLight(fragNormal, direction))
    {
      lit = directionalLights[i].shadowMapIndex != noShadowsIndex
            ? litFractionAlongDirection(depth, fragPos, -direction)
            : 1.0;
    }

    if (lit > 0.0)
    {
      result += shadeLight(-direction, lightColor, ambient, directionalLights[i].diffuse,
                           directionalLights[i].specular, 1.0, lit, texColor, specColor, fragNormal, fragPos);
    }
    else
    {
      result += ambientLight(ambient, texColor, lightColor, 1.0);
    }
  }

  if (info.reflectivity > 0.0 && canTraceFrom(depth))
  {
    vec3 reflectDir = reflect(gl_WorldRayDirectionEXT, fragNormal);

    payload.depth = depth + 1;
    payload.coneWidth = hitWidth;
    traceRayEXT(
      tlas,
      gl_RayFlagsCullBackFacingTrianglesEXT,
      payload.cullMask,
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

  if (info.refractivity > 0.0)
  {
    traceThroughGlass(depth, fragPos, hitWidth,
                      bendAtSurface(gl_WorldRayDirectionEXT, fragNormal, info.indexOfRefraction, true));

    result = mix(result, payload.color, info.refractivity);
  }

  payload.color = result;
  payload.depth = depth;
  payload.hitDistance = gl_HitTEXT;
}