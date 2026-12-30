#ifndef VKE_MATERIAL_H
#define VKE_MATERIAL_H

#include "components/logicalDevice/DeviceObject.h"
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  class DescriptorAllocator;
  class DescriptorSet;
  class LogicalDevice;
  class Texture;

  // A texture and specular map with the descriptor set (the material set, set 1 of the object pipelines) that binds
  // them. Render objects with the same textures share one, so drawing them in a row needs one set bind.
  class Material final : public DeviceObject {
  public:
    Material(const std::shared_ptr<LogicalDevice>& logicalDevice,
             const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
             vk::DescriptorSetLayout descriptorSetLayout,
             std::shared_ptr<Texture> texture,
             std::shared_ptr<Texture> specularMap);

    ~Material() override;

    [[nodiscard]] const std::shared_ptr<Texture>& getTexture() const;

    [[nodiscard]] const std::shared_ptr<Texture>& getSpecularMap() const;

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame) const;

    // Writes the frame's descriptor set again if a texture has had another image since it was last written. Before the
    // frame binds it.
    void refreshDescriptorSet(uint32_t currentFrame);

  protected:
    // Owns no Vulkan object itself: the descriptor set and the textures are shut down on their own.
    void destroyVulkanObjects() override {}

  private:
    std::shared_ptr<DescriptorSet> m_descriptorSet;

    std::shared_ptr<Texture> m_texture;
    std::shared_ptr<Texture> m_specularMap;

    // Texture::getImageVersion of both when a frame slot's set was written
    struct WrittenVersions {
      uint32_t texture = 0;
      uint32_t specularMap = 0;

      bool operator==(const WrittenVersions&) const = default;
    };

    std::vector<WrittenVersions> m_writtenVersions;

    [[nodiscard]] WrittenVersions currentVersions() const;

    [[nodiscard]] std::array<vk::WriteDescriptorSet, 2> getWrites(vk::DescriptorSet descriptorSet) const;
  };

} // namespace vke

#endif //VKE_MATERIAL_H
