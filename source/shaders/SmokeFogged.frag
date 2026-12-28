#version 450
#extension GL_GOOGLE_include_directive : require
// Smoke for a view with fog
#define VKE_FOGGED
#define FOG_SET 2
#include "SmokeFragment.glsl"
