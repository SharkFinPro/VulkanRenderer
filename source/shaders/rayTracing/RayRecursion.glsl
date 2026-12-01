#ifndef VKE_RAY_RECURSION_GLSL
#define VKE_RAY_RECURSION_GLSL

// The deepest recursion level the ray tracing pipeline allows (maxPipelineRayRecursionDepth). Must equal
// rayRecursionDepth in physicalDevice/RayRecursion.h, which the rayRecursion check compares.
const int rayRecursionDepth = 5;

// A shader runs at the recursion level its payload's depth names (the ray generation shader is level 0 and traces
// primary rays with depth 1), and a ray it traces runs shaders one level deeper. Every traceRayEXT outside the ray
// generation shader is guarded by this, so no ray exceeds rayRecursionDepth.
bool canTraceFrom(const int depth)
{
  return depth < rayRecursionDepth;
}

#endif
