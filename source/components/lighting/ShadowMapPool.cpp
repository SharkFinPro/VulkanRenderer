#include "ShadowMapPool.h"
#include "lights/Light.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/ImageResource.h"

namespace vke {

  ShadowMapPool::ShadowMapPool(const MapShape& shape)
    : m_shape(shape)
  {}

  void ShadowMapPool::lend(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const size_t count,
                           const size_t wanted)
  {
    const size_t held = m_usage.use(count, wanted);
    shrink(*logicalDevice, held);

    while (m_maps.size() < held)
    {
      m_maps.push_back(std::make_shared<ImageResource>(ImageResourceConfig {
        .imageResourceType = ImageResourceType::Depth,
        .logicalDevice = logicalDevice,
        .extent = { m_shape.size, m_shape.size },
        .depthFormat = Light::s_shadowMapFormat,
        .numSamples = vk::SampleCountFlagBits::e1,
        .isCubeMap = m_shape.isCubeMap,
        .layerCount = m_shape.layerCount,
        .transitionOnCreate = false
      }));
    }
  }

  void ShadowMapPool::limit(LogicalDevice& logicalDevice,
                            const size_t most)
  {
    shrink(logicalDevice, m_usage.limit(most));
  }

  const ImageResource& ShadowMapPool::getMap(const size_t map) const
  {
    return *m_maps.at(map);
  }

  void ShadowMapPool::release()
  {
    m_maps.clear();
  }

  void ShadowMapPool::shrink(LogicalDevice& logicalDevice,
                             const size_t count)
  {
    while (m_maps.size() > count)
    {
      logicalDevice.retire(std::move(m_maps.back()));
      m_maps.pop_back();
    }
  }

} // namespace vke
