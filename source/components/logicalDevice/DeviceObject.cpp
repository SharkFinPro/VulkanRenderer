#include "DeviceObject.h"
#include "LogicalDevice.h"
#include <stdexcept>
#include <string>
#include <utility>

namespace vke {

  DeviceObject::DeviceObject(std::shared_ptr<LogicalDevice> logicalDevice,
                             const ResourceKind kind)
    : m_logicalDevice(std::move(logicalDevice)), m_kind(kind)
  {
    m_registryId = m_logicalDevice->registerObject(this, m_kind);
  }

  DeviceObject::~DeviceObject()
  {
    if (m_logicalDevice)
    {
      m_logicalDevice->unregisterObject(m_registryId, m_kind);
    }
  }

  void DeviceObject::shutdown()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    destroyVulkanObjects();

    // The device may be this object's last owner, and it unregisters whatever is left when it goes
    const std::shared_ptr<LogicalDevice> device = std::move(m_logicalDevice);

    device->unregisterObject(m_registryId, m_kind);
  }

  bool DeviceObject::isShutDown() const
  {
    return !m_logicalDevice;
  }

  void DeviceObject::requireActive(const char* operation) const
  {
    if (!m_logicalDevice)
    {
      throw std::logic_error(std::string(operation) + ": the engine has been destroyed");
    }
  }

} // namespace vke
