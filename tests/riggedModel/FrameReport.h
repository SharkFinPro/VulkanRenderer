#ifndef VKE_TESTS_RIGGEDMODEL_FRAMEREPORT_H
#define VKE_TESTS_RIGGEDMODEL_FRAMEREPORT_H

#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/VulkanEngine.h>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string>

// What --frames N prints: the draws and instances of the frames after a warm-up, and whether any of them built a BLAS
class FrameReport {
public:
  // StaticShadowSet merges what has held still for 60 frames, which the floor does once; that build is not counted
  static constexpr uint64_t s_warmupFrames = 150;

  static constexpr uint64_t s_minimumCounted = 200;

  // After each render()
  void record(const vke::VulkanEngine& renderer)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    if (statistics.frameNumber <= std::max(m_lastFrame, s_warmupFrames))
    {
      return;
    }

    m_lastFrame = statistics.frameNumber;
    ++m_counted;
    m_draws.add(statistics.commands.drawCalls);
    m_instances.add(statistics.commands.instances);
    m_timed = m_timed || statistics.gpu.available;

    // A frame with several spans of one name counts once
    std::set<std::string> built;

    for (const auto& span : statistics.gpu.spans)
    {
      if (std::string(span.name).find("BLAS") != std::string::npos)
      {
        built.emplace(span.name);
      }
    }

    for (const std::string& name : built)
    {
      ++m_builds[name];
    }
  }

  // Prints what was counted. False when too few frames were, or one of them built a BLAS.
  [[nodiscard]] bool print() const
  {
    std::cout << "counted " << m_counted << " frames after frame " << s_warmupFrames << '\n';

    if (m_counted < s_minimumCounted)
    {
      std::cout << "FAIL: fewer than " << s_minimumCounted << " frames were counted\n";
      return false;
    }

    std::cout << "draw calls per frame " << m_draws.least << " to " << m_draws.most << '\n'
              << "instances per frame " << m_instances.least << " to " << m_instances.most << '\n';

    for (const auto& [name, frames] : m_builds)
    {
      std::cout << "FAIL: span \"" << name << "\" in " << frames << " frames\n";
    }

    if (m_builds.empty())
    {
      std::cout << (m_timed ? "no BLAS span in any frame\n"
                            : "BLAS builds not checked: the device times no GPU work\n");
    }

    return m_builds.empty();
  }

private:
  struct Range {
    uint64_t least = std::numeric_limits<uint64_t>::max();
    uint64_t most = 0;

    void add(const uint64_t value)
    {
      least = std::min(least, value);
      most = std::max(most, value);
    }
  };

  uint64_t m_lastFrame = 0;
  uint64_t m_counted = 0;
  bool m_timed = false;
  Range m_draws;
  Range m_instances;
  std::map<std::string, uint64_t> m_builds;
};

#endif //VKE_TESTS_RIGGEDMODEL_FRAMEREPORT_H
