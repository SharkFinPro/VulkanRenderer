#include "RenderingManager.h"
#include "FrameScheduler.h"
#include "ImageResource.h"
#include "RenderTarget.h"
#include "renderer2D/Renderer2D.h"
#include "renderer3D/Renderer3D.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/imGui/ImGuiInstance.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/profiler/Profiler.h"
#include "components/lighting/LightingManager.h"
#include "components/uploadQueue/UploadQueue.h"
#include "components/window/SwapChain.h"
#include "components/window/Window.h"
#include "renderer3D/MousePicker.h"
#include <GLFW/glfw3.h>
#include <vulkan/vulkan_raii.hpp>
#include <stdexcept>

namespace vke {

  RenderingManager::RenderingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                                     std::shared_ptr<Surface> surface,
                                     std::shared_ptr<Window> window,
                                     std::string sceneViewName,
                                     const bool useDockspace,
                                     const bool rayTracingEnabled,
                                     const PresentMode presentMode,
                                     const double frameRateLimit,
                                     const std::shared_ptr<AssetManager>& assetManager,
                                     std::shared_ptr<UploadQueue> uploadQueue)
    : DeviceObject(std::move(logicalDevice)),
      m_uploadQueue(std::move(uploadQueue)),
      m_surface(std::move(surface)),
      m_window(std::move(window)),
      m_useDockspace(useDockspace),
      m_sceneViewName(std::move(sceneViewName)),
      m_renderer2D(std::make_shared<Renderer2D>(assetManager)),
      m_rayTracingEnabled(rayTracingEnabled && m_logicalDevice->getPhysicalDevice()->supportsRayTracing()),
      m_presentModePreference(presentMode)
  {
    m_frameLimiter.setTargetFrameRate(frameRateLimit);

    createCommandPool();

    m_profiler = std::make_shared<Profiler>(m_logicalDevice);

    m_frameScheduler = std::make_shared<FrameScheduler>(m_logicalDevice, m_profiler);

    m_renderer3D = std::make_shared<Renderer3D>(m_logicalDevice, assetManager);

    m_offscreenCommandBuffer = std::make_shared<CommandBuffer>(m_logicalDevice, m_commandPool);
    m_swapchainCommandBuffer = std::make_shared<CommandBuffer>(m_logicalDevice, m_commandPool);

    m_offscreenCommandBuffer->setProfiler(m_profiler.get());
    m_swapchainCommandBuffer->setProfiler(m_profiler.get());

    m_swapChain = std::make_shared<SwapChain>(m_logicalDevice, m_window, m_surface, m_commandPool,
                                             m_presentModePreference);
    m_supportedPresentModes = supportedPresentModes(m_logicalDevice->getPhysicalDevice()->getSwapChainSupport().presentModes);
    m_frameScheduler->updateRenderFinishedSemaphores(static_cast<uint32_t>(m_swapChain->getImages().size()));

    m_renderTarget = std::make_shared<RenderTarget>(m_logicalDevice, m_commandPool);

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

    m_sceneOverlay = nullptr;

    // The 3D renderer and the frame scheduler stay, inert, for whoever got them from the getters
    m_renderer3D->shutdown();

    m_swapChain.reset();
    m_swapchainCommandBuffer.reset();
    m_offscreenCommandBuffer.reset();
    m_commandPool.clear();
    m_renderTarget.reset();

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

    m_renderer3D->getMousePicker()->beginFrame();

    // The frame that last used this slot has completed (FrameScheduler::beginFrame waited for it).
    m_renderer3D->resolveMousePicking(currentFrame);

    // Frames that end before the scene view is laid out would otherwise miss the release.
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
      m_sceneOwnsRightDrag = false;
    }

    if (isMinimized())
    {
      renderWithoutSwapchain(pipelineManager, lightingManager, currentFrame);
      return;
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

    m_renderer3D->updateLightingManager(lightingManager, currentFrame);

    {
      const CpuProfileScope sceneViewScope(*m_profiler, "Scene view");

      renderGuiScene(currentFrame);
    }

    recordOffscreenCommandBuffer(pipelineManager, lightingManager, currentFrame);

    recordSwapchainCommandBuffer(pipelineManager, currentFrame, imageIndex);

    {
      const CpuProfileScope presentScope(*m_profiler, "Present", true);

      result = m_frameScheduler->queuePresent(m_swapChain->getSwapChain(), imageIndex);
    }

    if (result == vk::Result::eErrorOutOfDateKHR || result == vk::Result::eSuboptimalKHR || m_framebufferResized)
    {
      m_framebufferResized = false;
      recreateSwapChain();
    }
    else if (result != vk::Result::eSuccess)
    {
      throw std::runtime_error("failed to present swap chain image!");
    }
  }

  bool RenderingManager::isSceneFocused() const
  {
    return m_sceneIsFocused;
  }

  bool RenderingManager::isSceneHovered() const
  {
    return m_sceneIsHovered;
  }

  bool RenderingManager::isSceneRightDragged() const
  {
    return m_sceneOwnsRightDrag;
  }

  vk::DescriptorSetLayout RenderingManager::getOffscreenImageDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getOffscreenImageDescriptorSetLayout");

    return m_renderTarget->getOffscreenImageDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getOutlineMaskDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getOutlineMaskDescriptorSetLayout");

    return m_renderTarget->getOutlineMaskDescriptorSetLayout();
  }

  vk::DescriptorSetLayout RenderingManager::getRayTracingImagesDescriptorSetLayout() const
  {
    requireActive("RenderingManager::getRayTracingImagesDescriptorSetLayout");

    return m_renderTarget->getRayTracingImagesDescriptorSetLayout();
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

    m_logicalDevice->waitIdle();

    m_logicalDevice->getPhysicalDevice()->updateSwapChainSupportDetails();
    m_supportedPresentModes = supportedPresentModes(m_logicalDevice->getPhysicalDevice()->getSwapChainSupport().presentModes);

    auto newSwapChain = std::make_shared<SwapChain>(m_logicalDevice, m_window, m_surface, m_commandPool,
                                                    m_presentModePreference, m_swapChain->getSwapChain());
    m_swapChain = std::move(newSwapChain);

    m_frameScheduler->updateRenderFinishedSemaphores(static_cast<uint32_t>(m_swapChain->getImages().size()));

    if (m_offscreenViewportExtent.width == 0 || m_offscreenViewportExtent.height == 0)
    {
      return true;
    }

    m_renderTarget->recreateImageResources(m_offscreenViewportExtent);
    m_renderer3D->getMousePicker()->setViewportExtent(m_offscreenViewportExtent);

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
      m_frameScheduler->submitFrameEndWithoutSwapchain();

      const CpuProfileScope minimizedScope(*m_profiler, "Minimized", true);

      // Without detached windows ImGui has no minimized state for the main window, and its next frame would lay the
      // dockspace out at zero size, so wait for the window to be restored. With them, one event is enough to look again.
      if (!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable))
      {
        while (isMinimized())
        {
          glfwWaitEvents();
        }
      }
      else
      {
        glfwWaitEvents();
      }

      return;
    }

    m_renderer3D->updateLightingManager(lightingManager, currentFrame);

    // The scene view may be one of the detached windows.
    {
      const CpuProfileScope sceneViewScope(*m_profiler, "Scene view");

      renderGuiScene(currentFrame);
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

  void RenderingManager::renderGuiScene(const uint32_t currentFrame)
  {
    if (!m_useDockspace)
    {
      const auto currentOffscreenViewportExtent = m_swapChain->getExtent();

      if (m_offscreenViewportExtent.width != currentOffscreenViewportExtent.width ||
          m_offscreenViewportExtent.height != currentOffscreenViewportExtent.height)
      {
        m_offscreenViewportExtent = currentOffscreenViewportExtent;

        m_logicalDevice->waitIdle();

        m_renderTarget->recreateImageResources(m_offscreenViewportExtent);
        m_renderer3D->getMousePicker()->setViewportExtent(m_offscreenViewportExtent);
      }

      m_scenePixelsPer2DUnit = m_window->getContentScale();

      m_sceneIsFocused = !ImGui::GetIO().WantCaptureMouse;
      m_sceneIsHovered = m_sceneIsFocused;
      m_renderer3D->getMousePicker()->setSceneHovered(m_sceneIsHovered);

      updateSceneRightDrag(m_sceneIsHovered);

      // A drag that leaves the scene for a window keeps the keyboard moving the camera, as with the dockspace.
      m_sceneIsFocused = m_sceneIsFocused || m_sceneOwnsRightDrag;

      const auto mainViewport = ImGui::GetMainViewport();

      // mainViewport->Pos is (0, 0) with viewports disabled, matching io.MousePos being main-window-client-relative
      // there; with viewports enabled it is the main window's actual screen position, matching io.MousePos being a
      // screen coordinate.
      m_renderer3D->getMousePicker()->setViewportPos(mainViewport->Pos);
      m_renderer3D->getMousePicker()->setViewportDisplaySize(mainViewport->Size);

      // The swapchain extent is framebuffer pixels; mainViewport->Size is already in the same ImGui
      // screen coordinates as Pos and MousePos, so it is what a caller mapping the cursor needs.
      m_sceneViewRect = SceneViewRect {
        .x = mainViewport->Pos.x,
        .y = mainViewport->Pos.y,
        .width = mainViewport->Size.x,
        .height = mainViewport->Size.y
      };

      if (m_sceneOverlay)
      {
        m_sceneOverlay(ImGui::GetBackgroundDrawList(mainViewport), m_sceneViewRect);
      }

      return;
    }

    ImGui::Begin(m_sceneViewName.c_str());

    m_sceneIsFocused = ImGui::IsWindowFocused();
    m_sceneIsHovered = ImGui::IsWindowHovered();
    m_renderer3D->getMousePicker()->setSceneHovered(m_sceneIsHovered);

    const auto contentRegionAvailable = ImGui::GetContentRegionAvail();

    // The content region is in ImGui units, which are points rather than pixels where the window system scales
    // coordinates (macOS Retina, scaled Wayland). The scene is rendered at the pixel size it covers in the window it is
    // in, or ImGui would stretch a lower-resolution image over it.
    const ImVec2 framebufferScale = ImGui::GetWindowViewport()->FramebufferScale;

    const vk::Extent2D currentOffscreenViewportExtent {
      .width = static_cast<uint32_t>(std::max(0.0f, contentRegionAvailable.x * framebufferScale.x)),
      .height = static_cast<uint32_t>(std::max(0.0f, contentRegionAvailable.y * framebufferScale.y))
    };

    // The 2D pass works in the main window's logical units (its pixels over its content scale). The main window's
    // framebuffer scale converts ImGui units there to pixels, so a scene view detached to a display with another
    // density still gets 2D content at the same size.
    m_scenePixelsPer2DUnit = framebufferScale.x * m_window->getContentScale() / ImGui::GetMainViewport()->FramebufferScale.x;

    if (currentOffscreenViewportExtent.width == 0 || currentOffscreenViewportExtent.height == 0)
    {
      m_offscreenViewportExtent = currentOffscreenViewportExtent;
      m_sceneViewRect = SceneViewRect{};
      m_sceneOwnsRightDrag = false;
      ImGui::End();
      return;
    }

    if (m_offscreenViewportExtent.width != currentOffscreenViewportExtent.width ||
        m_offscreenViewportExtent.height != currentOffscreenViewportExtent.height)
    {
      m_offscreenViewportExtent = currentOffscreenViewportExtent;

      m_logicalDevice->waitIdle();

      m_renderTarget->recreateImageResources(m_offscreenViewportExtent);
      m_renderer3D->getMousePicker()->setViewportExtent(m_offscreenViewportExtent);
    }

    // The picker now compares this against io.MousePos, which is an absolute screen coordinate once windows can
    // detach (and main-window-client-relative, matching this, with viewports disabled), so no window-relative
    // origin needs subtracting here.
    const ImVec2 imagePos = ImGui::GetCursorScreenPos();
    m_renderer3D->getMousePicker()->setViewportPos(imagePos);
    m_renderer3D->getMousePicker()->setViewportDisplaySize(contentRegionAvailable);

    m_sceneViewRect = SceneViewRect {
      .x = imagePos.x,
      .y = imagePos.y,
      .width = contentRegionAvailable.x,
      .height = contentRegionAvailable.y
    };

    const auto offscreenImageDescriptorSet = m_renderTarget->getOffscreenResolveImageResource(currentFrame).getDescriptorSet();

    ImGui::Image(static_cast<ImTextureRef>(offscreenImageDescriptorSet), contentRegionAvailable);

    // An image isn't an interactive item, so a left press on it counts as a press on the window's body, which moves
    // the window once it is undocked. A button over the image takes the press instead. Overlap is allowed so items an
    // application submits from the overlay, over the scene, still receive the mouse.
    ImGui::SetCursorScreenPos(imagePos);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##sceneImage", contentRegionAvailable);

    // The image rather than the window: a press on a floating scene view's title bar or border, or on an item an
    // application drew over the scene (which takes hover from this overlapping button), is not a camera drag.
    const bool imageHovered = ImGui::IsItemHovered();

    // While the button holds the mouse it is the active item, which would otherwise stop the window counting as
    // hovered for the rest of a drag over the scene, including the frame it is released on (the check at the top of
    // this function still saw it active).
    if (ImGui::IsItemActive() || ImGui::IsItemDeactivated())
    {
      m_sceneIsHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
      m_renderer3D->getMousePicker()->setSceneHovered(m_sceneIsHovered);
    }

    // ImGui focuses a window on a left press only, so a right press has to focus the scene itself for the keyboard to
    // move the camera along with the drag.
    if (updateSceneRightDrag(imageHovered))
    {
      ImGui::SetWindowFocus();
      m_sceneIsFocused = true;
    }

    if (m_sceneOverlay)
    {
      m_sceneOverlay(ImGui::GetWindowDrawList(), m_sceneViewRect);
    }

    ImGui::End();
  }

  bool RenderingManager::updateSceneRightDrag(const bool pressStartsDrag)
  {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
      m_sceneOwnsRightDrag = pressStartsDrag;
      return m_sceneOwnsRightDrag;
    }

    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
      m_sceneOwnsRightDrag = false;
    }

    return false;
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

  SceneViewRect RenderingManager::getSceneViewRect() const
  {
    return m_sceneViewRect;
  }

  void RenderingManager::setSceneOverlay(SceneOverlayCallback callback)
  {
    m_sceneOverlay = std::move(callback);
  }

  void RenderingManager::recordOffscreenCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                                      const std::shared_ptr<LightingManager>& lightingManager,
                                                      const uint32_t currentFrame) const
  {
    auto renderShadowMaps = [this, currentFrame, lightingManager, pipelineManager] {
      // Ray tracing shadows itself
      if (m_rayTracingEnabled)
      {
        return;
      }

      const GpuProfileScope shadowScope(*m_offscreenCommandBuffer, "Shadow maps");

      m_renderer3D->renderShadowMaps(lightingManager, m_offscreenCommandBuffer, pipelineManager, currentFrame);
    };

    auto recordMousePicking = [this, currentFrame, pipelineManager](const RenderInfo& renderInfo) {
      if (!m_renderer3D->isMousePickingActive())
      {
        m_renderer3D->updateMousePickingHover();
        return;
      }

      const GpuProfileScope pickingScope(*renderInfo.commandBuffer, "Mouse picking");

      m_renderTarget->beginMousePickingRendering(renderInfo.commandBuffer, currentFrame);

      m_renderer3D->renderMousePicking(&renderInfo, pipelineManager);

      renderInfo.commandBuffer->endRendering();

      m_renderer3D->recordMousePickingReadback(
        renderInfo.commandBuffer,
        m_renderTarget->getMousePickingColorImageResource(currentFrame).getImage(),
        currentFrame
      );
    };

    auto recordOutlineMask = [this, currentFrame, pipelineManager](const RenderInfo& renderInfo) {
      if (!m_renderer3D->hasOutlines())
      {
        return;
      }

      const GpuProfileScope outlineMaskScope(*renderInfo.commandBuffer, "Outline mask");

      m_renderTarget->beginOutlineMaskRendering(renderInfo.commandBuffer, currentFrame);

      m_renderer3D->renderOutlineMask(&renderInfo, pipelineManager);

      m_renderTarget->endOutlineMaskRendering(renderInfo.commandBuffer, currentFrame);
    };

    // What follows the scene's own geometry in the scene pass, whether it was rasterized or traced
    auto recordSceneOverlays = [this, currentFrame, pipelineManager](const RenderInfo& renderInfo) {
      const GpuProfileScope overlaysScope(*renderInfo.commandBuffer, "Overlays");

      if (m_renderer3D->hasOutlines())
      {
        m_renderer3D->renderOutlines(&renderInfo, pipelineManager, m_renderTarget->getOutlineMaskDescriptorSet(currentFrame));
      }

      m_renderer3D->renderOnTopLines(&renderInfo, pipelineManager);

      constexpr vk::ClearAttachment clearAttachment{
        .aspectMask = vk::ImageAspectFlagBits::eDepth,
        .clearValue = vk::ClearValue{ {1.0f, 0} }
      };

      const vk::ClearRect clearRect{
        .rect = {
          .offset = { 0, 0 },
          .extent = renderInfo.extent
        },
        .baseArrayLayer = 0,
        .layerCount = 1
      };

      renderInfo.commandBuffer->clearAttachments({ clearAttachment }, { clearRect });

      RenderInfo renderInfo2D = renderInfo;
      renderInfo2D.extent = vk::Extent2D{
        .width = static_cast<uint32_t>(static_cast<float>(m_offscreenViewportExtent.width) / m_scenePixelsPer2DUnit),
        .height = static_cast<uint32_t>(static_cast<float>(m_offscreenViewportExtent.height) / m_scenePixelsPer2DUnit),
      };

      m_renderer2D->render(&renderInfo2D, pipelineManager);

      m_renderTarget->endOffscreenRendering(renderInfo2D.commandBuffer, currentFrame);
    };

    auto recordOffscreenRendering = [this, currentFrame, lightingManager, pipelineManager, recordSceneOverlays](const RenderInfo& renderInfo) {
      if (m_rayTracingEnabled)
      {
        bool traced = false;

        {
          const GpuProfileScope rayTracingScope(*renderInfo.commandBuffer, "Ray tracing");

          m_renderTarget->beginRayTracingRendering(renderInfo.commandBuffer, currentFrame);

          traced = m_renderer3D->doRayTracing(
            &renderInfo,
            pipelineManager,
            lightingManager,
            m_renderTarget->getOffscreenRayTracingImageResource(currentFrame),
            m_renderTarget->getOffscreenRayTracingDepthImageResource(currentFrame)
          );

          m_renderTarget->endRayTracingRendering(renderInfo.commandBuffer, currentFrame);
        }

        const GpuProfileScope sceneScope(*renderInfo.commandBuffer, "Scene");

        m_renderTarget->beginOffscreenRendering(renderInfo.commandBuffer, currentFrame);

        // With nothing traced the images hold garbage, so the sky stands in for them
        if (traced)
        {
          m_renderer3D->renderRayTracingComposite(&renderInfo, pipelineManager, m_renderTarget->getRayTracingImagesDescriptorSet(currentFrame));
        }
        else
        {
          m_renderer3D->renderSky(&renderInfo, pipelineManager);
        }

        m_renderer3D->renderViewOnly(&renderInfo, pipelineManager, lightingManager);
      }
      else
      {
        const GpuProfileScope sceneScope(*renderInfo.commandBuffer, "Scene");

        m_renderTarget->beginOffscreenRendering(renderInfo.commandBuffer, currentFrame);

        m_renderer3D->renderSky(&renderInfo, pipelineManager);

        m_renderer3D->render(&renderInfo, pipelineManager, lightingManager);
      }

      recordSceneOverlays(renderInfo);
    };

    const CpuProfileScope recordScope(*m_profiler, "Record offscreen");

    m_offscreenCommandBuffer->setCurrentFrame(currentFrame);

    m_offscreenCommandBuffer->resetCommandBuffer();

    m_offscreenCommandBuffer->record([this, currentFrame, lightingManager, renderShadowMaps, recordMousePicking, recordOutlineMask, recordOffscreenRendering]
    {
      const GpuProfileScope offscreenScope(*m_offscreenCommandBuffer, "Offscreen");

      const RenderInfo renderInfo {
        .commandBuffer = m_offscreenCommandBuffer,
        .currentFrame = currentFrame,
        .viewPosition = {},
        .viewMatrix = {},
        .extent = m_offscreenViewportExtent
      };

      // First, even when the scene has no area to draw into, so uploads keep moving; frames that skip this pass
      // record none.
      {
        const GpuProfileScope uploadScope(*m_offscreenCommandBuffer, "Uploads");

        m_uploadQueue->record(*m_offscreenCommandBuffer);
      }

      if (renderInfo.extent.width == 0 ||
          renderInfo.extent.height == 0)
      {
        return;
      }

      // Before any pass that draws render objects, shadows included, and for ray tracing too, which rasterizes view-only
      // objects
      m_renderer3D->updateSceneData(&renderInfo, lightingManager);

      renderShadowMaps();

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

      recordMousePicking(renderInfo);

      recordOutlineMask(renderInfo);

      recordOffscreenRendering(renderInfo);
    });

    m_frameScheduler->submitOffscreenCommandBuffer(m_offscreenCommandBuffer->getCommandBuffer());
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

      if (!m_useDockspace &&
          m_offscreenViewportExtent.width != 0 &&
          m_offscreenViewportExtent.height != 0)
      {
        pipelineManager->bindGraphicsPipeline(renderInfo.commandBuffer, PipelineType::offscreenToSwapchain);

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          renderInfo.commandBuffer,
          PipelineType::offscreenToSwapchain,
          m_renderTarget->getOffscreenImageDescriptorSet(currentFrame),
          0
        );

        renderInfo.commandBuffer->draw(4, 1, 0, 0);
      }

      {
        const GpuProfileScope imGuiScope(*renderInfo.commandBuffer, "ImGui");

        ImGuiInstance::render(renderInfo.commandBuffer);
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
} // namespace vke