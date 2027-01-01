#include "../common/gui.h"
#include "../common/testConfig.h"
#include "applicationInput.h"
#include "applicationView.h"
#include "litScene.h"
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
#include <source/components/renderingManager/ViewMask.h>
#include <source/components/window/Window.h>
#include <source/utilities/TimingSpans.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// How an application uses views. The engine creates none: the app creates one per panel (or one that fills the main
// window) and destroys them between frames.
//
// --raster turns ray tracing off, --main-window runs without the dockspace and shows one view filling the main window,
// and --script adds and removes views by itself, then adds one that is not docked and gives its window a new size every
// frame for 60 frames (a resize builds a new render target and never idles the device), prints the count, mean and max
// CPU time of the profiler's "Views" span over those frames, and closes the window, so a run needs no input. Before that
// it destroys the last and then the first view (the Scene View) by passing destroyView the live list's own entry, and
// exits non-zero if another view than that one changed.
//
// --preview adds a "Preview" view with a camera of its own, docked on the right, without the grid. It shows one cube and
// a light the other views do not, and none of the scene's cubes or lights: those are submitted to every view but the
// preview and the preview's to the preview alone (view masks). The cube stands between the scene's light and a scene
// cube, so --no-masks, which submits everything to every view as the control to compare with, shows it casting a
// shadow there and lit by both lights. --lit adds a floor, a sword fern and fog to every view (litScene.h).
//
// --application-view adds an on request view the app places in a panel of its own (applicationView.h) in place of the
// views panel. With --script it checks how many frames render it through requests, hiding, resizing and sample count
// changes, then how two such views in one window answer a mouse it plays into ImGui (applicationInput.h), and exits
// non-zero on a wrong answer.

namespace {

  struct Options {
    bool raster = false;
    bool mainWindow = false;
    bool script = false;
    bool preview = false;
    bool noMasks = false;
    bool applicationView = false;
    bool lit = false;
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
      options.preview = options.preview || arg == "--preview";
      options.noMasks = options.noMasks || arg == "--no-masks";
      options.applicationView = options.applicationView || arg == "--application-view";
      options.lit = options.lit || arg == "--lit";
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

  // The view, and the one object and light only it draws
  struct Preview {
    std::shared_ptr<vke::View> view;
    std::shared_ptr<vke::RenderObject> object;
    std::shared_ptr<vke::Light> light;
    bool hovered = false;
    bool docked = false;
  };

  // The views the scene's cubes and lights and the preview's are submitted to
  struct SubmissionMasks {
    vke::ViewMask scene;
    vke::ViewMask preview;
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

  // Destroying views through getViews()'s own entries, once the resize frames' statistics have arrived
  constexpr int scriptAddUnownedFrame = 250;
  constexpr int scriptDestroyLastFrame = 270;
  constexpr int scriptDestroyFirstFrame = 290;

  // The CPU cost of the "Views" stage (the views' ImGui layout, where a resize happens) over the resize frames. The
  // statistics of a frame arrive a few frames after it, so each is counted once, by its frame number.
  struct ResizeStatistics {
    uint64_t lastFrameNumber = 0;
    int count = 0;
    double sumMilliseconds = 0.0;
    double maxMilliseconds = 0.0;
  };

  // What the views panel and the script change from frame to frame
  struct ViewsState {
    std::vector<ExtraView> extraViews;
    bool panelDocked = false;
    int nextNumber = 1;
    ResizeStatistics resizeStatistics;
    std::string resizeName;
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

    lights.push_back(renderer.getLightingManager()->createPointLight({ 0.0f, -6.0f, -6.0f }, { 1.0f, 1.0f, 1.0f }, 0.005f, 0.69f, 1.3f));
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

    return renderer.getRenderingManager()->createView(testView({ .name = "View " + std::to_string(number), .camera = camera }));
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

  // The script's additions and removal, on top of what the panel's buttons asked for
  void applyViewsScript(bool& add,
                        std::shared_ptr<vke::View>& toRemove,
                        const std::vector<ExtraView>& extraViews,
                        const int frame)
  {
    add = add || (frame >= scriptAddFrame && frame < scriptAddFrame + scriptAddCount) || frame == scriptAddAgainFrame;

    if (frame == scriptRemoveFrame && !extraViews.empty())
    {
      toRemove = extraViews.front().view;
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
      applyViewsScript(add, toRemove, extraViews, frame);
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

  void collectResizeStatistics(const vke::VulkanEngine& renderer,
                               ResizeStatistics& statistics);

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

    collectResizeStatistics(renderer, statistics);
  }

  void collectResizeStatistics(const vke::VulkanEngine& renderer,
                               ResizeStatistics& statistics)
  {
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

  // Passes destroyView a reference into the live list, whose entry goes away during the call. Throws unless that view is
  // the one destroyed and the others stay as they were.
  void destroyListedView(vke::RenderingManager& rendering,
                         const bool first)
  {
    const std::vector<std::shared_ptr<vke::View>>& views = rendering.getViews();

    const size_t index = first ? 0 : views.size() - 1;
    const std::weak_ptr<vke::View> destroyed = views[index];

    // Copies of the others only, so a view the application does not hold has the list as its one owner
    std::vector<std::shared_ptr<vke::View>> others;
    std::vector<vk::Extent2D> extents;

    for (size_t i = 0; i < views.size(); ++i)
    {
      if (i != index)
      {
        others.push_back(views[i]);
        extents.push_back(views[i]->getExtent());
      }
    }

    rendering.destroyView(first ? views.front() : views.back());

    const std::string which = first ? "first" : "last";

    if (!std::ranges::equal(views, others))
    {
      throw std::runtime_error("destroying the " + which + " listed view left the wrong views in the list");
    }

    if (!std::ranges::equal(others, extents, {}, [](const auto& view) { return view->getExtent(); }))
    {
      throw std::runtime_error("destroying the " + which + " listed view shut down another view");
    }

    if (const auto view = destroyed.lock(); view && view->getExtent() != vk::Extent2D{})
    {
      throw std::runtime_error("destroying the " + which + " listed view did not shut it down");
    }
  }

  void runDestroyPhase(vke::VulkanEngine& renderer,
                       int& nextNumber,
                       const int frame)
  {
    if (frame == scriptAddUnownedFrame)
    {
      // Only the engine's list owns this one
      static_cast<void>(addView(renderer, nextNumber++));
    }

    if (frame == scriptDestroyLastFrame || frame == scriptDestroyFirstFrame)
    {
      destroyListedView(*renderer.getRenderingManager(), frame == scriptDestroyFirstFrame);
    }
  }

  // The preview: a camera of its own, placed so the scene's cubes would show behind its cube if masks were ignored, and
  // the cube on the line from the scene's light to the scene's first cube, in sight of the main camera too
  Preview createPreview(const vke::VulkanEngine& renderer,
                        const bool drawsGrid)
  {
    const auto assets = renderer.getAssetManager();

    const auto object = assets->loadRenderObject(assets->loadTexture("assets/textures/texture.jpg"),
                                                 assets->loadTexture("assets/textures/blank_specular.png"),
                                                 assets->loadModel("assets/models/cube.obj"));
    object->setPosition({ 0.0f, -2.4f, -2.4f });

    const auto camera = std::make_shared<vke::Camera>(vke::EngineConfig::Camera{
      .position = { 0.0f, -2.4f, -9.0f }
    });

    const auto light = renderer.getLightingManager()->createPointLight({ 4.0f, -5.0f, -6.0f }, { 1.0f, 0.7f, 0.4f },
                                                                       0.02f, 0.87f);

    return { renderer.getRenderingManager()->createView(testView({ .name = "Preview", .camera = camera, .drawsGrid = drawsGrid })),
             object, light };
  }

  void dockPreview(const vke::VulkanEngine& renderer,
                   Preview& preview,
                   const int frame)
  {
    if (frame >= 2 && !preview.docked)
    {
      renderer.getImGuiInstance()->dockRight(preview.view->getName().c_str());
      preview.docked = true;
    }
  }

  [[nodiscard]] SubmissionMasks chooseMasks(const Options& options,
                                            const std::optional<Preview>& preview)
  {
    if (!preview || options.noMasks)
    {
      return {};
    }

    return { vke::ViewMask::all().without(preview->view->getViewMask()), preview->view->getViewMask() };
  }

  void submitScene(vke::VulkanEngine& renderer,
                   std::vector<SceneObject>& objects,
                   const std::vector<std::shared_ptr<vke::Light>>& lights,
                   const bool outlineFirst,
                   const vke::ViewMask viewMask)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (auto& [object, hovered] : objects)
    {
      // The hover comes from the view the cursor is over; a script has no cursor, so it outlines the first object
      if (hovered || (outlineFirst && object == objects.front().object))
      {
        r3d->renderOutline(object, { 1.0f, 1.0f, 0.0f, 1.0f }, viewMask);
      }

      r3d->renderObject(object, vke::PipelineType::object, &hovered, viewMask);
    }

    for (const auto& light : lights)
    {
      renderer.getLightingManager()->renderLight(light, viewMask);
    }
  }

  void submitPreview(vke::VulkanEngine& renderer,
                     std::optional<Preview>& preview,
                     const vke::ViewMask viewMask)
  {
    if (!preview)
    {
      return;
    }

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    if (preview->hovered)
    {
      r3d->renderOutline(preview->object, { 0.0f, 1.0f, 1.0f, 1.0f }, viewMask);
    }

    r3d->renderObject(preview->object, vke::PipelineType::object, &preview->hovered, viewMask);
    renderer.getLightingManager()->renderLight(preview->light, viewMask);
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

  // The views panel, the script and the docking, before the frame's objects are submitted
  void updateViews(vke::VulkanEngine& renderer,
                   const Options& options,
                   ViewsState& state,
                   std::optional<Preview>& preview,
                   const int frame)
  {
    if (options.mainWindow || options.applicationView)
    {
      return;
    }

    displayViewsPanel(renderer, state.extraViews, state.nextNumber, options.script, frame);
    dockViews(renderer, state.extraViews, state.panelDocked, frame);

    if (preview)
    {
      dockPreview(renderer, *preview, frame);
    }

    if (options.script)
    {
      runResizePhase(renderer, state.extraViews, state.nextNumber, state.resizeStatistics, state.resizeName, frame);
      runDestroyPhase(renderer, state.nextNumber, frame);
    }
  }

  // The application view's checks, then those of its input
  void updateApplicationViews(vke::VulkanEngine& renderer,
                              const std::shared_ptr<vke::View>& mainView,
                              const std::shared_ptr<vke::RenderObject>& object,
                              std::optional<ApplicationView>& view,
                              std::optional<ApplicationInput>& input)
  {
    if (view && !view->update())
    {
      view->finish();
      view.reset();
      input.emplace(renderer, mainView, object);
    }

    if (input && !input->update())
    {
      renderer.getWindow()->close();
    }
  }

  void endScript(vke::VulkanEngine& renderer,
                 const ResizeStatistics& statistics)
  {
    renderer.getWindow()->close();

    const double mean = statistics.count > 0 ? statistics.sumMilliseconds / statistics.count : 0.0;

    std::cout << "Views span over the resize frames: " << statistics.count << " frames, mean " << mean << " ms, max "
              << statistics.maxMilliseconds << " ms" << std::endl;
  }

  void runApp(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto mainView = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = options.mainWindow ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow,
      .camera = renderer.getCamera()
    }));

    std::vector<SceneObject> objects;
    std::vector<std::shared_ptr<vke::RenderObject>> objectPointers;
    std::vector<std::shared_ptr<vke::Light>> lights;
    setupScene(renderer, objects, objectPointers, lights);

    std::optional<Preview> preview;

    if (options.preview)
    {
      preview = createPreview(renderer, options.noMasks);
    }

    std::optional<ApplicationView> applicationView;
    std::optional<ApplicationInput> applicationInput;

    if (options.applicationView)
    {
      applicationView.emplace(renderer, mainView, objects.front().object, options.script);
    }

    // Both lights above the floor, placed so that each view sees the shadow its own light casts there
    std::optional<LitScene> litScene;

    if (options.lit && preview)
    {
      litScene = createLitScene(renderer);
      lights.front()->setPosition({ 0.0f, 6.0f, -6.0f });
      preview->light = renderer.getLightingManager()->createPointLight({ 1.5f, 4.0f, -4.0f }, { 1.0f, 0.7f, 0.4f },
                                                                       0.02f, 0.87f);
    }

    const SubmissionMasks masks = chooseMasks(options, preview);
    ViewsState state;
    int frame = 0;

    while (renderer.isActive())
    {
      displayGui(renderer.getImGuiInstance(), lights, objectPointers, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      updateViews(renderer, options, state, preview, frame);

      updateApplicationViews(renderer, mainView, objects.front().object, applicationView, applicationInput);

      if (options.script && !options.applicationView && frame == scriptEndFrame)
      {
        endScript(renderer, state.resizeStatistics);
      }

      submitScene(renderer, objects, lights, options.script, masks.scene);

      submitPreview(renderer, preview, masks.preview);

      if (litScene)
      {
        submitLitScene(renderer, *litScene);
      }

      renderer.render();

      ++frame;
    }
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    runApp(parseOptions(argc, argv));
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
