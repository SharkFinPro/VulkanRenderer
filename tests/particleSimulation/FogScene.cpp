#include "../common/testConfig.h"
#include "FogScene.h"
#include "Profile.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>

namespace {

  constexpr float DEPTH = -4.0f;

  struct Probe {
    std::shared_ptr<vke::ParticleSystem> system;
    glm::vec3 position;
  };

  // One large, still particle with a solid core
  std::shared_ptr<vke::ParticleSystem> createProbe(vke::AssetManager& assets,
                                                   const vke::ParticleBlend blend,
                                                   const glm::vec4& color)
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = 1;
    description.looping = false;
    description.rate = 0.0f;
    description.bursts = { { 0.0f, 1 } };
    description.lifetime = { 1000.0f, 1000.0f };
    description.speed = { 0.0f, 0.0f };
    description.size = { 0.7f, 0.7f };
    description.colorOverLife = { { 0.0f, color } };
    description.blend = blend;

    return assets.createParticleSystem(description, 1);
  }

  std::array<Probe, 4> createProbes(vke::AssetManager& assets)
  {
    const glm::vec4 alpha(0.9f, 0.5f, 0.1f, 1.0f);
    const glm::vec4 additive(0.1f, 0.25f, 0.4f, 1.0f);

    return {{
      { createProbe(assets, vke::ParticleBlend::alpha, alpha), { -1.0f, 0.7f, DEPTH } },
      { createProbe(assets, vke::ParticleBlend::alpha, alpha), { 1.0f, 0.7f, DEPTH } },
      { createProbe(assets, vke::ParticleBlend::additive, additive), { -1.0f, -0.7f, DEPTH } },
      { createProbe(assets, vke::ParticleBlend::additive, additive), { 1.0f, -0.7f, DEPTH } }
    }};
  }

  // Unlit, so black, and writing the depth the fog reads
  std::shared_ptr<vke::RenderObject> createWall(vke::AssetManager& assets)
  {
    const auto texture = assets.loadTexture("assets/textures/white.png");
    const auto specularMap = assets.loadTexture("assets/textures/blank_specular.png");
    const auto wall = assets.loadRenderObject(texture, specularMap, assets.loadModel("assets/models/cube.obj"));
    wall->setPosition({ -20.0f, 0.0f, -20.0f });
    wall->setScale({ 40.0f, 40.0f, 1.0f });

    return wall;
  }

  std::shared_ptr<vke::View> createFogView(vke::RenderingManager& renderingManager)
  {
    const auto view = renderingManager.createView(testView({
      .name = "Fog",
      .presentation = vke::ViewPresentation::mainWindow
    }));

    const glm::vec3 eye(0.0f);
    view->setCameraParameters(eye, glm::lookAt(eye, { 0.0f, 0.0f, -1.0f }, { 0.0f, 1.0f, 0.0f }));

    vke::PostProcessSettings settings;
    settings.fog.enabled = true;
    settings.fog.density = 0.1f;
    settings.fog.heightFalloff = 0.0f;
    settings.fog.ambientIntensity = 1.0f;
    settings.dither = testDithers();
    view->setPostProcessSettings(settings);

    return view;
  }

} // namespace

void runFogScene(const bool raster)
{
  vke::EngineConfig config = createParticleEngineConfig(raster);
  config.imGui.useDockspace = false;

  vke::VulkanEngine renderer(testConfig(config));
  const auto view = createFogView(*renderer.getRenderingManager());

  ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

  const auto wall = createWall(*renderer.getAssetManager());
  const auto probes = createProbes(*renderer.getAssetManager());
  const auto renderer3D = renderer.getRenderingManager()->getRenderer3D();
  renderer3D->disableGrid();

  std::cout << "As fractions of the window, the particle cores are at x 0.27 (wall) and 0.73 (sky), y 0.29 (alpha) and "
               "0.71 (additive), and the line is at y 0.5" << std::endl;

  for (uint32_t frame = 0; renderer.isActive(); ++frame)
  {
    renderer3D->renderObject(wall, vke::PipelineType::object);
    renderer3D->renderLine({ -1.8f, 0.0f, DEPTH }, { 1.8f, 0.0f, DEPTH }, { 0.2f, 0.8f, 0.3f, 1.0f }, 12.0f);

    for (const Probe& probe : probes)
    {
      // The first step bursts; the particle never moves after it
      probe.system->advance(frame == 0 ? 1.0f / 60.0f : 0.0f);
      renderer3D->renderParticleSystem(probe.system, glm::translate(glm::mat4(1.0f), probe.position));
    }

    renderer.render();
  }
}
