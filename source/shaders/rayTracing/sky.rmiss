#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#include "../common/PBR.glsl"

layout(location = 0) rayPayloadInEXT vec3 payload;

void main()
{
  // The gradient itself lives in PBR.glsl, so what a surface reflects and what
  // is drawn behind it are the same function rather than two copies of one.
  //
  // Linear, like every other contributor to the payload; the raygen encodes.
  payload = skyRadiance(normalize(gl_WorldRayDirectionEXT));
}