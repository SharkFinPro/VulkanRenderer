#ifndef VKE_RAYQUERYSHADING_H
#define VKE_RAYQUERYSHADING_H

#include <cstring>

// How a ray traced view is drawn, with no Vulkan so a headless check can run the choice (tests/rayQueryShading)

namespace vke {

  enum class RayTracedPath {
    pipeline,        // the ray tracing pipeline
    rayQueryGBuffer, // one compute shader with ray queries, its first surfaces from the view's G-buffer
    rayQueryPrimary  // the same shader, finding its first surfaces with ray queries
  };

  // What keeps a view on the ray tracing pipeline
  enum class RayQueryBlocker {
    none,
    switchedOff,
    cloud,
    foliage,
    volumeSurface,
    refraction,
    tooManyLights,
    forwardObject,
    mirroredObject,
    reflectivityRange
  };

  // What one view traces in one frame that the choice depends on
  struct RayQueryScene {
    bool cloud = false;
    bool foliage = false;
    bool volumeSurfaces = false;
    bool refraction = false;
    // More point or spot lights than there are cull entries
    bool tooManyLights = false;
    // The rest matter only where the G-buffer finds the first surfaces. A traced object that no G-buffer pipeline draws
    bool forwardObjects = false;
    // An object whose model matrix mirrors it, which raster and rays cull by opposite faces
    bool mirroredObjects = false;
    // A reflectivity the G-buffer's UNORM alpha cannot hold
    bool reflectivityOutOfRange = false;
  };

  struct RayTracedChoice {
    RayTracedPath path = RayTracedPath::pipeline;
    RayQueryBlocker blocker = RayQueryBlocker::none;

    [[nodiscard]] bool operator==(const RayTracedChoice&) const = default;
  };

  // From the values of VKE_RAY_QUERY_SHADING and VKE_RAY_QUERY_PRIMARY, null when unset
  [[nodiscard]] inline RayTracedPath requestedRayTracedPath(const char* shading,
                                                            const char* primary)
  {
    if (shading && std::strcmp(shading, "0") == 0)
    {
      return RayTracedPath::pipeline;
    }

    return primary && std::strcmp(primary, "1") == 0 ? RayTracedPath::rayQueryPrimary : RayTracedPath::rayQueryGBuffer;
  }

  [[nodiscard]] constexpr RayTracedChoice chooseRayTracedPath(const RayTracedPath requested,
                                                              const RayQueryScene& scene)
  {
    const auto blocked = [](const RayQueryBlocker blocker) {
      return RayTracedChoice { RayTracedPath::pipeline, blocker };
    };

    if (requested == RayTracedPath::pipeline)
    {
      return blocked(RayQueryBlocker::switchedOff);
    }

    if (scene.cloud) return blocked(RayQueryBlocker::cloud);
    if (scene.foliage) return blocked(RayQueryBlocker::foliage);
    if (scene.volumeSurfaces) return blocked(RayQueryBlocker::volumeSurface);
    if (scene.refraction) return blocked(RayQueryBlocker::refraction);
    if (scene.tooManyLights) return blocked(RayQueryBlocker::tooManyLights);

    if (requested == RayTracedPath::rayQueryGBuffer)
    {
      if (scene.forwardObjects) return blocked(RayQueryBlocker::forwardObject);
      if (scene.mirroredObjects) return blocked(RayQueryBlocker::mirroredObject);
      if (scene.reflectivityOutOfRange) return blocked(RayQueryBlocker::reflectivityRange);
    }

    return { requested, RayQueryBlocker::none };
  }

  [[nodiscard]] constexpr const char* describeRayTracedChoice(const RayTracedChoice& choice)
  {
    switch (choice.blocker)
    {
      case RayQueryBlocker::switchedOff:
        return "ray tracing pipeline (VKE_RAY_QUERY_SHADING=0)";
      case RayQueryBlocker::cloud:
        return "ray tracing pipeline (the frame has a cloud)";
      case RayQueryBlocker::foliage:
        return "ray tracing pipeline (the frame has foliage)";
      case RayQueryBlocker::volumeSurface:
        return "ray tracing pipeline (the view has a volume surface)";
      case RayQueryBlocker::refraction:
        return "ray tracing pipeline (the view has a refractive object)";
      case RayQueryBlocker::tooManyLights:
        return "ray tracing pipeline (more point or spot lights than cull entries)";
      case RayQueryBlocker::forwardObject:
        return "ray tracing pipeline (an object is drawn with a pipeline the G-buffer does not hold)";
      case RayQueryBlocker::mirroredObject:
        return "ray tracing pipeline (an object has a mirroring transform)";
      case RayQueryBlocker::reflectivityRange:
        return "ray tracing pipeline (an object's reflectivity is outside [0, 1])";
      case RayQueryBlocker::none:
        break;
    }

    switch (choice.path)
    {
      case RayTracedPath::rayQueryGBuffer:
        return "ray query compute shading, first surfaces from the G-buffer";
      case RayTracedPath::rayQueryPrimary:
        return "ray query compute shading, first surfaces from ray queries";
      case RayTracedPath::pipeline:
        break;
    }

    return "ray tracing pipeline";
  }

} // namespace vke

#endif //VKE_RAYQUERYSHADING_H
