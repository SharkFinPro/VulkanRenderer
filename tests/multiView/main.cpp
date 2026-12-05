#include "../common/gui.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/camera/Camera.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/profiler/FrameStatistics.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/window/Window.h>
#include <source/utilities/TimingSpans.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// How an application uses views. The engine creates none: the app creates one per panel (or one that fills the main
// window) and destroys them between frames.
//
// --raster turns ray tracing off, --main-window runs without the dockspace and shows one view filling the main window,
// and --script adds and removes views by itself, then adds one that is not docked and gives its window a new size every
// frame for 60 frames (a resize builds a new render target and never idles the device), prints the count, mean and max
// CPU time of the profiler's "Views" span over those frames, and closes the window, so a run needs no input.

namespace {

  struct Options {
    bool raster = false;
    bool mainWindow = false;
    bool script = false;
  };

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view arg = argv[i];

      options.raster = options.raster || arg == "--raster";
      options.mainWindow = options.mainWindow || arg == "--main-window";
      options.script = options.script || arg == "--script";
    }

    return options;
  }

  struct SceneObject {
    std::shared_ptr<vke::RenderObject> object;
    bool hovered = false;
  };

  struct ExtraView {
    std::shared_ptr<vke::View> view;
    bool docked = false;
  };

  // Frames a newly shown ImGui window needs before it is drawn, and when the script adds, removes and ends. It adds
  // more views than ImGui's own texture pool could hold, which views must not draw from.
  constexpr int scriptAddFrame = 20;
  constexpr int scriptAddCount = 5;
  constexpr int scriptRemoveFrame = 80;
  constexpr int scriptAddAgainFrame = 90;
  constexpr int scriptEndFrame = 320;

  // A view no dock takes over is resized by the script every frame for scriptResizeFrames, from a few frames after it
  // is created (its ImGui window exists once it has been laid out once).
  constexpr int scriptResizeFrame = 150;
  constexpr int scriptResizeStart = scriptResizeFrame + 4;
  constexpr int scriptResizeFrames = 60;

  // The CPU cost of the "Views" stage (the views' ImGui layout, where a resize happens) over the resize frames. The
  // statistics of a frame arrive a few frames after it, so each is counted once, by its frame number.
  struct ResizeStatistics {
    uint64_t lastFrameNumber = 0;
    int count = 0;
    double sumMilliseconds = 0.0;
    double maxMilliseconds = 0.0;
  };

  void setupScene(const vke::VulkanEngine& renderer,
                  std::vector<SceneObject>& objects,
                  std::vector<std::shared_ptr<vke::RenderObject>>& objectPointers,
                  std::vector<std::shared_ptr<vke::Light>>& lights)
  {
    const auto assets = renderer.getAssetManager();
    const auto texture = assets->loadTexture("assets/textures/container.png");
    const auto specularMap = assets->loadTexture("assets/textures/container_specular.png");
    const auto model = assets->loadModel("assets/models/cube.obj");

    constexpr std::array<glm::vec3, 4> positions {{ { 0, 0, 0 }, { -4, 0, 3 }, { 4, 0, 3 }, { 0, 0, 7 } }};

    for (const glm::vec3& position : positions)
    {
      const auto object = assets->loadRenderObject(texture, specularMap, model);
      object->setPosition(position);
      objects.push_back({ object });
      objectPointers.push_back(object);
    }

    lights.push_back(renderer.getLightingManager()->createPointLight({ 0.0f, -6.0f, -6.0f }, { 1.0f, 1.0f, 1.0f }, 0.15f, 0.8f));
  }

  // A camera of its own at a different place for each view; the engine drives it from that view's input
  std::shared_ptr<vke::View> addView(vke::VulkanEngine& renderer,
                                     const int number)
  {
    const float side = number % 2 == 0 ? 1.0f : -1.0f;
    const float step = static_cast<float>(number % 3);

    const auto camera = std::make_shared<vke::Camera>(vke::EngineConfig::Camera{
      .position = { side * (1.0f + step), -1.0f - 0.5f * step, -9.0f - 2.0f * step }
    });

    return renderer.getRenderingManager()->createView({ .name = "View " + std::to_string(number), .camera = camera });
  }

  // A window docks once the dockspace has its first layout; the views spread over the left, right and top
  void dockViews(const vke::VulkanEngine& renderer,
                 std::vector<ExtraView>& extraViews,
                 bool& viewsPanelDocked,
                 const int frame)
  {
    if (frame < 2)
    {
      return;
    }

    const auto gui = renderer.getImGuiInstance();

    if (!viewsPanelDocked)
    {
      gui->dockBottom("Views");
      viewsPanelDocked = true;
    }

    for (int i = 0; i < static_cast<int>(extraViews.size()); ++i)
    {
      ExtraView& extra = extraViews[i];

      if (extra.docked)
      {
        continue;
      }

      const std::string& name = extra.view->getName();

      switch (std::stoi(name.substr(5)) % 3)
      {
        case 0:
          gui->dockTop(name.c_str());
          break;
        case 1:
          gui->dockRight(name.c_str());
          break;
        default:
          gui->dockLeft(name.c_str());
          break;
      }

      extra.docked = true;
    }
  }

  void displayViewsPanel(vke::VulkanEngine& renderer,
                         std::vector<ExtraView>& extraViews,
                         int& nextNumber,
                         const bool script,
                         const int frame)
  {
    const auto rendering = renderer.getRenderingManager();

    ImGui::Begin("Views");

    bool add = ImGui::Button("Add view");
    std::shared_ptr<vke::View> toRemove;

    for (const ExtraView& extra : extraViews)
    {
      ImGui::PushID(extra.view->getName().c_str());
      ImGui::TextUnformatted(extra.view->getName().c_str());
      ImGui::SameLine();

      if (ImGui::Button("Remove"))
      {
        toRemove = extra.view;
      }

      ImGui::PopID();
    }

    ImGui::End();

    if (script)
    {
      add = add || (frame >= scriptAddFrame && frame < scriptAddFrame + scriptAddCount) || frame == scriptAddAgainFrame;

      if (frame == scriptRemoveFrame && !extraViews.empty())
      {
        toRemove = extraViews.front().view;
      }
    }

    // Views change here, before render() records the frame
    if (add)
    {
      extraViews.push_back({ addView(renderer, nextNumber++) });
    }

    if (toRemove)
    {
      rendering->destroyView(toRemove);
      std::erase_if(extraViews, [&toRemove](const ExtraView& extra) { return extra.view == toRemove; });
    }
  }

  void runResizePhase(vke::VulkanEngine& renderer,
                      std::vector<ExtraView>& extraViews,
                      int& nextNumber,
                      ResizeStatistics& statistics,
                      std::string& resizeName,
                      const int frame)
  {
    if (frame == scriptResizeFrame)
    {
      const auto view = addView(renderer, nextNumber++);

      // Not docked, so its window can take the size the script gives it
      extraViews.push_back({ view, true });
      resizeName = view->getName();
    }

    if (frame >= scriptResizeStart && frame < scriptResizeStart + scriptResizeFrames)
    {
      const float width = 240.0f + static_cast<float>((frame * 7) % 300);
      const float height = 180.0f + static_cast<float>((frame * 11) % 200);

      ImGui::SetWindowSize(resizeName.c_str(), ImVec2(width, height));
    }

    const vke::FrameStatistics& frameStatistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    // render() number n is the frame whose index is n - 1
    const uint64_t firstNumber = scriptResizeStart + 1;
    const uint64_t endNumber = scriptResizeStart + scriptResizeFrames + 1;

    if (frameStatistics.frameNumber == statistics.lastFrameNumber)
    {
      return;
    }

    statistics.lastFrameNumber = frameStatistics.frameNumber;

    if (frameStatistics.frameNumber < firstNumber || frameStatistics.frameNumber >= endNumber)
    {
      return;
    }

    const auto views = std::ranges::find_if(frameStatistics.cpu.spans, [](const vke::TimingSpan& span) {
      return span.name == "Views";
    });

    if (views == frameStatistics.cpu.spans.end())
    {
      return;
    }

    ++statistics.count;
    statistics.sumMilliseconds += views->durationMilliseconds;
    statistics.maxMilliseconds = std::max(statistics.maxMilliseconds, views->durationMilliseconds);
  }

  void renderScene(vke::VulkanEngine& renderer,
                   std::vector<SceneObject>& objects,
                   const std::vector<std::shared_ptr<vke::Light>>& lights,
                   const bool outlineFirst)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (auto& [object, hovered] : objects)
    {
      // The hover comes from the view the cursor is over; a script has no cursor, so it outlines the first object
      if (hovered || (outlineFirst && object == objects.front().object))
      {
        r3d->renderOutline(object, { 1.0f, 1.0f, 0.0f, 1.0f });
      }

      r3d->renderObject(object, vke::PipelineType::object, &hovered);
    }

    for (const auto& light : lights)
    {
      renderer.getLightingManager()->renderLight(light);
    }

    renderer.render();
  }

  [[nodiscard]] vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Multiple Views",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, -1.0f, -8.0f }
      },
      .imGui {
        .useDockspace = !options.mainWindow
      },
      .rendering {
        .rayTracingEnabled = !options.raster
      }
    };
  }

}

int main(const int argc,
         char** argv)
{
  try
  {
    const Options options = parseOptions(argc, argv);

    vke::VulkanEngine renderer(createConfig(options));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto mainView = renderer.getRenderingManager()->createView({
      .name = "Scene View",
      .presentation = options.mainWindow ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow,
      .camera = renderer.getCamera()
    });

    std::vector<SceneObject> objects;
    std::vector<std::shared_ptr<vke::RenderObject>> objectPointers;
    std::vector<std::shared_ptr<vke::Light>> lights;
    setupScene(renderer, objects, objectPointers, lights);

    std::vector<ExtraView> extraViews;
    bool viewsPanelDocked = false;
    int nextNumber = 1;
    int frame = 0;
    ResizeStatistics resizeStatistics;
    std::string resizeName;

    while (renderer.isActive())
    {
      displayGui(renderer.getImGuiInstance(), lights, objectPointers, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      if (!options.mainWindow)
      {
        displayViewsPanel(renderer, extraViews, nextNumber, options.script, frame);
        dockViews(renderer, extraViews, viewsPanelDocked, frame);

        if (options.script)
        {
          runResizePhase(renderer, extraViews, nextNumber, resizeStatistics, resizeName, frame);
        }
      }

      if (options.script && frame == scriptEndFrame)
      {
        renderer.getWindow()->close();

        const double mean = resizeStatistics.count > 0
          ? resizeStatistics.sumMilliseconds / resizeStatistics.count
          : 0.0;

        std::cout << "Views span over the resize frames: " << resizeStatistics.count << " frames, mean " << mean
                  << " ms, max " << resizeStatistics.maxMilliseconds << " ms" << std::endl;
      }

      renderScene(renderer, objects, lights, options.script);

      ++frame;
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
