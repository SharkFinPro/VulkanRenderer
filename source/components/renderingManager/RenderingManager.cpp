#include "RenderingManager.h"
#include "components/assets/volume/VolumeLoading.h"
#include "FrameScheduler.h"
#include "Fog.h"
#include "FogTarget.h"
#include "ImageResource.h"
#include "Exposure.h"
#include "BloomPass.h"
#include "BloomTarget.h"
#include "PostChain.h"
#include "RenderTarget.h"
#include "RenderTargetLayouts.h"
#include "Sky.h"
#include "Temporal.h"
#include "TemporalTarget.h"
#include "GBuffer.h"
#include "GBufferTarget.h"
#include "Velocity.h"
#include "VelocityTarget.h"
#include "View.h"
#include "ViewRecording.h"
#include "renderer2D/Renderer2D.h"
#include "renderer3D/Renderer3D.h"
#include "components/assets/AssetManager.h"
#include "components/assets/textures/Texture3D.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/commandBuffer/SecondaryCommandBuffer.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "components/imGui/ImGuiInstance.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/profiler/Profiler.h"
#include "components/lighting/LightTileBuffers.h"
#include "components/lighting/LightingManager.h"
#include "components/uploadQueue/UploadQueue.h"
#include "components/window/SwapChain.h"
#include "components/window/Window.h"
#include "renderer3D/MousePicker.h"
#include "utilities/Frustum.h"
#include <glm/matrix.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <vulkan/vulkan_raii.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>

namespace vke {

  RenderingManager::RenderingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                                     std::shared_ptr<Surface> surface,
                                     std::shared_ptr<Window> window,
                                     const bool rayTracingEnabled,
                                     const bool mergeStaticShadowCasters,
                                     const PresentMode presentMode,
                                     const double frameRateLimit,
                                     const double volumeMeshMillisecondsPerFrame,
                                     const std::shared_ptr<AssetManager>& assetManager,
                                     std::shared_ptr<UploadQueue> uploadQueue)
    : DeviceObject(std::move(logicalDevice)),
      m_uploadQueue(std::move(uploadQueue)),
      m_surface(std::move(surface)),
      m_window(std::move(window)),
      m_jobPool(assetManager->getJobPool()),
      m_renderer2D(std::make_shared<Renderer2D>(m_logicalDevice, assetManager)),
      m_rayTracingEnabled(rayTracingEnabled && m_logicalDevice->getPhysicalDevice()->supportsRayTracing()),
      m_mergesStaticShadowCasters(mergeStaticShadowCasters),
      m_requestedRayTracedPath(requestedRayTracedPath(std::getenv("VKE_RAY_QUERY_SHADING"),
                                                      std::getenv("VKE_RAY_QUERY_PRIMARY"))),
      m_presentModePreference(presentMode)
  {
    m_frameLimiter.setTargetFrameRate(frameRateLimit);
    setVolumeMeshTimeBudget(volumeMeshMillisecondsPerFrame);

    createCommandPool();

    m_profiler = std::make_shared<Profiler>(m_logicalDevice);

    m_frameScheduler = std::make_shared<FrameScheduler>(m_logicalDevice, m_profiler);

    m_renderer3D = std::make_shared<Renderer3D>(m_logicalDevice, assetManager);
    m_renderer3D->setStaticShadowCasterMerging(m_mergesStaticShadowCasters);

    m_offscreenCommandBuffer = std::make_shared<CommandBuffer>(m_logicalDevice, m_commandPool, "Offscreen");
    m_swapchainCommandBuffer = std::make_shared<CommandBuffer>(m_logicalDevice, m_commandPool, "Swapchain");

    m_offscreenCommandBuffer->setProfiler(m_profiler.get());
    m_swapchainCommandBuffer->setProfiler(m_profiler.get());

    m_swapChain = std::make_shared<SwapChain>(m_logicalDevice, m_window, m_surface, m_presentModePreference);
    m_supportedPresentModes = supportedPresentModes(m_logicalDevice->getPhysicalDevice()->getSwapChainSupport().presentModes);
    m_frameScheduler->updateRenderFinishedSemaphores(static_cast<uint32_t>(m_swapChain->getImages().size()));

    m_renderTargetLayouts = std::make_shared<RenderTargetLayouts>(m_logicalDevice);

    createBlueNoise();

    m_framebufferResizeEventListener = m_window->on<FramebufferResizeEvent>([this]([[maybe_unused]] const FramebufferResizeEvent& e) {
      m_framebufferResized = true;
    });
  }

  RenderingManager::~RenderingManager()
  {
    if (m_window)
    {
      m_window->removeListener(m_framebufferResizeEventListener);
    }
  }

  void RenderingManager::destroyVulkanObjects()
  {
    m_window->removeListener(m_framebufferResizeEventListener);

    // Views go first, newest first; the application may keep any of them, inert
    for (auto it = m_views.rbegin(); it != m_views.rend(); ++it)
    {
      (*it)->shutdown();
    }

    m_views.clear();
    m_renderedViews.clear();
    m_viewInfos.clear();

    // The renderers and the frame scheduler stay, inert, for whoever got them from the getters
    m_renderer3D->shutdown();
    m_renderer2D->shutdown();

    m_swapChain.reset();
    m_swapchainCommandBuffer.reset();
    m_viewCommandBuffers.clear();
    m_offscreenCommandBuffer.reset();
    m_blueNoiseDescriptorSet->shutdown();
    m_blueNoiseDescriptorSet.reset();
    m_blueNoiseTexture->shutdown();
    m_blueNoiseTexture.reset();
    m_blueNoiseDescriptorPool.clear();
    m_commandPool.clear();
    m_renderTargetLayouts.reset();

    m_window.reset();
    m_surface.reset();
    m_uploadQueue.reset();

    m_frameScheduler->shutdown();
    m_profiler->shutdown();
  }

  void RenderingManager::doRendering(const std::shared_ptr<PipelineManager>& pipelineManager,
                                     const std::shared_ptr<LightingManager>& lightingManager,
                                     const uint32_t currentFrame)
  {
    requireActive("RenderingManager::doRendering");

    measureFrameSeconds();
    ++m_frameIndex;

    // Before the views are laid out, which creates images with the count
    updateSampleCount(pipelineManager.get());

    m_renderer3D->beginFrame();
    m_renderer3D->getMousePicker()->beginFrame();

    for (const auto& view : m_views)
    {
      view->m_requests.restoreLost();
    }

    {
      const CpuProfileScope posesScope(*m_profiler, "Poses");

      m_renderer3D->poseRigs();
    }

    // Before anything reads the submissions, and before the readback sets the flags of the objects submitted
    m_renderer3D->finishSubmissions();

    // The frame that last used this slot has completed (FrameScheduler::beginFrame waited for it).
    m_renderer3D->resolveMousePicking(currentFrame);

    // Frames that end before the views are laid out would otherwise miss the release.
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
      for (const auto& view : m_views)
      {
        view->m_ownsRightDrag = false;
      }
    }

    if (isMinimized())
    {
      renderWithoutSwapchain(pipelineManager, lightingManager, currentFrame);
      return;
    }

    // The window's size changes as events are polled, before this. Images of the old size could no longer be presented,
    // so during a resize no frame would ever show.
    if (m_framebufferResized)
    {
      // Still set if this throws, so the next frame tries again
      m_framebufferResized = !recreateSwapChain();
    }

    uint32_t imageIndex;
    vk::Result result;

    {
      const CpuProfileScope acquireScope(*m_profiler, "Acquire", true);

      result = m_frameScheduler->acquireNextImage(m_swapChain->getSwapChain(), &imageIndex);
    }

    if (result == vk::Result::eErrorOutOfDateKHR)
    {
      m_framebufferResized = false;
      if (!recreateSwapChain())
      {
        renderWithoutSwapchain(pipelineManager, lightingManager, currentFrame);
        return;
      }

      // The frame is abandoned with any compute work already submitted; bring the timeline up
      // to the frame's final value (recreateSwapChain left the device idle).
      m_frameScheduler->completeAbortedFrame();
      return;
    }

    if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR)
    {
      throw std::runtime_error("failed to acquire swap chain image!");
    }

    {
      const CpuProfileScope viewsScope(*m_profiler, "Views");

      renderGuiViews(currentFrame);
    }

    recordOffscreenCommandBuffer(pipelineManager, lightingManager, currentFrame);

    recordSwapchainCommandBuffer(pipelineManager, currentFrame, imageIndex);

    {
      const CpuProfileScope presentScope(*m_profiler, "Present", true);

      result = m_frameScheduler->queuePresent(m_swapChain->getSwapChain(), imageIndex);
    }

    if (result == vk::Result::eErrorOutOfDateKHR || result == vk::Result::eSuboptimalKHR)
    {
      // Rebuilt by the next frame, at the size the window has by then
      m_framebufferResized = true;
    }
    else if (result != vk::Result::eSuccess)
    {
      throw std::runtime_error("failed to present swap chain image!");
    }
  }

  void RenderingManager::abandonFrame()
  {
    requireActive("RenderingManager::abandonFrame");

    if (!m_frameScheduler->abandonFrame())
    {
      // Unless it never began, the frame drew to its image, which presenting may have failed to give back. A new
      // swapchain does.
      m_framebufferResized = true;
    }
  }

  std::shared_ptr<View> RenderingManager::createView(ViewConfig config)
  {
    requireActive("RenderingManager::createView");

    if (isViewListLocked())
    {
      throw std::logic_error("RenderingManager::createView: called while views are laid out (from an overlay)");
    }

    std::vector<LiveViewInfo> live;
    live.reserve(m_views.size());

    uint32_t usedSlots = 0;

    for (const auto& view : m_views)
    {
      live.push_back({ view->getName(), view->getPresentation() });

      usedSlots |= view->getViewMask().getBits();
    }

    const ViewValidation validation = validateNewView(config.name, config.presentation, live);

    if (validation != ViewValidation::valid)
    {
      throw std::invalid_argument(describeViewValidation(validation));
    }

    // validateNewView found fewer than 32 live views, so a slot is free
    const uint32_t slot = chooseViewSlot(usedSlots).value();

    auto view = std::make_shared<View>(m_logicalDevice, std::move(config), slot, *m_commandPool, m_renderTargetLayouts);

    m_views.push_back(view);
    m_hasApplicationViews = m_hasApplicationViews || view->getPresentation() == ViewPresentation::application;

    return view;
  }

  void RenderingManager::destroyView(const std::shared_ptr<View>& view)
  {
    if (isViewListLocked())
    {
      throw std::logic_error("RenderingManager::destroyView: called while views are laid out (from an overlay)");
    }

    const auto it = std::ranges::find(m_views, view);

    if (it == m_views.end())
    {
      return;
    }

    // The argument may be the list's own entry (getViews().back()), which the erase destroys or shifts another view into
    const std::shared_ptr<View> destroyedView = *it;

    m_views.erase(it);

    // Its slot goes to the next view created, which must not inherit the lines kept for this one
    m_renderer3D->forgetView(destroyedView->getViewMask());

    // Frames in flight may still use the view's images, so they are retired rather than destroyed
    destroyedView->retireRenderTarget();

    destroyedView->clearLayout();

    destroyedView->shutdown();
  }

  const std::vector<std::shared_ptr<View>>& RenderingManager::getViews() const
  {
    return m_views;
  }

  vk::DescriptorSetLayout RenderingManager::getOffscreenImageDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getOffscreenImageDescriptorSetLayout");

    return m_renderTargetLayouts->getOffscreenImageDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getOutlineMaskDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getOutlineMaskDescriptorSetLayout");

    return m_renderTargetLayouts->getOutlineMaskDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getRayTracingImagesDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getRayTracingImagesDescriptorSetLayout");

    return m_renderTargetLayouts->getRayTracingImagesDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getRayTracingOutputDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getRayTracingOutputDescriptorSetLayout");

    return m_renderTargetLayouts->getRayTracingOutputDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getExposureDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getExposureDescriptorSetLayout");

    return m_renderTargetLayouts->getExposureDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getVelocityImagesDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getVelocityImagesDescriptorSetLayout");

    return m_renderTargetLayouts->getVelocityImagesDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getGBufferDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getGBufferDescriptorSetLayout");

    return m_renderTargetLayouts->getGBufferDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getFogDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getFogDescriptorSetLayout");

    return m_renderTargetLayouts->getFogDescriptorSetLayout();
  }

  vk::Format RenderingManager::getSwapChainImageFormat() const
  {
    requireActive("RenderingManager::getSwapChainImageFormat");

    return m_swapChain->getImageFormat();
  }

  bool RenderingManager::recreateSwapChain()
  {
    requireActive("RenderingManager::recreateSwapChain");

    // A minimized window has no size to build a swapchain for. Frames go on without one (detached windows are still on
    // screen) until the window is restored, when this is retried.
    if (isMinimized())
    {
      m_framebufferResized = true;
      return false;
    }

    m_frameScheduler->releaseHeldImage();

    m_logicalDevice->waitIdle();

    m_logicalDevice->getPhysicalDevice()->updateSwapChainSupportDetails();
    m_supportedPresentModes = supportedPresentModes(m_logicalDevice->getPhysicalDevice()->getSwapChainSupport().presentModes);

    auto newSwapChain = std::make_shared<SwapChain>(m_logicalDevice, m_window, m_surface, m_presentModePreference,
                                                    m_swapChain.get());
    m_swapChain = std::move(newSwapChain);

    m_frameScheduler->updateRenderFinishedSemaphores(static_cast<uint32_t>(m_swapChain->getImages().size()));

    return true;
  }

  bool RenderingManager::isMinimized() const
  {
    int width = 0, height = 0;
    m_window->getFramebufferSize(&width, &height);

    return width == 0 || height == 0;
  }

  void RenderingManager::renderWithoutSwapchain(const std::shared_ptr<PipelineManager>& pipelineManager,
                                                const std::shared_ptr<LightingManager>& lightingManager,
                                                const uint32_t currentFrame)
  {
    // With nothing on screen, wait for the window system rather than render frames nobody sees.
    if (!ImGuiInstance::hasVisibleDetachedWindows())
    {
      // No view is laid out, and the wait below may be long
      for (const auto& view : m_views)
      {
        view->releaseStaleImages();
      }

      m_frameScheduler->submitFrameEndWithoutSwapchain();

      const CpuProfileScope minimizedScope(*m_profiler, "Minimized", true);

      // Without detached windows ImGui has no minimized state for the main window, and its next frame would lay the
      // dockspace out at zero size, so wait for the window to be restored. With them, one event is enough to look again.
      if (!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable))
      {
        while (isMinimized())
        {
          m_window->waitForEvents();
        }
      }
      else
      {
        m_window->waitForEvents();
      }

      return;
    }

    // A view may be in one of the detached windows.
    {
      const CpuProfileScope viewsScope(*m_profiler, "Views");

      renderGuiViews(currentFrame);
    }

    recordOffscreenCommandBuffer(pipelineManager, lightingManager, currentFrame);

    {
      const CpuProfileScope detachedScope(*m_profiler, "Detached windows");

      ImGuiInstance::renderDetachedWindows();
    }

    m_frameScheduler->submitFrameEndWithoutSwapchain();
  }

  void RenderingManager::createNewFrame() const
  {
    requireActive("RenderingManager::createNewFrame");

    m_renderer2D->createNewFrame();

    m_renderer3D->createNewFrame();
  }

  std::shared_ptr<Renderer2D> RenderingManager::getRenderer2D() const
  {
    return m_renderer2D;
  }

  std::shared_ptr<Renderer3D> RenderingManager::getRenderer3D() const
  {
    return m_renderer3D;
  }

  std::shared_ptr<FrameScheduler> RenderingManager::getFrameScheduler() const
  {
    return m_frameScheduler;
  }

  std::shared_ptr<Profiler> RenderingManager::getProfiler() const
  {
    return m_profiler;
  }

  bool RenderingManager::supportsRayTracing() const
  {
    requireActive("RenderingManager::supportsRayTracing");

    return m_logicalDevice->getPhysicalDevice()->supportsRayTracing();
  }

  void RenderingManager::enableRayTracing()
  {
    requireActive("RenderingManager::enableRayTracing");

    if (!m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      return;
    }

    m_rayTracingEnabled = true;
  }

  void RenderingManager::disableRayTracing()
  {
    m_rayTracingEnabled = false;
  }

  bool RenderingManager::isRayTracingEnabled() const
  {
    return m_rayTracingEnabled;
  }

  void RenderingManager::setStaticShadowCasterMerging(const bool merges)
  {
    m_mergesStaticShadowCasters = merges;
    m_renderer3D->setStaticShadowCasterMerging(merges);
  }

  bool RenderingManager::isStaticShadowCasterMergingEnabled() const
  {
    return m_mergesStaticShadowCasters;
  }

  void RenderingManager::setParticleSorting(const bool sorts)
  {
    m_renderer3D->setParticleSorting(sorts);
  }

  bool RenderingManager::isParticleSortingEnabled() const
  {
    return m_renderer3D->isParticleSortingEnabled();
  }

  void RenderingManager::setLevelOfDetail(const LevelOfDetail& levelOfDetail)
  {
    requireActive("RenderingManager::setLevelOfDetail");

    m_renderer3D->setLevelOfDetail(levelOfDetail);
  }

  const LevelOfDetail& RenderingManager::getLevelOfDetail() const
  {
    return m_renderer3D->getLevelOfDetail();
  }

  void RenderingManager::setPoseUpdateRate(const PoseUpdateRate& rate)
  {
    requireActive("RenderingManager::setPoseUpdateRate");

    m_renderer3D->setPoseUpdateRate(rate);
  }

  const PoseUpdateRate& RenderingManager::getPoseUpdateRate() const
  {
    return m_renderer3D->getPoseUpdateRate();
  }

  void RenderingManager::renderGuiViews(const uint32_t currentFrame)
  {
    // Overlays run in this loop; createView and destroyView refuse to change the list under it
    const ViewLayoutGuard layoutGuard(m_layingOutViews);

    for (const auto& view : m_views)
    {
      if (view->getPresentation() == ViewPresentation::mainWindow)
      {
        renderGuiMainWindowView(*view, currentFrame);
      }
      else if (view->getPresentation() == ViewPresentation::imGuiWindow)
      {
        renderGuiWindowView(*view, currentFrame);
      }
    }

    if (m_hasApplicationViews)
    {
      // After the others, whose overlays may place one
      for (const auto& view : m_views)
      {
        if (view->getPresentation() == ViewPresentation::application)
        {
          layOutApplicationView(*view, currentFrame);
        }
      }

      resolveViewImagePlaceholders();
    }

    releaseHiddenViewImages();
  }

  bool RenderingManager::isViewListLocked() const
  {
    return m_layingOutViews || std::ranges::any_of(m_views, [](const std::shared_ptr<View>& view) {
      return view->m_runningOverlay;
    });
  }

  void RenderingManager::releaseHiddenViewImages() const
  {
    for (const auto& view : m_views)
    {
      if (view->m_extent.width == 0 || view->m_extent.height == 0)
      {
        view->releaseStaleImages();
      }
    }
  }

  bool RenderingManager::resizeView(View& view,
                                    const vk::Extent2D shown,
                                    const uint32_t currentFrame) const
  {
    const vk::Extent2D extent = renderExtent(shown, view.m_resolution, view.getMaxImageDimension());
    const bool sized = view.resizeRenderTarget(extent);

    if (sized)
    {
      view.m_sizedShownExtent = shown;
    }

    view.m_extent = sized ? extent : vk::Extent2D {};
    view.m_shownExtent = sized ? shown : vk::Extent2D {};

    const std::optional<uint32_t> kept = sized ? view.m_renderTarget->getKeptImage(shown) : std::nullopt;

    const bool picks = viewTakesPick(view.m_isHovered, m_renderer3D->getMousePicker()->hasActiveRequest());

    view.m_renderNow = sized && viewNeedsRender(view.m_rendering, view.m_requests.waiting(), kept.has_value(), picks);
    view.m_shownSlot = view.m_renderNow ? currentFrame : kept.value_or(currentFrame);

    // Here rather than once rendered, so a request made later in the frame, from an overlay, is kept for the next
    if (view.m_renderNow)
    {
      view.m_requests.take();
    }

    return sized;
  }

  float RenderingManager::pixelsPer2DUnit(const float framebufferScale) const
  {
    // The 2D pass works in the main window's logical units (its pixels over its content scale). The main window's
    // framebuffer scale converts ImGui units there to pixels, so a view detached to a display with another
    // density still gets 2D content at the same size.
    return framebufferScale * m_window->getContentScale() / ImGui::GetMainViewport()->FramebufferScale.x;
  }

  void RenderingManager::renderGuiMainWindowView(View& view,
                                                 const uint32_t currentFrame)
  {
    const vk::Extent2D extent = m_swapChain->getExtent();

    view.m_isHovered = !ImGui::GetIO().WantCaptureMouse;

    if (extent.width == 0 || extent.height == 0 || !resizeView(view, extent, currentFrame))
    {
      view.clearLayout();
      return;
    }

    view.m_pixelsPer2DUnit = m_window->getContentScale();

    view.m_isFocused = view.m_isHovered;

    view.updateRightDrag(view.m_isHovered);

    // A drag that leaves the view for a window keeps the keyboard moving the camera, as with a window view.
    view.m_isFocused = view.m_isFocused || view.m_ownsRightDrag;

    const auto mainViewport = ImGui::GetMainViewport();

    // The swapchain extent is framebuffer pixels; mainViewport->Size is already in the same ImGui screen coordinates as
    // Pos and MousePos, so it is what a caller mapping the cursor needs. mainViewport->Pos is (0, 0) with viewports
    // disabled, matching io.MousePos being main-window-client-relative there; with viewports enabled it is the main
    // window's actual screen position, matching io.MousePos being a screen coordinate.
    view.m_rect = ViewRect {
      .x = mainViewport->Pos.x,
      .y = mainViewport->Pos.y,
      .width = mainViewport->Size.x,
      .height = mainViewport->Size.y
    };

    if (view.m_overlay)
    {
      view.m_overlay(ImGui::GetBackgroundDrawList(mainViewport), view.m_rect);
    }
  }

  void RenderingManager::renderGuiWindowView(View& view,
                                             const uint32_t currentFrame)
  {
    // A window that is not docked sizes to its content, and an image with no room has none: give it a size to start from
    ImGui::SetNextWindowSize(ImVec2(480.0f, 320.0f), ImGuiCond_FirstUseEver);

    // Collapsed, or a dock tab that isn't in front: no items are submitted, so the view has no image and isn't rendered
    if (!ImGui::Begin(view.getName().c_str()))
    {
      view.clearLayout();
      ImGui::End();
      return;
    }

    view.m_isFocused = ImGui::IsWindowFocused();
    view.m_isHovered = ImGui::IsWindowHovered();

    const auto contentRegionAvailable = ImGui::GetContentRegionAvail();

    // The content region is in ImGui units, which are points rather than pixels where the window system scales
    // coordinates (macOS Retina, scaled Wayland). The view is rendered at the pixel size it covers in the window it is
    // in, or ImGui would stretch a lower-resolution image over it.
    const ImVec2 framebufferScale = ImGui::GetWindowViewport()->FramebufferScale;

    const vk::Extent2D currentExtent {
      .width = static_cast<uint32_t>(std::max(0.0f, contentRegionAvailable.x * framebufferScale.x)),
      .height = static_cast<uint32_t>(std::max(0.0f, contentRegionAvailable.y * framebufferScale.y))
    };

    view.m_pixelsPer2DUnit = pixelsPer2DUnit(framebufferScale.x);

    if (currentExtent.width == 0 || currentExtent.height == 0 || !resizeView(view, currentExtent, currentFrame))
    {
      view.m_extent = vk::Extent2D{};
      view.m_shownExtent = vk::Extent2D{};
      view.m_rect = ViewRect{};
      view.m_ownsRightDrag = false;
      ImGui::End();
      return;
    }

    // The picker compares this against io.MousePos, which is an absolute screen coordinate once windows can
    // detach (and main-window-client-relative, matching this, with viewports disabled), so no window-relative
    // origin needs subtracting here.
    const ImVec2 imagePos = ImGui::GetCursorScreenPos();

    view.m_rect = ViewRect {
      .x = imagePos.x,
      .y = imagePos.y,
      .width = contentRegionAvailable.x,
      .height = contentRegionAvailable.y
    };

    // A set the view owns, so views don't use up ImGui's fixed descriptor pool
    const auto offscreenImageDescriptorSet = view.m_renderTarget->getImGuiImageDescriptorSet(view.m_shownSlot);

    ImGui::Image(static_cast<ImTextureRef>(offscreenImageDescriptorSet), contentRegionAvailable);

    view.updateImageInput();

    if (view.m_overlay)
    {
      view.m_overlay(ImGui::GetWindowDrawList(), view.m_rect);
    }

    ImGui::End();
  }

  void RenderingManager::layOutApplicationView(View& view,
                                               const uint32_t currentFrame)
  {
    if (view.m_placedFrame != ImGui::GetFrameCount())
    {
      view.clearLayout();
      return;
    }

    const vk::Extent2D shown {
      .width = framebufferPixels(view.m_rect.width, view.m_placedScaleX),
      .height = framebufferPixels(view.m_rect.height, view.m_placedScaleY)
    };

    if (shown.width == 0 || shown.height == 0 || !resizeView(view, shown, currentFrame))
    {
      view.clearLayout();
      return;
    }

    view.m_pixelsPer2DUnit = pixelsPer2DUnit(view.m_placedScaleX);
  }

  void RenderingManager::resolveViewImagePlaceholders() const
  {
    std::array<ImTextureID, ViewMask::s_maxViews> images {};

    for (const auto& view : m_views)
    {
      if (view->getPresentation() == ViewPresentation::application && view->m_extent.width != 0)
      {
        const vk::DescriptorSet set = view->m_renderTarget->getImGuiImageDescriptorSet(view->m_shownSlot);

        images[view->m_slot] = static_cast<ImTextureRef>(set).GetTexID();
      }
    }

    // Every window's list, rather than pointers kept from drawImage, which would not cover a destroyed view
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
    {
      for (ImDrawCmd& command : window->DrawList->CmdBuffer)
      {
        const auto slot = command.TexRef._TexData ? std::nullopt : viewImagePlaceholderSlot(command.TexRef._TexID);

        if (!slot)
        {
          continue;
        }

        if (images[*slot])
        {
          command.TexRef._TexID = images[*slot];
          continue;
        }

        // The backend binds a command's texture even when it draws nothing, so it gets one that exists
        command.TexRef = ImGui::GetIO().Fonts->TexRef;
        command.ElemCount = 0;
      }
    }
  }

  void RenderingManager::setMultisampling(const Multisampling multisampling)
  {
    requireActive("RenderingManager::setMultisampling");

    if (!isValidMultisampling(multisampling))
    {
      throw std::invalid_argument("RenderingManager::setMultisampling: unknown multisampling");
    }

    m_multisampling = multisampling;
  }

  Multisampling RenderingManager::getMultisampling() const
  {
    return m_multisampling;
  }

  vk::SampleCountFlagBits RenderingManager::getSampleCount() const
  {
    requireActive("RenderingManager::getSampleCount");

    return m_logicalDevice->getSceneSampleCount();
  }

  void RenderingManager::updateSampleCount(PipelineManager* pipelineManager)
  {
    const bool anyViewForward = std::ranges::any_of(m_views, [](const std::shared_ptr<View>& view) {
      return view->getShading() == ViewShading::forward;
    });

    const vk::SampleCountFlagBits sampleCount = chooseSampleCount(
      m_multisampling, m_logicalDevice->getPhysicalDevice()->getSupportedSampleCounts(), anyViewForward);

    if (sampleCount == m_completedSampleCount)
    {
      return;
    }

    m_completedSampleCount.reset();
    m_logicalDevice->setSceneSampleCount(sampleCount);

    if (pipelineManager)
    {
      pipelineManager->recreateScenePipelines();
    }

    for (const auto& view : m_views)
    {
      // Without the memory the view is not drawn until resizeView has made it a new target
      if (!view->applySampleCount())
      {
        view->m_extent = vk::Extent2D {};
      }
    }

    m_completedSampleCount = sampleCount;
  }

  PresentMode RenderingManager::setPresentMode(const PresentMode mode)
  {
    requireActive("RenderingManager::setPresentMode");

    m_presentModePreference = mode;

    const auto support = m_logicalDevice->getPhysicalDevice()->getSwapChainSupport();
    const PresentMode expected = toPresentMode(choosePresentMode(mode, support.presentModes));

    // Rebuild only when the mode in use would change; the preference is kept for later rebuilds either way.
    if (expected != m_swapChain->getPresentMode())
    {
      m_framebufferResized = true;
    }

    return expected;
  }

  double RenderingManager::setFrameRateLimit(const double framesPerSecond)
  {
    return m_frameLimiter.setTargetFrameRate(framesPerSecond);
  }

  double RenderingManager::getFrameRateLimit() const
  {
    return m_frameLimiter.getTargetFrameRate();
  }

  void RenderingManager::setUploadBytesPerFrame(const uint64_t bytes)
  {
    requireActive("RenderingManager::setUploadBytesPerFrame");

    m_uploadQueue->setBytesPerFrame(bytes);
  }

  uint64_t RenderingManager::getUploadBytesPerFrame() const
  {
    requireActive("RenderingManager::getUploadBytesPerFrame");

    return m_uploadQueue->getBytesPerFrame();
  }

  void RenderingManager::setVolumeMeshTimeBudget(const double millisecondsPerFrame)
  {
    if (!std::isfinite(millisecondsPerFrame) || millisecondsPerFrame < 0.0)
    {
      throw std::invalid_argument("The volume mesh time budget must be finite and not negative.");
    }

    m_volumeMeshMilliseconds = millisecondsPerFrame;
  }

  double RenderingManager::getVolumeMeshTimeBudget() const
  {
    return m_volumeMeshMilliseconds;
  }

  void RenderingManager::appendVolumeViews(std::vector<VolumeView>& out) const
  {
    const auto hasArea = [](const std::shared_ptr<View>& view) {
      return view->m_extent.width > 0 && view->m_extent.height > 0;
    };

    // Before the first frame has laid a view out, a surface created up front still builds from the cameras outward
    const bool anyArea = std::ranges::any_of(m_views, hasArea);
    constexpr vk::Extent2D nominalExtent { 16, 9 };

    for (const auto& view : m_views)
    {
      if (anyArea && !hasArea(view))
      {
        continue;
      }

      const RenderInfo info {
        .extent = anyArea ? view->m_extent : nominalExtent,
        .fieldOfView = view->m_fieldOfView,
        .nearPlane = view->m_nearPlane,
        .farPlane = view->m_farPlane
      };

      out.push_back({ view->getViewMask(), info.getProjectionMatrix() * view->m_viewMatrix, view->m_cameraPosition });
    }
  }

  void RenderingManager::waitForFrameRateLimit()
  {
    m_frameLimiter.wait();
  }

  PresentMode RenderingManager::getPresentMode() const
  {
    return m_presentModePreference;
  }

  PresentMode RenderingManager::getActivePresentMode() const
  {
    requireActive("RenderingManager::getActivePresentMode");

    return m_swapChain->getPresentMode();
  }

  const std::vector<PresentMode>& RenderingManager::getSupportedPresentModes() const
  {
    return m_supportedPresentModes;
  }

  namespace {

    // The debug view that is the view's final post pass, as collectRenderedViews left its target
    [[nodiscard]] PostDebugView shownDebugView(const RenderTarget& target)
    {
      return target.getVelocityTarget() != nullptr ? target.getDebugView() : PostDebugView::none;
    }

    // The camera cut View::resetMotionHistory reports: the previous matrices and the temporal history start over
    void restartHistories(const RenderTarget& target)
    {
      if (VelocityTarget* velocityTarget = target.getVelocityTarget())
      {
        velocityTarget->getMotionHistory().reset();
      }

      if (TemporalTarget* temporalTarget = target.getTemporalTarget())
      {
        temporalTarget->restart();
      }
    }

  } // namespace

  RayTracedChoice RenderingManager::chooseViewRayTracedPath(View& view,
                                                          const LightingManager& lightingManager) const
  {
    const RayTracedChoice choice =
      m_renderer3D->chooseViewRayTracedPath(m_requestedRayTracedPath, view.getViewMask(), lightingManager);

    // A change of features alone has the same description
    if (!view.m_reportedRayTracedChoice || view.m_reportedRayTracedChoice->path != choice.path ||
        view.m_reportedRayTracedChoice->blocker != choice.blocker)
    {
      view.m_reportedRayTracedChoice = choice;

      std::cerr << "Ray traced view '" << view.getName() << "': " << describeRayTracedChoice(choice) << std::endl;
    }

    return choice;
  }

  bool RenderingManager::collectRenderedViews(const uint32_t currentFrame,
                                              const LightingManager& lightingManager)
  {
    m_renderedViews.clear();
    m_viewInfos.clear();
    m_viewFlags.clear();

    // After the views' overlays, the last to submit, and before the paths are chosen
    if (m_rayTracingEnabled)
    {
      m_renderer3D->summarizeTracedObjects();
    }

    for (const auto& view : m_views)
    {
      const bool shown = view->m_extent.width != 0 && view->m_extent.height != 0;
      const bool rendered = shown && view->m_renderNow;

      const RayTracedChoice rayChoice = rendered && m_rayTracingEnabled
        ? chooseViewRayTracedPath(*view, lightingManager)
        : RayTracedChoice {};

      // Before anything is recorded, since recording binds the sets of the bloom, the velocity and the G-buffer. A view
      // that keeps its image keeps the rest too, for the frame it is next asked for.
      if (view->m_renderTarget && (rendered || !shown))
      {
        if (rendered)
        {
          restartAfterGap(*view);
        }

        prepareViewTarget(*view, rendered, rayChoice.path);
      }

      if (!rendered)
      {
        continue;
      }

      m_renderedViews.push_back(view.get());

      m_viewInfos.push_back(RenderInfo {
        .commandBuffer = m_offscreenCommandBuffer,
        .currentFrame = currentFrame,
        .viewPosition = view->m_cameraPosition,
        .viewMatrix = view->m_viewMatrix,
        .extent = view->m_extent,
        .fieldOfView = view->m_fieldOfView,
        .nearPlane = view->m_nearPlane,
        .farPlane = view->m_farPlane,
        .viewMask = view->getViewMask(),
        .sky = &view->m_sky,
        .directionalShadows = view->m_directionalShadows,
        .drawsGrid = view->m_drawsGrid
      });

      setTargetInfo(m_viewInfos.back(), *view->m_renderTarget);
      m_viewInfos.back().pixelScale =
        static_cast<float>(view->m_extent.height) / static_cast<float>(view->m_shownExtent.height);
      m_viewInfos.back().sortParticles = m_renderer3D->sortsParticlesThisFrame();
      m_viewInfos.back().rayPath = rayChoice.path;
      m_viewInfos.back().rayFeatures = rayChoice.features;

      m_viewFlags.push_back(ViewFrameFlags {
        .rendered = true,
        .hovered = view->m_isHovered
      });
    }

    return !m_renderedViews.empty();
  }

  void RenderingManager::restartAfterGap(View& view) const
  {
    const uint64_t losses = view.m_submissions.getLosses();
    view.m_submissions.record();

    const bool lost = view.m_submissions.getLosses() != losses;

    if (lost)
    {
      // Its images may have been left without the contents and layouts recorded for them, so they are made anew
      view.m_renderTarget->setTemporalWanted(false);
    }

    if (lost || viewRenderedAfterGap(view.m_rendering, view.m_lastRenderedFrame, m_frameIndex))
    {
      view.resetMotionHistory();
      view.m_renderTarget->restartExposure();
    }
  }

  void RenderingManager::prepareViewTarget(View& view,
                                           const bool rendered,
                                           const RayTracedPath rayPath) const
  {
    RenderTarget& target = *view.m_renderTarget;
    const PostProcessSettings& settings = view.m_postProcess;
    const bool debug = rendered && settings.debugView != PostDebugView::none;
    // Whether the view shows the scene through its post effects, which a debug view replaces
    const bool effects = rendered && !debug;

    const ViewShading shading = effectiveShading(view.m_shading, m_rayTracingEnabled);
    // Ray query shading takes its first surfaces from a G-buffer
    const bool shadesFromGBuffer = rayPath == RayTracedPath::rayQueryGBuffer;

    // The debug view replaces the tonemap, so the bloom that would feed it has no use
    target.setBloomWanted(effects && bloomActive(settings.bloom));
    target.setVelocityWanted(rendered && (velocityWanted(settings, shading) || shadesFromGBuffer));
    // After the velocity images, which it shares
    target.setGBufferWanted(rendered && (gbufferWanted(settings, shading) || shadesFromGBuffer));
    target.setDeferred(shading == ViewShading::deferred);
    // Nor does the debug view show the resolve, so its history would only age
    target.setTemporalWanted(effects && taaActive(settings.taa));
    // After the velocity images, whose depth it reads
    target.setFogWanted(effects && fogActive(settings.fog), settings.fog.detail);
    target.setDebugView(debug ? settings.debugView : PostDebugView::none);

    if (view.m_motionHistoryReset)
    {
      view.m_motionHistoryReset = false;

      restartHistories(target);
    }
  }

  bool RenderingManager::hasFog(const RenderInfo& info)
  {
    return static_cast<bool>(info.fogSet);
  }

  void RenderingManager::setTargetInfo(RenderInfo& info,
                                       const RenderTarget& target)
  {
    setVelocityInfo(info, target.getVelocityTarget());

    setTemporalInfo(info, target.getTemporalTarget());

    FogTarget* const fogTarget = target.getFogTarget();
    info.fogSet = fogTarget ? fogTarget->getDescriptorSet(info.currentFrame) : vk::DescriptorSet {};
    info.gbuffer = target.getGBufferTarget() != nullptr;
    info.deferred = info.gbuffer && target.isDeferred();
  }

  void RenderingManager::setTemporalInfo(RenderInfo& info,
                                         TemporalTarget* temporalTarget)
  {
    if (!temporalTarget)
    {
      return;
    }

    // Once per rendered frame: the jitter phase moves on and the history's images swap roles
    info.jitter = temporalTarget->beginFrame().jitter;
  }

  void RenderingManager::setVelocityInfo(RenderInfo& info,
                                         VelocityTarget* velocityTarget)
  {
    if (!velocityTarget)
    {
      return;
    }

    // The camera's own matrices, which carry no jitter
    info.velocity = true;
    info.previousViewProjection =
      velocityTarget->getMotionHistory().advance(info.getProjectionMatrix() * info.viewMatrix);
  }

  void RenderingManager::recordSharedShadowMaps(const std::shared_ptr<PipelineManager>& pipelineManager,
                                                const std::shared_ptr<LightingManager>& lightingManager,
                                                const uint32_t currentFrame) const
  {
    if (!drawsShadowMaps())
    {
      return;
    }

    if (std::ranges::any_of(m_viewInfos, &RenderingManager::hasFog))
    {
      lightingManager->sampleShadowMapsInCompute();
    }

    const GpuProfileScope shadowScope(*m_offscreenCommandBuffer, "Shadow maps");

    m_renderer3D->renderShadowMaps(lightingManager, m_offscreenCommandBuffer, pipelineManager, currentFrame);
  }

  void RenderingManager::recordViews(const std::shared_ptr<PipelineManager>& pipelineManager,
                                     const std::shared_ptr<LightingManager>& lightingManager,
                                     const uint32_t currentFrame)
  {
    const size_t pickingIndex = choosePickingView(m_viewFlags).value_or(0);

    {
      const View& pickingView = *m_renderedViews[pickingIndex];
      const auto mousePicker = m_renderer3D->getMousePicker();

      // Before updateSceneData, which picks from what is under the cursor alone
      mousePicker->setViewportExtent(pickingView.m_extent);
      mousePicker->setViewportPos(ImVec2(pickingView.m_rect.x, pickingView.m_rect.y));
      mousePicker->setViewportDisplaySize(ImVec2(pickingView.m_rect.width, pickingView.m_rect.height));
      mousePicker->setSceneHovered(pickingView.m_isHovered);
    }

    // Before any pass that draws render objects, shadows included, and for ray tracing too, which rasterizes view-only
    // objects
    m_renderer3D->updateSceneData(m_viewInfos, pickingIndex, lightingManager, pipelineManager, m_rayTracingEnabled);

    m_renderer3D->recordSkinning(*m_offscreenCommandBuffer, *pipelineManager, currentFrame);

    if (std::ranges::any_of(m_renderedViews, [](const View* view) { return view->m_draws2D; }))
    {
      m_renderer2D->upload(currentFrame);
    }

    // Needs the views' draw lists, and writes the lighting set, so before anything binds it
    prepareLightTiles(*lightingManager, currentFrame);

    recordSharedShadowMaps(pipelineManager, lightingManager, currentFrame);

    // Every view's, before the first pass of any that reads them
    if (!m_lightTileCameras.empty())
    {
      const GpuProfileScope tileScope(*m_offscreenCommandBuffer, "Light tiles");

      pipelineManager->recordLightTiles(*m_offscreenCommandBuffer,
                                        lightingManager->getLightTileBuffers().getFrame(currentFrame));
    }

    bool traced = false;

    if (m_rayTracingEnabled)
    {
      const GpuProfileScope setupScope(*m_offscreenCommandBuffer, "Ray tracing setup");

      traced = m_renderer3D->prepareRayTracing(&m_viewInfos.front(), pipelineManager);
    }

    prepareViewRecording(traced, *pipelineManager, currentFrame);

    recordEachView(pickingIndex, traced, pipelineManager, lightingManager, currentFrame);
  }

  void RenderingManager::recordEachView(const size_t pickingIndex,
                                        const bool traced,
                                        const std::shared_ptr<PipelineManager>& pipelineManager,
                                        const std::shared_ptr<LightingManager>& lightingManager,
                                        const uint32_t currentFrame)
  {
    const CpuProfileScope viewsScope(*m_profiler, "Record views");

    const auto record = [&](const size_t i) {
      recordView(i, i == pickingIndex, traced, pipelineManager, lightingManager);
    };

    if (const std::shared_ptr<JobPool> pool = chooseViewRecordingPool())
    {
      assignViewCommandBuffers(currentFrame);

      recordViewsApart(*pool, static_cast<uint32_t>(m_renderedViews.size()),
        [&](const uint32_t i) { m_viewCommandBuffers[i]->record([&] { record(i); }); },
        [&](const uint32_t i) { m_offscreenCommandBuffer->executeCommands(*m_viewCommandBuffers[i]); });

      return;
    }

    for (size_t i = 0; i < m_renderedViews.size(); ++i)
    {
      record(i);
    }
  }

  void RenderingManager::prepareViewRecording(const bool traced,
                                              PipelineManager& pipelineManager,
                                              const uint32_t currentFrame)
  {
    pipelineManager.prepareViews(currentFrame);

    if (!traced)
    {
      return;
    }

    for (RenderInfo& info : m_viewInfos)
    {
      m_renderer3D->prepareTraceView(info, pipelineManager);
    }

    if (std::ranges::any_of(m_viewInfos, &RenderingManager::hasFog))
    {
      pipelineManager.prepareTracedFog(m_renderer3D->tracesAlphaCutouts());
    }
  }

  std::shared_ptr<JobPool> RenderingManager::chooseViewRecordingPool() const
  {
    size_t draws = 0;

    for (size_t i = 0; i < m_renderedViews.size(); ++i)
    {
      draws += m_renderer3D->countViewDraws(i);
    }

    return recordsViewsApart(m_renderedViews.size(), draws) && !m_renderer3D->wantsViewsInOrder() ? m_jobPool.lock()
                                                                                                : nullptr;
  }

  void RenderingManager::assignViewCommandBuffers(const uint32_t currentFrame)
  {
    while (m_viewCommandBuffers.size() < m_viewInfos.size())
    {
      const std::string name = "View " + std::to_string(m_viewCommandBuffers.size());

      auto commandBuffer = std::make_shared<SecondaryCommandBuffer>(m_logicalDevice, name);
      commandBuffer->setProfiler(m_profiler.get());

      m_viewCommandBuffers.push_back(std::move(commandBuffer));
    }

    for (size_t i = 0; i < m_viewInfos.size(); ++i)
    {
      m_viewCommandBuffers[i]->setCurrentFrame(currentFrame);

      m_viewInfos[i].commandBuffer = m_viewCommandBuffers[i];
    }
  }

  void RenderingManager::recordView(const size_t viewIndex,
                                    const bool picking,
                                    const bool traced,
                                    const std::shared_ptr<PipelineManager>& pipelineManager,
                                    const std::shared_ptr<LightingManager>& lightingManager)
  {
    const View& view = *m_renderedViews[viewIndex];
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *view.m_renderTarget;
    const uint32_t currentFrame = renderInfo.currentFrame;

    const GpuProfileScope viewScope(*renderInfo.commandBuffer, "View");

    // The camera uniforms are written by commands, so they are current for this view's passes alone
    m_renderer3D->recordViewUniforms(renderInfo, lightingManager, pipelineManager, viewIndex, traced, picking);

    // The directional light maps hold this view's cascades, drawn by it alone; a traced view has none
    if (m_renderer3D->hasDirectionalShadowMaps(viewIndex))
    {
      const GpuProfileScope directionalShadowScope(*renderInfo.commandBuffer, "Directional shadow maps");

      m_renderer3D->renderDirectionalShadowMaps(lightingManager, renderInfo.commandBuffer, pipelineManager, viewIndex,
                                                currentFrame);
    }

    const vk::Viewport viewport = {
      .x = 0.0f,
      .y = 0.0f,
      .width = static_cast<float>(renderInfo.extent.width),
      .height = static_cast<float>(renderInfo.extent.height),
      .minDepth = 0.0f,
      .maxDepth = 1.0f
    };
    renderInfo.commandBuffer->setViewport(viewport);

    const vk::Rect2D scissor = {
      .offset = {0, 0},
      .extent = renderInfo.extent
    };
    renderInfo.commandBuffer->setScissor(scissor);

    if (picking)
    {
      recordViewPicking(viewIndex, pipelineManager);
    }

    if (m_renderer3D->hasOutlines())
    {
      const GpuProfileScope outlineMaskScope(*renderInfo.commandBuffer, "Outline mask");

      target.beginOutlineMaskRendering(renderInfo.commandBuffer, currentFrame);

      m_renderer3D->renderOutlineMask(&renderInfo, pipelineManager, viewIndex);

      target.endOutlineMaskRendering(renderInfo.commandBuffer, currentFrame);
    }

    if (traced)
    {
      // The shading reads it, so it comes before; recordViewScene then leaves it out
      const bool shadesFromGBuffer = renderInfo.rayPath == RayTracedPath::rayQueryGBuffer;

      if (shadesFromGBuffer)
      {
        recordViewGBuffer(viewIndex, pipelineManager);
      }

      const GpuProfileScope rayTracingScope(*renderInfo.commandBuffer, "Ray tracing");

      const vk::PipelineStageFlags2 writeStage = renderInfo.rayPath == RayTracedPath::pipeline
        ? vk::PipelineStageFlagBits2::eRayTracingShaderKHR
        : vk::PipelineStageFlagBits2::eComputeShader;

      target.beginRayTracingRendering(renderInfo.commandBuffer, currentFrame, writeStage);

      m_renderer3D->traceView(&renderInfo, pipelineManager, lightingManager,
                              target.getRayTracingOutputDescriptorSet(currentFrame),
                              shadesFromGBuffer ? target.getGBufferTarget()->getDescriptorSet() : vk::DescriptorSet {});

      target.endRayTracingRendering(renderInfo.commandBuffer, currentFrame, writeStage);
    }

    recordViewScene(viewIndex, traced, pipelineManager, lightingManager);

    recordViewPost(viewIndex, pipelineManager, lightingManager);
  }

  void RenderingManager::recordViewGBuffer(const size_t viewIndex,
                                           const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const VelocityTarget& velocityTarget = *target.getVelocityTarget();

    const GpuProfileScope gbufferScope(*renderInfo.commandBuffer, "G-buffer");

    target.getGBufferTarget()->beginRendering(renderInfo.commandBuffer, velocityTarget);

    m_renderer3D->renderGBuffer(&renderInfo, pipelineManager, viewIndex);

    target.getGBufferTarget()->endRendering(renderInfo.commandBuffer, velocityTarget);
  }

  void RenderingManager::recordViewVelocity(const size_t viewIndex,
                                            const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const VelocityTarget& velocityTarget = *m_renderedViews[viewIndex]->m_renderTarget->getVelocityTarget();

    const GpuProfileScope velocityScope(*renderInfo.commandBuffer, "Velocity");

    // After a G-buffer, which has cleared both images and drawn its surfaces, the pass adds to them
    renderInfo.gbuffer ? velocityTarget.resumeRendering(renderInfo.commandBuffer)
                       : velocityTarget.beginRendering(renderInfo.commandBuffer);

    m_renderer3D->renderVelocity(&renderInfo, pipelineManager, viewIndex);

    velocityTarget.endRendering(renderInfo.commandBuffer);
  }

  void RenderingManager::measureFrameSeconds()
  {
    // A stall (a drag of the window, a breakpoint) must not jump the adaptation
    constexpr float maxSeconds = 0.25f;

    const auto now = std::chrono::steady_clock::now();

    m_frameSeconds = m_hasLastFrame
      ? std::min(std::chrono::duration<float>(now - m_lastFrameStart).count(), maxSeconds)
      : 0.0f;

    m_lastFrameStart = now;
    m_hasLastFrame = true;
  }

  void RenderingManager::recordViewExposure(const size_t viewIndex,
                                            const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    View& view = *m_renderedViews[viewIndex];
    RenderTarget& target = *view.m_renderTarget;
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const ExposureSettings& exposure = view.getPostProcessSettings().exposure;

    const GpuProfileScope exposureScope(*renderInfo.commandBuffer, "Exposure");

    const bool zeroed = target.zeroExposureBuffers(renderInfo.commandBuffer);

    const ExposureAveragePush push {
      .deltaSeconds = m_frameSeconds,
      .pixelCount = histogramSampleCount(renderInfo.extent.width, renderInfo.extent.height),
      .minEv = exposure.minEv,
      .maxEv = exposure.maxEv,
      .brightenSpeed = exposure.brightenSpeed,
      .darkenSpeed = exposure.darkenSpeed,
      .compensationEv = exposure.exposureEv
    };

    pipelineManager->recordExposure(renderInfo.commandBuffer, target.getExposureDescriptorSet(renderInfo.currentFrame),
                                    renderInfo.extent, push, zeroed);
  }

  void RenderingManager::recordTonemapState(const size_t viewIndex,
                                            const bool bloomed,
                                            const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const View& view = *m_renderedViews[viewIndex];
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const PostProcessSettings& settings = view.getPostProcessSettings();
    const bool automatic = settings.exposure.mode == ExposureMode::automatic;
    const RenderTarget& target = *view.m_renderTarget;
    const PipelineType pipelineType = postPassPipeline(PostPass::tonemap, bloomed);

    // The set is bound in manual mode too, since the shader declares it; it is read only in automatic mode
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType, target.getExposureDescriptorSet(renderInfo.currentFrame), 1);

    // Bound with dithering off too, since the shader declares it
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType, m_blueNoiseDescriptorSet->getDescriptorSet(renderInfo.currentFrame), 2);

    if (!bloomed)
    {
      const TonemapPush push {
        .tonemapOperator = static_cast<uint32_t>(settings.tonemap),
        .automaticExposure = automatic ? 1u : 0u,
        .exposureScale = exposureScale(settings.exposure.exposureEv),
        .dither = settings.dither ? 1u : 0u
      };

      pipelineManager->pushGraphicsPipelineConstants(renderInfo.commandBuffer, pipelineType,
                                                     vk::ShaderStageFlagBits::eFragment, 0, push);
      return;
    }

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType, target.getBloomTarget()->getLevelDescriptorSet(0), 3);

    const TonemapBloomPush push {
      .tonemapOperator = static_cast<uint32_t>(settings.tonemap),
      .automaticExposure = automatic ? 1u : 0u,
      .exposureScale = exposureScale(settings.exposure.exposureEv),
      .dither = settings.dither ? 1u : 0u,
      .bloomIntensity = settings.bloom.intensity
    };

    pipelineManager->pushGraphicsPipelineConstants(renderInfo.commandBuffer, pipelineType,
                                                   vk::ShaderStageFlagBits::eFragment, 0, push);
  }

  void RenderingManager::recordViewBloom(const size_t viewIndex,
                                         const PostStep& step,
                                         const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const View& view = *m_renderedViews[viewIndex];
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *view.m_renderTarget;

    if (!target.getBloomTarget())
    {
      throw std::logic_error("a view with bloom in its post chain has no bloom images");
    }

    recordBloom({
      .commandBuffer = renderInfo.commandBuffer,
      .pipelineManager = pipelineManager,
      .target = *target.getBloomTarget(),
      .sourceSet = target.getPostSourceDescriptorSet(step.source, renderInfo.currentFrame),
      .exposureSet = target.getExposureDescriptorSet(renderInfo.currentFrame),
      .settings = view.getPostProcessSettings(),
      .viewExtent = renderInfo.extent
    });
  }

  void RenderingManager::recordViewTemporal(const size_t viewIndex,
                                            const PostStep& step,
                                            const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const View& view = *m_renderedViews[viewIndex];
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *view.m_renderTarget;
    TemporalTarget* temporalTarget = target.getTemporalTarget();
    const VelocityTarget* velocityTarget = target.getVelocityTarget();

    if (!temporalTarget || !velocityTarget)
    {
      throw std::logic_error("a view with a temporal pass in its post chain has no history or velocity images");
    }

    const PipelineType pipelineType = postPassPipeline(PostPass::temporal);

    temporalTarget->beginRendering(renderInfo.commandBuffer);

    pipelineManager->bindGraphicsPipeline(renderInfo.commandBuffer, pipelineType);
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType,
      target.getPostSourceDescriptorSet(step.source, renderInfo.currentFrame), 0);
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType, temporalTarget->getHistoryDescriptorSet(), 1);
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType, velocityTarget->getDescriptorSet(), 2);

    // The exposure set is bound in manual mode too, since the shader declares it; it is read only in automatic mode
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType, target.getExposureDescriptorSet(renderInfo.currentFrame), 3);

    const PostProcessSettings& settings = view.getPostProcessSettings();

    // The unjittered matrices of this frame and the one before, the ones the velocity buffer is made from
    const TemporalResolvePush push = makeTemporalResolvePush(
      renderInfo.getProjectionMatrix() * renderInfo.viewMatrix, renderInfo.previousViewProjection,
      renderInfo.viewPosition, settings.taa.currentWeight, temporalTarget->getFrame().historyValid,
      { settings.exposure.mode == ExposureMode::automatic, exposureScale(settings.exposure.exposureEv) });

    pipelineManager->pushGraphicsPipelineConstants(renderInfo.commandBuffer, pipelineType,
                                                   vk::ShaderStageFlagBits::eFragment, 0, push);

    renderInfo.commandBuffer->draw(3, 1, 0, 0);

    temporalTarget->endRendering(renderInfo.commandBuffer);
  }

  void RenderingManager::recordViewPostPass(const size_t viewIndex,
                                            const PostStep& step,
                                            const bool bloomed,
                                            const std::shared_ptr<PipelineManager>& pipelineManager,
                                            const std::shared_ptr<LightingManager>& lightingManager)
  {
    if (postPassKind(step.pass) == PostPassKind::temporal)
    {
      recordViewTemporal(viewIndex, step, pipelineManager);
      return;
    }

    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const uint32_t currentFrame = renderInfo.currentFrame;
    const PipelineType pipelineType = postPassPipeline(step.pass, bloomed);

    target.beginPostRendering(renderInfo.commandBuffer, currentFrame, step.destination);

    pipelineManager->bindGraphicsPipeline(renderInfo.commandBuffer, pipelineType);

    bindPostPassInput(viewIndex, step, pipelineType, pipelineManager);

    if (step.pass == PostPass::lightTileDebug)
    {
      recordLightTileDebug(viewIndex, pipelineManager, lightingManager);
    }

    if (step.pass == PostPass::tonemap)
    {
      recordTonemapState(viewIndex, bloomed, pipelineManager);
    }

    renderInfo.commandBuffer->draw(3, 1, 0, 0);

    target.endPostRendering(renderInfo.commandBuffer, currentFrame, step.destination);
  }

  void RenderingManager::bindPostPassInput(const size_t viewIndex,
                                           const PostStep& step,
                                           const PipelineType pipelineType,
                                           const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;

    // The G-buffer debug view reads none of the chain's images
    if (step.pass == PostPass::gbufferDebug)
    {
      recordGBufferDebug(viewIndex, pipelineManager);
      return;
    }

    if (step.pass == PostPass::velocityDebug)
    {
      pipelineManager->bindGraphicsPipelineDescriptorSet(
        renderInfo.commandBuffer, pipelineType, target.getVelocityTarget()->getDescriptorSet(), 0);

      pipelineManager->pushGraphicsPipelineConstants<VelocityDebugPush>(
        renderInfo.commandBuffer, pipelineType, vk::ShaderStageFlagBits::eFragment, 0, VelocityDebugPush {});
      return;
    }

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, pipelineType,
      target.getPostSourceDescriptorSet(step.source, renderInfo.currentFrame), 0);
  }

  void RenderingManager::recordGBufferDebug(const size_t viewIndex,
                                            const std::shared_ptr<PipelineManager>& pipelineManager) const
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const glm::mat4& projection = renderInfo.getProjectionMatrix();

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, PipelineType::gbufferDebug, target.getGBufferTarget()->getDescriptorSet(), 0);

    const GBufferDebugPush push {
      .channel = static_cast<uint32_t>(target.getDebugView()) - static_cast<uint32_t>(PostDebugView::gbufferColor),
      .depthScale = projection[2][2],
      .depthOffset = projection[3][2],
      .farPlane = renderInfo.farPlane
    };

    pipelineManager->pushGraphicsPipelineConstants(renderInfo.commandBuffer, PipelineType::gbufferDebug,
                                                   vk::ShaderStageFlagBits::eFragment, 0, push);
  }

  void RenderingManager::recordViewFog(const size_t viewIndex,
                                       const bool traced,
                                       const std::shared_ptr<PipelineManager>& pipelineManager,
                                       const std::shared_ptr<LightingManager>& lightingManager)
  {
    const View& view = *m_renderedViews[viewIndex];
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *view.m_renderTarget;
    FogTarget& fogTarget = *target.getFogTarget();
    const FogSettings& fog = view.getPostProcessSettings().fog;
    const uint32_t currentFrame = renderInfo.currentFrame;
    // The dither moves only where a temporal resolve averages it; elsewhere it would shimmer
    const uint32_t slices = fogTarget.getGrid().slices;
    const uint32_t ditherFrame = target.getTemporalTarget() ? fogTarget.advanceFrame() % slices : 0;

    const GpuProfileScope fogScope(*renderInfo.commandBuffer, "Fog");

    const FogRange range = fogRange(renderInfo.nearPlane, renderInfo.farPlane, fog.maxDistance);

    fogTarget.update(currentFrame, {
      .inverseProjection = glm::inverse(renderInfo.getProjectionMatrix()),
      .inverseView = glm::inverse(renderInfo.viewMatrix),
      .albedoAnisotropy = { fog.albedo[0], fog.albedo[1], fog.albedo[2], fog.anisotropy },
      .medium = { fog.density, fog.heightFalloff, fog.baseHeight, 0.0f },
      .range = { range.start, range.end, static_cast<float>(ditherFrame), static_cast<float>(slices) },
      .ambient = glm::vec4(fogSkyAmbient(view.getSkySettings(), m_logicalDevice->getLightingSpace())
                             * fog.ambientIntensity,
                           renderInfo.directionalShadows ? 1.0f : 0.0f)
    });

    // With ray tracing on but nothing traced there is no TLAS to query: the raster inject then reads every light as
    // unshadowed, since no maps are lent
    pipelineManager->recordFog({
      .commandBuffer = renderInfo.commandBuffer,
      .target = fogTarget,
      .lightingSet = lightingManager->getLightingDescriptorSet()->getDescriptorSet(currentFrame),
      .currentFrame = currentFrame,
      .rayTracingSet = traced ? m_renderer3D->getRayTracingDescriptorSet(currentFrame) : vk::DescriptorSet {},
      .alphaCutouts = traced && m_renderer3D->tracesAlphaCutouts()
    });
  }

  void RenderingManager::recordViewPost(const size_t viewIndex,
                                        const std::shared_ptr<PipelineManager>& pipelineManager,
                                        const std::shared_ptr<LightingManager>& lightingManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const View& view = *m_renderedViews[viewIndex];

    const GpuProfileScope postScope(*renderInfo.commandBuffer, "Post");

    const RenderTarget& target = *view.m_renderTarget;

    const PostDebugView debugView = shownDebugView(target);

    // Not a pass of the chain, since it writes no image of it. A debug view has no use for an exposure, and a manual one
    // records nothing
    if (debugView == PostDebugView::none && view.getPostProcessSettings().exposure.mode == ExposureMode::automatic)
    {
      recordViewExposure(viewIndex, pipelineManager);
    }

    std::array<PostPass, s_postPassCount> passes;
    // The temporal resolve and the bloom are in the chain exactly when the target holds their images, and a debug pass
    // when it holds the velocity ones and the view's debug view is its own, which collectRenderedViews decided (with
    // the G-buffer) from the settings of that moment, so a later change cannot leave the chain without images to record
    const PostChainOptions chainOptions {
      .temporal = target.getTemporalTarget() != nullptr,
      .bloom = target.getBloomTarget() != nullptr,
      .velocityDebug = debugView == PostDebugView::velocity,
      .lightTileDebug = showsLightTiles(debugView),
      .gbufferDebug = showsGBuffer(debugView)
    };
    const std::span<const PostPass> chain(passes.data(), buildPostChain(chainOptions, passes));
    const bool bloomed = postChainHas(chain, PostPass::bloom);

    for (size_t i = 0; i < chain.size(); ++i)
    {
      const PostStep step = postStep(chain, i);

      const GpuProfileScope passScope(*renderInfo.commandBuffer, postPassName(step.pass));

      if (postPassKind(step.pass) == PostPassKind::side)
      {
        recordViewBloom(viewIndex, step, pipelineManager);
      }
      else
      {
        recordViewPostPass(viewIndex, step, bloomed, pipelineManager, lightingManager);
      }
    }
  }

  void RenderingManager::recordViewPicking(const size_t viewIndex,
                                           const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    if (!m_renderer3D->isMousePickingActive())
    {
      m_renderer3D->updateMousePickingHover();
      return;
    }

    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const uint32_t currentFrame = renderInfo.currentFrame;

    const GpuProfileScope pickingScope(*renderInfo.commandBuffer, "Mouse picking");

    target.beginMousePickingRendering(renderInfo.commandBuffer, currentFrame);

    m_renderer3D->renderMousePicking(&renderInfo, pipelineManager);

    renderInfo.commandBuffer->endRendering();

    // The scene camera was written without the jitter for this pass; the passes after it take the jittered one
    if (renderInfo.jitter != glm::vec2(0.0f))
    {
      m_renderer3D->recordJitteredSceneCamera(renderInfo);
    }

    m_renderer3D->recordMousePickingReadback(
      renderInfo.commandBuffer,
      m_renderedViews[viewIndex]->m_renderTarget->getMousePickingColorImageResource(currentFrame).getImage(),
      currentFrame
    );
  }

  void RenderingManager::recordViewScene(const size_t viewIndex,
                                         const bool traced,
                                         const std::shared_ptr<PipelineManager>& pipelineManager,
                                         const std::shared_ptr<LightingManager>& lightingManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];

    // With a G-buffer its pass comes before the scene pass, whose lighting reads its depth, and the velocity pass
    // after, adding what is drawn forward for the post chain to read
    if (renderInfo.gbuffer)
    {
      // Recorded already where the traced view's shading read it
      if (!traced || renderInfo.rayPath != RayTracedPath::rayQueryGBuffer)
      {
        recordViewGBuffer(viewIndex, pipelineManager);
      }
    }
    else if (renderInfo.velocity)
    {
      recordViewVelocity(viewIndex, pipelineManager);
    }

    recordViewScenePass(viewIndex, traced, pipelineManager, lightingManager);

    if (renderInfo.gbuffer)
    {
      recordViewVelocity(viewIndex, pipelineManager);
    }

    // The fog reads the depth of everything opaque, and what blends comes after it
    if (renderInfo.fogSet)
    {
      recordViewFog(viewIndex, traced, pipelineManager, lightingManager);

      recordViewFoggedPass(viewIndex, pipelineManager);
    }
  }

  void RenderingManager::recordViewScenePass(const size_t viewIndex,
                                             const bool traced,
                                             const std::shared_ptr<PipelineManager>& pipelineManager,
                                             const std::shared_ptr<LightingManager>& lightingManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const uint32_t currentFrame = renderInfo.currentFrame;

    const GpuProfileScope sceneScope(*renderInfo.commandBuffer, "Scene");

    // With fog this pass holds only what is opaque, and recordViewFoggedPass finishes the scene
    if (renderInfo.fogSet)
    {
      target.beginOpaqueRendering(renderInfo.commandBuffer, currentFrame);
    }
    else
    {
      target.beginOffscreenRendering(renderInfo.commandBuffer, currentFrame);
    }

    recordSceneSurfaces(viewIndex, traced, pipelineManager, lightingManager);

    if (renderInfo.fogSet)
    {
      renderInfo.commandBuffer->endRendering();
      return;
    }

    recordSceneBlends(viewIndex, pipelineManager);

    // After the Overlays region closes, so the region nests inside the render pass
    target.endOffscreenRendering(renderInfo.commandBuffer, currentFrame);
  }

  void RenderingManager::recordSceneSurfaces(const size_t viewIndex,
                                             const bool traced,
                                             const std::shared_ptr<PipelineManager>& pipelineManager,
                                             const std::shared_ptr<LightingManager>& lightingManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const uint32_t currentFrame = renderInfo.currentFrame;

    if (m_rayTracingEnabled)
    {
      // With nothing traced the images hold garbage, so the sky stands in for them
      if (traced)
      {
        m_renderer3D->renderRayTracingComposite(
          &renderInfo, pipelineManager, target.getRayTracingImagesDescriptorSet(currentFrame), viewIndex);
      }
      else
      {
        m_renderer3D->renderSky(&renderInfo, pipelineManager);
      }

      m_renderer3D->renderViewOnly(&renderInfo, pipelineManager, lightingManager, viewIndex);
    }
    else
    {
      m_renderer3D->renderSky(&renderInfo, pipelineManager);

      const vk::DescriptorSet gbufferSet =
        renderInfo.deferred ? target.getGBufferTarget()->getDescriptorSet() : vk::DescriptorSet {};

      m_renderer3D->render(&renderInfo, pipelineManager, lightingManager, viewIndex, gbufferSet);
    }
  }

  void RenderingManager::recordViewFoggedPass(const size_t viewIndex,
                                              const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const uint32_t currentFrame = renderInfo.currentFrame;

    const GpuProfileScope sceneScope(*renderInfo.commandBuffer, "Fogged scene");

    target.resumeOffscreenRendering(renderInfo.commandBuffer, currentFrame);

    {
      const GpuProfileScope applyScope(*renderInfo.commandBuffer, "Fog apply");

      pipelineManager->bindGraphicsPipeline(renderInfo.commandBuffer, PipelineType::fogApply);
      pipelineManager->bindGraphicsPipelineDescriptorSet(
        renderInfo.commandBuffer, PipelineType::fogApply, renderInfo.fogSet, 0);

      renderInfo.commandBuffer->draw(3, 1, 0, 0);
    }

    recordSceneBlends(viewIndex, pipelineManager);

    target.endOffscreenRendering(renderInfo.commandBuffer, currentFrame);
  }

  void RenderingManager::recordSceneBlends(const size_t viewIndex,
                                           const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    m_renderer3D->renderBlended(&m_viewInfos[viewIndex], pipelineManager);

    recordSceneOverlays(viewIndex, pipelineManager);
  }

  void RenderingManager::recordSceneOverlays(const size_t viewIndex,
                                             const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    const View& view = *m_renderedViews[viewIndex];
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const uint32_t currentFrame = renderInfo.currentFrame;

    const GpuProfileScope overlaysScope(*renderInfo.commandBuffer, "Overlays");

    if (m_renderer3D->hasOutlines())
    {
      m_renderer3D->renderOutlines(&renderInfo, pipelineManager, view.m_renderTarget->getOutlineMaskDescriptorSet(currentFrame));
    }

    m_renderer3D->renderOnTopLines(&renderInfo, pipelineManager);

    if (view.m_draws2D)
    {
      const auto [width, height] = viewSize2D(view.m_shownExtent.width, view.m_shownExtent.height,
                                             view.m_pixelsPer2DUnit);

      m_renderer2D->render(&renderInfo, { width, height }, pipelineManager);
    }
  }

  void RenderingManager::recordOffscreenCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                                      const std::shared_ptr<LightingManager>& lightingManager,
                                                      const uint32_t currentFrame)
  {
    const CpuProfileScope recordScope(*m_profiler, "Record offscreen");

    m_offscreenCommandBuffer->setCurrentFrame(currentFrame);

    m_offscreenCommandBuffer->resetCommandBuffer();

    const bool anyViewRendered = collectRenderedViews(currentFrame, *lightingManager);

    // Before recording, since it writes the lighting set. A frame without a view draws nothing that reads the lights.
    if (anyViewRendered)
    {
      updateLighting(*lightingManager, currentFrame);
    }
    else
    {
      lightingManager->skipShadowFrame();
      lightingManager->prepareLightTiles(currentFrame, {});
    }

    m_offscreenCommandBuffer->record([this, currentFrame, anyViewRendered, &pipelineManager, &lightingManager]
    {
      const GpuProfileScope offscreenScope(*m_offscreenCommandBuffer, "Offscreen");

      // First, even when no view has area to draw into, so uploads keep moving; frames that skip this pass record none.
      {
        const GpuProfileScope uploadScope(*m_offscreenCommandBuffer, "Uploads");

        m_uploadQueue->record(*m_offscreenCommandBuffer);
      }

      if (!anyViewRendered)
      {
        m_renderer3D->getMousePicker()->setSceneHovered(false);
        return;
      }

      recordViews(pipelineManager, lightingManager, currentFrame);
    });

    m_frameScheduler->submitOffscreenCommandBuffer(m_offscreenCommandBuffer->getCommandBuffer());
    m_renderer3D->submitted();

    for (const auto& view : m_views)
    {
      view->m_requests.submitted();
    }

    for (View* view : m_renderedViews)
    {
      view->m_renderTarget->keepImage(currentFrame, view->m_shownExtent);
      view->m_submissions.submit();
      view->m_lastRenderedFrame = m_frameIndex;
      ++view->m_renderedFrameCount;
    }

    m_uploadQueue->submitted();
  }

  void RenderingManager::updateLighting(LightingManager& lightingManager,
                                        const uint32_t currentFrame)
  {
    m_cameraViews.clear();

    for (const RenderInfo& info : m_viewInfos)
    {
      // The frustum the view's draws are culled to (Renderer3D::buildDrawLists)
      m_cameraViews.push_back({
        .position = info.viewPosition,
        .frustum = Frustum::fromViewProjection(info.getProjectionMatrix() * info.viewMatrix),
        .viewMask = info.viewMask
      });
    }

    ViewMask liveViews = ViewMask::none();
    ViewMask renderedViews = ViewMask::none();

    for (const auto& view : m_views)
    {
      liveViews |= view->getViewMask();
    }

    for (const RenderInfo& info : m_viewInfos)
    {
      renderedViews |= info.viewMask;
    }

    lightingManager.setViews(liveViews, renderedViews);
    lightingManager.update(currentFrame, m_cameraViews, drawsShadowMaps(), keepsDirectionalShadowMaps());

    for (RenderInfo& info : m_viewInfos)
    {
      info.lightsLeftOut = lightingManager.leavesLightOut(info.viewMask);
    }

    if (m_rayTracingEnabled)
    {
      const CpuProfileScope hierarchyScope(*m_profiler, "Light hierarchy");

      lightingManager.prepareLightHierarchy(currentFrame);
    }
  }

  void RenderingManager::prepareLightTiles(LightingManager& lightingManager,
                                           const uint32_t currentFrame)
  {
    m_lightTileViews.clear();
    m_lightTileCameras.clear();

    for (size_t i = 0; i < m_renderedViews.size(); ++i)
    {
      const RenderInfo& info = m_viewInfos[i];

      // The fog reads them too; ray tracing rasterizes no surface that does
      const bool lit = !m_rayTracingEnabled && m_renderer3D->drawsWithLightTiles(i);

      if (!lit && !info.fogSet && !showsLightTiles(shownDebugView(*m_renderedViews[i]->m_renderTarget)))
      {
        continue;
      }

      m_lightTileViews.push_back(i);
      m_lightTileCameras.push_back(lightTileCamera(i));
    }

    if (m_lightTileCameras.empty())
    {
      lightingManager.prepareLightTiles(currentFrame, {});
      return;
    }

    const CpuProfileScope tileScope(*m_profiler, "Light tiles");

    lightingManager.prepareLightTiles(currentFrame, m_lightTileCameras);

    const LightTileFrame frame = lightingManager.getLightTileBuffers().getFrame(currentFrame);

    for (size_t i = 0; i < m_lightTileViews.size(); ++i)
    {
      m_viewInfos[m_lightTileViews[i]].lightTileBase = frame.views[i].base;
    }
  }

  LightTileCamera RenderingManager::lightTileCamera(const size_t viewIndex) const
  {
    const RenderInfo& info = m_viewInfos[viewIndex];
    const LightTileCamera camera {
      .view = info.viewMatrix,
      .projection = info.getJitteredProjectionMatrix(),
      .width = info.extent.width,
      .height = info.extent.height,
      .nearPlane = info.nearPlane,
      .farPlane = info.farPlane,
      .viewMask = info.viewMask
    };

    if (!info.fogSet)
    {
      return camera;
    }

    const FogSettings& fog = m_renderedViews[viewIndex]->getPostProcessSettings().fog;
    const FogRange range = fogRange(info.nearPlane, info.farPlane, fog.maxDistance);

    return coveringRayDistances(camera, range.start, range.end);
  }

  void RenderingManager::recordLightTileDebug(const size_t viewIndex,
                                              const std::shared_ptr<PipelineManager>& pipelineManager,
                                              const std::shared_ptr<LightingManager>& lightingManager) const
  {
    const RenderInfo& renderInfo = m_viewInfos[viewIndex];
    const RenderTarget& target = *m_renderedViews[viewIndex]->m_renderTarget;
    const LightTileFrame frame = lightingManager->getLightTileBuffers().getFrame(renderInfo.currentFrame);
    const glm::mat4& projection = renderInfo.getProjectionMatrix();

    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, PipelineType::lightTileDebug, target.getVelocityTarget()->getDescriptorSet(), 1);
    pipelineManager->bindGraphicsPipelineDescriptorSet(
      renderInfo.commandBuffer, PipelineType::lightTileDebug, frame.descriptorSet, 2);

    const LightTileDebugPush push {
      .base = renderInfo.lightTileBase,
      .walked = target.getDebugView() == PostDebugView::lightTilesWalked ? 1u : 0u,
      .fullScaleLights = s_lightTileHeatLights,
      .depthScale = projection[2][2],
      .depthOffset = projection[3][2]
    };

    pipelineManager->pushGraphicsPipelineConstants(renderInfo.commandBuffer, PipelineType::lightTileDebug,
                                                   vk::ShaderStageFlagBits::eFragment, 0, push);
  }

  bool RenderingManager::drawsShadowMaps() const
  {
    // Ray tracing shadows its surfaces and its fog with rays
    return !m_rayTracingEnabled;
  }

  bool RenderingManager::keepsDirectionalShadowMaps() const
  {
    // In a frame that draws no maps, those a view still wants idle out as any others do
    return std::ranges::any_of(m_viewInfos, [](const RenderInfo& info) { return info.directionalShadows; });
  }

  void RenderingManager::recordSwapchainCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                                      uint32_t currentFrame,
                                                      const uint32_t imageIndex) const
  {
    const CpuProfileScope recordScope(*m_profiler, "Record swapchain");

    m_swapchainCommandBuffer->setCurrentFrame(currentFrame);

    m_swapchainCommandBuffer->resetCommandBuffer();

    m_swapchainCommandBuffer->record([this, pipelineManager, currentFrame, imageIndex]
    {
      const GpuProfileScope swapchainScope(*m_swapchainCommandBuffer, "Swapchain");

      const RenderInfo renderInfo {
        .commandBuffer = m_swapchainCommandBuffer,
        .currentFrame = currentFrame,
        .viewPosition = {},
        .viewMatrix = {},
        .extent = m_swapChain->getExtent()
      };

      const vk::Viewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = static_cast<float>(renderInfo.extent.width),
        .height = static_cast<float>(renderInfo.extent.height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f
      };
      renderInfo.commandBuffer->setViewport(viewport);

      const vk::Rect2D scissor = {
        .offset = {0, 0},
        .extent = renderInfo.extent
      };
      renderInfo.commandBuffer->setScissor(scissor);

      m_swapChain->beginRendering(imageIndex, renderInfo.commandBuffer);

      const auto mainWindowView = std::ranges::find_if(m_views, [](const std::shared_ptr<View>& view) {
        return view->getPresentation() == ViewPresentation::mainWindow && view->m_extent.width != 0 && view->m_extent.height != 0;
      });

      if (mainWindowView != m_views.end())
      {
        pipelineManager->bindGraphicsPipeline(renderInfo.commandBuffer, PipelineType::offscreenToSwapchain);

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          renderInfo.commandBuffer,
          PipelineType::offscreenToSwapchain,
          (*mainWindowView)->m_renderTarget->getOffscreenImageDescriptorSet((*mainWindowView)->m_shownSlot),
          0
        );

        renderInfo.commandBuffer->draw(4, 1, 0, 0);
      }

      {
        const GpuProfileScope imGuiScope(*renderInfo.commandBuffer, "ImGui");

        ImGuiInstance::render(renderInfo.commandBuffer, renderInfo.extent);
      }

      m_swapChain->endRendering(imageIndex, renderInfo.commandBuffer);
    });

    m_frameScheduler->submitSwapchainCommandBuffer(imageIndex, m_swapchainCommandBuffer->getCommandBuffer());
  }

  void RenderingManager::createCommandPool()
  {
    const vk::CommandPoolCreateInfo poolInfo {
      .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
      .queueFamilyIndex = m_logicalDevice->getPhysicalDevice()->getQueueFamilies().graphicsFamily.value()
    };

    m_commandPool = m_logicalDevice->createCommandPool(poolInfo);
  }

  void RenderingManager::createBlueNoise()
  {
    const uint32_t frames = m_logicalDevice->getMaxFramesInFlight();
    const vk::DescriptorPoolSize poolSize { vk::DescriptorType::eCombinedImageSampler, frames };

    m_blueNoiseDescriptorPool = m_logicalDevice->createDescriptorPool({
      .maxSets = frames,
      .poolSizeCount = 1,
      .pPoolSizes = &poolSize
    });

    // Repeating, so a pass may also sample it by coordinates that run past the edges
    m_blueNoiseTexture = std::make_shared<Texture3D>(m_logicalDevice, m_commandPool,
                                                     "assets/noise/blueNoise.064.tex",
                                                     vk::SamplerAddressMode::eRepeat);

    m_blueNoiseDescriptorSet = std::make_shared<DescriptorSet>(
      m_logicalDevice, *m_blueNoiseDescriptorPool, m_renderTargetLayouts->getOffscreenImageDescriptorSetLayout());
    m_blueNoiseDescriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet,
                                                          [[maybe_unused]] const size_t frame)
    {
      return std::array { m_blueNoiseTexture->getDescriptorSet(0, descriptorSet) };
    });
  }
} // namespace vke