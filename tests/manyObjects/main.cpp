#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include "../common/shading.h"
#include "../common/testConfig.h"
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/PresentMode.h>
#include <source/VulkanEngine.h>
#include <glm/glm.hpp>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

constexpr float OBJECT_SPACING = 2.5f;
constexpr size_t ROLLING_FRAMES = 120;
constexpr size_t MODEL_COUNT = 3;
constexpr std::array<std::array<const char*, 2>, 3> MATERIAL_PATHS {{
  { "assets/textures/white.png", "assets/textures/blank_specular.png" },
  { "assets/textures/container.png", "assets/textures/container_specular.png" },
  { "assets/textures/texture.jpg", "assets/textures/blank_specular.png" }
}};

struct Options {
  uint32_t objects = 10000;
  uint32_t frames = 0;
  uint32_t warmup = 120;
  uint32_t frameRateLimit = 0;
  uint32_t uniqueTextures = 0;
  uint32_t uniqueModels = 0;
  uint32_t views = 1;
  // Of the engine's job pool, 0 for its default
  uint32_t workers = 0;
  bool rayTracing = false;
  // Submits one retained batch, filled once
  bool batch = false;
  // Submits through renderObjects, from submissions kept between frames
  bool batchEachFrame = false;
  // The objects hold still, turned as in the first frame
  bool still = false;
  // The camera starts past the objects and looks away from them, so no view shows one
  bool faceAway = false;
  vke::ViewShading shading = vke::ViewShading::deferred;
  std::optional<vke::PresentMode> presentMode;
};

struct FrameTimes {
  // The submission of the objects alone, a part of submitMs
  double objectsMs = 0.0;
  double submitMs = 0.0;
  double renderMs = 0.0;
  double frameMs = 0.0;
};

struct Samples {
  std::vector<double> objects;
  std::vector<double> submit;
  std::vector<double> render;
  std::vector<double> frame;

  // From the engine's profiler, which reports each frame once the GPU has finished it
  uint64_t lastProfiledFrame = 0;
  std::vector<double> engineFrame;
  std::vector<double> engineWork;
  std::vector<double> engineWait;
  std::vector<double> gpuFrame;
  // Per CPU stage and GPU pass, indented by depth, in the order first seen
  std::vector<std::pair<std::string, std::vector<double>>> cpuStages;
  std::vector<std::pair<std::string, std::vector<double>>> gpuPasses;
  uint32_t drawCalls = 0;
};

using Clock = std::chrono::steady_clock;

[[nodiscard]] bool parseValue(const char* text,
                              uint32_t& value);

[[nodiscard]] bool parsePresentMode(const char* text,
                                    vke::PresentMode& mode);

[[nodiscard]] const char* presentModeName(vke::PresentMode mode);

// Where the value of a flag that takes a number goes, null for any other flag
[[nodiscard]] uint32_t* numericOption(std::string_view flag,
                                      Options& options);

// What a flag without a value turns on, null for any other flag
[[nodiscard]] bool* switchOption(std::string_view flag,
                                 Options& options);

[[nodiscard]] bool parseOptions(int argc,
                                char** argv,
                                Options& options);

[[nodiscard]] vke::EngineConfig createConfig(const Options& options);

[[nodiscard]] uint32_t gridSide(uint32_t objects);

[[nodiscard]] std::string viewName(uint32_t index);

// Flat shaded: each of the 8 faces has its own 3 vertices and its face normal.
[[nodiscard]] std::shared_ptr<vke::Model> createOctahedron(const vke::VulkanEngine& renderer);

// Three distinct meshes of at most 12 triangles, so the run stays bound by CPU work rather than by geometry
// throughput.
[[nodiscard]] std::array<std::shared_ptr<vke::Model>, MODEL_COUNT> createModels(const vke::VulkanEngine& renderer);

[[nodiscard]] std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer,
                                                                            const Options& options);

[[nodiscard]] std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer,
                                                                    uint32_t objects);

void updateObjects(const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                   float seconds);

struct Scene;

[[nodiscard]] std::vector<vke::ObjectSubmission> createSubmissions(
  const std::vector<std::shared_ptr<vke::RenderObject>>& objects);

[[nodiscard]] std::shared_ptr<vke::ObjectBatch> createBatch(
  const std::vector<std::shared_ptr<vke::RenderObject>>& objects);

// Submits the objects through the batch or submissions, if it has either. Returns how long the objects took, in
// milliseconds
double submitScene(vke::VulkanEngine& renderer,
                   const Scene& scene);

[[nodiscard]] std::vector<std::shared_ptr<vke::View>> createViews(const vke::VulkanEngine& renderer,
                                                                  const Options& options);

void placeWindows(const std::shared_ptr<vke::ImGuiInstance>& gui,
                  uint32_t views,
                  uint64_t frameIndex);

void displayStats(size_t objectCount,
                  const std::array<FrameTimes, ROLLING_FRAMES>& rolling,
                  size_t rollingCount);

[[nodiscard]] double milliseconds(Clock::time_point from,
                                  Clock::time_point to);

[[nodiscard]] double percentile(const std::vector<double>& sorted,
                                double fraction);

void printMetric(const char* name,
                 std::vector<double>& values);

void printSummary(const Options& options,
                  const vke::RenderingManager& rendering,
                  Samples& samples);

void recordProfiledFrame(const vke::FrameStatistics& statistics,
                         Samples& samples);

void recordSpans(const std::vector<vke::TimingSpan>& spans,
                 std::vector<std::pair<std::string, std::vector<double>>>& series);

struct Scene {
  std::vector<std::shared_ptr<vke::RenderObject>> objects;
  std::vector<std::shared_ptr<vke::Light>> lights;
  // Of the objects with --batch-each-frame, else empty
  std::vector<vke::ObjectSubmission> submissions;
  // Of the objects with --batch, else null
  std::shared_ptr<vke::ObjectBatch> batch;
};

struct RollingTimes {
  std::array<FrameTimes, ROLLING_FRAMES> times {};
  size_t count = 0;
};

[[nodiscard]] FrameTimes runFrame(vke::VulkanEngine& renderer,
                                  const Scene& scene,
                                  const RollingTimes& rolling,
                                  const Options& options,
                                  uint64_t frameIndex,
                                  Clock::time_point startTime);

[[nodiscard]] Samples runBenchmark(vke::VulkanEngine& renderer,
                                   const Scene& scene,
                                   const Options& options);

int main(int argc, char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    Options options;
    if (!parseOptions(argc, argv, options))
    {
      std::cerr << "Usage: manyObjects [--objects N (>= 1)] [--frames N] [--warmup N] [--frame-rate-limit N (0 = unlimited)]"
                << " [--unique-textures N] [--unique-models N] [--views N (1 to 16)] [--workers N (0 = default)] [--ray-tracing] [--forward]"
                << " [--batch] [--batch-each-frame] [--static] [--face-away]"
                << " [--present-mode fifo|fifoRelaxed|mailbox|immediate]" << std::endl;
      return EXIT_FAILURE;
    }

    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto views = createViews(renderer, options);

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto rendering = renderer.getRenderingManager();
    rendering->setFrameRateLimit(options.frameRateLimit);
    if (options.presentMode)
    {
      rendering->setPresentMode(*options.presentMode);
    }

    Scene scene {
      .objects = createObjects(renderer, options),
      .lights = createLights(renderer, options.objects)
    };

    // Each object at its own angle, which --static keeps
    updateObjects(scene.objects, 0.0f);

    if (options.batch)
    {
      scene.batch = createBatch(scene.objects);
    }
    else if (options.batchEachFrame)
    {
      scene.submissions = createSubmissions(scene.objects);
    }

    Samples samples = runBenchmark(renderer, scene, options);

    if (options.frames > 0)
    {
      printSummary(options, *rendering, samples);
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

FrameTimes runFrame(vke::VulkanEngine& renderer,
                    const Scene& scene,
                    const RollingTimes& rolling,
                    const Options& options,
                    const uint64_t frameIndex,
                    const Clock::time_point startTime)
{
  const auto frameStart = Clock::now();

  placeWindows(renderer.getImGuiInstance(), options.views, frameIndex);
  displayStats(scene.objects.size(), rolling.times, rolling.count);

  if (!options.still)
  {
    updateObjects(scene.objects, std::chrono::duration<float>(frameStart - startTime).count());
  }

  const double objectsMs = submitScene(renderer, scene);

  const auto submitEnd = Clock::now();

  // Includes the frame rate limit wait and any wait on the GPU and on presentation
  renderer.render();

  const auto frameEnd = Clock::now();

  return {
    .objectsMs = objectsMs,
    .submitMs = milliseconds(frameStart, submitEnd),
    .renderMs = milliseconds(submitEnd, frameEnd),
    .frameMs = milliseconds(frameStart, frameEnd)
  };
}

Samples runBenchmark(vke::VulkanEngine& renderer,
                     const Scene& scene,
                     const Options& options)
{
  Samples samples;
  samples.objects.reserve(options.frames);
  samples.submit.reserve(options.frames);
  samples.render.reserve(options.frames);
  samples.frame.reserve(options.frames);

  RollingTimes rolling;
  uint64_t frameIndex = 0;
  const auto startTime = Clock::now();

  while (renderer.isActive() && (options.frames == 0 || samples.frame.size() < options.frames))
  {
    const FrameTimes times = runFrame(renderer, scene, rolling, options, frameIndex, startTime);

    rolling.times[frameIndex % ROLLING_FRAMES] = times;
    rolling.count = std::min(rolling.count + 1, ROLLING_FRAMES);

    if (frameIndex >= options.warmup && options.frames > 0)
    {
      samples.objects.push_back(times.objectsMs);
      samples.submit.push_back(times.submitMs);
      samples.render.push_back(times.renderMs);
      samples.frame.push_back(times.frameMs);

      recordProfiledFrame(renderer.getRenderingManager()->getProfiler()->getFrameStatistics(), samples);
    }

    ++frameIndex;
  }

  return samples;
}

bool parseValue(const char* text,
                uint32_t& value)
{
  const std::string_view view(text);
  const auto result = std::from_chars(view.data(), view.data() + view.size(), value);
  return result.ec == std::errc() && result.ptr == view.data() + view.size();
}

bool parsePresentMode(const char* text,
                      vke::PresentMode& mode)
{
  for (const vke::PresentMode candidate : { vke::PresentMode::fifo, vke::PresentMode::fifoRelaxed, vke::PresentMode::mailbox,
                                            vke::PresentMode::immediate })
  {
    if (std::strcmp(text, presentModeName(candidate)) == 0)
    {
      mode = candidate;
      return true;
    }
  }

  return false;
}

const char* presentModeName(const vke::PresentMode mode)
{
  switch (mode)
  {
    case vke::PresentMode::fifo:
      return "fifo";
    case vke::PresentMode::fifoRelaxed:
      return "fifoRelaxed";
    case vke::PresentMode::mailbox:
      return "mailbox";
    case vke::PresentMode::immediate:
      return "immediate";
  }

  return "unknown";
}

bool* switchOption(const std::string_view flag,
                   Options& options)
{
  const std::array<std::pair<std::string_view, bool*>, 5> switches {{
    { "--batch", &options.batch },
    { "--batch-each-frame", &options.batchEachFrame },
    { "--ray-tracing", &options.rayTracing },
    { "--static", &options.still },
    { "--face-away", &options.faceAway }
  }};

  const auto found = std::ranges::find(switches, flag, &std::pair<std::string_view, bool*>::first);

  return found == switches.end() ? nullptr : found->second;
}

uint32_t* numericOption(const std::string_view flag,
                        Options& options)
{
  const std::array<std::pair<std::string_view, uint32_t*>, 8> numbers {{
    { "--objects", &options.objects },
    { "--frames", &options.frames },
    { "--warmup", &options.warmup },
    { "--frame-rate-limit", &options.frameRateLimit },
    { "--unique-textures", &options.uniqueTextures },
    { "--unique-models", &options.uniqueModels },
    { "--views", &options.views },
    { "--workers", &options.workers }
  }};

  const auto found = std::ranges::find(numbers, flag, &std::pair<std::string_view, uint32_t*>::first);

  return found == numbers.end() ? nullptr : found->second;
}

bool parseOptions(const int argc,
                  char** argv,
                  Options& options)
{
  for (int i = 1; i < argc; ++i)
  {
    uint32_t* const target = numericOption(argv[i], options);

    if (target != nullptr)
    {
      if (i + 1 >= argc || !parseValue(argv[++i], *target))
      {
        return false;
      }
    }
    else if (bool* const enabled = switchOption(argv[i], options))
    {
      *enabled = true;
    }
    else if (std::strcmp(argv[i], "--present-mode") == 0)
    {
      vke::PresentMode mode{};
      if (i + 1 >= argc || !parsePresentMode(argv[++i], mode))
      {
        return false;
      }

      options.presentMode = mode;
    }
    else if (!parseShadingFlag(argv[i], options.shading))
    {
      return false;
    }
  }

  return options.objects >= 1 && options.views >= 1 && options.views <= 16;
}

uint32_t gridSide(const uint32_t objects)
{
  return static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(objects))));
}

vke::EngineConfig createConfig(const Options& options)
{
  const float halfExtent = static_cast<float>(gridSide(options.objects)) * OBJECT_SPACING * 0.5f;
  // It looks along +z
  const float cameraZ = halfExtent + 20.0f;

  return {
    .window {
      .width = 1280,
      .height = 720,
      .title = "Many Objects",
      .closeOnEscape = true
    },
    .camera {
      .position = { 0.0f, 30.0f, options.faceAway ? cameraZ : -cameraZ }
    },
    // A detached window would change what is rendered and presented between runs
    .imGui {
      .detachableWindows = false
    },
    // Vsync would hold the timings to the display rate
    .rendering {
      .rayTracingEnabled = options.rayTracing,
      .presentMode = vke::PresentMode::mailbox
    },
    .jobs {
      .workerCount = options.workers
    }
  };
}

std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer,
                                                              const Options& options)
{
  const uint32_t objects = options.objects;

  const auto assets = renderer.getAssetManager();

  const auto models = createModels(renderer);

  std::array<std::array<std::shared_ptr<vke::Texture2D>, 2>, MATERIAL_PATHS.size()> materials;
  for (size_t i = 0; i < materials.size(); ++i)
  {
    materials[i][0] = assets->loadTexture(MATERIAL_PATHS[i][0]);
    materials[i][1] = assets->loadTexture(MATERIAL_PATHS[i][1]);
  }

  const uint32_t side = gridSide(objects);
  const float origin = static_cast<float>(side - 1) * OBJECT_SPACING * 0.5f;

  std::vector<std::shared_ptr<vke::RenderObject>> result;
  result.reserve(objects);

  for (uint32_t i = 0; i < objects; ++i)
  {
    const auto& material = materials[(i / 3) % materials.size()];
    auto texture = material[0];
    auto specularMap = material[1];

    // Each load is a new texture, so these objects add two distinct textures apiece
    if (i < options.uniqueTextures)
    {
      texture = assets->loadTexture(MATERIAL_PATHS[0][0]);
      specularMap = assets->loadTexture(MATERIAL_PATHS[0][1]);
    }

    // A mesh of its own is a draw of its own in every pass
    const auto model = i < options.uniqueModels ? createOctahedron(renderer) : models[i % models.size()];

    const auto object = assets->loadRenderObject(texture, specularMap, model);
    object->setPosition({ static_cast<float>(i % side) * OBJECT_SPACING - origin, 0.0f, static_cast<float>(i / side) * OBJECT_SPACING - origin });
    result.push_back(object);
  }

  return result;
}

std::shared_ptr<vke::Model> createOctahedron(const vke::VulkanEngine& renderer)
{
  constexpr std::array<glm::vec3, 6> corners {{
    { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
  }};
  constexpr std::array<glm::vec2, 3> texCoords {{ { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f } }};

  std::vector<vke::Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve(24);
  indices.reserve(24);

  for (const int x : { 0, 1 })
  {
    for (const int y : { 2, 3 })
    {
      for (const int z : { 4, 5 })
      {
        const glm::vec3 normal = glm::normalize(corners[x] + corners[y] + corners[z]);

        // Counter-clockwise seen from outside, flipped when the three corners come out the other way.
        const bool flip = glm::dot(glm::cross(corners[y] - corners[x], corners[z] - corners[x]), normal) < 0.0f;
        const std::array<int, 3> face = flip ? std::array{ x, z, y } : std::array{ x, y, z };

        for (int i = 0; i < 3; i++)
        {
          indices.push_back(static_cast<uint32_t>(vertices.size()));
          vertices.push_back({ .pos = corners[face[i]], .normal = normal, .texCoord = texCoords[i] });
        }
      }
    }
  }

  return renderer.getAssetManager()->createModel(vertices, indices);
}

std::array<std::shared_ptr<vke::Model>, MODEL_COUNT> createModels(const vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();

  return {
    assets->loadModel("assets/models/square.glb"),
    assets->loadModel("assets/models/cube.obj"),
    createOctahedron(renderer)
  };
}

std::vector<vke::ObjectSubmission> createSubmissions(const std::vector<std::shared_ptr<vke::RenderObject>>& objects)
{
  std::vector<vke::ObjectSubmission> submissions;
  submissions.reserve(objects.size());

  for (const auto& object : objects)
  {
    submissions.push_back({ .object = object.get(), .pickable = true });
  }

  return submissions;
}

std::shared_ptr<vke::ObjectBatch> createBatch(const std::vector<std::shared_ptr<vke::RenderObject>>& objects)
{
  std::vector<vke::BatchedSubmission> submissions;
  submissions.reserve(objects.size());

  for (const auto& object : objects)
  {
    submissions.push_back({ .object = object, .pickable = true });
  }

  const auto batch = std::make_shared<vke::ObjectBatch>();
  static_cast<void>(batch->add(submissions));

  return batch;
}

std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer,
                                                      const uint32_t objects)
{
  const float spread = static_cast<float>(gridSide(objects)) * OBJECT_SPACING * 0.25f;
  const auto lighting = renderer.getLightingManager();

  // Point lights cast shadows by default
  return {
    lighting->createPointLight({ 0.0f, 8.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, 0.01f, 0.4f, 1.0f),
    lighting->createPointLight({ spread, 8.0f, spread }, { 1.0f, 0.4f, 0.2f }, 0.0f, 0.35f, 1.0f),
    lighting->createPointLight({ -spread, 8.0f, -spread }, { 0.3f, 0.5f, 1.0f }, 0.0f, 0.35f, 1.0f)
  };
}

void updateObjects(const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                   const float seconds)
{
  for (size_t i = 0; i < objects.size(); ++i)
  {
    objects[i]->setOrientationEuler({ 0.0f, seconds * 20.0f + static_cast<float>(i), 0.0f });
  }
}

double submitScene(vke::VulkanEngine& renderer,
                   const Scene& scene)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();
  const auto start = Clock::now();

  if (scene.batch)
  {
    r3d->renderBatch(scene.batch);
  }
  else if (scene.submissions.empty())
  {
    for (const auto& object : scene.objects)
    {
      r3d->renderPickableObject(object, vke::PipelineType::object);
    }
  }
  else
  {
    r3d->renderObjects(scene.submissions);
  }

  const double objectsMs = milliseconds(start, Clock::now());

  for (const auto& light : scene.lights)
  {
    renderer.getLightingManager()->renderLight(light);
  }

  return objectsMs;
}

std::string viewName(const uint32_t index)
{
  return index == 0 ? "Scene View" : "View " + std::to_string(index + 1);
}

std::vector<std::shared_ptr<vke::View>> createViews(const vke::VulkanEngine& renderer,
                                                    const Options& options)
{
  std::vector<std::shared_ptr<vke::View>> views;
  views.reserve(options.views);

  for (uint32_t i = 0; i < options.views; ++i)
  {
    views.push_back(renderer.getRenderingManager()->createView(testView(
      { .name = viewName(i), .camera = renderer.getCamera(), .shading = options.shading })));
  }

  return views;
}

// Placed once the first frame has built the dock tree; the default dock percents are kept. Several views float in a
// grid instead, since docked together all but one would be hidden tabs.
void placeWindows(const std::shared_ptr<vke::ImGuiInstance>& gui,
                  const uint32_t views,
                  const uint64_t frameIndex)
{
  if (frameIndex != 1)
  {
    return;
  }

  gui->dockBottom("Benchmark");

  if (views == 1)
  {
    gui->dockCenter("Scene View");
    return;
  }

  const uint32_t side = gridSide(views);
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  const ImVec2 size(viewport->WorkSize.x / static_cast<float>(side), viewport->WorkSize.y / static_cast<float>(side));

  for (uint32_t i = 0; i < views; ++i)
  {
    const std::string name = viewName(i);

    ImGui::SetWindowPos(name.c_str(), ImVec2(viewport->WorkPos.x + size.x * static_cast<float>(i % side),
                                             viewport->WorkPos.y + size.y * static_cast<float>(i / side)));
    ImGui::SetWindowSize(name.c_str(), size);
  }
}

void displayStats(const size_t objectCount,
                  const std::array<FrameTimes, ROLLING_FRAMES>& rolling,
                  const size_t rollingCount)
{
  FrameTimes sum;
  for (size_t i = 0; i < rollingCount; ++i)
  {
    sum.submitMs += rolling[i].submitMs;
    sum.renderMs += rolling[i].renderMs;
    sum.frameMs += rolling[i].frameMs;
  }

  const double count = static_cast<double>(std::max<size_t>(rollingCount, 1));
  const double frameMs = sum.frameMs / count;

  ImGui::Begin("Benchmark");
  ImGui::Text("Objects: %zu", objectCount);
  ImGui::Text("Submit: %.3f ms", sum.submitMs / count);
  ImGui::Text("Render: %.3f ms", sum.renderMs / count);
  ImGui::Text("Frame: %.3f ms", frameMs);
  ImGui::Text("FPS: %.1f", frameMs > 0.0 ? 1000.0 / frameMs : 0.0);
  ImGui::End();
}

double milliseconds(const Clock::time_point from,
                    const Clock::time_point to)
{
  return std::chrono::duration<double, std::milli>(to - from).count();
}

double percentile(const std::vector<double>& sorted,
                  const double fraction)
{
  const auto index = static_cast<size_t>(std::ceil(fraction * static_cast<double>(sorted.size()))) - 1;
  return sorted[std::min(index, sorted.size() - 1)];
}

void printMetric(const char* name,
                 std::vector<double>& values)
{
  if (values.empty())
  {
    return;
  }

  std::ranges::sort(values);

  double sum = 0.0;
  for (const double value : values)
  {
    sum += value;
  }

  std::cout << std::left << std::setw(26) << name << std::right
            << " mean " << sum / static_cast<double>(values.size())
            << " min " << values.front()
            << " median " << percentile(values, 0.5)
            << " p95 " << percentile(values, 0.95)
            << " max " << values.back() << std::endl;
}

void printSummary(const Options& options,
                  const vke::RenderingManager& rendering,
                  Samples& samples)
{
  const vke::ViewRect sceneView = rendering.getViews().front()->getRect();

  std::cout << std::fixed << std::setprecision(3);
  std::cout << "objects " << options.objects << " views " << options.views << " frames " << samples.frame.size() << " warmup " << options.warmup
            << " scene " << static_cast<int>(sceneView.width) << "x" << static_cast<int>(sceneView.height)
            << " (times in ms)\n";
  std::cout << "frame rate limit ";
  if (options.frameRateLimit == 0)
  {
    std::cout << "none";
  }
  else
  {
    std::cout << options.frameRateLimit << " fps";
  }
  std::cout << " present mode " << presentModeName(rendering.getActivePresentMode()) << " (requested "
            << presentModeName(rendering.getPresentMode()) << ")\n";
  // render() also waits on the GPU and on presentation, so a GPU-bound or vsync-limited run hides CPU changes.
  std::cout << "render includes GPU and present waits; keep the window visible and untouched while measuring\n";
  printMetric("submit objects", samples.objects);
  printMetric("submit", samples.submit);
  printMetric("render", samples.render);
  printMetric("frame", samples.frame);

  std::cout << "engine profiler (" << samples.engineFrame.size() << " frames, " << samples.drawCalls
            << " draws in the last):\n";
  printMetric("cpu frame", samples.engineFrame);
  printMetric("cpu work", samples.engineWork);
  printMetric("cpu wait", samples.engineWait);

  for (auto& [name, values] : samples.cpuStages)
  {
    printMetric(name.c_str(), values);
  }

  if (samples.gpuFrame.empty())
  {
    std::cout << "gpu timing not available\n";
    return;
  }

  printMetric("gpu frame", samples.gpuFrame);

  for (auto& [name, values] : samples.gpuPasses)
  {
    printMetric(name.c_str(), values);
  }
}

void recordProfiledFrame(const vke::FrameStatistics& statistics,
                         Samples& samples)
{
  if (statistics.frameNumber <= samples.lastProfiledFrame)
  {
    return;
  }

  samples.lastProfiledFrame = statistics.frameNumber;
  samples.engineFrame.push_back(statistics.cpu.frameMilliseconds);
  samples.engineWork.push_back(statistics.cpu.workMilliseconds());
  samples.engineWait.push_back(statistics.cpu.waitMilliseconds);
  samples.drawCalls = statistics.commands.drawCalls;

  recordSpans(statistics.cpu.spans, samples.cpuStages);

  if (!statistics.gpu.available)
  {
    return;
  }

  samples.gpuFrame.push_back(statistics.gpu.frameMilliseconds);

  recordSpans(statistics.gpu.spans, samples.gpuPasses);
}

void recordSpans(const std::vector<vke::TimingSpan>& spans,
                 std::vector<std::pair<std::string, std::vector<double>>>& series)
{
  for (const auto& span : spans)
  {
    std::string name = "  " + std::string(span.depth * 2, ' ') + std::string(span.name) + (span.wait ? " (wait)" : "");

    auto pass = std::ranges::find(series, name, &std::pair<std::string, std::vector<double>>::first);

    if (pass == series.end())
    {
      series.emplace_back(std::move(name), std::vector<double>{});
      pass = std::prev(series.end());
    }

    pass->second.push_back(span.durationMilliseconds);
  }
}
