#include "GeometryCheck.h"
#include "../common/ModelFile.h"
#include "../common/testConfig.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/residency/ResidencyManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/LevelOfDetail.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

  // Longer than the manager holds a demand, a level it gained or one it withholds
  constexpr uint32_t s_manyFrames = 300;
  constexpr uint32_t s_maxChangeFrames = 3000;

  bool require(const bool condition,
               const char* what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok" : "FAIL") << ": " << what << std::endl;

    return condition;
  }

  struct Geometry {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  // A square meter of bumps
  Geometry createBumps()
  {
    constexpr uint32_t side = 200;
    Geometry bumps;

    for (uint32_t y = 0; y <= side; ++y)
    {
      for (uint32_t x = 0; x <= side; ++x)
      {
        const float u = static_cast<float>(x) / side;
        const float v = static_cast<float>(y) / side;

        bumps.vertices.push_back({
          .pos = { u - 0.5f, v - 0.5f, 0.05f * std::sin(static_cast<float>(x)) * std::cos(static_cast<float>(y)) },
          .normal = { 0.0f, 0.0f, -1.0f },
          .texCoord = { u, v }
        });

        if (x < side && y < side)
        {
          const uint32_t at = y * (side + 1) + x;
          bumps.indices.insert(bumps.indices.end(),
                               { at, at + side + 1, at + 1, at + 1, at + side + 1, at + side + 2 });
        }
      }
    }

    return bumps;
  }

  class GeometryScene {
  public:
    explicit GeometryScene(vke::VulkanEngine& renderer)
      : m_renderer(renderer),
        m_assets(*renderer.getAssetManager()),
        m_texture(m_assets.loadTexture("assets/textures/blank_specular.png")),
        m_bumps(createBumps()),
        m_path((std::filesystem::temp_directory_path() / ("vke-geometry-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".glb")).string())
    {
      // So strict that near by nothing but the model itself will do
      renderer.getRenderingManager()->setLevelOfDetail({ .pixelError = 0.001f });

      ModelFile::write(m_path, m_bumps.vertices, m_bumps.indices);

      // As the importer orders them
      const auto model = load();
      m_imported = { .vertices = model->getVertices(), .indices = model->getIndices() };
    }

    ~GeometryScene()
    {
      removeFile();
    }

    GeometryScene(const GeometryScene&) = delete;
    GeometryScene& operator=(const GeometryScene&) = delete;

    void removeFile() const
    {
      std::error_code error;
      std::filesystem::remove(m_path, error);
    }

    [[nodiscard]] std::shared_ptr<vke::Model> load() const
    {
      return m_assets.loadModel(m_path.c_str());
    }

    [[nodiscard]] std::shared_ptr<vke::Model> create() const
    {
      return m_assets.createModel(m_bumps.vertices, m_bumps.indices);
    }

    // Near the camera from now on, where all of it shows
    void draw(const std::shared_ptr<vke::Model>& model)
    {
      const auto object = m_assets.loadRenderObject(m_texture, m_texture, model);
      object->setPosition({ 0.0f, 0.0f, 1.0f });
      m_objects.push_back(object);
    }

    void frames(const uint32_t count)
    {
      for (uint32_t i = 0; i < count && m_renderer.isActive(); ++i)
      {
        frame();
      }
    }

    // Until the model holds the levels from this one on, for as long as making and reading them may take
    [[nodiscard]] bool reaches(const std::shared_ptr<vke::Model>& model,
                               const uint32_t finest)
    {
      for (uint32_t i = 0; i < s_maxChangeFrames && model->getFinestResidentLevel() != finest; ++i)
      {
        waitingFrame();
      }

      return model->getFinestResidentLevel() == finest;
    }

    [[nodiscard]] bool getsLevels(const std::shared_ptr<vke::Model>& model)
    {
      for (uint32_t i = 0; i < s_maxChangeFrames && m_assets.getModelResidency(model).levelCount < 4; ++i)
      {
        waitingFrame();
      }

      return m_assets.getModelResidency(model).levelCount >= 4;
    }

    // Whether the model has the geometry it was loaded with
    [[nodiscard]] bool isImported(const vke::Model& model) const
    {
      return isGeometry(model, m_imported);
    }

    [[nodiscard]] bool isCreated(const vke::Model& model) const
    {
      return isGeometry(model, m_bumps);
    }

  private:
    vke::VulkanEngine& m_renderer;
    vke::AssetManager& m_assets;
    std::shared_ptr<vke::Texture2D> m_texture;
    Geometry m_bumps;
    Geometry m_imported;
    std::string m_path;
    std::vector<std::shared_ptr<vke::RenderObject>> m_objects;

    [[nodiscard]] static bool isGeometry(const vke::Model& model,
                                         const Geometry& geometry)
    {
      const std::vector<vke::Vertex>& vertices = model.getVertices();

      return model.getIndices() == geometry.indices && vertices.size() == geometry.vertices.size() &&
             vertices.back().pos == geometry.vertices.back().pos;
    }

    void frame()
    {
      for (const auto& object : m_objects)
      {
        m_renderer.getRenderingManager()->getRenderer3D()->renderObject(object, vke::PipelineType::object);
      }

      m_renderer.render();
    }

    void waitingFrame()
    {
      frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };

  bool checkDrawn(vke::AssetManager& assets,
                      GeometryScene& scene)
  {
    const auto drawn = scene.load();
    const auto idle = scene.load();
    scene.draw(drawn);

    bool ok = require(scene.getsLevels(drawn) && scene.getsLevels(idle), "models get levels of detail");

    scene.frames(s_manyFrames);
    const vke::ModelResidencyState state = assets.getModelResidency(drawn);
    ok &= require(state.finestResidentLevel == 0 && state.demandedLevel == 0 && state.finestAllowedLevel == 0 &&
                  state.control == vke::ResidencyControl::automatic && state.residentBytes > 2'000'000,
                  "one that is drawn near by is whole while memory has room");
    ok &= require(idle->getFinestResidentLevel() == 0 &&
                  assets.getModelResidency(idle).demandedLevel == state.levelCount, "and so is one that nothing draws");

    return ok;
  }

  bool checkLimit(vke::AssetManager& assets,
                  GeometryScene& scene)
  {
    const auto drawn = scene.load();
    const auto idle = scene.load();
    scene.draw(drawn);

    bool ok = require(scene.getsLevels(drawn) && scene.getsLevels(idle), "models get levels of detail again");
    const uint64_t wholeBytes = drawn->getResidentBytes();

    assets.setFinestModelLod(2);
    ok &= require(scene.reaches(drawn, 2) && scene.reaches(idle, 2), "a limit takes levels away");
    ok &= require(drawn->getResidentBytes() * 3 < wholeBytes, "and most of the memory");

    const auto limited = scene.load();
    ok &= require(limited->getFinestResidentLevel() == 2, "models are loaded within it");
    static_cast<void>(assets.preloadModel(limited));
    scene.frames(20);
    ok &= require(limited->getFinestResidentLevel() == 2, "the application cannot pass it");

    assets.setFinestModelLod(0);
    ok &= require(scene.reaches(drawn, 0), "without it what is drawn is whole again");
    ok &= require(idle->getFinestResidentLevel() == 2, "and what is not does not change");

    ok &= require(assets.preloadModel(idle, 1) && scene.reaches(idle, 1), "which can be preloaded in part");
    ok &= require(assets.preloadModel(idle) && scene.reaches(idle, 0) &&
                  idle->getResidentLevelsStatus() == vke::ResidentLevelsStatus::complete, "and whole");

    return ok;
  }

  // What the CPU keeps of a model whose levels are known
  bool checkCopies(GeometryScene& scene)
  {
    const auto read = scene.load();
    const auto created = scene.create();
    const auto lost = scene.load();
    bool ok = require(scene.getsLevels(read) && scene.getsLevels(created) && scene.getsLevels(lost),
                      "models of files and of memory get levels");
    scene.frames(20);

    ok &= require(scene.isImported(*read), "the geometry of a file can be had later");
    scene.removeFile();
    ok &= require(scene.isImported(*read), "and stays then");
    ok &= require(scene.isCreated(*created), "that made in memory does not go");

    bool thrown = false;

    try
    {
      static_cast<void>(lost->getVertices());
    }
    catch (const std::runtime_error&)
    {
      thrown = true;
    }

    // Without a cache there would be nothing to make levels of quickly, so all of it is kept
    ok &= require(thrown != testCacheDirectory().empty(),
                  "geometry that is not kept needs its file, and is kept without a cache");

    return ok;
  }

} // namespace

bool checkGeometry(vke::VulkanEngine& renderer)
{
  GeometryScene scene(renderer);

  bool ok = checkDrawn(*renderer.getAssetManager(), scene);
  ok &= checkLimit(*renderer.getAssetManager(), scene);
  ok &= checkCopies(scene);

  return ok;
}

bool checkShortGeometry(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();
  GeometryScene scene(renderer);

  const auto drawn = scene.load();
  scene.draw(drawn);

  const uint32_t floor = drawn->getFinestResidentLevel();
  bool ok = require(floor >= 2, "a model is loaded without its finer levels when there is no room");

  scene.frames(s_manyFrames);
  ok &= require(drawn->getFinestResidentLevel() == floor && assets->getModelResidency(drawn).levelCount > floor,
                "and gains none however it is drawn");

  const auto statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();
  ok &= require(statistics.residency.coarserObjects >= 1 && statistics.residency.belowDemand >= 1,
                "which the statistics say");
  ok &= require(statistics.memory.geometryResidentBytes < statistics.memory.geometryFullBytes,
                "as they do how much is there");
  ok &= require(!assets->preloadModel(drawn) && drawn->getFinestResidentLevel() == floor, "it cannot be preloaded");

  // Whole, as nothing limits what loading takes then
  assets->setTextureResidencyEnabled(false);
  const auto kept = scene.load();
  ok &= require(kept->getFinestResidentLevel() == 0, "with the engine's decisions off a model is loaded whole");

  assets->pinModel(kept);
  assets->setTextureResidencyEnabled(true);
  scene.frames(s_manyFrames);
  ok &= require(kept->getFinestResidentLevel() == 0 &&
                assets->getModelResidency(kept).control == vke::ResidencyControl::pinned, "a pinned one stays");

  assets->unpinModel(kept);
  ok &= require(scene.reaches(kept, floor), "and gives way once it is not");
  ok &= require(scene.isImported(*kept), "the CPU can still have all of it");

  return ok;
}
