#include "../common/gui.h"
#include "../common/testConfig.h"
#include "AllocationCheck.h"
#include "CompressionCheck.h"
#include "GeometryCheck.h"
#include "MipCheck.h"
#include "ModelFileCheck.h"
#include "ReleaseCheck.h"
#include "ResidencyCheck.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/lighting/lights/DirectionalLight.h>
#include <source/components/lighting/lights/SpotLight.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/cache/DerivedDataCache.h>
#include <source/components/assets/objects/Mesh.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RiggedModelFile.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/assets/particleSystems/SmokeSystem.h>
#include <source/components/assets/residency/ResidencyManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/assets/volume/VolumeSource.h>
#include <source/components/assets/volume/VolumeSurface.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/camera/Camera.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/renderingManager/FrameScheduler.h>
#include <source/components/renderingManager/renderer2D/Renderer2D.h>
#include <source/components/renderingManager/renderer3D/MousePicker.h>
#include <source/components/window/Window.h>
#include <source/VulkanEngine.h>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {

  struct Options {
    // Keeps what the engine hands out alive past the engine, then drops it, as an application can
    bool holdSubsystems = false;
    // With holdSubsystems: also calls the held subsystems after the engine is gone and expects std::logic_error
    bool checkInert = false;
    // Makes every checked public call with a null before the first frame and expects std::invalid_argument
    bool checkNull = false;
    // Loads missing and wrong files before the first frame and expects std::runtime_error naming each
    bool checkAssets = false;
    // Passes every light setter and create call a value it must refuse and expects std::invalid_argument
    bool checkLights = false;
    // Fails unless a model loads from a read file as from its path, and a render object answers as its setters say
    bool checkModelFiles = false;
    // Creates thousands of resources and fails unless they share few device allocations
    bool checkAllocations = false;
    // Releases an object a frame's batch names and fails unless it outlives memory running out before that frame
    bool checkRelease = false;
    // Changes how many mip levels textures hold and fails unless each request does what it says
    bool checkMips = false;
    // Lets the engine decide it and overrides that, and fails unless both do what AssetManager says; with or without
    // memory for it
    bool checkResidency = false;
    bool checkShortResidency = false;
    // Has textures compressed and fails unless each is in the end, whatever happens meanwhile
    bool checkCompression = false;
    // The same for the levels of detail of models
    bool checkGeometry = false;
    bool checkShortGeometry = false;
    // 0 runs until the window closes; holdSubsystems and the checks without it run a few frames
    uint64_t frames = 0;

    // Whether an option asks for a run that must end by itself
    [[nodiscard]] bool unattended() const
    {
      return holdSubsystems || checkNull || checkLights || checkAssets || checkModelFiles || checkAllocations ||
             checkRelease || checksMemory();
    }

    [[nodiscard]] bool checksMemory() const
    {
      return checkMips || checkResidency || checkShortResidency || checkCompression || checkGeometry ||
             checkShortGeometry;
    }
  };

  [[nodiscard]] bool parseSwitch(const std::string_view flag,
                                 Options& options)
  {
    struct Target {
      std::string_view name;
      bool* value;
    };

    const std::array<Target, 14> targets {{
      { "--hold-subsystems", &options.holdSubsystems },
      { "--check-inert", &options.checkInert },
      { "--check-null", &options.checkNull },
      { "--check-assets", &options.checkAssets },
      { "--check-allocations", &options.checkAllocations },
      { "--check-release", &options.checkRelease },
      { "--check-model-files", &options.checkModelFiles },
      { "--check-lights", &options.checkLights },
      { "--check-mips", &options.checkMips },
      { "--check-residency", &options.checkResidency },
      { "--check-short-residency", &options.checkShortResidency },
      { "--check-compression", &options.checkCompression },
      { "--check-geometry", &options.checkGeometry },
      { "--check-short-geometry", &options.checkShortGeometry }
    }};

    for (const Target& target : targets)
    {
      if (flag == target.name)
      {
        *target.value = true;
        return true;
      }
    }

    return false;
  }

  [[nodiscard]] bool parseOptions(const int argc,
                                  char** argv,
                                  Options& options)
  {
    for (int i = 1; i < argc; ++i)
    {
      if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
      {
        options.frames = std::stoull(argv[++i]);
      }
      else if (!parseSwitch(argv[i], options))
      {
        return false;
      }
    }

    options.holdSubsystems = options.holdSubsystems || options.checkInert;

    if (options.unattended() && options.frames == 0)
    {
      options.frames = 60;
    }

    return true;
  }

  // Checks that say nothing with the other compression, and fail for it
  [[nodiscard]] bool allowsCompression(const Options& options)
  {
    const auto compression = testTextureCompression();

    if (options.checkMips && compression == vke::TextureCompression::fast)
    {
      std::cerr << "--check-mips counts what is uncompressed, so it takes no --compression fast" << std::endl;
      return false;
    }

    if (options.checkCompression && compression == vke::TextureCompression::none)
    {
      std::cerr << "--check-compression takes no --compression none" << std::endl;
      return false;
    }

    return true;
  }

  // Everything the application can keep from the engine: each getter's subsystem, the objects those hand out and what
  // they created
  struct Held {
    std::shared_ptr<vke::AssetManager> assets;
    std::shared_ptr<vke::Camera> camera;
    std::shared_ptr<vke::ImGuiInstance> gui;
    std::shared_ptr<vke::LightingManager> lighting;
    std::shared_ptr<vke::RenderingManager> rendering;
    std::shared_ptr<vke::Window> window;
    std::shared_ptr<vke::Renderer2D> renderer2D;
    std::shared_ptr<vke::Renderer3D> renderer3D;
    std::shared_ptr<vke::MousePicker> mousePicker;
    std::shared_ptr<vke::FrameScheduler> frameScheduler;
    std::shared_ptr<vke::Texture2D> texture;
    std::shared_ptr<vke::Texture2D> specular;
    std::shared_ptr<vke::Model> model;
    std::shared_ptr<vke::RenderObject> object;
    std::shared_ptr<vke::Light> light;
    std::shared_ptr<vke::SmokeSystem> smoke;
    std::shared_ptr<vke::ParticleSystem> particles;
    std::shared_ptr<vke::Mesh> mesh;
    // Still changing when the engine goes
    std::vector<std::shared_ptr<vke::Texture2D>> changing;
  };

  void holdSubsystems(vke::VulkanEngine& renderer,
                      Held& held)
  {
    held.assets = renderer.getAssetManager();
    held.camera = renderer.getCamera();
    held.gui = renderer.getImGuiInstance();
    held.lighting = renderer.getLightingManager();
    held.rendering = renderer.getRenderingManager();
    held.window = renderer.getWindow();
    held.renderer2D = held.rendering->getRenderer2D();
    held.renderer3D = held.rendering->getRenderer3D();
    held.mousePicker = held.renderer3D->getMousePicker();
    held.frameScheduler = held.rendering->getFrameScheduler();
    held.smoke = held.assets->createSmokeSystem({ 0.0f, 0.0f, 0.0f }, 1000);
    held.particles = held.assets->createParticleSystem({ .maxParticles = 1000 });

    // Created last and never drawn, so its upload is still pending when the engine goes
    constexpr std::array positions { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    constexpr std::array<uint32_t, 3> indices { 0, 1, 2 };

    held.mesh = held.assets->createMesh({
      .vertexData = std::as_bytes(std::span(positions)),
      .vertexStride = 3 * sizeof(float),
      .indices = indices
    });
  }

  // Whether call throws an Error whose message contains mention
  template <typename Error, typename Call>
  [[nodiscard]] bool throwsError(const std::string& what,
                                 const char* errorName,
                                 Call&& call,
                                 const std::string& mention = {})
  {
    try
    {
      call();
    }
    catch (const Error& error)
    {
      const bool named = std::string(error.what()).find(mention) != std::string::npos;

      (named ? std::cout : std::cerr) << (named ? "ok: " : "FAIL: ") << what << " throws: " << error.what()
                                      << std::endl;
      return named;
    }
    catch (...)
    {
      std::cerr << "FAIL: " << what << " threw something other than " << errorName << std::endl;
      return false;
    }

    std::cerr << "FAIL: " << what << " did not throw" << std::endl;
    return false;
  }

  template <typename Call>
  [[nodiscard]] bool throwsLogicError(const char* what,
                                      Call&& call)
  {
    return throwsError<std::logic_error>(what, "std::logic_error", std::forward<Call>(call));
  }

  // The engine is gone: what needs the GPU must throw, and what only reads CPU state or releases must be harmless
  [[nodiscard]] bool checkInert(const Held& held)
  {
    bool ok = true;

    ok &= throwsLogicError("AssetManager::loadTexture", [&held] {
      static_cast<void>(held.assets->loadTexture("assets/textures/viking_room.png"));
    });
    ok &= throwsLogicError("AssetManager::setResidentMips", [&held] {
      held.assets->setResidentMips(held.texture, 1);
    });
    ok &= throwsLogicError("AssetManager::preloadModel", [&held] {
      static_cast<void>(held.assets->preloadModel(held.model));
    });

    // Plain numbers, which stay readable
    static_cast<void>(held.assets->getCacheStatistics());
    held.assets->clearCache();

    ok &= throwsLogicError("LightingManager::createPointLight", [&held] {
      static_cast<void>(held.lighting->createPointLight({ 0, 0, 0 }, { 1, 1, 1 }, 0.1f, 0.5f));
    });
    ok &= throwsLogicError("RenderingManager::getSwapChainImageFormat", [&held] {
      static_cast<void>(held.rendering->getSwapChainImageFormat());
    });
    ok &= throwsLogicError("ImGuiInstance::createNewFrame", [&held] {
      held.gui->createNewFrame();
    });
    ok &= throwsLogicError("Renderer3D::renderObject", [&held] {
      held.renderer3D->renderObject(held.object, vke::PipelineType::object);
    });
    ok &= throwsLogicError("Renderer3D::renderObjects", [&held] {
      held.renderer3D->renderObjects(std::array { vke::ObjectSubmission { .object = held.object.get() } });
    });
    ok &= throwsLogicError("FrameScheduler::beginFrame", [&held] {
      held.frameScheduler->beginFrame();
    });
    ok &= throwsLogicError("ParticleSystem::prepareSimulation", [&held] {
      held.particles->prepareSimulation(0, glm::mat4(1.0f));
    });
    ok &= throwsLogicError("ParticleSystem::setDescription (reallocating)", [&held] {
      held.particles->setDescription({ .maxParticles = 2000 });
    });
    ok &= throwsLogicError("Texture::getImGuiTexture", [&held] {
      static_cast<void>(held.texture->getImGuiTexture());
    });

    ok &= throwsLogicError("Renderer3D::renderBatch", [&held] {
      held.renderer3D->renderBatch(std::make_shared<vke::ObjectBatch>());
    });

    held.renderer3D->createNewFrame();
    held.assets->release(held.object);
    held.assets->release(held.texture);

    if (held.window->isOpen())
    {
      std::cerr << "FAIL: the window of a destroyed engine reads as open" << std::endl;
      ok = false;
    }

    return ok;
  }

  void createScene(vke::VulkanEngine& renderer,
                   Held& held)
  {
    const auto assets = renderer.getAssetManager();

    held.texture = assets->loadTexture("assets/textures/viking_room.png");
    held.specular = assets->loadTexture("assets/textures/blank_specular.png");
    // Creates the texture's ImGui descriptor set, so shutting it down runs the ImGui removal path
    static_cast<void>(held.texture->getImGuiTexture());
    held.model = assets->loadModel("assets/models/viking_room.obj", { -90, 0, 0 });
    held.object = assets->loadRenderObject(held.texture, held.specular, held.model);
    held.object->setPosition({ 0, -1.0f, 5.0f });
    held.object->setScale(2.0f);
    held.light = renderer.getLightingManager()->createPointLight({ 0, 3.5f, 0 }, { 1.0f, 1.0f, 1.0f }, 0.1f, 0.5f, 1.0f);
  }

  // A public call made with a null, and the names its exception must mention
  struct NullCase {
    const char* function;
    const char* argument;
    std::function<void()> call;
  };

  [[nodiscard]] bool throwsOnNull(const std::initializer_list<NullCase> cases)
  {
    bool ok = true;

    for (const NullCase& nullCase : cases)
    {
      ok &= throwsError<std::invalid_argument>(
        std::string(nullCase.function) + " with a null " + nullCase.argument, "std::invalid_argument", nullCase.call,
        std::string(nullCase.function) + ": " + nullCase.argument + " ");
    }

    return ok;
  }

  [[nodiscard]] bool checkNullAssets(const Held& held,
                                     vke::AssetManager& assets)
  {
    const std::shared_ptr<vke::Texture2D> noTexture;

    return throwsOnNull({
      { "AssetManager::loadTexture", "path", [&] { static_cast<void>(assets.loadTexture(nullptr)); } },
      { "AssetManager::setResidentMips", "texture", [&] { assets.setResidentMips(nullptr, 1); } },
      { "AssetManager::readTexture", "texture", [&] { static_cast<void>(assets.readTexture(noTexture)); } },
      { "AssetManager::isChangingResidentMips", "texture", [&] {
        static_cast<void>(assets.isChangingResidentMips(nullptr));
      } },
      { "AssetManager::preloadModel", "model", [&] { static_cast<void>(assets.preloadModel(nullptr)); } },
      { "AssetManager::pinModel", "model", [&] { assets.pinModel(nullptr); } },
      { "AssetManager::unpinModel", "model", [&] { assets.unpinModel(nullptr); } },
      { "AssetManager::getModelResidency", "model",
        [&] { static_cast<void>(assets.getModelResidency(nullptr)); } },
      { "AssetManager::loadModel", "path", [&] { static_cast<void>(assets.loadModel(nullptr)); } },
      { "AssetManager::loadModel", "file", [&] { static_cast<void>(assets.loadModel(vke::ModelFile {})); } },
      { "AssetManager::readModelFile", "path",
        [] { static_cast<void>(vke::AssetManager::readModelFile(nullptr)); } },
      { "AssetManager::loadRenderObject", "texture",
        [&] { static_cast<void>(assets.loadRenderObject(noTexture, held.specular, held.model)); } },
      { "AssetManager::loadRenderObject", "specularMap",
        [&] { static_cast<void>(assets.loadRenderObject(held.texture, noTexture, held.model)); } },
      { "AssetManager::loadRenderObject", "model",
        [&] { static_cast<void>(assets.loadRenderObject(held.texture, held.specular, nullptr)); } },
      { "AssetManager::loadRiggedObject", "texture",
        [&] { static_cast<void>(assets.loadRiggedObject(noTexture, held.specular, nullptr)); } },
      { "AssetManager::loadRiggedObject", "specularMap",
        [&] { static_cast<void>(assets.loadRiggedObject(held.texture, noTexture, nullptr)); } },
      { "AssetManager::loadRiggedObject", "riggedModel",
        [&] { static_cast<void>(assets.loadRiggedObject(held.texture, held.specular, nullptr)); } },
      { "AssetManager::createVolumeSurface", "source",
        [&] { static_cast<void>(assets.createVolumeSurface({}, nullptr)); } }
    });
  }

  // loadRiggedModel takes no pointer; a rig that holds nothing is what it must refuse
  [[nodiscard]] bool checkEmptyRig(vke::AssetManager& assets)
  {
    return throwsError<std::invalid_argument>(
      "AssetManager::loadRiggedModel with an empty file", "std::invalid_argument",
      [&] { static_cast<void>(assets.loadRiggedModel(vke::RiggedModelFile {})); }, "AssetManager::loadRiggedModel: ");
  }

  // Submissions, so made while a frame is being built
  [[nodiscard]] bool checkNullSubmissions(vke::VulkanEngine& renderer)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();
    const std::shared_ptr<vke::RenderObject> noObject;
    const std::shared_ptr<vke::VolumeSurface> noSurface;
    constexpr auto pipeline = vke::PipelineType::object;

    return throwsOnNull({
      { "Renderer3D::renderObject", "renderObject", [&] { r3d->renderObject(noObject, pipeline); } },
      { "Renderer3D::renderPickableObject", "renderObject", [&] { r3d->renderPickableObject(noObject, pipeline); } },
      { "Renderer3D::renderObjects", "object",
        [&] { r3d->renderObjects(std::array { vke::ObjectSubmission {} }); } },
      { "Renderer3D::renderBatch", "batch", [&] { r3d->renderBatch(nullptr); } },
      { "ObjectBatch::add", "object", [] { static_cast<void>(vke::ObjectBatch().add(vke::BatchedSubmission {})); } },
      { "Renderer3D::renderOutline", "renderObject", [&] { r3d->renderOutline(noObject, glm::vec4(1.0f)); } },
      { "Renderer3D::renderOutline", "surface",
        [&] { r3d->renderOutline(noSurface, glm::mat4(1.0f), glm::vec4(1.0f)); } },
      { "Renderer3D::renderRiggedObject", "riggedObject", [&] { r3d->renderRiggedObject(nullptr, pipeline); } },
      { "Renderer3D::renderRiggedOutline", "riggedObject",
        [&] { r3d->renderRiggedOutline(nullptr, glm::vec4(1.0f)); } },
      { "Renderer3D::renderVolumeSurface", "surface",
        [&] { r3d->renderVolumeSurface(noSurface, glm::mat4(1.0f)); } },
      { "Renderer3D::renderSmokeSystem", "smokeSystem", [&] { r3d->renderSmokeSystem(nullptr); } },
      { "Renderer3D::renderParticleSystem", "system", [&] { r3d->renderParticleSystem(nullptr); } },
      { "LightingManager::renderLight", "light",
        [&] { renderer.getLightingManager()->renderLight(nullptr); } },
      { "MousePicker::requestPick", "callback", [&] { r3d->getMousePicker()->requestPick({}); } }
    });
  }

  [[nodiscard]] bool checkNullWindowAndGui(vke::VulkanEngine& renderer)
  {
    const auto gui = renderer.getImGuiInstance();
    const auto camera = renderer.getCamera();
    const auto window = renderer.getWindow();
    int size = 0;

    return throwsOnNull({
      { "ImGuiInstance::dockTop", "widget", [&] { gui->dockTop(nullptr); } },
      { "ImGuiInstance::dockBottom", "widget", [&] { gui->dockBottom(nullptr); } },
      { "ImGuiInstance::dockLeft", "widget", [&] { gui->dockLeft(nullptr); } },
      { "ImGuiInstance::dockRight", "widget", [&] { gui->dockRight(nullptr); } },
      { "ImGuiInstance::dockCenter", "widget", [&] { gui->dockCenter(nullptr); } },
      { "ImGuiInstance::setDockedWindowMinimumSize", "widget",
        [&] { gui->setDockedWindowMinimumSize(nullptr, { 1.0f, 1.0f }); } },
      { "Camera::processInput", "window", [&] { camera->processInput(nullptr, true, true); } },
      { "Camera::processScroll", "window", [&] { camera->processScroll(nullptr); } },
      { "Window::getFramebufferSize", "width", [&] { window->getFramebufferSize(nullptr, &size); } },
      { "Window::getFramebufferSize", "height", [&] { window->getFramebufferSize(&size, nullptr); } },
      { "EventSystem::on", "callback",
        [&] { static_cast<void>(window->on<vke::ScrollEvent>(std::function<void(const vke::ScrollEvent&)>{})); } }
    });
  }

  // The nulls with a documented meaning must be accepted
  [[nodiscard]] bool acceptsDocumentedNulls(vke::VulkanEngine& renderer)
  {
    try
    {
      renderer.getAssetManager()->release(std::shared_ptr<vke::Model>{});
      renderer.getAssetManager()->release(std::shared_ptr<vke::RiggedModel>{});
      renderer.getAssetManager()->release(std::shared_ptr<vke::RiggedObject>{});
      renderer.getRenderingManager()->getRenderer3D()->setCloudToRender(nullptr);
      renderer.getRenderingManager()->destroyView(nullptr);
    }
    catch (const std::exception& error)
    {
      std::cerr << "FAIL: a documented null threw: " << error.what() << std::endl;
      return false;
    }

    std::cout << "ok: a null model and rig to release, cloud to render and view to destroy are accepted" << std::endl;
    return true;
  }

  [[nodiscard]] bool checkNull(vke::VulkanEngine& renderer,
                               const Held& held)
  {
    bool ok = checkNullAssets(held, *renderer.getAssetManager());

    ok &= checkEmptyRig(*renderer.getAssetManager());
    ok &= checkNullSubmissions(renderer);
    ok &= checkNullWindowAndGui(renderer);
    ok &= acceptsDocumentedNulls(renderer);

    return ok;
  }

  // A file that cannot be loaded as what the call asks for, which the exception must name
  struct AssetCase {
    const char* function;
    const char* path;
    std::function<void(const char*)> load;
  };

  [[nodiscard]] bool checkAssets(vke::AssetManager& assets)
  {
    const auto texture = [&assets](const char* path) { static_cast<void>(assets.loadTexture(path)); };
    const auto model = [&assets](const char* path) { static_cast<void>(assets.loadModel(path)); };
    const auto font = [&assets](const char* path) {
      // Registered under its own path, so every case has a name of its own
      assets.registerFont(path, path);
      static_cast<void>(assets.getFont(path, 16));
    };

    // Its glyph atlas would be over any device's limit
    const auto hugeFont = [&assets](const char* path) {
      assets.registerFont(path, path);
      static_cast<void>(assets.getFont(path, 100000));
    };

    const std::initializer_list<AssetCase> cases {
      { "AssetManager::loadTexture", "assets/textures/missing.png", texture },
      { "AssetManager::loadTexture", "assets/fonts/Roboto-VariableFont_wdth,wght.ttf", texture },
      { "AssetManager::loadModel", "assets/models/missing.obj", model },
      { "AssetManager::loadModel", "assets/textures/container.png", model },
      { "AssetManager::getFont", "assets/fonts/missing.ttf", font },
      { "AssetManager::getFont", "assets/textures/container.png", font },
      { "AssetManager::getFont", "assets/fonts/Roboto-VariableFont_wdth,wght.ttf", hugeFont }
    };

    bool ok = true;

    for (const AssetCase& assetCase : cases)
    {
      ok &= throwsError<std::runtime_error>(
        std::string(assetCase.function) + " of " + assetCase.path, "std::runtime_error",
        [&assetCase] { assetCase.load(assetCase.path); }, assetCase.path);
    }

    return ok;
  }

  struct RefusedCase {
    // What the message must contain
    const char* mention;
    std::function<void()> call;
  };

  [[nodiscard]] bool throwsOnRefused(const std::initializer_list<RefusedCase> cases)
  {
    bool ok = true;

    for (const RefusedCase& refused : cases)
    {
      ok &= throwsError<std::invalid_argument>(refused.mention, "std::invalid_argument", refused.call, refused.mention);
    }

    return ok;
  }

  [[nodiscard]] bool checkLightCreation(vke::LightingManager& lighting)
  {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr glm::vec3 fine(1.0f);

    return throwsOnRefused({
      { "LightingManager::createPointLight: position",
        [&] { static_cast<void>(lighting.createPointLight({ nan, 0, 0 }, fine, 0.1f, 0.5f)); } },
      { "LightingManager::createSpotLight: ambient",
        [&] { static_cast<void>(lighting.createSpotLight(fine, fine, nan, 0.5f)); } },
      { "LightingManager::createDirectionalLight: diffuse",
        [&] { static_cast<void>(lighting.createDirectionalLight(fine, fine, 0.1f, nan)); } },
      { "LightingManager::createDirectionalLight: the direction",
        [&] { static_cast<void>(lighting.createDirectionalLight(glm::vec3(0.0f), fine, 0.1f, 0.5f)); } }
    });
  }

  [[nodiscard]] bool checkLightSetters(vke::SpotLight& spot,
                                       vke::DirectionalLight& sun)
  {
    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr glm::vec3 infinite(infinity, 0.0f, 0.0f);

    return throwsOnRefused({
      { "SpotLight::setDirection: the direction", [&] { spot.setDirection(glm::vec3(0.0f)); } },
      { "SpotLight::setDirection: the direction", [&] { spot.setDirection(infinite); } },
      { "SpotLight::setConeAngle: the cone angle", [&] { spot.setConeAngle(0.0f); } },
      { "SpotLight::setConeAngle: the cone angle", [&] { spot.setConeAngle(90.0f); } },
      { "DirectionalLight::setDirection: the direction", [&] { sun.setDirection(glm::vec3(0.0f)); } },
      { "Light::setPosition: position", [&] { spot.setPosition(infinite); } },
      { "Light::setColor: color", [&] { spot.setColor(infinite); } },
      { "Light::setAmbient: ambient", [&] { spot.setAmbient(infinity); } },
      { "Light::setDiffuse: diffuse", [&] { spot.setDiffuse(infinity); } },
      { "Light::setSpecular: specular", [&] { spot.setSpecular(infinity); } }
    });
  }

  // Every light call that must refuse a value does, names itself and leaves the light as it was
  [[nodiscard]] bool checkLights(vke::VulkanEngine& renderer)
  {
    const auto lighting = renderer.getLightingManager();
    const auto spot = std::dynamic_pointer_cast<vke::SpotLight>(
      lighting->createSpotLight({ 0, 5, 0 }, glm::vec3(1.0f), 0.1f, 0.5f));
    const auto sun = std::dynamic_pointer_cast<vke::DirectionalLight>(
      lighting->createDirectionalLight({ 0, -1, 0 }, glm::vec3(1.0f), 0.1f, 0.5f));

    // Short and vertical, which gave the shadow matrix a parallel up vector
    spot->setDirection({ 0.0f, -0.5f, 0.0f });
    spot->setConeAngle(30.0f);

    bool ok = checkLightCreation(*lighting);
    ok &= checkLightSetters(*spot, *sun);

    const bool kept = spot->getDirection() == glm::vec3(0, -1, 0) && spot->getConeAngle() == 30.0f &&
                      spot->getPosition() == glm::vec3(0, 5, 0) && spot->getColor() == glm::vec3(1.0f) &&
                      spot->getAmbient() == 0.1f && spot->getDiffuse() == 0.5f && spot->getSpecular() == 1.0f &&
                      sun->getDirection() == glm::vec3(0, -1, 0);

    (kept ? std::cout : std::cerr) << (kept ? "ok" : "FAIL") << ": the lights keep their values, directions normalized"
                                   << std::endl;

    return ok && kept;
  }

  void runScene(vke::VulkanEngine& renderer,
                const Options& options,
                const Held& held)
  {
    // Positions only, and two cubes in one file: both load, with the viking room's texture
    const auto assets = renderer.getAssetManager();
    const auto tetrahedron = assets->loadRenderObject(
      held.texture, held.specular, assets->loadModel("assets/models/tetrahedron_nouv.obj", { 0, 0, 0 }));
    tetrahedron->setPosition({ -3.0f, -1.0f, 5.0f });

    const auto cubes = assets->loadRenderObject(
      held.texture, held.specular, assets->loadModel("assets/models/two_cubes.obj", { 0, 0, 0 }));
    cubes->setPosition({ 3.0f, 0.0f, 5.0f });

    const auto gui = renderer.getImGuiInstance();
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (uint64_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      displayGui(gui, { held.light }, { held.object, tetrahedron, cubes }, renderer.getRenderingManager(),
                 renderer.getGpuCapabilities());

      renderer.getLightingManager()->renderLight(held.light);

      r3d->renderObject(held.object, vke::PipelineType::object);
      r3d->renderObject(tetrahedron, vke::PipelineType::object);
      r3d->renderObject(cubes, vke::PipelineType::object);

      renderer.render();
    }
  }

  [[nodiscard]] bool runGeometryChecks(vke::VulkanEngine& renderer,
                                       const Options& options)
  {
    return (!options.checkGeometry || checkGeometry(renderer)) &&
           (!options.checkShortGeometry || checkShortGeometry(renderer));
  }

  [[nodiscard]] bool runTextureChecks(vke::VulkanEngine& renderer,
                                      const Options& options)
  {
    return (!options.checkMips || checkMips(renderer)) &&
           (!options.checkResidency || checkResidency(renderer)) &&
           (!options.checkShortResidency || checkShortResidency(renderer)) &&
           (!options.checkCompression || checkCompression(renderer));
  }

  // Those of refused calls come before the first render(), so that what a refused submission leaves would land in it
  [[nodiscard]] bool runChecks(vke::VulkanEngine& renderer,
                               const Options& options,
                               const Held& held)
  {
    const bool nullsRefused = !options.checkNull || checkNull(renderer, held);
    const bool assetsRefused = !options.checkAssets || checkAssets(*renderer.getAssetManager());
    const bool lightsRefused = !options.checkLights || checkLights(renderer);
    const bool filesMatch = !options.checkModelFiles || checkModelFiles(renderer);
    const bool allocationsShared = !options.checkAllocations || checkAllocations(renderer);
    const bool releasedKept = !options.checkRelease || checkRelease(renderer);

    return nullsRefused && lightsRefused && assetsRefused && filesMatch && allocationsShared &&
           releasedKept && runTextureChecks(renderer, options) && runGeometryChecks(renderer, options);
  }

  [[nodiscard]] vke::EngineConfig makeConfig(const Options& options)
  {
    vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Object Loading",
        .closeOnEscape = true
      },
      .camera {
        .speed = 0.5f
      }
    };

    if (options.checkShortResidency || options.checkShortGeometry)
    {
      engineConfig.memory.deviceBudgetBytes = s_hopelessBudgetBytes;
    }

    if (options.checksMemory())
    {
      // Thousands of frames, which a window that does not show may be given a few of a second with vsync
      engineConfig.rendering.presentMode = vke::PresentMode::mailbox;
    }

    if (options.checkCompression)
    {
      engineConfig.assets.textureCompression = vke::TextureCompression::fast;
    }

    return testConfig(engineConfig);
  }

  // Runs the engine in its own scope. With --hold-subsystems the application's references outlive it, which the
  // engine must survive: it destroys the device whatever is still held. Returns false when a check failed.
  [[nodiscard]] bool runEngine(const Options& options,
                               Held& held)
  {
    vke::VulkanEngine renderer(makeConfig(options));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera() }));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    createScene(renderer, held);

    const bool checksPassed = runChecks(renderer, options, held);

    runScene(renderer, options, held);

    if (options.checkMips)
    {
      held.changing = beginMipChanges(renderer);
    }

    if (options.holdSubsystems)
    {
      holdSubsystems(renderer, held);
    }
    else
    {
      held = {};
    }

    return checksPassed;
  }

  // Drops what outlived the engine, calling it first with checkInert
  [[nodiscard]] bool dropHeld(const Options& options,
                              Held& held)
  {
    std::cout << "engine destroyed; holding " << (held.assets ? "its subsystems" : "nothing") << std::endl;

    const bool ok = !options.checkInert || checkInert(held);

    held = {};

    std::cout << "held resources dropped" << std::endl;

    return ok;
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  Options options;

  if (!parseOptions(argc, argv, options))
  {
    std::cerr << "Usage: objectLoading [--frames N] [--hold-subsystems | --check-inert] [--check-null] [--check-lights]"
              << " [--check-assets] [--check-model-files] [--check-allocations] [--check-release]"
              << " [--check-mips | --check-compression]"
              << " [--check-residency | --check-short-residency] [--check-geometry | --check-short-geometry]"
              << std::endl;
    return EXIT_FAILURE;
  }

  if (!allowsCompression(options))
  {
    return EXIT_FAILURE;
  }

#ifdef _MSC_VER
  if (options.unattended())
  {
    // A failed assertion or an abort must end the run, not wait on a dialog
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  }
#endif

  try
  {
    Held held;

    const bool checksPassed = runEngine(options, held);

    const bool heldHarmless = !options.holdSubsystems || dropHeld(options, held);

    return checksPassed && heldHarmless ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
}
