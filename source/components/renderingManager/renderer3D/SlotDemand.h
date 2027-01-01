#ifndef VKE_SLOTDEMAND_H
#define VKE_SLOTDEMAND_H

#include "components/renderingManager/ViewMask.h"
#include "utilities/Bounds.h"
#include "utilities/Frustum.h"
#include "utilities/LodSelection.h"
#include "utilities/TextureDemand.h"
#include <glm/vec2.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>

// How finely a frame's views need the textures of the object table's slots (TextureDemand.h). Each slot's inputs are
// in arrays, what its object alone says computed with the slot, so the walk reads no object and can run on workers.
// No Vulkan: checked by the textureResidency headless test.

namespace vke {

  // A view as the demand sees it, besides its camera
  struct TextureView {
    Frustum frustum;
    ViewMask mask;
  };

  // What of a slot's demand its object alone says. A density of 0, the default, demands the whole texture, as for a
  // model whose density is unknown or a pipeline that does not show textures as finely as the surface does.
  struct SlotTexels {
    float uvDensitySquared = 0.0f;
    float scaleSquared = 1.0f; // largestScaleSquared of the model matrix
    glm::vec2 textureScale { 1.0f };
  };

  struct SlotDemand {
    // The coords of a slot that demands nothing: no view draws it and it casts no cutout's shadow
    static constexpr float s_none = -1.0f;

    // As TextureDemand::note takes it, but finite, so that the least of several is what noting each leaves
    float coords = s_none;
    // In a view, not only near one. Set whether or not anything is demanded, as the levels of detail ask it too.
    bool seen = false;
  };

  // cameras and views are the frame's, view by view. The distance alone counts, wherever the object is: what a ray
  // finds in a reflection or through glass is at least as far as in a straight line, and an object behind the camera may
  // be turned to in the next frame. traced says that rays meet what no view shows.
  [[nodiscard]] inline SlotDemand slotDemandOf(const SlotTexels& texels,
                                               const AABB& bounds,
                                               const ViewMask viewMask,
                                               const bool cutout,
                                               const std::span<const LodCamera> cameras,
                                               const std::span<const TextureView> views,
                                               const bool traced)
  {
    SlotDemand demand;

    demand.seen = traced || std::ranges::any_of(views, [&](const TextureView& view) {
      return viewMask.includes(view.mask) && view.frustum.intersects(bounds);
    });

    // The shadow maps of a cutout sample its texture in frames whose views do not draw it
    const float pixel = allowedLodErrorSquared(cameras, bounds, cutout, [&](const size_t view) {
      return viewMask.includes(views[view].mask);
    });

    if (pixel != std::numeric_limits<float>::max())
    {
      const float coords = coordsPerPixelSquared(pixel, texels.uvDensitySquared, texels.scaleSquared,
                                                 texels.textureScale);

      demand.coords = std::isfinite(coords) ? coords : 0.0f;
    }

    return demand;
  }

  // Calls note(material, coords, seen) for each run of slots that share materialOf(slot), which leaves what noting
  // each slot of the run would. Slots that demand nothing are passed over and end no run.
  template <typename MaterialOf, typename Note>
  void foldSlotDemands(const std::span<const SlotDemand> demands,
                       const MaterialOf& materialOf,
                       const Note& note)
  {
    std::invoke_result_t<const MaterialOf&, uint32_t> material {};
    SlotDemand run;

    for (uint32_t slot = 0; slot < demands.size(); ++slot)
    {
      const SlotDemand& demand = demands[slot];

      if (demand.coords == SlotDemand::s_none)
      {
        continue;
      }

      const auto next = materialOf(slot);

      if (run.coords != SlotDemand::s_none && next == material)
      {
        run.coords = std::min(run.coords, demand.coords);
        run.seen = run.seen || demand.seen;

        continue;
      }

      if (run.coords != SlotDemand::s_none)
      {
        note(material, run.coords, run.seen);
      }

      material = next;
      run = demand;
    }

    if (run.coords != SlotDemand::s_none)
    {
      note(material, run.coords, run.seen);
    }
  }

} // namespace vke

#endif //VKE_SLOTDEMAND_H
