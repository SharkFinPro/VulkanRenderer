#ifndef VKE_RESOURCEKIND_H
#define VKE_RESOURCEKIND_H

#include <cstddef>
#include <cstdint>

namespace vke {

  // What a DeviceObject is, for the resident counts in FrameStatistics. Objects of other kinds are not counted.
  // volumeSurface stays last: resourceKindCount follows it.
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

  inline constexpr std::size_t resourceKindCount = static_cast<std::size_t>(ResourceKind::volumeSurface) + 1;

} // namespace vke

#endif //VKE_RESOURCEKIND_H
