#include "ShadowMapPool.h"
#include "lights/Light.h"
#include "components/logicalDevice/DeviceMemoryAllocator.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/ImageResource.h"
#include <iostream>

namespace vke {

  ShadowMapPool::ShadowMapPool(const MapShape& shape,
                               const char* type)
    : m_shape(shape),
      m_type(type)
  {}

  void ShadowMapPool::startFrame()
  {
    m_usage.startFrame();
  }

  void ShadowMapPool::lend(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const size_t count,
                           const size_t wanted)
  {
    const size_t held = m_usage.use(count, wanted);
    shrink(*logicalDevice, held);

    // A map that fails part way frees what it had made, so only whole ones are kept
    try
    {
      while (m_maps.size() < held)
      {
        m_maps.push_back(makeMap(logicalDevice));
      }
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }

      stopAtOutOfMemory(error.what());
    }
  }

  void ShadowMapPool::limit(LogicalDevice& logicalDevice,
                            const size_t most)
  {
    // A retired map is destroyed within the frames in flight and the one that retires it
    shrink(logicalDevice, m_usage.limit(most, logicalDevice.getMaxFramesInFlight() + 2));
  }

  void ShadowMapPool::clear(LogicalDevice& logicalDevice)
  {
    limit(logicalDevice, 0);
  }

  void ShadowMapPool::reshape(LogicalDevice& logicalDevice,
                              const MapShape& shape)
  {
    if (shape == m_shape)
    {
      return;
    }

    clear(logicalDevice);
    m_shape = shape;
  }

  const ImageResource& ShadowMapPool::getMap(const size_t map) const
  {
    return *m_maps.at(map);
  }

  size_t ShadowMapPool::getMost() const
  {
    return m_usage.getMost();
  }

  std::shared_ptr<ImageResource> ShadowMapPool::makeMap(const std::shared_ptr<LogicalDevice>& logicalDevice) const
  {
    return std::make_shared<ImageResource>(ImageResourceConfig {
      .imageResourceType = ImageResourceType::Depth,
      .logicalDevice = logicalDevice,
      .extent = { m_shape.size, m_shape.size },
      .depthFormat = Light::s_shadowMapFormat,
      .numSamples = vk::SampleCountFlagBits::e1,
      .isCubeMap = m_shape.isCubeMap,
      .layerCount = m_shape.layerCount,
      .isArray = m_shape.isArray,
      .transitionOnCreate = false
    });
  }

  void ShadowMapPool::stopAtOutOfMemory(const char* error)
  {
    const bool stands = m_usage.fail(m_maps.size());

    if (stands && !m_reportedOutOfMemory)
    {
      m_reportedOutOfMemory = true;
      std::cerr << "No memory for another " << m_type << " light shadow map (" << error << "); " << m_maps.size()
                << " are used until the shadow map limits or quality are set again" << std::endl;
    }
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
