// Scrolling textures: a belt whose texture the engine scrolls, a tread beside it scrolled the other way with the same
// model and material, and a cut out textured plane that can be picked and outlined.
//
// --raster           draws without ray tracing
// --forward          forward shading
// --main-window      the view fills the window, with no ImGui windows
// --second-view      a second view of the scene, which must not scroll it faster
// --scroll U,V       the belt's scroll speed in texture repeats per second (default 0.25,0)
// --offset U,V       the belt's and the plane's texture offset
// --scale U,V        their texture scale
// --step U,V         adds this to the offset each frame, a deterministic motion that captures can compare
// --baked            builds the offset and scale into the models' texture coordinates instead
// --pipeline NAME    the belt's pipeline: object (default), magnifyWhirlMosaic or ellipticalDots
// --far              moves the camera far away, to see the smaller mip levels
// --mirror           stands a mirror behind the belts, so that ray tracing shows their texture in it
// --taa              temporal anti-aliasing
// --pick X,Y         holds the cursor at this fraction of the view and prints what it picks of the plane
// --frames N         runs N frames, prints the scroll and the frame statistics, and exits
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
#include <imgui_internal.h>
#include <array>
#include <chrono>
#include <cmath>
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

  struct Options {
    glm::vec2 scroll { 0.25f, 0.0f };
    glm::vec2 offset { 0.0f };
    glm::vec2 scale { 1.0f };
    glm::vec2 step { 0.0f };
    glm::vec2 pick { -1.0f };
    vke::PipelineType pipeline = vke::PipelineType::object;
    uint32_t frames = 0;
    bool raster = false;
    bool forward = false;
    bool mainWindow = false;
    bool secondView = false;
    bool baked = false;
    bool far = false;
    bool mirror = false;
    bool taa = false;
  };

  glm::vec2 parsePair(const std::string& text)
  {
    const size_t comma = text.find(',');

    if (comma == std::string::npos)
    {
      throw std::invalid_argument("expected U,V, got " + text);
    }

    return { std::stof(text.substr(0, comma)), std::stof(text.substr(comma + 1)) };
  }

  bool parseSwitch(Options& options,
                   const std::string_view flag)
  {
    const std::array<std::pair<std::string_view, bool*>, 8> switches {{
      { "--raster", &options.raster }, { "--forward", &options.forward }, { "--main-window", &options.mainWindow },
      { "--second-view", &options.secondView }, { "--baked", &options.baked }, { "--far", &options.far },
      { "--mirror", &options.mirror }, { "--taa", &options.taa }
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

  vke::PipelineType parsePipeline(const std::string_view name)
  {
    for (const auto type : { vke::PipelineType::object, vke::PipelineType::magnifyWhirlMosaic,
                             vke::PipelineType::ellipticalDots })
    {
      if (name == vke::pipelineTypeName(type))
      {
        return type;
      }
    }

    throw std::invalid_argument("unknown --pipeline");
  }

  void parseValue(Options& options,
                  const std::string_view flag,
                  const std::string& value)
  {
    if (flag == "--scroll") options.scroll = parsePair(value);
    else if (flag == "--offset") options.offset = parsePair(value);
    else if (flag == "--scale") options.scale = parsePair(value);
    else if (flag == "--step") options.step = parsePair(value);
    else if (flag == "--pick") options.pick = parsePair(value);
    else if (flag == "--pipeline") options.pipeline = parsePipeline(value);
    else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(value));
    else throw std::invalid_argument("unknown flag " + std::string(flag));
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (parseSwitch(options, flag))
      {
        continue;
      }

      if (i + 1 >= argc)
      {
        throw std::invalid_argument(std::string(flag) + " needs a value");
      }

      parseValue(options, flag, argv[++i]);
    }

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Conveyor",
        .closeOnEscape = true
      },
      .imGui {
        .useDockspace = !options.mainWindow
      },
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = vke::PresentMode::fifo
      }
    };
  }

  // A rectangle from its corner and two edges, facing edgeU x edgeV, with the given repeats of the texture along them.
  // A baked one carries the transform in its texture coordinates.
  std::shared_ptr<vke::Model> createQuad(vke::AssetManager& assets,
                                         const glm::vec3 corner,
                                         const glm::vec3 edgeU,
                                         const glm::vec3 edgeV,
                                         const glm::vec2 repeats,
                                         const Options& options)
  {
    const std::array<glm::vec2, 4> ends {{ { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } }};
    const glm::vec3 normal = glm::normalize(glm::cross(edgeU, edgeV));

    std::array<vke::Vertex, 4> vertices {};

    for (size_t i = 0; i < vertices.size(); ++i)
    {
      // v runs down the image as the edge goes up
      glm::vec2 uv = glm::vec2(ends[i].x, 1.0f - ends[i].y) * repeats;

      if (options.baked)
      {
        uv = uv * options.scale + options.offset;
      }

      vertices[i] = { .pos = corner + edgeU * ends[i].x + edgeV * ends[i].y, .normal = normal, .texCoord = uv };
    }

    constexpr std::array<uint32_t, 6> indices { 0, 1, 2, 0, 2, 3 };

    return assets.createModel(vertices, indices);
  }

  struct Scene {
    std::shared_ptr<vke::RenderObject> floor;
    std::shared_ptr<vke::RenderObject> belt;
    std::shared_ptr<vke::RenderObject> tread;
    std::shared_ptr<vke::RenderObject> plane;
    std::shared_ptr<vke::RenderObject> mirror;
    std::shared_ptr<vke::Light> light;
  };

  std::shared_ptr<vke::RenderObject> createObject(vke::AssetManager& assets,
                                                  const char* texture,
                                                  const std::shared_ptr<vke::Model>& model)
  {
    return assets.loadRenderObject(assets.loadTexture(texture),
                                   assets.loadTexture("assets/textures/blank_specular.png"), model);
  }

  Scene createScene(const vke::VulkanEngine& renderer,
                    const Options& options)
  {
    const auto assets = renderer.getAssetManager();
    Options plain = options;
    plain.baked = false;

    Scene scene;

    scene.floor = createObject(*assets, "assets/textures/checker.png",
                               createQuad(*assets, { -10, -0.5f, 8 }, { 20, 0, 0 }, { 0, 0, -16 }, { 2, 2 }, plain));

    // Two belts from one model and material, which draw as one instanced run whatever their offsets
    const auto beltModel = createQuad(*assets, { -4, 0, 1 }, { 8, 0, 0 }, { 0, 0, -2 }, { 4, 1 }, options);
    scene.belt = createObject(*assets, "assets/textures/texture.jpg", beltModel);
    scene.tread = assets->loadRenderObject(
      std::static_pointer_cast<vke::Texture2D>(scene.belt->getTexture()),
      std::static_pointer_cast<vke::Texture2D>(scene.belt->getSpecularMap()), beltModel);
    scene.tread->setPosition({ 0, 0, 3 });

    scene.plane = createObject(*assets, "assets/textures/icon_ring.png",
                               createQuad(*assets, { -1, 0.5f, -0.5f }, { 2, 0, 0 }, { 0, 2, 0 }, { 1, 1 }, options));

    scene.mirror = createObject(*assets, "assets/textures/white.png",
                                createQuad(*assets, { -5, -0.5f, 6 }, { 0, 4, 0 }, { 10, 0, 0 }, { 1, 1 }, plain));
    scene.mirror->setReflectivity(1.0f);

    scene.light = renderer.getLightingManager()->createDirectionalLight({ 0.2f, -1.0f, 0.5f }, { 1, 1, 1 },
                                                                        0.32f, 0.68f, 0.0f);

    return scene;
  }

  void applyTransforms(const Scene& scene,
                       const Options& options,
                       const uint32_t frame)
  {
    const glm::vec2 stepped = options.step * static_cast<float>(frame);

    for (const auto& object : { scene.belt, scene.tread, scene.plane })
    {
      if (!options.baked)
      {
        object->setTextureScale(options.scale);
        object->setTextureOffset(options.offset + stepped);
      }
    }

    // A step stands in for the scroll, which would move between the runs a capture compares
    if (options.step == glm::vec2(0.0f) && !options.baked)
    {
      scene.belt->setTextureScroll(options.scroll);
      scene.tread->setTextureScroll(-options.scroll);
    }
  }

  void placeCamera(vke::View& view,
                   const bool far)
  {
    const glm::vec3 target { 0.0f, 0.3f, 1.0f };
    const glm::vec3 position = target + glm::vec3(0.0f, 3.5f, -7.0f) * (far ? 6.0f : 1.0f);

    view.setCameraParameters(position, glm::lookAt(position, target, { 0.0f, 1.0f, 0.0f }));
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene,
                   const Options& options,
                   bool& picked)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.floor, vke::PipelineType::object);
    r3d->renderObject(scene.belt, options.pipeline);
    r3d->renderObject(scene.tread, vke::PipelineType::object);
    r3d->renderObject(scene.plane, vke::PipelineType::texturedPlane, options.pick.x < 0.0f ? nullptr : &picked);
    r3d->renderOutline(scene.plane, { 0.0f, 1.0f, 0.0f, 1.0f });

    if (options.mirror)
    {
      r3d->renderObject(scene.mirror, vke::PipelineType::object);
    }

    renderer.getLightingManager()->renderLight(scene.light);
  }

  // Holds the cursor at a fraction of the view's window, after the backend queued the real one
  struct Cursor {
    glm::vec2 fraction;
    const char* window;

    static void hook(ImGuiContext*,
                     ImGuiContextHook* hook)
    {
      const auto* cursor = static_cast<const Cursor*>(hook->UserData);
      const ImGuiViewport* viewport = ImGui::GetMainViewport();
      ImVec2 position = viewport->Pos;
      ImVec2 size = viewport->Size;

      if (const ImGuiWindow* window = ImGui::FindWindowByName(cursor->window))
      {
        position = window->InnerRect.Min;
        size = window->InnerRect.GetSize();
      }

      ImGui::GetIO().AddMouseViewportEvent(viewport->ID);
      ImGui::GetIO().AddMousePosEvent(position.x + size.x * cursor->fraction.x,
                                      position.y + size.y * cursor->fraction.y);
    }
  };

  // The belt's scroll as the engine accumulated it, unwrapped, against the application's own clock
  struct ScrollLog {
    std::chrono::steady_clock::time_point previousTime;
    float previousOffset = 0.0f;
    double distance = 0.0;
    double seconds = 0.0;
    double worstError = 0.0;
    uint32_t samples = 0;

    void record(const vke::RenderObject& belt,
                const uint32_t frame)
    {
      const auto now = std::chrono::steady_clock::now();
      const float offset = belt.getTextureScrollOffset().x;

      // The first frames' times are those of loading and docking
      if (frame > 30)
      {
        const double elapsed = std::chrono::duration<double>(now - previousTime).count();
        const double moved = std::remainder(offset - previousOffset, 2.0f);
        const double error = std::abs(moved - belt.getTextureScroll().x * elapsed);

        distance += moved;
        seconds += elapsed;
        worstError = std::max(worstError, error);
        ++samples;

        if (frame <= 40)
        {
          std::cout << "frame " << frame << ": " << elapsed * 1000.0 << " ms, moved " << moved << " repeats\n";
        }
      }

      previousTime = now;
      previousOffset = offset;
    }

    void print() const
    {
      if (samples > 0 && seconds > 0.0)
      {
        std::cout << "scroll over " << samples << " frames: " << distance / seconds << " repeats/s, worst frame error "
                  << worstError << " repeats\n";
      }
    }
  };

  void printStatistics(const vke::VulkanEngine& renderer)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    std::cout << "draws " << statistics.commands.drawCalls << ", instances " << statistics.commands.instances
              << ", dispatches " << statistics.commands.dispatches << ", traces " << statistics.commands.traceRays
              << ", pending upload bytes " << statistics.pendingUploadBytes << ", allocations "
              << statistics.memory.allocationCount << ", engine bytes " << statistics.memory.engineUsedBytes
              << ", models " << statistics.resources.models << ", textures " << statistics.resources.textures
              << ", materials " << statistics.resources.materials << '\n';
  }

  std::shared_ptr<vke::View> createView(const vke::VulkanEngine& renderer,
                                        const Options& options,
                                        const char* name)
  {
    auto view = renderer.getRenderingManager()->createView(testView({
      .name = name,
      .presentation = options.mainWindow ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow,
      .shading = options.forward ? vke::ViewShading::forward : vke::ViewShading::deferred,
      .postProcess { .taa { .enabled = options.taa } }
    }));

    placeCamera(*view, options.far);

    return view;
  }

  void run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto view = createView(renderer, options, "Scene View");
    const auto second = options.secondView ? createView(renderer, options, "Second View") : nullptr;

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    Cursor cursor { options.pick, "Scene View" };

    if (options.pick.x >= 0.0f)
    {
      ImGuiContextHook hook;
      hook.Type = ImGuiContextHookType_NewFramePre;
      hook.Callback = Cursor::hook;
      hook.UserData = &cursor;
      ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
    }

    const Scene scene = createScene(renderer, options);
    ScrollLog log;
    bool picked = false;
    uint32_t pickedFrames = 0;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      // The dock tree is built by the first frame
      if (frame == 1 && !options.mainWindow)
      {
        renderer.getImGuiInstance()->dockCenter("Scene View");
      }

      applyTransforms(scene, options, frame);
      submitScene(renderer, scene, options, picked);
      renderer.render();
      log.record(*scene.belt, frame);
      pickedFrames += picked ? 1 : 0;
    }

    if (options.frames > 0)
    {
      log.print();
      printStatistics(renderer);
      std::cout << "plane picked in " << pickedFrames << " frames\n";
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
