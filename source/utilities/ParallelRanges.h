#ifndef VKE_PARALLELRANGES_H
#define VKE_PARALLELRANGES_H

#include "ParallelFor.h"
#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace vke {

  // How [0, count) is cut into pieces of at most grain, which is not 0. Written so that no count makes it wrap.
  namespace ParallelRangesDetail {

    [[nodiscard]] constexpr uint32_t pieceCount(const uint32_t count,
                                                const uint32_t grain)
    {
      return count == 0 ? 0 : 1 + (count - 1) / grain;
    }

    // For a piece that begins below count
    [[nodiscard]] constexpr uint32_t pieceEnd(const uint32_t begin,
                                              const uint32_t count,
                                              const uint32_t grain)
    {
      return begin + std::min(grain, count - begin);
    }

  } // namespace ParallelRangesDetail

  // Calls work(begin, end) over [0, count) in pieces of at most grain and returns once all have run: on the pool's free
  // workers and the caller, or on the caller alone without a pool or for a single piece. Ahead of the pool's other
  // jobs, since a frame waits for it. The pieces must not touch the same data. The first exception of a piece is thrown
  // again here, after the others have run. Throws std::invalid_argument for a grain of 0.
  template <typename F>
  void parallelRanges(JobPool* const pool,
                      const uint32_t count,
                      const uint32_t grain,
                      F&& work)
  {
    if (grain == 0)
    {
      throw std::invalid_argument("parallelRanges: grain must not be 0");
    }

    if (!pool || count <= grain)
    {
      if (count > 0)
      {
        work(uint32_t { 0 }, count);
      }

      return;
    }

    std::mutex failureMutex;
    std::exception_ptr failure;

    const uint32_t pieces = ParallelRangesDetail::pieceCount(count, grain);

    parallelFor(*pool, pieces, std::numeric_limits<int>::max(), [&](const uint32_t piece) {
      try
      {
        const uint32_t begin = piece * grain;

        work(begin, ParallelRangesDetail::pieceEnd(begin, count, grain));
      }
      catch (...)
      {
        const std::lock_guard lock(failureMutex);

        if (!failure)
        {
          failure = std::current_exception();
        }
      }
    });

    if (failure)
    {
      std::rethrow_exception(failure);
    }
  }

} // namespace vke

#endif //VKE_PARALLELRANGES_H
