// An application-drawn title bar through the engine's custom decoration, with the same code on every platform: the
// bar, its menu, and its minimize, maximize/restore and close buttons are drawn here with ImGui, and the engine makes
// the window system move, resize, snap and click them natively.
//
// --standard keeps the window system's title bar (the control). --hide-system-controls hides the macOS traffic lights.
// --x11 asks GLFW for X11 (XWayland under a Wayland session). --frames N maximizes and restores the window through the
// API, enters and leaves fullscreen, prints the decoration, its capabilities and the title bar's rectangles in content
// coordinates, checks the state events and exits after N frames (at least 200), non-zero on a failure.
#include "../common/testConfig.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/lighting/lights/Light.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/Window.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

  struct Options {
    bool standard = false;
    bool hideSystemControls = false;
    bool x11 = false;
    int frames = 0;
  };

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view arg = argv[i];
      options.standard = options.standard || arg == "--standard";
      options.hideSystemControls = options.hideSystemControls || arg == "--hide-system-controls";
      options.x11 = options.x11 || arg == "--x11";

      if (arg == "--frames" && i + 1 < argc)
      {
        options.frames = std::max(200, std::atoi(argv[++i]));
      }
    }

    return options;
  }

  constexpr ImU32 BAR_COLOR = IM_COL32(28, 38, 64, 255);
  constexpr ImU32 HOVER_COLOR = IM_COL32(255, 255, 255, 40);
  constexpr ImU32 PRESS_COLOR = IM_COL32(255, 255, 255, 70);
  constexpr ImU32 CLOSE_HOVER_COLOR = IM_COL32(196, 43, 28, 255);
  constexpr ImU32 GLYPH_COLOR = IM_COL32(235, 235, 240, 255);

  // What the title bar drew this frame, in ImGui (screen) coordinates.
  struct TitleBarDraw {
    ImVec2 viewportPos;
    vke::TitleBarRect caption;
    std::array<vke::TitleBarRect, 3> buttons;
    std::array<vke::TitleBarRect, 1> interactive;
  };

  vke::TitleBarRect toWindowRect(const ImVec2 min,
                                 const ImVec2 max,
                                 const ImVec2 viewportPos)
  {
    return { min.x - viewportPos.x, min.y - viewportPos.y, max.x - min.x, max.y - min.y };
  }

  void drawGlyph(ImDrawList* drawList,
                 const vke::TitleBarControl control,
                 const ImVec2 center,
                 const float size,
                 const bool maximized)
  {
    const float h = size * 0.5f;
    switch (control)
    {
      case vke::TitleBarControl::minimize:
        drawList->AddLine({ center.x - h, center.y }, { center.x + h, center.y }, GLYPH_COLOR);
        break;
      case vke::TitleBarControl::maximize:
        if (maximized)
        {
          drawList->AddRect({ center.x - h + 2, center.y - h }, { center.x + h, center.y + h - 2 }, GLYPH_COLOR);
          drawList->AddRectFilled({ center.x - h, center.y - h + 2 }, { center.x + h - 2, center.y + h }, BAR_COLOR);
          drawList->AddRect({ center.x - h, center.y - h + 2 }, { center.x + h - 2, center.y + h }, GLYPH_COLOR);
        }
        else
        {
          drawList->AddRect({ center.x - h, center.y - h }, { center.x + h, center.y + h }, GLYPH_COLOR);
        }
        break;
      case vke::TitleBarControl::close:
        drawList->AddLine({ center.x - h, center.y - h }, { center.x + h, center.y + h }, GLYPH_COLOR);
        drawList->AddLine({ center.x - h, center.y + h }, { center.x + h, center.y - h }, GLYPH_COLOR);
        break;
    }
  }

  // A window button drawn from the engine's hover and press state; the engine handles its click.
  vke::TitleBarRect drawButton(const vke::Window& window,
                               const vke::TitleBarControl control,
                               const ImVec2 min,
                               const ImVec2 max,
                               const ImVec2 viewportPos)
  {
    const vke::TitleBarControlState state = window.getTitleBarControlState(control);
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    if (state.pressed || state.hovered)
    {
      const bool close = control == vke::TitleBarControl::close;
      drawList->AddRectFilled(min, max, close ? CLOSE_HOVER_COLOR : state.pressed ? PRESS_COLOR : HOVER_COLOR);
    }

    const ImVec2 center { (min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f };
    drawGlyph(drawList, control, center, ImGui::GetFontSize() * 0.6f, window.isMaximized());

    return toWindowRect(min, max, viewportPos);
  }

  // The left end: the macOS traffic lights if they stay, then a menu button, which is interactive (a click reaches
  // ImGui instead of moving the window), then the title.
  void drawLeftEnd(const vke::Window& window,
                   TitleBarDraw& draw,
                   bool& showInfo)
  {
    const vke::TitleBarCapabilities capabilities = window.getTitleBarCapabilities();
    float x = ImGui::GetStyle().ItemSpacing.x;
    if (capabilities.systemControls && !capabilities.systemControlsArea.isEmpty())
    {
      x = capabilities.systemControlsArea.x + capabilities.systemControlsArea.width + x * 2.0f;
    }

    ImGui::SetCursorPos({ x, (ImGui::GetWindowHeight() - ImGui::GetFrameHeight()) * 0.5f });
    if (ImGui::Button(showInfo ? "Hide info" : "Show info"))
    {
      showInfo = !showInfo;
    }
    draw.interactive[0] = toWindowRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), draw.viewportPos);

    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Custom Title Bar");
  }

  TitleBarDraw drawTitleBar(vke::Window& window,
                            bool& showInfo)
  {
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float height = ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.y * 4.0f;

    TitleBarDraw draw { .viewportPos = viewport->Pos };

    ImGui::PushStyleColor(ImGuiCol_WindowBg, BAR_COLOR);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0.0f, 0.0f });
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoDocking;
    if (ImGui::BeginViewportSideBar("##CustomTitleBar", viewport, ImGuiDir_Up, height, flags))
    {
      const ImVec2 barMin = ImGui::GetWindowPos();
      const ImVec2 barMax { barMin.x + ImGui::GetWindowWidth(), barMin.y + height };
      draw.caption = toWindowRect(barMin, barMax, draw.viewportPos);

      drawLeftEnd(window, draw, showInfo);

      const float buttonWidth = height * 1.4f;
      constexpr std::array controls { vke::TitleBarControl::minimize, vke::TitleBarControl::maximize,
                                      vke::TitleBarControl::close };
      for (std::size_t i = 0; i < controls.size(); ++i)
      {
        const float left = barMax.x - buttonWidth * static_cast<float>(controls.size() - i);
        draw.buttons[i] = drawButton(window, controls[i], { left, barMin.y }, { left + buttonWidth, barMax.y },
                                     draw.viewportPos);
      }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    window.setTitleBarLayout({
      .caption = draw.caption,
      .minimizeButton = draw.buttons[0],
      .maximizeButton = draw.buttons[1],
      .closeButton = draw.buttons[2],
      .interactive = draw.interactive
    });

    return draw;
  }

  const char* decorationName(const vke::WindowDecoration decoration)
  {
    return decoration == vke::WindowDecoration::custom ? "custom" : "standard";
  }

  const char* platformName()
  {
    switch (glfwGetPlatform())
    {
      case GLFW_PLATFORM_WIN32:
        return "Windows";
      case GLFW_PLATFORM_COCOA:
        return "macOS";
      case GLFW_PLATFORM_X11:
        return "X11";
      case GLFW_PLATFORM_WAYLAND:
        return "Wayland";
      default:
        return "other";
    }
  }

  void displayInfo(vke::Window& window,
                   const std::vector<std::string>& events)
  {
    ImGui::Begin("Window");

    const vke::TitleBarCapabilities capabilities = window.getTitleBarCapabilities();
    ImGui::Text("Window system: %s", platformName());
    ImGui::Text("Decoration in effect: %s", decorationName(window.getDecoration()));
    ImGui::Text("Snap Layouts on maximize: %s", capabilities.snapLayouts ? "yes" : "no");
    ImGui::Text("System controls kept: %s", capabilities.systemControls ? "yes" : "no");
    ImGui::Text("Maximized: %s   Fullscreen: %s", window.isMaximized() ? "yes" : "no",
                window.isFullscreen() ? "yes" : "no");

    if (!capabilities.customTitleBar)
    {
      ImGui::TextWrapped("The custom decoration is not available here, so the window system's title bar stays and "
                         "this application's bar is only a toolbar.");
    }

    if (ImGui::Button(window.isFullscreen() ? "Leave fullscreen" : "Fullscreen"))
    {
      window.setFullscreen(!window.isFullscreen());
    }

    ImGui::SeparatorText("Window state events");
    for (const std::string& event : events)
    {
      ImGui::TextUnformatted(event.c_str());
    }

    ImGui::End();
  }

  // The scripted run: maximize, restore, and checks on what the window reports.
  struct Script {
    int frames = 0;
    int failures = 0;
    int maximizeEvents = 0;
    int restoreEvents = 0;
    vke::WindowDecoration startDecoration = vke::WindowDecoration::standard;

    void check(const bool condition,
               const char* name)
    {
      if (!condition)
      {
        ++failures;
        std::cout << "FAIL: " << name << '\n';
      }
    }
  };

  void printRect(const char* name,
                 const vke::TitleBarRect& rect)
  {
    std::cout << name << ' ' << rect.x << ' ' << rect.y << ' ' << rect.width << ' ' << rect.height << '\n';
  }

  void printLayout(const vke::Window& window,
                   const TitleBarDraw& draw)
  {
    const vke::TitleBarCapabilities capabilities = window.getTitleBarCapabilities();
    std::cout << "platform " << platformName() << "\ndecoration " << decorationName(window.getDecoration())
              << "\nsnapLayouts " << capabilities.snapLayouts << "\nsystemControls " << capabilities.systemControls
              << '\n';

    // Content coordinates, for a harness that asks the window system what each point is.
    printRect("caption", draw.caption);
    printRect("interactive", draw.interactive[0]);
    printRect("minimize", draw.buttons[0]);
    printRect("maximize", draw.buttons[1]);
    printRect("close", draw.buttons[2]);
    std::cout << std::flush;
  }

  void runScript(vke::Window& window,
                 Script& script,
                 const TitleBarDraw& draw,
                 const int frame)
  {
    if (frame == 20)
    {
      script.startDecoration = window.getDecoration();
      printLayout(window, draw);
      window.maximize();
    }
    else if (frame == 60)
    {
      script.check(window.isMaximized(), "maximize() maximizes");
      script.check(script.maximizeEvents == 1, "one WindowStateEvent for maximizing");
      window.restore();
    }
    else if (frame == 100)
    {
      script.check(!window.isMaximized(), "restore() restores");
      script.check(script.restoreEvents == 1, "one WindowStateEvent for restoring");
      window.setFullscreen(true);
    }
    else if (frame == 130)
    {
      script.check(window.isFullscreen(), "fullscreen with the custom decoration");
      window.setFullscreen(false);
    }
    else if (frame == 160)
    {
      script.check(!window.isFullscreen(), "back from fullscreen");
      script.check(window.getDecoration() == script.startDecoration, "the decoration survives fullscreen");
      printLayout(window, draw);
    }
    else if (frame >= script.frames)
    {
      std::cout << (script.failures == 0 ? "custom title bar script passed" : "custom title bar script failed")
                << std::endl;
      window.close();
    }
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Custom Title Bar",
        .decoration = options.standard ? vke::WindowDecoration::standard : vke::WindowDecoration::custom,
        .showSystemControls = !options.hideSystemControls
      },
      .camera {
        .position = { 0.0f, -1.0f, -6.0f }
      },
      .rendering {
        .rayTracingEnabled = false
      }
    };
  }

  // A lit cube in a docked scene view, so the client area is plainly the application's own rendering.
  struct Scene {
    std::shared_ptr<vke::RenderObject> cube;
    std::shared_ptr<vke::Light> light;
    std::shared_ptr<vke::View> view;
  };

  Scene createScene(const vke::VulkanEngine& renderer)
  {
    const auto assets = renderer.getAssetManager();

    return {
      .cube = assets->loadRenderObject(assets->loadTexture("assets/textures/container.png"),
                                       assets->loadTexture("assets/textures/container_specular.png"),
                                       assets->loadModel("assets/models/cube.obj")),
      .light = renderer.getLightingManager()->createPointLight({ 0.0f, -4.0f, -4.0f }, { 1.0f, 1.0f, 1.0f }, 0.033f,
                                                               0.97f),
      .view = renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera() }))
    };
  }

  std::string describe(const vke::WindowStateEvent& event)
  {
    return std::string(event.minimized ? "minimized" : "not minimized") + ", " +
           (event.maximized ? "maximized" : "not maximized");
  }

  int runApp(const Options& options)
  {
    if (options.x11)
    {
      glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
    }

    vke::VulkanEngine renderer(testConfig(createConfig(options)));
    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto window = renderer.getWindow();
    const Scene scene = createScene(renderer);

    Script script { .frames = options.frames };
    std::vector<std::string> events;
    const auto stateListener = window->on<vke::WindowStateEvent>([&](const vke::WindowStateEvent& event) {
      events.push_back(describe(event));
      ++(event.maximized ? script.maximizeEvents : script.restoreEvents);
    });

    bool showInfo = true;
    for (int frame = 0; renderer.isActive(); ++frame)
    {
      const TitleBarDraw draw = drawTitleBar(*window, showInfo);
      if (showInfo)
      {
        displayInfo(*window, events);
      }

      if (frame == 2)
      {
        renderer.getImGuiInstance()->dockCenter("Scene View");
        renderer.getImGuiInstance()->dockRight("Window");
      }

      if (options.frames > 0)
      {
        runScript(*window, script, draw, frame);
      }

      renderer.getRenderingManager()->getRenderer3D()->renderObject(scene.cube, vke::PipelineType::object);
      renderer.getLightingManager()->renderLight(scene.light);
      renderer.render();
    }

    return script.failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    return runApp(parseOptions(argc, argv));
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
}
