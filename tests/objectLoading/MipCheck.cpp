#include "MipCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/assets/volume/VolumeSource.h>
#include <source/components/assets/volume/VolumeSurface.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

  constexpr const char* s_path = "assets/textures/viking_room.png";
  constexpr uint32_t s_maxChangeFrames = 3000;
  constexpr uint32_t s_settleFrames = 8;

  bool require(const bool condition,
               const char* what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok" : "FAIL") << ": " << what << std::endl;

    return condition;
  }

  // Solid below y = 4
  class Slab final : public vke::VolumeSource {
  public:
    void fill(const vke::VolumeRegion& region,
              uint32_t,
              const std::span<float> distance,
              const std::span<uint8_t> material) const override
    {
      size_t index = 0;

      for (int z = region.min.z; z < region.max.z; ++z)
      {
        for (int y = region.min.y; y < region.max.y; ++y)
        {
          for (int x = region.min.x; x < region.max.x; ++x)
          {
            distance[index] = static_cast<float>(y) - 3.5f;
            material[index] = 0;
            ++index;
          }
        }
      }
    }

    [[nodiscard]] vke::VolumeRegion bounds() const override
    {
      return { .min = glm::ivec3(0), .max = glm::ivec3(9) };
    }
  };

  struct Scene {
    std::shared_ptr<vke::Texture2D> texture;
    std::shared_ptr<vke::Texture2D> specular;
    std::shared_ptr<vke::RenderObject> object;
    std::shared_ptr<vke::ParticleSystem> particles;
    std::shared_ptr<vke::VolumeSurface> surface;
    // Drawn when set. As old as an application may keep it.
    ImTextureID image {};
  };

  void renderFrame(vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    ImGui::Begin("Mips");

    if (scene.image)
    {
      ImGui::Image(scene.image, ImVec2(128, 128));
      ImGui::Image(scene.texture->getImGuiTexture(), ImVec2(128, 128));
    }

    ImGui::End();

    r3d->renderObject(scene.object, vke::PipelineType::object);
    r3d->renderVolumeSurface(scene.surface, glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, -3.0f, 6.0f)));

    scene.particles->advance(1.0f / 60.0f);
    r3d->renderParticleSystem(scene.particles, glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, 0.0f, 5.0f)));

    renderer.render();
  }

  void renderFrames(vke::VulkanEngine& renderer,
                    const Scene& scene,
                    const uint32_t count)
  {
    for (uint32_t i = 0; i < count && renderer.isActive(); ++i)
    {
      renderFrame(renderer, scene);
    }
  }

  // Asks and renders until the change has ended. Returns whether it was accepted and did.
  bool change(vke::VulkanEngine& renderer,
              const Scene& scene,
              const std::shared_ptr<vke::Texture2D>& texture,
              const uint32_t levels)
  {
    const auto assets = renderer.getAssetManager();

    if (!assets->setResidentMips(texture, levels))
    {
      return false;
    }

    for (uint32_t i = 0; i < s_maxChangeFrames && assets->isChangingResidentMips(texture); ++i)
    {
      renderFrame(renderer, scene);
      // The file is read on a worker, for longer than a frame without vsync may take
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // Until every frame slot has drawn the new image and the old one is destroyed
    renderFrames(renderer, scene, s_settleFrames);

    return !assets->isChangingResidentMips(texture);
  }

  Scene createScene(vke::AssetManager& assets)
  {
    Scene scene;
    scene.texture = assets.loadTexture(s_path, true, vke::TextureResidency::floor);
    scene.specular = assets.loadTexture("assets/textures/blank_specular.png");

    scene.object = assets.loadRenderObject(scene.texture, scene.specular,
                                           assets.loadModel("assets/models/two_cubes.obj", { 0, 0, 0 }));
    scene.object->setPosition({ 0.0f, 0.0f, 6.0f });

    scene.particles = assets.createParticleSystem({ .maxParticles = 100, .rate = 50.0f, .texture = scene.texture });

    // The palette copies the whole of a texture that holds only a part
    scene.surface = assets.createVolumeSurface({}, std::make_shared<Slab>());
    scene.surface->setPalette(std::vector<vke::VolumeMaterial> { { .albedo = scene.texture } });

    return scene;
  }

  vke::FrameStatistics::Memory memoryOf(const vke::VulkanEngine& renderer)
  {
    return renderer.getRenderingManager()->getProfiler()->getFrameStatistics().memory;
  }

  bool checkChanges(vke::VulkanEngine& renderer,
                    Scene& scene)
  {
    const auto& texture = scene.texture;
    const uint32_t all = texture->getMipLevels();
    const uint32_t floor = texture->getFloorMipLevels();

    renderFrames(renderer, scene, s_settleFrames);
    const auto small = memoryOf(renderer);

    bool ok = require(texture->getResidentMipLevels() == floor && floor < all, "a texture starts with its floor");
    ok &= require(small.textureResidentBytes < small.textureFullBytes, "and holds less than all of it");
    ok &= require(change(renderer, scene, texture, all) && texture->getResidentMipLevels() == all, "gains every level");

    const auto whole = memoryOf(renderer);

    ok &= require(whole.textureResidentBytes == whole.textureFullBytes, "every byte is resident then");
    ok &= require(whole.engineUsedBytes > small.engineUsedBytes, "which takes memory");
    ok &= require(change(renderer, scene, texture, 0) && texture->getResidentMipLevels() == floor,
                  "never goes below its floor");
    ok &= require(memoryOf(renderer).engineUsedBytes == small.engineUsedBytes, "and the memory is back");

    return ok;
  }

  bool checkShownByImGui(vke::VulkanEngine& renderer,
                         Scene& scene)
  {
    const auto& texture = scene.texture;
    scene.image = texture->getImGuiTexture();

    bool ok = require(change(renderer, scene, texture, texture->getMipLevels()), "an image ImGui shows gains levels");
    ok &= require(texture->getImGuiTexture() != scene.image, "and has an id for them, while the old one is drawn");
    ok &= require(!renderer.getAssetManager()->setResidentMips(texture, texture->getFloorMipLevels()) &&
                  texture->getResidentMipLevels() == texture->getMipLevels(), "but does not lose them");

    return ok;
  }

  // A file that is gone when its finer levels are asked for
  bool checkMissingFile(vke::VulkanEngine& renderer,
                        const Scene& scene)
  {
    const auto copy = std::filesystem::temp_directory_path() /
      ("vke-mips-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png");
    std::filesystem::copy_file(s_path, copy);

    const auto texture = renderer.getAssetManager()->loadTexture(copy.string().c_str(), true,
                                                                 vke::TextureResidency::floor);
    std::filesystem::remove(copy);

    return require(change(renderer, scene, texture, texture->getMipLevels()) &&
                   texture->getResidentMipLevels() == texture->getFloorMipLevels(), "stays as it is without its file");
  }

  // Released at every stage of a change, and asked for something else before it is done
  void interruptChanges(vke::VulkanEngine& renderer,
                        const Scene& scene)
  {
    const auto assets = renderer.getAssetManager();

    for (uint32_t frames = 0; frames < 24 && renderer.isActive(); ++frames)
    {
      auto texture = assets->loadTexture(s_path, true, vke::TextureResidency::floor);

      static_cast<void>(assets->setResidentMips(texture, texture->getMipLevels()));
      renderFrames(renderer, scene, frames);
      static_cast<void>(assets->setResidentMips(texture, texture->getMipLevels() - frames % 3));
      renderFrames(renderer, scene, frames / 2);
      assets->release(std::move(texture));
    }

    renderFrames(renderer, scene, s_settleFrames);
  }

  // The second time, as buffers of the renderer's may grow the first time
  bool checkInterrupted(vke::VulkanEngine& renderer,
                        const Scene& scene)
  {
    interruptChanges(renderer, scene);
    const uint64_t before = memoryOf(renderer).engineUsedBytes;

    interruptChanges(renderer, scene);

    return require(memoryOf(renderer).engineUsedBytes == before, "interrupted changes leave nothing behind");
  }

} // namespace

bool checkMips(vke::VulkanEngine& renderer)
{
  Scene scene = createScene(*renderer.getAssetManager());

  bool ok = checkChanges(renderer, scene);
  ok &= checkMissingFile(renderer, scene);

  ok &= checkInterrupted(renderer, scene);
  ok &= checkShownByImGui(renderer, scene);

  return ok;
}
