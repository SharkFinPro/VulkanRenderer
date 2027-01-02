#ifndef VKE_WALKINGCROWD_CROWDREPORT_H
#define VKE_WALKINGCROWD_CROWDREPORT_H

#include <source/VulkanEngine.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string_view>

// What the crowd costs, over the frames after the first ones
class CrowdReport {
public:
  static constexpr uint64_t s_warmupFrames = 150;
  static constexpr uint64_t s_minimumCounted = 200;

  // After each render(). posing is how long the app took to pose the crowd.
  void record(const vke::VulkanEngine& renderer,
              const double posingMilliseconds)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    if (statistics.frameNumber <= std::max(m_lastFrame, s_warmupFrames))
    {
      return;
    }

    m_lastFrame = statistics.frameNumber;
    ++m_counted;
    m_posing.add(posingMilliseconds);
    m_cpu.add(statistics.cpu.workMilliseconds());
    m_gpu.add(statistics.gpu.frameMilliseconds);
    m_timed += statistics.gpu.spans.empty() ? 0u : 1u;

    double following = 0.0;

    for (Pass& pass : m_passes)
    {
      const double duration = durationOf(statistics, pass.name);
      pass.time.add(duration);
      following += pass.followsPose ? duration : 0.0;
    }

    m_following.add(following);
  }

  // False when too few frames were counted or, with a budget above 0, following the poses took more of the GPU's
  // milliseconds on average or was not timed
  [[nodiscard]] bool print(const double budget) const
  {
    std::cout << "counted " << m_counted << " frames after frame " << s_warmupFrames
              << ", milliseconds on average and at most\n" << std::fixed << std::setprecision(3);

    printTime("CPU: posing in the app", m_posing);
    printTime("CPU: all work of a frame", m_cpu);
    printTime("GPU: frame", m_gpu);

    for (const Pass& pass : m_passes)
    {
      if (pass.time.most > 0.0)
      {
        printTime(pass.name, pass.time);
      }
    }

    printTime("GPU: following the poses", m_following);

    const bool enough = m_counted >= s_minimumCounted;
    const bool within = budget <= 0.0 || (m_timed > 0 && average(m_following) <= budget);

    std::cout << (enough ? "" : "FAIL: too few frames were counted\n")
              << (within ? "" : "FAIL: following the poses is over the budget or has no GPU times\n");

    return enough && within;
  }

private:
  struct Time {
    double total = 0.0;
    double most = 0.0;

    void add(const double milliseconds)
    {
      total += milliseconds;
      most = std::max(most, milliseconds);
    }
  };

  struct Pass {
    std::string_view name;
    // Costs what the moving rigs have, whatever is seen of them
    bool followsPose = false;
    Time time {};
  };

  // All the spans of the name in the frame, which are not nested in each other
  [[nodiscard]] static double durationOf(const vke::FrameStatistics& statistics,
                                         const std::string_view name)
  {
    double duration = 0.0;

    for (const auto& span : statistics.gpu.spans)
    {
      duration += name == span.name ? span.durationMilliseconds : 0.0;
    }

    return duration;
  }

  [[nodiscard]] double average(const Time& time) const
  {
    return m_counted == 0 ? 0.0 : time.total / static_cast<double>(m_counted);
  }

  void printTime(const std::string_view name,
                 const Time& time) const
  {
    std::cout << "  " << std::left << std::setw(28) << name << std::right << std::setw(9) << average(time)
              << std::setw(9) << time.most << '\n';
  }

  uint64_t m_lastFrame = 0;
  uint64_t m_counted = 0;
  uint64_t m_timed = 0;
  Time m_posing;
  Time m_cpu;
  Time m_gpu;
  Time m_following;
  std::array<Pass, 9> m_passes {{
    { .name = "Skinning", .followsPose = true },
    { .name = "Skinned BLAS", .followsPose = true },
    { .name = "Acceleration structures" },
    { .name = "Directional shadow maps" },
    { .name = "Shadow maps" },
    { .name = "G-buffer" },
    { .name = "Velocity" },
    { .name = "Ray tracing" },
    { .name = "Scene" }
  }};
};

#endif //VKE_WALKINGCROWD_CROWDREPORT_H
