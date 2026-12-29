#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_tracing : require
#include "RayPayload.glsl"

// A shadow ray that nothing stops

layout(location = 1) rayPayloadInEXT RayPayload shadow;

void main()
{
  shadow.hitDistance = -1.0;
}