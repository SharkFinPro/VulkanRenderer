#include "../common/gui.h"
#include "../common/pipelineGui.h"
#include "../common/testConfig.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <iostream>

void populateLights(const vke::VulkanEngine& renderer,
                    std::vector<std::shared_ptr<vke::Light>>& lights);

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Crosses",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 0.0f, -15.0f }
      }
    };

    vke::VulkanEngine renderer(testConfig(engineConfig));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera() }));

    const auto gui = renderer.getImGuiInstance();
    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
    const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
    const auto model = renderer.getAssetManager()->loadModel("assets/models/cow.obj");

    const auto object = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
    object->setPosition({ 0, 0, 0 });

    std::vector<std::shared_ptr<vke::Light>> lights;
    populateLights(renderer, lights);

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    vke::CrossesParameters parameters;

    while (renderer.isActive())
    {
      // Render GUI
      displayGui(gui, lights, { object }, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      displayRasterParametersGui(renderer.getRenderingManager(), parameters);

      // Render Objects
      r3d->renderObject(object, vke::PipelineType::crosses, nullptr, {}, parameters);

      for (const auto& light : lights)
      {
        renderer.getLightingManager()->renderLight(light);
      }

      // Render Frame
      renderer.render();
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

void populateLights(const vke::VulkanEngine& renderer,
                    std::vector<std::shared_ptr<vke::Light>>& lights)
{
  lights.push_back(renderer.getLightingManager()->createPointLight({0, 15.0f, 0}, {1.0f, 1.0f, 1.0f}, 0.004f, 0.23f, 0.85f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.33f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, -5.0f}, {0.64f, 0.68f, 1.0f}, 0, 0.235f, 0.8f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.32f, 0.95f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, 5.0f}, {1.0f, 0.62f, 1.0f}, 0, 0.55f, 1.0f));
}