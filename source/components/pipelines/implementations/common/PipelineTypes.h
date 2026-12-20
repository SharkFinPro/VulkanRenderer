#ifndef VKE_PIPELINETYPES_H
#define VKE_PIPELINETYPES_H

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

// Every pipeline type in enum order, listed once so the enumerators and their names cannot drift apart.
#define VKE_PIPELINE_TYPES(X) \
  X(bumpyCurtain) \
  X(crosses) \
  X(curtain) \
  X(cubeMap) \
  X(ellipticalDots) \
  X(magnifyWhirlMosaic) \
  X(noisyEllipticalDots) \
  X(object) \
  X(texturedPlane) \
  X(snake) \
  X(volumeSurface) \
  \
  X(ellipse) \
  X(font) \
  X(grid) \
  X(mousePicking) \
  X(mousePickingAlphaTested) \
  X(outline) \
  X(outlineMask) \
  X(outlineMaskAlphaTested) \
  X(rayTracingComposite) \
  X(rayTracingCompositeColor) \
  X(sky) \
  X(offscreenToSwapchain) \
  X(tonemap) \
  X(tonemapBloom) \
  X(bloomPrefilter) \
  X(bloomDownsample) \
  X(bloomUpsample) \
  X(velocityDebug) \
  X(pointLightShadowMap) \
  X(rect) \
  X(shadow) \
  X(triangle) \
  X(volumeSurfaceShadow) \
  X(volumeSurfacePointLightShadowMap) \
  X(volumeSurfaceMousePicking) \
  X(velocityObject) \
  X(velocityTexturedPlane) \
  X(velocityCurtain) \
  X(velocityVolumeSurface) \
  X(volumeSurfaceOutlineMask)

namespace vke {

  enum class PipelineType {
#define VKE_PIPELINE_TYPE_ENUMERATOR(name) name,
    VKE_PIPELINE_TYPES(VKE_PIPELINE_TYPE_ENUMERATOR)
#undef VKE_PIPELINE_TYPE_ENUMERATOR
  };

  // Each enumerator's own spelling, in enum order, for debug names.
  inline constexpr std::array pipelineTypeNames {
#define VKE_PIPELINE_TYPE_NAME(name) std::string_view(#name),
    VKE_PIPELINE_TYPES(VKE_PIPELINE_TYPE_NAME)
#undef VKE_PIPELINE_TYPE_NAME
  };

  inline constexpr std::size_t pipelineTypeCount = pipelineTypeNames.size();

  // Empty for a value outside the enum.
  [[nodiscard]] constexpr std::string_view pipelineTypeName(const PipelineType pipelineType)
  {
    const auto index = static_cast<std::size_t>(pipelineType);

    return index < pipelineTypeCount ? pipelineTypeNames[index] : std::string_view{};
  }

  // View-only pipelines draw aids the ray tracer does not model, drawn by raster over the traced image.
  [[nodiscard]] constexpr bool isViewOnlyPipeline(const PipelineType pipelineType)
  {
    return pipelineType == PipelineType::texturedPlane;
  }

  // The main pass pipeline of volume surfaces and its variants for the shadow, picking and outline mask passes. Surfaces
  // are drawn with Renderer3D::renderVolumeSurface, not renderObject.
  [[nodiscard]] constexpr bool isVolumeSurfacePipeline(const PipelineType pipelineType)
  {
    return pipelineType == PipelineType::volumeSurface ||
           pipelineType == PipelineType::volumeSurfaceShadow ||
           pipelineType == PipelineType::volumeSurfacePointLightShadowMap ||
           pipelineType == PipelineType::volumeSurfaceMousePicking ||
           pipelineType == PipelineType::volumeSurfaceOutlineMask;
  }

  // Whether the pipeline discards texels below the alpha cutoff, so picking and the outline mask must cut out the same shape.
  [[nodiscard]] constexpr bool usesAlphaCutout(const PipelineType pipelineType)
  {
    return pipelineType == PipelineType::texturedPlane;
  }

  // The velocity prepass pipeline that draws a main pass pipeline's geometry, or none when the prepass leaves the pipeline
  // out. Objects, curtains, the textured plane and volume surfaces are opaque and drawn; crosses and snake emit their
  // geometry in a geometry stage, so they get no velocity and read as background there.
  [[nodiscard]] constexpr std::optional<PipelineType> velocityPipelineFor(const PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case PipelineType::object:
      case PipelineType::ellipticalDots:
      case PipelineType::noisyEllipticalDots:
      case PipelineType::magnifyWhirlMosaic:
      case PipelineType::cubeMap:
        return PipelineType::velocityObject;
      case PipelineType::texturedPlane:
        return PipelineType::velocityTexturedPlane;
      case PipelineType::curtain:
      case PipelineType::bumpyCurtain:
        return PipelineType::velocityCurtain;
      case PipelineType::volumeSurface:
        return PipelineType::velocityVolumeSurface;
      default:
        break;
    }

    return std::nullopt;
  }

} // namespace vke

#endif //VKE_PIPELINETYPES_H
