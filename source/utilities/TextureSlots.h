#ifndef VKE_TEXTURESLOTS_H
#define VKE_TEXTURESLOTS_H

#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

namespace vke {

  // The device limits that bound combined image sampler arrays. The per set ones count every set of a pipeline layout.
  struct SamplerLimits {
    uint32_t perStageSamplers = 0;
    uint32_t perStageSampledImages = 0;
    uint32_t perSetSamplers = 0;
    uint32_t perSetSampledImages = 0;
    uint32_t perStageResources = 0xFFFFFFFFu;
  };

  // Upper bound on the ray tracing texture array, however large the device limits are.
  inline constexpr uint32_t s_rayTracingTextureCeiling = 8192;

  // Samplers the other bindings of the ray tracing pipeline use (the volume palettes, the lighting set's default
  // shadow maps) plus headroom.
  inline constexpr uint32_t s_rayTracingSamplerReserve = 512;

  // Slots the ray tracing texture array is allocated with: the smallest of the limits less the reserve, between 1 and
  // the ceiling. The layout, the descriptor pool and the slot table all use this one value. layoutSamplers is what the
  // pipeline layout holds for other stages past the reserve (the shadow maps beyond the default ones), which counts
  // against the per set limits alone. Limits below the reserve can't hold the other bindings either; no ray tracing
  // device reports them, and the clamp only keeps the count valid.
  [[nodiscard]] constexpr uint32_t rayTracingTextureCapacity(const SamplerLimits& limits,
                                                             const uint32_t layoutSamplers = 0)
  {
    const uint32_t perSet = std::min(limits.perSetSamplers, limits.perSetSampledImages);
    const uint32_t smallest = std::min({ limits.perStageSamplers, limits.perStageSampledImages,
                                         perSet - std::min(perSet, layoutSamplers) });
    const uint32_t usable = smallest > s_rayTracingSamplerReserve ? smallest - s_rayTracingSamplerReserve : 0;

    return std::clamp(usable, 1u, s_rayTracingTextureCeiling);
  }

  // Gives each distinct key (a texture) the next slot of a fixed-capacity array, in first-seen order. Once every slot
  // is taken, a new key is given slot 0 instead, so an index never reaches the capacity. Open addressing over
  // buffers sized by reserve(), so assign() and clear() never allocate.
  class TextureSlots {
  public:
    struct Assignment {
      uint32_t slot = 0;
      // The key took a new slot
      bool added = false;
      // The slots were full and the key was given slot 0
      bool overflowed = false;
    };

    // Sets the slot count (at least 1) and drops every assignment.
    void reserve(const uint32_t capacity)
    {
      m_capacity = std::max(capacity, 1u);
      m_buckets.assign(std::bit_ceil(2 * m_capacity), Bucket{});
      m_used.clear();
      m_used.reserve(m_capacity);
      m_overflowCount = 0;
    }

    void clear()
    {
      for (const uint32_t bucket : m_used)
      {
        m_buckets[bucket] = Bucket{};
      }

      m_used.clear();
      m_overflowCount = 0;
    }

    [[nodiscard]] Assignment assign(const void* key)
    {
      const size_t mask = m_buckets.size() - 1;
      size_t bucket = hash(key) & mask;

      while (m_buckets[bucket].slot != s_empty)
      {
        if (m_buckets[bucket].key == key)
        {
          return { .slot = m_buckets[bucket].slot };
        }

        bucket = (bucket + 1) & mask;
      }

      if (m_used.size() >= m_capacity)
      {
        ++m_overflowCount;
        return { .slot = 0, .overflowed = true };
      }

      const auto slot = static_cast<uint32_t>(m_used.size());
      m_buckets[bucket] = { .key = key, .slot = slot };
      m_used.push_back(static_cast<uint32_t>(bucket));

      return { .slot = slot, .added = true };
    }

    // Drops the slots assigned after the first count, the newest first: with linear probing that leaves the chain of
    // every older key whole. The lookups that found the slots full came after all of them.
    void truncate(const uint32_t count)
    {
      if (count >= m_used.size())
      {
        return;
      }

      while (m_used.size() > count)
      {
        m_buckets[m_used.back()] = Bucket{};
        m_used.pop_back();
      }

      m_overflowCount = 0;
    }

    // Slots taken since the last clear
    [[nodiscard]] uint32_t size() const
    {
      return static_cast<uint32_t>(m_used.size());
    }

    [[nodiscard]] uint32_t capacity() const
    {
      return m_capacity;
    }

    // Lookups since the last clear that found the slots full
    [[nodiscard]] uint32_t overflowCount() const
    {
      return m_overflowCount;
    }

  private:
    static constexpr uint32_t s_empty = 0xFFFFFFFFu;

    struct Bucket {
      const void* key = nullptr;
      uint32_t slot = s_empty;
    };

    std::vector<Bucket> m_buckets;
    // The bucket of each slot, so clear() resets only what was used
    std::vector<uint32_t> m_used;
    uint32_t m_capacity = 0;
    uint32_t m_overflowCount = 0;

    [[nodiscard]] static size_t hash(const void* key)
    {
      const uint64_t mixed = (reinterpret_cast<uintptr_t>(key) >> 4) * 0x9E3779B97F4A7C15ull;

      return static_cast<size_t>(mixed >> 32);
    }
  };

} // namespace vke

#endif //VKE_TEXTURESLOTS_H
