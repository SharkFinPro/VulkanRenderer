#ifndef VKE_TESTS_RIGGEDMODEL_FRAMEREPORT_H
#define VKE_TESTS_RIGGEDMODEL_FRAMEREPORT_H

#include <source/components/profiler/FrameStatistics.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/VulkanEngine.h>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>

// What --frames N prints: the draws and instances of the frames after a warm-up, and whether any of them built the static
// shadow BLAS. Other builds have no GPU span of their own, so it does not see them. Also in how many the rigs were
// skinned, and the longest that took on the GPU: every one with GPU times, while skinned rigs move.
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
    m_traced += hasSpan(statistics, "Acceleration structures") ? 1u : 0u;

    m_timed += statistics.gpu.spans.empty() ? 0u : 1u;

    for (const auto& span : statistics.gpu.spans)
    {
      if (std::string_view(span.name) == "Skinning")
      {
        ++m_skinned;
        m_longestSkinning = std::max(m_longestSkinning, static_cast<double>(span.durationMilliseconds));
      }
    }

    m_built += hasSpan(statistics, "Static shadow BLAS") ? 1u : 0u;
  }

  // Prints what was counted. False when too few frames were, one of them built the BLAS, or one did not
  // skin though skinned rigs move.
  [[nodiscard]] bool print(const bool skinsEach) const
  {
    std::cout << "counted " << m_counted << " frames after frame " << s_warmupFrames << '\n';

    if (m_counted < s_minimumCounted)
    {
      std::cout << "FAIL: fewer than " << s_minimumCounted << " frames were counted\n";
      return false;
    }

    std::cout << "draw calls per frame " << m_draws.least << " to " << m_draws.most << '\n'
              << "instances per frame " << m_instances.least << " to " << m_instances.most << '\n';

    const bool skinned = !skinsEach || m_skinned == m_timed;

    if (m_skinned > 0 || skinsEach)
    {
      std::cout << (skinned ? "" : "FAIL: ") << "skinned in " << m_skinned << " of " << m_timed
                << " frames with GPU times, at most " << m_longestSkinning << " ms on the GPU\n";
    }

    if (m_traced == 0)
    {
      std::cout << "static shadow BLAS not checked: no frame has GPU times of ray tracing\n";
      return skinned;
    }

    std::cout << (m_built == 0 ? "" : "FAIL: ") << "static shadow BLAS built in " << m_built << " of " << m_traced
              << " traced frames\n";

    return skinned && m_built == 0;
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

  [[nodiscard]] static bool hasSpan(const vke::FrameStatistics& statistics,
                                    const std::string_view name)
  {
    return std::ranges::any_of(statistics.gpu.spans, [name](const auto& span) { return name == span.name; });
  }

  uint64_t m_lastFrame = 0;
  uint64_t m_counted = 0;
  // Of those counted, the ones with GPU times of ray tracing, and of these the ones that built the BLAS
  uint64_t m_traced = 0;
  uint64_t m_built = 0;
  uint64_t m_timed = 0;
  uint64_t m_skinned = 0;
  double m_longestSkinning = 0.0;
  Range m_draws;
  Range m_instances;
};

#endif //VKE_TESTS_RIGGEDMODEL_FRAMEREPORT_H
