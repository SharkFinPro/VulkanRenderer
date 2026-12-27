#version 450
#extension GL_GOOGLE_include_directive : require
// GBufferObject for a ray traced view, which also keeps the reflectivity (RayQueryShading.glsl)
#define VKE_GBUFFER_REFLECTIVITY
#include "GBufferObjectFragment.glsl"
