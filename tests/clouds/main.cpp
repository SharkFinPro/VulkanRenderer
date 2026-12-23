#include "../common/gui.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Cloud.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <chrono>
#include <cstdlib>
#include <iostream>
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

struct Options {
  bool row = false;
  bool freeze = false;
  glm::vec3 camera = ENGINE_CONFIG.camera.position;
};

Options parseArguments(int argc, char** argv);

glm::vec3 parsePosition(const std::string& text);

std::vector<std::shared_ptr<vke::RenderObject>> createObjects(const vke::VulkanEngine& renderer, bool row);

void addRow(const vke::VulkanEngine& renderer, std::vector<std::shared_ptr<vke::RenderObject>>& objects);

std::shared_ptr<vke::Cloud> createCloud(const vke::VulkanEngine& renderer, bool row);

std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer);

std::shared_ptr<vke::RenderObject> createCubeObject(const vke::VulkanEngine& renderer);

void displayCloudGUI(const vke::VulkanEngine& renderer,
                     const std::shared_ptr<vke::Cloud>& cloud,
                     bool freeze);

int main(const int argc, char** argv)
{
  try
  {
    const Options options = parseArguments(argc, argv);

    vke::EngineConfig config = ENGINE_CONFIG;
    config.camera.position = options.camera;

    vke::VulkanEngine renderer(config);

    const auto sceneView = renderer.getRenderingManager()->createView({ .name = "Scene View", .camera = renderer.getCamera() });

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto objects = createObjects(renderer, options.row);

    const auto lights = createLights(renderer);

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    const auto cloud = createCloud(renderer, options.row);

    while (renderer.isActive())
    {
      displayGui(renderer.getImGuiInstance(), lights, objects, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      displayCloudGUI(renderer, cloud, options.freeze);

      for (const auto& object : objects)
      {
        r3d->renderObject(object, vke::PipelineType::object);
      }

      for (const auto& light : lights)
      {
        renderer.getLightingManager()->renderLight(light);
      }

      renderer.render();
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

// --row puts a small cloud over a row of cubes that passes through it, --freeze holds the cloud still so captures
// can be compared, and --camera X,Y,Z sets where the camera starts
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
    else if (argument == "--freeze")
    {
      options.freeze = true;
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
    renderer.getLightingManager()->createPointLight({0, 1.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.4f, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({5.0f, 1.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({-5.0f, 1.5f, -5.0f}, {0.5f, 0.5f, 1.0f}, 0, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({5.0f, 1.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({-5.0f, 1.5f, 5.0f}, {1.0f, 0.5f, 1.0f}, 0, 0.5f, 1.0f)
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

void displayCloudGUI(const vke::VulkanEngine& renderer,
                     const std::shared_ptr<vke::Cloud>& cloud,
                     const bool freeze)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();
  r3d->setCloudToRender(cloud);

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

  static std::chrono::time_point<std::chrono::steady_clock> previousTime = std::chrono::steady_clock::now();

  const auto currentTime = std::chrono::steady_clock::now();
  const float dt = std::chrono::duration<float>(currentTime - previousTime).count() / 250.0f;
  previousTime = currentTime;

  if (!freeze)
  {
    cloud->setTime(cloud->getTime() + dt * speed);
  }
}