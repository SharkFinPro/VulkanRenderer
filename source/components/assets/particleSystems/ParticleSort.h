#ifndef VKE_PARTICLESORT_H
#define VKE_PARTICLESORT_H

#include "ParticleParams.h"

#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

// Engine-independent: the bitonic sort of an alpha system's live particles per view, and the order a view draws its
// systems in, so a headless check can compile this. The shader is shaders/particles/ParticleSort.comp.
namespace vke {

  // The sort shader's push constant block
  struct ParticleSortPush {
    glm::vec4 depthRow; // the view matrix's third row: the view-space depth of a world position is dot(row, (p, 1))
    uint32_t mode;
    uint32_t k;         // the size of the bitonic sequences being merged (global and merge modes)
    uint32_t j;         // the distance between the entries compared (global mode)
    uint32_t n;         // the entries sorted, a power of two (particleSortCount)
  };

  static_assert(sizeof(ParticleSortPush) == 32);
  static_assert(offsetof(ParticleSortPush, mode) == 16);

  struct ParticleSortEntry {
    uint32_t key;
    uint32_t index; // the particle's slot
  };

  struct ParticleSortPass {
    uint32_t mode;
    uint32_t k;
    uint32_t j;
  };

  // The dispatches after the keys are built, in order, for n entries (a power of two): a local sort of every block,
  // then for each merge size k above the block size the global steps (j from k / 2 down to the block size) and one
  // local merge of the rest. Nothing for fewer than two entries. A callback takes a ParticleSortPass.
  template<typename Callback>
  void particleSortPasses(const uint32_t n,
                          Callback&& callback)
  {
    if (n < 2)
    {
      return;
    }

    callback(ParticleSortPass { PARTICLE_SORT_MODE_LOCAL, 0, 0 });

    for (uint32_t k = 2 * PARTICLE_SORT_BLOCK; k <= n; k *= 2)
    {
      for (uint32_t j = k / 2; j >= PARTICLE_SORT_BLOCK; j /= 2)
      {
        callback(ParticleSortPass { PARTICLE_SORT_MODE_GLOBAL, k, j });
      }

      callback(ParticleSortPass { PARTICLE_SORT_MODE_MERGE, k, 0 });
    }
  }

  // The workgroups of 256 threads every sort dispatch of n entries runs: two entries (or one pair) a thread, and a
  // block of PARTICLE_SORT_BLOCK entries a group, at least one
  [[nodiscard]] uint32_t particleSortGroupCount(uint32_t n);

  // Whether a sorts after b: by key, and equal keys by slot, so particles at one depth keep one order every frame.
  // Mirrors the shader's sortsAfter.
  [[nodiscard]] bool particleSortsAfter(const ParticleSortEntry& a,
                                        const ParticleSortEntry& b);

  // Orders the pair i and i ^ j of entries, the lower index being the first of the pair: ascending when (i & k) == 0,
  // descending otherwise, by particleSortsAfter. Nothing when i ^ j is below i. Mirrors the shader's compare-exchange.
  void particleBitonicCompareExchange(std::span<ParticleSortEntry> entries,
                                      uint32_t i,
                                      uint32_t j,
                                      uint32_t k);

  // The CPU run of one pass over entries, which hold a power of two. Sorting them ascending by key and slot takes the
  // build step's entries through every pass of particleSortPasses.
  void particleSortRunPass(std::span<ParticleSortEntry> entries,
                           const ParticleSortPass& pass);

  // What the draw order needs to know of a system
  struct ParticleDrawItem {
    bool additive;
    float distance; // from the view to the system's center
  };

  // Fills order with the indices of items in drawing order: the alpha blended ones farthest first (equal distances, and
  // a NaN one as the nearest, keep their input order), then the additive ones in input order. order holds at least as
  // many as items.
  void particleSystemDrawOrder(std::span<const ParticleDrawItem> items,
                               std::span<uint32_t> order);
}

#endif
