#ifndef VKE_MODELFILE_H
#define VKE_MODELFILE_H

#include "PackedModelCache.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "utilities/Bounds.h"
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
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
    // The bone whose part of a rigged model file this is (RigPose.h), none for a file loaded whole
    std::optional<uint32_t> rigBone;
  };

  struct ModelMeasures {
    AABB bounds;
    // UvDensity.h
    float uvDensitySquared = 0.0f;
  };

  [[nodiscard]] ModelMeasures measureModelGeometry(const ModelGeometry& geometry);

  // Throws std::invalid_argument, its message beginning with call, for no vertices or indices, an index count that is
  // not a multiple of three or an index out of range.
  void requireTriangles(std::span<const Vertex> vertices,
                        std::span<const uint32_t> indices,
                        const char* call);

  // Imports and measures the file. Throws what importModel throws. Any thread, several at once.
  [[nodiscard]] ModelFile readModelFile(const char* path,
                                        glm::quat orientation);

} // namespace vke

#endif //VKE_MODELFILE_H
