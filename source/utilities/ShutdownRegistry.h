#ifndef VKE_SHUTDOWNREGISTRY_H
#define VKE_SHUTDOWNREGISTRY_H

#include <cstdint>
#include <iterator>
#include <map>
#include <mutex>

namespace vke {

  // The set of live objects that must be shut down before what they depend on goes, newest first: an object created
  // later may be built from an earlier one, so it goes first. Engine-independent so the ordering rules are unit tested
  // without a GPU. The lock covers add and remove from any thread; shutdown itself runs on the frame thread only, and
  // nothing makes it safe against a concurrent shutdown from another thread.
  template <typename Object>
  class ShutdownRegistry {
  public:
    // Returns the id to unregister with.
    uint64_t add(Object* object)
    {
      const std::lock_guard lock(m_mutex);

      const uint64_t id = m_nextId++;
      m_objects.emplace(id, object);

      return id;
    }

    // Does nothing, and returns false, for an id that is not registered.
    bool remove(const uint64_t id)
    {
      const std::lock_guard lock(m_mutex);

      return m_objects.erase(id) > 0;
    }

    [[nodiscard]] bool empty() const
    {
      const std::lock_guard lock(m_mutex);

      return m_objects.empty();
    }

    // Calls shutdown(object) on the newest registered object until none is left. The lock is not held during the
    // call, so shutting an object down may unregister it, unregister others (they are not called afterwards) and
    // destroy them. An object still registered after its call is removed, so a shutdown that forgets to unregister
    // cannot end the loop never.
    template <typename Shutdown>
    void shutdownNewestFirst(Shutdown&& shutdown)
    {
      for (;;)
      {
        Object* object = nullptr;
        uint64_t id = 0;

        {
          const std::lock_guard lock(m_mutex);

          if (m_objects.empty())
          {
            return;
          }

          const auto newest = std::prev(m_objects.end());
          id = newest->first;
          object = newest->second;
        }

        shutdown(*object);

        remove(id);
      }
    }

  private:
    mutable std::mutex m_mutex;
    std::map<uint64_t, Object*> m_objects;
    uint64_t m_nextId = 1;
  };

} // namespace vke

#endif //VKE_SHUTDOWNREGISTRY_H
