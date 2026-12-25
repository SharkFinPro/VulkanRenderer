// Many shadow casting point and spot lights over a grid of cubes: how much memory they take and how many shadow maps a
// frame draws. --point-lights N (default 100), --spot-lights N (default 0), --directional-lights N (default 0), --raster
// turns ray tracing off, --camera-x F moves the fixed camera and its target along x, --reverse submits the lights in
// reverse order. --no-shadows makes the lights cast none, --shadow-maps N limits the maps of each type, --late-shadow-maps
// N sets that limit halfway through the frames, --toggle-shadows N switches the shadows every N frames. --frames N runs N
// frames, prints the numbers and exits non-zero when a frame drew more shadow maps than the limit allows, or in raster
// fewer than it should.
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/lighting/lights/Light.h>
#include <source/components/lighting/lights/SpotLight.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/PresentMode.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

  constexpr size_t sampledFrames = 60;
  constexpr uint32_t warmUpFrames = 60;

  constexpr float areaSize = 80.0f;
  constexpr int cubesPerSide = 8;

  struct Options {
    uint32_t pointLights = 100;
    uint32_t spotLights = 0;
    uint32_t directionalLights = 0;
    uint32_t frames = 0;
    float cameraX = 0.0f;
    uint32_t shadowMaps = 16;
    std::optional<uint32_t> lateShadowMaps;
    uint32_t toggleShadows = 0;
    bool noShadows = false;
    bool raster = false;
    bool reverse = false;
  };

  // The last frames the profiler published
  struct Samples {
    uint64_t lastFrame = 0;
    bool gpuAvailable = false;
    std::vector<uint32_t> pointMaps;
    std::vector<uint32_t> spotMaps;
    std::vector<double> shadowMilliseconds;
  };

  struct Scene {
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::vector<std::shared_ptr<vke::Light>> lights;
  };

  uint32_t parseCount(const int argc,
                      char** argv,
                      int& i,
                      const uint32_t minimum)
  {
    const std::string flag = argv[i];
    const std::string_view text = i + 1 < argc ? argv[++i] : "";
    uint32_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);

    if (text.empty() || result.ec != std::errc() || result.ptr != text.data() + text.size() || value < minimum)
    {
      throw std::invalid_argument(flag + " needs a whole number of at least " + std::to_string(minimum));
    }

    return value;
  }

  float parseNumber(const int argc,
                    char** argv,
                    int& i)
  {
    const std::string flag = argv[i];
    const std::string text = i + 1 < argc ? argv[++i] : "";
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);

    if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(value))
    {
      throw std::invalid_argument(flag + " needs a number");
    }

    return value;
  }

  // The flags without a value
  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    options.raster = options.raster || flag == "--raster";
    options.reverse = options.reverse || flag == "--reverse";
    options.noShadows = options.noShadows || flag == "--no-shadows";

    return flag == "--raster" || flag == "--reverse" || flag == "--no-shadows";
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (flag == "--point-lights")
      {
        options.pointLights = parseCount(argc, argv, i, 0);
      }
      else if (flag == "--spot-lights")
      {
        options.spotLights = parseCount(argc, argv, i, 0);
      }
      else if (flag == "--directional-lights")
      {
        options.directionalLights = parseCount(argc, argv, i, 0);
      }
      else if (flag == "--shadow-maps")
      {
        options.shadowMaps = parseCount(argc, argv, i, 0);
      }
      else if (flag == "--late-shadow-maps")
      {
        options.lateShadowMaps = parseCount(argc, argv, i, 0);
      }
      else if (flag == "--toggle-shadows")
      {
        options.toggleShadows = parseCount(argc, argv, i, 1);
      }
      else if (flag == "--frames")
      {
        options.frames = parseCount(argc, argv, i, 1);
      }
      else if (flag == "--camera-x")
      {
        options.cameraX = parseNumber(argc, argv, i);
      }
      else if (!parseSwitch(flag, options))
      {
        throw std::invalid_argument("unknown argument " + std::string(flag));
      }
    }

    return options;
  }

  // A ground slab just under the engine's grid and a grid of cubes standing on it (-y is down)
  std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer)
  {
    const auto assets = renderer.getAssetManager();
    const auto texture = assets->loadTexture("assets/textures/white.png");
    const auto specularMap = assets->loadTexture("assets/textures/blank_specular.png");
    // 20 x 2 x 20 units at scale 1
    const auto model = assets->loadModel("assets/models/square.glb");

    const auto ground = assets->loadRenderObject(texture, specularMap, model);
    ground->setPosition({ 0.0f, -1.1f, 0.0f });
    ground->setScale({ 5.0f, 1.0f, 5.0f });

    std::vector<std::shared_ptr<vke::RenderObject>> objects { ground };

    constexpr float spacing = areaSize / cubesPerSide;
    constexpr float origin = (cubesPerSide - 1) * spacing * 0.5f;

    for (int i = 0; i < cubesPerSide * cubesPerSide; ++i)
    {
      const auto cube = assets->loadRenderObject(texture, specularMap, model);
      cube->setPosition({ static_cast<float>(i % cubesPerSide) * spacing - origin, 1.4f,
                          static_cast<float>(i / cubesPerSide) * spacing - origin });
      cube->setScale({ 0.15f, 1.5f, 0.15f });
      objects.push_back(cube);
    }

    return objects;
  }

  glm::vec3 lightColor(const uint32_t index)
  {
    const float hue = static_cast<float>(index) * 0.618f * 6.283f;

    return { 0.6f + 0.4f * std::cos(hue), 0.6f + 0.4f * std::cos(hue - 2.094f), 0.6f + 0.4f * std::cos(hue + 2.094f) };
  }

  // Dim lights, each a little brighter than the one before and from another side
  void addDirectionalLights(vke::LightingManager& lighting,
                            const uint32_t count,
                            std::vector<std::shared_ptr<vke::Light>>& lights)
  {
    for (uint32_t i = 0; i < count; ++i)
    {
      const float angle = static_cast<float>(i) * 2.4f;
      const glm::vec3 direction(std::cos(angle), 1.0f, std::sin(angle));

      lights.push_back(lighting.createDirectionalLight(direction, lightColor(i), 0.0f,
                                                       0.05f + 0.02f * static_cast<float>(i), 0.0f));
    }
  }

  // The point lights first, then the spot lights (which point down), on one grid over the cubes, then the directional ones
  std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer,
                                                        const Options& options)
  {
    const auto lighting = renderer.getLightingManager();
    const uint32_t total = options.pointLights + options.spotLights;
    const auto side = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(total))));
    const float spacing = areaSize / static_cast<float>(std::max(side, 1u));

    std::vector<std::shared_ptr<vke::Light>> lights;

    for (uint32_t i = 0; i < total; ++i)
    {
      const glm::vec3 position((static_cast<float>(i % side) + 0.5f) * spacing - areaSize * 0.5f, 6.0f,
                               (static_cast<float>(i / side) + 0.5f) * spacing - areaSize * 0.5f);

      const auto light = i < options.pointLights
        ? lighting->createPointLight(position, lightColor(i), 0.0f, 24.0f, 6.0f)
        : lighting->createSpotLight(position, lightColor(i), 0.0f, 36.0f, 6.0f);

      light->setRange(12.0f);

      if (const auto spot = std::dynamic_pointer_cast<vke::SpotLight>(light))
      {
        spot->setConeAngle(35.0f);
      }

      lights.push_back(light);
    }

    addDirectionalLights(*lighting, options.directionalLights, lights);

    if (options.reverse)
    {
      std::ranges::reverse(lights);
    }

    for (const auto& light : lights)
    {
      light->setCastsShadows(!options.noShadows);
    }

    return lights;
  }

  std::shared_ptr<vke::View> createSceneView(const vke::VulkanEngine& renderer,
                                             const float cameraX)
  {
    // No camera drives it, so input cannot move it and two runs are comparable
    auto view = renderer.getRenderingManager()->createView({ .name = "Scene View" });
    const glm::vec3 position(cameraX, 55.0f, -75.0f);
    const glm::vec3 target(cameraX, 0.0f, 0.0f);
    view->setCameraParameters(position, glm::lookAt(position, target, glm::vec3(0.0f, 1.0f, 0.0f)));

    return view;
  }

  void renderFrame(vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (const auto& object : scene.objects)
    {
      r3d->renderObject(object, vke::PipelineType::object);
    }

    for (const auto& light : scene.lights)
    {
      renderer.getLightingManager()->renderLight(light);
    }

    renderer.render();
  }

  // Statistics arrive a few frames late, so the first ones after the lights are made still describe frames without them
  void record(const vke::FrameStatistics& statistics,
              const uint32_t lights,
              Samples& samples)
  {
    if (statistics.frameNumber == samples.lastFrame || statistics.resources.lights < lights)
    {
      return;
    }

    samples.lastFrame = statistics.frameNumber;
    samples.gpuAvailable = statistics.gpu.available;

    uint32_t pointMaps = 0;
    uint32_t spotMaps = 0;
    double milliseconds = 0.0;

    for (const vke::TimingSpan& span : statistics.gpu.spans)
    {
      pointMaps += span.name == "Point light shadow map" ? 1 : 0;
      spotMaps += span.name == "Spot light shadow map" ? 1 : 0;
      milliseconds += span.name == "Shadow maps" ? span.durationMilliseconds : 0.0;
    }

    const size_t slot = samples.pointMaps.size() < sampledFrames ? samples.pointMaps.size()
                                                                  : statistics.frameNumber % sampledFrames;

    if (slot == samples.pointMaps.size())
    {
      samples.pointMaps.emplace_back();
      samples.spotMaps.emplace_back();
      samples.shadowMilliseconds.emplace_back();
    }

    samples.pointMaps[slot] = pointMaps;
    samples.spotMaps[slot] = spotMaps;
    samples.shadowMilliseconds[slot] = milliseconds;
  }

  template <typename T>
  T median(std::vector<T> values)
  {
    if (values.empty())
    {
      return {};
    }

    std::ranges::sort(values);

    return values[values.size() / 2];
  }

  double megabytes(const uint64_t bytes)
  {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
  }

  vke::ShadowMapLimits limitsOf(const uint32_t maps)
  {
    return { .pointLights = maps, .spotLights = maps, .directionalLights = std::min(maps, 4u) };
  }

  // Ray tracing draws no shadow maps and shadows that are switched come and go, so only a steady raster run must reach
  // the limit
  bool countIsRight(const uint32_t drawn,
                    const uint32_t lights,
                    const Options& options)
  {
    const uint32_t most = options.noShadows ? 0 : std::min(options.lateShadowMaps.value_or(options.shadowMaps), lights);

    return drawn <= most && (!options.raster || options.toggleShadows > 0 || drawn == most);
  }

  // The frames after the first ones, which make the pipelines' and views' resources
  void reportFrameTimes(std::vector<double> milliseconds)
  {
    if (milliseconds.empty())
    {
      return;
    }

    std::ranges::sort(milliseconds);
    std::cout << "Frame time on the CPU: median " << milliseconds[milliseconds.size() / 2] << " ms, longest "
              << milliseconds.back() << " ms\n";
  }

  bool report(const Options& options,
              const Samples& samples,
              const uint64_t bytesBefore,
              const uint64_t bytesAfter)
  {
    std::cout << "Device local memory before the lights: " << megabytes(bytesBefore) << " MiB, at the end: "
              << megabytes(bytesAfter) << " MiB\n"
              << "Lights: " << options.pointLights << " point, " << options.spotLights << " spot, "
              << options.directionalLights << " directional\n";

    if (samples.pointMaps.empty())
    {
      std::cout << "FAIL: no frame with the lights finished; run more --frames\n";
      return false;
    }

    if (!samples.gpuAvailable)
    {
      std::cout << "GPU timing is not available; the shadow map counts are not checked\n";
      return true;
    }

    const uint32_t pointMaps = median(samples.pointMaps);
    const uint32_t spotMaps = median(samples.spotMaps);

    std::cout << "Shadow maps drawn: " << pointMaps << " point, " << spotMaps << " spot, "
              << median(samples.shadowMilliseconds) << " ms\n";

    const bool passed = countIsRight(pointMaps, options.pointLights, options) &&
                        countIsRight(spotMaps, options.spotLights, options);

    if (!passed)
    {
      std::cout << "FAIL: point and spot lights must each draw at most their limit of maps, and in raster "
                   "one per light up to that\n";
    }

    return passed;
  }

  bool run(const Options& options)
  {
    vke::VulkanEngine renderer(vke::EngineConfig {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Many Lights",
        .closeOnEscape = true
      },
      // A detached window would change what is rendered between runs
      .imGui {
        .detachableWindows = false
      },
      // Vsync would hold the timings to the display rate
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = vke::PresentMode::mailbox,
        .shadowMapLimits = limitsOf(options.shadowMaps)
      }
    });

    const auto view = createSceneView(renderer, options.cameraX);
    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto profiler = renderer.getRenderingManager()->getProfiler();
    Scene scene { .objects = createObjects(renderer), .lights = {} };
    Samples samples;
    uint64_t bytesBefore = 0;
    std::vector<double> frameTimes;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      // A window docks once the dockspace has its first layout
      if (frame == 1)
      {
        renderer.getImGuiInstance()->dockCenter("Scene View");
      }

      // The first published frame holds the memory in use without any light
      if (scene.lights.empty() && profiler->getFrameStatistics().frameNumber > 0)
      {
        bytesBefore = profiler->getFrameStatistics().memory.deviceLocalUsageBytes;
        scene.lights = createLights(renderer, options);
      }

      if (options.lateShadowMaps && frame == options.frames / 2)
      {
        renderer.getLightingManager()->setShadowMapLimits(limitsOf(*options.lateShadowMaps));
      }

      if (options.toggleShadows > 0 && frame % options.toggleShadows == 0)
      {
        for (const auto& light : scene.lights)
        {
          light->setCastsShadows(!light->castsShadows());
        }
      }

      const auto start = std::chrono::steady_clock::now();
      renderFrame(renderer, scene);

      if (options.frames > 0 && frame >= warmUpFrames)
      {
        frameTimes.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
      }

      record(profiler->getFrameStatistics(),
             options.pointLights + options.spotLights + options.directionalLights, samples);
    }

    reportFrameTimes(std::move(frameTimes));

    return options.frames == 0 ||
           report(options, samples, bytesBefore, profiler->getFrameStatistics().memory.deviceLocalUsageBytes);
  }

} // namespace

int main(const int argc,
         char** argv)
{
  try
  {
    return run(parseOptions(argc, argv)) ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
}
