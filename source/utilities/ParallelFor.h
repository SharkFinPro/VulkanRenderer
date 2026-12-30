#ifndef VKE_PARALLELFOR_H
#define VKE_PARALLELFOR_H

#include "JobPool.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

namespace vke {

  namespace ParallelForDetail {

    // Shared with the helper jobs, of which some may start after the call has returned and then find nothing left
    struct Progress {
      std::atomic<uint32_t> next { 0 };
      std::mutex mutex;
      std::condition_variable finished;
      uint32_t done = 0;
    };

    // work is only touched for an index below count, and the caller waits for all of those
    template <typename F>
    void takeAll(Progress& progress,
                 const uint32_t count,
                 F* work)
    {
      uint32_t taken = 0;

      for (uint32_t i = progress.next++; i < count; i = progress.next++)
      {
        (*work)(i);
        ++taken;
      }

      if (taken > 0)
      {
        const std::lock_guard lock(progress.mutex);
        progress.done += taken;
        progress.finished.notify_one();
      }
    }

  } // namespace ParallelForDetail

  // Calls work(i) for each i below count and returns once all of them have run. The calling thread takes part, and does
  // alone whatever no worker of the pool is free for, so a busy pool never holds it up. work must not throw. Allocates,
  // so it is not for per-frame paths.
  template <typename F>
  void parallelFor(JobPool& pool,
                   const uint32_t count,
                   const int priority,
                   F&& work)
  {
    auto* const call = std::addressof(work);
    const auto progress = std::make_shared<ParallelForDetail::Progress>();
    const uint32_t helpers = std::min(pool.workerCount(), std::max(count, 1u) - 1);

    for (uint32_t i = 0; i < helpers; ++i)
    {
      pool.submit(Job([progress, count, call] { ParallelForDetail::takeAll(*progress, count, call); }), priority);
    }

    ParallelForDetail::takeAll(*progress, count, call);

    std::unique_lock lock(progress->mutex);
    progress->finished.wait(lock, [&progress, count] { return progress->done == count; });
  }

} // namespace vke

#endif //VKE_PARALLELFOR_H
