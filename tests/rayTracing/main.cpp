// Traced texture filtering: a large checkered floor seen at a shallow angle, with a mirror standing on it that shows
// the floor again. Both images of the floor should fade to gray with distance, without moire.
//
// --scene checker    the only scene, and the default
// --raster           draws without ray tracing
// --main-window      the view fills the window, with no ImGui
// --camera X,Y,Z     the camera's starting position
// --slide            moves the camera by a small fixed step each frame, to see shimmer
// --frames N         runs N frames, prints the GPU time of the "Trace" span after a warm-up, and exits
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/PresentMode.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

  constexpr uint64_t s_warmupFrames = 60;
  // The checker texture has 8 squares a side, so a square is 1 unit
  constexpr float s_textureSize = 8.0f;

  struct Options {
    glm::vec3 camera { 0.0f, 1.8f, -6.0f };
    uint32_t frames = 0;
    bool raster = false;
    bool mainWindow = false;
    bool slide = false;
  };

  struct Scene {
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::shared_ptr<vke::Light> light;
  };

  // The "Trace" span's times, one for each frame the profiler has published since the warm-up
  struct TraceTimes {
    uint64_t lastFrame = s_warmupFrames;
    std::vector<double> milliseconds;
  };

  glm::vec3 parsePosition(const std::string& text)
  {
    const size_t first = text.find(',');
    const size_t second = text.find(',', first + 1);

    if (first == std::string::npos || second == std::string::npos)
    {
      throw std::invalid_argument("--camera needs X,Y,Z");
    }

    return { std::stof(text.substr(0, first)),
             std::stof(text.substr(first + 1, second - first - 1)),
             std::stof(text.substr(second + 1)) };
  }

  // The argument after the flag at argv[i], which i is left on
  std::string flagValue(const int argc,
                        char** argv,
                        int& i)
  {
    if (i + 1 >= argc)
    {
      throw std::invalid_argument(std::string(argv[i]) + " needs a value");
    }

    return argv[++i];
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (flag == "--raster") options.raster = true;
      else if (flag == "--main-window") options.mainWindow = true;
      else if (flag == "--slide") options.slide = true;
      else if (flag == "--camera") options.camera = parsePosition(flagValue(argc, argv, i));
      else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(flagValue(argc, argv, i)));
      else if (flag != "--scene" || flagValue(argc, argv, i) != "checker")
      {
        throw std::invalid_argument("usage: rayTracing [--scene checker] [--raster] [--main-window] [--camera X,Y,Z] "
                                    "[--slide] [--frames N]");
      }
    }

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Ray Tracing",
        .closeOnEscape = true
      },
      .imGui {
        .useDockspace = !options.mainWindow
      },
      // A GPU held to the display rate may lower its clocks, which would skew the trace time --frames prints
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = options.frames > 0 ? vke::PresentMode::mailbox : vke::PresentMode::fifo
      }
    };
  }

  // A rectangle from its corners, counter-clockwise seen from the side its normal points to
  std::shared_ptr<vke::Model> createQuad(vke::AssetManager& assets,
                                         const std::array<glm::vec3, 4>& corners,
                                         const glm::vec3 normal,
                                         const std::array<glm::vec2, 4>& texCoords)
  {
    std::array<vke::Vertex, 4> vertices {};

    for (size_t i = 0; i < vertices.size(); ++i)
    {
      vertices[i] = { .pos = corners[i], .normal = normal, .texCoord = texCoords[i] };
    }

    constexpr std::array<uint32_t, 6> indices { 0, 1, 2, 0, 2, 3 };

    return assets.createModel(vertices, indices);
  }

  std::shared_ptr<vke::RenderObject> createFloor(vke::AssetManager& assets)
  {
    constexpr std::array<glm::vec3, 4> corners {{
      { -100.0f, 0.0f, -20.0f }, { -100.0f, 0.0f, 180.0f }, { 100.0f, 0.0f, 180.0f }, { 100.0f, 0.0f, -20.0f }
    }};
    std::array<glm::vec2, 4> texCoords {};

    for (size_t i = 0; i < corners.size(); ++i)
    {
      texCoords[i] = glm::vec2(corners[i].x, corners[i].z) / s_textureSize;
    }

    return assets.loadRenderObject(assets.loadTexture("assets/textures/checker.png"),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   createQuad(assets, corners, { 0.0f, 1.0f, 0.0f }, texCoords));
  }

  std::shared_ptr<vke::RenderObject> createMirror(vke::AssetManager& assets)
  {
    constexpr std::array<glm::vec3, 4> corners {{
      { -5.0f, 0.0f, 10.0f }, { -5.0f, 3.0f, 10.0f }, { 5.0f, 3.0f, 10.0f }, { 5.0f, 0.0f, 10.0f }
    }};

    auto mirror = assets.loadRenderObject(assets.loadTexture("assets/textures/white.png"),
                                          assets.loadTexture("assets/textures/blank_specular.png"),
                                          createQuad(assets, corners, { 0.0f, 0.0f, -1.0f }, {}));
    mirror->setReflectivity(1.0f);

    return mirror;
  }

  Scene createScene(const vke::VulkanEngine& renderer)
  {
    const auto assets = renderer.getAssetManager();

    // Ambient only, so the floor is lit evenly and any variation in the image is the texture's
    return {
      .objects = { createFloor(*assets), createMirror(*assets) },
      .light = renderer.getLightingManager()->createDirectionalLight({ 0.2f, -1.0f, 0.3f }, { 1.0f, 1.0f, 1.0f },
                                                                     1.0f, 0.0f, 0.0f)
    };
  }

  // Looking along +z, a little below the horizon
  void placeCamera(vke::View& view,
                   const glm::vec3 position)
  {
    const glm::vec3 direction = glm::normalize(glm::vec3(0.0f, -0.1f, 1.0f));

    view.setCameraParameters(position, glm::lookAt(position, position + direction, { 0.0f, 1.0f, 0.0f }));
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (const auto& object : scene.objects)
    {
      r3d->renderObject(object, vke::PipelineType::object);
    }

    renderer.getLightingManager()->renderLight(scene.light);
  }

  void recordTraceTime(const vke::VulkanEngine& renderer,
                       TraceTimes& times)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    if (statistics.frameNumber <= times.lastFrame)
    {
      return;
    }

    times.lastFrame = statistics.frameNumber;

    for (const auto& span : statistics.gpu.spans)
    {
      if (span.name == "Trace")
      {
        times.milliseconds.push_back(span.durationMilliseconds);
      }
    }
  }

  void printTraceTimes(std::vector<double>& values)
  {
    if (values.empty())
    {
      std::cout << "no Trace span timed (raster, too few frames, or no GPU timing)\n";
      return;
    }

    std::ranges::sort(values);

    const double mean = std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
    const double median = 0.5 * (values[(values.size() - 1) / 2] + values[values.size() / 2]);

    std::cout << "Trace over " << values.size() << " frames: mean " << mean << " ms, median " << median << " ms\n";
  }

  void run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = options.mainWindow ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow
    }));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    // The grid's lines would cover the floor
    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    const Scene scene = createScene(renderer);
    TraceTimes times;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      // The dock tree is built by the first frame
      if (frame == 1 && !options.mainWindow)
      {
        renderer.getImGuiInstance()->dockCenter("Scene View");
      }

      const float steps = options.slide ? static_cast<float>(frame) : 0.0f;
      placeCamera(*view, options.camera + steps * glm::vec3(0.002f, 0.0f, 0.01f));
      submitScene(renderer, scene);
      renderer.render();
      recordTraceTime(renderer, times);
    }

    if (options.frames > 0)
    {
      printTraceTimes(times.milliseconds);
    }
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    run(parseOptions(argc, argv));
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
