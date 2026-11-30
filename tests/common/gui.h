#ifndef VKE_TESTS_GUI_H
#define VKE_TESTS_GUI_H

#include <source/components/assets/objects/RenderObject.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/lights/DirectionalLight.h>
#include <source/components/lighting/lights/Light.h>
#include <source/components/lighting/lights/SpotLight.h>
#include <source/components/physicalDevice/GpuCapabilities.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/renderingManager/renderer3D/foliage/Swordfern.h>
#include <source/components/window/PresentMode.h>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

inline void displaySwordfernGui(vke::Swordfern& swordfern,
                                const int id)
{
  ImGui::PushID(id);

  if (ImGui::CollapsingHeader(("Swordfern " + std::to_string(id)).c_str()))
  {
    ImGui::SliderInt("Fronds", &swordfern.frondCount, 0, 35);
    ImGui::SliderInt("Frond Length", &swordfern.frondLength, 0, 10);
    ImGui::SliderFloat3("Position", &swordfern.position.x, -10, 10);
    ImGui::SliderFloat("Pitch", &swordfern.pitch, -90, 90);
    ImGui::SliderFloat("Bend Strength", &swordfern.bendStrength, -0.5, 0.5);
  }

  ImGui::PopID();
}

inline void displaySwordfernGuis(std::vector<vke::Swordfern>& swordferns)
{
  ImGui::Begin("Swordferns");
  for (int i = 0; i < static_cast<int>(swordferns.size()); i++)
  {
    displaySwordfernGui(swordferns[i], i);
  }
  ImGui::End();
}

inline void displayObjectGui(const std::shared_ptr<vke::RenderObject>& object,
                             const int id)
{
  ImGui::PushID(id);

  if (ImGui::CollapsingHeader(("Object " + std::to_string(id)).c_str()))
  {
    glm::vec3 position = object->getPosition();
    ImGui::SliderFloat3("Position", value_ptr(position), -50.0f, 50.0f);
    object->setPosition(position);

    glm::vec3 scale = object->getScale();
    ImGui::SliderFloat3("Scale", value_ptr(scale), 0.01f, 50.0f);
    object->setScale(scale);

    glm::vec3 rotation = object->getOrientationEuler();
    ImGui::SliderFloat3("Rotation", value_ptr(rotation), -90.0f, 90.0f);
    object->setOrientationEuler(rotation);

    auto reflectivity = object->getReflectivity();
    if (ImGui::SliderFloat("Reflectivity", &reflectivity, 0.0f, 1.0f))
    {
      object->setReflectivity(reflectivity);
    }

    auto refractivity = object->getRefractivity();
    if (ImGui::SliderFloat("Refractivity", &refractivity, 0.0f, 1.0f))
    {
      object->setRefractivity(refractivity);
    }

    auto indexOfRefraction = object->getIndexOfRefraction();
    if (ImGui::SliderFloat("Index Of Refraction", &indexOfRefraction, 0.0f, 10.0f))
    {
      object->setIndexOfRefraction(indexOfRefraction);
    }
  }

  ImGui::PopID();
}

inline void displayLightGui(const std::shared_ptr<vke::Light>& light,
                            const int id)
{
  std::shared_ptr<vke::SpotLight> spotLight = nullptr;
  std::shared_ptr<vke::DirectionalLight> directionalLight = nullptr;

  glm::vec3 position = light->getPosition();
  glm::vec3 color = light->getColor();
  float ambient = light->getAmbient();
  float diffuse = light->getDiffuse();
  float specular = light->getSpecular();
  float shadowRange = light->getShadowRange();
  vke::ShadowBias shadowBias = light->getShadowBias();
  float shadowFilterRadius = light->getShadowFilterRadius();
  float range = light->getRange();
  bool isSpotLight = light->getLightType() == vke::LightType::spotLight;

  if (isSpotLight)
  {
    spotLight = std::dynamic_pointer_cast<vke::SpotLight>(light);
  }

  const bool isDirectionalLight = light->getLightType() == vke::LightType::directionalLight;

  if (isDirectionalLight)
  {
    directionalLight = std::dynamic_pointer_cast<vke::DirectionalLight>(light);
  }

  glm::vec3 direction = isSpotLight ? spotLight->getDirection()
                                    : isDirectionalLight ? directionalLight->getDirection() : glm::vec3(0.0f);
  int cascadeCount = isDirectionalLight ? static_cast<int>(directionalLight->getCascadeCount()) : 0;
  float shadowDistance = isDirectionalLight ? directionalLight->getShadowDistance() : 0.0f;
  float splitLambda = isDirectionalLight ? directionalLight->getCascadeSplitLambda() : 0.0f;
  float coneAngle = isSpotLight ? spotLight->getConeAngle() : 0.0f;

  ImGui::PushID(id);

  if (ImGui::CollapsingHeader(("Light " + std::to_string(id)).c_str()))
  {
    if (!isDirectionalLight)
    {
      ImGui::Checkbox("Spot Light", &isSpotLight);
    }

    ImGui::ColorEdit3("Color", value_ptr(color));
    ImGui::SliderFloat("Ambient", &ambient, 0.0f, 1.0f);
    ImGui::SliderFloat("Diffuse", &diffuse, 0.0f, 1.0f);
    ImGui::SliderFloat("Specular", &specular, 0.0f, 1.0f);
    ImGui::SliderFloat("Bias Constant", &shadowBias.constant, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Bias Slope", &shadowBias.slope, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Bias Normal Offset", &shadowBias.normalOffset, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Filter Radius", &shadowFilterRadius, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);

    if (isDirectionalLight)
    {
      ImGui::SliderFloat3("Direction", value_ptr(direction), -1.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderInt("Cascade Count", &cascadeCount, 1, 4, "%d", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Shadow Distance", &shadowDistance, 1.0f, 1000.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Split Lambda", &splitLambda, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }
    else
    {
      ImGui::SliderFloat3("Position", value_ptr(position), -50.0f, 50.0f);
      ImGui::SliderFloat3("Direction", value_ptr(direction), -1.0f, 1.0f);
      ImGui::SliderFloat("Cone Angle", &coneAngle, 0.0f, 180.0f);
      ImGui::SliderFloat("Shadow Range", &shadowRange, 1.0f, 2000.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Range (0 = none)", &range, 0.0f, 200.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    }

    ImGui::Separator();
  }

  ImGui::PopID();

  light->setColor(color);
  light->setAmbient(ambient);
  light->setDiffuse(diffuse);
  light->setSpecular(specular);
  light->setShadowBias(shadowBias);
  light->setShadowFilterRadius(shadowFilterRadius);

  if (isDirectionalLight)
  {
    // The sliders can reach a zero vector, which a direction can't be
    if (glm::dot(direction, direction) > 1e-6f)
    {
      directionalLight->setDirection(glm::normalize(direction));
    }

    directionalLight->setCascadeCount(static_cast<uint32_t>(cascadeCount));
    directionalLight->setShadowDistance(shadowDistance);
    directionalLight->setCascadeSplitLambda(splitLambda);

    return;
  }

  light->setPosition(position);
  light->setShadowRange(shadowRange);

  // A range in (0, near plane] is invalid; snap it to none
  if (range != light->getRange())
  {
    light->setRange(vke::isValidLightRange(range, vke::Light::s_shadowNearPlane) ? range : 0.0f);
  }

  if (isSpotLight)
  {
    spotLight->setDirection(direction);
    spotLight->setConeAngle(coneAngle);
  }
}

inline void displayLightGuis(const std::vector<std::shared_ptr<vke::Light>>& lights)
{
  ImGui::Begin("Lights");
  for (int i = 0; i < lights.size(); i++)
  {
    displayLightGui(lights[i], i);
  }
  ImGui::End();
}

inline void displayObjectGuis(const std::vector<std::shared_ptr<vke::RenderObject>>& objects)
{
  ImGui::Begin("Objects");
  for (int i = 0; i < objects.size(); i++)
  {
    displayObjectGui(objects[i], i);
  }
  ImGui::End();
}

inline void setDockOptions(const std::shared_ptr<vke::ImGuiInstance>& gui)
{
  static bool dockPercentsSetup = false;
  static bool dockLocationsSetup = false;

  if (!dockLocationsSetup && dockPercentsSetup)
  {
    gui->dockCenter("Scene View");

    gui->dockBottom("Scene Options");

    gui->dockBottom("Swordferns");
    gui->dockBottom("Bumpy Curtain");
    gui->dockBottom("Chroma Depth");
    gui->dockBottom("Crosses");
    gui->dockBottom("Curtain");
    gui->dockBottom("Elliptical Dots");
    gui->dockBottom("Lights");
    gui->dockBottom("Magnify Whirl Mosaic");
    gui->dockBottom("Noisy Elliptical Dots");
    gui->dockBottom("Objects");
    gui->dockBottom("Rendering");
    gui->dockBottom("Snake");

    gui->dockBottom("Clouds");

    gui->dockBottom("Cube Map");

    gui->dockBottom("Smoke Systems");

    gui->dockBottom("Selected Object");

    dockLocationsSetup = true;
  }

  if (!dockPercentsSetup)
  {
    gui->setBottomDockPercent(0.3);

    dockPercentsSetup = true;
  }
}

inline void displayRayTracingOption(const std::shared_ptr<vke::RenderingManager>& renderingManager)
{
  const bool supportsRayTracing = renderingManager->supportsRayTracing();

  ImGui::BeginDisabled(!supportsRayTracing);

  bool rayTracingEnabled = renderingManager->isRayTracingEnabled();

  if (ImGui::Checkbox("Do Ray Tracing", &rayTracingEnabled))
  {
    if (rayTracingEnabled)
    {
      renderingManager->enableRayTracing();
    }
    else
    {
      renderingManager->disableRayTracing();
    }
  }

  ImGui::EndDisabled();

  if (!supportsRayTracing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip))
  {
    ImGui::SetTooltip("Ray tracing is not supported on this device");
  }
}

inline void displayFramePacingOptions(const std::shared_ptr<vke::RenderingManager>& renderingManager)
{

  bool showGrid = renderingManager->getRenderer3D()->isGridEnabled();

  if (ImGui::Checkbox("Show Grid", &showGrid))
  {
    if (showGrid)
    {
      renderingManager->getRenderer3D()->enableGrid();
    }
    else
    {
      renderingManager->getRenderer3D()->disableGrid();
    }
  }

  const auto& supportedModes = renderingManager->getSupportedPresentModes();
  const auto requestedMode = renderingManager->getPresentMode();

  if (ImGui::BeginCombo("Present Mode", vke::toString(requestedMode)))
  {
    for (const auto mode : { vke::PresentMode::fifo, vke::PresentMode::fifoRelaxed,
                             vke::PresentMode::mailbox, vke::PresentMode::immediate })
    {
      const bool supported = std::ranges::find(supportedModes, mode) != supportedModes.end();

      if (ImGui::Selectable(vke::toString(mode), mode == requestedMode,
                            supported ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled))
      {
        renderingManager->setPresentMode(mode);
      }
    }

    ImGui::EndCombo();
  }

  ImGui::Text("Active: %s", vke::toString(renderingManager->getActivePresentMode()));

  // 0 = unlimited
  if (int frameRateLimit = static_cast<int>(std::lround(renderingManager->getFrameRateLimit()));
      ImGui::SliderInt("Frame Rate Limit", &frameRateLimit, 0, 480, frameRateLimit == 0 ? "Unlimited" : "%d fps"))
  {
    renderingManager->setFrameRateLimit(frameRateLimit);
  }

  const float framerate = ImGui::GetIO().Framerate;
  ImGui::Text("Frame time: %.2f ms", framerate > 0.0f ? 1000.0f / framerate : 0.0f);
}

inline void displaySceneOptions(const std::shared_ptr<vke::RenderingManager>& renderingManager,
                                const vke::GpuCapabilities& capabilities)
{
  ImGui::Begin("Scene Options");

  bool showGrid = renderingManager->getRenderer3D()->isGridEnabled();

  if (ImGui::Checkbox("Show Grid", &showGrid))
  {
    if (showGrid)
    {
      renderingManager->getRenderer3D()->enableGrid();
    }
    else
    {
      renderingManager->getRenderer3D()->disableGrid();
    }
  }

  ImGui::TextUnformatted(capabilities.deviceName.c_str());

  displayRayTracingOption(renderingManager);

  displayFramePacingOptions(renderingManager);

  ImGui::End();
}

inline void displayGui(const std::shared_ptr<vke::ImGuiInstance>& gui,
                       const std::vector<std::shared_ptr<vke::Light>>& lights,
                       const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                       const std::shared_ptr<vke::RenderingManager>& renderingManager,
                       const vke::GpuCapabilities& capabilities)
{
  setDockOptions(gui);

  displayObjectGuis(objects);

  displayLightGuis(lights);

  displaySceneOptions(renderingManager, capabilities);
}

#endif //VKE_TESTS_GUI_H
