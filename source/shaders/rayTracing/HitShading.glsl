#ifndef VKE_HIT_SHADING_GLSL
#define VKE_HIT_SHADING_GLSL

// The lighting of a traced surface, with shadows from ray queries, shared by the object closest hit shader and the ray
// query shading (RayQueryShading.glsl), so both light alike. Before the include, the includer declares the acceleration
// structure tlas and cloudTransmittance(origin, toLight, lightDistance), includes ../common/Lighting.glsl,
// InstanceMasks.glsl and RayRecursion.glsl, and enables GL_EXT_ray_query, GL_EXT_control_flow_attributes,
// GL_KHR_shader_subgroup_arithmetic and the buffer reference extensions of HitLights.glsl. It also includes
// HitGeometry.glsl and declares hasAlphaCutouts, whether a traced object may be cut out.

#include "../common/LightBuffers.glsl"
#include "HitLights.glsl"

// Whether a point or spot light's shadow ray aims at the light from where it starts, as volume.rchit's does, rather
// than along the line from the position
#ifndef VKE_SHADOW_RAY_AIMS_FROM_ORIGIN
#define VKE_SHADOW_RAY_AIMS_FROM_ORIGIN false
#endif

// The ray cone's width at the surface being shaded, which the alpha of a cut-out caster is filtered to
float tracedConeWidth = 0.0;

// Whether anything that casts traced shadows (instance mask bit shadowCasterMask) lies along the ray, as an inline ray
// query rather than a traced ray: no miss shader or payload, and no call, so the values this shader keeps across a
// shadow test stay in registers instead of being saved to and restored from local memory around it. The instances with
// that bit are opaque but for cut-out objects (foliage casts no traced shadow), so without those the query forces
// opaque and has no candidates to resolve. Past the recursion limit no solid shadows anything, as for a traced shadow
// ray.
bool isOccludedRay(int depth, vec3 origin, vec3 direction, float tMax)
{
  if (!canTraceFrom(depth))
  {
    return false;
  }

  rayQueryEXT query;
  rayQueryInitializeEXT(query, tlas,
                        gl_RayFlagsTerminateOnFirstHitEXT |
                          (hasAlphaCutouts ? gl_RayFlagsNoneEXT : gl_RayFlagsOpaqueEXT),
                        shadowCasterMask, origin, 0.001, direction, tMax);

  while (rayQueryProceedEXT(query))
  {
    if (hasAlphaCutouts && VKE_CANDIDATE_PASSES_CUTOUT(query, direction, tracedConeWidth))
    {
      rayQueryConfirmIntersectionEXT(query);
    }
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

// What the lights shade: the point, the level it is shaded at, the ray origin that sees it (the viewer of the specular
// term) and where its shadow rays start, which is the position unless that is only approximate
struct Surface {
  int depth;
  vec3 position;
  vec3 normal;
  vec3 color;
  vec3 specular;
  vec3 viewer;
  vec3 shadowOrigin;
};

// The share of a positional light that reaches the surface: none behind a solid, else what the cloud lets through
float litFraction(Surface surface, vec3 L, float lightDist)
{
  vec3 direction = L;
  float reach = lightDist;
  if (VKE_SHADOW_RAY_AIMS_FROM_ORIGIN)
  {
    const vec3 toLight = surface.position + L * lightDist - surface.shadowOrigin;
    reach = length(toLight);
    direction = toLight / reach;
  }

  return isOccluded(surface.depth, surface.shadowOrigin, direction, reach)
         ? 0.0
         : cloudTransmittance(surface.position, L, lightDist);
}

// The same for a directional light
float litFractionAlongDirection(Surface surface, vec3 toLight)
{
  return isOccludedAlongDirection(surface.depth, surface.shadowOrigin, toLight)
         ? 0.0
         : cloudTransmittance(surface.position, toLight, 1.0e30);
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
                vec3 texColor, vec3 specColor, vec3 normal, vec3 fragPos, vec3 viewer)
{
  vec3 a = getStandardAmbient(ambient, texColor);
  vec3 d = getDiffuseFromDirection(L, diffuse, normal, texColor);
  // The viewer of a hit is the ray's origin: the camera for a primary ray, else the surface that sent it
  vec3 s = getSpecularFromDirection(L, specular, viewer, fragPos, normal, 32.0) * specColor;

  return combineLight(a, d, s, lit, lightColor, attenuation);
}

// What one point light adds at the surface
vec3 shadePointLight(int i, Surface surface)
{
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
          ? litFraction(surface, L, lightDist)
          : 1.0;
  }

  if (lit > 0.0)
  {
    return shadeLight(L, lightColor, ambient, diffuse, specular, attenuation, lit,
                      texColor, specColor, fragNormal, fragPos, surface.viewer);
  }
  else
  {
    return ambientLight(ambient, texColor, lightColor, attenuation);
  }
}

// What one spot light adds at the surface
vec3 shadeSpotLight(int i, Surface surface)
{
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
                    ? litFraction(surface, L, lightDist)
                    : 1.0;

  if (lit > 0.0)
  {
    return shadeLight(L, lightColor, ambient, diffuse, specular, attenuation, lit,
                      texColor, specColor, fragNormal, fragPos, surface.viewer);
  }
  else
  {
    return ambientLight(ambient, texColor, lightColor, attenuation);
  }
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

// The point and spot lights of the cull masks (pointLightsInRange and spotLightsInRange at the surface). The loops step
// through every light any invocation of the subgroup reaches, in the same order, and an invocation does nothing for a
// light it does not reach. Nearby hits then trace their shadow rays toward the same light together, which are nearly the
// same ray, so the traversal finds its nodes in cache; and the light data is read at one address for the subgroup.
vec3 shadeCulledLights(Surface surface, uvec2 pointMask, uvec2 spotMask)
{
  uvec2 pointToVisit = uvec2(subgroupOr(pointMask.x), subgroupOr(pointMask.y));
  uvec2 spotToVisit = uvec2(subgroupOr(spotMask.x), subgroupOr(spotMask.y));

  vec3 result = vec3(0);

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

  return result;
}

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

// Adds the directional lights to result, one after another
vec3 shadeDirectionalLights(vec3 result, Surface surface)
{
  for (int i = 0; i < numDirectionalLights; i++)
  {
    vec3 direction = directionalLights[i].direction;
    float ambient = directionalLights[i].ambient;
    vec3 lightColor = directionalLights[i].color;

    float lit = 0.0;
    if (facesDirectionalLight(surface.normal, direction))
    {
      lit = directionalLights[i].shadowMapIndex != noShadowsIndex
            ? litFractionAlongDirection(surface, -direction)
            : 1.0;
    }

    if (lit > 0.0)
    {
      result += shadeLight(-direction, lightColor, ambient, directionalLights[i].diffuse,
                           directionalLights[i].specular, 1.0, lit, surface.color, surface.specular, surface.normal,
                           surface.position, surface.viewer);
    }
    else
    {
      result += ambientLight(ambient, surface.color, lightColor, 1.0);
    }
  }

  return result;
}

#endif
