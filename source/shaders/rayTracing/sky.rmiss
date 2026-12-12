#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#include "../common/Sky.glsl"
#include "RayPayload.glsl"

layout(location = 0) rayPayloadInEXT RayPayload payload;

void main()
{
  payload.color = skyColor(gl_WorldRayDirectionEXT);
}
