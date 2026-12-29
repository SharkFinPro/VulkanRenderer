// How far the drawn level of detail of an object may be from the model itself, in the alpha of a ray traced view's
// G-buffer color. The rays meet the model itself, so a ray from the surface of a coarser level starts that far off it
// (RayQueryShading.glsl). Written in the subset GLSL and GLM share, so the lodSelection check compiles it as C++.
#ifndef VKE_LOD_ERROR_GLSL
#define VKE_LOD_ERROR_GLSL

// Steps below 1 of an 8 bit alpha, each a factor of sqrt(2): from 2^-14 of half the view's height, under a tenth of a
// pixel, to a quarter of it. The last step leaves the alpha above 0.9, below which it marks a volume surface.
const float lodErrorSteps = 25.0f;
const float lodErrorOffset = 29.0f;

// error is a share of half the view's height, rounded up here; 0 for the model itself
float encodeLodError(float error)
{
  if (!(error > 0.0f))
  {
    return 1.0f;
  }

  return 1.0f - clamp(ceil(2.0f * log2(error) + lodErrorOffset), 1.0f, lodErrorSteps) / 255.0f;
}

float decodeLodError(float alpha)
{
  float steps = floor((1.0f - alpha) * 255.0f + 0.5f);

  return steps < 1.0f ? 0.0f : exp2((steps - lodErrorOffset) * 0.5f);
}

#endif
