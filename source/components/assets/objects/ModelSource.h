#ifndef VKE_MODELSOURCE_H
#define VKE_MODELSOURCE_H

#include "ModelLevels.h"
#include "ModelLod.h"
#include "PackedModelCache.h"
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace vke {

  class CacheReceipt;
  class CancellationToken;
  class DerivedDataCache;

  // Where a model's geometry comes from once the GPU has it: for the job that reads levels again. Jobs hold a copy.
  struct ModelSource {
    // Null once it was let go (keepsGeometry). It never changes, so jobs read it without a copy, and they keep it alive.
    std::shared_ptr<const ModelGeometry> geometry;
    // The coarser levels, until the cache has them
    std::shared_ptr<const ModelLods> lods;
    // Those of the packed model in the cache, with the model itself, once it is known to be there
    std::vector<ModelLevel> packedLevels;
    // The model's file (absoluteModelPath) and how it was turned, empty for one made in memory
    std::string path;
    glm::quat orientation { 1.0f, 0.0f, 0.0f, 0.0f };
    // Null without a cache
    std::shared_ptr<DerivedDataCache> cache;
    // The content's (modelLodCacheKey), 0 until the levels were made
    uint64_t contentName = 0;
  };

  // The path with the working directory in it, so that it still names the file when that changes; UTF-8 both, as the
  // importer takes it. As it was given where that is no path.
  [[nodiscard]] std::string absoluteModelPath(const std::string& path);

  // The geometry as it was imported: from the cache if the source no longer has it, else from the file. Throws
  // std::runtime_error when the file cannot be read or holds another model by now. Any thread.
  [[nodiscard]] std::shared_ptr<const ModelGeometry> loadGeometry(const ModelSource& source);

  // What making a model's levels gave
  struct MadeLevels {
    ModelLods lods;
    // Those and the model itself. Empty when the job was cancelled.
    std::vector<ModelLevel> levels;
    uint64_t contentName = 0;
    // Says when the cache has what the source keeps until then: the packed model, or the levels alone of one whose
    // geometry stays. Null where it never will.
    std::shared_ptr<CacheReceipt> receipt;
    // The source may let go of the geometry then
    bool packed = false;
  };

  // Makes the coarser levels, or reads them from the cache, and has the cache store all the model's geometry where the
  // source need not keep it. Any thread.
  [[nodiscard]] MadeLevels makeLevels(const ModelSource& source,
                                      const CancellationToken& cancellation);

  // What a source keeps until the cache has it
  struct SourceHold {
    // Null when there is nothing to wait for
    std::shared_ptr<CacheReceipt> receipt;
    // The levels of the packed model it is about, empty when it is about the coarser levels alone
    std::vector<ModelLevel> packedLevels;
  };

  // What releaseSource took, to be freed wherever that does no harm
  struct ReleasedSource {
    std::shared_ptr<const ModelGeometry> geometry;
    std::shared_ptr<const ModelLods> lods;
  };

  // Gives the source what was made of it, all of which it keeps for now. Takes that out of made.
  [[nodiscard]] SourceHold settleSource(ModelSource& source,
                                        MadeLevels& made);

  // Takes what the cache has by now out of the source, but the geometry only where that need not stay. Nothing unless
  // the receipt says stored: where the cache dropped it, the source keeps all for good.
  [[nodiscard]] ReleasedSource releaseSource(ModelSource& source,
                                             SourceHold& hold,
                                             bool keepsGeometry);

  // The model with the levels from finest on, which are what they were when they were first made. Throws
  // std::runtime_error when there is nothing to make them of any more. Any thread. Empty when cancelled.
  [[nodiscard]] PackedModel loadPackedModel(const ModelSource& source,
                                            std::span<const ModelLevel> levels,
                                            uint32_t finest,
                                            const CancellationToken& cancellation);

} // namespace vke

#endif //VKE_MODELSOURCE_H
