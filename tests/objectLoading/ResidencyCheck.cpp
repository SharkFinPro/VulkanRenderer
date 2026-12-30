#include "ResidencyCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/residency/ResidencyManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

  constexpr const char* s_path = "assets/textures/viking_room.png";
  // Longer than the manager holds a demand, a level it gained or one it withholds
  constexpr uint32_t s_manyFrames = 300;
  // And than reading a file takes, as frames without vsync are short: what is not to happen would have by then
  constexpr std::chrono::seconds s_longWatch { 5 };
  constexpr uint32_t s_maxChangeFrames = 3000;

  bool require(const bool condition,
               const char* what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok" : "FAIL") << ": " << what << std::endl;

    return condition;
  }

  // Draws an object near the camera with each texture
  class ResidencyScene {
  public:
    explicit ResidencyScene(vke::VulkanEngine& renderer)
      : m_renderer(renderer),
        m_assets(*renderer.getAssetManager()),
        m_specular(m_assets.loadTexture("assets/textures/blank_specular.png")),
        m_model(m_assets.loadModel("assets/models/cube.obj"))
    {
    }

    void draw(const std::shared_ptr<vke::Texture2D>& texture)
    {
      const auto object = m_assets.loadRenderObject(texture, m_specular, m_model);
      // All in one place, as near as shows the finest level
      object->setPosition({ 0.0f, 0.0f, 2.5f });
      m_objects.push_back(object);
    }

    // For what is not to change meanwhile
    void watch()
    {
      const auto end = std::chrono::steady_clock::now() + s_longWatch;

      for (uint32_t i = 0; (i < s_manyFrames || std::chrono::steady_clock::now() < end) && m_renderer.isActive(); ++i)
      {
        waitingFrame();
      }
    }

    // Until the texture holds that many levels, for as long as reading a file may take. Returns whether it does.
    [[nodiscard]] bool reaches(const vke::Texture2D& texture,
                               const uint32_t levels)
    {
      for (uint32_t i = 0; i < s_maxChangeFrames && texture.getResidentMipLevels() != levels; ++i)
      {
        waitingFrame();
      }

      return texture.getResidentMipLevels() == levels;
    }

    // Leaves the workers some time
    void waitingFrame()
    {
      frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

  private:
    vke::VulkanEngine& m_renderer;
    vke::AssetManager& m_assets;
    std::shared_ptr<vke::Texture2D> m_specular;
    std::shared_ptr<vke::Model> m_model;
    std::vector<std::shared_ptr<vke::RenderObject>> m_objects;

    void frame()
    {
      for (const auto& object : m_objects)
      {
        m_renderer.getRenderingManager()->getRenderer3D()->renderObject(object, vke::PipelineType::object);
      }

      m_renderer.render();
    }
  };

  std::shared_ptr<vke::Texture2D> loadFloor(vke::AssetManager& assets,
                                            const char* path = s_path)
  {
    return assets.loadTexture(path, true, vke::TextureResidency::floor);
  }

  bool checkDrawn(vke::AssetManager& assets,
                  ResidencyScene& scene)
  {
    const auto whole = assets.loadTexture(s_path);
    const auto idle = loadFloor(assets);
    const auto drawn = loadFloor(assets);
    const uint32_t all = whole->getMipLevels();
    const uint32_t floor = whole->getFloorMipLevels();

    const vke::TextureResidencyState loaded = assets.getTextureResidency(whole);
    bool ok = require(loaded.residentLevels == all && loaded.maxLevels == all &&
                      loaded.control == vke::ResidencyControl::automatic && loaded.residentBytes > 5'000'000,
                      "a texture is loaded whole while memory has room");

    scene.draw(drawn);
    ok &= require(scene.reaches(*drawn, all), "one that starts with its floor gains what it is drawn with");

    const uint32_t demanded = assets.getTextureResidency(drawn).demandedLevels;
    ok &= require(demanded > floor && demanded <= all, "which the manager knows");

    scene.watch();
    ok &= require(idle->getResidentMipLevels() == floor && assets.getTextureResidency(idle).demandedLevels == 0,
                  "one that nothing draws does not");
    ok &= require(whole->getResidentMipLevels() == all, "nor does it lose what there is room for");

    return ok;
  }

  bool checkOverrides(vke::AssetManager& assets,
                      ResidencyScene& scene)
  {
    const auto texture = assets.loadTexture(s_path);
    const uint32_t all = texture->getMipLevels();
    const uint32_t floor = texture->getFloorMipLevels();
    scene.draw(texture);

    assets.setResidentMips(texture, floor);
    bool ok = require(scene.reaches(*texture, floor), "the application can take levels away");

    scene.watch();
    ok &= require(texture->getResidentMipLevels() == floor &&
                  assets.getTextureResidency(texture).control == vke::ResidencyControl::application,
                  "which stay away though it is drawn");

    assets.unpinTexture(texture);
    ok &= require(scene.reaches(*texture, all), "until it leaves the texture to the engine");

    const auto preloaded = loadFloor(assets);
    ok &= require(assets.preloadTexture(preloaded, floor + 1) && scene.reaches(*preloaded, floor + 1),
                  "a texture that nothing draws can be preloaded in part");
    ok &= require(assets.preloadTexture(preloaded) && scene.reaches(*preloaded, all) &&
                  preloaded->getResidentMipsStatus() == vke::ResidentMipsStatus::complete, "and whole");
    ok &= require(assets.preloadTexture(preloaded), "and again, which does nothing");

    return ok;
  }

  bool checkLimit(vke::AssetManager& assets,
                  ResidencyScene& scene)
  {
    const auto drawn = assets.loadTexture(s_path);
    const auto idle = assets.loadTexture(s_path);
    const uint32_t all = drawn->getMipLevels();
    scene.draw(drawn);

    // Of 1024
    assets.setMaxTextureDimension(256);

    bool ok = require(scene.reaches(*drawn, all - 2) && scene.reaches(*idle, all - 2),
                      "a limit takes levels away at once");

    const auto loaded = assets.loadTexture(s_path);
    ok &= require(loaded->getResidentMipLevels() == all - 2 && loaded->getResidentExtent().width == 256 &&
                  loaded->getExtent().width == 1024, "textures are loaded within it");

    assets.setResidentMips(loaded, all);
    scene.watch();
    ok &= require(loaded->getResidentMipLevels() == all - 2, "the application cannot pass it");

    assets.setMaxTextureDimension(0);
    ok &= require(scene.reaches(*drawn, all), "without it what is drawn has all levels again");
    ok &= require(idle->getResidentMipLevels() == all - 2, "and what is not does not");

    return ok;
  }

  bool checkMissing(vke::AssetManager& assets,
                    ResidencyScene& scene)
  {
    const auto copy = std::filesystem::temp_directory_path() /
      ("vke-residency-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png");
    std::filesystem::copy_file(s_path, copy);

    const auto texture = loadFloor(assets, copy.string().c_str());
    std::filesystem::remove(copy);
    scene.draw(texture);

    for (uint32_t i = 0; i < s_maxChangeFrames &&
                         texture->getResidentMipsStatus() != vke::ResidentMipsStatus::sourceFailed; ++i)
    {
      scene.waitingFrame();
    }

    // Reading it again would print another error each time
    scene.watch();

    return require(texture->getResidentMipsStatus() == vke::ResidentMipsStatus::sourceFailed &&
                   texture->getResidentMipLevels() == texture->getFloorMipLevels(),
                   "a texture whose file is gone stays as it is");
  }

} // namespace

bool checkResidency(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();
  ResidencyScene scene(renderer);

  bool ok = checkDrawn(*assets, scene);
  ok &= checkOverrides(*assets, scene);
  ok &= checkLimit(*assets, scene);
  ok &= checkMissing(*assets, scene);

  return ok;
}

bool checkShortResidency(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();
  ResidencyScene scene(renderer);

  const auto drawn = assets->loadTexture(s_path);
  const auto kept = assets->loadTexture(s_path);
  const uint32_t all = drawn->getMipLevels();
  const uint32_t floor = drawn->getFloorMipLevels();
  scene.draw(drawn);
  scene.draw(kept);

  bool ok = require(drawn->getResidentMipLevels() == floor, "a texture is loaded with its floor when there is no room");

  scene.watch();
  ok &= require(drawn->getResidentMipLevels() == floor, "and gains none however it is drawn");

  const auto statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics().residency;
  ok &= require(statistics.belowDemand >= 2 && statistics.worstShortfall > 0 && statistics.withheldLevels > 0,
                "which the statistics say");

  ok &= require(!assets->preloadTexture(drawn) && drawn->getResidentMipsStatus() == vke::ResidentMipsStatus::none,
                "it cannot be preloaded, which changes nothing");

  assets->setResidentMips(kept, all);
  ok &= require(scene.reaches(*kept, all), "the application can still ask for all levels");

  scene.watch();
  ok &= require(kept->getResidentMipLevels() == all, "and has them for good");

  assets->pinTexture(kept);
  scene.watch();
  ok &= require(kept->getResidentMipLevels() == all &&
                assets->getTextureResidency(kept).control == vke::ResidencyControl::pinned,
                "a pinned texture keeps them");

  assets->unpinTexture(kept);
  ok &= require(scene.reaches(*kept, floor), "and loses them once it is not");

  return ok;
}
