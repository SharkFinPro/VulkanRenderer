#ifndef VKE_SCENEMEMBERSHIP_H
#define VKE_SCENEMEMBERSHIP_H

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace vke {

  // What admit decided: isEntry when the submission is the object's scene entry, entry the object's place among the
  // frame's scene entries (the order of their first admission), or s_noEntry for a view-only submission, and again when
  // the object was submitted before, view-only or not.
  struct SceneAdmission {
    bool isEntry;
    uint32_t entry;
    bool again;
  };

  // Decides, per submission, whether an object enters the scene: the shadow maps and the ray traced TLAS. A view-only
  // submission never does; a scene submission does the first time its object is seen in the frame, however many
  // pipelines it is submitted with. The first scene submission therefore decides the object's place in those lists, and
  // later ones only add their own draws. Every submission is noted, so that a repeated object is known. The object is
  // the identity of the pointer, so nothing is read through it.
  //
  // An open addressing set of pointers that is reused: clear() keeps the table, which grows only when a frame holds
  // more distinct objects than any before it, so a steady frame allocates nothing.
  class SceneMembership {
  public:
    static constexpr uint32_t s_noEntry = ~0u;

    [[nodiscard]] SceneAdmission admit(const void* object,
                                       const bool viewOnly)
    {
      assert(object);

      if ((m_count + 1) * 2 > m_table.size())
      {
        grow();
      }

      const size_t mask = m_table.size() - 1;

      for (size_t i = hash(object) & mask;; i = (i + 1) & mask)
      {
        if (m_table[i].object == object)
        {
          return enter(m_table[i], viewOnly, true);
        }

        if (!m_table[i].object)
        {
          m_table[i] = Slot{ object, s_noEntry };
          ++m_count;

          return enter(m_table[i], viewOnly, false);
        }
      }
    }

    // The object's place among the scene entries, s_noEntry when it has view-only submissions alone, or nullopt when it
    // was not admitted
    [[nodiscard]] std::optional<uint32_t> find(const void* object) const
    {
      if (m_count == 0)
      {
        return std::nullopt;
      }

      const size_t mask = m_table.size() - 1;

      for (size_t i = hash(object) & mask; m_table[i].object; i = (i + 1) & mask)
      {
        if (m_table[i].object == object)
        {
          return m_table[i].entry;
        }
      }

      return std::nullopt;
    }

    void clear()
    {
      if (m_count != 0)
      {
        std::ranges::fill(m_table, Slot{});
        m_count = 0;
        m_entries = 0;
      }
    }

  private:
    struct Slot {
      const void* object = nullptr;
      // s_noEntry while the object has only view-only submissions
      uint32_t entry = 0;
    };

    [[nodiscard]] SceneAdmission enter(Slot& slot,
                                       const bool viewOnly,
                                       const bool again)
    {
      if (viewOnly)
      {
        return { false, s_noEntry, again };
      }

      const bool isEntry = slot.entry == s_noEntry;

      if (isEntry)
      {
        slot.entry = m_entries++;
      }

      return { isEntry, slot.entry, again };
    }

    [[nodiscard]] static size_t hash(const void* object)
    {
      constexpr uint64_t golden = 0x9E3779B97F4A7C15ull;
      return static_cast<size_t>((static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object)) * golden) >> 32);
    }

    void grow()
    {
      std::vector<Slot> old(std::max<size_t>(m_table.size() * 2, 16));
      old.swap(m_table);

      const size_t mask = m_table.size() - 1;

      for (const Slot& slot : old)
      {
        if (slot.object)
        {
          size_t i = hash(slot.object) & mask;

          while (m_table[i].object)
          {
            i = (i + 1) & mask;
          }

          m_table[i] = slot;
        }
      }
    }

    std::vector<Slot> m_table;
    size_t m_count = 0;
    uint32_t m_entries = 0;
  };

} // namespace vke

#endif //VKE_SCENEMEMBERSHIP_H
