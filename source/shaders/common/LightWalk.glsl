// The loop over a fragment's point and spot lights, shared by the lit fragment shaders, after SceneLighting.glsl:
//
//   LightWalk walk = pointLightWalk(fragPos);
//   for (int i = nextLight(walk); i >= 0; i = nextLight(walk))
//
// It gives the lights the pixel's tile and depth bin hold (LightTiles.glsl), which are the lights that can reach a point
// of the view seen through this pixel, so fragPos must be that point, in world space. A shader whose shading point is
// elsewhere defines VKE_LIGHTS_UNTILED and walks every light (Crosses.frag, which shades in object space).
#ifndef VKE_LIGHTS_UNTILED
#define VKE_LIGHT_TILE_SET VKE_LIGHTING_SET
#define VKE_LIGHT_TILE_BINDING 11
#include "LightTiles.glsl"

LightWalk lightWalk(vec3 fragPos, bool spot)
{
  const uint base = camera.lightTileBase;

  return startLightWalk(base, uvec2(gl_FragCoord.xy), lightViewDepth(base, fragPos), spot);
}
#else
struct LightWalk {
  int next;
  int end;
};

LightWalk lightWalk(vec3 fragPos, bool spot)
{
  return LightWalk(0, spot ? numSpotLights : numPointLights);
}

int nextLight(inout LightWalk walk)
{
  return walk.next < walk.end ? walk.next++ : -1;
}
#endif

LightWalk pointLightWalk(vec3 fragPos)
{
  return lightWalk(fragPos, false);
}

LightWalk spotLightWalk(vec3 fragPos)
{
  return lightWalk(fragPos, true);
}
