#include "../common/gui.h"
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/renderer2D/Renderer2D.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

  void drawDefaultScene(vke::Renderer2D& r2d)
  {
    r2d.fill(200, 100, 50);
    r2d.pushMatrix();
    r2d.translate(150, 150);
    r2d.rotate(45.0f);
    r2d.rect(-50, -50, 100, 100);
    r2d.popMatrix();

    r2d.fill(50, 100, 200);
    r2d.rect(250, 100, 100, 100);

    r2d.fill(200, 100, 200);
    r2d.triangle(200, 200, 200, 300, 300, 250);

    r2d.fill(100, 200, 200);
    r2d.ellipse(500, 100, 200, 100);

    r2d.textSize(25);
    r2d.text("Hello, World!", 400, 200);

    r2d.fill(139, 20, 70);
    r2d.rect(400, 200, 100, 100);

    r2d.fill(225, 225, 225);
    r2d.textSize(45);
    r2d.text("Bigger!", 400, 250);
  }

  void drawSingleRect(vke::Renderer2D& r2d)
  {
    r2d.rect(100, 100, 200, 150);
  }

  void drawSingleTriangle(vke::Renderer2D& r2d)
  {
    r2d.triangle(100, 100, 300, 100, 100, 300);
  }

  void drawSingleEllipse(vke::Renderer2D& r2d)
  {
    r2d.ellipse(200, 200, 200, 150);
  }

  void drawSingleText(vke::Renderer2D& r2d)
  {
    r2d.textSize(100);
    r2d.text("HHH", 100, 100);
  }

  // An off-screen shape ahead of a scene's first visible one, so a renderer that loses a frame's first shape still shows
  // the whole scene
  void drawLeadingShape(vke::Renderer2D& r2d)
  {
    r2d.rect(-10, -10, 1, 1);
  }

  // A rectangle on the left and an ellipse on the right under the same transform
  void drawPair(vke::Renderer2D& r2d,
                const float y,
                const float angle,
                const float scaleX,
                const float scaleY)
  {
    for (const bool isEllipse : { false, true })
    {
      r2d.pushMatrix();
      r2d.translate(isEllipse ? 420.0f : 160.0f, y);
      r2d.rotate(angle);
      r2d.scale(scaleX, scaleY);

      if (isEllipse)
      {
        r2d.ellipse(0, 0, 100, 50);
      }
      else
      {
        r2d.rect(-50, -25, 100, 50);
      }

      r2d.popMatrix();
    }
  }

  void drawTransformScene(vke::Renderer2D& r2d)
  {
    drawLeadingShape(r2d);
    drawPair(r2d, 80, 0, 1, 1);
    drawPair(r2d, 200, 30, 1, 1);
    drawPair(r2d, 350, 0, 1.5f, 2);
  }

  void drawBackdrop(vke::Renderer2D& r2d)
  {
    drawLeadingShape(r2d);

    r2d.fill(0, 0, 0);
    r2d.rect(20, 20, 560, 400);
  }

  void drawAlphaScene(vke::Renderer2D& r2d)
  {
    drawBackdrop(r2d);

    r2d.fill(255, 255, 255, 127.5f);
    r2d.rect(60, 60, 100, 100);
    r2d.triangle(200, 60, 300, 60, 200, 160);
    r2d.ellipse(400, 110, 100, 100);
    r2d.textSize(100);
    r2d.text("HHH", 60, 220);
  }

  void drawOrderScene(vke::Renderer2D& r2d)
  {
    drawBackdrop(r2d);

    r2d.fill(255, 0, 0);
    r2d.rect(60, 60, 120, 120);
    r2d.ellipse(320, 120, 120, 120);

    r2d.fill(0, 0, 255, 127.5f);
    r2d.rect(120, 40, 80, 160);
    r2d.rect(320, 40, 80, 160);

    r2d.fill(255, 0, 0);
    r2d.textSize(80);
    r2d.text("HHHH", 60, 250);

    r2d.fill(0, 0, 255, 127.5f);
    r2d.rect(40, 230, 300, 130);
  }

  struct Scene {
    std::string_view name;
    void (*draw)(vke::Renderer2D&);
  };

  constexpr std::array s_scenes {
    Scene { "single", drawSingleRect },
    Scene { "single-triangle", drawSingleTriangle },
    Scene { "single-ellipse", drawSingleEllipse },
    Scene { "single-text", drawSingleText },
    Scene { "transform", drawTransformScene },
    Scene { "alpha", drawAlphaScene },
    Scene { "order", drawOrderScene }
  };

  // The scene --scene NAME names, or null without the flag
  const Scene* parseScene(const int argc,
                          char** argv)
  {
    if (argc == 1)
    {
      return nullptr;
    }

    if (argc != 3 || std::string_view(argv[1]) != "--scene")
    {
      throw std::invalid_argument("usage: 2D [--scene NAME]");
    }

    const auto scene = std::ranges::find(s_scenes, std::string_view(argv[2]), &Scene::name);

    if (scene == s_scenes.end())
    {
      throw std::invalid_argument("unknown --scene " + std::string(argv[2]));
    }

    return &*scene;
  }

  // A scene does without the dockspace, so it can fill the main window
  vke::EngineConfig engineConfigFor(const Scene* scene)
  {
    return {
      .window {
        .width = 800,
        .height = 600,
        .title = "2D",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 0.0f, -5.0f }
      },
      .imGui {
        .useDockspace = scene == nullptr
      }
    };
  }

  // A scene fills the main window with no ImGui over it and is not dithered, so a capture shows the scene's own colors
  void run(const Scene* scene)
  {
    vke::VulkanEngine renderer(testConfig(engineConfigFor(scene)));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = scene == nullptr ? vke::ViewPresentation::imGuiWindow : vke::ViewPresentation::mainWindow,
      .camera = renderer.getCamera(),
      .postProcess { .dither = scene == nullptr }
    }));

    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto r2d = renderer.getRenderingManager()->getRenderer2D();

    renderer.getAssetManager()->registerFont("roboto", "assets/fonts/Roboto-VariableFont_wdth,wght.ttf");

    r2d->textFont("roboto");

    while (renderer.isActive())
    {
      if (scene == nullptr)
      {
        drawDefaultScene(*r2d);

        displayGui(gui, {}, {}, renderer.getRenderingManager(), renderer.getGpuCapabilities());
      }
      else
      {
        scene->draw(*r2d);
      }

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
    run(parseScene(argc, argv));
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
