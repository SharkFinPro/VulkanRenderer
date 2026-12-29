#version 450
#extension GL_GOOGLE_include_directive : require

// VelocityObject.vert with what VelocityAlphaCutout.frag tests the texture's alpha against

#define VKE_VELOCITY_ALPHA_CUTOFF
#include "VelocityObjectVertex.glsl"
