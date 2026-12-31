#include "View.h"
#include "RenderTarget.h"
#include "components/camera/Camera.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/logicalDevice/MemoryRecovery.h"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>

namespace vke {

  View::View(std::shared_ptr<LogicalDevice> logicalDevice,
             ViewConfig config,
             const uint32_t slot,
             const vk::CommandPool commandPool,
             std::shared_ptr<const RenderTargetLayouts> layouts)
    : DeviceObject(std::move(logicalDevice)),
      m_name(std::move(config.name)),
      m_presentation(config.presentation),
      m_slot(slot),
      m_camera(std::move(config.camera)),
      m_fieldOfView(config.fieldOfViewDegrees),
      m_nearPlane(config.nearPlane),
      m_farPlane(config.farPlane),
      m_draws2D(config.draws2D),
      m_directionalShadows(config.directionalShadows),
      m_drawsGrid(config.drawsGrid),
      m_commandPool(commandPool),
      m_layouts(std::move(layouts))
  {
    // The same checks as setProjectionParameters, so a view never holds a projection the renderers can't use
    setProjectionParameters(config.fieldOfViewDegrees, config.nearPlane, config.farPlane);

    setPostProcessSettings(config.postProcess);

    setSkySettings(config.sky);

    setShading(config.shading);

    setRenderResolution(config.resolution);

    m_renderTarget = std::make_shared<RenderTarget>(m_logicalDevice, m_commandPool, m_layouts);
  }

  View::~View() = default;

  void View::destroyVulkanObjects()
  {
    m_overlay = nullptr;

    m_renderTarget.reset();
    m_layouts.reset();
  }

  const std::string& View::getName() const
  {
    return m_name;
  }

  ViewPresentation View::getPresentation() const
  {
    return m_presentation;
  }

  ViewMask View::getViewMask() const
  {
    return ViewMask::fromSlot(m_slot);
  }

  void View::setCameraParameters(const glm::vec3 position,
                                 const glm::mat4& viewMatrix)
  {
    m_cameraPosition = position;
    m_viewMatrix = viewMatrix;
  }

  void View::setProjectionParameters(const float fieldOfViewDegrees,
                                     const float nearPlane,
                                     const float farPlane)
  {
    // Infinite or NaN values would make the projection, and the ray tracer's inverse of it, NaN.
    if (!std::isfinite(fieldOfViewDegrees) || !(fieldOfViewDegrees > 0.0f && fieldOfViewDegrees < 180.0f))
    {
      throw std::invalid_argument("field of view must be between 0 and 180 degrees");
    }

    if (!std::isfinite(nearPlane) || !std::isfinite(farPlane) || !(nearPlane > 0.0f && farPlane > nearPlane))
    {
      throw std::invalid_argument("clip planes must be finite and satisfy 0 < near < far");
    }

    m_fieldOfView = fieldOfViewDegrees;
    m_nearPlane = nearPlane;
    m_farPlane = farPlane;
  }

  void View::setPostProcessSettings(const PostProcessSettings& settings)
  {
    if (!isValidPostProcessSettings(settings))
    {
      throw std::invalid_argument(
        "post process settings must be finite with minEv <= maxEv, speeds, bloom intensity and threshold not negative, "
        "bloom knee in [0, 1], bloom radius in (0, 4], the TAA current weight in [0.02, 0.5], fog density and "
        "height falloff in [0, 10], fog base height in [-1000000, 1000000], fog albedo in [0, 1], fog anisotropy in "
        "(-0.95, 0.95), fog max distance in (0, 1000000], fog ambient intensity in [0, 100] and known enum values "
        "(debug view included)");
    }

    m_postProcess = settings;
  }

  const PostProcessSettings& View::getPostProcessSettings() const
  {
    return m_postProcess;
  }

  void View::setSkySettings(const SkySettings& settings)
  {
    if (!isValidSkySettings(settings))
    {
      throw std::invalid_argument(
        "sky settings must be finite with colors and the star intensity in [0, 1000], the horizon falloff in "
        "[0.01, 1000], a disc direction that is not zero, the disc's angular radius in (0, 90] degrees, its glow "
        "intensity in [0, 10] and glow falloff in [1, 10000], and the star density in [0, 1]");
    }

    m_sky = settings;
  }

  const SkySettings& View::getSkySettings() const
  {
    return m_sky;
  }

  void View::setShading(const ViewShading shading)
  {
    if (!isValidViewShading(shading))
    {
      throw std::invalid_argument("a view's shading must be forward or deferred");
    }

    m_shading = shading;
  }

  ViewShading View::getShading() const
  {
    return m_shading;
  }

  void View::setDirectionalShadows(const bool directionalShadows)
  {
    m_directionalShadows = directionalShadows;
  }

  bool View::getDirectionalShadows() const
  {
    return m_directionalShadows;
  }

  void View::setDrawsGrid(const bool drawsGrid)
  {
    m_drawsGrid = drawsGrid;
  }

  bool View::getDrawsGrid() const
  {
    return m_drawsGrid;
  }

  void View::resetMotionHistory()
  {
    m_motionHistoryReset = true;
  }

  void View::setCamera(std::shared_ptr<Camera> camera)
  {
    m_camera = std::move(camera);
  }

  std::shared_ptr<Camera> View::getCamera() const
  {
    return m_camera;
  }

  glm::vec3 View::getCameraPosition() const
  {
    return m_cameraPosition;
  }

  glm::mat4 View::getViewMatrix() const
  {
    return m_viewMatrix;
  }

  float View::getFieldOfView() const
  {
    return m_fieldOfView;
  }

  float View::getNearPlane() const
  {
    return m_nearPlane;
  }

  float View::getFarPlane() const
  {
    return m_farPlane;
  }

  void View::setDraws2D(const bool draws2D)
  {
    m_draws2D = draws2D;
  }

  bool View::getDraws2D() const
  {
    return m_draws2D;
  }

  bool View::isFocused() const
  {
    return m_isFocused;
  }

  bool View::isHovered() const
  {
    return m_isHovered;
  }

  bool View::isRightDragged() const
  {
    return m_ownsRightDrag;
  }

  ViewRect View::getRect() const
  {
    return m_rect;
  }

  void View::setRenderResolution(const RenderResolution& resolution)
  {
    if (!isValidRenderResolution(resolution))
    {
      throw std::invalid_argument(
        "a render resolution needs a scale in [0.25, 1] and a target height of 0 or in [64, 16384]");
    }

    m_resolution = resolution;
  }

  const RenderResolution& View::getRenderResolution() const
  {
    return m_resolution;
  }

  vk::Extent2D View::getExtent() const
  {
    return m_extent;
  }

  vk::Extent2D View::getShownExtent() const
  {
    return m_shownExtent;
  }

  void View::setOverlay(ViewOverlayCallback callback)
  {
    m_overlay = std::move(callback);
  }

  const std::shared_ptr<RenderTarget>& View::getRenderTarget() const
  {
    return m_renderTarget;
  }

  void View::retireRenderTarget()
  {
    if (m_renderTarget && m_logicalDevice)
    {
      // Whatever the frames in flight still use goes with it
      m_logicalDevice->retire(std::move(m_renderTarget));
    }

    m_renderTarget.reset();
  }

  void View::releaseStaleImages()
  {
    if (!renderImagesStale(m_sizedShownExtent, m_renderTarget->getExtent(), m_resolution))
    {
      return;
    }

    auto imageless = std::make_shared<RenderTarget>(m_logicalDevice, m_commandPool, m_layouts);

    m_logicalDevice->retireFromPreviousFrame(std::exchange(m_renderTarget, std::move(imageless)));
  }

  bool View::resizeRenderTarget(const vk::Extent2D extent)
  {
    const vk::Extent2D current = m_renderTarget->getExtent();
    const ViewTargetResize resize = chooseViewTargetResize(current.width, current.height, extent.width, extent.height);

    if (resize == ViewTargetResize::none)
    {
      m_sizingRetry.succeed();

      return true;
    }

    // What the images need is not known until they are made, so only the wait counts
    if (!m_sizingRetry.isDue(0))
    {
      return false;
    }

    try
    {
      sizeRenderTarget(resize, extent);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      if (!m_sizingRetry.hasFailed())
      {
        std::cerr << "View '" << m_name << "' is not drawn until there is memory for its images (" << error.what() << ")"
                  << std::endl;
      }

      m_sizingRetry.fail(0);

      return false;
    }

    m_sizingRetry.succeed();

    return true;
  }

  void View::sizeRenderTarget(const ViewTargetResize resize,
                              const vk::Extent2D extent)
  {
    if (resize == ViewTargetResize::replace)
    {
      try
      {
        replaceRenderTarget(extent);

        return;
      }
      catch (const vk::SystemError& error)
      {
        if (!isOutOfMemory(error))
        {
          throw;
        }
      }

      // No memory for both, so the old one, which this frame has not used, makes way first
      auto imageless = std::make_shared<RenderTarget>(m_logicalDevice, m_commandPool, m_layouts);

      m_logicalDevice->retireFromPreviousFrame(std::exchange(m_renderTarget, std::move(imageless)));
    }

    // Only the first failure is worth waiting for the GPU: by the next attempt, all that was retired has been freed
    m_renderTarget->recreateImageResources(extent, m_sizingRetry.hasFailed() ? MemoryRecovery::none
                                                                             : MemoryRecovery::reclaim);
  }

  bool View::applySampleCount()
  {
    if (!m_renderTarget->needsNewSceneAttachments())
    {
      return true;
    }

    try
    {
      m_renderTarget->recreateSceneAttachments();

      return true;
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }
    }

    auto imageless = std::make_shared<RenderTarget>(m_logicalDevice, m_commandPool, m_layouts);

    m_logicalDevice->retireFromPreviousFrame(std::exchange(m_renderTarget, std::move(imageless)));

    return false;
  }

  void View::replaceRenderTarget(const vk::Extent2D extent)
  {
    // Built whole before the old one is retired, so a throw leaves the view its old target
    auto replacement = std::make_shared<RenderTarget>(m_logicalDevice, m_commandPool, m_layouts);

    // sizeRenderTarget has a way to go on without the memory for both
    replacement->recreateImageResources(extent, MemoryRecovery::none);

    // Copied rather than moved, so the view still holds the old target if retire throws
    m_logicalDevice->retire(m_renderTarget);

    m_renderTarget = std::move(replacement);
  }

} // namespace vke
