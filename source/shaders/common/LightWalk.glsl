// The loop over the point and spot lights that can reach a point of a view, shared by the lit shaders, after the
// lighting set's light counts and camera block (SceneLighting.glsl, or the includer's own):
//
//   LightWalk walk = pointLightWalk(fragPos);
//   for (int i = nextLight(walk); i >= 0; i = nextLight(walk))
//
// It gives the lights a pixel's tile and a point's depth bin hold (LightTiles.glsl), which are the lights that can reach
// a point of the view seen through that pixel. pointLightWalk takes the fragment's pixel, so fragPos must be the world
// space point seen through it. A shader without gl_FragCoord defines VKE_LIGHTS_NO_FRAG_COORD and gives the pixel to
// pointLightWalkAt. One whose shading points can lie outside the view defines VKE_LIGHTS_UNTILED and walks every light
// (Crosses.frag, which shades in object space). Closest hit shaders use rayTracing/HitLights.glsl instead.
#ifndef VKE_LIGHTS_UNTILED
#define VKE_LIGHT_TILE_SET VKE_LIGHTING_SET
#define VKE_LIGHT_TILE_BINDING 11
#include "LightTiles.glsl"

// position is the world space point lit, seen through pixel
LightWalk lightWalkAt(uvec2 pixel, vec3 position, bool spot)
{
  const uint base = camera.lightTileBase;

  return startLightWalk(base, pixel, lightViewDepth(base, position), spot);
}

LightWalk pointLightWalkAt(uvec2 pixel, vec3 position)
{
  return lightWalkAt(pixel, position, false);
}

LightWalk spotLightWalkAt(uvec2 pixel, vec3 position)
{
  return lightWalkAt(pixel, position, true);
}

#ifndef VKE_LIGHTS_NO_FRAG_COORD
LightWalk lightWalk(vec3 fragPos, bool spot)
{
  return lightWalkAt(uvec2(gl_FragCoord.xy), fragPos, spot);
}
#endif
#else
struct LightWalk {
  int next;
  int end;
  bool spot;
};

LightWalk lightWalk(vec3 fragPos, bool spot)
{
  return LightWalk(0, spot ? numSpotLights : numPointLights, spot);
}

int nextLight(inout LightWalk walk)
{
  // The tiles hold only the view's lights; this walk has to skip the others itself
  while (walk.next < walk.end)
  {
    const int i = walk.next++;

    if (lightsView(walk.spot ? spotLights[i].viewMask : pointLights[i].viewMask, camera.viewMask))
    {
      return i;
    }
  }

  return -1;
}
#endif

#if defined(VKE_LIGHTS_UNTILED) || !defined(VKE_LIGHTS_NO_FRAG_COORD)
LightWalk pointLightWalk(vec3 fragPos)
{
  return lightWalk(fragPos, false);
}

LightWalk spotLightWalk(vec3 fragPos)
{
  return lightWalk(fragPos, true);
}
#endif
