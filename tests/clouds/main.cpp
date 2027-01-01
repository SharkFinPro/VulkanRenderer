#include "../common/gui.h"
#include "../common/testConfig.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Cloud.h>
#include <source/components/assets/volume/VolumeMaterial.h>
#include <source/components/assets/volume/VolumeSource.h>
#include <source/components/assets/volume/VolumeSurface.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/window/PresentMode.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

const vke::EngineConfig ENGINE_CONFIG {
  .window {
    .width = 800,
    .height = 600,
    .title = "Clouds",
    .closeOnEscape = true
  },
  .camera {
    .position = { 0.0f, 5.0f, -15.0f }
  }
};

constexpr uint64_t WARMUP_FRAMES = 60;

struct Options {
  bool row = false;
  bool freeze = false;
  bool shadows = false;
  uint32_t frames = 0;
  std::optional<glm::vec3> camera;
};

// A plane at a constant height in cells, for the volume surface ground of --shadows
class PlaneSource final : public vke::VolumeSource {
public:
  static constexpr float height = 2.5f;

  void fill(const vke::VolumeRegion& region,
            uint32_t,
            std::span<float> distance,
            std::span<uint8_t> material) const override
  {
    const glm::ivec3 size = vke::extent(region);

    for (size_t i = 0; i < distance.size(); i++)
    {
      const auto y = region.min.y + static_cast<int>(i / static_cast<size_t>(size.x) % static_cast<size_t>(size.y));

      distance[i] = static_cast<float>(y) - height;
      material[i] = 0;
    }
  }

  [[nodiscard]] vke::VolumeRegion bounds() const override
  {
    return { { 0, 0, 0 }, { 21, 5, 41 } };
  }
};

struct Scene {
  std::vector<std::shared_ptr<vke::RenderObject>> objects;
  std::vector<std::shared_ptr<vke::Light>> lights;
  std::shared_ptr<vke::Cloud> cloud;
  std::shared_ptr<vke::VolumeSurface> surface;
};

// The "Trace" span's times, one for each frame the profiler has published since the warm-up
struct TraceTimes {
  uint64_t lastFrame = WARMUP_FRAMES;
  std::vector<double> milliseconds;
};

Options parseArguments(int argc, char** argv);

glm::vec3 parsePosition(const std::string& text);

std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer, bool row);

void addRow(const vke::VulkanEngine& renderer, std::vector<std::shared_ptr<vke::RenderObject>>& objects);

std::shared_ptr<vke::Cloud> createCloud(const vke::VulkanEngine& renderer, bool row);

std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer);

std::shared_ptr<vke::RenderObject> createCubeObject(const vke::VulkanEngine& renderer);

Scene createSkyScene(const vke::VulkanEngine& renderer, bool row);

Scene createShadowScene(const vke::VulkanEngine& renderer);

std::shared_ptr<vke::View> createView(const vke::VulkanEngine& renderer, bool shadows);

void submitScene(const vke::VulkanEngine& renderer, const Scene& scene);

float displayCloudGUI(const std::shared_ptr<vke::Cloud>& cloud);

void animateCloud(const std::shared_ptr<vke::Cloud>& cloud, float speed);

void recordTraceTime(const vke::VulkanEngine& renderer, TraceTimes& times);

void printTraceTimes(std::vector<double>& values);

void run(const Options& options);

int main(int argc, char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    run(parseArguments(argc, argv));
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

void run(const Options& options)
{
  vke::EngineConfig config = ENGINE_CONFIG;
  config.camera.position = options.camera.value_or(config.camera.position);

  if (options.frames > 0)
  {
    // A GPU held to the display rate may lower its clocks, which would skew the trace time
    config.rendering.presentMode = vke::PresentMode::mailbox;
  }

  vke::VulkanEngine renderer(testConfig(config));

  const auto view = createView(renderer, options.shadows);

  ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

  const Scene scene = options.shadows ? createShadowScene(renderer) : createSkyScene(renderer, options.row);
  const glm::vec3 eye = options.camera.value_or(glm::vec3(0.0f, 4.0f, -9.0f));
  TraceTimes times;

  for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
  {
    float speed = 1.0f;

    if (options.shadows)
    {
      view->setCameraParameters(eye, glm::lookAt(eye, glm::vec3(0.0f), { 0.0f, 1.0f, 0.0f }));
    }
    else
    {
      displayGui(renderer.getImGuiInstance(), scene.lights, scene.objects, renderer.getRenderingManager(),
                 renderer.getGpuCapabilities());
      speed = displayCloudGUI(scene.cloud);
    }

    animateCloud(scene.cloud, options.freeze ? 0.0f : speed);
    submitScene(renderer, scene);
    renderer.render();
    recordTraceTime(renderer, times);
  }

  if (options.frames > 0)
  {
    printTraceTimes(times.milliseconds);
  }
}

// --row puts a small cloud over a row of cubes that passes through it, --shadows a small cloud under a sun over a floor
// object and a volume surface ground side by side, filling the window. --freeze holds the cloud still so captures can
// be compared, --camera X,Y,Z sets where the camera starts, and --frames N runs N frames, prints the GPU time of the
// "Trace" span after a warm-up, and exits
Options parseArguments(const int argc, char** argv)
{
  Options options;

  for (int i = 1; i < argc; i++)
  {
    const std::string argument = argv[i];

    if (argument == "--row")
    {
      options.row = true;
    }
    else if (argument == "--shadows")
    {
      options.shadows = true;
    }
    else if (argument == "--freeze")
    {
      options.freeze = true;
    }
    else if (argument == "--frames" && i + 1 < argc)
    {
      options.frames = static_cast<uint32_t>(std::stoul(argv[++i]));
    }
    else if (argument == "--camera" && i + 1 < argc)
    {
      options.camera = parsePosition(argv[++i]);
    }
    else
    {
      throw std::invalid_argument("unknown or incomplete argument: " + argument);
    }
  }

  return options;
}

glm::vec3 parsePosition(const std::string& text)
{
  const std::invalid_argument malformed("--camera needs X,Y,Z");
  glm::vec3 position(0.0f);
  size_t start = 0;

  for (int axis = 0; axis < 3; axis++)
  {
    const size_t end = axis < 2 ? text.find(',', start) : text.size();

    if (end == std::string::npos)
    {
      throw malformed;
    }

    const std::string part = text.substr(start, end - start);
    size_t used = 0;

    try
    {
      position[axis] = std::stof(part, &used);
    }
    catch (const std::logic_error&)
    {
      throw malformed;
    }

    if (used != part.size())
    {
      throw malformed;
    }

    start = end + 1;
  }

  return position;
}

std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer, const bool row)
{
  std::vector objects { createCubeObject(renderer) };

  if (row)
  {
    addRow(renderer, objects);
  }

  return objects;
}

void addRow(const vke::VulkanEngine& renderer, std::vector<std::shared_ptr<vke::RenderObject>>& objects)
{
  const auto assetManager = renderer.getAssetManager();
  const auto texture = assetManager->loadTexture("assets/textures/white.png");
  const auto specularMap = assetManager->loadTexture("assets/textures/blank_specular.png");
  const auto model = assetManager->loadModel("assets/models/cube.obj");

  constexpr float depths[] { 0.0f, 0.0f, -5.0f, 0.0f, -2.0f, 0.0f, 3.0f, 0.0f, 0.0f };
  float x = -12.0f;

  for (const float z : depths)
  {
    const auto cube = assetManager->loadRenderObject(texture, specularMap, model);
    cube->setPosition({ x, 5.0f, z });
    cube->setScale(glm::vec3(1.5f));
    objects.push_back(cube);
    x += 3.0f;
  }
}

std::shared_ptr<vke::Cloud> createCloud(const vke::VulkanEngine& renderer, const bool row)
{
  auto cloud = renderer.getAssetManager()->createCloud();

  if (row)
  {
    cloud->setTranslation({ 0.0f, 5.0f, 0.0f });
    cloud->setScale({ 8.0f, 3.0f, 4.0f });
  }

  return cloud;
}

std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer)
{
  return {
    renderer.getLightingManager()->createPointLight({0, 1.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.13f, 0.65f, 1.3f),
    renderer.getLightingManager()->createPointLight({5.0f, 1.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.55f, 2.0f),
    renderer.getLightingManager()->createPointLight({-5.0f, 1.5f, -5.0f}, {0.5f, 0.5f, 1.0f}, 0, 0.55f, 2.0f),
    renderer.getLightingManager()->createPointLight({5.0f, 1.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.55f, 2.0f),
    renderer.getLightingManager()->createPointLight({-5.0f, 1.5f, 5.0f}, {1.0f, 0.5f, 1.0f}, 0, 0.55f, 2.0f)
  };
}

std::shared_ptr<vke::RenderObject> createCubeObject(const vke::VulkanEngine& renderer)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");

  const auto cubeModel = renderer.getAssetManager()->loadModel("assets/models/square.glb");

  const auto cubeObject = renderer.getAssetManager()->loadRenderObject(texture, specularMap, cubeModel);
  cubeObject->setPosition({ 0, 0, 0 });
  cubeObject->setScale({ 1000.0f, 1.0f, 1000.0f });

  return cubeObject;
}

std::shared_ptr<vke::View> createView(const vke::VulkanEngine& renderer, const bool shadows)
{
  if (shadows)
  {
    return renderer.getRenderingManager()->createView(testView({ .name = "Scene View",
                                                        .presentation = vke::ViewPresentation::mainWindow }));
  }

  return renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera() }));
}

Scene createSkyScene(const vke::VulkanEngine& renderer, const bool row)
{
  return {
    .objects = createObjects(renderer, row),
    .lights = createLights(renderer),
    .cloud = createCloud(renderer, row)
  };
}

// The floor object covers x below 0 and the volume surface x above it, both with their tops at y = 0 and both white, so
// the cloud's shadow crosses from one to the other
Scene createShadowScene(const vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();
  const auto texture = assets->loadTexture("assets/textures/white.png");
  const auto specularMap = assets->loadTexture("assets/textures/blank_specular.png");

  const auto floor = assets->loadRenderObject(texture, specularMap, assets->loadModel("assets/models/cube.obj"));
  floor->setPosition({ -5.0f, -0.5f, 0.0f });
  floor->setScale({ 10.0f, 1.0f, 20.0f });

  const auto surface = assets->createVolumeSurface({ .cellSize = 0.5f }, std::make_shared<PlaneSource>());
  const std::vector<vke::VolumeMaterial> palette { { .specular = specularMap } };
  surface->setPalette(palette);

  const auto cloud = assets->createCloud();
  cloud->setTranslation({ 0.0f, 6.0f, 4.0f });
  cloud->setScale({ 5.0f, 1.5f, 4.0f });
  cloud->setFrequency(5.0f);
  cloud->setDensity(0.1f);

  renderer.getRenderingManager()->getRenderer3D()->disableGrid();

  const auto sun = renderer.getLightingManager()->createDirectionalLight({ 0.0f, -1.0f, -0.6f }, { 1.0f, 1.0f, 1.0f },
                                                                         0.051f, 0.74f, 0.0f);

  return { .objects = { floor }, .lights = { sun }, .cloud = cloud, .surface = surface };
}

void submitScene(const vke::VulkanEngine& renderer, const Scene& scene)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();
  r3d->setCloudToRender(scene.cloud);

  for (const auto& object : scene.objects)
  {
    r3d->renderObject(object, vke::PipelineType::object);
  }

  if (scene.surface)
  {
    const glm::vec3 offset(0.0f, -0.5f * PlaneSource::height, -10.0f);
    r3d->renderVolumeSurface(scene.surface, glm::translate(glm::mat4(1.0f), offset));
  }

  for (const auto& light : scene.lights)
  {
    renderer.getLightingManager()->renderLight(light);
  }
}

float displayCloudGUI(const std::shared_ptr<vke::Cloud>& cloud)
{
  ImGui::Begin("Clouds");

  auto frequency = cloud->getFrequency();
  if (ImGui::DragFloat("Frequency", &frequency, 0.01f, 0.0f))
  {
    cloud->setFrequency(frequency);
  }

  auto amplitude = cloud->getAmplitude();
  if (ImGui::DragFloat("Amplitude", &amplitude, 0.01f, 0.0f))
  {
    cloud->setAmplitude(amplitude);
  }

  auto density = cloud->getDensity();
  if (ImGui::DragFloat("Density", &density, 0.001f, 0.0f, 1.0f))
  {
    cloud->setDensity(density);
  }

  auto yScale = cloud->getYScale();
  if (ImGui::DragFloat("Y Scale", &yScale, 0.001f, 0.0f, 2.0f))
  {
    cloud->setYScale(yScale);
  }

  static float speed = 1.0f;
  ImGui::DragFloat("Speed", &speed, 0.01f);

  ImGui::End();

  return speed;
}

void animateCloud(const std::shared_ptr<vke::Cloud>& cloud, const float speed)
{
  static std::chrono::time_point<std::chrono::steady_clock> previousTime = std::chrono::steady_clock::now();

  const auto currentTime = std::chrono::steady_clock::now();
  const float dt = std::chrono::duration<float>(currentTime - previousTime).count() / 250.0f;
  previousTime = currentTime;

  cloud->setTime(cloud->getTime() + dt * speed);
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
