#ifndef VKE_CUTOUT_PIXEL_GLSL
#define VKE_CUTOUT_PIXEL_GLSL

// What picking and the outline mask, which draw both sides, leave out of a cut-out surface: the clear texels, and the
// back faces of a one-sided object, which the passes that draw it cull and which would show through its holes

layout(location = 2) flat in float fragAlphaCutoff;
layout(location = 3) flat in uint fragObjectFlags;

// Mirrors s_objectCullBackFlag (renderer3D/ObjectFlags.h)
const uint objectCullBackFlag = 2u;

bool isCutOut(float alpha)
{
  return alpha < fragAlphaCutoff || (!gl_FrontFacing && (fragObjectFlags & objectCullBackFlag) != 0u);
}

#endif
