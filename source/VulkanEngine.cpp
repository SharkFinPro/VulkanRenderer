#include "VulkanEngine.h"
#include "components/assets/AssetManager.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/residency/ResidencyManager.h"
#include "components/assets/volume/VolumeLoading.h"
#include "components/camera/Camera.h"
#include "components/computingManager/ComputingManager.h"
#include "components/imGui/ImGuiInstance.h"
#include "components/instance/Instance.h"
#include "components/lighting/LightingManager.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "components/profiler/Profiler.h"
#include "components/renderingManager/FrameScheduler.h"
#include "components/renderingManager/RenderingManager.h"
#include "components/renderingManager/renderer3D/Renderer3D.h"
#include "components/uploadQueue/UploadQueue.h"
#include "components/window/Surface.h"
#include "components/window/Window.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <cassert>
#include <stdexcept>

namespace vke {

  namespace {

    // Null when it is off or has no directory
    std::shared_ptr<DerivedDataCache> createCache(const EngineConfig::Assets::Cache& config,
                                                  JobPool& jobPool)
    {
      return config.enabled ? DerivedDataCache::create(config.directory, config.maxBytes, jobPool) : nullptr;
    }

  } // namespace

  VulkanEngine::VulkanEngine(const EngineConfig& engineConfig)
  {
    if (!glfwInit())
    {
      throw std::runtime_error("Failed to initialize GLFW!");
    }

    initializeVulkanAndWindow(engineConfig);

    createComponents(engineConfig);

    createCamera(engineConfig);
  }

  VulkanEngine::~VulkanEngine()
  {
    // Jobs may reference subsystems, so the workers must be gone before anything else, the device included.
    if (m_assetManager)
    {
      m_assetManager->cancelJobs();
    }

    m_jobPool.reset();

    if (m_logicalDevice)
    {
      shutdownSubsystems();

      // The device and the instance go now, whatever the application still holds of what the engine handed out: every
      // object that owns Vulkan objects has been shut down, and holds no reference to the device any more.
      assert(m_logicalDevice.use_count() == 1 && "something still holds the logical device after the shutdown");

      m_logicalDevice.reset();
      m_physicalDevice.reset();
      m_instance.reset();
    }

    glfwTerminate();
  }

  void VulkanEngine::shutdownSubsystems()
  {
    m_logicalDevice->waitIdle();

    // An application can hold the asset manager longer than the engine; what it released must go while ImGui and
    // the device still exist (textures remove their ImGui descriptor sets). The device is idle, so retired
    // resources can be destroyed at once; a render object leaves its texture for the next pass.
    do
    {
      m_logicalDevice->destroyRetiredResources();
    } while (m_assetManager->destroyReleasedResources());

    // Each subsystem destroys its Vulkan objects and lets go of the device, so one the application keeps is inert.
    m_renderingManager->shutdown();
    m_pipelineManager.reset();
    m_surface.reset();
    m_computingManager.reset();
    m_lightingManager->shutdown();
    m_assetManager->shutdown();
    m_uploadQueue->shutdown();

    // Subsystems shut down above may have retired resources that need ImGui to be destroyed.
    m_logicalDevice->destroyRetiredResources();

    // What the application still holds, textures with ImGui descriptor sets among it, while ImGui exists.
    m_logicalDevice->shutdownObjects();

    // Objects shut down above may have retired resources (a texture's ImGui descriptor set) that need ImGui.
    m_logicalDevice->destroyRetiredResources();

    m_imGuiInstance->shutdown();
    m_window->shutdown();

    m_logicalDevice->shutdown();
  }

  bool VulkanEngine::isActive() const
  {
    if (m_window)
    {
      return m_window->isOpen();
    }

    return false;
  }

  void VulkanEngine::render()
  {
    try
    {
      renderFrame();
    }
    catch (...)
    {
      // The frame still ends, or later frames would wait for it forever, and what was submitted for it goes, since the
      // application submits it again
      m_renderingManager->abandonFrame();
      createNewFrame();
      throw;
    }
  }

  void VulkanEngine::renderFrame()
  {
    const auto profiler = m_renderingManager->getProfiler();

    // Ends the previous frame's timeline, which ran until now
    profiler->beginFrame();

    // The one point where the frame rate cap is enforced. Input is polled after the wait, so the camera sees fresh
    // input; what the application built before calling render() saw input from before it.
    {
      const CpuProfileScope limitScope(*profiler, "Frame rate limit", true);

      m_renderingManager->waitForFrameRateLimit();
    }

    {
      const CpuProfileScope inputScope(*profiler, "Input");

      updateInput();
    }

    const auto frameScheduler = m_renderingManager->getFrameScheduler();

    {
      const CpuProfileScope beginScope(*profiler, "Begin frame");

      frameScheduler->beginFrame();

      // The frame that last used this slot has finished on the GPU, so its timings can be read
      profiler->beginGpuFrame(frameScheduler->getCurrentFrame());

      m_uploadQueue->beginFrame();
    }

    {
      const CpuProfileScope volumeScope(*profiler, "Volume surfaces");

      // The meshes the upload queue just marked ready can swap in this frame
      m_volumeViews.clear();
      m_renderingManager->appendVolumeViews(m_volumeViews);

      m_assetManager->updateVolumeSurfaces(m_volumeViews, m_renderingManager->getVolumeMeshTimeBudget() / 1000.0);
    }

    const uint32_t currentFrame = frameScheduler->getCurrentFrame();

    {
      const CpuProfileScope levelsScope(*profiler, "Model and texture levels");

      // After the volume surfaces, whose missing chunks show, for what they left of the frame's uploads
      m_assetManager->updateLevels(currentFrame, *profiler);
    }

    {
      const CpuProfileScope computeScope(*profiler, "Compute");

      m_computingManager->doComputing(m_pipelineManager, currentFrame, m_renderingManager->getRenderer2D(),
                                      m_renderingManager->getRenderer3D());
    }

    {
      const CpuProfileScope renderingScope(*profiler, "Rendering");

      m_renderingManager->doRendering(m_pipelineManager, m_lightingManager, currentFrame);
    }

    {
      const CpuProfileScope newFrameScope(*profiler, "New frame");

      createNewFrame();
    }

    {
      // Only once this frame's draws, including ImGui's, were recorded and submitted.
      const CpuProfileScope releaseScope(*profiler, "Release resources");

      m_assetManager->destroyReleasedResources();
    }

    // Once the frame has given back what it can, for the profiler and for what the next frame decides
    m_logicalDevice->updateMemoryUsage();

    profiler->endFrame(m_uploadQueue->getPendingBytes(), m_assetManager->getResidencyStatistics());
  }

  void VulkanEngine::updateInput()
  {
    m_window->update();

    const auto& views = m_renderingManager->getViews();

    m_processedCameras.clear();

    for (const auto& view : views)
    {
      Camera* camera = view->getCamera().get();

      if (camera == nullptr || !camera->isEnabled() || std::ranges::find(m_processedCameras, camera) != m_processedCameras.end())
      {
        continue;
      }

      m_processedCameras.push_back(camera);

      // A camera shared by several views moves while any of them is focused or dragged, and zooms while any is hovered
      bool focused = false;
      bool hovered = false;
      bool rightDragged = false;

      for (const auto& attached : views)
      {
        if (attached->getCamera().get() != camera)
        {
          continue;
        }

        focused = focused || attached->isFocused();
        hovered = hovered || attached->isHovered();
        rightDragged = rightDragged || attached->isRightDragged();
      }

      // Every frame, so the camera's clock does not count the time the views spent unfocused as one long step.
      camera->processInput(m_window, focused, rightDragged);

      if (hovered)
      {
        camera->processScroll(m_window);
      }

      // Every attached view follows the camera, whether or not it is the one being driven
      for (const auto& attached : views)
      {
        if (attached->getCamera().get() == camera)
        {
          attached->setCameraParameters(camera->getPosition(), camera->getViewMatrix());
        }
      }
    }
  }

  std::shared_ptr<AssetManager> VulkanEngine::getAssetManager() const
  {
    return m_assetManager;
  }

  std::shared_ptr<Camera> VulkanEngine::getCamera() const
  {
    return m_camera;
  }

  std::shared_ptr<ImGuiInstance> VulkanEngine::getImGuiInstance() const
  {
    return m_imGuiInstance;
  }

  std::shared_ptr<LightingManager> VulkanEngine::getLightingManager() const
  {
    return m_lightingManager;
  }

  std::shared_ptr<RenderingManager> VulkanEngine::getRenderingManager() const
  {
    return m_renderingManager;
  }

  std::shared_ptr<Window> VulkanEngine::getWindow() const
  {
    return m_window;
  }

  GpuCapabilities VulkanEngine::getGpuCapabilities() const
  {
    return m_physicalDevice->getCapabilities();
  }

  void VulkanEngine::initializeVulkanAndWindow(const EngineConfig& engineConfig)
  {
    m_instance = std::make_shared<Instance>();

    m_window = std::make_shared<Window>(engineConfig.window);

    m_surface = std::make_shared<Surface>(m_instance, m_window);

    m_physicalDevice = std::make_shared<PhysicalDevice>(m_instance, m_surface);

    m_logicalDevice = std::make_shared<LogicalDevice>(m_physicalDevice, m_instance->debugUtilsEnabled(),
                                                      engineConfig.memory.deviceBudgetBytes,
                                                      engineConfig.rendering.lightingSpace);
  }

  void VulkanEngine::createComponents(const EngineConfig& engineConfig)
  {
    m_jobPool = std::make_shared<JobPool>(engineConfig.jobs.workerCount);

    m_uploadQueue = std::make_shared<UploadQueue>(m_logicalDevice, engineConfig.rendering.uploadBytesPerFrame);

    const EngineConfig::Assets::Residency& residency = engineConfig.assets.residency;

    m_assetManager = std::make_shared<AssetManager>(m_logicalDevice, m_uploadQueue, m_jobPool,
                                                    createCache(engineConfig.assets.cache, *m_jobPool),
                                                    ResidencySettings {
                                                      .enabled = residency.enabled,
                                                      .maxTextureDimension = residency.maxTextureDimension,
                                                      .finestModelLod = residency.finestModelLod,
                                                      .keepModelGeometry = residency.keepModelGeometry
                                                    },
                                                    engineConfig.assets.textureCompression);

    m_renderingManager = std::make_shared<RenderingManager>(
      m_logicalDevice,
      m_surface,
      m_window,
      engineConfig.rendering.rayTracingEnabled,
      engineConfig.rendering.mergeStaticShadowCasters,
      engineConfig.rendering.presentMode,
      engineConfig.rendering.frameRateLimit,
      engineConfig.rendering.volumeMeshMillisecondsPerFrame,
      m_assetManager,
      m_uploadQueue
    );

    m_renderingManager->setLevelOfDetail(engineConfig.rendering.levelOfDetail);
    m_renderingManager->setPoseUpdateRate(engineConfig.rendering.poseUpdateRate);
    m_renderingManager->setMultisampling(engineConfig.rendering.multisampling);
    m_renderingManager->setParticleSorting(engineConfig.rendering.sortParticles);

    m_lightingManager = std::make_shared<LightingManager>(m_logicalDevice, engineConfig.rendering.shadowMapLimits,
                                                          engineConfig.rendering.shadowQuality,
                                                          engineConfig.rendering.lightingDetail);

    m_pipelineManager = std::make_shared<PipelineManager>(
      m_logicalDevice,
      m_renderingManager,
      m_lightingManager,
      m_assetManager
    );

    m_imGuiInstance = std::make_shared<ImGuiInstance>(
      m_window,
      m_instance,
      m_logicalDevice,
      m_renderingManager->getSwapChainImageFormat(),
      engineConfig.imGui
    );

    // The custom decoration may need to see mouse presses before ImGui does, so it chains in after ImGui's callbacks.
    m_window->attachTitleBarInput();

    m_computingManager = std::make_shared<ComputingManager>(m_logicalDevice, m_renderingManager->getFrameScheduler(),
                                                            m_renderingManager->getProfiler());
  }

  void VulkanEngine::createCamera(const EngineConfig& engineConfig)
  {
    m_camera = std::make_shared<Camera>(engineConfig.camera);
  }

  void VulkanEngine::createNewFrame()
  {
    m_imGuiInstance->createNewFrame();

    m_lightingManager->clearLightsToRender();

    m_renderingManager->createNewFrame();
  }

} // namespace vke