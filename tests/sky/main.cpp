// A view's sky: the Sky window switches presets (day is the engine's default) and edits every setting live, over a floor
// with a few cubes and a mirror that shows the sky too when ray traced. The light follows the preset, and the sun or
// moon when it moves.
//
// --preset NAME      starts on day, sunset, night, overcast, space or alien
// --cycle N          moves on to the next preset every N frames
// --second-view      docks a second view, which keeps the preset after the first view's
// --raster           draws without ray tracing
// --main-window      the view fills the window, with no ImGui
// --look-up DEG      tilts the fixed camera of --main-window up
// --frames N         runs N frames and exits
// --fog, --fog-density F, --fog-anisotropy F, --fog-ambient F, --taa, --taa-weight F as in the other apps
#include "SkyPresets.h"
#include "../common/gui.h"
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/lighting/lights/DirectionalLight.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/Sky.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <imgui.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

  constexpr glm::vec3 s_eye { 0.0f, 2.5f, -9.0f };

  struct Options {
    size_t preset = 0;
    uint32_t cycle = 0;
    uint32_t frames = 0;
    float lookUpDegrees = 8.0f;
    bool secondView = false;
    bool raster = false;
    bool mainWindow = false;
    vke::PostProcessSettings postProcess;
  };

  struct Scene {
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::shared_ptr<vke::DirectionalLight> light;
  };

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

  size_t parsePreset(const std::string& text)
  {
    const auto presets = createSkyPresets();

    for (size_t i = 0; i < presets.size(); ++i)
    {
      if (text == presets[i].name)
      {
        return i;
      }
    }

    throw std::invalid_argument("--preset must be day, sunset, night, overcast, space or alien");
  }

  // The flags with no value; false when argv[i] is another one
  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    if (flag == "--second-view") options.secondView = true;
    else if (flag == "--raster") options.raster = true;
    else if (flag == "--main-window") options.mainWindow = true;
    else return false;

    return true;
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (parseSwitch(flag, options)
          || parseFogFlag(argc, argv, i, options.postProcess.fog)
          || parseTaaFlag(argc, argv, i, options.postProcess.taa))
      {
        continue;
      }

      if (flag == "--preset") options.preset = parsePreset(flagValue(argc, argv, i));
      else if (flag == "--cycle") options.cycle = static_cast<uint32_t>(std::stoul(flagValue(argc, argv, i)));
      else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(flagValue(argc, argv, i)));
      else if (flag == "--look-up") options.lookUpDegrees = std::stof(flagValue(argc, argv, i));
      else throw std::invalid_argument("unknown argument: " + std::string(flag) + " (tests/sky/main.cpp lists them)");
    }

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Sky",
        .closeOnEscape = true
      },
      .camera {
        .position = s_eye
      },
      .imGui {
        .useDockspace = !options.mainWindow
      },
      .rendering {
        .rayTracingEnabled = !options.raster
      }
    };
  }

  std::shared_ptr<vke::RenderObject> createCube(const vke::VulkanEngine& renderer,
                                                const char* texture,
                                                const glm::vec3 position,
                                                const glm::vec3 scale)
  {
    const auto assets = renderer.getAssetManager();
    auto cube = assets->loadRenderObject(assets->loadTexture(texture),
                                         assets->loadTexture("assets/textures/blank_specular.png"),
                                         assets->loadModel("assets/models/cube.obj"));
    cube->setPosition(position);
    cube->setScale(scale);

    return cube;
  }

  Scene createScene(const vke::VulkanEngine& renderer)
  {
    constexpr auto white = "assets/textures/white.png";

    Scene scene;
    scene.objects = {
      createCube(renderer, white, { 0.0f, -0.5f, 0.0f }, { 30.0f, 1.0f, 30.0f }),
      createCube(renderer, "assets/textures/container.png", { -3.5f, 0.75f, 1.0f }, glm::vec3(1.5f)),
      createCube(renderer, white, { 0.0f, 0.5f, -1.0f }, glm::vec3(1.0f)),
      createCube(renderer, white, { 3.5f, 1.25f, 2.0f }, glm::vec3(2.5f))
    };

    const auto& mirror = scene.objects.back();
    mirror->setReflectivity(0.9f);
    mirror->setOrientationEuler({ 0.0f, 30.0f, 0.0f });

    scene.light = std::dynamic_pointer_cast<vke::DirectionalLight>(
      renderer.getLightingManager()->createDirectionalLight({ 0.0f, -1.0f, 0.0f }, glm::vec3(1.0f), 0.0f, 0.0f, 0.0f));

    return scene;
  }

  void applyLight(vke::DirectionalLight& light,
                  const SkyPreset& preset)
  {
    light.setDirection(preset.sky.disc.enabled ? -preset.sky.disc.direction : preset.light.direction);
    light.setColor(preset.light.color);
    light.setAmbient(preset.light.ambient);
    light.setDiffuse(preset.light.diffuse);
  }

  bool displayColor(const char* label,
                    glm::vec3& color)
  {
    return ImGui::ColorEdit3(label, value_ptr(color), ImGuiColorEditFlags_Float);
  }

  bool displaySlider(const char* label,
                     float& value,
                     const float low,
                     const float high)
  {
    return ImGui::SliderFloat(label, &value, low, high, "%.3f", ImGuiSliderFlags_AlwaysClamp);
  }

  bool displayDiscControls(vke::SkyDiscSettings& disc)
  {
    bool changed = ImGui::Checkbox("Sun or moon", &disc.enabled);

    changed |= ImGui::SliderFloat3("Direction", value_ptr(disc.direction), -1.0f, 1.0f, "%.3f",
                                   ImGuiSliderFlags_AlwaysClamp);
    changed |= displayColor("Color", disc.color);
    changed |= displaySlider("Radius (degrees)", disc.angularRadiusDegrees, 0.1f, 20.0f);
    changed |= displaySlider("Glow", disc.glowIntensity, 0.0f, 2.0f);
    changed |= displaySlider("Glow falloff", disc.glowFalloff, 1.0f, 1000.0f);

    return changed;
  }

  bool displaySkyControls(vke::SkySettings& sky)
  {
    bool changed = displayColor("Zenith", sky.zenithColor);

    changed |= displayColor("Horizon", sky.horizonColor);
    changed |= displayColor("Ground", sky.groundColor);
    changed |= displaySlider("Horizon falloff", sky.horizonFalloff, 0.1f, 32.0f);

    ImGui::SeparatorText("Disc");
    changed |= displayDiscControls(sky.disc);

    ImGui::SeparatorText("Stars");
    changed |= ImGui::Checkbox("Stars", &sky.stars.enabled);
    changed |= displaySlider("Intensity", sky.stars.intensity, 0.0f, 4.0f);
    changed |= displaySlider("Density", sky.stars.density, 0.0f, 1.0f);

    return changed;
  }

  bool displayPresetButtons(size_t& preset)
  {
    const auto presets = createSkyPresets();
    bool changed = false;

    for (size_t i = 0; i < presets.size(); ++i)
    {
      if (i != 0)
      {
        ImGui::SameLine();
      }

      if (ImGui::RadioButton(presets[i].name, preset == i))
      {
        preset = i;
        changed = true;
      }
    }

    return changed;
  }

  // Applies the preset to the view and the light
  void applyPreset(vke::View& view,
                   const Scene& scene,
                   const size_t preset)
  {
    const SkyPreset chosen = createSkyPresets()[preset];

    view.setSkySettings(chosen.sky);
    applyLight(*scene.light, chosen);
  }

  void displaySkyGui(vke::View& view,
                     const Scene& scene,
                     size_t& preset)
  {
    ImGui::Begin("Sky");

    if (displayPresetButtons(preset))
    {
      applyPreset(view, scene, preset);
    }

    vke::SkySettings sky = view.getSkySettings();

    // The sliders can reach a direction of zero and a typed nan, which the view refuses; it then keeps the sky it has
    if (displaySkyControls(sky) && vke::isValidSkySettings(sky))
    {
      view.setSkySettings(sky);

      if (sky.disc.enabled)
      {
        scene.light->setDirection(-sky.disc.direction);
      }
    }

    ImGui::End();
  }

  void displayGuis(const vke::VulkanEngine& renderer,
                   const uint32_t frame,
                   vke::View& view,
                   const Scene& scene,
                   size_t& preset)
  {
    const auto gui = renderer.getImGuiInstance();

    // The dock tree is built by the first frame
    if (frame == 1)
    {
      gui->dockCenter("Scene View");
      gui->dockRight("Second View");
      gui->dockBottom("Sky");
      gui->dockBottom("Scene Options");
    }

    displaySkyGui(view, scene, preset);
    displaySceneOptions(renderer.getRenderingManager(), renderer.getGpuCapabilities());
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    for (const auto& object : scene.objects)
    {
      renderer.getRenderingManager()->getRenderer3D()->renderObject(object, vke::PipelineType::object);
    }

    renderer.getLightingManager()->renderLight(scene.light);
  }

  std::shared_ptr<vke::View> createSceneView(const vke::VulkanEngine& renderer,
                                             const Options& options)
  {
    auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = options.mainWindow ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow,
      .camera = options.mainWindow ? nullptr : renderer.getCamera(),
      .postProcess = options.postProcess
    }));

    if (options.mainWindow)
    {
      const float pitch = glm::radians(options.lookUpDegrees);
      const glm::vec3 forward { 0.0f, std::sin(pitch), std::cos(pitch) };

      view->setCameraParameters(s_eye, glm::lookAt(s_eye, s_eye + forward, { 0.0f, 1.0f, 0.0f }));
    }

    return view;
  }

  // Shares the camera, so the two skies are seen side by side
  std::shared_ptr<vke::View> createSecondView(const vke::VulkanEngine& renderer,
                                              const Options& options)
  {
    const auto presets = createSkyPresets();

    return renderer.getRenderingManager()->createView(testView({
      .name = "Second View",
      .camera = renderer.getCamera(),
      .postProcess = options.postProcess,
      .sky = presets[(options.preset + 1) % presets.size()].sky
    }));
  }

  void run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto view = createSceneView(renderer, options);
    const auto secondView = options.secondView ? createSecondView(renderer, options) : nullptr;

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    const Scene scene = createScene(renderer);
    size_t preset = options.preset;

    applyPreset(*view, scene, preset);

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      if (options.cycle > 0 && frame > 0 && frame % options.cycle == 0)
      {
        preset = (preset + 1) % createSkyPresets().size();
        applyPreset(*view, scene, preset);
      }

      if (!options.mainWindow)
      {
        displayGuis(renderer, frame, *view, scene, preset);
      }

      submitScene(renderer, scene);
      renderer.render();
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
