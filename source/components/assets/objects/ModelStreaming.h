#ifndef VKE_MODELSTREAMING_H
#define VKE_MODELSTREAMING_H

#include "components/assets/textures/MipStreaming.h"
#include "components/logicalDevice/MemoryRetry.h"
#include <algorithm>
#include <cstdint>
#include <limits>

namespace vke {

  // The rules ModelStreamer follows, engine independent: checked by the modelResidency headless test. Levels are by
  // their finest, so more is fewer of them.

  // Whether a change under way is still of use when another level is asked for: only one that goes the same way, and once
  // it has begun to read, only one that is on the way there
  [[nodiscard]] constexpr bool leadsTo(const uint32_t resident,
                                       const uint32_t underWay,
                                       const uint32_t target,
                                       const bool begun)
  {
    if (target == resident || (target > resident) != (underWay > resident))
    {
      return false;
    }

    return !begun || isOnTheWay(resident, underWay, target);
  }

  // When changes to fewer levels, which are never given up, may ask for memory: together, less often the longer none got
  // through. One that has its buffers goes on whatever the others wait for.
  class ShrinkGate {
  public:
    // From the frames retired resources take to go, to about a second
    constexpr ShrinkGate()
      : m_retry(4, 64)
    {}

    constexpr void beginFrame()
    {
      m_due = m_retry.isDue(0);
      m_refusedBytes = std::numeric_limits<uint64_t>::max();
    }

    // Whether to go on with a change to buffers of so many bytes. After one that did not fit, only smaller ones may.
    [[nodiscard]] constexpr bool allows(const bool hasBuffers,
                                        const uint64_t bytes) const
    {
      return hasBuffers || (m_due && bytes < m_refusedBytes);
    }

    constexpr void refuse(const uint64_t bytes)
    {
      // Several in a frame are one failure
      if (m_refusedBytes == std::numeric_limits<uint64_t>::max())
      {
        m_retry.fail(0);
      }

      m_refusedBytes = std::min(m_refusedBytes, bytes);
    }

    // All of a change is on its way, so nothing of it can fail any more
    constexpr void complete()
    {
      m_retry.succeed();
    }

  private:
    MemoryRetry m_retry;
    bool m_due = true;
    // The least of this frame
    uint64_t m_refusedBytes = std::numeric_limits<uint64_t>::max();
  };

  // The acceleration structures whose builds one frame enqueues
  class BuildBudget {
  public:
    constexpr void beginFrame()
    {
      m_triangles = 0;
    }

    // What is larger than a frame's share goes alone
    [[nodiscard]] constexpr bool allows(const uint32_t triangles) const
    {
      return m_triangles == 0 || m_triangles + triangles <= s_maxTriangles;
    }

    constexpr void take(const uint32_t triangles)
    {
      m_triangles += triangles;
    }

    // They take the GPU some milliseconds for each quarter million
    static constexpr uint32_t s_maxTriangles = 250'000;

  private:
    uint32_t m_triangles = 0;
  };

} // namespace vke

#endif //VKE_MODELSTREAMING_H
