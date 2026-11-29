#ifndef VKE_FOLIAGELAYOUT_H
#define VKE_FOLIAGELAYOUT_H

#include "Swordfern.h"
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <span>

namespace vke {

  // The foliage submitted for one frame, one span per kind, and the time its animation is posed at. Raster and ray
  // tracing read the same submissions and the same time, so both show the same pose.
  struct FoliageSubmissions {
    std::span<const Swordfern> swordferns;
    float time = 0.0f;

    [[nodiscard]] bool empty() const
    {
      return swordferns.empty();
    }
  };

  // One corner of a traced foliage triangle, in world space. The generator compute shaders write non-indexed triangle
  // lists of these; mirrors FoliageVertex in shaders/foliage/FoliageVertex.glsl (20 bytes, scalars).
  struct FoliageVertex {
    glm::vec3 position;
    glm::vec2 texCoord;
  };

  static_assert(sizeof(FoliageVertex) == 20);

  // Where one traced submission's triangles sit in the frame's foliage vertex buffer
  struct FoliageGeometryRange {
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
  };

  // Appends a submission of vertexCount vertices after the ones already laid out and returns whether it got a range.
  // An empty submission gets none, since a BLAS geometry needs at least one triangle to be worth tracing.
  inline bool appendFoliageGeometry(FoliageGeometryRange& range,
                                    uint32_t& vertexTotal,
                                    const uint32_t vertexCount)
  {
    if (vertexCount < 3)
    {
      return false;
    }

    range = { vertexTotal, vertexCount };
    vertexTotal += vertexCount;

    return true;
  }

} // namespace vke

#endif //VKE_FOLIAGELAYOUT_H
