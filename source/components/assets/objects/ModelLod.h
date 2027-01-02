#ifndef VKE_MODELLOD_H
#define VKE_MODELLOD_H

#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/vec3.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// The coarser levels of detail of a triangle mesh. Engine-independent, so the modelLod check compiles it, and run on the
// job pool (ModelLodBuilder).

namespace vke {

  class CancellationToken;

  // How many levels coarser than the mesh itself, which is level 0, a mesh can have: as many as a draw's level can name
  // (s_drawLevelBits)
  inline constexpr uint32_t s_maxModelLods = 15;

  // The fewest triangles a mesh needs to get levels, and about the fewest a level has: below that a draw costs as much
  // as its triangles
  inline constexpr size_t s_minModelLodTriangles = 256;

  // One coarser level: a range of ModelLods::indices, and its error in the model's units. That is the simplifier's
  // estimate, not a bound, of how far its surface is from the mesh's where it is furthest, combined with how far the
  // normals and texture coordinates are off, weighed as distances: usually more than the distance alone.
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

  // Poses that a mesh which bends is simplified for, each a place for every vertex: a level also strays by how far it
  // is off in them. Without, it would leave out what lies flat at rest but bends, as around an elbow.
  using LodPoses = std::vector<std::vector<glm::vec3>>;

  // More are not looked at
  inline constexpr size_t s_maxLodPoses = 8;

  // Halves the triangles level by level until another would leave out less than a quarter of them, stray too far or be
  // too small to be worth a draw. No levels for a small mesh, one that does not simplify, or one with a vertex position
  // that is not finite. The index count must be a multiple of three and every index within the vertices. Checked before
  // each level, a cancelled token ends it with the levels so far.
  [[nodiscard]] ModelLods generateModelLods(std::span<const Vertex> vertices,
                                            std::span<const uint32_t> indices,
                                            const CancellationToken& cancellation,
                                            const LodPoses& poses = {});

  // Another number whenever the same mesh may get other levels: of the simplifier's version, the settings above and in
  // ModelLod.cpp, and the steps in between. Levels made before are kept in the derived data cache (ModelLodCache.h).
  [[nodiscard]] uint64_t modelLodVersion();

} // namespace vke

#endif //VKE_MODELLOD_H
