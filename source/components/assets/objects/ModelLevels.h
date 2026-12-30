#ifndef VKE_MODELLEVELS_H
#define VKE_MODELLEVELS_H

#include "ModelLod.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Which of a model's levels the GPU holds and how they lie in its buffers. Engine independent: checked by the
// modelResidency headless test. Levels are numbered from the finest here, 0 for the model itself; the residency policy
// counts them from the coarsest.

namespace vke {

  // A level as it is when it is the finest one resident
  struct ModelLevel {
    // Its vertices and those of the coarser levels, which are nearly always among them
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    // ModelLod::error, 0 for the model itself
    float error = 0.0f;

    bool operator==(const ModelLevel&) const = default;
  };

  // What the GPU holds when levels finer than one are left out: only the vertices the rest uses, those of the coarsest
  // level first, and the triangles of all the levels, the coarsest first. So whatever is the finest level, a level's
  // place in both arrays and the numbers of its vertices are the same.
  struct PackedModel {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    uint32_t finest = 0;
    // The number each vertex had in the model, for the cache to give that back as it was. Only packModel sets it, and
    // only with all levels.
    std::vector<uint32_t> modelVertices;
  };

  // Levels with this many triangles or fewer never leave: all of them together are smaller than one that does
  inline constexpr uint32_t s_residentLodTriangles = 2048;

  // The model itself, then its coarser levels
  [[nodiscard]] std::vector<ModelLevel> describeLevels(size_t vertexCount,
                                                       std::span<const uint32_t> indices,
                                                       const ModelLods& lods);

  [[nodiscard]] PackedModel packModel(std::span<const Vertex> vertices,
                                      std::span<const uint32_t> indices,
                                      const ModelLods& lods,
                                      uint32_t finest);

  // Leaves out the levels finer than finest, of which the model has none finer
  void trimPackedModel(PackedModel& model,
                       std::span<const ModelLevel> levels,
                       uint32_t finest);

  // Where a level's triangles are in PackedModel::indices
  [[nodiscard]] uint32_t firstPackedIndex(std::span<const ModelLevel> levels,
                                          uint32_t level);

  // Of the vertices and indices in the buffers while finest is the finest level
  [[nodiscard]] uint64_t packedBytes(std::span<const ModelLevel> levels,
                                     uint32_t finest);

  // The finest of the levels that never leave: at least the coarsest is one
  [[nodiscard]] uint32_t floorLevel(std::span<const ModelLevel> levels);

} // namespace vke

#endif //VKE_MODELLEVELS_H
