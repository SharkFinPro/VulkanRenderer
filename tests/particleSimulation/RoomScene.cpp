#include "../common/testConfig.h"
#include "RoomScene.h"
#include "Profile.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <memory>
#include <utility>
#include <vector>

namespace {

  const glm::vec3 ROOM { 0.0f, 0.0f, -8.0f };

  // Position and size of each wall, about the room's center: a 4 x 3 x 4 room with a window in the +z wall.
  // They meet without overlapping, so no two faces fight
  const std::array<std::pair<glm::vec3, glm::vec3>, 9> WALLS {{
    { { 0.0f, -1.5f, 0.0f }, { 4.1f, 0.1f, 4.1f } },
    { { 0.0f, 1.5f, 0.0f }, { 4.1f, 0.1f, 4.1f } },
    { { 0.0f, 0.0f, -2.0f }, { 4.1f, 2.9f, 0.1f } },
    { { -2.0f, 0.0f, 0.0f }, { 0.1f, 2.9f, 3.9f } },
    { { 2.0f, 0.0f, 0.0f }, { 0.1f, 2.9f, 3.9f } },
    { { -1.425f, 0.0f, 2.0f }, { 1.25f, 2.9f, 0.1f } },
    { { 1.425f, 0.0f, 2.0f }, { 1.25f, 2.9f, 0.1f } },
    { { 0.0f, 1.125f, 2.0f }, { 1.6f, 0.65f, 0.1f } },
    { { 0.0f, -1.025f, 2.0f }, { 1.6f, 0.85f, 0.1f } }
  }};

  std::vector<std::shared_ptr<vke::RenderObject>> createRoom(vke::AssetManager& assets)
  {
    const auto texture = assets.loadTexture("assets/textures/container.png");
    const auto specularMap = assets.loadTexture("assets/textures/blank_specular.png");
    const auto cube = assets.loadModel("assets/models/cube.obj");
    std::vector<std::shared_ptr<vke::RenderObject>> walls;

    for (const auto& [offset, size] : WALLS)
    {
      walls.push_back(assets.loadRenderObject(texture, specularMap, cube));
      walls.back()->setPosition(ROOM + offset);
      walls.back()->setScale(size);
    }

    return walls;
  }

  std::shared_ptr<vke::ParticleSystem> createSnow(vke::AssetManager& assets,
                                                  const bool volumes)
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = 20000;
    description.prewarm = true;
    description.rate = 2500.0f;
    description.shape.type = vke::ParticleEmitterShape::box;
    description.shape.boxSize = { 12.0f, 0.1f, 12.0f };
    description.lifetime = { 6.0f, 6.0f };
    description.speed = { 0.0f, 0.0f };
    description.size = { 0.03f, 0.05f };
    description.gravityMultiplier = 0.04f;
    description.noiseStrength = 0.4f;

    const auto snow = assets.createParticleSystem(description, 61);

    // Out to the walls' faces and half a flake past them
    const std::array room { vke::ParticleExclusionVolume { .transform = glm::translate(glm::mat4(1.0f), ROOM),
                                                           .size = { 4.15f, 3.15f, 4.15f } } };

    if (volumes)
    {
      snow->setExclusionVolumes(room);
    }

    return snow;
  }

} // namespace

void runRoomScene(const bool raster,
                  const bool inside,
                  const bool volumes)
{
  vke::EngineConfig config = createParticleEngineConfig(raster);
  config.imGui.useDockspace = false;

  vke::VulkanEngine renderer(testConfig(config));
  const auto view = renderer.getRenderingManager()->createView(testView({
    .name = "Room",
    .presentation = vke::ViewPresentation::mainWindow
  }));

  const glm::vec3 eye = inside ? ROOM + glm::vec3(0.0f, 0.0f, -1.5f) : glm::vec3(3.0f, 1.0f, 0.0f);
  const glm::vec3 target = inside ? ROOM + glm::vec3(0.0f, 0.0f, 2.0f) : ROOM;
  view->setCameraParameters(eye, glm::lookAt(eye, target, { 0.0f, 1.0f, 0.0f }));

  ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

  const auto walls = createRoom(*renderer.getAssetManager());
  const auto snow = createSnow(*renderer.getAssetManager(), volumes);
  const auto light = renderer.getLightingManager()->createDirectionalLight({ -0.3f, -0.8f, -0.5f }, glm::vec3(1.0f),
                                                                           0.146f, 0.545f, 0.0f);
  const auto renderer3D = renderer.getRenderingManager()->getRenderer3D();
  renderer3D->disableGrid();

  while (renderer.isActive())
  {
    for (const auto& wall : walls)
    {
      renderer3D->renderObject(wall, vke::PipelineType::object);
    }

    snow->advance(1.0f / 60.0f);
    renderer3D->renderParticleSystem(snow, glm::translate(glm::mat4(1.0f), ROOM + glm::vec3(0.0f, 4.5f, 0.0f)));
    renderer.getLightingManager()->renderLight(light);
    renderer.render();
  }
}
