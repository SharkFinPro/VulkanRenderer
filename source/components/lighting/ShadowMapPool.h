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
  //
  // When there is no memory for a map, the pool keeps the ones it has and makes no more until limit() or clear() is
  // called, and says so on std::cerr the first time. In the frames right after limit() it tries again, since maps that were just
  // freed keep their memory until the frames in flight end. A failure stands, so a map is worth the device's whole
  // recovery (MemoryRecovery::reclaim) first: it can wait for the GPU, but not frame after frame.
  class ShadowMapPool {
  public:
    struct MapShape {
      uint32_t size = 0; // Side in texels
      bool isCubeMap = false;
      uint32_t layerCount = 1;
      bool isArray = false;

      [[nodiscard]] bool operator==(const MapShape&) const = default;
    };

    // type names the light type in messages, and must outlive the pool
    ShadowMapPool(const MapShape& shape,
                  const char* type);

    // Once per frame, before getMost and lend
    void startFrame();

    // Makes maps 0 to count - 1 usable this frame, or to getMost() - 1 when memory runs out first, and works toward
    // holding wanted, one more a frame. Once per frame, also with 0, so that idle maps are freed in time.
    void lend(const std::shared_ptr<LogicalDevice>& logicalDevice,
              size_t count,
              size_t wanted);

    // Frees the maps from most on, and tries again to make maps if memory had run out. Must not be called between lend
    // and the end of the frame's recording.
    void limit(LogicalDevice& logicalDevice,
               size_t most);

    // Frees every map and tries again to make maps if memory had run out; the next lend makes what it needs. Like
    // limit, not between lend and the end of the frame's recording.
    void clear(LogicalDevice& logicalDevice);

    // The maps made from now on have this shape; those of another are freed, as by clear
    void reshape(LogicalDevice& logicalDevice,
                 const MapShape& shape);

    [[nodiscard]] const ImageResource& getMap(size_t map) const;

    // The most maps there is memory for, as far as is known
    [[nodiscard]] size_t getMost() const;

    // Destroys every map now; the device must be idle.
    void release();

  private:
    MapShape m_shape;
    const char* m_type;
    bool m_reportedOutOfMemory = false;
    ShadowMapUsage m_usage;
    std::vector<std::shared_ptr<ImageResource>> m_maps;

    void shrink(LogicalDevice& logicalDevice,
                size_t count);

    [[nodiscard]] std::shared_ptr<ImageResource> makeMap(const std::shared_ptr<LogicalDevice>& logicalDevice) const;

    void stopAtOutOfMemory(const char* error);
  };

} // namespace vke

#endif //VKE_SHADOWMAPPOOL_H
