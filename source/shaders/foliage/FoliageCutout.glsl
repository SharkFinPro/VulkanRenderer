#ifndef VKE_FOLIAGE_CUTOUT_GLSL
#define VKE_FOLIAGE_CUTOUT_GLSL

// Leaf texels below this alpha are not drawn at all; the rest are blended over what is behind them by their alpha.
// Shared by the shading, the any hit shader and the velocity prepass, which draws every texel at or above it.
const float FOLIAGE_DISCARD_ALPHA = 0.1;

#endif
