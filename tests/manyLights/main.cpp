// Many shadow casting point and spot lights over a grid of cubes: how much memory they take and how many shadow maps a
// frame draws. --point-lights N (default 100), --spot-lights N (default 0), --directional-lights N (default 0): every
// one of them is lit, a thousand as well as ten. --raster turns ray tracing off, --camera-x F moves the fixed camera
// and its target along x, --inside puts it in the middle of the lights at head height, looking along +z, so that about
// half of them are behind it, --reverse submits the lights in reverse order. --no-shadows makes the lights cast none,
// --shadow-maps N sets the limit of maps of each type (at most 4 for directional lights), --late-shadow-maps N sets
// that limit halfway through the frames, --toggle-shadows N switches the shadows every N frames, --growing submits one
// light, then each frame a hundredth of them (at least one) more up to all of them and back, again and again, so the
// light buffers grow with frames in flight. --light-range R sets the range of point and spot lights (default 12, 0 for
// none), --light-height H the height they hover at (default 6; lower, with a short range, they overlap little),
// --intensity F scales how bright they are, --moving circles them by frame index, --overdraw N hides N slabs under the
// ground, drawn before it, so raster shades its pixels up to N + 1 times (they cast shadows too, so compare the scene
// time, or add --no-shadows). --frames N runs N frames, prints the numbers, GPU times included, and exits non-zero when
// a frame drew more shadow maps than the limit allows, or in raster fewer than it should (with --inside, where lights
// out of view get no map, none at all; with --camera-x or --growing there is no lower bound). --debug-view
// lightTiles|lightTilesWalked shows the view's light tiles (PostDebugView) and adds their pass's CPU time. --forward
// shades the view forward instead of deferred, whose G-buffer and lighting passes are in the GPU times. --view-size WxH
// renders the view at that many pixels, however large the window is, and --taa turns temporal anti-aliasing on.
// --msaa auto|off|2|4|8 sets the scene pass's samples.
// --shadow-size N, --max-cascades N, --shadow-samples 1|4|16 and --min-caster-texels F set the shadow quality, and
// --no-specular leaves the highlights out.
#include "../common/multisampling.h"
#include "../common/shading.h"
#include "../common/shadowQuality.h"
#include "../common/testConfig.h"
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
#include <array>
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

  constexpr float orbitRadius = 2.0f;
  constexpr float orbitStep = 0.05f; // Radians per frame

  // GPU spans whose times are printed
  constexpr std::array<std::string_view, 8> timedSpans { "Shadow maps", "Scene", "Trace", "Directional shadow maps",
                                                         "Light tiles", "Velocity", "G-buffer", "Deferred lighting" };

  struct Options {
    uint32_t pointLights = 100;
    uint32_t spotLights = 0;
    uint32_t directionalLights = 0;
    uint32_t frames = 0;
    float cameraX = 0.0f;
    bool inside = false;
    uint32_t shadowMaps = 16;
    std::optional<uint32_t> lateShadowMaps;
    uint32_t toggleShadows = 0;
    float lightRange = 12.0f;
    float lightHeight = 6.0f;
    float intensity = 1.0f;
    uint32_t overdraw = 0;
    bool moving = false;
    bool growing = false;
    bool noShadows = false;
    bool raster = false;
    bool reverse = false;
    vke::ViewShading shading = vke::ViewShading::deferred;
    vke::PostDebugView debugView = vke::PostDebugView::none;
    bool taa = false;
    vke::ShadowQuality shadowQuality;
    vke::LightingDetail lightingDetail = vke::LightingDetail::full;
    // 0 for the size of the dockspace
    uint32_t viewWidth = 0;
    uint32_t viewHeight = 0;
    MultisamplingFlags multisampling;
  };

  struct FrameSample {
    uint32_t pointMaps = 0;
    uint32_t spotMaps = 0;
    double gpuMilliseconds = 0.0;
    double tileCpuMilliseconds = 0.0;
    std::array<double, timedSpans.size()> spanMilliseconds {};
    std::array<bool, timedSpans.size()> spanRan {};
  };

  // The last frames the profiler published
  struct Samples {
    uint64_t lastFrame = 0;
    bool gpuAvailable = false;
    std::vector<FrameSample> frames;
  };

  struct Orbit {
    std::shared_ptr<vke::Light> light;
    glm::vec3 center;
  };

  struct Scene {
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::vector<std::shared_ptr<vke::Light>> lights;
    std::vector<Orbit> orbits; // The point and spot lights and their places on the grid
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

  vke::PostDebugView parseDebugView(const int argc,
                                    char** argv,
                                    int& i)
  {
    const std::string_view text = i + 1 < argc ? argv[++i] : "";

    if (text == "lightTiles")
    {
      return vke::PostDebugView::lightTiles;
    }

    if (text == "lightTilesWalked")
    {
      return vke::PostDebugView::lightTilesWalked;
    }

    throw std::invalid_argument("--debug-view needs lightTiles or lightTilesWalked");
  }

  // The flags without a value
  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    options.raster = options.raster || flag == "--raster";
    options.reverse = options.reverse || flag == "--reverse";
    options.noShadows = options.noShadows || flag == "--no-shadows";
    options.moving = options.moving || flag == "--moving";
    options.growing = options.growing || flag == "--growing";
    options.inside = options.inside || flag == "--inside";
    options.taa = options.taa || flag == "--taa";

    return flag == "--taa" || flag == "--raster" || flag == "--reverse" || flag == "--no-shadows" ||
           flag == "--moving" || flag == "--inside" || flag == "--growing";
  }

  bool parseSceneCount(const int argc,
                       char** argv,
                       int& i,
                       Options& options)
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
    else if (flag == "--overdraw")
    {
      options.overdraw = parseCount(argc, argv, i, 0);
    }
    else
    {
      return false;
    }

    return true;
  }

  bool parseRunCount(const int argc,
                     char** argv,
                     int& i,
                     Options& options)
  {
    const std::string_view flag = argv[i];

    if (flag == "--shadow-maps")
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
    else
    {
      return false;
    }

    return true;
  }

  float parseAtLeastZero(const int argc,
                         char** argv,
                         int& i)
  {
    const std::string flag = argv[i];
    const float value = parseNumber(argc, argv, i);

    if (value < 0.0f)
    {
      throw std::invalid_argument(flag + " needs a number of at least 0");
    }

    return value;
  }

  bool parseMeasure(const int argc,
                    char** argv,
                    int& i,
                    Options& options)
  {
    const std::string_view flag = argv[i];

    if (flag == "--debug-view")
    {
      options.debugView = parseDebugView(argc, argv, i);
    }
    else if (flag == "--camera-x")
    {
      options.cameraX = parseNumber(argc, argv, i);
    }
    else if (flag == "--light-range")
    {
      options.lightRange = parseAtLeastZero(argc, argv, i);
    }
    else if (flag == "--light-height")
    {
      options.lightHeight = parseNumber(argc, argv, i);
    }
    else if (flag == "--intensity")
    {
      options.intensity = parseAtLeastZero(argc, argv, i);
    }
    else
    {
      return false;
    }

    return true;
  }

  uint32_t parsePixels(const std::string_view text)
  {
    uint32_t pixels = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), pixels);

    if (result.ec != std::errc() || result.ptr != text.data() + text.size() || pixels == 0)
    {
      throw std::invalid_argument("--view-size needs a size in pixels, as in 1920x1080");
    }

    return pixels;
  }

  // --view-size WxH
  bool parseViewSize(const int argc,
                     char** argv,
                     int& i,
                     Options& options)
  {
    if (std::string_view(argv[i]) != "--view-size")
    {
      return false;
    }

    const std::string_view text = i + 1 < argc ? argv[++i] : "";
    const size_t cross = std::min(text.find('x'), text.size());

    options.viewWidth = parsePixels(text.substr(0, cross));
    options.viewHeight = parsePixels(text.substr(std::min(cross + 1, text.size())));

    return true;
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (!parseSceneCount(argc, argv, i, options) && !parseRunCount(argc, argv, i, options) &&
          !parseMeasure(argc, argv, i, options) && !parseSwitch(flag, options) &&
          !parseShadingFlag(flag, options.shading) && !parseViewSize(argc, argv, i, options) &&
          !parseMultisamplingFlag(argc, argv, i, options.multisampling) &&
          !parseShadowQualityFlag(argc, argv, i, options.shadowQuality, options.lightingDetail))
      {
        throw std::invalid_argument("unknown argument " + std::string(flag));
      }
    }

    return options;
  }

  // Thin slabs within 1 unit under the ground, lowest first. They are inset so the ground hides them from the camera.
  void addOverdrawSlabs(vke::AssetManager& assets,
                        const std::shared_ptr<vke::Texture2D>& texture,
                        const std::shared_ptr<vke::Texture2D>& specularMap,
                        const std::shared_ptr<vke::Model>& model,
                        const uint32_t count,
                        std::vector<std::shared_ptr<vke::RenderObject>>& objects)
  {
    const float step = 1.0f / static_cast<float>(std::max(count, 1u));

    for (uint32_t i = 0; i < count; ++i)
    {
      const auto slab = assets.loadRenderObject(texture, specularMap, model);
      const float top = -2.1f - (static_cast<float>(count - i) - 0.5f) * step;
      slab->setPosition({ 0.0f, top - step * 0.25f, 0.0f });
      slab->setScale({ 4.9f, step * 0.25f, 4.9f });
      objects.push_back(slab);
    }
  }

  // A ground slab just under the engine's grid and a grid of cubes standing on it (-y is down). The overdraw slabs come
  // first, since draws that share a model and material keep their submission order.
  std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer,
                                                                const uint32_t overdraw)
  {
    const auto assets = renderer.getAssetManager();
    const auto texture = assets->loadTexture("assets/textures/white.png");
    const auto specularMap = assets->loadTexture("assets/textures/blank_specular.png");
    // 20 x 2 x 20 units at scale 1
    const auto model = assets->loadModel("assets/models/square.glb");

    const auto ground = assets->loadRenderObject(texture, specularMap, model);
    ground->setPosition({ 0.0f, -1.1f, 0.0f });
    ground->setScale({ 5.0f, 1.0f, 5.0f });

    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    addOverdrawSlabs(*assets, texture, specularMap, model, overdraw, objects);
    objects.push_back(ground);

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
                            const Options& options,
                            std::vector<std::shared_ptr<vke::Light>>& lights)
  {
    for (uint32_t i = 0; i < options.directionalLights; ++i)
    {
      const float angle = static_cast<float>(i) * 2.4f;
      const glm::vec3 direction(std::cos(angle), -1.0f, std::sin(angle));

      lights.push_back(lighting.createDirectionalLight(direction, lightColor(i), 0.0f,
                                                       (0.004f + 0.0025f * static_cast<float>(i)) * options.intensity,
                                                       0.0f));
    }
  }

  // The point lights first, then the spot lights (which point down), on one grid over the cubes, then the directional ones
  void createLights(const vke::VulkanEngine& renderer,
                    const Options& options,
                    Scene& scene)
  {
    const auto lighting = renderer.getLightingManager();
    const uint32_t total = options.pointLights + options.spotLights;
    const auto side = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(total))));
    const float spacing = areaSize / static_cast<float>(std::max(side, 1u));

    for (uint32_t i = 0; i < total; ++i)
    {
      const glm::vec3 position((static_cast<float>(i % side) + 0.5f) * spacing - areaSize * 0.5f, options.lightHeight,
                               (static_cast<float>(i / side) + 0.5f) * spacing - areaSize * 0.5f);

      const auto light = i < options.pointLights
        ? lighting->createPointLight(position, lightColor(i), 0.0f, 11.0f * options.intensity,
                                     2.7f * options.intensity)
        : lighting->createSpotLight(position, lightColor(i), 0.0f, 16.5f * options.intensity,
                                    2.7f * options.intensity);

      light->setRange(options.lightRange);

      if (const auto spot = std::dynamic_pointer_cast<vke::SpotLight>(light))
      {
        spot->setConeAngle(35.0f);
      }

      scene.lights.push_back(light);
      scene.orbits.push_back({ light, position });
    }

    addDirectionalLights(*lighting, options, scene.lights);

    if (options.reverse)
    {
      std::ranges::reverse(scene.lights);
    }

    for (const auto& light : scene.lights)
    {
      light->setCastsShadows(!options.noShadows);
    }
  }

  // Circles each point and spot light around its place, by frame and light index only, so runs repeat
  void moveLights(const Scene& scene,
                  const uint32_t frame)
  {
    for (size_t i = 0; i < scene.orbits.size(); ++i)
    {
      const float angle = static_cast<float>(frame) * orbitStep + static_cast<float>(i) * 2.4f;
      const glm::vec3 offset(std::cos(angle) * orbitRadius, 0.0f, std::sin(angle) * orbitRadius);

      scene.orbits[i].light->setPosition(scene.orbits[i].center + offset);
    }
  }

  std::shared_ptr<vke::View> createSceneView(const vke::VulkanEngine& renderer,
                                             const Options& options)
  {
    // No camera drives it, so input cannot move it and two runs are comparable
    auto view = renderer.getRenderingManager()->createView(testView({ .name = "Scene View" }));
    // -y is down; head height is just under the lights
    const glm::vec3 position(options.cameraX, options.inside ? 3.0f : 55.0f, options.inside ? 0.0f : -75.0f);
    const glm::vec3 target(options.cameraX, options.inside ? 3.0f : 0.0f, options.inside ? 10.0f : 0.0f);
    view->setCameraParameters(position, glm::lookAt(position, target, glm::vec3(0.0f, 1.0f, 0.0f)));
    view->setPostProcessSettings({ .taa = { .enabled = options.taa }, .debugView = options.debugView,
                                  .dither = testDithers() });
    view->setShading(options.shading);

    return view;
  }

  // The view's window docks, or with --view-size floats at the size that gives its image that many pixels. Called
  // before each frame; the first one makes the window.
  void placeView(const vke::VulkanEngine& renderer,
                 const Options& options,
                 const uint32_t frame)
  {
    if (options.viewWidth == 0)
    {
      // A window docks once the dockspace has its first layout
      if (frame == 1)
      {
        renderer.getImGuiInstance()->dockCenter("Scene View");
      }

      return;
    }

    if (frame == 0)
    {
      // This size is not a layout to keep for the next run
      ImGui::GetIO().IniFilename = nullptr;
      return;
    }

    const ImVec2 padding = ImGui::GetStyle().WindowPadding;
    // ImGui's units are points where the window system scales coordinates; the view covers their pixels
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const ImVec2 size(static_cast<float>(options.viewWidth) / scale.x,
                      static_cast<float>(options.viewHeight) / scale.y);

    // The layout a run before this one saved can hold the window collapsed
    ImGui::SetWindowCollapsed("Scene View", false);
    ImGui::SetWindowSize("Scene View", ImVec2(size.x + 2.0f * padding.x,
                                              size.y + 2.0f * padding.y + ImGui::GetFrameHeight()));
  }

  // All the lights, or with --growing from 1 up to all of them and back
  size_t submittedLights(const Options& options,
                         const size_t lights,
                         const uint32_t frame)
  {
    if (!options.growing || lights < 2)
    {
      return lights;
    }

    const size_t top = lights - 1;
    const size_t stride = std::max<size_t>(lights / 100, 1);
    const size_t step = frame * stride % (2 * top);

    return 1 + std::min(step, 2 * top - step);
  }

  void renderFrame(vke::VulkanEngine& renderer,
                   const Scene& scene,
                   const size_t submitted)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (const auto& object : scene.objects)
    {
      r3d->renderObject(object, vke::PipelineType::object);
    }

    for (size_t i = 0; i < submitted; ++i)
    {
      renderer.getLightingManager()->renderLight(scene.lights[i]);
    }

    renderer.render();
  }

  FrameSample sampleOf(const vke::FrameStatistics& statistics)
  {
    FrameSample sample { .gpuMilliseconds = statistics.gpu.frameMilliseconds };

    for (const vke::TimingSpan& span : statistics.cpu.spans)
    {
      sample.tileCpuMilliseconds += span.name == "Light tiles" ? span.durationMilliseconds : 0.0;
    }

    for (const vke::TimingSpan& span : statistics.gpu.spans)
    {
      sample.pointMaps += span.name == "Point light shadow map" ? 1 : 0;
      sample.spotMaps += span.name == "Spot light shadow map" ? 1 : 0;

      for (size_t i = 0; i < timedSpans.size(); ++i)
      {
        if (span.name == timedSpans[i])
        {
          sample.spanMilliseconds[i] += span.durationMilliseconds;
          sample.spanRan[i] = true;
        }
      }
    }

    return sample;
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

    if (samples.frames.size() < sampledFrames)
    {
      samples.frames.push_back(sampleOf(statistics));
    }
    else
    {
      samples.frames[statistics.frameNumber % sampledFrames] = sampleOf(statistics);
    }
  }

  // The median of what value reads from each sampled frame
  template <typename Value>
  auto median(const std::vector<FrameSample>& frames,
              const Value value)
  {
    std::vector<decltype(value(frames.front()))> values;
    values.reserve(frames.size());

    for (const FrameSample& frame : frames)
    {
      values.push_back(value(frame));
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
  // the limit. Lights out of view have none, so with the camera moved it must only draw some, or none when moved aside.
  bool countIsRight(const uint32_t drawn,
                    const uint32_t lights,
                    const Options& options)
  {
    const uint32_t most = options.noShadows ? 0 : std::min(options.lateShadowMaps.value_or(options.shadowMaps), lights);

    const bool allInView = !options.inside && options.cameraX == 0.0f;
    const bool enough = allInView ? drawn == most : drawn > 0 || most == 0 || !options.inside;

    const bool steady = options.toggleShadows == 0 && !options.growing;

    return drawn <= most && (!options.raster || !steady || enough);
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

  void reportGpuTimes(const std::vector<FrameSample>& frames)
  {
    std::cout << "GPU time: frame " << median(frames, [](const FrameSample& f) { return f.gpuMilliseconds; }) << " ms";

    for (size_t i = 0; i < timedSpans.size(); ++i)
    {
      if (std::ranges::any_of(frames, [i](const FrameSample& f) { return f.spanRan[i]; }))
      {
        std::cout << ", " << timedSpans[i] << ' '
                  << median(frames, [i](const FrameSample& f) { return f.spanMilliseconds[i]; }) << " ms";
      }
    }

    std::cout << '\n';

    const double tileCpu = median(frames, [](const FrameSample& f) { return f.tileCpuMilliseconds; });

    if (tileCpu > 0.0)
    {
      std::cout << "Light tiles on the CPU: " << tileCpu << " ms\n";
    }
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

    if (samples.frames.empty())
    {
      std::cout << "FAIL: no frame with the lights finished; run more --frames\n";
      return false;
    }

    if (!samples.gpuAvailable)
    {
      std::cout << "GPU timing is not available; the shadow map counts are not checked\n";
      return true;
    }

    const uint32_t pointMaps = median(samples.frames, [](const FrameSample& f) { return f.pointMaps; });
    const uint32_t spotMaps = median(samples.frames, [](const FrameSample& f) { return f.spotMaps; });
    // "Shadow maps" leads timedSpans
    const double shadowMilliseconds =
      median(samples.frames, [](const FrameSample& f) { return f.spanMilliseconds.front(); });

    std::cout << "Shadow maps drawn: " << pointMaps << " point, " << spotMaps << " spot, "
              << shadowMilliseconds << " ms\n";
    reportGpuTimes(samples.frames);

    const bool passed = countIsRight(pointMaps, options.pointLights, options) &&
                        countIsRight(spotMaps, options.spotLights, options);

    if (!passed)
    {
      std::cout << "FAIL: point and spot lights must each draw at most their limit of maps, and in raster "
                   "one per light up to that\n";
    }

    return passed;
  }

  vke::EngineConfig engineConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Many Lights",
        .closeOnEscape = true
      },
      // A detached window would change what is rendered between runs, and a docked one has the dockspace's size
      .imGui {
        .useDockspace = options.viewWidth == 0,
        .detachableWindows = false
      },
      // Vsync would hold the timings to the display rate
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = vke::PresentMode::mailbox,
        .shadowMapLimits = limitsOf(options.shadowMaps),
        .shadowQuality = options.shadowQuality,
        .lightingDetail = options.lightingDetail,
        .multisampling = options.multisampling.choice
      }
    };
  }

  // What changes before a frame is rendered
  void updateScene(const vke::VulkanEngine& renderer,
                   const Options& options,
                   const uint32_t frame,
                   const Scene& scene)
  {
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

    if (options.moving)
    {
      moveLights(scene, frame);
    }
  }

  bool run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(engineConfig(options)));

    const auto view = createSceneView(renderer, options);
    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto profiler = renderer.getRenderingManager()->getProfiler();
    Scene scene { .objects = createObjects(renderer, options.overdraw), .lights = {}, .orbits = {} };
    Samples samples;
    uint64_t bytesBefore = 0;
    std::vector<double> frameTimes;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      placeView(renderer, options, frame);

      // The first published frame holds the memory in use without any light
      if (scene.lights.empty() && profiler->getFrameStatistics().frameNumber > 0)
      {
        bytesBefore = profiler->getFrameStatistics().memory.deviceLocalUsageBytes;
        createLights(renderer, options, scene);
      }

      updateScene(renderer, options, frame, scene);
      toggleMultisampling(*renderer.getRenderingManager(), options.multisampling, frame);

      const auto start = std::chrono::steady_clock::now();
      renderFrame(renderer, scene, submittedLights(options, scene.lights.size(), frame));

      if (options.frames > 0 && frame >= warmUpFrames)
      {
        frameTimes.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
      }

      record(profiler->getFrameStatistics(),
             options.pointLights + options.spotLights + options.directionalLights, samples);
    }

    std::cout << "View: " << view->getExtent().width << 'x' << view->getExtent().height << ", samples "
              << vk::to_string(renderer.getRenderingManager()->getSampleCount()) << '\n';
    reportFrameTimes(std::move(frameTimes));

    return options.frames == 0 ||
           report(options, samples, bytesBefore, profiler->getFrameStatistics().memory.deviceLocalUsageBytes);
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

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
