#include "../common/gui.h"
#include "../common/pipelineGui.h"
#include "../common/testConfig.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <cmath>
#include <iostream>

void populateLights(const vke::VulkanEngine& renderer,
                    std::vector<std::shared_ptr<vke::Light>>& lights);

std::shared_ptr<vke::RenderObject> loadSnake(const vke::VulkanEngine& renderer);

// Shows the sliders, then steps the wiggle animation that overrides them, for the next frame
void animateWiggle(const std::shared_ptr<vke::RenderingManager>& renderingManager,
                   vke::SnakeParameters& parameters);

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
        .title = "Snake",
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

    const auto object = loadSnake(renderer);

    std::vector<std::shared_ptr<vke::Light>> lights;
    populateLights(renderer, lights);

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    vke::SnakeParameters parameters;

    while (renderer.isActive())
    {
      auto x = object->getPosition().x;
      x += 0.025f;
      object->setPosition({x, 0, 0});

      displayGui(gui, lights, { object }, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      // Render Objects
      r3d->renderObject(object, vke::PipelineType::snake, nullptr, {}, parameters);

      animateWiggle(renderer.getRenderingManager(), parameters);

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

std::shared_ptr<vke::RenderObject> loadSnake(const vke::VulkanEngine& renderer)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
  const auto model = renderer.getAssetManager()->loadModel("assets/models/snakeH.obj");

  auto object = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object->setPosition({ 0, 0, 0 });

  return object;
}

void animateWiggle(const std::shared_ptr<vke::RenderingManager>& renderingManager,
                   vke::SnakeParameters& parameters)
{
  // The ray tracer doesn't wiggle, so the animation waits for the raster pipeline
  if (renderingManager->isRayTracingEnabled())
  {
    return;
  }

  displayParametersGui(parameters);

  static float w = 0.0f;
  w += 0.025f;

  parameters.wiggle = std::sin(w);
}

void populateLights(const vke::VulkanEngine& renderer,
                    std::vector<std::shared_ptr<vke::Light>>& lights)
{
  lights.push_back(renderer.getLightingManager()->createPointLight({0, 15.0f, 0}, {1.0f, 1.0f, 1.0f}, 0.003f, 0.29f, 0.87f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.33f, 1.1f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, -5.0f}, {0.62f, 0.64f, 1.0f}, 0, 0.245f, 0.8f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.39f, 1.05f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, 5.0f}, {1.0f, 0.68f, 1.0f}, 0, 0.38f, 1.03f));
}