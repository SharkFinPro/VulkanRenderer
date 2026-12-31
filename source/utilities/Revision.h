#ifndef VKE_REVISION_H
#define VKE_REVISION_H

#include <atomic>
#include <cstdint>

namespace vke {

  // Names a state of an object. No two states of any objects share a value, so the value alone says that it is the same
  // object, unchanged, even where a new one took a freed one's address. 0 is no state's.
  class Revision {
  public:
    [[nodiscard]] uint64_t get() const { return m_value; }

    // Sets the field, a new state, unless it already holds the value. Compared exactly, on purpose: whatever differs at
    // all is computed again, and a NaN always counts as a change.
    template <typename T>
    bool assign(T& field,
                const T& value)
    {
      if (field == value)
      {
        return false;
      }

      field = value;
      m_value = next();

      return true;
    }

    // A new state whatever changed, for what keeps no one field to compare
    void advance() noexcept { m_value = next(); }

  private:
    [[nodiscard]] static uint64_t next()
    {
      static std::atomic<uint64_t> last { 0 };

      return last.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    uint64_t m_value = next();
  };

} // namespace vke

#endif //VKE_REVISION_H
