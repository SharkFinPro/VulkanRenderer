#ifndef VKE_RAYQUERYSHADING_H
#define VKE_RAYQUERYSHADING_H

#include <cstdint>
#include <cstring>

// How a ray traced view is drawn, with no Vulkan so a headless check can run the choice (tests/rayQueryShading)

namespace vke {

  enum class RayTracedPath {
    pipeline,        // the ray tracing pipeline
    rayQueryGBuffer, // one compute shader with ray queries, its first surfaces from the view's G-buffer
    rayQueryPrimary  // the same shader, finding its first surfaces with ray queries
  };

  // Why a view takes another path than the one asked for
  enum class RayQueryBlocker {
    none,
    // These keep it on the ray tracing pipeline
    switchedOff,
    cloud,
    // These only make it find its first surfaces with ray queries, since the G-buffer cannot hold them
    forwardObject,
    mirroredObject,
    reflectivityRange,
    refraction,
    foliage
  };

  // What one view traces in one frame that the choice depends on
  struct RayQueryScene {
    bool cloud = false;
    bool foliage = false;
    bool volumeSurfaces = false;
    bool refraction = false;
    // More point or spot lights than there are cull entries
    bool manyLights = false;
    // A traced object that no G-buffer pipeline draws
    bool forwardObjects = false;
    // An object whose model matrix mirrors it, which raster and rays cull by opposite faces
    bool mirroredObjects = false;
    // A two-sided object, whose back faces rays hit
    bool twoSidedObjects = false;
    // A reflectivity the G-buffer's UNORM alpha cannot hold
    bool reflectivityOutOfRange = false;
    // A traced object with an alpha cutoff, in any view: shadow rays of every view meet it
    bool alphaCutouts = false;
  };

  // What the ray query shader has to be able to shade; the rest is compiled out of the pipeline a view uses
  struct RayQueryFeatures {
    bool glass = false;
    bool foliage = false;
    bool volume = false;
    bool manyLights = false;
    bool twoSided = false;
    bool alphaCutouts = false;
    // A light that does not light the view, or one with its own shadow cull mask
    bool maskedLights = false;

    // The shader's specialization constants, by constant id
    [[nodiscard]] constexpr uint32_t bits() const
    {
      return (glass ? 1u : 0u) | (foliage ? 2u : 0u) | (volume ? 4u : 0u) | (manyLights ? 8u : 0u) |
             (twoSided ? 16u : 0u) | (alphaCutouts ? 32u : 0u) |
             (maskedLights ? 64u : 0u);
    }

    [[nodiscard]] bool operator==(const RayQueryFeatures&) const = default;
  };

  constexpr uint32_t rayQueryFeatureCount = 7;

  struct RayTracedChoice {
    RayTracedPath path = RayTracedPath::pipeline;
    RayQueryBlocker blocker = RayQueryBlocker::none;
    RayQueryFeatures features {};

    [[nodiscard]] bool operator==(const RayTracedChoice&) const = default;
  };

  // What a view's shader has to hold at record time. Past the view classes the TLAS tells apart (RayViewClasses), its
  // rays also hit other views' glass, volume surfaces and two-sided objects, and a shader without volume would read a
  // chunk as a mesh
  [[nodiscard]] constexpr RayQueryFeatures reachableRayQueryFeatures(RayQueryFeatures features,
                                                                     const bool viewsToldApart,
                                                                     const bool tracedGlass,
                                                                     const bool tracedVolume,
                                                                     const bool tracedTwoSided,
                                                                     const bool maskedLights)
  {
    features.maskedLights = maskedLights;

    if (!viewsToldApart)
    {
      features.glass = features.glass || tracedGlass;
      features.volume = features.volume || tracedVolume;
      features.twoSided = features.twoSided || tracedTwoSided;
    }

    return features;
  }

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
    if (requested == RayTracedPath::pipeline)
    {
      return { RayTracedPath::pipeline, RayQueryBlocker::switchedOff };
    }

    if (scene.cloud)
    {
      return { RayTracedPath::pipeline, RayQueryBlocker::cloud };
    }

    const RayQueryFeatures features {
      .glass = scene.refraction,
      .foliage = scene.foliage,
      .volume = scene.volumeSurfaces,
      .manyLights = scene.manyLights,
      .twoSided = scene.twoSidedObjects,
      .alphaCutouts = scene.alphaCutouts
    };

    if (requested == RayTracedPath::rayQueryGBuffer)
    {
      const auto primary = [&features](const RayQueryBlocker blocker) {
        return RayTracedChoice { RayTracedPath::rayQueryPrimary, blocker, features };
      };

      if (scene.forwardObjects) return primary(RayQueryBlocker::forwardObject);
      if (scene.mirroredObjects) return primary(RayQueryBlocker::mirroredObject);
      if (scene.reflectivityOutOfRange) return primary(RayQueryBlocker::reflectivityRange);
      if (scene.refraction) return primary(RayQueryBlocker::refraction);
      if (scene.foliage) return primary(RayQueryBlocker::foliage);
    }

    return { requested, RayQueryBlocker::none, features };
  }

  [[nodiscard]] constexpr const char* describeRayTracedChoice(const RayTracedChoice& choice)
  {
    switch (choice.blocker)
    {
      case RayQueryBlocker::switchedOff:
        return "ray tracing pipeline (VKE_RAY_QUERY_SHADING=0)";
      case RayQueryBlocker::cloud:
        return "ray tracing pipeline (the frame has a cloud)";
      case RayQueryBlocker::forwardObject:
        return "ray query compute shading, first surfaces from ray queries (an object is drawn with a pipeline the "
               "G-buffer does not hold)";
      case RayQueryBlocker::mirroredObject:
        return "ray query compute shading, first surfaces from ray queries (an object has a mirroring transform)";
      case RayQueryBlocker::reflectivityRange:
        return "ray query compute shading, first surfaces from ray queries "
               "(an object's reflectivity is outside [0, 1])";
      case RayQueryBlocker::refraction:
        return "ray query compute shading, first surfaces from ray queries (the view has a refractive object)";
      case RayQueryBlocker::foliage:
        return "ray query compute shading, first surfaces from ray queries (the frame has foliage)";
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
