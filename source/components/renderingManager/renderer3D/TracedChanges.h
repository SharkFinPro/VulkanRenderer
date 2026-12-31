#ifndef VKE_TRACEDCHANGES_H
#define VKE_TRACEDCHANGES_H

#include "utilities/TextureSlots.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Which traced objects the ray tracer has to write again, and since when, by their index in the traced list. No Vulkan,
// and no object is read through, so it can be checked headless.

namespace vke {

  // What the per object data of a traced index is computed from, besides the textures. An input of that data that no
  // setter of the object raises its revision for belongs here, or in Input::always.
  struct TracedState {
    uint64_t revision = 0; // RenderObject::getRevision
    uint32_t instanceMask = 0;
    float alphaCutoff = 0.0f;

    bool operator==(const TracedState&) const = default;
  };

  class TracedChanges {
  public:
    struct Input {
      // Compared only, as the textures are
      const void* object = nullptr;
      TracedState state;
      const void* texture = nullptr;
      const void* specularMap = nullptr;
      // Changed whatever the rest says, as a scrolling texture is
      bool always = false;
    };

    // In the array the textures of all indices share
    struct Slots {
      uint32_t texture = 0;
      uint32_t specularMap = 0;

      bool operator==(const Slots&) const = default;
    };

    // Starts a frame of count traced objects. Frames count from 1, so 0 is the watermark of what was never written. An
    // index past the end is forgotten, so it has changed when it returns.
    void beginFrame(const size_t count)
    {
      ++m_frame;

      // The first frame's list is one nobody was given
      if (m_frame == 1 || count != m_entries.size())
      {
        m_listChangedAt.store(m_frame, std::memory_order_relaxed);
        m_texturesStale.store(true, std::memory_order_relaxed);
        m_uncompared = true;
      }

      m_entries.resize(count);
    }

    // Whether the objects must be read again: the count, the caller's version of its list, masks and cutoffs, or its
    // count of replaced geometry differs from what the last comparison finished with
    [[nodiscard]] bool needsCompare(const uint64_t version,
                                    const uint64_t geometry) const
    {
      return m_uncompared || version != m_version || hasGeometryMoved(geometry);
    }

    [[nodiscard]] bool hasGeometryMoved(const uint64_t geometry) const { return geometry != m_geometry; }

    // After every index was compared; a comparison that threw is made again
    void finishCompare(const uint64_t version,
                       const uint64_t geometry)
    {
      m_version = version;
      m_geometry = geometry;
      m_uncompared = false;
    }

    // Compares [begin, end) with what inputOf(index) returns. Threads may call it at once for ranges that do not overlap.
    template <typename F>
    void compare(const uint32_t begin,
                 const uint32_t end,
                 F&& inputOf)
    {
      Difference difference;

      for (uint32_t index = begin; index < end; ++index)
      {
        update(m_entries[index], inputOf(index), difference);
      }

      // Once for the range: every index of a moving scene would otherwise write to the one cache line
      note(difference);
    }

    // Gives the textures their slots, in first-seen order over the list (texture, then specular map), and leaves them in
    // textures by slot. Only a list with other textures is assigned again; an index whose slots thereby differ counts as
    // changed. Otherwise the slots stay, less those given since to what is not an object's. True when some texture found
    // the slots full.
    [[nodiscard]] bool assignTextureSlots(TextureSlots& slots,
                                          std::vector<const void*>& textures)
    {
      if (!m_texturesStale.load(std::memory_order_relaxed))
      {
        slots.truncate(static_cast<uint32_t>(textures.size()));

        return false;
      }

      slots.clear();
      textures.clear();

      bool overflowed = false;

      const auto take = [&slots, &textures, &overflowed](const void* texture) {
        const TextureSlots::Assignment assignment = slots.assign(texture);

        if (assignment.added)
        {
          textures.push_back(texture);
        }

        overflowed = overflowed || assignment.overflowed;

        return assignment.slot;
      };

      for (Entry& entry : m_entries)
      {
        const Slots assigned { take(entry.texture), take(entry.specularMap) };

        if (assigned != entry.slots)
        {
          entry.slots = assigned;
          entry.changedAt = m_frame;
          m_lastChange.store(m_frame, std::memory_order_relaxed);
        }
      }

      m_texturesStale.store(false, std::memory_order_relaxed);

      return overflowed;
    }

    [[nodiscard]] Slots getTextureSlots(const uint32_t index) const { return m_entries[index].slots; }

    // Every static shadow caster differs, though no index does: the light classes' bits are others
    void changeCasters() { m_castersChangedAt = m_frame; }

    // Every TLAS instance differs, though no index does: the light classes' bits, or which casters are merged
    void changeInstances() { m_instancesChangedAt = m_frame; }

    // Calls write(index) for every index whose data a copy last written at writtenAt lacks. Does not look when none does.
    template <typename F>
    void forEachBehind(const uint64_t writtenAt,
                       F&& write) const
    {
      if (m_lastChange.load(std::memory_order_relaxed) <= writtenAt)
      {
        return;
      }

      for (uint32_t index = 0; index < m_entries.size(); ++index)
      {
        if (isBehind(index, writtenAt))
        {
          write(index);
        }
      }
    }

    [[nodiscard]] bool isBehind(const uint32_t index,
                                const uint64_t writtenAt) const
    {
      return m_entries[index].changedAt > writtenAt;
    }

    [[nodiscard]] bool isInstanceBehind(const uint32_t index,
                                        const uint64_t writtenAt) const
    {
      return m_instancesChangedAt > writtenAt || isBehind(index, writtenAt);
    }

    [[nodiscard]] bool isAnyInstanceBehind(const uint64_t writtenAt) const
    {
      return m_instancesChangedAt > writtenAt || m_lastChange.load(std::memory_order_relaxed) > writtenAt;
    }

    // Whether the count, or the object at some index, changed after the frame
    [[nodiscard]] bool isListChangedSince(const uint64_t frame) const
    {
      return m_listChangedAt.load(std::memory_order_relaxed) > frame;
    }

    // The indices whose caster may differ from what it was at the frame; good until the next call
    [[nodiscard]] std::span<const uint32_t> collectCastersChangedSince(const uint64_t frame)
    {
      m_changed.clear();

      const bool all = m_castersChangedAt > frame;

      if (all || m_lastChange.load(std::memory_order_relaxed) > frame)
      {
        for (uint32_t index = 0; index < m_entries.size(); ++index)
        {
          if (all || isBehind(index, frame))
          {
            m_changed.push_back(index);
          }
        }
      }

      return m_changed;
    }

    [[nodiscard]] uint64_t getFrame() const { return m_frame; }

  private:
    struct Entry {
      const void* object = nullptr;
      TracedState state;
      const void* texture = nullptr;
      const void* specularMap = nullptr;
      Slots slots;
      uint64_t changedAt = 0;
    };

    // What the comparison of a range found
    struct Difference {
      bool any = false;
      bool object = false;
      bool texture = false;
    };

    void update(Entry& entry,
                const Input& input,
                Difference& difference) const
    {
      const bool otherObject = entry.object != input.object;
      const bool otherTexture = entry.texture != input.texture || entry.specularMap != input.specularMap;

      if (!input.always && !otherObject && !otherTexture && entry.state == input.state)
      {
        return;
      }

      entry.object = input.object;
      entry.state = input.state;
      entry.texture = input.texture;
      entry.specularMap = input.specularMap;
      entry.changedAt = m_frame;

      difference.any = true;
      difference.object = difference.object || otherObject;
      difference.texture = difference.texture || otherTexture;
    }

    void note(const Difference& difference)
    {
      if (difference.any)
      {
        m_lastChange.store(m_frame, std::memory_order_relaxed);
      }

      if (difference.object)
      {
        m_listChangedAt.store(m_frame, std::memory_order_relaxed);
      }

      if (difference.texture)
      {
        m_texturesStale.store(true, std::memory_order_relaxed);
      }
    }

    std::vector<Entry> m_entries;
    // Scratch of collectCastersChangedSince
    std::vector<uint32_t> m_changed;

    std::atomic<uint64_t> m_lastChange { 0 };
    std::atomic<uint64_t> m_listChangedAt { 0 };
    std::atomic<bool> m_texturesStale { false };
    uint64_t m_castersChangedAt = 0;
    uint64_t m_instancesChangedAt = 0;
    uint64_t m_frame = 0;

    // What the last finished comparison was given
    uint64_t m_version = 0;
    uint64_t m_geometry = 0;
    bool m_uncompared = true;
  };

} // namespace vke

#endif //VKE_TRACEDCHANGES_H
