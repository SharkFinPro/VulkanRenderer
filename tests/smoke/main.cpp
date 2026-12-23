#include "../common/gui.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/particleSystems/SmokeSystem.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

// --offset D: how far along x the whole scene stands, so runs far from and at the origin can be compared
float parseOffset(int argc,
                  char* argv[]);

std::shared_ptr<vke::RenderObject> createFloor(const vke::VulkanEngine& renderer,
                                               float offset);

void createLights(const vke::VulkanEngine& renderer,
                  std::vector<std::shared_ptr<vke::Light>>& lights,
                  float offset);

std::vector<std::shared_ptr<vke::SmokeSystem>> createSmokeSystems(const vke::VulkanEngine& renderer,
                                                                  float offset);

void displaySmokeSystemsGui(const std::vector<std::shared_ptr<vke::SmokeSystem>>& smokeSystems);

void displaySmokeSystemGui(const std::shared_ptr<vke::SmokeSystem>& smokeSystem,
                           uint32_t id);

int main(const int argc,
         char* argv[])
{
  try
  {
    const float offset = parseOffset(argc, argv);

    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Smoke",
        .closeOnEscape = true
      },
      .camera {
        .position = { offset, 5.0f, -15.0f }
      }
    };

    vke::VulkanEngine renderer(engineConfig);

    const auto sceneView = renderer.getRenderingManager()->createView({ .name = "Scene View", .camera = renderer.getCamera() });

    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto object = createFloor(renderer, offset);

    std::vector<std::shared_ptr<vke::Light>> lights;
    createLights(renderer, lights, offset);

    const auto smokeSystems = createSmokeSystems(renderer, offset);

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    while (renderer.isActive())
    {
      displayGui(gui, lights, { object }, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      displaySmokeSystemsGui(smokeSystems);

      r3d->renderObject(object, vke::PipelineType::object);

      for (const auto& system : smokeSystems)
      {
        r3d->renderSmokeSystem(system);
      }

      for (const auto& light : lights)
      {
        renderer.getLightingManager()->renderLight(light);
      }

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

float parseOffset(const int argc,
                  char* argv[])
{
  if (argc == 1)
  {
    return 0.0f;
  }

  const auto malformed = [] {
    return std::invalid_argument("usage: smoke [--offset D], D a finite number");
  };

  if (argc != 3 || std::string_view(argv[1]) != "--offset")
  {
    throw malformed();
  }

  const std::string text = argv[2];
  size_t used = 0;
  float offset = 0.0f;

  try
  {
    offset = std::stof(text, &used);
  }
  catch (const std::logic_error&)
  {
    throw malformed();
  }

  if (used != text.size() || !std::isfinite(offset))
  {
    throw malformed();
  }

  return offset;
}

std::shared_ptr<vke::RenderObject> createFloor(const vke::VulkanEngine& renderer,
                                               const float offset)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
  const auto model = renderer.getAssetManager()->loadModel("assets/models/square.glb");

  const auto object = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object->setPosition({ offset, 0, 0 });

  return object;
}

void createLights(const vke::VulkanEngine& renderer,
                  std::vector<std::shared_ptr<vke::Light>>& lights,
                  const float offset)
{
  lights.push_back(renderer.getLightingManager()->createPointLight({offset, 1.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.1f, 0.5f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({offset + 5.0f, 1.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.5f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({offset - 5.0f, 1.5f, -5.0f}, {0.5f, 0.5f, 1.0f}, 0, 0.5f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({offset + 5.0f, 1.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.5f, 1.0f));

  lights.push_back(renderer.getLightingManager()->createPointLight({offset - 5.0f, 1.5f, 5.0f}, {1.0f, 0.5f, 1.0f}, 0, 0.5f, 1.0f));
}

std::vector<std::shared_ptr<vke::SmokeSystem>> createSmokeSystems(const vke::VulkanEngine& renderer,
                                                                  const float offset)
{
  std::vector<std::shared_ptr<vke::SmokeSystem>> systems;

  constexpr uint32_t numParticles = 2'500'000;

  systems.push_back(renderer.getAssetManager()->createSmokeSystem({offset, 0.95f, 0}, numParticles));
  systems.push_back(renderer.getAssetManager()->createSmokeSystem({offset - 5, 0.95f, -5}, numParticles * 2));
  systems.push_back(renderer.getAssetManager()->createSmokeSystem({offset - 5, 0.95f, 5}, numParticles / 2));
  systems.push_back(renderer.getAssetManager()->createSmokeSystem({offset + 5, .95f, 5}, numParticles * 2));
  systems.push_back(renderer.getAssetManager()->createSmokeSystem({offset + 5, 0.95f, -5}, numParticles / 2));

  return systems;
}

void displaySmokeSystemsGui(const std::vector<std::shared_ptr<vke::SmokeSystem>>& smokeSystems)
{
  ImGui::Begin("Smoke Systems");
  for (uint32_t i = 0; i < smokeSystems.size(); ++i)
  {
    displaySmokeSystemGui(smokeSystems[i], i + 1);
  }
  ImGui::End();
}

void displaySmokeSystemGui(const std::shared_ptr<vke::SmokeSystem>& smokeSystem,
                           const uint32_t id)
{
  ImGui::PushID(id);

  if (ImGui::CollapsingHeader(("Smoke System " + std::to_string(id)).c_str()))
  {
    auto position = smokeSystem->getPosition();
    auto speed = smokeSystem->getSpeed();
    auto spreadFactor = smokeSystem->getSpreadFactor();
    auto maxSpreadDistance = smokeSystem->getMaxSpreadDistance();
    auto windStrength = smokeSystem->getWindStrength();

    ImGui::SliderFloat3("Position", &position[0], -20, 20);

    ImGui::SliderFloat("Speed", &speed, 0.001f, 10.0f);

    ImGui::SliderFloat("Spread Factor", &spreadFactor, 0.0f, 3.0f);

    ImGui::SliderFloat("Max Spread Distance", &maxSpreadDistance, 0.0f, 20.0f);

    ImGui::SliderFloat("Wind Strength", &windStrength, 0.0f, 3.0f);

    smokeSystem->setPosition(position);
    smokeSystem->setSpeed(speed);
    smokeSystem->setSpreadFactor(spreadFactor);
    smokeSystem->setMaxSpreadDistance(maxSpreadDistance);
    smokeSystem->setWindStrength(windStrength);
  }

  ImGui::PopID();
}
