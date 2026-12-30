#ifndef VKE_MODELFILE_H
#define VKE_MODELFILE_H

#include "PackedModelCache.h"
#include "utilities/Bounds.h"
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <string>

// What loading a model reads and measures of its file. No device, so it can be checked headless.

namespace vke {

  struct ModelFile {
    std::shared_ptr<const ModelGeometry> geometry;
    // absoluteModelPath of the file, and how the model was turned
    std::string path;
    glm::quat orientation { 1.0f, 0.0f, 0.0f, 0.0f };
    bool doubleSided = false;
    float alphaCutoff = 0.0f;
    AABB bounds;
    float uvDensitySquared = 0.0f;
  };

  struct ModelMeasures {
    AABB bounds;
    // UvDensity.h
    float uvDensitySquared = 0.0f;
  };

  [[nodiscard]] ModelMeasures measureModelGeometry(const ModelGeometry& geometry);

  // Imports and measures the file. Throws what importModel throws. Any thread, several at once.
  [[nodiscard]] ModelFile readModelFile(const char* path,
                                        glm::quat orientation);

} // namespace vke

#endif //VKE_MODELFILE_H
