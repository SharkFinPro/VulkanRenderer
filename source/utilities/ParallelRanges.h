#ifndef VKE_PARALLELRANGES_H
#define VKE_PARALLELRANGES_H

#include "ParallelFor.h"
#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <mutex>

namespace vke {

  // Calls work(begin, end) over [0, count) in pieces of at most grain and returns once all have run: on the pool's free
  // workers and the caller, or on the caller alone without a pool or for a single piece. Ahead of the pool's other
  // jobs, since a frame waits for it. The pieces must not touch the same data. The first exception of a piece is thrown
  // again here, after the others have run.
  template <typename F>
  void parallelRanges(JobPool* const pool,
                      const uint32_t count,
                      const uint32_t grain,
                      F&& work)
  {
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

    parallelFor(*pool, (count + grain - 1) / grain, std::numeric_limits<int>::max(), [&](const uint32_t piece) {
      try
      {
        const uint32_t begin = piece * grain;

        work(begin, std::min(count, begin + grain));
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
