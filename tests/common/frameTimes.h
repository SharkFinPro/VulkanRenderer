#ifndef VKE_TESTS_FRAMETIMES_H
#define VKE_TESTS_FRAMETIMES_H

#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/VulkanEngine.h>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// The median GPU time of every span over the frames after a warm-up, and the device memory, for --frames N
class FrameTimes {
public:
  // After each render()
  void record(const vke::VulkanEngine& renderer)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    if (!statistics.gpu.available || statistics.frameNumber <= std::max(m_lastFrame, s_warmupFrames))
    {
      return;
    }

    m_lastFrame = statistics.frameNumber;
    m_bytes = statistics.memory.deviceLocalUsageBytes;
    m_spans["Frame"].push_back(statistics.gpu.frameMilliseconds);

    // Views share span names, so a frame's are added up
    std::map<std::string, double> sums;

    for (const auto& span : statistics.gpu.spans)
    {
      sums[std::string(span.name)] += span.durationMilliseconds;
    }

    for (const auto& [name, milliseconds] : sums)
    {
      m_spans[name].push_back(milliseconds);
    }
  }

  // Whether a span whose name holds part was timed after the warm-up ("Frame" once any GPU time was read)
  [[nodiscard]] bool saw(const std::string_view part) const
  {
    return std::ranges::any_of(m_spans, [part](const auto& span) {
      return span.first.find(part) != std::string::npos;
    });
  }

  void print()
  {
    std::cout << "Device memory " << m_bytes / (1024 * 1024) << " MiB, median GPU ms:";

    for (auto& [name, values] : m_spans)
    {
      std::ranges::sort(values);
      std::cout << "  " << name << ' ' << values[values.size() / 2];
    }

    std::cout << std::endl;
  }

private:
  static constexpr uint64_t s_warmupFrames = 60;

  uint64_t m_lastFrame = 0;
  uint64_t m_bytes = 0;
  std::map<std::string, std::vector<double>> m_spans;
};

#endif //VKE_TESTS_FRAMETIMES_H
