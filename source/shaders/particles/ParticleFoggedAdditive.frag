#version 450
#extension GL_GOOGLE_include_directive : require
// Particle for an additive system in a view with fog
#define VKE_FOGGED
#define VKE_FOG_ADDITIVE
#define FOG_SET 2
#include "ParticleFragment.glsl"
