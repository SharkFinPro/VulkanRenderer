#ifndef VKE_RENDERINGMANAGER_H
#define VKE_RENDERINGMANAGER_H

#include "../../utilities/EventSystem.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string>

namespace vke {

  class AssetManager;
  class CommandBuffer;
  class FrameScheduler;
  struct FramebufferResizeEvent;
  class LightingManager;
  class LogicalDevice;
  class PipelineManager;
  class RenderTarget;
  class Renderer2D;
  class Renderer3D;
  class Surface;
  class SwapChain;
  class Window;

  class RenderingManager {
  public:
    RenderingManager(std::shared_ptr<LogicalDevice> logicalDevice,
                     std::shared_ptr<Surface> surface,
                     std::shared_ptr<Window> window,
                     std::string sceneViewName,
                     bool useDockspace,
                     bool rayTracingEnabled,
                     const std::shared_ptr<AssetManager>& assetManager);

    ~RenderingManager();

    void doRendering(const std::shared_ptr<PipelineManager>& pipelineManager,
                     const std::shared_ptr<LightingManager>& lightingManager,
                     uint32_t currentFrame);

    // Writes what was last rendered offscreen to a PNG. Idles the device, so
    // this is a debugging and verification tool, not a per-frame facility.
    bool saveScreenshot(const std::string& path);

    [[nodiscard]] bool isSceneFocused() const;

    [[nodiscard]] vk::DescriptorSetLayout getOffscreenImageDescriptorSetLayout() const;

    [[nodiscard]] vk::Format getSwapChainImageFormat() const;

    void recreateSwapChain();

    void createNewFrame() const;

    [[nodiscard]] std::shared_ptr<Renderer2D> getRenderer2D() const;

    [[nodiscard]] std::shared_ptr<Renderer3D> getRenderer3D() const;

    [[nodiscard]] std::shared_ptr<FrameScheduler> getFrameScheduler() const;

    [[nodiscard]] bool supportsRayTracing() const;

    void enableRayTracing();

    void disableRayTracing();

    [[nodiscard]] bool isRayTracingEnabled() const;

  private:
    std::shared_ptr<LogicalDevice> m_logicalDevice;

    std::shared_ptr<FrameScheduler> m_frameScheduler;

    std::shared_ptr<Surface> m_surface;

    std::shared_ptr<Window> m_window;

    std::shared_ptr<RenderTarget> m_renderTarget;

    vk::raii::CommandPool m_commandPool = nullptr;

    std::shared_ptr<CommandBuffer> m_offscreenCommandBuffer;

    std::shared_ptr<CommandBuffer> m_swapchainCommandBuffer;

    std::shared_ptr<SwapChain> m_swapChain;

    bool m_framebufferResized = false;

    bool m_sceneIsFocused = false;

    bool m_useDockspace;

    // Which frame-in-flight index the last completed render used, so a
    // screenshot reads the image that was actually just drawn.
    uint32_t m_lastRenderedFrame = 0;

    vk::Extent2D m_offscreenViewportExtent{0, 0};

    std::string m_sceneViewName;

    std::shared_ptr<Renderer2D> m_renderer2D;

    std::shared_ptr<Renderer3D> m_renderer3D;

    EventListener<FramebufferResizeEvent> m_framebufferResizeEventListener;

    bool m_rayTracingEnabled;

    void renderGuiScene(uint32_t currentFrame);

    void recordOffscreenCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                      const std::shared_ptr<LightingManager>& lightingManager,
                                      uint32_t currentFrame) const;

    void recordSwapchainCommandBuffer(const std::shared_ptr<PipelineManager>& pipelineManager,
                                      uint32_t currentFrame,
                                      uint32_t imageIndex) const;

    void createCommandPool();
  };

} // namespace vke

#endif //VKE_RENDERINGMANAGER_H
