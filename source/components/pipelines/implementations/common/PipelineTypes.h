#ifndef VKE_PIPELINETYPES_H
#define VKE_PIPELINETYPES_H

#include <cstddef>
#include <string_view>

namespace vke {

  enum class PipelineType {
    bumpyCurtain,
    crosses,
    curtain,
    cubeMap,
    ellipticalDots,
    magnifyWhirlMosaic,
    noisyEllipticalDots,
    object,
    texturedPlane,
    snake,
    volumeSurface,

    ellipse,
    font,
    grid,
    mousePicking,
    mousePickingAlphaTested,
    outline,
    outlineMask,
    outlineMaskAlphaTested,
    rayTracingComposite,
    rayTracingCompositeColor,
    sky,
    offscreenToSwapchain,
    pointLightShadowMap,
    rect,
    shadow,
    triangle,
    volumeSurfaceShadow,
    volumeSurfacePointLightShadowMap,
    volumeSurfaceMousePicking,
    volumeSurfaceOutlineMask
  };

  // One more than the last enumerator; moves with it.
  inline constexpr std::size_t pipelineTypeCount = static_cast<std::size_t>(PipelineType::volumeSurfaceOutlineMask) + 1;

  // The enumerator's own spelling, for debug names; empty for a value outside the enum.
  [[nodiscard]] constexpr std::string_view pipelineTypeName(const PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case PipelineType::bumpyCurtain: return "bumpyCurtain";
      case PipelineType::crosses: return "crosses";
      case PipelineType::curtain: return "curtain";
      case PipelineType::cubeMap: return "cubeMap";
      case PipelineType::ellipticalDots: return "ellipticalDots";
      case PipelineType::magnifyWhirlMosaic: return "magnifyWhirlMosaic";
      case PipelineType::noisyEllipticalDots: return "noisyEllipticalDots";
      case PipelineType::object: return "object";
      case PipelineType::texturedPlane: return "texturedPlane";
      case PipelineType::snake: return "snake";
      case PipelineType::volumeSurface: return "volumeSurface";
      case PipelineType::ellipse: return "ellipse";
      case PipelineType::font: return "font";
      case PipelineType::grid: return "grid";
      case PipelineType::mousePicking: return "mousePicking";
      case PipelineType::mousePickingAlphaTested: return "mousePickingAlphaTested";
      case PipelineType::outline: return "outline";
      case PipelineType::outlineMask: return "outlineMask";
      case PipelineType::outlineMaskAlphaTested: return "outlineMaskAlphaTested";
      case PipelineType::rayTracingComposite: return "rayTracingComposite";
      case PipelineType::rayTracingCompositeColor: return "rayTracingCompositeColor";
      case PipelineType::sky: return "sky";
      case PipelineType::offscreenToSwapchain: return "offscreenToSwapchain";
      case PipelineType::pointLightShadowMap: return "pointLightShadowMap";
      case PipelineType::rect: return "rect";
      case PipelineType::shadow: return "shadow";
      case PipelineType::triangle: return "triangle";
      case PipelineType::volumeSurfaceShadow: return "volumeSurfaceShadow";
      case PipelineType::volumeSurfacePointLightShadowMap: return "volumeSurfacePointLightShadowMap";
      case PipelineType::volumeSurfaceMousePicking: return "volumeSurfaceMousePicking";
      case PipelineType::volumeSurfaceOutlineMask: return "volumeSurfaceOutlineMask";
    }

    return {};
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
