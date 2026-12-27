#ifndef VKE_TRACED_TEXTURES_GLSL
#define VKE_TRACED_TEXTURES_GLSL

// The textures of the traced objects and foliage, by the slot their table entry names. The includer enables
// GL_EXT_nonuniform_qualifier.
layout(binding = 11, set = 0) uniform sampler2D textures[];

#endif
