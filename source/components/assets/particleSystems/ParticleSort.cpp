#include "ParticleSort.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace vke {
  namespace {
    // A NaN distance counts as nearer than any, so the comparison stays a strict weak ordering
    float drawDistance(const ParticleDrawItem& item)
    {
      return std::isnan(item.distance) ? std::numeric_limits<float>::lowest() : item.distance;
    }

    // The steps of the bitonic network for merge size k, from distance first down to 1, over entries [begin, end)
    void compareRange(const std::span<ParticleSortEntry> entries,
                      const uint32_t begin,
                      const uint32_t end,
                      const uint32_t k,
                      const uint32_t first)
    {
      for (uint32_t j = first; j > 0; j /= 2)
      {
        for (uint32_t i = begin; i < end; ++i)
        {
          particleBitonicCompareExchange(entries, i, j, k);
        }
      }
    }
  }

  uint32_t particleSortGroupCount(const uint32_t n)
  {
    return std::max(1u, n / PARTICLE_SORT_BLOCK);
  }

  bool particleSortsAfter(const ParticleSortEntry& a,
                          const ParticleSortEntry& b)
  {
    return a.key != b.key ? a.key > b.key : a.index > b.index;
  }

  void particleBitonicCompareExchange(const std::span<ParticleSortEntry> entries,
                                      const uint32_t i,
                                      const uint32_t j,
                                      const uint32_t k)
  {
    const uint32_t partner = i ^ j;

    if (partner < i)
    {
      return;
    }

    const bool ascending = (i & k) == 0;
    ParticleSortEntry& a = entries[i];
    ParticleSortEntry& b = entries[partner];

    if (ascending ? particleSortsAfter(a, b) : particleSortsAfter(b, a))
    {
      std::swap(a, b);
    }
  }

  void particleSortRunPass(const std::span<ParticleSortEntry> entries,
                           const ParticleSortPass& pass)
  {
    const auto n = static_cast<uint32_t>(entries.size());
    const uint32_t block = std::min(n, PARTICLE_SORT_BLOCK);

    for (uint32_t begin = 0; begin < n; begin += block)
    {
      if (pass.mode == PARTICLE_SORT_MODE_LOCAL)
      {
        for (uint32_t k = 2; k <= block; k *= 2)
        {
          compareRange(entries, begin, begin + block, k, k / 2);
        }
      }
      else if (pass.mode == PARTICLE_SORT_MODE_MERGE)
      {
        compareRange(entries, begin, begin + block, pass.k, block / 2);
      }
    }

    if (pass.mode == PARTICLE_SORT_MODE_GLOBAL)
    {
      for (uint32_t i = 0; i < n; ++i)
      {
        particleBitonicCompareExchange(entries, i, pass.j, pass.k);
      }
    }
  }

  void particleSystemDrawOrder(const std::span<const ParticleDrawItem> items,
                               const std::span<uint32_t> order)
  {
    uint32_t count = 0;

    for (uint32_t i = 0; i < items.size(); ++i)
    {
      if (!items[i].additive)
      {
        order[count++] = i;
      }
    }

    std::sort(order.begin(), order.begin() + count, [items](const uint32_t a, const uint32_t b) {
      const float distanceA = drawDistance(items[a]);
      const float distanceB = drawDistance(items[b]);

      return distanceA != distanceB ? distanceA > distanceB : a < b;
    });

    for (uint32_t i = 0; i < items.size(); ++i)
    {
      if (items[i].additive)
      {
        order[count++] = i;
      }
    }
  }
}
