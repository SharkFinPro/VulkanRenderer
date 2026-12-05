#include "../common/gui.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/renderingManager/renderer2D/Renderer2D.h>
#include <imgui.h>
#include <iostream>

void renderScene(vke::VulkanEngine& renderer,
                 const std::shared_ptr<vke::ImGuiInstance>& gui);

int main()
{
  try
  {
    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "2D",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 0.0f, -5.0f }
      }
    };

    vke::VulkanEngine renderer(engineConfig);

    const auto sceneView = renderer.getRenderingManager()->createView({ .name = "Scene View", .camera = renderer.getCamera() });

    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    const auto r2d = renderer.getRenderingManager()->getRenderer2D();

    const auto assetManager = renderer.getAssetManager();

    assetManager->registerFont("roboto", "assets/fonts/Roboto-VariableFont_wdth,wght.ttf");

    r2d->textFont("roboto");

    while (renderer.isActive())
    {

      r2d->fill(200, 100, 50);
      r2d->pushMatrix();
      r2d->translate(150, 150);
      r2d->rotate(45.0f);
      r2d->rect(-50, -50, 100, 100);
      r2d->popMatrix();

      r2d->fill(50, 100, 200);
      r2d->rect(250, 100, 100, 100);

      r2d->fill(200, 100, 200);
      r2d->triangle(200, 200, 200, 300, 300, 250);

      r2d->fill(100, 200, 200);
      r2d->ellipse(500, 100, 200, 100);

      r2d->textSize(25);
      r2d->text("Hello, World!", 400, 200);

      r2d->fill(139, 20, 70);
      r2d->rect(400, 200, 100, 100);

      r2d->fill(225, 225, 225);
      r2d->textSize(45);
      r2d->text("Bigger!", 400, 250);

      renderScene(renderer, gui);
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

void renderScene(vke::VulkanEngine& renderer,
                 const std::shared_ptr<vke::ImGuiInstance>& gui)
{
  // Render GUI
  displayGui(gui, {}, {}, renderer.getRenderingManager(), renderer.getGpuCapabilities());

  // Render Frame
  renderer.render();
}