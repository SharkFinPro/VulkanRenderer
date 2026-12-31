#ifndef VKE_TRACEDCHANGES_H
#define VKE_TRACEDCHANGES_H

#include "utilities/TextureSlots.h"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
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

  // An index changed in its instance, shadow caster and mesh info, or, as a texture that only scrolled, in its mesh info
  // alone. The indices a frame found are kept for a few frames, so that a copy that recent is written from them without
  // looking at the others.
  class TracedChanges {
  public:
    struct Input {
      // Compared only, as the textures are
      const void* object = nullptr;
      TracedState state;
      const void* texture = nullptr;
      const void* specularMap = nullptr;
      // The mesh info differs whatever the rest says, as a scrolling texture's does
      bool scrolls = false;
      // Changed whatever the rest says, as after a model's buffers were replaced
      bool always = false;
    };

    // What the caller knows of its list
    struct Changes {
      uint64_t version = 0;
      // The count of replaced geometry
      uint64_t geometry = 0;
      // Any index may differ; otherwise only the listed ones, which may repeat
      bool whole = true;
      std::span<const uint32_t> changed {};
      std::span<const uint32_t> scrolled {};
    };

    // How many frames' changed indices are kept
    static constexpr uint64_t s_listedFrames = 8;
    // And of each at most this part of all, a quarter
    static constexpr size_t s_listedPart = 4;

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
      // Room for all that list adds, so that it cannot throw once an index has its new state
      m_listed[(m_frame + 1) % s_listedFrames].reserve(count / s_listedPart + 1);

      ++m_frame;

      // The first frame's list is one nobody was given
      if (m_frame == 1 || count != m_entries.size())
      {
        m_listChangedAt.store(m_frame, std::memory_order_relaxed);
        m_texturesStale.store(true, std::memory_order_relaxed);
        m_uncompared = true;
        m_wholeAt = m_frame;
      }

      m_entries.resize(count);
      m_listed[m_frame % s_listedFrames].clear();
    }

    // Whether the objects must be read again: the count, the caller's version of its list, masks and cutoffs, or its
    // count of replaced geometry differs from what the last comparison finished with
    [[nodiscard]] bool needsCompare(const uint64_t version,
                                    const uint64_t geometry) const
    {
      return m_uncompared || version != m_version || hasGeometryMoved(geometry);
    }

    [[nodiscard]] bool hasGeometryMoved(const uint64_t geometry) const { return geometry != m_geometry; }

    // Compares what needsCompare asks for with what inputOf(index) returns: the listed indices when the last comparison
    // finished with the version before and they are few, else all. parallel(count, body) calls body(begin, end) for
    // ranges that together are [0, count), from any threads. A comparison that threw is made again.
    template <typename Parallel, typename F>
    void compare(const Changes& changes,
                 Parallel&& parallel,
                 F&& inputOf)
    {
      if (!needsCompare(changes.version, changes.geometry))
      {
        return;
      }

      if (canCompareListed(changes))
      {
        compareListed(changes, inputOf);
      }
      else
      {
        compareAll(parallel, inputOf);
      }

      m_version = changes.version;
      m_geometry = changes.geometry;
      m_uncompared = false;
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
          // One the comparison found is listed already
          if (entry.meshChangedAt != m_frame)
          {
            list(static_cast<uint32_t>(&entry - m_entries.data()));
          }

          entry.changedAt = m_frame;
          entry.meshChangedAt = m_frame;
          note({ .any = true });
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

    // Calls write(index) for every index whose mesh info a copy last written at writtenAt lacks. Does not look when none
    // does, and only at the indices listed since when the lists go back that far.
    template <typename F>
    void forEachMeshBehind(const uint64_t writtenAt,
                           F&& write) const
    {
      if (m_lastMeshChange.load(std::memory_order_relaxed) <= writtenAt)
      {
        return;
      }

      if (!isListedSince(writtenAt))
      {
        for (uint32_t index = 0; index < m_entries.size(); ++index)
        {
          if (m_entries[index].meshChangedAt > writtenAt)
          {
            write(index);
          }
        }

        return;
      }

      for (uint64_t frame = writtenAt + 1; frame <= m_frame; ++frame)
      {
        for (const uint32_t index : m_listed[frame % s_listedFrames])
        {
          // Only in the list of the last frame that changed it, so that it comes up once
          if (m_entries[index].meshChangedAt == frame)
          {
            write(index);
          }
        }
      }
    }

    // The same for the instances, with parallel as compare takes it: write is called from any threads
    template <typename Parallel, typename F>
    void forEachInstanceBehind(const uint64_t writtenAt,
                               Parallel&& parallel,
                               F&& write) const
    {
      if (!isAnyInstanceBehind(writtenAt))
      {
        return;
      }

      if (m_instancesChangedAt > writtenAt || !isListedSince(writtenAt))
      {
        parallel(static_cast<uint32_t>(m_entries.size()), [&](const uint32_t begin, const uint32_t end) {
          for (uint32_t index = begin; index < end; ++index)
          {
            if (isInstanceBehind(index, writtenAt))
            {
              write(index);
            }
          }
        });

        return;
      }

      for (uint64_t frame = writtenAt + 1; frame <= m_frame; ++frame)
      {
        const std::vector<uint32_t>& listed = m_listed[frame % s_listedFrames];

        parallel(static_cast<uint32_t>(listed.size()), [&](const uint32_t begin, const uint32_t end) {
          for (uint32_t i = begin; i < end; ++i)
          {
            if (m_entries[listed[i]].changedAt == frame)
            {
              write(listed[i]);
            }
          }
        });
      }
    }

    // Of the instance and the caster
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

    // The indices whose caster may differ from what it was at the frame, in no order; good until the next call
    [[nodiscard]] std::span<const uint32_t> collectCastersChangedSince(const uint64_t frame)
    {
      m_changed.clear();

      const bool all = m_castersChangedAt > frame;

      if (!all && m_lastChange.load(std::memory_order_relaxed) <= frame)
      {
        return m_changed;
      }

      if (!all && isListedSince(frame))
      {
        collectListedCasters(frame);

        return m_changed;
      }

      for (uint32_t index = 0; index < m_entries.size(); ++index)
      {
        if (all || isBehind(index, frame))
        {
          m_changed.push_back(index);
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
      // Never before changedAt
      uint64_t meshChangedAt = 0;
    };

    // What the comparison of a range found
    struct Difference {
      bool any = false;
      bool mesh = false;
      bool object = false;
      bool texture = false;
    };

    template <typename Parallel, typename F>
    void compareAll(Parallel&& parallel,
                    F&& inputOf)
    {
      // Nothing is listed yet, so a comparison that throws leaves every copy to look at all
      const uint64_t wholeAt = std::exchange(m_wholeAt, m_frame);

      parallel(static_cast<uint32_t>(m_entries.size()), [&](const uint32_t begin, const uint32_t end) {
        compareRange(begin, end, inputOf);
      });

      m_wholeAt = wholeAt;
      listCompared();
    }

    [[nodiscard]] bool canCompareListed(const Changes& changes) const
    {
      const size_t listed = changes.changed.size() + changes.scrolled.size();

      // More of them than a list takes are compared as all are, which is on several threads
      return !m_uncompared && !changes.whole && changes.version == m_version + 1 &&
             !hasGeometryMoved(changes.geometry) && listed * s_listedPart <= m_entries.size();
    }

    // Lists and notes each index as it goes, so that the ones before a throw are behind for every copy
    template <typename F>
    void compareListed(const Changes& changes,
                       F&& inputOf)
    {
      for (const uint32_t index : changes.changed)
      {
        const bool listed = m_entries[index].meshChangedAt == m_frame;
        Difference difference;
        update(index, inputOf(index), difference);

        if (!listed && m_entries[index].meshChangedAt == m_frame)
        {
          list(index);
        }

        note(difference);
      }

      // A scroll changes the mesh info alone, which nothing is read for
      for (const uint32_t index : changes.scrolled)
      {
        if (m_entries[index].meshChangedAt != m_frame)
        {
          m_entries[index].meshChangedAt = m_frame;
          list(index);
          note({ .mesh = true });
        }
      }
    }

    // Threads may call it at once for ranges that do not overlap
    template <typename F>
    void compareRange(const uint32_t begin,
                      const uint32_t end,
                      F&& inputOf)
    {
      Difference difference;

      for (uint32_t index = begin; index < end; ++index)
      {
        update(index, inputOf(index), difference);
      }

      // Once for the range: every index of a moving scene would otherwise write to the one cache line
      note(difference);
    }

    void update(const uint32_t index,
                const Input& input,
                Difference& difference)
    {
      Entry& entry = m_entries[index];

      const bool otherObject = entry.object != input.object;
      const bool otherTexture = entry.texture != input.texture || entry.specularMap != input.specularMap;

      if (!input.always && !otherObject && !otherTexture && entry.state == input.state)
      {
        if (input.scrolls)
        {
          entry.meshChangedAt = m_frame;
          difference.mesh = true;
        }

        return;
      }

      entry.object = input.object;
      entry.state = input.state;
      entry.texture = input.texture;
      entry.specularMap = input.specularMap;
      entry.changedAt = m_frame;
      entry.meshChangedAt = m_frame;

      difference.any = true;
      difference.object = difference.object || otherObject;
      difference.texture = difference.texture || otherTexture;
    }

    // Serially, after the ranges
    void listCompared()
    {
      if (m_lastMeshChange.load(std::memory_order_relaxed) != m_frame)
      {
        return;
      }

      for (uint32_t index = 0; index < m_entries.size() && m_wholeAt != m_frame; ++index)
      {
        if (m_entries[index].meshChangedAt == m_frame)
        {
          list(index);
        }
      }
    }

    // Above that part of them the frame counts as one that changed all, as walking them all is then no slower
    void list(const uint32_t index)
    {
      std::vector<uint32_t>& listed = m_listed[m_frame % s_listedFrames];

      if (m_wholeAt != m_frame && listed.size() * s_listedPart >= m_entries.size())
      {
        m_wholeAt = m_frame;
      }

      if (m_wholeAt != m_frame)
      {
        listed.push_back(index);
      }
    }

    void note(const Difference& difference)
    {
      if (difference.any)
      {
        m_lastChange.store(m_frame, std::memory_order_relaxed);
      }

      if (difference.any || difference.mesh)
      {
        m_lastMeshChange.store(m_frame, std::memory_order_relaxed);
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

    // Whether every index changed after the frame is in the lists of the frames since
    [[nodiscard]] bool isListedSince(const uint64_t frame) const
    {
      return m_frame - frame <= s_listedFrames && m_wholeAt <= frame;
    }

    void collectListedCasters(const uint64_t since)
    {
      for (uint64_t frame = since + 1; frame <= m_frame; ++frame)
      {
        for (const uint32_t index : m_listed[frame % s_listedFrames])
        {
          if (m_entries[index].changedAt == frame)
          {
            m_changed.push_back(index);
          }
        }
      }
    }

    std::vector<Entry> m_entries;
    // Scratch of collectCastersChangedSince
    std::vector<uint32_t> m_changed;

    // By frame modulo their number, the indices whose mesh info changed in it; capacity is kept
    std::array<std::vector<uint32_t>, s_listedFrames> m_listed;
    // The last frame whose changed indices are not all listed: another count, too many, or a comparison that threw
    uint64_t m_wholeAt = 0;

    std::atomic<uint64_t> m_lastChange { 0 };
    std::atomic<uint64_t> m_lastMeshChange { 0 };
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
