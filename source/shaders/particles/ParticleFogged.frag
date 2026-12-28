#version 450
#extension GL_GOOGLE_include_directive : require
// Particle for a view with fog
#define VKE_FOGGED
#define FOG_SET 2
#include "ParticleFragment.glsl"
