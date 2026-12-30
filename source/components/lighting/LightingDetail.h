#ifndef VKE_LIGHTINGDETAIL_H
#define VKE_LIGHTINGDETAIL_H

#include <cstdint>

namespace vke {

  // How much of each light the rasterized surface shaders work out (LightingManager::setLightingDetail). noSpecular
  // leaves the specular highlights out; ray traced hits keep them.
  enum class LightingDetail : uint8_t {
    full,
    noSpecular
  };

  [[nodiscard]] constexpr bool isValidLightingDetail(const LightingDetail detail)
  {
    return detail == LightingDetail::full || detail == LightingDetail::noSpecular;
  }

} // namespace vke

#endif //VKE_LIGHTINGDETAIL_H
