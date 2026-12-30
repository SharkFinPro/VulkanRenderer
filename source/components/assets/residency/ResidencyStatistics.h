#ifndef VKE_RESIDENCYSTATISTICS_H
#define VKE_RESIDENCYSTATISTICS_H

#include <cstdint>

namespace vke {

  // What the residency manager did in a frame, and how the textures stood when it last went over all of them, which
  // takes a few frames with many
  struct ResidencyStatistics {
    // Textures asked to gain and to lose mip levels in this frame, and the bytes of the levels to gain
    uint32_t refined = 0;
    uint32_t shrunk = 0;
    uint64_t refineBytes = 0;
    // Textures in view that hold fewer levels than they were drawn with lately, and the most levels one lacks
    uint32_t belowDemand = 0;
    uint32_t worstShortfall = 0;
    // How many levels every texture goes without, as what the draws ask for does not fit in the budget. The first is
    // only the one held ahead of demand.
    uint32_t withheldLevels = 0;
  };

} // namespace vke

#endif //VKE_RESIDENCYSTATISTICS_H
