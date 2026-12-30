#include "GeometryCheck.h"
#include "../common/ModelFile.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/cache/DerivedDataCache.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/residency/ResidencyManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/LevelOfDetail.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/PickResult.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

  // Longer than the manager holds a demand, a level it gained or one it withholds
  constexpr uint32_t s_manyFrames = 300;
  // And than reading a model takes, as frames without vsync are short: what is not to happen would have by then
  constexpr std::chrono::seconds s_longWatch { 5 };
  // Making levels takes a debug build on a busy machine many seconds
  constexpr std::chrono::minutes s_longestWait { 3 };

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

  // Holds ImGui's cursor in the middle of a view. Queued after the window's own mouse events, so it wins; the real
  // cursor is not touched.
  class MiddleCursor {
  public:
    explicit MiddleCursor(const vke::View& view)
      : m_view(view)
    {
      ImGuiContextHook hook;
      hook.Type = ImGuiContextHookType_NewFramePre;
      hook.UserData = this;
      hook.Callback = [](ImGuiContext* context, ImGuiContextHook* self) {
        const auto rect = static_cast<const MiddleCursor*>(self->UserData)->m_view.getRect();
        context->IO.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
        context->IO.AddMousePosEvent(rect.x + rect.width / 2.0f, rect.y + rect.height / 2.0f);
      };

      m_id = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
    }

    ~MiddleCursor()
    {
      ImGui::RemoveContextHook(ImGui::GetCurrentContext(), m_id);
    }

    MiddleCursor(const MiddleCursor&) = delete;
    MiddleCursor& operator=(const MiddleCursor&) = delete;

  private:
    const vke::View& m_view;
    ImGuiID m_id = 0;
  };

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

    // For what is not to change meanwhile
    void watch()
    {
      const auto end = std::chrono::steady_clock::now() + s_longWatch;

      for (uint32_t i = 0; (i < s_manyFrames || std::chrono::steady_clock::now() < end) && m_renderer.isActive(); ++i)
      {
        waitingFrame();
      }
    }

    // Until the model holds the levels from this one on, for as long as making and reading them may take
    [[nodiscard]] bool reaches(const std::shared_ptr<vke::Model>& model,
                               const uint32_t finest)
    {
      return waitFor([&] { return model->getFinestResidentLevel() == finest; });
    }

    [[nodiscard]] bool getsLevels(const std::shared_ptr<vke::Model>& model)
    {
      return waitFor([&] { return m_assets.getModelResidency(model).levelCount >= 4; });
    }

    // Draws frames until the condition holds. Returns false when it does not for too long.
    template <typename Condition>
    [[nodiscard]] bool waitFor(const Condition& holds)
    {
      const auto end = std::chrono::steady_clock::now() + s_longestWait;

      while (!holds())
      {
        if (std::chrono::steady_clock::now() > end || !m_renderer.isActive())
        {
          return false;
        }

        waitingFrame();
      }

      return true;
    }

    // The object under the middle of the view
    [[nodiscard]] std::optional<vke::PickResult> pick()
    {
      const MiddleCursor cursor(*m_renderer.getRenderingManager()->getViews().front());

      // Longer than a pick takes to arrive
      frames(20);

      return m_renderer.getRenderingManager()->getRenderer3D()->getPickResult();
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
        m_renderer.getRenderingManager()->getRenderer3D()->renderPickableObject(object, vke::PipelineType::object);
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

    scene.watch();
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

  // Other levels asked for, and models released, while levels are read and uploaded
  bool checkInterrupted(vke::AssetManager& assets,
                        GeometryScene& scene)
  {
    const auto model = scene.load();
    auto released = scene.load();
    bool ok = require(scene.getsLevels(model) && scene.getsLevels(released), "models get levels to change");

    for (uint32_t frames = 0; frames < 12; ++frames)
    {
      assets.setFinestModelLod(1 + frames % 3);
      scene.frames(frames);
      assets.setFinestModelLod(0);
      static_cast<void>(assets.preloadModel(model));
      scene.frames(frames / 2);
    }

    assets.setFinestModelLod(3);
    scene.frames(2);
    released.reset();
    ok &= require(scene.reaches(model, 3), "changes that others interrupt still get where the last one leads");

    assets.setFinestModelLod(0);
    ok &= require(assets.preloadModel(model) && scene.reaches(model, 0), "and back");

    return ok;
  }

  // Whose triangles a pick numbers
  bool checkPicks(vke::AssetManager& assets,
                  GeometryScene& scene)
  {
    const auto model = scene.load();
    scene.draw(model);
    bool ok = require(scene.getsLevels(model), "a model to pick gets levels");

    scene.frames(s_manyFrames);
    const auto whole = scene.pick();
    ok &= require(whole && whole->renderObject, "the object in the middle is picked");
    ok &= require(whole && whole->level == 0, "at the model itself while that is there");
    ok &= require(whole && whole->triangleIndex < model->getIndices().size() / 3, "one of whose triangles it is");

    assets.setFinestModelLod(2);
    ok &= require(scene.waitFor([&] { return model->getFinestResidentLevel() == 2; }), "a limit takes that away");
    scene.frames(s_manyFrames);
    const auto coarse = scene.pick();
    ok &= require(coarse && coarse->level == 2, "then the pick says of which level it is");
    ok &= require(coarse && coarse->triangleIndex < model->getTracedTriangleCount(), "and numbers that one's");

    assets.setFinestModelLod(0);
    ok &= require(scene.reaches(model, 0), "and the model comes back");

    return ok;
  }

  // Threads that ask for the geometry while frames change which levels there are
  bool checkThreads(vke::AssetManager& assets,
                    GeometryScene& scene)
  {
    const auto model = scene.load();
    bool ok = require(scene.getsLevels(model), "a model to read gets levels");

    std::vector<std::future<const vke::Vertex*>> readers;

    for (int i = 0; i < 4; ++i)
    {
      readers.push_back(std::async(std::launch::async, [model] { return model->getVertices().data(); }));
    }

    assets.setFinestModelLod(2);
    ok &= require(scene.reaches(model, 2), "its levels change while threads read it");
    assets.setFinestModelLod(0);

    const vke::Vertex* const vertices = model->getVertices().data();
    bool same = true;

    for (auto& reader : readers)
    {
      same = reader.get() == vertices && same;
    }

    ok &= require(same, "all of them get the same geometry, which stays");
    ok &= require(scene.isImported(*model), "whole");

    return ok;
  }

  // What the CPU keeps of a model whose levels are known
  bool checkCopies(vke::AssetManager& assets,
                   GeometryScene& scene)
  {
    const auto read = scene.load();
    const auto created = scene.create();
    const auto lost = scene.load();
    bool ok = require(scene.getsLevels(read) && scene.getsLevels(created) && scene.getsLevels(lost),
                      "models of files and of memory get levels");
    ok &= require(scene.waitFor([&] { return !assets.getCacheStatistics().busy; }), "which the cache stores");
    scene.frames(20);

    ok &= require(scene.isImported(*read), "the geometry of a file can be had later");
    scene.removeFile();
    ok &= require(scene.isImported(*read), "and stays then");
    ok &= require(scene.isCreated(*created), "that made in memory does not go");
    ok &= require(scene.isImported(*lost), "nor does that of a file that is gone, which the cache has or the model kept");

    return ok;
  }

} // namespace

bool checkGeometry(vke::VulkanEngine& renderer)
{
  GeometryScene scene(renderer);

  bool ok = checkDrawn(*renderer.getAssetManager(), scene);
  ok &= checkLimit(*renderer.getAssetManager(), scene);
  ok &= checkInterrupted(*renderer.getAssetManager(), scene);
  ok &= checkPicks(*renderer.getAssetManager(), scene);
  ok &= checkThreads(*renderer.getAssetManager(), scene);
  ok &= checkCopies(*renderer.getAssetManager(), scene);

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

  scene.watch();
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
  scene.watch();
  ok &= require(kept->getFinestResidentLevel() == 0 &&
                assets->getModelResidency(kept).control == vke::ResidencyControl::pinned, "a pinned one stays");

  assets->unpinModel(kept);
  ok &= require(scene.reaches(kept, floor), "and gives way once it is not");
  ok &= require(scene.isImported(*kept), "the CPU can still have all of it");

  return ok;
}
