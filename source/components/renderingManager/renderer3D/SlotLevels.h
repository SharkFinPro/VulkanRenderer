#ifndef VKE_SLOTLEVELS_H
#define VKE_SLOTLEVELS_H

#include "ObjectFlags.h"
#include "components/renderingManager/ViewMask.h"
#include "utilities/Bounds.h"
#include "utilities/GeometryDemand.h"
#include "utilities/LodSelection.h"
#include "utilities/ParallelRanges.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>

// The choice of the level of detail of the object table's slots, on workers: LodSelection.h per slot, in an order that
// gives an object behind several slots one level. No Vulkan: checked by the lodSelection headless test.

namespace vke {

  // The frame as the choice sees it, besides its cameras
  struct LevelViews {
    std::span<const LodCamera> cameras;
    std::span<const ViewMask> masks; // By camera
    uint64_t frame = 0;
  };

  // Every slot of an object before its first chooseSlotLevel. A submission casts shadows, an outline counts only in the
  // views that draw it; displaced says that the pipeline's shader may move or add vertices.
  inline void allowSlotLevel(LodState& state,
                             const LevelViews& views,
                             const AABB& bounds,
                             const ViewMask viewMask,
                             const bool castsShadows,
                             const bool displaced)
  {
    // What is displaced or built from the vertices can differ from the model by more than the level does
    if (displaced)
    {
      state.requireWhole(views.frame);
      return;
    }

    state.allow(allowedLodErrorSquared(views.cameras, bounds, castsShadows, [&](const size_t view) {
      return viewMask.includes(views.masks[view]);
    }), views.frame);
  }

  struct SlotLevel {
    uint32_t selected; // What the object was given, which its model is asked for
    uint32_t level; // What is drawn
    uint32_t errorBits; // Of ObjectData::flags
  };

  // Mesh is Model, or a test's stand-in for it
  template <typename Mesh>
  [[nodiscard]] SlotLevel chooseSlotLevel(LodState& state,
                                          const Mesh& mesh,
                                          const float scaleSquared,
                                          const uint32_t finestLevel)
  {
    const uint32_t selected = state.select(mesh.getLodErrorsSquared(), scaleSquared, finestLevel);

    // Rays meet the finest resident level, whatever is drawn
    const uint32_t traced = mesh.getFinestResidentLevel();

    SlotLevel chosen { selected, drawnLevel(selected, traced), 0 };

    if (chosen.level > traced)
    {
      const float error = tracedLodError(mesh.getLodError(chosen.level), mesh.getLodError(traced));

      chosen.errorBits = objectLodErrorBits(error * std::sqrt(scaleSquared));
    }

    return chosen;
  }

  // Allows and chooses every slot of the frame, and returns how many submissions choose says are drawn coarser than
  // selected. Pass has hasLevels(slot), allow(slot) and choose(slot) for the submissions below count, and
  // getOutlineCount(), allowOutline(i) and chooseOutline(i) for the outlines, whose objects are usually submitted too.
  // shared says that an object is behind more than one submission. Otherwise the submissions run on the pool, allow and
  // choose together, so each must touch its slot and its object alone.
  template <typename Pass>
  [[nodiscard]] uint32_t chooseSlotLevels(Pass& pass,
                                          JobPool* const pool,
                                          const uint32_t count,
                                          const uint32_t grain,
                                          const bool shared)
  {
    for (uint32_t i = 0; i < pass.getOutlineCount(); ++i)
    {
      pass.allowOutline(i);
    }

    for (uint32_t slot = 0; shared && slot < count; ++slot)
    {
      if (pass.hasLevels(slot))
      {
        pass.allow(slot);
      }
    }

    std::atomic<uint32_t> coarser { 0 };

    parallelRanges(shared ? nullptr : pool, count, grain, [&](const uint32_t begin, const uint32_t end) {
      uint32_t range = 0;

      for (uint32_t slot = begin; slot < end; ++slot)
      {
        if (!pass.hasLevels(slot))
        {
          continue;
        }

        if (!shared)
        {
          pass.allow(slot);
        }

        range += pass.choose(slot) ? 1u : 0u;
      }

      coarser.fetch_add(range, std::memory_order_relaxed);
    });

    for (uint32_t i = 0; i < pass.getOutlineCount(); ++i)
    {
      pass.chooseOutline(i);
    }

    return coarser.load(std::memory_order_relaxed);
  }

  // What a submission slot asks of its model; a null model asks nothing
  struct LevelDemand {
    const void* model = nullptr; // Compared only
    uint32_t level = 0;
    bool seen = false;
  };

  // Calls note(slot, level, seen) for each run of slots of one model, with the run's first slot, which leaves what noting
  // each slot's demandOf would (GeometryDemand::note is for one thread). Slots that ask nothing end no run.
  template <typename DemandOf, typename Note>
  void foldLevelDemands(const uint32_t count,
                        const DemandOf& demandOf,
                        const Note& note)
  {
    LevelDemand run;
    uint32_t first = 0;

    for (uint32_t slot = 0; slot < count; ++slot)
    {
      const LevelDemand demand = demandOf(slot);

      if (!demand.model)
      {
        continue;
      }

      if (demand.model == run.model)
      {
        run.level = std::min(run.level, demand.level);
        run.seen = run.seen || demand.seen;

        continue;
      }

      if (run.model)
      {
        note(first, run.level, run.seen);
      }

      run = demand;
      first = slot;
    }

    if (run.model)
    {
      note(first, run.level, run.seen);
    }
  }

} // namespace vke

#endif //VKE_SLOTLEVELS_H
