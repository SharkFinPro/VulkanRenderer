#ifndef VKE_MODELSOURCE_H
#define VKE_MODELSOURCE_H

#include "ModelLevels.h"
#include "ModelLod.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace vke {

  class CancellationToken;
  class DerivedDataCache;

  // The CPU side of a model. It never changes, so jobs read it without a copy, and they keep it alive.
  struct ModelGeometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  // Where a model's geometry comes from once the GPU has it: for the job that reads levels again. Jobs hold a copy.
  struct ModelSource {
    // Null once it was let go (keepsGeometry)
    std::shared_ptr<const ModelGeometry> geometry;
    // The coarser levels, kept beside a geometry that no cache keeps them for
    std::shared_ptr<const ModelLods> lods;
    // The model's file and how it was turned, empty for one made in memory
    std::string path;
    glm::quat orientation { 1.0f, 0.0f, 0.0f, 0.0f };
    // Null without a cache
    std::shared_ptr<DerivedDataCache> cache;
    // The content's (modelLodCacheKey), 0 until the levels were made
    uint64_t contentName = 0;
  };

  // The geometry, from the file if the source no longer has it. Throws std::runtime_error when the file cannot be read
  // or holds another model by now. Any thread.
  [[nodiscard]] std::shared_ptr<const ModelGeometry> loadGeometry(const ModelSource& source);

  // What making a model's levels gave
  struct MadeLevels {
    ModelLods lods;
    // Those and the model itself. Empty when the job was cancelled.
    std::vector<ModelLevel> levels;
    uint64_t contentName = 0;
    // The source may let go of the geometry
    bool stored = false;
  };

  // Makes the coarser levels, or reads them from the cache, and sees to it that all the model's geometry is there where
  // the source need not keep it. Any thread.
  [[nodiscard]] MadeLevels makeLevels(const ModelSource& source,
                                      const CancellationToken& cancellation);

  // The model with the levels from finest on, which are what they were when they were first made. Throws
  // std::runtime_error when there is nothing to make them of any more. Any thread. Empty when cancelled.
  [[nodiscard]] PackedModel loadPackedModel(const ModelSource& source,
                                            std::span<const ModelLevel> levels,
                                            uint32_t finest,
                                            const CancellationToken& cancellation);

} // namespace vke

#endif //VKE_MODELSOURCE_H
