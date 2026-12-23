#ifndef VKE_RAY_PAYLOAD_GLSL
#define VKE_RAY_PAYLOAD_GLSL

// What a traced ray carries, shared by the ray generation, hit and miss shaders
struct RayPayload {
  vec3 color;
  int depth;
  // Distance from the ray origin to the first surface hit, -1 where there is none.
  float hitDistance;
  // The cull mask of the view's rays; a hit shader traces its secondary rays with it, so they see what the view sees
  uint cullMask;
  // The pixel's ray cone (RayCone.glsl): its width at this ray's origin and its growth per unit distance
  float coneWidth;
  float coneSpread;
};

#endif
