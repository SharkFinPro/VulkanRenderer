#ifndef VKE_MEMORYRECLAIMER_H
#define VKE_MEMORYRECLAIMER_H

#include "MemoryRecovery.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

namespace vke {

  // What the engine does between an allocation the driver refused and giving up: gets retired resources' memory back,
  // asks the owners of memory it could do without, and tries again. Engine independent: checked by the memoryBudget
  // headless test.
  //
  // Belongs to the thread that creates it, the frame thread: retired resources and their owners are not synchronized,
  // so on any other thread retry() does nothing, also while the frame thread is inside it.
  class MemoryReclaimer {
  public:
    // Retires memory its owner can do without, or has it freed, for an allocation of so many bytes. Returns whether it
    // freed any itself; what it retired is found out. Called between frames only, again as long as it finds something and
    // the allocation fails. An allocation that fails inside the call fails for good.
    using Reclaim = std::function<bool(uint64_t bytes)>;

    // Those added first are called first, and the others only when that was not enough. Returns the id to remove it with.
    // Neither may be called from a Reclaim.
    uint64_t add(Reclaim reclaim)
    {
      const uint64_t id = m_nextId++;
      m_reclaims.push_back({ id, std::move(reclaim) });

      return id;
    }

    void remove(const uint64_t id)
    {
      std::erase_if(m_reclaims, [id](const Entry& entry) { return entry.id == id; });
    }

    // Does nothing when recovery is none. attempt() tries the allocation of bytes again and returns whether it succeeded.
    // drain(wait) destroys the retired resources whose frames have finished, having waited for the frames already
    // submitted when wait is true, and returns how many there were. betweenFrames() is false while a frame is
    // recorded, when nothing newly retired could be freed in time. Returns false once nothing is left to free, with
    // attempt() never having succeeded.
    template <typename Attempt, typename Drain, typename BetweenFrames>
    [[nodiscard]] bool retry(const MemoryRecovery recovery,
                             const uint64_t bytes,
                             Attempt attempt,
                             Drain drain,
                             BetweenFrames betweenFrames)
    {
      if (!mayRun(recovery))
      {
        return false;
      }

      const RunningScope scope(m_running);

      // What needs no wait first
      if (drain(false) > 0 && attempt())
      {
        return true;
      }

      // Destroying one resource can leave another for its owner to retire (a model, once its render objects are gone)
      while (true)
      {
        bool freed = drain(true) > 0;

        if (freed && attempt())
        {
          return true;
        }

        if (betweenFrames() && tryReclaims(bytes, attempt, drain, freed))
        {
          return true;
        }

        if (!freed)
        {
          return false;
        }
      }
    }

  private:
    struct Entry {
      uint64_t id = 0;
      Reclaim reclaim;
    };

    class RunningScope {
    public:
      explicit RunningScope(bool& running)
        : m_running(running)
      {
        m_running = true;
      }

      ~RunningScope()
      {
        m_running = false;
      }

      RunningScope(const RunningScope&) = delete;
      RunningScope& operator=(const RunningScope&) = delete;

    private:
      bool& m_running;
    };

    const std::thread::id m_thread = std::this_thread::get_id();
    std::vector<Entry> m_reclaims;
    uint64_t m_nextId = 1;
    bool m_running = false;

    // The thread first: m_running is the frame thread's alone
    [[nodiscard]] bool mayRun(const MemoryRecovery recovery) const
    {
      return recovery != MemoryRecovery::none && std::this_thread::get_id() == m_thread && !m_running;
    }

    // Calls one after the other until attempt() succeeds, and returns whether it did. Sets freed when there is memory
    // that there was not.
    template <typename Attempt, typename Drain>
    [[nodiscard]] bool tryReclaims(const uint64_t bytes,
                                   Attempt& attempt,
                                   Drain& drain,
                                   bool& freed) const
    {
      return std::ranges::any_of(m_reclaims, [&](const Entry& entry) {
        const bool gave = entry.reclaim(bytes);
        const bool found = drain(true) > 0 || gave;

        freed = freed || found;

        return found && attempt();
      });
    }
  };

} // namespace vke

#endif //VKE_MEMORYRECLAIMER_H
