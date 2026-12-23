#ifndef VKE_TESTS_PIPELINEGUI_H
#define VKE_TESTS_PIPELINEGUI_H

#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/PipelineParameters.h>
#include <imgui.h>
#include <memory>
#include <variant>

// A window of sliders for one pipeline's parameters

inline void displayParametersGui(std::monostate&)
{}

inline void displayParametersGui(vke::BumpyCurtainParameters& parameters)
{
  ImGui::Begin("Bumpy Curtain");

  ImGui::SliderFloat("Amplitude", &parameters.amplitude, 0.001f, 3.0f);
  ImGui::SliderFloat("Period", &parameters.period, 0.1f, 10.0f);
  ImGui::SliderFloat("Shininess", &parameters.shininess, 1.0f, 100.0f);

  ImGui::Separator();

  ImGui::SliderFloat("Noise Amplitude", &parameters.noiseAmplitude, 0.0f, 10.0f);
  ImGui::SliderFloat("Noise Frequency", &parameters.noiseFrequency, 0.1f, 10.0f);

  ImGui::End();
}

inline void displayParametersGui(vke::CrossesParameters& parameters)
{
  ImGui::Begin("Crosses");

  ImGui::SliderInt("Level", &parameters.level, 0, 3);

  ImGui::SliderFloat("Quantize", &parameters.quantize, 2.0f, 50.0f);

  ImGui::SliderFloat("Size", &parameters.size, 0.0001f, 0.1f);

  ImGui::SliderFloat("Shininess", &parameters.shininess, 2.0f, 50.0f);

  ImGui::Separator();

  ImGui::Text("Chroma Depth");

  ImGui::Checkbox("Use Chroma Depth", &parameters.useChromaDepth);

  ImGui::SliderFloat("Blue Depth", &parameters.blueDepth, 0.0f, 50.0f);

  ImGui::SliderFloat("Red Depth", &parameters.redDepth, 0.0f, 50.0f);

  ImGui::End();
}

inline void displayParametersGui(vke::CubeMapParameters& parameters)
{
  ImGui::Begin("Cube Map");

  ImGui::SliderFloat("Refract | Reflect -> Blend", &parameters.mix, 0.0f, 1.0f);
  ImGui::SliderFloat("Index of Refraction", &parameters.refractionIndex, 0.0f, 5.0f);
  ImGui::SliderFloat("White Mix", &parameters.whiteMix, 0.0f, 1.0f);

  ImGui::Separator();

  ImGui::SliderFloat("Noise Amplitude", &parameters.noiseAmplitude, 0.0f, 5.0f);
  ImGui::SliderFloat("Noise Frequency", &parameters.noiseFrequency, 0.0f, 0.5f);

  ImGui::End();
}

inline void displayParametersGui(vke::CurtainParameters& parameters)
{
  ImGui::Begin("Curtain");

  ImGui::SliderFloat("Amplitude", &parameters.amplitude, 0.001f, 3.0f);
  ImGui::SliderFloat("Period", &parameters.period, 0.1f, 10.0f);
  ImGui::SliderFloat("Shininess", &parameters.shininess, 1.0f, 100.0f);

  ImGui::End();
}

inline void displayParametersGui(vke::EllipticalDotsParameters& parameters)
{
  ImGui::Begin("Elliptical Dots");

  ImGui::SliderFloat("Shininess", &parameters.shininess, 1.0f, 25.0f);
  ImGui::SliderFloat("S Diameter", &parameters.sDiameter, 0.001f, 0.5f);
  ImGui::SliderFloat("T Diameter", &parameters.tDiameter, 0.001f, 0.5f);
  ImGui::SliderFloat("blendFactor", &parameters.blendFactor, 0.0f, 1.0f);

  ImGui::End();
}

inline void displayParametersGui(vke::MagnifyWhirlMosaicParameters& parameters)
{
  ImGui::Begin("Magnify Whirl Mosaic");

  ImGui::SliderFloat("Lens S Center", &parameters.lensS, 0.0f, 1.0f);
  ImGui::SliderFloat("Lens T Center", &parameters.lensT, 0.0f, 1.0f);
  ImGui::SliderFloat("Lens Radius", &parameters.lensRadius, 0.01f, 0.75f);

  ImGui::Separator();

  ImGui::SliderFloat("Magnification", &parameters.magnification, 0.1f, 7.5f);
  ImGui::SliderFloat("Whirl", &parameters.whirl, -30.0f, 30.0f);
  ImGui::SliderFloat("Mosaic", &parameters.mosaic, 0.001f, 0.1f);

  ImGui::End();
}

inline void displayParametersGui(vke::NoisyEllipticalDotsParameters& parameters)
{
  ImGui::Begin("Noisy Elliptical Dots");

  ImGui::SliderFloat("Shininess", &parameters.shininess, 1.0f, 25.0f);
  ImGui::SliderFloat("S Diameter", &parameters.sDiameter, 0.001f, 0.5f);
  ImGui::SliderFloat("T Diameter", &parameters.tDiameter, 0.001f, 0.5f);
  ImGui::SliderFloat("blendFactor", &parameters.blendFactor, 0.0f, 1.0f);

  ImGui::Separator();

  ImGui::SliderFloat("Noise Amplitude", &parameters.noiseAmplitude, 0.0f, 1.0f);
  ImGui::SliderFloat("Noise Frequency", &parameters.noiseFrequency, 0.0f, 10.0f);

  ImGui::End();
}

inline void displayParametersGui(vke::SnakeParameters& parameters)
{
  ImGui::Begin("Snake");

  ImGui::SliderFloat("Wiggle", &parameters.wiggle, -1.0f, 1.0f);

  ImGui::End();
}

inline void displayParametersGui(vke::PipelineParameters& parameters)
{
  std::visit([](auto& values) { displayParametersGui(values); }, parameters);
}

// The sliders only while the raster pipelines draw: the ray tracer reads no parameters
template <typename Parameters>
void displayRasterParametersGui(const std::shared_ptr<vke::RenderingManager>& renderingManager,
                                Parameters& parameters)
{
  if (!renderingManager->isRayTracingEnabled())
  {
    displayParametersGui(parameters);
  }
}

#endif //VKE_TESTS_PIPELINEGUI_H
