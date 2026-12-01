#ifndef VKE_RAYRECURSION_H
#define VKE_RAYRECURSION_H

#include <cstdint>

namespace vke {

  // The recursion depth the ray tracing pipeline requests (maxPipelineRayRecursionDepth). The ray tracing shaders
  // guard every traceRayEXT with the same limit, rayRecursionDepth in shaders/rayTracing/RayRecursion.glsl; the
  // rayRecursion check compares the two.
  constexpr uint32_t rayRecursionDepth = 5;

  // Mirrors canTraceFrom in RayRecursion.glsl: a shader whose payload depth is depth runs at that recursion level, and a
  // ray it traces runs shaders one level deeper.
  [[nodiscard]] constexpr bool canTraceFrom(const int depth)
  {
    return depth < static_cast<int>(rayRecursionDepth);
  }

  // Whether a device's maxRayRecursionDepth covers the pipeline's, so that it can ray trace.
  [[nodiscard]] constexpr bool supportsRayRecursion(const uint32_t deviceMaxRayRecursionDepth)
  {
    return deviceMaxRayRecursionDepth >= rayRecursionDepth;
  }

} // namespace vke

#endif //VKE_RAYRECURSION_H
