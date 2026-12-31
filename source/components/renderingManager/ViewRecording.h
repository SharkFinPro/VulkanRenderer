#ifndef VKE_VIEWRECORDING_H
#define VKE_VIEWRECORDING_H

#include "utilities/JobPool.h"
#include "utilities/ParallelRanges.h"
#include <cstddef>
#include <cstdint>

// Whether and how a frame's views are recorded on several threads, with no Vulkan so a headless check can run it
// (tests/viewRecording).

namespace vke {

  // The draws in the frame's views together from which recording them apart is faster: below about 200, waking the
  // workers costs what it saves (manyObjects --views 4 --unique-models N)
  inline constexpr size_t s_parallelViewDraws = 512;

  // viewDraws: the draws of all the frame's views together
  [[nodiscard]] constexpr bool recordsViewsApart(const size_t viewCount,
                                                 const size_t viewDraws)
  {
    return viewCount > 1 && viewDraws >= s_parallelViewDraws;
  }

  // Calls record(i) once for each view, on the pool's free workers and the caller, then execute(i) for each in order on
  // the caller. record must touch only what is the view's own. What a record throws is thrown here, before any execute.
  template <typename Record, typename Execute>
  void recordViewsApart(JobPool& pool,
                        const uint32_t viewCount,
                        Record&& record,
                        Execute&& execute)
  {
    parallelRanges(&pool, viewCount, 1, [&record](const uint32_t begin, const uint32_t end) {
      for (uint32_t view = begin; view < end; ++view)
      {
        record(view);
      }
    });

    for (uint32_t view = 0; view < viewCount; ++view)
    {
      execute(view);
    }
  }

} // namespace vke

#endif //VKE_VIEWRECORDING_H
