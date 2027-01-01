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

void createLights(const vke::VulkanEngine& renderer,
                  std::vector<std::shared_ptr<vke::Light>>& lights);

void renderScene(vke::VulkanEngine& renderer,
                 const std::shared_ptr<vke::ImGuiInstance>& gui,
                 const std::shared_ptr<vke::RenderObject>& object,
                 const std::vector<std::shared_ptr<vke::Light>>& lights,
                 bool& useMagicLens,
                 vke::MagnifyWhirlMosaicParameters& parameters);

int main(int argc, char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Magic Lens",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 0.0f, -15.0f }
      }
    };

    vke::VulkanEngine renderer(testConfig(engineConfig));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera(), .postProcess = parsePostProcessArgs(argc, argv) }));

    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/container.png");
    const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
    const auto model = renderer.getAssetManager()->loadModel("assets/models/curtain.glb");

    const auto object = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);

    std::vector<std::shared_ptr<vke::Light>> lights;
    createLights(renderer, lights);

    bool useMagicLens = true;
    vke::MagnifyWhirlMosaicParameters parameters;

    while (renderer.isActive())
    {
      renderScene(renderer, gui, object, lights, useMagicLens, parameters);
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

void createLights(const vke::VulkanEngine& renderer, std::vector<std::shared_ptr<vke::Light>>& lights)
{
  lights.push_back(renderer.getLightingManager()->createPointLight({0, -3.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.011f, 0.4f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, 5.0f}, {1.0f, 1.0f, 0}, 0.005f, 0.35f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, -5.0f}, {0.6f, 0.6f, 1.0f}, 0, 0.36f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, -5.0f}, {0, 1.0f, 0}, 0.005f, 0.38f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, 5.0f}, {1.0f, 0.6f, 1.0f}, 0, 0.35f, 1.0f));
}

void renderScene(vke::VulkanEngine& renderer,
                 const std::shared_ptr<vke::ImGuiInstance>& gui,
                 const std::shared_ptr<vke::RenderObject>& object,
                 const std::vector<std::shared_ptr<vke::Light>>& lights,
                 bool& useMagicLens,
                 vke::MagnifyWhirlMosaicParameters& parameters)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();

  displayGui(gui, lights, { object }, renderer.getRenderingManager(), renderer.getGpuCapabilities());

  ImGui::Begin("Rendering");
  ImGui::Checkbox("Use Magic Lens", &useMagicLens);
  ImGui::End();


  // Render Objects
  if (useMagicLens)
  {
    displayRasterParametersGui(renderer.getRenderingManager(), parameters);
    r3d->renderObject(object, vke::PipelineType::magnifyWhirlMosaic, nullptr, {}, parameters);
  }
  else
  {
    r3d->renderObject(object, vke::PipelineType::object);
  }

  for (const auto& light : lights)
  {
    renderer.getLightingManager()->renderLight(light);
  }

  // Render Frame
  renderer.render();
}