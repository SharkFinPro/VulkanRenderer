#ifndef VKE_DRAWTRIANGLES_H
#define VKE_DRAWTRIANGLES_H

#include <vulkan/vulkan.hpp>
#include <cstdint>

namespace vke {

  // Triangles one instance of a draw of vertexCount vertices (or indices) assembles; 0 for points, lines and patches.
  // Ignores primitive restart, which no engine pipeline enables. Engine-independent: checked by the frameStatistics
  // headless test.
  [[nodiscard]] constexpr uint64_t trianglesPerInstance(const vk::PrimitiveTopology topology,
                                                        const uint32_t vertexCount)
  {
    switch (topology)
    {
      case vk::PrimitiveTopology::eTriangleList:
        return vertexCount / 3;
      case vk::PrimitiveTopology::eTriangleStrip:
      case vk::PrimitiveTopology::eTriangleFan:
        return vertexCount >= 3 ? vertexCount - 2 : 0;
      case vk::PrimitiveTopology::eTriangleListWithAdjacency:
        return vertexCount / 6;
      case vk::PrimitiveTopology::eTriangleStripWithAdjacency:
        return vertexCount >= 6 ? (vertexCount - 4) / 2 : 0;
      default:
        return 0;
    }
  }

} // namespace vke

#endif //VKE_DRAWTRIANGLES_H
