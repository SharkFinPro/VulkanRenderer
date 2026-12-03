#ifndef VKE_DESCRIPTORSET_H
#define VKE_DESCRIPTORSET_H

#include "components/logicalDevice/DeviceObject.h"
#include <vulkan/vulkan_raii.hpp>
#include <functional>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorAllocator;
  class LogicalDevice;

  class DescriptorSet final : public DeviceObject {
  public:
    explicit DescriptorSet(std::shared_ptr<LogicalDevice> logicalDevice,
                           vk::DescriptorPool descriptorPool,
                           const std::vector<vk::DescriptorSetLayoutBinding>& layoutBindings,
                           const void* allocationPNext = nullptr);

    explicit DescriptorSet(std::shared_ptr<LogicalDevice> logicalDevice,
                           vk::DescriptorPool descriptorPool,
                           vk::DescriptorSetLayout descriptorSetLayout,
                           const void* allocationPNext = nullptr);

    // The sets are returned to the allocator once no frame in flight can use them.
    explicit DescriptorSet(std::shared_ptr<LogicalDevice> logicalDevice,
                           std::shared_ptr<DescriptorAllocator> descriptorAllocator,
                           vk::DescriptorSetLayout descriptorSetLayout,
                           const void* allocationPNext = nullptr);

    ~DescriptorSet() override;

    // Calls getWriteDescriptorSets(descriptorSet, frame) for every frame's set and applies the result.
    // A template rather than a std::function so a callback with a large capture never allocates; the
    // callback may return anything a vk::ArrayProxy converts from (vector, array, ArrayProxy).
    template<typename WriteGetter>
    void updateDescriptorSets(WriteGetter&& getWriteDescriptorSets) const
    {
      for (size_t i = 0; i < m_descriptorSets.size(); i++)
      {
        applyWriteDescriptorSets(getWriteDescriptorSets(m_descriptorSets[i], i));
      }
    }

    // As updateDescriptorSets, for one frame's set only: per-frame data can be rewritten while the other
    // frames' sets are still in use by the GPU.
    template<typename WriteGetter>
    void updateDescriptorSet(const size_t frame,
                             WriteGetter&& getWriteDescriptorSets) const
    {
      applyWriteDescriptorSets(getWriteDescriptorSets(m_descriptorSets[frame], frame));
    }

    [[nodiscard]] vk::DescriptorSetLayout getDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(size_t frame) const;

  protected:
    // Frees the sets straight to the allocator, which is shut down after.
    void destroyVulkanObjects() override;

  private:
    vk::raii::DescriptorSetLayout m_descriptorSetLayoutRAII = nullptr;
    vk::DescriptorSetLayout m_descriptorSetLayout = nullptr;

    std::vector<vk::DescriptorSet> m_descriptorSets;

    std::shared_ptr<DescriptorAllocator> m_descriptorAllocator;
    vk::DescriptorPool m_allocatorPool = nullptr;

    void applyWriteDescriptorSets(const vk::ArrayProxy<const vk::WriteDescriptorSet>& writes) const;

    void createDescriptorSetLayout(const std::vector<vk::DescriptorSetLayoutBinding>& layoutBindings);

    void allocateDescriptorSets(vk::DescriptorPool descriptorPool,
                                const void* allocationPNext);
  };

} // namespace vke

#endif //VKE_DESCRIPTORSET_H
