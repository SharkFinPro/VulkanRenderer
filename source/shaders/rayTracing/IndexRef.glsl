#ifndef VKE_INDEX_REF_GLSL
#define VKE_INDEX_REF_GLSL

// A traced model's or mesh's triangle indices, read through its index buffer's device address. The includer enables
// GL_EXT_buffer_reference.
layout(buffer_reference, std430) readonly buffer IndexRef {
  uint indices[];
};

#endif
