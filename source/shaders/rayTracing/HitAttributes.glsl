#ifndef VKE_HIT_ATTRIBUTES_GLSL
#define VKE_HIT_ATTRIBUTES_GLSL

// What shading needs of a hit: the world space point and unit normal, and the two texture colors
struct HitAttributes {
  vec3 position;
  vec3 normal;
  vec3 color;
  vec3 specular;
};

#endif
