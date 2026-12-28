#ifndef VKE_UNIFORMBUFFER_H
#define VKE_UNIFORMBUFFER_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/logicalDevice/DeviceObject.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  class UniformBuffer : public DeviceObject {
  public:
    UniformBuffer(std::shared_ptr<LogicalDevice> logicalDevice,
                  vk::DeviceSize bufferSize);

    ~UniformBuffer() override;

    [[nodiscard]] vk::WriteDescriptorSet getDescriptorSet(uint32_t binding,
                                                          vk::DescriptorSet dstSet,
                                                          size_t frame) const;

    // Writes through the host mapping, at once. Only for data that does not depend on the view being drawn, since every
    // view of a frame shares the frame's buffer.
    void update(uint32_t frame,
                const void* data) const;

    // The same for the first size bytes; the rest keep what they held
    void update(uint32_t frame,
                const void* data,
                vk::DeviceSize size) const;

    // Records a copy of the data into the frame's buffer (vkCmdUpdateBuffer), for data that differs per view. Outside a
    // render pass, with the barriers around it that Renderer3D::recordViewUniforms issues. The size of the buffer must be
    // a multiple of 4 and at most 65536.
    void recordUpdate(const CommandBuffer& commandBuffer,
                      uint32_t frame,
                      const void* data) const;

    // The same for the first size bytes, a multiple of 4 that is not 0 and at most 65536
    void recordUpdate(const CommandBuffer& commandBuffer,
                      uint32_t frame,
                      const void* data,
                      vk::DeviceSize size) const;

  protected:
    void destroyVulkanObjects() override;

    std::vector<PooledMemory> m_uniformBuffersMemory;
    std::vector<vk::raii::Buffer> m_uniformBuffers;
    std::vector<void*> m_uniformBuffersMapped;

    std::vector<vk::DescriptorBufferInfo> m_bufferInfos;

    vk::DeviceSize m_bufferSize;
  };

} // namespace vke

#endif //VKE_UNIFORMBUFFER_H