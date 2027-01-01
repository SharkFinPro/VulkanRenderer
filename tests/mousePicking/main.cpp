#include "../common/gui.h"
#include "../common/testConfig.h"
#include "PickCheck.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/renderingManager/renderer3D/MousePicker.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/window/Window.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

struct MousePickingObject {
  std::shared_ptr<vke::RenderObject> object;
  bool hovering = false;
  bool selected = false;
  vke::PipelineType pipelineType = vke::PipelineType::object;
};

void setupScene(const vke::VulkanEngine& renderer,
                std::vector<MousePickingObject>& mousePickingObjects,
                std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                std::vector<std::shared_ptr<vke::Light>>& lights);

std::shared_ptr<vke::Model> createOctahedron(const vke::VulkanEngine& renderer);

void setupIconShadowScene(const vke::VulkanEngine& renderer,
                          std::vector<MousePickingObject>& mousePickingObjects,
                          std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                          std::vector<std::shared_ptr<vke::Light>>& lights);

namespace {

  // --raster turns ray tracing off, --icon-shadow shows only a wall, the icon in front of it and a light in front of the icon,
  // so the icon's shadow shows on the wall, --twice also submits every object with the object pipeline, and
  // --outline-icon outlines the ring icon every frame, so its outline can be checked without the mouse. --batch submits
  // the objects with their flags through Renderer3D::renderObjects. --render-scale F renders the view at that scale of
  // the shown size. --pick-check fills the main window with the view, picks at a grid of cursor positions it sets
  // itself, and exits, failing unless every hit is the pixel under the cursor.
  struct Options {
    bool raster = false;
    bool iconShadow = false;
    bool twice = false;
    bool outlineIcon = false;
    bool pickCheck = false;
    bool batch = false;
    float renderScale = 1.0f;
  };

  Options g_options;

  void parseOptions(const int argc,
                    char** argv)
  {
    for (int i = 1; i < argc; ++i)
    {
      const std::string_view arg = argv[i];

      g_options.raster = g_options.raster || arg == "--raster";
      g_options.iconShadow = g_options.iconShadow || arg == "--icon-shadow";
      g_options.twice = g_options.twice || arg == "--twice";
      g_options.outlineIcon = g_options.outlineIcon || arg == "--outline-icon";
      g_options.pickCheck = g_options.pickCheck || arg == "--pick-check";
      g_options.batch = g_options.batch || arg == "--batch";

      if (arg == "--render-scale" && i + 1 < argc)
      {
        g_options.renderScale = std::stof(argv[++i]);
      }
    }
  }

  std::shared_ptr<vke::View> createSceneView(const vke::VulkanEngine& renderer,
                                             const int argc,
                                             char** argv)
  {
    return renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = g_options.pickCheck ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow,
      .camera = renderer.getCamera(),
      .postProcess = parsePostProcessArgs(argc, argv),
      .resolution = { .scale = g_options.renderScale }
    }));
  }

  // A frame and crosshair over the scene view
  void addSceneOverlay(vke::View& sceneView)
  {
    sceneView.setOverlay([](ImDrawList* drawList, const vke::ViewRect& rect) {
      constexpr float inset = 4.0f;
      drawList->AddRect(
        ImVec2(rect.x + inset, rect.y + inset),
        ImVec2(rect.x + rect.width - inset, rect.y + rect.height - inset),
        IM_COL32(255, 255, 0, 255));

      const ImVec2 center(rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f);
      constexpr float crosshairSize = 6.0f;
      drawList->AddLine(ImVec2(center.x - crosshairSize, center.y), ImVec2(center.x + crosshairSize, center.y), IM_COL32(255, 255, 0, 255));
      drawList->AddLine(ImVec2(center.x, center.y - crosshairSize), ImVec2(center.x, center.y + crosshairSize), IM_COL32(255, 255, 0, 255));
    });
  }

  // The pick mode window, and selection by click (on request) or by the left button held over a hovered object
  void updatePicking(const vke::VulkanEngine& renderer,
                     std::vector<MousePickingObject>& mousePickingObjects,
                     bool& pickOnClick,
                     int& lastPick)
  {
    const auto mousePicker = renderer.getRenderingManager()->getRenderer3D()->getMousePicker();

    ImGui::Begin("Pick Mode");
    if (ImGui::Checkbox("Pick on click", &pickOnClick))
    {
      mousePicker->setPickMode(pickOnClick ? vke::PickMode::onRequest : vke::PickMode::continuous);
    }
    if (pickOnClick)
    {
      if (lastPick >= 0)
      {
        ImGui::Text("Last pick: object %d", lastPick);
      }
      else
      {
        ImGui::TextUnformatted(lastPick == -1 ? "Last pick: empty space" : "Last pick: none yet");
      }
    }
    ImGui::End();

    if (mousePicker->canMousePick())
    {
      if (pickOnClick && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
      {
        // Runs inside render(), a few frames later
        mousePicker->requestPick([&mousePickingObjects, &lastPick](const std::optional<vke::PickResult>& pick) {
          lastPick = -1;

          for (int i = 0; i < static_cast<int>(mousePickingObjects.size()); i++)
          {
            auto& candidate = mousePickingObjects[i];
            candidate.selected = pick && candidate.object == pick->renderObject;

            if (candidate.selected)
            {
              lastPick = i;
            }
          }
        });
      }
      else if (!pickOnClick && renderer.getWindow()->buttonIsPressed(GLFW_MOUSE_BUTTON_LEFT))
      {
        for (auto& [object, hovering, selected, pipelineType] : mousePickingObjects)
        {
          selected = hovering;
        }
      }
    }
  }


  // --outline-icon: keep the ring icon selected, so it is outlined every frame
  void outlineIconIfRequested(std::vector<MousePickingObject>& mousePickingObjects)
  {
    if (!g_options.outlineIcon)
    {
      return;
    }

    for (auto& candidate : mousePickingObjects)
    {
      if (candidate.pipelineType == vke::PipelineType::texturedPlane)
      {
        candidate.selected = true;
      }
    }
  }

}

void renderScene(vke::VulkanEngine& renderer,
                 std::vector<MousePickingObject>& objects,
                 const std::vector<std::shared_ptr<vke::Light>>& lights);

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    parseOptions(argc, argv);

    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Mouse Picking",
        .closeOnEscape = true
      },
      .camera {
        .position = g_options.iconShadow ? glm::vec3{ 0.0f, 0.0f, -14.0f } : glm::vec3{ 0.0f, 0.0f, -5.0f }
      },
      .imGui {
        .useDockspace = !g_options.pickCheck
      },
      .rendering {
        .rayTracingEnabled = !g_options.raster
      }
    };

    vke::VulkanEngine renderer(testConfig(engineConfig));

    const auto sceneView = createSceneView(renderer, argc, argv);

    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    std::vector<MousePickingObject> mousePickingObjects;
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::vector<std::shared_ptr<vke::Light>> lights;
    setupScene(renderer, mousePickingObjects, objects, lights);

    addSceneOverlay(*sceneView);

    bool pickOnClick = false;
    int lastPick = -2;

    PickCheck pickCheck(sceneView, objects);

    while (renderer.isActive() && !(g_options.pickCheck && pickCheck.isFinished()))
    {
      displayGui(renderer.getImGuiInstance(), lights, objects, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      updatePicking(renderer, mousePickingObjects, pickOnClick, lastPick);

      outlineIconIfRequested(mousePickingObjects);

      if (g_options.pickCheck)
      {
        pickCheck.step(renderer);
      }

      renderScene(renderer, mousePickingObjects, lights);
    }

    if (g_options.pickCheck)
    {
      return pickCheck.report() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

void setupScene(const vke::VulkanEngine& renderer,
                std::vector<MousePickingObject>& mousePickingObjects,
                std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                std::vector<std::shared_ptr<vke::Light>>& lights)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
  const auto model = renderer.getAssetManager()->loadModel("assets/models/square.glb");

  if (g_options.iconShadow)
  {
    setupIconShadowScene(renderer, mousePickingObjects, objects, lights);
    return;
  }

  const auto object1 = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object1->setPosition({ 0, -5, 0 });
  mousePickingObjects.push_back({ object1 });
  objects.push_back(object1);

  const auto object2 = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object2->setPosition({ -5, -10, 0 });
  mousePickingObjects.push_back({ object2 });
  objects.push_back(object2);

  const auto object3 = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object3->setPosition({ 10, 0, 15 });
  mousePickingObjects.push_back({ object3 });
  objects.push_back(object3);

  // A flat quad with a transparent-cornered ring icon, cut out by the textured plane pipeline.
  const auto iconTexture = renderer.getAssetManager()->loadTexture("assets/textures/icon_ring.png");
  const auto iconModel = renderer.getAssetManager()->loadModel("assets/models/curtain.glb");

  const auto icon = renderer.getAssetManager()->loadRenderObject(iconTexture, specularMap, iconModel);
  icon->setPosition({ 0, 0, 0 });
  icon->setScale(0.25f);
  mousePickingObjects.push_back({ icon, false, false, vke::PipelineType::texturedPlane });
  objects.push_back(icon);

  // A model built in code instead of loaded from a file.
  const auto octahedronObject = renderer.getAssetManager()->loadRenderObject(texture, specularMap, createOctahedron(renderer));
  octahedronObject->setPosition({ 3, 0, 3 });
  mousePickingObjects.push_back({ octahedronObject });
  objects.push_back(octahedronObject);

  lights.push_back(renderer.getLightingManager()->createPointLight({0, -3.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.003f, 0.43f, 1.1f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, 5.0f}, {1.0f, 1.0f, 0}, 0, 0.16f, 0.7f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, -5.0f}, {0.55f, 0.6f, 1.0f}, 0, 0.42f, 1.05f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.55f, 1.25f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, 5.0f}, {1.0f, 0.55f, 1.0f}, 0, 0.17f, 0.74f));
}

void setupIconShadowScene(const vke::VulkanEngine& renderer,
                          std::vector<MousePickingObject>& mousePickingObjects,
                          std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                          std::vector<std::shared_ptr<vke::Light>>& lights)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");

  const auto wall = renderer.getAssetManager()->loadRenderObject(texture, specularMap,
                                                                 renderer.getAssetManager()->loadModel("assets/models/square.glb"));
  wall->setPosition({ 0, 0, 3.0f });
  wall->setScale({ 4.0f, 4.0f, 0.1f });
  mousePickingObjects.push_back({ wall });
  objects.push_back(wall);

  const auto iconTexture = renderer.getAssetManager()->loadTexture("assets/textures/icon_ring.png");
  const auto icon = renderer.getAssetManager()->loadRenderObject(iconTexture, specularMap,
                                                                 renderer.getAssetManager()->loadModel("assets/models/curtain.glb"));
  mousePickingObjects.push_back({ icon, false, false, vke::PipelineType::texturedPlane });
  objects.push_back(icon);

  lights.push_back(renderer.getLightingManager()->createPointLight({ 2.0f, 2.0f, -3.0f }, { 1.0f, 1.0f, 1.0f }, 0.003f, 0.43f, 1.1f));
}

// Flat shaded: each of the 8 faces has its own 3 vertices and its face normal.
std::shared_ptr<vke::Model> createOctahedron(const vke::VulkanEngine& renderer)
{
  constexpr std::array<glm::vec3, 6> corners {{
    { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
  }};

  std::vector<vke::Vertex> vertices;
  std::vector<uint32_t> indices;
  vertices.reserve(24);
  indices.reserve(24);

  for (const int x : { 0, 1 })
  {
    for (const int y : { 2, 3 })
    {
      for (const int z : { 4, 5 })
      {
        const glm::vec3 normal = glm::normalize(corners[x] + corners[y] + corners[z]);

        // Counter-clockwise seen from outside, flipped when the three corners come out the other way.
        const bool flip = glm::dot(glm::cross(corners[y] - corners[x], corners[z] - corners[x]), normal) < 0.0f;
        const std::array<int, 3> face = flip ? std::array{ x, z, y } : std::array{ x, y, z };

        constexpr std::array<glm::vec2, 3> texCoords {{ { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.5f, 1.0f } }};

        for (int i = 0; i < 3; i++)
        {
          indices.push_back(static_cast<uint32_t>(vertices.size()));
          vertices.push_back({ .pos = corners[face[i]], .normal = normal, .texCoord = texCoords[i] });
        }
      }
    }
  }

  return renderer.getAssetManager()->createModel(vertices, indices);
}

void renderScene(vke::VulkanEngine& renderer,
                 std::vector<MousePickingObject>& objects,
                 const std::vector<std::shared_ptr<vke::Light>>& lights)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();

  // Render GUI
  ImGui::Begin("Selected Object");
  for (auto& [object, hovering, selected, pipelineType] : objects)
  {
    if (selected)
    {
      displayObjectGui(object, 0);
    }
  }
  ImGui::End();

  ImGui::Begin("Pick Result");
  if (const auto pick = r3d->getPickResult())
  {
    const auto found = std::ranges::find_if(objects, [&pick](const MousePickingObject& candidate) {
      return candidate.object == pick->renderObject;
    });

    if (found != objects.end())
    {
      ImGui::Text("Object: %d", static_cast<int>(found - objects.begin()));
    }
    ImGui::Text("Triangle: %u", pick->triangleIndex);
    ImGui::Text("World: %.3f %.3f %.3f", pick->worldPosition.x, pick->worldPosition.y, pick->worldPosition.z);
    ImGui::Text("Depth: %.6f", pick->depth);
  }
  else
  {
    ImGui::TextUnformatted("Object: none");
  }
  ImGui::End();

  ImGui::Begin("Lights");
  for (int i = 0; i < lights.size(); i++)
  {
    displayLightGui(lights[i], i);
  }
  ImGui::End();

  // Render Objects
  std::vector<vke::ObjectSubmission> submissions;

  for (auto& [object, hovering, selected, pipelineType] : objects)
  {
    // The outline would cover the icon and its shadow
    if (g_options.iconShadow)
    {
      selected = false;
      hovering = false;
    }

    if (selected)
    {
      r3d->renderOutline(object, { 1.0f, 0.5f, 0.0f, 1.0f });
    }
    else if (hovering)
    {
      r3d->renderOutline(object, { 1.0f, 1.0f, 0.0f, 1.0f });
    }

    if (g_options.batch)
    {
      submissions.push_back({ .object = object.get(), .pipelineType = pipelineType, .mousePicked = &hovering });

      if (g_options.twice)
      {
        submissions.push_back({ .object = object.get() });
      }

      continue;
    }

    r3d->renderObject(object, pipelineType, &hovering);

    if (g_options.twice)
    {
      r3d->renderObject(object, vke::PipelineType::object);
    }
  }

  r3d->renderObjects(submissions);

  for (const auto& light : lights)
  {
    renderer.getLightingManager()->renderLight(light);
  }

  // Render Frame
  renderer.render();
}