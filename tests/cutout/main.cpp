// A fence cut out by its texture's alpha: one upright quad over a floor, before a checkered wall, with one light. Its
// holes show the wall and its shadow has their shape. Nothing moves, so any frame of a run is as good as another.
//
// --check            picks through a hole and on a bar, with the cutoff on and off and from behind, and exits non-zero
//                    if a pick meets the wrong object
// --off              leaves the alpha cutoff at 0, which draws the whole quad
// --on-from N        leaves it at 0 until frame N, after the fence has settled into the static shadow BLAS at 60
// --off-from N       sets it back to 0 at frame N
// --plane            draws the fence with the texturedPlane pipeline, which has a cutoff and both sides of its own
// --two-sided        draws the fence from both sides
// --camera-back      looks at the fence from behind, without the wall
// --light-back       puts the light behind the fence
// --light TYPE       directional (default), point or spot
// --distance D       the camera's distance from the fence (default 6), for how the alpha minifies
// --forward          shades the view forward instead of deferred
// --raster           draws without ray tracing
// --taa              turns on temporal anti-aliasing
// --glass            puts a refractive block before the fence's right half, seen through when ray tracing
// --mirror-floor     makes the floor reflect the fence, seen when ray tracing
// --outline          outlines the fence
// --velocity         shows the velocity buffer while the camera slides sideways
// --texture-offset X --texture-scale S --texture-scroll V
//                    offsets, scales and scrolls (in u, per second) the fence's texture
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

namespace {

  constexpr glm::vec3 s_fenceCenter { 0.0f, 1.5f, 0.0f };
  constexpr float s_cutoff = 0.5f;
  // Frames a pick takes to read the state set before them
  constexpr uint32_t s_checkFrames = 12;

  // fence.png is 4 by 4 holes, bars of 3/8 of a cell between them
  constexpr glm::vec2 s_holeTexCoord { 0.375f, 0.375f };
  constexpr glm::vec2 s_barTexCoord { 0.25f, 0.375f };

  struct Options {
    std::string light = "directional";
    float distance = 6.0f;
    float textureOffset = 0.0f;
    float textureScale = 1.0f;
    float textureScroll = 0.0f;
    uint32_t frames = 0;
    uint32_t onFrom = 0;
    uint32_t offFrom = UINT32_MAX;
    bool check = false;
    bool off = false;
    bool plane = false;
    bool twoSided = false;
    bool cameraBack = false;
    bool lightBack = false;
    bool forward = false;
    bool raster = false;
    bool taa = false;
    bool glass = false;
    bool mirrorFloor = false;
    bool outline = false;
    bool velocity = false;
  };

  struct Scene {
    std::shared_ptr<vke::RenderObject> fence;
    std::shared_ptr<vke::RenderObject> floor;
    std::shared_ptr<vke::RenderObject> wall;
    std::shared_ptr<vke::RenderObject> block;
    std::shared_ptr<vke::Light> light;
  };

  // Where the picks of --check put the cursor
  struct Cursor {
    float x = 0.0f;
    float y = 0.0f;
  };

  struct Picks {
    bool fence = false;
    bool wall = false;
  };

  // One thing --check looks for: what the pick at texCoord on the fence's quad meets
  struct Expectation {
    const char* name;
    glm::vec2 texCoord;
    float cutoff;
    bool twoSided;
    bool cameraBack;
    Picks picks;
    vke::PipelineType pipeline = vke::PipelineType::object;
  };

  constexpr std::array<Expectation, 9> s_expectations {{
    { "a hole shows the wall", s_holeTexCoord, s_cutoff, false, false, { .fence = false, .wall = true } },
    { "a bar is the fence", s_barTexCoord, s_cutoff, false, false, { .fence = true, .wall = false } },
    { "without a cutoff the hole is the fence", s_holeTexCoord, 0.0f, false, false, { .fence = true, .wall = false } },
    { "set again, the hole shows the wall", s_holeTexCoord, s_cutoff, false, false, { .fence = false, .wall = true } },
    { "one-sided, a bar is not met from behind", s_barTexCoord, s_cutoff, false, true, {} },
    { "two-sided, a bar is met from behind", s_barTexCoord, s_cutoff, true, true, { .fence = true, .wall = false } },
    { "two-sided, a hole is not met from behind", s_holeTexCoord, s_cutoff, true, true, {} },
    { "a textured plane's bar is met from behind", s_barTexCoord, 0.0f, false, true, { .fence = true, .wall = false },
      vke::PipelineType::texturedPlane },
    { "a textured plane's hole is not met from behind", s_holeTexCoord, 0.0f, false, true, {},
      vke::PipelineType::texturedPlane }
  }};

  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    const std::array<std::pair<std::string_view, bool*>, 13> switches {{
      { "--check", &options.check },
      { "--off", &options.off },
      { "--plane", &options.plane },
      { "--two-sided", &options.twoSided },
      { "--camera-back", &options.cameraBack },
      { "--light-back", &options.lightBack },
      { "--forward", &options.forward },
      { "--raster", &options.raster },
      { "--taa", &options.taa },
      { "--glass", &options.glass },
      { "--mirror-floor", &options.mirrorFloor },
      { "--outline", &options.outline },
      { "--velocity", &options.velocity }
    }};

    for (const auto& [name, value] : switches)
    {
      if (flag == name)
      {
        *value = true;
        return true;
      }
    }

    return false;
  }

  void parseValue(const std::string_view flag,
                  const std::string& value,
                  Options& options)
  {
    if (flag == "--light") options.light = value;
    else if (flag == "--distance") options.distance = std::stof(value);
    else if (flag == "--texture-offset") options.textureOffset = std::stof(value);
    else if (flag == "--texture-scale") options.textureScale = std::stof(value);
    else if (flag == "--texture-scroll") options.textureScroll = std::stof(value);
    else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(value));
    else if (flag == "--on-from") options.onFrom = static_cast<uint32_t>(std::stoul(value));
    else if (flag == "--off-from") options.offFrom = static_cast<uint32_t>(std::stoul(value));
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
        .title = "Cutout",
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

  // The point of an upright 2 by 2 quad around center that faces -z, at a texture coordinate
  glm::vec3 pointOn(const glm::vec3 center,
                    const glm::vec2 texCoord)
  {
    return center + glm::vec3(1.0f - 2.0f * texCoord.x, 1.0f - 2.0f * texCoord.y, 0.0f);
  }

  // A rectangle from its corners, counter-clockwise seen from the side its normal points to
  std::shared_ptr<vke::RenderObject> createQuad(vke::AssetManager& assets,
                                                const char* texture,
                                                const std::array<glm::vec3, 4>& corners,
                                                const glm::vec3 normal)
  {
    constexpr std::array<glm::vec2, 4> texCoords {{ { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f } }};
    constexpr std::array<uint32_t, 6> indices { 0u, 1u, 2u, 0u, 2u, 3u };
    std::array<vke::Vertex, 4> vertices {};

    for (size_t i = 0; i < corners.size(); ++i)
    {
      vertices[i] = { .pos = corners[i], .normal = normal, .texCoord = texCoords[i] };
    }

    return assets.loadRenderObject(assets.loadTexture(texture),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   assets.createModel(vertices, indices));
  }

  std::shared_ptr<vke::RenderObject> createUpright(vke::AssetManager& assets,
                                                   const char* texture,
                                                   const glm::vec3 center,
                                                   const float size)
  {
    const float half = size / 2.0f;

    return createQuad(assets, texture,
                      {{ center + glm::vec3(half, -half, 0.0f), center + glm::vec3(-half, -half, 0.0f),
                         center + glm::vec3(-half, half, 0.0f), center + glm::vec3(half, half, 0.0f) }},
                      { 0.0f, 0.0f, -1.0f });
  }

  std::shared_ptr<vke::Light> createLight(vke::LightingManager& lighting,
                                          const Options& options)
  {
    // Downward and to the side, so the fence's shadow lands beside it
    const glm::vec3 direction = glm::normalize(glm::vec3(0.9f, -1.0f, options.lightBack ? -0.8f : 0.8f));
    const glm::vec3 position = s_fenceCenter - 4.0f * direction;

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
      .fence = createUpright(*assets, "assets/textures/fence.png", s_fenceCenter, 2.0f),
      .floor = createQuad(*assets, "assets/textures/white.png",
                          {{ { 6.0f, 0.0f, -6.0f }, { -6.0f, 0.0f, -6.0f },
                             { -6.0f, 0.0f, 6.0f }, { 6.0f, 0.0f, 6.0f } }},
                          { 0.0f, 1.0f, 0.0f }),
      .wall = createUpright(*assets, "assets/textures/checker.png", { 0.0f, 1.5f, 3.0f }, 4.0f),
      .light = createLight(*renderer.getLightingManager(), options)
    };

    scene.fence->setTextureOffset(glm::vec2(options.textureOffset, 0.0f));
    scene.fence->setTextureScale(glm::vec2(options.textureScale));
    scene.fence->setTextureScroll(glm::vec2(options.textureScroll, 0.0f));
    scene.floor->setReflectivity(options.mirrorFloor ? 0.5f : 0.0f);

    if (options.glass)
    {
      scene.block = createUpright(*assets, "assets/textures/white.png", { -0.7f, 1.2f, -0.6f }, 1.0f);
      scene.block->setRefractivity(0.9f);
      scene.block->setIndexOfRefraction(1.5f);
    }

    return scene;
  }

  void placeCamera(vke::View& view,
                   const float distance,
                   const bool back,
                   const float slide = 0.0f)
  {
    const glm::vec3 target { slide, 1.0f, 0.0f };
    const glm::vec3 position = target + glm::vec3(0.0f, 0.5f, back ? 1.0f : -1.0f) * distance;
    view.setCameraParameters(position, glm::lookAt(position, target, { 0.0f, 1.0f, 0.0f }));
  }

  // Puts the cursor on a point of the view, which fills the window
  void aimAt(const vke::View& view,
             const glm::vec3 point,
             Cursor& cursor)
  {
    const auto rect = view.getRect();
    glm::mat4 projection = glm::perspective(glm::radians(view.getFieldOfView()), rect.width / rect.height,
                                            view.getNearPlane(), view.getFarPlane());
    projection[1][1] *= -1.0f;

    const glm::vec4 clip = projection * view.getViewMatrix() * glm::vec4(point, 1.0f);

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
                   const vke::PipelineType fencePipeline,
                   const bool back,
                   Picks& picks)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.floor, vke::PipelineType::object);
    r3d->renderObject(scene.fence, fencePipeline, options.check ? &picks.fence : nullptr);

    if (!back)
    {
      r3d->renderObject(scene.wall, vke::PipelineType::object, options.check ? &picks.wall : nullptr);
    }

    if (scene.block)
    {
      r3d->renderObject(scene.block, vke::PipelineType::object);
    }

    if (options.outline)
    {
      r3d->renderOutline(scene.fence, { 1.0f, 0.5f, 0.0f, 1.0f });
    }

    renderer.getLightingManager()->renderLight(scene.light);
  }

  // Runs the frames of one expectation and returns whether the last pick met what it should
  bool meets(vke::VulkanEngine& renderer,
             vke::View& view,
             const Scene& scene,
             const Options& options,
             const Expectation& expected,
             Cursor& cursor)
  {
    Picks picks;

    scene.fence->setAlphaCutoff(expected.cutoff);
    scene.fence->setTwoSided(expected.twoSided);

    for (uint32_t frame = 0; renderer.isActive() && frame < s_checkFrames; ++frame)
    {
      placeCamera(view, options.distance, expected.cameraBack);

      if (view.getRect().height > 0.0f)
      {
        aimAt(view, pointOn(s_fenceCenter, expected.texCoord), cursor);
      }

      submitScene(renderer, scene, options, expected.pipeline, expected.cameraBack, picks);
      renderer.render();
    }

    return picks.fence == expected.picks.fence && picks.wall == expected.picks.wall;
  }

  bool runChecks(vke::VulkanEngine& renderer,
                 vke::View& view,
                 const Scene& scene,
                 const Options& options)
  {
    Cursor cursor;
    addCursorHook(cursor);

    bool passed = true;

    for (const Expectation& expected : s_expectations)
    {
      const bool met = meets(renderer, view, scene, options, expected, cursor);
      std::cout << (met ? "ok: " : "FAIL: ") << expected.name << '\n';
      passed = passed && met;
    }

    return passed;
  }

  void runScene(vke::VulkanEngine& renderer,
                vke::View& view,
                const Scene& scene,
                const Options& options)
  {
    const auto pipeline = options.plane ? vke::PipelineType::texturedPlane : vke::PipelineType::object;
    Picks picks;
    scene.fence->setTwoSided(options.twoSided);

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      const bool cut = !options.off && frame >= options.onFrom && frame < options.offFrom;
      scene.fence->setAlphaCutoff(cut ? s_cutoff : 0.0f);

      const float slide = options.velocity ? 0.05f * static_cast<float>(frame % 40) : 0.0f;
      placeCamera(view, options.distance, options.cameraBack, slide);
      submitScene(renderer, scene, options, pipeline, options.cameraBack, picks);
      renderer.render();
    }
  }

  bool run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = vke::ViewPresentation::mainWindow
    }));
    view->setShading(options.forward ? vke::ViewShading::forward : vke::ViewShading::deferred);

    auto postProcess = view->getPostProcessSettings();
    postProcess.taa.enabled = options.taa;
    postProcess.debugView = options.velocity ? vke::PostDebugView::velocity : vke::PostDebugView::none;
    view->setPostProcessSettings(postProcess);

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    const Scene scene = createScene(renderer, options);

    if (options.check)
    {
      return runChecks(renderer, *view, scene, options);
    }

    runScene(renderer, *view, scene, options);

    return true;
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
