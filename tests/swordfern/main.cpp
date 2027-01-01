#include "../common/gui.h"
#include "../common/testConfig.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  struct Options {
    bool raster = false;
    bool mirror = false;
    bool mirrors = false;
    float lightRange = 0.0f;
  };

  // Returns false unless the whole text is a number
  bool parseNumber(const std::string& text,
                   float& value)
  {
    try
    {
      size_t used = 0;
      value = std::stof(text, &used);

      return used == text.size();
    }
    catch (const std::logic_error&)
    {
      return false;
    }
  }

  // --raster starts with ray tracing off (the GUI checkbox switches it either way); --mirror stands a mirror behind the
  // ferns, so the traced image shows them reflected; --mirrors stands two facing mirrors around them, so rays bounce
  // between them up to the recursion limit; --light-range R gives every light a range. Returns false on an argument it
  // doesn't know.
  bool parseArguments(const int argc,
                      char** argv,
                      Options& options)
  {
    for (int i = 1; i < argc; i++)
    {
      const std::string argument = argv[i];

      if (argument == "--raster")
      {
        options.raster = true;
      }
      else if (argument == "--mirror")
      {
        options.mirror = true;
      }
      else if (argument == "--mirrors")
      {
        options.mirrors = true;
      }
      else if (argument == "--light-range")
      {
        if (++i == argc || !parseNumber(argv[i], options.lightRange))
        {
          std::cerr << "--light-range needs a number\n";
          return false;
        }
      }
      else
      {
        std::cerr << "Unknown argument: " << argument << '\n';
        return false;
      }
    }

    return true;
  }

  std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer,
                                                                const bool mirror,
                                                                const bool mirrors)
  {
    const auto assetManager = renderer.getAssetManager();
    const auto texture = assetManager->loadTexture("assets/textures/white.png");
    const auto specularMap = assetManager->loadTexture("assets/textures/blank_specular.png");
    const auto model = assetManager->loadModel("assets/models/square.glb");

    std::vector<std::shared_ptr<vke::RenderObject>> objects;

    const auto ground = assetManager->loadRenderObject(texture, specularMap, model);
    ground->setPosition({ 0, -5, 0 });
    objects.push_back(ground);

    if (mirror)
    {
      const auto wall = assetManager->loadRenderObject(texture, specularMap, model);
      wall->setPosition({ 0, -1, 9 });
      wall->setOrientationEuler({ -90, 0, 0 });
      wall->setReflectivity(0.9f);
      objects.push_back(wall);
    }

    // --mirror already stands the front one
    if (mirrors && !mirror)
    {
      const auto front = assetManager->loadRenderObject(texture, specularMap, model);
      front->setPosition({ 0, -1, 9 });
      front->setOrientationEuler({ -90, 0, 0 });
      front->setReflectivity(0.9f);
      objects.push_back(front);
    }

    if (mirrors)
    {
      const auto back = assetManager->loadRenderObject(texture, specularMap, model);
      back->setPosition({ 0, -1, -9 });
      back->setOrientationEuler({ 90, 0, 0 });
      back->setReflectivity(0.9f);
      objects.push_back(back);
    }

    return objects;
  }

  std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer)
  {
    const auto lightingManager = renderer.getLightingManager();

    return {
      lightingManager->createPointLight({ 0, -3.5f, 0 }, { 1.0f, 1.0f, 1.0f }, 0.003f, 0.43f, 1.1f),
      lightingManager->createPointLight({ 5.0f, -3.5f, 5.0f }, { 1.0f, 1.0f, 0 }, 0, 0.16f, 0.7f),
      lightingManager->createPointLight({ -5.0f, -3.5f, -5.0f }, { 0.55f, 0.6f, 1.0f }, 0, 0.42f, 1.05f),
      lightingManager->createPointLight({ 5.0f, -3.5f, -5.0f }, { 0, 1.0f, 0 }, 0, 0.55f, 1.25f),
      lightingManager->createPointLight({ -5.0f, -3.5f, 5.0f }, { 1.0f, 0.55f, 1.0f }, 0, 0.17f, 0.74f)
    };
  }

  std::vector<vke::Swordfern> createSwordferns()
  {
    std::vector<vke::Swordfern> swordferns(2);

    swordferns[0].position = { -3, -4, 4 };
    swordferns[1].position = { 3, -4, 4 };

    return swordferns;
  }

  void renderScene(vke::VulkanEngine& renderer,
                   const std::shared_ptr<vke::ImGuiInstance>& gui,
                   const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                   const std::vector<std::shared_ptr<vke::Light>>& lights,
                   std::vector<vke::Swordfern>& swordferns)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    displayGui(gui, lights, objects, renderer.getRenderingManager(), renderer.getGpuCapabilities());

    for (const auto& object : objects)
    {
      r3d->renderObject(object, vke::PipelineType::object);
    }

    for (const auto& light : lights)
    {
      renderer.getLightingManager()->renderLight(light);
    }

    displaySwordfernGuis(swordferns);

    for (const auto& swordfern : swordferns)
    {
      r3d->renderSwordfern(swordfern);
    }

    renderer.render();
  }

}

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    Options options;
    if (!parseArguments(argc, argv, options))
    {
      return EXIT_FAILURE;
    }

    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Swordfern",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 0.0f, -5.0f }
      },
      .rendering {
        .rayTracingEnabled = !options.raster
      }
    };

    vke::VulkanEngine renderer(testConfig(engineConfig));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera() }));

    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto objects = createObjects(renderer, options.mirror, options.mirrors);
    const auto lights = createLights(renderer);

    for (const auto& light : lights)
    {
      light->setRange(options.lightRange);
    }

    std::vector<vke::Swordfern> swordferns = createSwordferns();

    while (renderer.isActive())
    {
      renderScene(renderer, gui, objects, lights, swordferns);
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
