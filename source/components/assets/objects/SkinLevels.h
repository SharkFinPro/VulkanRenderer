#ifndef VKE_SKINLEVELS_H
#define VKE_SKINLEVELS_H

#include "ModelLevels.h"
#include "ModelLod.h"
#include "RigBones.h"
#include "RiggedModelFile.h"
#include "RigSmoothing.h"
#include <cstdint>
#include <span>
#include <vector>

// The levels of detail of a skinned mesh. Engine-independent: checked by the riggedModelImport headless test.
namespace vke {

  struct SkinLevels {
    // The skin itself, then its coarser levels
    std::vector<ModelLevel> levels;
    // The triangles of all of them, the coarsest first (firstPackedIndex)
    std::vector<uint32_t> indices;
  };

  // The poses to simplify the skin for, so that its levels bend where it does: in each, every bone is turned from its
  // rest about one of its axes and some of the shape keys are at their whole weight. They are without smoothing and,
  // where smoothed has some, with it too, as it can be turned on and off. The skin is one that requireRig takes.
  [[nodiscard]] LodPoses makeSkinLodPoses(std::span<const RigBone> bones,
                                          const RigSkin& skin,
                                          const SmoothedSkin& smoothed);

  // Gives the skin's vertices another order, and all that goes by it: those of the coarsest level first, so that only
  // the first ModelLevel::vertexCount have to be posed for a level. Its triangles stay in their order. lods are those
  // of its geometry, maybe none, which leaves the skin as it is. smoothedVertices is SmoothedSkin's of the skin, maybe
  // empty.
  [[nodiscard]] SkinLevels orderSkinByLevels(RigSkin& skin,
                                             std::vector<uint32_t>& smoothedVertices,
                                             const ModelLods& lods);

} // namespace vke

#endif //VKE_SKINLEVELS_H
