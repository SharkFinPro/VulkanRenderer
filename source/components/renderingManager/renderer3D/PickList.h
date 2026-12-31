#ifndef VKE_PICKLIST_H
#define VKE_PICKLIST_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <vector>

// The picking ids of a frame's pickable submissions and the flags the application passed with them. No Vulkan, so it
// can be checked headless.

namespace vke {

  class PickList {
  public:
    // The slot of a submission that has no object table slot of a render object (a volume surface)
    static constexpr uint32_t s_noSlot = ~0u;

    // Returns the submission's picking id, 1-based in the order of the calls. A non-null flag is set to false, and
    // flag() finds it by target, the object or surface submitted.
    uint32_t add(const uint32_t slot,
                 bool* flag,
                 const void* target)
    {
      m_slots.push_back(slot);

      if (flag)
      {
        *flag = false;
        m_flags.push_back({ flag, target });
      }

      return static_cast<uint32_t>(m_slots.size());
    }

    // The same as count calls of add without a flag, for consecutive slots. Returns the first one's id.
    uint32_t addSequence(const uint32_t firstSlot,
                         const size_t count)
    {
      const size_t size = m_slots.size();

      m_slots.resize(size + count);
      std::iota(m_slots.begin() + static_cast<std::ptrdiff_t>(size), m_slots.end(), firstSlot);

      return static_cast<uint32_t>(size + 1);
    }

    // Sets the flag of every submission of target
    void flag(const void* target) const
    {
      for (const Flag& entry : m_flags)
      {
        if (entry.target == target)
        {
          *entry.flag = true;
        }
      }
    }

    // Makes room, so that this many further calls of add allocate nothing
    void reserve(const size_t additional)
    {
      reserveFor(m_slots, additional);
      reserveFor(m_flags, additional);
    }

    // By picking id - 1
    [[nodiscard]] std::span<const uint32_t> getSlots() const { return m_slots; }

    [[nodiscard]] size_t size() const { return m_slots.size(); }

    [[nodiscard]] bool empty() const { return m_slots.empty(); }

    // Keeps the storage. The flags belong to the application, which may free them once it stops submitting.
    void clear()
    {
      m_slots.clear();
      m_flags.clear();
    }

  private:
    struct Flag {
      bool* flag;
      const void* target;
    };

    template <typename T>
    static void reserveFor(std::vector<T>& values,
                           const size_t additional)
    {
      if (values.size() + additional > values.capacity())
      {
        values.reserve(std::max(values.size() + additional, values.capacity() * 2));
      }
    }

    std::vector<uint32_t> m_slots;
    std::vector<Flag> m_flags;
  };

} // namespace vke

#endif //VKE_PICKLIST_H
