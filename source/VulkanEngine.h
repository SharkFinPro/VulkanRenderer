#ifndef VKE_VULKANENGINE_H
#define VKE_VULKANENGINE_H

#include "EngineConfig.h"
#include "components/physicalDevice/GpuCapabilities.h"
#include <memory>
#include <vector>

namespace vke {

  class AssetManager;
  class Camera;
  class ComputingManager;
  class ImGuiInstance;
  class Instance;
  class JobPool;
  class LightingManager;
  class LogicalDevice;
  class PhysicalDevice;
  class PipelineManager;
  class RenderingManager;
  class Surface;
  class UploadQueue;
  struct VolumeView;
  class Window;

  class VulkanEngine {
  public:
    explicit VulkanEngine(const EngineConfig& engineConfig);

    ~VulkanEngine();

    [[nodiscard]] bool isActive() const;

    // An exception ends the frame: nothing of it is shown, and what was submitted for it is dropped as after any frame.
    // An application that catches it can go on with the next frame.
    void render();

    [[nodiscard]] std::shared_ptr<AssetManager> getAssetManager() const;

    [[nodiscard]] std::shared_ptr<Camera> getCamera() const;

    [[nodiscard]] std::shared_ptr<ImGuiInstance> getImGuiInstance() const;

    [[nodiscard]] std::shared_ptr<LightingManager> getLightingManager() const;

    [[nodiscard]] std::shared_ptr<RenderingManager> getRenderingManager() const;

    [[nodiscard]] std::shared_ptr<Window> getWindow() const;

    [[nodiscard]] GpuCapabilities getGpuCapabilities() const;

  private:
    std::shared_ptr<JobPool> m_jobPool;

    std::shared_ptr<Instance> m_instance;
    std::shared_ptr<Surface> m_surface;
    std::shared_ptr<Window> m_window;
    std::shared_ptr<PhysicalDevice> m_physicalDevice;
    std::shared_ptr<LogicalDevice> m_logicalDevice;

    std::shared_ptr<ImGuiInstance> m_imGuiInstance;

    std::shared_ptr<LightingManager> m_lightingManager;

    std::shared_ptr<UploadQueue> m_uploadQueue;

    std::shared_ptr<PipelineManager> m_pipelineManager;

    std::shared_ptr<RenderingManager> m_renderingManager;

    std::shared_ptr<ComputingManager> m_computingManager;

    std::shared_ptr<AssetManager> m_assetManager;

    std::shared_ptr<Camera> m_camera;

    // Scratch for updateInput: the cameras already driven this frame
    std::vector<const Camera*> m_processedCameras;

    // Scratch reused every frame
    std::vector<VolumeView> m_volumeViews;

    void initializeVulkanAndWindow(const EngineConfig& engineConfig);

    void createComponents(const EngineConfig& engineConfig);

    void createCamera(const EngineConfig& engineConfig);

    void renderFrame();

    void createNewFrame();

    // Polls the window and moves the camera.
    void updateInput();

    // Shuts the subsystems down in dependency order and destroys the Vulkan device; see the destructor.
    void shutdownSubsystems();
  };

} // namespace vke

#endif //VKE_VULKANENGINE_H
