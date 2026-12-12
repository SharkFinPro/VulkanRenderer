#include "../common/gui.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Mesh.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/assets/particleSystems/SmokeSystem.h>
#include <source/components/assets/textures/Texture2D.h>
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
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {

  struct Options {
    // Keeps what the engine hands out alive past the engine, then drops it, as an application can
    bool holdSubsystems = false;
    // With holdSubsystems: also calls the held subsystems after the engine is gone and expects std::logic_error
    bool checkInert = false;
    // 0 runs until the window closes; holdSubsystems without it runs a few frames
    uint64_t frames = 0;
  };

  [[nodiscard]] bool parseOptions(const int argc,
                                  char** argv,
                                  Options& options)
  {
    for (int i = 1; i < argc; ++i)
    {
      if (std::strcmp(argv[i], "--hold-subsystems") == 0)
      {
        options.holdSubsystems = true;
      }
      else if (std::strcmp(argv[i], "--check-inert") == 0)
      {
        options.holdSubsystems = true;
        options.checkInert = true;
      }
      else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
      {
        options.frames = std::stoull(argv[++i]);
      }
      else
      {
        return false;
      }
    }

    if (options.holdSubsystems && options.frames == 0)
    {
      options.frames = 60;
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

  template <typename Call>
  [[nodiscard]] bool throwsLogicError(const char* what,
                                      Call&& call)
  {
    try
    {
      call();
    }
    catch (const std::logic_error& error)
    {
      std::cout << "ok: " << what << " throws: " << error.what() << std::endl;
      return true;
    }
    catch (...)
    {
      std::cerr << "FAIL: " << what << " threw something other than std::logic_error" << std::endl;
      return false;
    }

    std::cerr << "FAIL: " << what << " did not throw" << std::endl;
    return false;
  }

  // The engine is gone: what needs the GPU must throw, and what only reads CPU state or releases must be harmless
  [[nodiscard]] bool checkInert(const Held& held)
  {
    bool ok = true;

    ok &= throwsLogicError("AssetManager::loadTexture", [&held] {
      static_cast<void>(held.assets->loadTexture("assets/textures/viking_room.png"));
    });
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

  // Runs the engine in its own scope. With --hold-subsystems the application's references outlive it, which the
  // engine must survive: it destroys the device whatever is still held.
  void runEngine(const Options& options,
                 Held& held)
  {
    const vke::EngineConfig engineConfig {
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

    vke::VulkanEngine renderer(engineConfig);

    const auto sceneView = renderer.getRenderingManager()->createView({ .name = "Scene View", .camera = renderer.getCamera() });

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    createScene(renderer, held);

    runScene(renderer, options, held);

    if (options.holdSubsystems)
    {
      holdSubsystems(renderer, held);
    }
    else
    {
      held = {};
    }
  }

} // namespace

int main(const int argc,
         char** argv)
{
  Options options;

  if (!parseOptions(argc, argv, options))
  {
    std::cerr << "Usage: objectLoading [--frames N] [--hold-subsystems | --check-inert]" << std::endl;
    return EXIT_FAILURE;
  }

#ifdef _MSC_VER
  if (options.holdSubsystems)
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

    runEngine(options, held);

    if (options.holdSubsystems)
    {
      std::cout << "engine destroyed; holding " << (held.assets ? "its subsystems" : "nothing") << std::endl;

      const bool ok = !options.checkInert || checkInert(held);

      held = {};

      std::cout << "held resources dropped" << std::endl;

      return ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
