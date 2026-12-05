#ifndef VKE_DEVICEOBJECT_H
#define VKE_DEVICEOBJECT_H

#include "ResourceKind.h"
#include <cstdint>
#include <memory>

namespace vke {

  class LightingManager;
  class LogicalDevice;
  class Renderer3D;
  class RenderingManager;
  class VulkanEngine;

  // Base of every class that owns Vulkan objects and can outlive the engine in the application's hands. The engine
  // destroys the device at the end of its destructor whatever the application still holds, so the device calls
  // shutdown() on each registered object first (see LogicalDevice::shutdownObjects), newest first.
  //
  // After shutdown() the object is inert: it owns no Vulkan object and no device reference, so dropping it is safe at
  // any time and it never keeps the device alive. Operations that need the GPU throw std::logic_error (requireActive).
  class DeviceObject {
  public:
    DeviceObject(const DeviceObject&) = delete;
    DeviceObject& operator=(const DeviceObject&) = delete;

    virtual ~DeviceObject();

    [[nodiscard]] bool isShutDown() const;

  protected:
    // kind decides which resident count (FrameStatistics::resources), if any, the object adds to while registered.
    explicit DeviceObject(std::shared_ptr<LogicalDevice> logicalDevice,
                          ResourceKind kind = ResourceKind::other);

    // Destroys the Vulkan objects, in reverse order of creation, and what depends on them. Called once, with the device
    // idle and m_logicalDevice still set. Objects dropped here may retire from their destructors; that is safe only
    // because whoever calls shutdown() drains the retired resources afterwards, while the device still exists.
    virtual void destroyVulkanObjects() = 0;

    // Throws std::logic_error naming the operation when the object has been shut down.
    void requireActive(const char* operation) const;

    // Null once shut down: a destructor that retires or releases through it checks first.
    std::shared_ptr<LogicalDevice> m_logicalDevice;

  private:
    // Destroys every Vulkan object this owns, drops the device reference and leaves the object inert. Idempotent.
    // Requires an idle device. Only the device, the engine and an owner shutting its children down explicitly may call
    // it; an application holding an object must never destroy it while the engine runs.
    void shutdown();

    friend class LightingManager;
    friend class LogicalDevice;
    friend class Renderer3D;
    friend class RenderingManager;
    friend class VulkanEngine;

    uint64_t m_registryId = 0;

    ResourceKind m_kind = ResourceKind::other;
  };

} // namespace vke

#endif //VKE_DEVICEOBJECT_H
