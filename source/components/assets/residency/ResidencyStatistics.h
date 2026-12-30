#ifndef VKE_RESIDENCYSTATISTICS_H
#define VKE_RESIDENCYSTATISTICS_H

#include <cstdint>

namespace vke {

  // What the residency manager did in a frame, and how the textures and models stood when it last went over all of them,
  // which takes a few frames with many
  struct ResidencyStatistics {
    // Asked to gain and to lose levels in this frame, and the bytes of the levels to gain
    uint32_t refined = 0;
    uint32_t shrunk = 0;
    uint64_t refineBytes = 0;
    // Those in view that hold fewer levels than they were drawn with lately, and the most levels one lacks
    uint32_t belowDemand = 0;
    uint32_t worstShortfall = 0;
    // Objects drawn at a coarser level of detail in the frame before than was chosen for them, as their model lacks that
    uint32_t coarserObjects = 0;
    // How many levels each goes without, as what the draws ask for does not fit in the budget. The first is only the one
    // held ahead of demand. From the second on models go without one fewer than textures.
    uint32_t withheldLevels = 0;
    // Textures that are still uncompressed but will not stay so (EngineConfig::Assets::textureCompression)
    uint32_t awaitingCompression = 0;
  };

} // namespace vke

#endif //VKE_RESIDENCYSTATISTICS_H
