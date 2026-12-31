#ifndef VKE_TESTS_GUI_H
#define VKE_TESTS_GUI_H

#include "shading.h"
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/lights/DirectionalLight.h>
#include <source/components/lighting/lights/Light.h>
#include <source/components/lighting/lights/LightValues.h>
#include <source/components/lighting/lights/SpotLight.h>
#include <source/components/physicalDevice/GpuCapabilities.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/PostProcess.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/renderingManager/renderer3D/foliage/Swordfern.h>
#include <source/components/window/PresentMode.h>
#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

inline vke::PostDebugView parseDebugView(const std::string& text)
{
  if (text == "none") return vke::PostDebugView::none;
  if (text == "velocity") return vke::PostDebugView::velocity;
  if (text == "lightTiles") return vke::PostDebugView::lightTiles;
  if (text == "lightTilesWalked") return vke::PostDebugView::lightTilesWalked;
  if (text == "gbufferColor") return vke::PostDebugView::gbufferColor;
  if (text == "gbufferSpecular") return vke::PostDebugView::gbufferSpecular;
  if (text == "gbufferNormal") return vke::PostDebugView::gbufferNormal;
  if (text == "gbufferDepth") return vke::PostDebugView::gbufferDepth;

  throw std::invalid_argument("--debug-view must be none, velocity, lightTiles, lightTilesWalked, gbufferColor, "
                              "gbufferSpecular, gbufferNormal or gbufferDepth");
}

// The value of --taa-weight: a finite number within the weights TaaSettings accepts
inline float parseTaaWeight(const std::string& text)
{
  const auto malformed = [] {
    return std::invalid_argument("--taa-weight needs a number from " + std::to_string(vke::s_minTaaCurrentWeight)
                                 + " to " + std::to_string(vke::s_maxTaaCurrentWeight));
  };

  size_t used = 0;
  float weight = 0.0f;

  try
  {
    weight = std::stof(text, &used);
  }
  catch (const std::logic_error&)
  {
    throw malformed();
  }

  vke::TaaSettings taa;
  taa.currentWeight = weight;

  if (used != text.size() || !vke::isValidTaaSettings(taa))
  {
    throw malformed();
  }

  return weight;
}

// Reads --taa and --taa-weight F at argv[i] into taa, leaving i on the last argument it used; false when argv[i] is
// another flag
inline bool parseTaaFlag(const int argc,
                         char** argv,
                         int& i,
                         vke::TaaSettings& taa)
{
  const std::string_view flag = argv[i];

  if (flag == "--taa")
  {
    taa.enabled = true;

    return true;
  }

  if (flag != "--taa-weight")
  {
    return false;
  }

  if (i + 1 >= argc)
  {
    throw std::invalid_argument("--taa-weight needs a value");
  }

  taa.currentWeight = parseTaaWeight(argv[++i]);

  return true;
}

// The value of --fog-density, --fog-anisotropy or --fog-ambient: a number FogSettings accepts for the field
inline float parseFogValue(const std::string& text,
                           const char* flag,
                           float vke::FogSettings::* field)
{
  const auto malformed = [flag] {
    return std::invalid_argument(std::string(flag)
                                 + " needs a number FogSettings accepts: a density in [0, 10], an ambient intensity "
                                   "in [0, 100], an anisotropy within (-0.95, 0.95)");
  };

  size_t used = 0;
  float value = 0.0f;

  try
  {
    value = std::stof(text, &used);
  }
  catch (const std::logic_error&)
  {
    throw malformed();
  }

  vke::FogSettings fog;
  fog.*field = value;

  if (used != text.size() || !vke::isValidFogSettings(fog))
  {
    throw malformed();
  }

  return value;
}

// The FogSettings field a valued fog flag sets, or null for any other flag
inline float vke::FogSettings::* fogFlagField(const std::string_view flag)
{
  if (flag == "--fog-density")
  {
    return &vke::FogSettings::density;
  }

  if (flag == "--fog-anisotropy")
  {
    return &vke::FogSettings::anisotropy;
  }

  return flag == "--fog-ambient" ? &vke::FogSettings::ambientIntensity : nullptr;
}

inline vke::FogDetail parseFogDetail(const std::string_view value)
{
  if (value == "full")
  {
    return vke::FogDetail::full;
  }

  if (value == "low")
  {
    return vke::FogDetail::low;
  }

  throw std::invalid_argument("--fog-detail takes full or low");
}

// Reads --fog, --fog-detail full|low, --fog-density F, --fog-anisotropy F and --fog-ambient F at argv[i] into fog, leaving i on the last
// argument it used; false when argv[i] is another flag
inline bool parseFogFlag(const int argc,
                         char** argv,
                         int& i,
                         vke::FogSettings& fog)
{
  const std::string_view flag = argv[i];

  if (flag == "--fog")
  {
    fog.enabled = true;

    return true;
  }

  if (flag == "--fog-detail")
  {
    fog.detail = parseFogDetail(i + 1 < argc ? argv[++i] : "");

    return true;
  }

  float vke::FogSettings::* field = fogFlagField(flag);

  if (field == nullptr)
  {
    return false;
  }

  if (i + 1 >= argc)
  {
    throw std::invalid_argument(std::string(flag) + " needs a value");
  }

  const char* name = argv[i];
  fog.*field = parseFogValue(argv[++i], name, field);

  return true;
}

// The post processing a test app starts its view with: --debug-view NAME (parseDebugView), --taa and --taa-weight F,
// other flags ignored
inline vke::PostProcessSettings parsePostProcessArgs(const int argc,
                                                     char** argv)
{
  vke::PostProcessSettings settings;

  for (int i = 1; i < argc; ++i)
  {
    if (std::string_view(argv[i]) == "--debug-view")
    {
      if (i + 1 >= argc)
      {
        throw std::invalid_argument("--debug-view needs a value");
      }

      settings.debugView = parseDebugView(argv[++i]);
    }
    else if (!parseTaaFlag(argc, argv, i, settings.taa))
    {
      parseFogFlag(argc, argv, i, settings.fog);
    }
  }

  return settings;
}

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

// The edited value, or the current one when a component is not finite: a widget accepts a typed nan, which a light refuses
[[nodiscard]] inline float finiteOr(const float edited,
                                    const float current)
{
  return std::isfinite(edited) ? edited : current;
}

[[nodiscard]] inline glm::vec3 finiteOr(const glm::vec3& edited,
                                        const glm::vec3& current)
{
  return { finiteOr(edited.x, current.x), finiteOr(edited.y, current.y), finiteOr(edited.z, current.z) };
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
  const bool isSpotLight = light->getLightType() == vke::LightType::spotLight;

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
    ImGui::Text("Type: %s", isSpotLight ? "Spot" : isDirectionalLight ? "Directional" : "Point");

    ImGui::ColorEdit3("Color", value_ptr(color));

    // Linear light: the dim end is where small steps show
    constexpr ImGuiSliderFlags lightFlags = ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic;
    ImGui::SliderFloat("Ambient", &ambient, 0.0f, 1.0f, "%.3f", lightFlags);
    ImGui::SliderFloat("Diffuse", &diffuse, 0.0f, 1.0f, "%.3f", lightFlags);
    ImGui::SliderFloat("Specular", &specular, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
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
      ImGui::SliderFloat3("Position", value_ptr(position), -50.0f, 50.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat3("Direction", value_ptr(direction), -1.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Cone Angle", &coneAngle, vke::s_minSpotConeAngle, vke::s_maxSpotConeAngle, "%.3f",
                         ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Shadow Range", &shadowRange, 1.0f, 2000.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
      ImGui::SliderFloat("Range (0 = none)", &range, 0.0f, 200.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
    }

    ImGui::Separator();
  }

  ImGui::PopID();

  light->setColor(finiteOr(color, light->getColor()));
  light->setAmbient(finiteOr(ambient, light->getAmbient()));
  light->setDiffuse(finiteOr(diffuse, light->getDiffuse()));
  light->setSpecular(finiteOr(specular, light->getSpecular()));
  light->setShadowBias(shadowBias);
  light->setShadowFilterRadius(shadowFilterRadius);

  // The sliders can reach a zero vector, which a direction can't be; the light then keeps the one it has
  const bool hasDirection = glm::dot(direction, direction) > 1e-6f;

  if (isDirectionalLight)
  {
    if (hasDirection)
    {
      directionalLight->setDirection(direction);
    }

    directionalLight->setCascadeCount(static_cast<uint32_t>(cascadeCount));
    directionalLight->setShadowDistance(shadowDistance);
    directionalLight->setCascadeSplitLambda(splitLambda);

    return;
  }

  light->setPosition(finiteOr(position, light->getPosition()));
  light->setShadowRange(shadowRange);

  // A range in (0, near plane] is invalid; snap it to none
  if (range != light->getRange())
  {
    light->setRange(vke::isValidLightRange(range, vke::Light::s_shadowNearPlane) ? range : 0.0f);
  }

  if (isSpotLight)
  {
    if (hasDirection)
    {
      spotLight->setDirection(direction);
    }

    spotLight->setConeAngle(finiteOr(coneAngle, spotLight->getConeAngle()));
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

  ImGui::BeginDisabled(!supportsRayTracing);

  bool mergeStaticShadowCasters = renderingManager->isStaticShadowCasterMergingEnabled();

  if (ImGui::Checkbox("Merge Static Shadow Casters", &mergeStaticShadowCasters))
  {
    renderingManager->setStaticShadowCasterMerging(mergeStaticShadowCasters);
  }

  ImGui::EndDisabled();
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

// Smooths a value per key so numbers that change every frame stay readable.
inline double smoothedValue(std::unordered_map<std::string, double>& values,
                            const std::string& key,
                            const double value)
{
  const auto [it, inserted] = values.try_emplace(key, value);

  if (!inserted)
  {
    it->second += (value - it->second) * 0.05;
  }

  return it->second;
}

inline void displayTimingSpans(const std::vector<vke::TimingSpan>& spans,
                               const char* prefix,
                               std::unordered_map<std::string, double>& smoothed)
{
  std::string path;

  for (const auto& span : spans)
  {
    // The key holds the depth too, so the same name under different parents stays apart
    path.assign(prefix).append(std::to_string(span.depth)).append(span.name);

    const double milliseconds = smoothedValue(smoothed, path, span.durationMilliseconds);

    ImGui::Text("%*s%.*s%s", static_cast<int>(span.depth * 2), "", static_cast<int>(span.name.size()), span.name.data(),
                span.wait ? " (wait)" : "");
    ImGui::SameLine(ImGui::GetFontSize() * 18.0f);
    ImGui::Text("%7.3f ms", milliseconds);
  }
}

inline void displayFrameCounts(const vke::FrameStatistics& statistics);

inline void displayFrameStatistics(const vke::Profiler& profiler)
{
  static std::unordered_map<std::string, double> smoothed;

  const auto& statistics = profiler.getFrameStatistics();

  if (statistics.frameNumber == 0)
  {
    ImGui::TextUnformatted("No frame finished yet");
    return;
  }

  const double cpuFrame = smoothedValue(smoothed, "cpu frame", statistics.cpu.frameMilliseconds);
  const double cpuWork = smoothedValue(smoothed, "cpu work", statistics.cpu.workMilliseconds());

  ImGui::Text("CPU: %.3f ms per frame, %.3f ms working", cpuFrame, cpuWork);

  if (statistics.gpu.available)
  {
    ImGui::Text("GPU: %.3f ms per frame", smoothedValue(smoothed, "gpu frame", statistics.gpu.frameMilliseconds));
  }
  else
  {
    ImGui::TextUnformatted("GPU: timing not supported on this device");
  }

  if (ImGui::TreeNode("CPU stages"))
  {
    displayTimingSpans(statistics.cpu.spans, "cpu", smoothed);
    ImGui::TreePop();
  }

  if (statistics.gpu.available && ImGui::TreeNode("GPU passes"))
  {
    displayTimingSpans(statistics.gpu.spans, "gpu", smoothed);
    ImGui::TreePop();
  }

  displayFrameCounts(statistics);
}

inline void displayFrameCounts(const vke::FrameStatistics& statistics)
{
  const auto& commands = statistics.commands;
  ImGui::Text("Draws %u, instances %llu, triangles %llu", commands.drawCalls,
              static_cast<unsigned long long>(commands.instances), static_cast<unsigned long long>(commands.triangles));
  ImGui::Text("Dispatches %u, ray traces %u", commands.dispatches, commands.traceRays);

  const auto& resources = statistics.resources;
  ImGui::Text("Textures %u, models %u, meshes %u", resources.textures, resources.models, resources.meshes);
  ImGui::Text("Render objects %u, materials %u, lights %u, volume surfaces %u", resources.renderObjects,
              resources.materials, resources.lights, resources.volumeSurfaces);

  constexpr double mebibyte = 1024.0 * 1024.0;
  const auto& memory = statistics.memory;

  if (memory.budgetAvailable)
  {
    ImGui::Text("Device memory %.1f / %.1f MiB, host %.1f / %.1f MiB", memory.deviceLocalUsageBytes / mebibyte,
                memory.deviceLocalBudgetBytes / mebibyte, memory.hostUsageBytes / mebibyte, memory.hostBudgetBytes / mebibyte);
  }
  else
  {
    ImGui::TextUnformatted("Memory usage not reported on this device");
  }

  ImGui::Text("Engine memory %.1f / %.1f MiB in %u of %u allocations", memory.engineUsedBytes / mebibyte,
              memory.engineReservedBytes / mebibyte, memory.allocationCount, memory.maxAllocationCount);

  ImGui::Text("Engine memory budget %.1f MiB: %s", memory.effectiveBudgetBytes / mebibyte,
              vke::memoryPressureName(memory.pressure));

  ImGui::Text("Pending uploads %.2f MiB", statistics.pendingUploadBytes / mebibyte);

  const auto& residency = statistics.residency;
  ImGui::Text("Texture levels %.1f / %.1f MiB, %u textures and models short of levels", memory.textureResidentBytes / mebibyte,
              memory.textureFullBytes / mebibyte, residency.belowDemand);

  ImGui::Text("Geometry %.1f / %.1f MiB, %u objects coarser than chosen", memory.geometryResidentBytes / mebibyte,
              memory.geometryFullBytes / mebibyte, residency.coarserObjects);
}

// A combo over the names of an enum's values; returns whether the choice changed
inline bool displayEnumCombo(const char* label,
                             uint32_t& value,
                             const char* const* names,
                             const int count)
{
  bool changed = false;

  if (ImGui::BeginCombo(label, names[value]))
  {
    for (int i = 0; i < count; ++i)
    {
      if (ImGui::Selectable(names[i], static_cast<uint32_t>(i) == value))
      {
        value = static_cast<uint32_t>(i);
        changed = true;
      }
    }

    ImGui::EndCombo();
  }

  return changed;
}

// The automatic exposure's limits and adaptation speeds; returns whether one changed. The limits never cross: the one
// being edited pushes the other along.
inline bool displayAutoExposureOptions(vke::ExposureSettings& exposure)
{
  constexpr ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;

  const bool minChanged = ImGui::SliderFloat("Min EV", &exposure.minEv, -16.0f, 16.0f, "%.3f", flags);
  const bool maxChanged = ImGui::SliderFloat("Max EV", &exposure.maxEv, -16.0f, 16.0f, "%.3f", flags);

  if (minChanged)
  {
    exposure.maxEv = std::max(exposure.maxEv, exposure.minEv);
  }
  else if (maxChanged)
  {
    exposure.minEv = std::min(exposure.minEv, exposure.maxEv);
  }

  bool changed = minChanged || maxChanged;
  changed |= ImGui::SliderFloat("Brighten speed", &exposure.brightenSpeed, 0.0f, 10.0f, "%.3f", flags);
  changed |= ImGui::SliderFloat("Darken speed", &exposure.darkenSpeed, 0.0f, 10.0f, "%.3f", flags);

  return changed;
}

// The bloom's checkbox and, while it is on, its sliders; returns whether one changed. Every slider clamps to a valid
// value.
inline bool displayBloomOptions(vke::BloomSettings& bloom)
{
  constexpr ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;

  bool changed = ImGui::Checkbox("Bloom", &bloom.enabled);

  if (bloom.enabled)
  {
    changed |= ImGui::SliderFloat("Bloom intensity", &bloom.intensity, 0.0f, 1.0f, "%.3f", flags);
    changed |= ImGui::SliderFloat("Bloom threshold", &bloom.threshold, 0.0f, 8.0f, "%.3f", flags);
    changed |= ImGui::SliderFloat("Bloom knee", &bloom.knee, 0.0f, 1.0f, "%.3f", flags);
    changed |= ImGui::SliderFloat("Bloom radius", &bloom.radius, 0.25f, vke::s_maxBloomRadius, "%.3f", flags);
  }

  return changed;
}

// The temporal anti-aliasing checkbox and, while it is on, its weight; returns whether one changed. The slider clamps
// to a valid value.
inline bool displayTaaOptions(vke::TaaSettings& taa)
{
  bool changed = ImGui::Checkbox("Temporal AA", &taa.enabled);

  if (taa.enabled)
  {
    changed |= ImGui::SliderFloat("TAA current weight", &taa.currentWeight, vke::s_minTaaCurrentWeight,
                                  vke::s_maxTaaCurrentWeight, "%.3f", ImGuiSliderFlags_AlwaysClamp);
  }

  return changed;
}

// The fog's checkbox and, while it is on, its sliders; returns whether one changed. Every slider clamps to a valid
// value.
inline bool displayFogOptions(vke::FogSettings& fog)
{
  constexpr ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;

  bool changed = ImGui::Checkbox("Fog", &fog.enabled);

  if (fog.enabled)
  {
    bool low = fog.detail == vke::FogDetail::low;

    if (ImGui::Checkbox("Fog low detail", &low))
    {
      fog.detail = low ? vke::FogDetail::low : vke::FogDetail::full;
      changed = true;
    }

    changed |= ImGui::SliderFloat("Fog density", &fog.density, 0.0f, 0.2f, "%.4f", flags);
    changed |= ImGui::SliderFloat("Fog height falloff", &fog.heightFalloff, 0.0f, 1.0f, "%.3f", flags);
    changed |= ImGui::SliderFloat("Fog base height", &fog.baseHeight, -50.0f, 50.0f, "%.2f", flags);
    changed |= ImGui::SliderFloat("Fog anisotropy", &fog.anisotropy, -0.94f, 0.94f, "%.3f", flags);
    changed |= ImGui::SliderFloat("Fog max distance", &fog.maxDistance, 1.0f, 1000.0f, "%.1f", flags);
    changed |= ImGui::SliderFloat("Fog ambient intensity", &fog.ambientIntensity, 0.0f, 4.0f, "%.3f", flags);
  }

  return changed;
}

// Ignored while ray tracing is on
inline void displayViewShading(vke::View& view)
{
  bool deferred = view.getShading() == vke::ViewShading::deferred;

  if (ImGui::Checkbox("Deferred shading", &deferred))
  {
    view.setShading(deferred ? vke::ViewShading::deferred : vke::ViewShading::forward);
  }
}

inline void displayViewPostProcess(vke::View& view)
{
  static constexpr const char* operatorNames[] { "Clamp", "Reinhard", "ACES (fitted)", "Khronos PBR Neutral" };
  static constexpr const char* modeNames[] { "Manual", "Automatic" };
  static constexpr const char* debugViewNames[] {
    "None", "Velocity", "Light tiles", "Light tiles walked",
    "G-buffer color", "G-buffer specular", "G-buffer normal", "G-buffer depth"
  };

  vke::PostProcessSettings settings = view.getPostProcessSettings();
  vke::ExposureSettings& exposure = settings.exposure;

  uint32_t tonemap = static_cast<uint32_t>(settings.tonemap);
  uint32_t mode = static_cast<uint32_t>(exposure.mode);
  uint32_t debugView = static_cast<uint32_t>(settings.debugView);

  bool changed = displayEnumCombo("Tonemap", tonemap, operatorNames, 4);
  changed |= displayEnumCombo("Exposure mode", mode, modeNames, 2);
  changed |= ImGui::SliderFloat(mode == 0 ? "Exposure EV" : "Compensation EV", &exposure.exposureEv, -10.0f, 10.0f,
                                "%.3f", ImGuiSliderFlags_AlwaysClamp);

  settings.tonemap = static_cast<vke::TonemapOperator>(tonemap);
  exposure.mode = static_cast<vke::ExposureMode>(mode);

  changed |= displayEnumCombo("Debug view", debugView, debugViewNames, 8);
  settings.debugView = static_cast<vke::PostDebugView>(debugView);

  if (exposure.mode == vke::ExposureMode::automatic)
  {
    changed |= displayAutoExposureOptions(exposure);
  }

  changed |= displayBloomOptions(settings.bloom);

  changed |= displayTaaOptions(settings.taa);

  changed |= displayFogOptions(settings.fog);

  changed |= ImGui::Checkbox("Dither", &settings.dither);

  if (changed)
  {
    view.setPostProcessSettings(settings);
  }

  displayViewShading(view);
}

// One group of options per view, since each view tonemaps, exposes, blooms and anti-aliases on its own
inline void displayPostProcessOptions(const std::shared_ptr<vke::RenderingManager>& renderingManager)
{
  for (const auto& view : renderingManager->getViews())
  {
    ImGui::PushID(view->getName().c_str());

    ImGui::TextUnformatted(view->getName().c_str());

    displayViewPostProcess(*view);

    ImGui::PopID();
  }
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

  if (ImGui::CollapsingHeader("Post Processing"))
  {
    displayPostProcessOptions(renderingManager);
  }

  if (ImGui::CollapsingHeader("Frame Statistics"))
  {
    displayFrameStatistics(*renderingManager->getProfiler());
  }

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
