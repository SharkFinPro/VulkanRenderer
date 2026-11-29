#include "../common/gui.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <iostream>
#include <string>
#include <vector>

namespace {

  void renderScene(vke::VulkanEngine& renderer,
                   const std::shared_ptr<vke::ImGuiInstance>& gui,
                   const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                   const std::vector<std::shared_ptr<vke::Light>>& lights,
                   std::vector<vke::Swordfern>& swordferns)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    displayGui(gui, lights, objects, renderer.getRenderingManager());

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

  std::vector<vke::Swordfern> createSwordferns()
  {
    std::vector<vke::Swordfern> swordferns(2);

    swordferns[0].position = { -3, -4, 4 };
    swordferns[1].position = { 3, -4, 4 };

    return swordferns;
  }

}

// --raster starts with ray tracing off (the GUI checkbox switches it either way); --mirror stands a mirror behind the
// ferns, so the traced image shows them reflected.
int main(const int argc,
         char** argv)
{
  try
  {
    bool raster = false;
    bool mirror = false;
    for (int i = 1; i < argc; i++)
    {
      const std::string argument = argv[i];

      if (argument == "--raster")
      {
        raster = true;
      }
      else if (argument == "--mirror")
      {
        mirror = true;
      }
      else
      {
        std::cerr << "Unknown argument: " << argument << '\n';
        return EXIT_FAILURE;
      }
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
        .rayTracingEnabled = !raster
      }
    };

    vke::VulkanEngine renderer(engineConfig);
    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
    const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
    const auto model = renderer.getAssetManager()->loadModel("assets/models/square.glb");

    std::vector<std::shared_ptr<vke::RenderObject>> objects;

    const auto ground = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
    ground->setPosition({ 0, -5, 0 });
    objects.push_back(ground);

    if (mirror)
    {
      const auto wall = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
      wall->setPosition({ 0, -1, 9 });
      wall->setOrientationEuler({ -90, 0, 0 });
      wall->setReflectivity(0.9f);
      objects.push_back(wall);
    }

    std::vector<std::shared_ptr<vke::Light>> lights;

    lights.push_back(renderer.getLightingManager()->createPointLight({0, -3.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.1f, 0.5f, 1.0f));

    lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.5f, 1.0f));

    lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, -5.0f}, {0.5f, 0.5f, 1.0f}, 0, 0.5f, 1.0f));

    lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.5f, 1.0f));

    lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, 5.0f}, {1.0f, 0.5f, 1.0f}, 0, 0.5f, 1.0f));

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
