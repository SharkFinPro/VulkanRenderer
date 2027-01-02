#ifndef VKE_ENGINECONFIG_H
#define VKE_ENGINECONFIG_H

#include "components/assets/textures/TextureCompression.h"
#include "components/lighting/LightingDetail.h"
#include "components/lighting/lights/ShadowMapLimits.h"
#include "components/lighting/lights/ShadowQuality.h"
#include "components/renderingManager/LevelOfDetail.h"
#include "components/renderingManager/PoseUpdateRate.h"
#include "components/renderingManager/Multisampling.h"
#include "components/window/PresentMode.h"
#include "components/window/TitleBar.h"
#include "utilities/LightingSpace.h"
#include <glm/vec3.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace vke {

  struct EngineConfig {
    struct Window {
      uint32_t width = 1280;
      uint32_t height = 720;
      std::string title = "Vulkan Engine";
      // Initial mode only; Window::setFullscreen() switches at runtime.
      bool fullscreen = false;
      bool resizable = true;
      // Escape raises a close request like the window system's close button, which listeners can veto. ImGui also
      // uses Escape to cancel text edits and popups, so applications with text input usually leave this off.
      bool closeOnEscape = false;
      // custom: no window system title bar; the application draws its own and reports where with
      // Window::setTitleBarLayout. Initial only. Stays standard on Wayland: docs/architecture/custom-title-bars.md.
      WindowDecoration decoration = WindowDecoration::standard;
      // With the custom decoration on macOS, keep the traffic-light buttons. Elsewhere the window system's buttons
      // can't be kept without its title bar, and this is ignored.
      bool showSystemControls = true;
    } window;

    struct Camera {
      glm::vec3 position = glm::vec3{ 0.0f };
      float speed = 1.0f;
    } camera;

    struct ImGui {
      bool useDockspace = true;
      // With the dockspace, a window dragged outside the main window becomes its own OS window. Has no effect on Wayland,
      // where windows can't be positioned, or when the engine presents from a queue family other than graphics.
      bool detachableWindows = true;
      // How many textures ImGui can show at once through Texture::getImGuiTexture. Views need none.
      uint32_t maxTextures = 5;
      std::function<void()> styleSetup;
    } imGui;

    // Present mode and frame rate cap semantics: docs/architecture/frame-pacing.md.
    struct Rendering {
      // Initial ray tracing state; only takes effect when the hardware supports ray tracing.
      // Can be changed at runtime via RenderingManager::enableRayTracing()/disableRayTracing().
      bool rayTracingEnabled = true;
      // When ray tracing, the shadow casters that hold still share one acceleration structure, which makes shadow rays
      // cheaper for extra memory. RenderingManager::setStaticShadowCasterMerging changes it at runtime.
      bool mergeStaticShadowCasters = true;
      // Initial present mode preference; falls back per choosePresentMode when the surface lacks it. Vsync by default, so
      // no frame is drawn that the display can't show. RenderingManager::setPresentMode changes it at runtime.
      PresentMode presentMode = PresentMode::fifo;
      // Frames per second; 0 = unlimited. RenderingManager::setFrameRateLimit changes it at runtime.
      double frameRateLimit = 0.0;
      // Bytes of mesh and texture data copied to the GPU per frame; the rest waits for the next frame, oldest first. An
      // upload larger than this goes alone in a frame of its own. RenderingManager::setUploadBytesPerFrame changes it at
      // runtime.
      uint64_t uploadBytesPerFrame = 8ull * 1024 * 1024;
      // Milliseconds of the frame's CPU time spent creating volume surface meshes, for all surfaces together; the rest
      // wait for the next frame. 16 meshes of edits and one of a surface's first build are created whatever it is, so 0
      // is the slowest. RenderingManager::setVolumeMeshTimeBudget changes it at runtime.
      double volumeMeshMillisecondsPerFrame = 2.0;
      // Bounds the memory of the shadow maps, up to GpuCapabilities::maxShadowMaps; more than that is refused
      // (std::invalid_argument). LightingManager::setShadowMapLimits changes it at runtime.
      ShadowMapLimits shadowMapLimits;
      // Shadow map sizes, cascades, filter samples and small caster culling, checked against the device's image limits.
      // LightingManager::setShadowQuality changes it at runtime.
      ShadowQuality shadowQuality;
      // noSpecular leaves the specular highlights out of the rasterized surfaces, for a weak GPU.
      // LightingManager::setLightingDetail changes it at runtime.
      LightingDetail lightingDetail = LightingDetail::full;
      // How finely models are drawn from afar: full quality by default, or coarser for a weak GPU.
      // RenderingManager::setLevelOfDetail changes it at runtime.
      LevelOfDetail levelOfDetail;
      // How often skinned rigs that look small take a new pose: in every frame by default, or less often to save GPU
      // time in crowds. RenderingManager::setPoseUpdateRate changes it at runtime.
      PoseUpdateRate poseUpdateRate;
      // Samples of the views' scene passes: automatic takes 4 only while a view shades forward.
      // RenderingManager::setMultisampling changes it at runtime.
      Multisampling multisampling = Multisampling::automatic;
      // Whether alpha blended particles are sorted back to front for each view; off saves the sort passes and memory,
      // and overlapping particles may blend in the wrong order. RenderingManager::setParticleSorting changes it at
      // runtime.
      bool sortParticles = true;
      // linear: sRGB color textures and application colors are decoded on the way in, the scene is lit and blended in
      // linear light and the final pass encodes it once. display: nothing is converted, the older look, kept for one
      // release. Startup only: docs/architecture/rendering.md, Lighting space.
      LightingSpace lightingSpace = LightingSpace::linear;
    } rendering;

    struct Memory {
      // Bytes of device-local memory (the GPU's own, or its share of system memory on an integrated GPU) for the whole
      // process to keep to; 0 = automatic: what the driver says this process can use, less a sixteenth, or three
      // quarters of the memory when the driver doesn't say. More than the driver's figure counts as that figure.
      // Reported, with how close the use is, in FrameStatistics::memory; passing it is not an error.
      uint64_t deviceBudgetBytes = 0;
    } memory;

    struct Assets {
      // Keeps the mip levels of textures and the levels of detail of models as files, so that the next run reads them
      // instead of making them again: docs/architecture/resources.md, Derived data cache.
      struct Cache {
        bool enabled = true;
        // Empty: VulkanEngine/DerivedData and the executable's name in the user's directory for caches
        // (%LOCALAPPDATA%, $XDG_CACHE_HOME or ~/.cache, ~/Library/Caches), so applications whose executables have the
        // same name share one. Created when it is not there. The files hold the content of images, though not their
        // names, and stay when the application is uninstalled: one that ships should name a directory its uninstaller
        // deletes.
        std::filesystem::path directory;
        // What all files of the directory take at most, whoever wrote them, but for the time until the ones unused for
        // longest are deleted: 0 empties it at startup. The levels of a 4096 x 4096 texture are 85 MiB, or
        // 11 to 21 compressed.
        uint64_t maxBytes = 4ull * 1024 * 1024 * 1024;
      } cache;

      // Which mip levels of the textures and levels of detail of the models the GPU holds:
      // docs/architecture/resources.md, Texture residency and Geometry residency.
      struct Residency {
        // Takes away levels nothing shows when device memory is nearly at its budget (Memory::deviceBudgetBytes), and
        // adds those that are drawn. Off, everything keeps all of its levels.
        bool enabled = true;
        // The largest side of a mip level that AssetManager::loadTexture's textures have, 0 for no limit. Lowers the
        // quality for less memory and shorter loading, as a device without memory of its own may need: 2048 or 1024
        // there. AssetManager::setMaxTextureDimension changes it later and says what it leaves out.
        uint32_t maxTextureDimension = 0;
        // The finest level of detail of the models, 0 for the model itself: about half the triangles for each. For less
        // memory too, at the cost of detail. AssetManager::setFinestModelLod changes it later and says what it leaves out.
        uint32_t finestModelLod = 0;
        // Keeps the vertices and indices of every model in memory, 48 bytes for a vertex and 4 for an index. Otherwise
        // a model from a file lets go of them once the cache has them, and Model::getVertices and Model::getIndices
        // read them again the first time they are called. For one model, call one of those after loading it instead.
        bool keepModelGeometry = false;
      } residency;

      // Whether AssetManager::loadTexture's textures are compressed, which takes an eighth of the memory, or a quarter
      // with alpha, at the cost of slight errors in their colors. fast is worth it on a device without memory of its own
      // and for scenes that do not fit in the budget. A texture is drawn uncompressed until that is done in the
      // background, or compressed from the start once the derived data cache has it. It takes all of them, those that
      // hold data (normals, masks, packed channels) and those shown through ImGui too, and the endpoints of its blocks
      // have 5, 6 and 5 bits, which can tint a gray map slightly. Without device support
      // (GpuCapabilities::textureCompression) nothing is compressed: docs/architecture/resources.md, Texture compression.
      TextureCompression textureCompression = TextureCompression::none;
    } assets;

    struct Jobs {
      // Worker threads for engine CPU work; 0 = hardware threads minus two, at least one.
      uint32_t workerCount = 0;
    } jobs;
  };

} // namespace vke

#endif //VKE_ENGINECONFIG_H
