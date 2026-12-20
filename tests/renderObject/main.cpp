#include "../common/gui.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/window/Window.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/random.hpp>
#include <algorithm>
#include <iostream>
#include <string_view>

const vke::EngineConfig ENGINE_CONFIG {
  .window {
    .width = 800,
    .height = 600,
    .title = "Render Object",
    .closeOnEscape = true
  },
  .camera {
    .position = { 0.0f, 5.0f, -15.0f }
  }
};

constexpr std::array AVAILABLE_PIPELINES {
  vke::PipelineType::bumpyCurtain,
  vke::PipelineType::curtain,
  vke::PipelineType::ellipticalDots,
  vke::PipelineType::noisyEllipticalDots,
  vke::PipelineType::object
};

const char* getPipelineTypeName(vke::PipelineType type);

bool hasFlag(int argc, char** argv, std::string_view flag);

// The hidden --cycle-pipelines steps through every pipeline type, so --debug-view velocity meets each one
void pipelineTypeGui(vke::PipelineType& currentPipeline, bool cycle);

void fullscreenGui(const std::shared_ptr<vke::Window>& window);

void linesGui(const std::shared_ptr<vke::Renderer3D>& r3d);

std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer);

bool isCurtainPipeline(vke::PipelineType type);

std::shared_ptr<vke::RenderObject> createCubeObject(const vke::VulkanEngine& renderer);

std::shared_ptr<vke::RenderObject> createCurtainObject(const vke::VulkanEngine& renderer);

std::shared_ptr<vke::RenderObject> createIconObject(const vke::VulkanEngine& renderer);

// The hidden --cycle-pipelines switches the pipeline type every this many frames
constexpr int CYCLE_FRAMES = 120;

int main(const int argc, char** argv)
{
  try
  {
    vke::VulkanEngine renderer(ENGINE_CONFIG);

    const auto sceneView = renderer.getRenderingManager()->createView({ .name = "Scene View", .camera = renderer.getCamera(), .postProcess = parsePostProcessArgs(argc, argv) });

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto cubeObject = createCubeObject(renderer);

    const auto curtainObject = createCurtainObject(renderer);

    // Rasterized over the ray traced image, so the floor hides its lower half in both modes
    const auto iconObject = createIconObject(renderer);

    const auto lights = createLights(renderer);

    auto currentPipeline = vke::PipelineType::object;

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    const auto window = renderer.getWindow();
    // A raw pointer: the window owns its listeners, so holding a shared_ptr in one would keep it alive forever.
    auto fullscreenKeyListener = window->on<vke::KeyCallbackEvent>([w = window.get()](const vke::KeyCallbackEvent& e) {
      if (e.key == GLFW_KEY_F11 && e.action == GLFW_PRESS && !ImGui::GetIO().WantTextInput)
      {
        w->setFullscreen(!w->isFullscreen());
      }
    });

    while (renderer.isActive())
    {
      displayGui(renderer.getImGuiInstance(), lights, { cubeObject, curtainObject }, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      pipelineTypeGui(currentPipeline, hasFlag(argc, argv, "--cycle-pipelines"));

      fullscreenGui(window);

      linesGui(r3d);

      r3d->renderObject(isCurtainPipeline(currentPipeline) ? curtainObject : cubeObject, currentPipeline);

      r3d->renderObject(iconObject, vke::PipelineType::texturedPlane);

      for (const auto& light : lights)
      {
        renderer.getLightingManager()->renderLight(light);
      }

      renderer.render();
    }

    window->removeListener(fullscreenKeyListener);
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

const char* getPipelineTypeName(const vke::PipelineType type)
{
  switch (type)
  {
    case vke::PipelineType::bumpyCurtain: return "Bumpy Curtain";
    case vke::PipelineType::curtain: return "Curtain";
    case vke::PipelineType::ellipticalDots: return "Elliptical Dots";
    case vke::PipelineType::noisyEllipticalDots: return "Noisy Elliptical Dots";
    case vke::PipelineType::object: return "Object";
    default: return "Unknown";
  }
}

bool hasFlag(const int argc, char** argv, const std::string_view flag)
{
  return std::any_of(argv + 1, argv + argc, [flag](const char* arg) { return arg == flag; });
}

void pipelineTypeGui(vke::PipelineType& currentPipeline, const bool cycle)
{
  if (cycle)
  {
    static int frame = 0;
    currentPipeline = AVAILABLE_PIPELINES[(frame++ / CYCLE_FRAMES) % AVAILABLE_PIPELINES.size()];
  }

  ImGui::Begin("Rendering");
  if (ImGui::BeginCombo("Pipeline Type", getPipelineTypeName(currentPipeline)))
  {
    for (const auto pipeline : AVAILABLE_PIPELINES)
    {
      if (ImGui::Selectable(getPipelineTypeName(pipeline), currentPipeline == pipeline))
      {
        currentPipeline = pipeline;
      }
    }
    ImGui::EndCombo();
  }
  ImGui::End();
}

void fullscreenGui(const std::shared_ptr<vke::Window>& window)
{
  ImGui::Begin("Rendering");
  if (bool fullscreen = window->isFullscreen(); ImGui::Checkbox("Fullscreen (F11)", &fullscreen))
  {
    window->setFullscreen(fullscreen);
  }
  ImGui::End();
}

void linesGui(const std::shared_ptr<vke::Renderer3D>& r3d)
{
  // Above the floor and beside the cube, so depth testing doesn't hide the axes.
  constexpr glm::vec3 axesOrigin { -4.0f, 2.0f, -4.0f };
  r3d->renderLine(axesOrigin, axesOrigin + glm::vec3(3, 0, 0), { 1, 0, 0, 1 }, 3.0f);
  r3d->renderLine(axesOrigin, axesOrigin + glm::vec3(0, 3, 0), { 0, 1, 0, 1 }, 3.0f);
  r3d->renderLine(axesOrigin, axesOrigin + glm::vec3(0, 0, 3), { 0, 0, 1, 1 }, 3.0f);

  // One of each shape in a row above the floor
  constexpr float z = 5.0f;
  r3d->renderBox(glm::translate(glm::mat4(1.0f), { -7, 2, z }), glm::vec3(0.8f, 0.5f, 0.6f), { .color = { 1, 0.6f, 0, 1 } });
  r3d->renderSphere({ -4.5f, 2, z }, 0.9f, { .color = { 0, 1, 1, 1 } });
  r3d->renderCapsule({ -2, 1.2f, z }, { -2, 2.8f, z }, 0.6f, { .color = { 1, 0, 1, 1 } });
  r3d->renderCylinder({ 0, 1.2f, z }, { 0, 2.8f, z }, 0.7f, { .color = { 1, 1, 0, 1 } });
  r3d->renderCone({ 2, 3, z }, { 2, 1.2f, z }, 0.8f, { .color = { 0.5f, 1, 0.5f, 1 } });
  r3d->renderArrow({ 3.8f, 1.2f, z }, { 3.8f, 3, z }, { .color = { 1, 0.4f, 0.4f, 1 }, .width = 2.0f });
  r3d->renderAxes(glm::translate(glm::mat4(1.0f), { 5.2f, 1.2f, z }), 1.5f);
  r3d->renderFrustum(glm::perspectiveFov(glm::radians(40.0f), 4.0f, 3.0f, 0.5f, 3.0f) * glm::lookAt(glm::vec3(7, 2, z), glm::vec3(7, 2, z + 1), glm::vec3(0, 1, 0)), { .color = { 1, 1, 1, 1 } });

  // The same arrow through the floor in each depth mode, left to right as the camera sees them: tested is cut off
  // below the floor, x-ray shows that part dimmer, and on-top never hides.
  constexpr glm::vec4 arrowColor { 1, 0.4f, 0.4f, 1 };
  r3d->renderArrow({ 1.5f, -2, -1 }, { 1.5f, 2, -1 }, { .color = arrowColor, .width = 3.0f, .depth = vke::DebugDepth::tested });
  r3d->renderArrow({ 0, -2, -1 }, { 0, 2, -1 }, { .color = arrowColor, .width = 3.0f, .depth = vke::DebugDepth::xray });
  r3d->renderArrow({ -1.5f, -2, -1 }, { -1.5f, 2, -1 }, { .color = arrowColor, .width = 3.0f, .depth = vke::DebugDepth::onTop });

  ImGui::Begin("Rendering");
  if (ImGui::Button("Emit Lines (3 s)"))
  {
    for (int i = 0; i < 20; ++i)
    {
      r3d->renderLine(glm::vec3(0, 4, 0) + glm::ballRand(4.0f), glm::vec3(0, 4, 0) + glm::ballRand(4.0f), { glm::linearRand(glm::vec3(0.2f), glm::vec3(1.0f)), 0.8f },
                      glm::linearRand(1.0f, 6.0f), 3.0f);
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Clear Lines"))
  {
    r3d->clearLines();
  }
  ImGui::End();
}

std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer)
{
  return {
    renderer.getLightingManager()->createPointLight({0, 1.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.1f, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({5.0f, 1.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({-5.0f, 1.5f, -5.0f}, {0.5f, 0.5f, 1.0f}, 0, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({5.0f, 1.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.5f, 1.0f),
    renderer.getLightingManager()->createPointLight({-5.0f, 1.5f, 5.0f}, {1.0f, 0.5f, 1.0f}, 0, 0.5f, 1.0f)
  };
}

bool isCurtainPipeline(const vke::PipelineType type)
{
  return type == vke::PipelineType::curtain || type == vke::PipelineType::bumpyCurtain;
}

std::shared_ptr<vke::RenderObject> createCubeObject(const vke::VulkanEngine& renderer)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");

  const auto cubeModel = renderer.getAssetManager()->loadModel("assets/models/square.glb");

  const auto cubeObject = renderer.getAssetManager()->loadRenderObject(texture, specularMap, cubeModel);
  cubeObject->setPosition({ 0, 0, 0 });

  return cubeObject;
}

std::shared_ptr<vke::RenderObject> createCurtainObject(const vke::VulkanEngine& renderer)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");

  const auto curtainModel = renderer.getAssetManager()->loadModel("assets/models/curtain.glb");

  const auto curtainObject = renderer.getAssetManager()->loadRenderObject(texture, specularMap, curtainModel);
  curtainObject->setPosition({ 0, 0, 5 });

  return curtainObject;
}

std::shared_ptr<vke::RenderObject> createIconObject(const vke::VulkanEngine& renderer)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/cubeMap/nvposx.bmp", false);
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");

  const auto planeModel = renderer.getAssetManager()->loadModel("assets/models/curtain.glb");

  // Half sunk into the floor, so the floor hides the lower part
  const auto iconObject = renderer.getAssetManager()->loadRenderObject(texture, specularMap, planeModel);
  iconObject->setPosition({ 3.0f, 0.0f, -1.0f });
  iconObject->setScale(0.3f);

  return iconObject;
}
