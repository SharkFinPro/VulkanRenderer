#ifndef VKE_MEMORYRETRY_H
#define VKE_MEMORYRETRY_H

#include <algorithm>
#include <cstdint>

namespace vke {

  // When work that went without memory should ask for it again: after a wait that doubles with each failure in a row,
  // and not before there is room for it, so what never fits is not tried over and over. Engine independent: checked by
  // the memoryBudget headless test.
  class MemoryRetry {
  public:
    constexpr MemoryRetry(const uint32_t firstWaitFrames,
                          const uint32_t longestWaitFrames)
      : m_firstWaitFrames(firstWaitFrames),
        m_longestWaitFrames(longestWaitFrames)
    {}

    // There was no memory for this many bytes; 0 when that is not known, which leaves only the wait
    constexpr void fail(const uint64_t bytes)
    {
      m_waitFrames = m_failed ? std::min(m_waitFrames * 2, m_longestWaitFrames) : m_firstWaitFrames;
      m_framesLeft = m_waitFrames;
      m_failedBytes = bytes;
      m_failed = true;
    }

    // There was memory, so the next failure is a first one
    constexpr void succeed()
    {
      m_failed = false;
      m_framesLeft = 0;
    }

    // Once per frame: whether to ask for memory in this one, given what is left of the budget. A quarter more than what
    // failed must be free, since other work shares it.
    [[nodiscard]] constexpr bool isDue(const uint64_t roomBytes)
    {
      if (m_framesLeft > 0)
      {
        --m_framesLeft;

        return false;
      }

      return !m_failed || roomBytes >= m_failedBytes + m_failedBytes / 4;
    }

    // Whether the last attempt failed
    [[nodiscard]] constexpr bool hasFailed() const
    {
      return m_failed;
    }

  private:
    uint32_t m_firstWaitFrames;
    uint32_t m_longestWaitFrames;
    uint32_t m_waitFrames = 0;
    uint32_t m_framesLeft = 0;
    uint64_t m_failedBytes = 0;
    bool m_failed = false;
  };

} // namespace vke

#endif //VKE_MEMORYRETRY_H
