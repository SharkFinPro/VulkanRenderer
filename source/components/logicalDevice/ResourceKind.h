#ifndef VKE_RESOURCEKIND_H
#define VKE_RESOURCEKIND_H

#include <cstddef>
#include <cstdint>

namespace vke {

  // What a DeviceObject is, for the resident counts in FrameStatistics. Objects of other kinds are not counted.
  enum class ResourceKind : uint8_t {
    other,
    texture,
    model,
    mesh,
    renderObject,
    material,
    light,
    volumeSurface
  };

  inline constexpr std::size_t resourceKindCount = 8;

} // namespace vke

#endif //VKE_RESOURCEKIND_H
