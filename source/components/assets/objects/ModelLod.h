#ifndef VKE_MODELLOD_H
#define VKE_MODELLOD_H

#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include "utilities/JobPool.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// The coarser levels of detail of a triangle mesh. Engine-independent, so the modelLod check compiles it, and run on the
// job pool (ModelLodBuilder).

namespace vke {

  // How many levels coarser than the mesh itself, which is level 0, a mesh can have: DrawItem::level holds four bits
  inline constexpr uint32_t s_maxModelLods = 15;

  // The fewest triangles a mesh needs to get levels, and about the fewest a level has: below that a draw costs as much
  // as its triangles
  inline constexpr size_t s_minModelLodTriangles = 256;

  // One coarser level: a range of ModelLods::indices, and about how far its surface is from the mesh's where it is
  // furthest, in the model's units (the simplifier's estimate, not a bound)
  struct ModelLod {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    float error = 0.0f;
  };

  // The coarser levels, level 1 first, each with fewer triangles than the one before and no smaller an error. The
  // indices of all of them follow each other in one array and refer to the mesh's own vertices. Plain values only, so
  // that the result can be stored.
  struct ModelLods {
    std::vector<uint32_t> indices;
    std::vector<ModelLod> levels;
  };

  // Halves the triangles level by level until another would leave out less than a quarter of them, stray too far or be
  // too small to be worth a draw. No levels for a small mesh, one that does not simplify, or one with a vertex position
  // that is not finite. The index count must be a multiple of three and every index within the vertices. Checked before
  // each level, a cancelled token ends it with the levels so far.
  [[nodiscard]] ModelLods generateModelLods(std::span<const Vertex> vertices,
                                            std::span<const uint32_t> indices,
                                            const CancellationToken& cancellation = {});

} // namespace vke

#endif //VKE_MODELLOD_H
