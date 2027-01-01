// A two-sided sheet: one upright quad over a floor, with one light in front of it or behind it, seen from either side.
// The sheet is lit on the side the light is on and casts its shadow on the floor whichever side that is.
//
// --one-sided        leaves the sheet one-sided, which shows it only from the front
// --camera-back      looks at the sheet from behind
// --light-back       puts the light behind the sheet
// --light TYPE       directional (default), point or spot
// --pipeline NAME    object (default), dots, noisy, cubemap, curtain, bumpy or snake
// --mirrored         mirrors the sheet, which looks the same
// --forward          shades the view forward instead of deferred
// --raster           draws without ray tracing
// --taa              turns on temporal anti-aliasing
// --refract R        the sheet's refractivity, seen through when ray tracing
// --glass            adds a refractive block beside the sheet
// --mirror-floor     makes the floor reflect the sheet, seen when ray tracing
// --outline          outlines the sheet
// --pick             puts the cursor, for the engine only, on the sheet and prints how often it was picked
// --frames N         runs N frames and exits
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/lighting/lights/SpotLight.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <array>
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

  constexpr glm::vec3 s_sheetCenter { 0.0f, 1.5f, 0.0f };
  constexpr uint32_t s_sheetCells = 64;

  struct Options {
    vke::PipelineType pipeline = vke::PipelineType::object;
    std::string light = "directional";
    float refractivity = 0.0f;
    uint32_t frames = 0;
    bool oneSided = false;
    bool cameraBack = false;
    bool lightBack = false;
    bool mirrored = false;
    bool forward = false;
    bool raster = false;
    bool taa = false;
    bool glass = false;
    bool mirrorFloor = false;
    bool outline = false;
    bool pick = false;
  };

  struct Scene {
    std::shared_ptr<vke::RenderObject> sheet;
    std::shared_ptr<vke::RenderObject> floor;
    std::shared_ptr<vke::RenderObject> block;
    std::shared_ptr<vke::Light> light;
  };

  // Where --pick puts the cursor
  struct Cursor {
    float x = 0.0f;
    float y = 0.0f;
  };

  vke::PipelineType parsePipeline(const std::string_view name)
  {
    using vke::PipelineType;
    constexpr std::array<std::pair<std::string_view, PipelineType>, 7> pipelines {{
      { "object", PipelineType::object },
      { "dots", PipelineType::ellipticalDots },
      { "noisy", PipelineType::noisyEllipticalDots },
      { "cubemap", PipelineType::cubeMap },
      { "curtain", PipelineType::curtain },
      { "bumpy", PipelineType::bumpyCurtain },
      { "snake", PipelineType::snake }
    }};

    for (const auto& [known, type] : pipelines)
    {
      if (name == known) return type;
    }

    throw std::invalid_argument("unknown pipeline " + std::string(name));
  }

  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    const std::array<std::pair<std::string_view, bool*>, 10> switches {{
      { "--one-sided", &options.oneSided },
      { "--camera-back", &options.cameraBack },
      { "--light-back", &options.lightBack },
      { "--mirrored", &options.mirrored },
      { "--forward", &options.forward },
      { "--raster", &options.raster },
      { "--taa", &options.taa },
      { "--glass", &options.glass },
      { "--mirror-floor", &options.mirrorFloor },
      { "--outline", &options.outline }
    }};

    for (const auto& [name, value] : switches)
    {
      if (flag == name)
      {
        *value = true;
        return true;
      }
    }

    options.pick = options.pick || flag == "--pick";

    return flag == "--pick";
  }

  void parseValue(const std::string_view flag,
                  const std::string& value,
                  Options& options)
  {
    if (flag == "--light") options.light = value;
    else if (flag == "--pipeline") options.pipeline = parsePipeline(value);
    else if (flag == "--refract") options.refractivity = std::stof(value);
    else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(value));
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

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 800,
        .height = 600,
        .title = "Two Sided",
        .closeOnEscape = true
      },
      .imGui {
        .useDockspace = false
      },
      .rendering {
        .rayTracingEnabled = !options.raster
      }
    };
  }

  // A rectangle from its corners, counter-clockwise seen from the side its normal points to
  std::shared_ptr<vke::RenderObject> createQuad(vke::AssetManager& assets,
                                                const char* texture,
                                                const std::array<glm::vec3, 4>& corners,
                                                const glm::vec3 normal)
  {
    constexpr std::array<glm::vec2, 4> texCoords {{ { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f } }};
    constexpr std::array<uint32_t, 6> indices { 0u, 1u, 2u, 0u, 2u, 3u };
    std::vector<vke::Vertex> vertices;

    for (size_t i = 0; i < corners.size(); ++i)
    {
      vertices.push_back({ .pos = corners[i], .normal = normal, .texCoord = texCoords[i] });
    }

    return assets.loadRenderObject(assets.loadTexture(texture),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   assets.createModel(vertices, indices));
  }

  // The sheet, cut into a grid for the curtain pipelines to bend. It is 2 by 2 around s_sheetCenter and its front
  // faces -z.
  std::shared_ptr<vke::RenderObject> createSheet(vke::AssetManager& assets)
  {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
    constexpr uint32_t row = s_sheetCells + 1;

    for (uint32_t i = 0; i < row * row; ++i)
    {
      const glm::vec2 uv = glm::vec2(i % row, i / row) / static_cast<float>(s_sheetCells);
      const glm::vec3 position = s_sheetCenter + glm::vec3(1.0f - 2.0f * uv.x, 1.0f - 2.0f * uv.y, 0.0f);
      vertices.push_back({ .pos = position, .normal = { 0.0f, 0.0f, -1.0f }, .texCoord = uv });
    }

    for (uint32_t cell = 0; cell < s_sheetCells * s_sheetCells; ++cell)
    {
      const uint32_t a = cell + cell / s_sheetCells;

      for (const uint32_t index : { a, a + row, a + 1, a + 1, a + row, a + row + 1 })
      {
        indices.push_back(index);
      }
    }

    return assets.loadRenderObject(assets.loadTexture("assets/textures/white.png"),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   assets.createModel(vertices, indices));
  }

  std::shared_ptr<vke::Light> createLight(vke::LightingManager& lighting,
                                          const Options& options)
  {
    // Downward and to the side, so the sheet's shadow lands beside it
    const glm::vec3 direction = glm::normalize(glm::vec3(0.9f, -1.0f, options.lightBack ? -0.8f : 0.8f));
    const glm::vec3 position = s_sheetCenter - 4.0f * direction;

    if (options.light == "directional")
    {
      return lighting.createDirectionalLight(direction, glm::vec3(1.0f), 0.018f, 0.574f, 0.0f);
    }

    if (options.light == "point")
    {
      return lighting.createPointLight(position, glm::vec3(1.0f), 0.018f, 0.574f, 0.0f);
    }

    auto light = lighting.createSpotLight(position, glm::vec3(1.0f), 0.018f, 0.574f, 0.0f);
    const auto spot = std::static_pointer_cast<vke::SpotLight>(light);
    spot->setDirection(direction);
    spot->setConeAngle(40.0f);

    return light;
  }

  Scene createScene(const vke::VulkanEngine& renderer,
                    const Options& options)
  {
    const auto assets = renderer.getAssetManager();

    Scene scene {
      .sheet = createSheet(*assets),
      .floor = createQuad(*assets, "assets/textures/white.png",
                          {{ { 6.0f, 0.0f, -6.0f }, { -6.0f, 0.0f, -6.0f }, { -6.0f, 0.0f, 6.0f }, { 6.0f, 0.0f, 6.0f } }},
                          { 0.0f, 1.0f, 0.0f }),
      .light = createLight(*renderer.getLightingManager(), options)
    };

    scene.sheet->setTwoSided(!options.oneSided);
    scene.sheet->setRefractivity(options.refractivity);
    scene.floor->setReflectivity(options.mirrorFloor ? 0.5f : 0.0f);

    if (options.mirrored)
    {
      scene.sheet->setScale(glm::vec3(-1.0f, 1.0f, 1.0f));
    }

    if (options.glass)
    {
      scene.block = createQuad(*assets, "assets/textures/white.png",
                               {{ { -1.5f, 0.5f, -0.5f }, { -2.5f, 0.5f, -0.5f }, { -2.5f, 1.5f, -0.5f },
                                  { -1.5f, 1.5f, -0.5f } }},
                               { 0.0f, 0.0f, -1.0f });
      scene.block->setRefractivity(0.9f);
      scene.block->setIndexOfRefraction(1.5f);
    }

    return scene;
  }

  glm::vec3 cameraPosition(const Options& options)
  {
    return { 0.0f, 4.0f, options.cameraBack ? 6.0f : -6.0f };
  }

  void placeCamera(vke::View& view,
                   const Options& options)
  {
    const glm::vec3 position = cameraPosition(options);
    view.setCameraParameters(position, glm::lookAt(position, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }));
  }

  // Puts the cursor on the sheet's middle in the view, which fills the window
  void aimAtSheet(const vke::View& view,
                  Cursor& cursor)
  {
    const auto rect = view.getRect();
    glm::mat4 projection = glm::perspective(glm::radians(view.getFieldOfView()), rect.width / rect.height,
                                            view.getNearPlane(), view.getFarPlane());
    projection[1][1] *= -1.0f;

    const glm::vec4 clip = projection * view.getViewMatrix() * glm::vec4(s_sheetCenter, 1.0f);

    cursor.x = rect.x + (clip.x / clip.w * 0.5f + 0.5f) * rect.width;
    cursor.y = rect.y + (clip.y / clip.w * 0.5f + 0.5f) * rect.height;
  }

  // Queued after the window's own mouse events, so it wins; the real cursor is not touched
  void addCursorHook(Cursor& cursor)
  {
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.UserData = &cursor;
    hook.Callback = [](ImGuiContext* context, ImGuiContextHook* self) {
      const auto* position = static_cast<const Cursor*>(self->UserData);
      context->IO.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
      context->IO.AddMousePosEvent(position->x, position->y);
    };

    ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene,
                   const Options& options,
                   bool& picked)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.floor, vke::PipelineType::object);
    r3d->renderObject(scene.sheet, options.pipeline, options.pick ? &picked : nullptr);

    if (scene.block)
    {
      r3d->renderObject(scene.block, vke::PipelineType::object);
    }

    if (options.outline)
    {
      r3d->renderOutline(scene.sheet, { 1.0f, 0.5f, 0.0f, 1.0f });
    }

    renderer.getLightingManager()->renderLight(scene.light);
  }

  void run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = vke::ViewPresentation::mainWindow
    }));
    view->setShading(options.forward ? vke::ViewShading::forward : vke::ViewShading::deferred);

    auto postProcess = view->getPostProcessSettings();
    postProcess.taa.enabled = options.taa;
    view->setPostProcessSettings(postProcess);

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    const Scene scene = createScene(renderer, options);
    Cursor cursor;

    if (options.pick)
    {
      addCursorHook(cursor);
    }

    bool picked = false;
    uint32_t pickedFrames = 0;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      placeCamera(*view, options);

      if (options.pick && view->getRect().height > 0.0f)
      {
        aimAtSheet(*view, cursor);
      }

      submitScene(renderer, scene, options, picked);
      renderer.render();
      pickedFrames += picked ? 1u : 0u;
    }

    if (options.pick)
    {
      std::cout << "sheet picked in " << pickedFrames << " frames\n";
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
