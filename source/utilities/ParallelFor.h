#ifndef VKE_PARALLELFOR_H
#define VKE_PARALLELFOR_H

#include "JobPool.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

namespace vke {

  namespace ParallelForDetail {

    // How long a helper keeps its worker before it lets jobs of a higher priority go first
    inline constexpr std::chrono::milliseconds s_helperTurn { 2 };

    // Shared with the helper jobs, of which some may start after the call has returned and then find nothing left
    struct Progress {
      std::atomic<uint32_t> next { 0 };
      std::mutex mutex;
      std::condition_variable finished;
      uint32_t done = 0;
    };

    // Until none are left or, looked at after each, isOver() holds. work is only touched for an index below count, and
    // the caller waits for all of those.
    template <typename F, typename IsOver>
    void take(Progress& progress,
              const uint32_t count,
              F* work,
              const IsOver& isOver)
    {
      uint32_t taken = 0;

      for (bool over = false; !over;)
      {
        const uint32_t i = progress.next++;
        const bool exists = i < count;

        if (exists)
        {
          (*work)(i);
          ++taken;
        }

        over = !exists || isOver();
      }

      if (taken > 0)
      {
        const std::lock_guard lock(progress.mutex);
        progress.done += taken;
        progress.finished.notify_one();
      }
    }

    // Has a worker take part, for a turn at a time. Returns whether it could be asked to: without the memory for it, or
    // another failure to queue it, the work is left to the threads that already take part.
    template <typename F>
    bool submitHelper(JobPool& pool,
                      std::shared_ptr<Progress> progress,
                      const uint32_t count,
                      const int priority,
                      F* work) noexcept
    {
      try
      {
        // A job only runs while its pool is there
        pool.submit(Job([&pool, progress = std::move(progress), count, priority, work]() mutable {
          const auto end = std::chrono::steady_clock::now() + s_helperTurn;

          take(*progress, count, work, [end] { return std::chrono::steady_clock::now() >= end; });

          if (progress->next < count)
          {
            submitHelper(pool, std::move(progress), count, priority, work);
          }
        }), priority);

        return true;
      }
      catch (...)
      {
        return false;
      }
    }

  } // namespace ParallelForDetail

  // Calls work(i) for each i below count and returns once all of them have run. The calling thread takes part, and does
  // alone whatever no worker of the pool is free for, so a busy pool never holds it up. Nor does it hold up jobs of a
  // higher priority: each worker looks for them again every few milliseconds, or after a longer call of work. work must
  // not throw. Every call allocates (shared state and a job per helper), so it is not for per-draw paths, nor for
  // per-frame ones with little work. Throws only when the shared state cannot be allocated, before any work has run; a
  // helper that cannot be submitted is done without.
  template <typename F>
  void parallelFor(JobPool& pool,
                   const uint32_t count,
                   const int priority,
                   F&& work)
  {
    auto* const call = std::addressof(work);
    const auto progress = std::make_shared<ParallelForDetail::Progress>();
    const uint32_t helpers = std::min(pool.workerCount(), std::max(count, 1u) - 1);

    // Nothing may leave this function from here on before the wait below, as helpers hold a pointer to work
    bool submitted = true;

    for (uint32_t i = 0; i < helpers && submitted; ++i)
    {
      submitted = ParallelForDetail::submitHelper(pool, progress, count, priority, call);
    }

    ParallelForDetail::take(*progress, count, call, [] { return false; });

    std::unique_lock lock(progress->mutex);
    progress->finished.wait(lock, [&progress, count] { return progress->done == count; });
  }

} // namespace vke

#endif //VKE_PARALLELFOR_H
