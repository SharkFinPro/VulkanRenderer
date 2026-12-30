#ifndef VKE_GEOMETRYDEMAND_H
#define VKE_GEOMETRYDEMAND_H

#include "DemandAlerts.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>

// Which level of detail the draws of a frame need of a model, and which they get. Engine independent: checked by the
// modelResidency headless test. Levels are numbered from the finest, 0 for the model itself.

namespace vke {

  // What was asked of a model since the last look at it. The renderer notes the level it chose for every object, so this
  // costs two comparisons.
  struct GeometryDemand {
    static constexpr uint32_t s_none = std::numeric_limits<uint32_t>::max();

    uint32_t finestLevel = s_none;
    // One of the draws was in a view, or rays may meet it
    bool seen = false;

    // Whom to tell once, and by which index, when a draw asks for a finer level than this
    uint32_t alertBelow = 0;
    uint32_t alertIndex = 0;
    DemandAlerts* alerts = nullptr;

    void note(const uint32_t level,
              const bool inView)
    {
      finestLevel = std::min(finestLevel, level);
      seen = seen || inView;

      if (finestLevel < alertBelow)
      {
        alertBelow = 0;
        alerts->add(alertIndex);
      }
    }

    // Returns what was asked and starts over
    [[nodiscard]] GeometryDemand take()
    {
      GeometryDemand taken;
      taken.finestLevel = std::exchange(finestLevel, s_none);
      taken.seen = std::exchange(seen, false);

      return taken;
    }

    // How many of levelCount levels, counted from the coarsest, that needs; 0 when nothing drew the model
    [[nodiscard]] uint32_t demandedLevels(const uint32_t levelCount) const
    {
      return levelCount - std::min(finestLevel, levelCount);
    }
  };

  // The level a draw gets that chose one: the nearest coarser one while the finer are not there
  [[nodiscard]] constexpr uint32_t drawnLevel(const uint32_t selected,
                                              const uint32_t finestResident)
  {
    return std::max(selected, finestResident);
  }

  // The level the triangle numbers of a pick are of (PickResult): the model's own whenever they are there, whatever the
  // object is drawn at
  [[nodiscard]] constexpr uint32_t pickedLevel(const uint32_t finestResident)
  {
    return drawnLevel(0, finestResident);
  }

  // How far what is drawn at one level can be from the finer one that rays meet: what both can be from the model itself
  [[nodiscard]] constexpr float tracedLodError(const float drawnError,
                                               const float tracedError)
  {
    return drawnError + tracedError;
  }

} // namespace vke

#endif //VKE_GEOMETRYDEMAND_H
