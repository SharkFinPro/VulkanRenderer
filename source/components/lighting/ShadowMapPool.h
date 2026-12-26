#ifndef VKE_SHADOWMAPPOOL_H
#define VKE_SHADOWMAPPOOL_H

#include "lights/ShadowMapLimits.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class ImageResource;
  class LogicalDevice;

  // The shadow maps of one light type, lent to the lights that have one in a frame: the light of map m draws into map m.
  // A map goes from one light to another, so whoever is lent one must clear and draw it before anything samples it, in
  // the same frame. Maps are made as lights need them and never wait for the GPU: a new one is left in the UNDEFINED layout
  // for its first barrier, and one that is no longer needed is retired.
  class ShadowMapPool {
  public:
    struct MapShape {
      uint32_t size = 0; // Side in texels
      bool isCubeMap = false;
      uint32_t layerCount = 1;
    };

    explicit ShadowMapPool(const MapShape& shape);

    // Makes maps 0 to count - 1 usable this frame, and works toward holding wanted, one more a frame. Once per frame,
    // also with 0, so that idle maps are freed in time.
    void lend(const std::shared_ptr<LogicalDevice>& logicalDevice,
              size_t count,
              size_t wanted);

    // Frees the maps from most on. Must not be called between lend and the end of the frame's recording.
    void limit(LogicalDevice& logicalDevice,
               size_t most);

    [[nodiscard]] const ImageResource& getMap(size_t map) const;

    // Destroys every map now; the device must be idle.
    void release();

  private:
    MapShape m_shape;
    ShadowMapUsage m_usage;
    std::vector<std::shared_ptr<ImageResource>> m_maps;

    void shrink(LogicalDevice& logicalDevice,
                size_t count);
  };

} // namespace vke

#endif //VKE_SHADOWMAPPOOL_H
