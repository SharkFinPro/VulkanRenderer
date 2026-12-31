#include "../common/testConfig.h"
#include "Profile.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/PresentMode.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t PARTICLES = 100000;
  constexpr uint32_t WARMUP_FRAMES = 60;

  // Full from the first step (a prewarm) and kept full: 50,000 a second living 2 s, under every force
  vke::ParticleEmitterDescription profileDescription()
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = PARTICLES;
    description.duration = 2.0f;
    description.looping = true;
    description.prewarm = true;
    description.rate = 50000.0f;
    description.lifetime = { 2.0f, 2.0f };
    description.speed = { 0.2f, 0.6f };
    description.size = { 0.02f, 0.04f };
    description.shape.type = vke::ParticleEmitterShape::sphere;
    description.shape.radius = 1.5f;
    description.gravityMultiplier = 0.05f;
    description.drag = 0.2f;
    description.noiseStrength = 0.5f;
    description.colorOverLife = { { 0.0f, { 1.0f, 0.8f, 0.3f, 1.0f } }, { 1.0f, { 1.0f, 0.2f, 0.1f, 0.0f } } };

    return description;
  }

  struct Samples {
    std::vector<double> compute;
    std::vector<double> draw;
    std::vector<double> gpuFrame;
    std::vector<double> cpuFrame;
    std::vector<double> alive;
  };

  bool parentIs(const std::vector<vke::TimingSpan>& spans,
                const vke::TimingSpan& span,
                const std::string_view name)
  {
    return span.parent != vke::TimingSpan::noParent && spans[span.parent].name == name;
  }

  // The particle spans of one finished frame: the compute pass under Compute, and every view's draw added up
  void record(const vke::FrameStatistics& statistics,
              const uint32_t alive,
              Samples& samples)
  {
    double compute = 0.0;
    double draw = 0.0;

    for (const vke::TimingSpan& span : statistics.gpu.spans)
    {
      if (span.name != "Particles")
      {
        continue;
      }

      (parentIs(statistics.gpu.spans, span, "Compute") ? compute : draw) += span.durationMilliseconds;
    }

    samples.compute.push_back(compute);
    samples.draw.push_back(draw);
    samples.gpuFrame.push_back(statistics.gpu.frameMilliseconds);
    samples.cpuFrame.push_back(statistics.cpu.frameMilliseconds);
    samples.alive.push_back(alive);
  }

  void printMetric(const char* name,
                   std::vector<double> values)
  {
    if (values.empty())
    {
      return;
    }

    std::ranges::sort(values);

    double sum = 0.0;

    for (const double value : values)
    {
      sum += value;
    }

    const auto at = [&values](const double fraction) {
      const auto index = static_cast<size_t>(std::ceil(fraction * static_cast<double>(values.size())));
      return values[std::min(index, values.size()) - 1];
    };

    std::cout << std::left << std::setw(24) << name << std::right << " mean " << sum / static_cast<double>(values.size())
              << " min " << values.front() << " median " << at(0.5) << " p95 " << at(0.95) << " max "
              << values.back() << std::endl;
  }

  void printSamples(const vke::VulkanEngine& renderer,
                    const bool raster,
                    const Samples& samples)
  {
    const vke::GpuCapabilities capabilities = renderer.getGpuCapabilities();

    std::cout << std::fixed << std::setprecision(3);
    std::cout << capabilities.deviceName << ", " << (raster ? "raster" : "ray tracing") << ", "
              << samples.alive.size() << " frames after " << WARMUP_FRAMES << " warmup (times in ms)" << std::endl;

    printMetric("particles alive", samples.alive);
    printMetric("GPU particle compute", samples.compute);
    printMetric("GPU particle draw", samples.draw);
    printMetric("GPU frame", samples.gpuFrame);
    printMetric("CPU frame", samples.cpuFrame);

    if (samples.compute.empty())
    {
      std::cout << "No GPU timings: the device does not support them" << std::endl;
    }
  }
}

void runParticleProfile(const bool raster,
                        const uint32_t frames)
{
  vke::EngineConfig config = createParticleEngineConfig(raster);
  // A GPU held to the display rate may lower its clocks, which would skew the timings
  config.rendering.presentMode = vke::PresentMode::mailbox;

  vke::VulkanEngine renderer(testConfig(config));

  const auto sceneView = renderer.getRenderingManager()->createView(testView({
    .name = "Scene View",
    .camera = renderer.getCamera()
  }));

  ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

  const auto system = renderer.getAssetManager()->createParticleSystem(profileDescription(), 1);
  const auto renderer3D = renderer.getRenderingManager()->getRenderer3D();
  const auto profiler = renderer.getRenderingManager()->getProfiler();
  const glm::mat4 model = glm::translate(glm::mat4(1.0f), { 0.0f, 0.0f, 5.0f });

  Samples samples;
  uint64_t lastFrameNumber = 0;

  for (uint32_t frame = 0; renderer.isActive() && frame < WARMUP_FRAMES + frames; ++frame)
  {
    system->advance(STEP);
    renderer3D->renderParticleSystem(system, model);

    renderer.render();

    const vke::FrameStatistics& statistics = profiler->getFrameStatistics();

    // One sample per published frame; the alive count is read back with its own lag, so it is approximate
    if (frame >= WARMUP_FRAMES && statistics.gpu.available && statistics.frameNumber != lastFrameNumber)
    {
      lastFrameNumber = statistics.frameNumber;
      record(statistics, system->getAliveCount(), samples);
    }
  }

  printSamples(renderer, raster, samples);
}
