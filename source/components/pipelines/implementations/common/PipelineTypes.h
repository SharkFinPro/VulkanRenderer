#ifndef VKE_PIPELINETYPES_H
#define VKE_PIPELINETYPES_H

#include <array>
#include <cstddef>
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
  X(pointLightShadowMap) \
  X(rect) \
  X(shadow) \
  X(triangle) \
  X(volumeSurfaceShadow) \
  X(volumeSurfacePointLightShadowMap) \
  X(volumeSurfaceMousePicking) \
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

} // namespace vke

#endif //VKE_PIPELINETYPES_H
