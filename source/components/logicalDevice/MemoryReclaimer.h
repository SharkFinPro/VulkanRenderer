#ifndef VKE_MEMORYRECLAIMER_H
#define VKE_MEMORYRECLAIMER_H

#include "MemoryRecovery.h"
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
    // Retires memory its owner can do without. Called between frames only. An allocation that fails inside the call
    // fails for good.
    using Reclaim = std::function<void()>;

    // Returns the id to remove it with. Neither may be called from a Reclaim.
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

    // Does nothing when recovery is none. attempt() tries the allocation again and returns whether it succeeded.
    // drain(wait) destroys the retired resources whose frames have finished, having waited for the frames already
    // submitted when wait is true, and returns how many there were. betweenFrames() is false while a frame is
    // recorded, when nothing newly retired could be freed in time. Returns false once nothing is left to destroy,
    // with attempt() never having succeeded.
    template <typename Attempt, typename Drain, typename BetweenFrames>
    [[nodiscard]] bool retry(const MemoryRecovery recovery,
                             Attempt&& attempt,
                             Drain&& drain,
                             BetweenFrames&& betweenFrames)
    {
      // The thread first: m_running is the frame thread's alone
      if (recovery == MemoryRecovery::none || std::this_thread::get_id() != m_thread || m_running)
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
        if (betweenFrames())
        {
          runReclaims();
        }

        if (drain(true) == 0)
        {
          return false;
        }

        if (attempt())
        {
          return true;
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

    void runReclaims() const
    {
      for (const Entry& entry : m_reclaims)
      {
        entry.reclaim();
      }
    }
  };

} // namespace vke

#endif //VKE_MEMORYRECLAIMER_H
