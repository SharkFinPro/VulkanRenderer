#ifndef VKE_SKINMOTIONMATH_GLSL
#define VKE_SKINMOTIONMATH_GLSL

// How far a skinned vertex moves with its pose, which Skin.comp leaves for SkinMotion.glsl. In the subset GLSL and GLM
// share: the riggedModelImport check compiles it as C++.

// last is where the vertices written before have it, which is the frame before only if moved
vec3 skinMotion(vec3 posed, vec3 last, bool moved)
{
  return moved ? posed - last : vec3(0.0);
}

// Where a vertex was the frame before. In a model that is not skinned, motion holds nothing of use.
vec3 beforeSkinMotion(vec3 position, vec3 motion, bool skinned)
{
  return skinned ? position - motion : position;
}

#endif
