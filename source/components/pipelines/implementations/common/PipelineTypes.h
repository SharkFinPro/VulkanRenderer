#ifndef VKE_PIPELINETYPES_H
#define VKE_PIPELINETYPES_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

// Every pipeline type in enum order, listed once so the enumerators and their names cannot drift apart. The group before
// the blank line is what Renderer3D::renderObject draws (isObjectPipeline); the renderer binds the rest itself.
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
  \
  X(volumeSurface) \
  X(ellipse) \
  X(font) \
  X(grid) \
  X(gridFog) \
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
  X(lightTileDebug) \
  X(pointLightShadowMap) \
  X(rect) \
  X(shadow) \
  X(triangle) \
  X(volumeSurfaceShadow) \
  X(volumeSurfacePointLightShadowMap) \
  X(volumeSurfaceMousePicking) \
  X(velocityObject) \
  X(velocityObjectCullBack) \
  X(velocityTexturedPlane) \
  X(velocityCurtain) \
  X(velocityVolumeSurface) \
  X(temporalResolve) \
  X(fogApply) \
  X(volumeSurfaceOutlineMask) \
  X(gbufferObject) \
  X(gbufferObjectTraced) \
  X(gbufferVolumeSurface) \
  X(gbufferDebug) \
  X(deferredLighting)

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

  // The pipelines that draw a render object. An allow list, so a pipeline type is refused until it is added here.
  inline constexpr std::array objectPipelineTypes {
    PipelineType::bumpyCurtain,
    PipelineType::crosses,
    PipelineType::curtain,
    PipelineType::cubeMap,
    PipelineType::ellipticalDots,
    PipelineType::magnifyWhirlMosaic,
    PipelineType::noisyEllipticalDots,
    PipelineType::object,
    PipelineType::texturedPlane,
    PipelineType::snake
  };

  [[nodiscard]] constexpr bool isObjectPipeline(const PipelineType pipelineType)
  {
    return std::ranges::find(objectPipelineTypes, pipelineType) != objectPipelineTypes.end();
  }

  // View-only pipelines draw aids the ray tracer does not model, drawn by raster over the traced image.
  [[nodiscard]] constexpr bool isViewOnlyPipeline(const PipelineType pipelineType)
  {
    return pipelineType == PipelineType::texturedPlane;
  }

  // The pipelines PipelineManager also builds a two-sided variant of, which culls no faces and turns a back face's normal
  // toward the viewer. The other pipelines that draw objects already draw both faces and light none (texturedPlane,
  // magnifyWhirlMosaic, the outline mask and the alpha-tested ones), or draw lines (crosses).
  inline constexpr std::array twoSidedPipelineTypes {
    PipelineType::bumpyCurtain,
    PipelineType::cubeMap,
    PipelineType::curtain,
    PipelineType::ellipticalDots,
    PipelineType::gbufferObject,
    PipelineType::gbufferObjectTraced,
    PipelineType::mousePicking,
    PipelineType::noisyEllipticalDots,
    PipelineType::object,
    PipelineType::pointLightShadowMap,
    PipelineType::shadow,
    PipelineType::snake,
    PipelineType::velocityObjectCullBack
  };

  [[nodiscard]] constexpr bool hasTwoSidedVariant(const PipelineType pipelineType)
  {
    return std::ranges::find(twoSidedPipelineTypes, pipelineType) != twoSidedPipelineTypes.end();
  }

  // The pipelines PipelineManager also builds alpha cutout variants of (one-sided, and two-sided where it has a
  // two-sided one), which sample the material's texture and discard below the object's cutoff. The passes that have no
  // entry here draw cut-out objects with a pipeline of their own that already samples it (the outline mask).
  inline constexpr std::array alphaCutoutPipelineTypes {
    PipelineType::gbufferObject,
    PipelineType::gbufferObjectTraced,
    PipelineType::object,
    PipelineType::pointLightShadowMap,
    PipelineType::shadow,
    PipelineType::velocityObjectCullBack
  };

  [[nodiscard]] constexpr bool hasAlphaCutoutVariant(const PipelineType pipelineType)
  {
    return std::ranges::find(alphaCutoutPipelineTypes, pipelineType) != alphaCutoutPipelineTypes.end();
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

  // Throws std::invalid_argument, naming function, unless pipelineType draws a render object. Any other pipeline reads
  // different sets and vertex data, or draws in another pass, so binding it for an object is invalid.
  inline void requireObjectPipeline(const PipelineType pipelineType,
                                    const char* function)
  {
    if (isObjectPipeline(pipelineType))
    {
      return;
    }

    const auto name = pipelineTypeName(pipelineType);
    std::string message = std::string(function) + ": pipeline type " +
                          (name.empty() ? std::to_string(static_cast<int>(pipelineType)) : std::string(name)) +
                          " does not draw a render object; ";

    if (isVolumeSurfacePipeline(pipelineType))
    {
      throw std::invalid_argument(message + "draw volume surfaces with renderVolumeSurface.");
    }

    message += "pass one of";
    const char* separator = " ";

    for (const auto accepted : objectPipelineTypes)
    {
      message += separator;
      message += pipelineTypeName(accepted);
      separator = ", ";
    }

    throw std::invalid_argument(message + ".");
  }

  // Whether the pipeline discards texels below the alpha cutoff, so picking and the outline mask must cut out the same shape.
  [[nodiscard]] constexpr bool usesAlphaCutout(const PipelineType pipelineType)
  {
    return pipelineType == PipelineType::texturedPlane;
  }

  // The alpha below which a submission with this pipeline cuts its texture out, 0 for none: the object's
  // (RenderObject::setAlphaCutoff) under `object`, and texturedPlane's own (ALPHA_CUTOFF in common/AlphaCutoff.glsl).
  // The other pipelines draw their surface whole, in every pass alike.
  inline constexpr float s_texturedPlaneAlphaCutoff = 0.5f;

  [[nodiscard]] constexpr float appliedAlphaCutoff(const PipelineType pipelineType, const float objectAlphaCutoff)
  {
    if (usesAlphaCutout(pipelineType))
    {
      return s_texturedPlaneAlphaCutoff;
    }

    return pipelineType == PipelineType::object ? objectAlphaCutoff : 0.0f;
  }

  // How a submission is cut out (Renderer3D). Ordered so that of an object's submissions one drawn from both sides is
  // first, which is the one its outline follows.
  struct AlphaCutout {
    // The passes that draw both sides whatever the pipeline (picking and the outline mask) leave the back faces out
    bool cullsBack = false;
    float cutoff = 0.0f;

    [[nodiscard]] auto operator<=>(const AlphaCutout&) const = default;
  };

  // The back faces are left out where the submission's own pipeline culls them; texturedPlane draws both sides
  [[nodiscard]] constexpr AlphaCutout alphaCutoutOf(const PipelineType pipelineType,
                                                    const float objectAlphaCutoff,
                                                    const bool twoSided)
  {
    const float cutoff = appliedAlphaCutoff(pipelineType, objectAlphaCutoff);

    return { .cullsBack = cutoff > 0.0f && !twoSided && !usesAlphaCutout(pipelineType), .cutoff = cutoff };
  }

  // The velocity prepass pipeline that stands for a main pass pipeline. pushesConstants says whether its layout
  // declares the main pipeline's push constants, so the renderer pushes them (only the curtains' velocity vertex
  // shader reads any); the other main pipelines' constants are fragment-only and have no range in the velocity layout.
  struct VelocityVariant {
    PipelineType type;
    bool pushesConstants = false;
  };

  // The velocity variant that draws a main pass pipeline's geometry, or none when the prepass leaves the pipeline out.
  // Objects, curtains, the textured plane and volume surfaces are opaque and drawn; crosses and snake emit their
  // geometry in a geometry stage, so they get no velocity and read as background there. The variant culls back faces
  // where the main pipeline does, so a pixel is covered by the same surfaces in both.
  [[nodiscard]] constexpr std::optional<VelocityVariant> velocityPipelineFor(const PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case PipelineType::object:
      case PipelineType::ellipticalDots:
      case PipelineType::noisyEllipticalDots:
      case PipelineType::cubeMap:
        return VelocityVariant { PipelineType::velocityObjectCullBack };
      case PipelineType::magnifyWhirlMosaic:
        return VelocityVariant { PipelineType::velocityObject };
      case PipelineType::texturedPlane:
        return VelocityVariant { PipelineType::velocityTexturedPlane };
      case PipelineType::curtain:
      case PipelineType::bumpyCurtain:
        return VelocityVariant { PipelineType::velocityCurtain, true };
      case PipelineType::volumeSurface:
        return VelocityVariant { PipelineType::velocityVolumeSurface };
      default:
        break;
    }

    return std::nullopt;
  }

  // The G-buffer pipeline that draws a main pass pipeline's geometry, or none when the G-buffer does not hold it. In a
  // view with a G-buffer these draw in the G-buffer pass, which comes first, in place of the velocity pass, and the
  // rest stay in the velocity pass, which then comes after the scene pass.
  [[nodiscard]] constexpr std::optional<PipelineType> gbufferPipelineFor(const PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case PipelineType::object:
        return PipelineType::gbufferObject;
      case PipelineType::volumeSurface:
        return PipelineType::gbufferVolumeSurface;
      default:
        break;
    }

    return std::nullopt;
  }

  // The velocity variant the velocity pass draws a main pass pipeline's geometry with, or none when it has none or the
  // view's G-buffer pass draws it instead. After a G-buffer pass the two share one depth, so what is nearest of both
  // holds the pixel's velocity and depth, and the G-buffer's surface keeps a tie.
  [[nodiscard]] constexpr std::optional<VelocityVariant> velocityPassPipelineFor(const PipelineType pipelineType,
                                                                                 const bool gbuffer)
  {
    return gbuffer && gbufferPipelineFor(pipelineType) ? std::nullopt : velocityPipelineFor(pipelineType);
  }

} // namespace vke

#endif //VKE_PIPELINETYPES_H
