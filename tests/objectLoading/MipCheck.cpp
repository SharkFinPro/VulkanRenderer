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
    // Each drawn in an ImGui window
    std::vector<std::shared_ptr<vke::Texture2D>> shown;
  };

  void renderFrame(vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    ImGui::Begin("Mips");

    for (const auto& texture : scene.shown)
    {
      ImGui::Image(texture->getImGuiTexture(), ImVec2(64, 64));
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

  // Renders until the change has ended. The file is read on a worker, for longer than a frame without vsync may take.
  void renderChange(vke::VulkanEngine& renderer,
                    const Scene& scene,
                    const std::shared_ptr<vke::Texture2D>& texture)
  {
    for (uint32_t i = 0; i < s_maxChangeFrames && renderer.getAssetManager()->isChangingResidentMips(texture); ++i)
    {
      renderFrame(renderer, scene);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // Asks and renders until the change has ended, whichever way. Returns how.
  vke::ResidentMipsStatus change(vke::VulkanEngine& renderer,
                                 const Scene& scene,
                                 const std::shared_ptr<vke::Texture2D>& texture,
                                 const uint32_t levels)
  {
    renderer.getAssetManager()->setResidentMips(texture, levels);
    renderChange(renderer, scene, texture);

    // Until every frame slot has drawn the new image and the old one is destroyed
    renderFrames(renderer, scene, s_settleFrames);

    return texture->getResidentMipsStatus();
  }

  // Whether the change completes and leaves levels
  bool changesTo(vke::VulkanEngine& renderer,
                 const Scene& scene,
                 const std::shared_ptr<vke::Texture2D>& texture,
                 const uint32_t levels)
  {
    return change(renderer, scene, texture, levels) == vke::ResidentMipsStatus::complete &&
           texture->getResidentMipLevels() == levels;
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
    ok &= require(texture->getResidentMipsStatus() == vke::ResidentMipsStatus::none, "nothing was asked for yet");
    ok &= require(changesTo(renderer, scene, texture, all), "gains every level");

    const auto whole = memoryOf(renderer);

    ok &= require(whole.textureResidentBytes == whole.textureFullBytes, "every byte is resident then");
    ok &= require(whole.engineUsedBytes > small.engineUsedBytes, "which takes memory");
    ok &= require(change(renderer, scene, texture, 0) == vke::ResidentMipsStatus::complete &&
                  texture->getResidentMipLevels() == floor, "never goes below its floor");
    // Some buffers of the renderer's grow with the frames, by a few kilobytes
    ok &= require(memoryOf(renderer).engineUsedBytes < small.engineUsedBytes + 64 * 1024, "and the memory is back");

    return ok;
  }

  // As many textures as EngineConfig::ImGui::maxTextures allows by default, all of which change at once, level by level
  bool checkShownByImGui(vke::VulkanEngine& renderer,
                         Scene& scene)
  {
    const auto assets = renderer.getAssetManager();
    const uint32_t floor = scene.texture->getFloorMipLevels();
    const uint32_t all = scene.texture->getMipLevels();

    for (uint32_t i = 0; i < 5; ++i)
    {
      scene.shown.push_back(assets->loadTexture(s_path, true, vke::TextureResidency::floor));
    }

    renderFrames(renderer, scene, s_settleFrames);
    const uint64_t before = memoryOf(renderer).engineUsedBytes;
    const ImTextureID image = scene.shown[0]->getImGuiTexture();

    const auto changeAll = [&](const uint32_t levels) {
      for (const auto& texture : scene.shown)
      {
        assets->setResidentMips(texture, levels);
      }

      for (const auto& texture : scene.shown)
      {
        renderChange(renderer, scene, texture);
      }
    };

    // Compared after one change, while the old id is still in use. Once freed, it may be given out again.
    changeAll(floor + 1);
    const bool newId = scene.shown[0]->getImGuiTexture() != image;

    for (uint32_t levels = floor + 2; levels <= all; ++levels)
    {
      changeAll(levels);
    }

    bool ok = require(std::ranges::all_of(scene.shown, [all](const auto& texture) {
      return texture->getResidentMipLevels() == all;
    }), "textures ImGui shows gain levels");

    ok &= require(newId, "and have other ids for them");

    changeAll(floor);
    renderFrames(renderer, scene, s_settleFrames);

    ok &= require(memoryOf(renderer).engineUsedBytes < before + 64 * 1024, "and lose them again, with their memory");

    // The windows of the frame being built do not show them yet
    scene.shown.clear();
    renderFrames(renderer, scene, s_settleFrames);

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

    return require(change(renderer, scene, texture, texture->getMipLevels()) ==
                   vke::ResidentMipsStatus::sourceFailed &&
                   texture->getResidentMipLevels() == texture->getFloorMipLevels(),
                   "says that its file is gone, and stays as it is");
  }

  // Asked for something else in every frame, as a policy that follows the camera might
  bool checkRestless(vke::VulkanEngine& renderer,
                     const Scene& scene)
  {
    const auto assets = renderer.getAssetManager();
    const auto texture = assets->loadTexture(s_path, true, vke::TextureResidency::floor);

    for (uint32_t i = 0; i < s_maxChangeFrames && texture->getResidentMipLevels() == texture->getFloorMipLevels(); ++i)
    {
      assets->setResidentMips(texture, texture->getMipLevels() - i % 3);
      renderFrame(renderer, scene);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    bool ok = require(texture->getResidentMipLevels() > texture->getFloorMipLevels(),
                      "gains levels while the number asked for keeps changing");
    ok &= require(changesTo(renderer, scene, texture, texture->getMipLevels() - 1), "and ends with the last of them");

    return ok;
  }

  // Released at every stage of a change, and asked for something else before it is done
  void interruptChanges(vke::VulkanEngine& renderer,
                        const Scene& scene)
  {
    const auto assets = renderer.getAssetManager();

    for (uint32_t frames = 0; frames < 24 && renderer.isActive(); ++frames)
    {
      auto texture = assets->loadTexture(s_path, true, vke::TextureResidency::floor);

      assets->setResidentMips(texture, texture->getMipLevels());
      renderFrames(renderer, scene, frames);
      assets->setResidentMips(texture, texture->getMipLevels() - frames % 3);
      renderFrames(renderer, scene, frames / 2);
      assets->release(std::move(texture));
    }

    renderFrames(renderer, scene, s_settleFrames);
  }

  // Dropped by the application without release(), a number of frames into a change and in the frame after it ended: the
  // GPU may still run the commands of the frames before. Only the validation layer sees an image destroyed too early.
  void dropChanges(vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto assets = renderer.getAssetManager();

    for (uint32_t frames = 0; frames < 24 && renderer.isActive(); ++frames)
    {
      auto texture = assets->loadTexture(s_path, true, vke::TextureResidency::floor);

      assets->setResidentMips(texture, texture->getMipLevels());
      renderFrames(renderer, scene, frames);
      texture.reset();
      renderFrames(renderer, scene, 1);
    }

    for (uint32_t turn = 0; turn < 8 && renderer.isActive(); ++turn)
    {
      auto texture = assets->loadTexture(s_path, true, vke::TextureResidency::floor);

      assets->setResidentMips(texture, texture->getMipLevels());

      for (uint32_t i = 0; i < s_maxChangeFrames && assets->isChangingResidentMips(texture); ++i)
      {
        renderFrame(renderer, scene);
      }

      texture.reset();
      renderFrames(renderer, scene, 1);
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
  // The levels are to change by request alone
  const auto assets = renderer.getAssetManager();
  assets->setTextureResidencyEnabled(false);

  Scene scene = createScene(*assets);

  bool ok = checkChanges(renderer, scene);
  ok &= checkMissingFile(renderer, scene);

  ok &= checkRestless(renderer, scene);
  ok &= checkInterrupted(renderer, scene);
  dropChanges(renderer, scene);
  ok &= checkShownByImGui(renderer, scene);

  assets->setTextureResidencyEnabled(true);

  return ok;
}

std::vector<std::shared_ptr<vke::Texture2D>> beginMipChanges(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();
  std::vector<std::shared_ptr<vke::Texture2D>> textures;

  for (uint32_t i = 0; i < 12 && renderer.isActive(); ++i)
  {
    textures.push_back(assets->loadTexture(s_path, true, vke::TextureResidency::floor));
    assets->setResidentMips(textures.back(), textures.back()->getMipLevels());

    renderer.render();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  return textures;
}
