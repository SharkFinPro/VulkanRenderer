// A crowd of skinned figures that walk in step with the ground, each at its own point of the cycle, with the sun's
// shadows. It shows what skinned meshes cost: every figure is posed on the CPU and skinned on the GPU in each frame.
//
// --count N          figures, 200 unless given
// --moving N         only so many walk, the others hold the pose they began in
// --bones N          of a figure, 19 unless given and at most 256; all of up to 239 move vertices
// --raster           draws without ray tracing
// --forward          shades the view forward instead of deferred
// --smooth           smooths the figures in their pose
// --full-rate N      figures less than N pixels large take a new pose less often (PoseUpdateRate)
// --slowest N        but at least every N frames, 4 unless given
// --whole            draws every figure in full detail, however far away
// --close            looks at the nearest figures from near
// --turn             stands in the middle of them and looks around, once in 10 s
// --script           walks by the frame number instead of the time
// --debug-view NAME  shows an internal image, such as velocity
// --frames N         runs N frames (at least 360) without waiting for the display, prints CPU and GPU times and exits
// --budget MS        above 0 and with --frames, fails when skinning and refitting BLASes take the GPU longer on average
#include "Character.h"
#include "CrowdReport.h"
#include "Walk.h"
#include "../common/gui.h"
#include "../common/shading.h"
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/objects/RiggedObject.h>
#include <source/components/assets/objects/RigSmoothing.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/window/PresentMode.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {

  constexpr float s_columnSpacing = 1.2f;
  constexpr float s_rowSpacing = 1.6f;

  struct Options {
    vke::PostDebugView debugView = vke::PostDebugView::none;
    vke::ViewShading shading = vke::ViewShading::deferred;
    size_t count = 200;
    size_t moving = std::numeric_limits<size_t>::max();
    size_t bones = s_bodyBones;
    uint32_t frames = 0;
    double budget = 0.0;
    vke::PoseUpdateRate poseRate;
    bool raster = false;
    bool close = false;
    bool turn = false;
    bool smooth = false;
    bool whole = false;
    bool script = false;
  };

  struct Walker {
    std::shared_ptr<vke::RiggedObject> object;
    glm::vec3 start { 0.0f };
    // In cycles, ahead of the others
    float lead = 0.0f;
  };

  struct Scene {
    Character character;
    std::vector<Walker> walkers;
    std::shared_ptr<vke::RenderObject> floor;
    std::shared_ptr<vke::Light> sun;
    // How long the field they walk over and over is
    float length = 0.0f;
    // Reused by every pose
    std::vector<vke::BoneTransform> local;
    std::vector<vke::BoneTransform> posed;
  };

  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    const std::array<std::pair<std::string_view, bool*>, 6> switches {{
      { "--raster", &options.raster },
      { "--close", &options.close },
      { "--turn", &options.turn },
      { "--smooth", &options.smooth },
      { "--whole", &options.whole },
      { "--script", &options.script }
    }};

    for (const auto& [name, value] : switches)
    {
      if (flag == name)
      {
        *value = true;
        return true;
      }
    }

    return parseShadingFlag(flag, options.shading);
  }

  // Refuses what std::stoul would wrap around or read only the start of
  size_t parseCount(const std::string_view flag,
                    const std::string& value)
  {
    constexpr size_t most = 1'000'000;

    if (value.empty() || value.size() > 7 || value.find_first_not_of("0123456789") != std::string::npos ||
        std::stoul(value) > most)
    {
      throw std::invalid_argument(std::string(flag) + " takes a whole number up to " + std::to_string(most));
    }

    return std::stoul(value);
  }

  double parseBudget(const std::string& value)
  {
    size_t read = 0;
    const double budget = std::stod(value, &read);

    if (read != value.size() || !std::isfinite(budget) || budget <= 0.0)
    {
      throw std::invalid_argument("--budget takes milliseconds above 0");
    }

    return budget;
  }

  void parseValue(const std::string_view flag,
                  const std::string& value,
                  Options& options)
  {
    if (flag == "--count") options.count = parseCount(flag, value);
    else if (flag == "--moving") options.moving = parseCount(flag, value);
    else if (flag == "--bones") options.bones = parseCount(flag, value);
    else if (flag == "--frames") options.frames = static_cast<uint32_t>(parseCount(flag, value));
    else if (flag == "--full-rate") options.poseRate.fullRatePixels = static_cast<float>(parseCount(flag, value));
    else if (flag == "--slowest") options.poseRate.slowestInterval = static_cast<uint32_t>(parseCount(flag, value));
    else if (flag == "--budget") options.budget = parseBudget(value);
    else if (flag == "--debug-view") options.debugView = parseDebugView(value);
    else throw std::invalid_argument("unknown option " + std::string(flag));
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (parseSwitch(flag, options)) continue;

      if (i + 1 >= argc)
      {
        throw std::invalid_argument(std::string(flag) + " needs a value");
      }

      parseValue(flag, argv[++i], options);
    }

    constexpr uint64_t minimumFrames = CrowdReport::s_warmupFrames + CrowdReport::s_minimumCounted + 10;

    if (options.frames != 0 && options.frames < minimumFrames)
    {
      throw std::invalid_argument("--frames takes at least " + std::to_string(minimumFrames));
    }

    if (options.budget > 0.0 && options.frames == 0)
    {
      throw std::invalid_argument("--budget needs --frames");
    }

    if (options.count == 0)
    {
      throw std::invalid_argument("--count takes at least 1");
    }

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Walking Crowd",
        .closeOnEscape = true
      },
      .imGui {
        .useDockspace = false
      },
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = options.frames == 0 ? vke::PresentMode::fifo : vke::PresentMode::immediate,
        .levelOfDetail { .pixelError = options.whole ? 0.0f : 1.0f },
        .poseUpdateRate = options.poseRate
      }
    };
  }

  std::shared_ptr<vke::RenderObject> createFloor(vke::AssetManager& assets,
                                                 const float half)
  {
    const std::vector<vke::Vertex> vertices {
      { .pos = { half, 0.0f, -half }, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { 0.0f, 0.0f } },
      { .pos = { -half, 0.0f, -half }, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { 0.0f, 0.0f } },
      { .pos = { -half, 0.0f, half }, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { 0.0f, 0.0f } },
      { .pos = { half, 0.0f, half }, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { 0.0f, 0.0f } }
    };
    constexpr std::array<uint32_t, 6> indices { 0u, 1u, 2u, 0u, 2u, 3u };

    return assets.loadRenderObject(assets.loadTexture("assets/textures/white.png"),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   assets.createModel(vertices, indices));
  }

  // About as wide as it is long
  void createWalkers(vke::AssetManager& assets,
                     const size_t count,
                     Scene& scene)
  {
    const auto texture = assets.loadTexture("assets/textures/white.png");
    const auto specular = assets.loadTexture("assets/textures/blank_specular.png");
    const auto model = assets.loadRiggedModel(scene.character.file);
    const auto columns = static_cast<size_t>(std::ceil(std::sqrt(static_cast<float>(count))));
    const size_t rows = (count + columns - 1) / columns;

    scene.length = s_rowSpacing * static_cast<float>(rows);

    for (size_t i = 0; i < count; ++i)
    {
      const float column = static_cast<float>(i % columns) - 0.5f * static_cast<float>(columns - 1);
      // Every other column half a row ahead
      const float row = static_cast<float>(i / columns) + 0.5f * static_cast<float>(i % columns % 2);

      scene.walkers.push_back({
        .object = assets.loadRiggedObject(texture, specular, model),
        .start = { s_columnSpacing * column, 0.0f, s_rowSpacing * row },
        .lead = glm::fract(0.618f * static_cast<float>(i))
      });
    }
  }

  Scene createScene(const vke::VulkanEngine& renderer,
                    const Options& options)
  {
    Scene scene;
    scene.character = createCharacter(options.bones);
    scene.character.file.skin->smoothingReach = options.smooth ? vke::s_smoothingReach : 0.0f;
    scene.local.resize(options.bones);
    scene.posed.resize(options.bones);

    createWalkers(*renderer.getAssetManager(), options.count, scene);

    scene.floor = createFloor(*renderer.getAssetManager(), scene.length + 10.0f);
    scene.sun = renderer.getLightingManager()->createDirectionalLight(
      glm::normalize(glm::vec3(0.6f, -1.0f, -0.5f)), glm::vec3(1.0f, 0.96f, 0.9f), 0.15f, 0.8f, 0.0f);

    return scene;
  }

  // Puts the walker where it is after so many cycles, and back at the far end once it is through the field
  void placeWalker(Scene& scene,
                   const Walker& walker,
                   const float cycles)
  {
    const float way = walker.start.z + s_strideLength * cycles;
    const float z = way - scene.length * std::floor(way / scene.length) - 0.5f * scene.length;

    walker.object->setPosition({ walker.start.x, 0.0f, z });
    walk(scene.character, glm::two_pi<float>() * glm::fract(walker.lead + cycles), scene.local, scene.posed);
    walker.object->setPose(scene.posed);
  }

  // The first so many. Returns how many milliseconds it took.
  double moveWalkers(Scene& scene,
                     const size_t moving,
                     const float cycles)
  {
    const auto start = std::chrono::steady_clock::now();

    for (size_t i = 0; i < std::min(moving, scene.walkers.size()); ++i)
    {
      placeWalker(scene, scene.walkers[i], cycles);
    }

    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.floor, vke::PipelineType::object);

    for (const Walker& walker : scene.walkers)
    {
      r3d->renderRiggedObject(walker.object, vke::PipelineType::object);
    }

    renderer.getLightingManager()->renderLight(scene.sun);
  }

  std::shared_ptr<vke::View> createSceneView(const vke::VulkanEngine& renderer,
                                             const Options& options)
  {
    const auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = vke::ViewPresentation::mainWindow
    }));
    view->setShading(options.shading);

    auto postProcess = view->getPostProcessSettings();
    postProcess.debugView = options.debugView;
    view->setPostProcessSettings(postProcess);

    return view;
  }

  void placeCamera(vke::View& view,
                   const Options& options,
                   const float length,
                   const double seconds)
  {
    if (options.turn)
    {
      const float angle = glm::two_pi<float>() * static_cast<float>(seconds / 10.0);
      constexpr glm::vec3 eyes(0.5f * s_columnSpacing, 1.6f, 0.0f);
      view.setCameraParameters(eyes, glm::lookAt(eyes, eyes + glm::vec3(std::sin(angle), -0.1f, std::cos(angle)),
                                                 { 0.0f, 1.0f, 0.0f }));
      return;
    }

    const bool close = options.close;
    const glm::vec3 position = close ? glm::vec3(2.2f, 1.5f, 0.5f * length + 1.0f)
                                     : glm::vec3(0.0f, 5.0f, 0.5f * length + 6.0f);
    const glm::vec3 target = close ? glm::vec3(0.0f, 0.9f, 0.5f * length - 2.0f) : glm::vec3(0.0f);
    view.setCameraParameters(position, glm::lookAt(position, target, { 0.0f, 1.0f, 0.0f }));
  }

  // Changes at runtime how often small figures take a new pose
  void displayPoseRate(const vke::VulkanEngine& renderer)
  {
    const auto renderingManager = renderer.getRenderingManager();
    vke::PoseUpdateRate rate = renderingManager->getPoseUpdateRate();
    auto slowest = static_cast<int>(rate.slowestInterval);

    ImGui::Begin("Pose Updates");

    bool changed = ImGui::SliderFloat("Full rate from (pixels)", &rate.fullRatePixels, 0.0f, 1000.0f, "%.0f");
    changed = ImGui::SliderInt("Slowest interval (frames)", &slowest, 1, 16) || changed;

    ImGui::End();

    if (changed)
    {
      rate.slowestInterval = static_cast<uint32_t>(slowest);
      renderingManager->setPoseUpdateRate(rate);
    }
  }

  bool run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));
    const auto view = createSceneView(renderer, options);

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    Scene scene = createScene(renderer, options);
    CrowdReport report;

    moveWalkers(scene, options.count, 0.0f);

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      const double seconds = options.script ? frame / 60.0 : ImGui::GetTime();
      placeCamera(*view, options, scene.length, seconds);

      const double posing = moveWalkers(scene, options.moving, static_cast<float>(0.9 * seconds));

      if (options.frames == 0)
      {
        displayPoseRate(renderer);
      }

      submitScene(renderer, scene);
      renderer.render();
      report.record(renderer, posing);
    }

    return options.frames == 0 || report.print(options.budget, options.moving > 0);
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

#ifdef _MSC_VER
  // A failed assert or abort must not leave a modal dialog behind in a scripted run.
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  for (const int type : { _CRT_WARN, _CRT_ERROR, _CRT_ASSERT })
  {
    _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
  }
#endif

  try
  {
    return run(parseOptions(argc, argv)) ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
