#include "Material.h"
#include "components/assets/textures/Texture.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include <cstddef>
#include <utility>

namespace vke {

  Material::Material(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                     const vk::DescriptorSetLayout descriptorSetLayout,
                     std::shared_ptr<Texture> texture,
                     std::shared_ptr<Texture> specularMap)
    : DeviceObject(logicalDevice, ResourceKind::material),
      m_descriptorSet(std::make_shared<DescriptorSet>(logicalDevice, descriptorAllocator, descriptorSetLayout)),
      m_texture(std::move(texture)),
      m_specularMap(std::move(specularMap))
  {
    m_descriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, [[maybe_unused]] const size_t frame)
    {
      return getWrites(descriptorSet);
    });

    m_writtenVersions.assign(logicalDevice->getMaxFramesInFlight(), currentVersions());
  }

  Material::~Material()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    // Frames in flight may still sample the textures.
    m_logicalDevice->retire(std::move(m_texture));
    m_logicalDevice->retire(std::move(m_specularMap));
  }

  void Material::refreshDescriptorSet(const uint32_t currentFrame)
  {
    const WrittenVersions versions = currentVersions();

    if (m_writtenVersions[currentFrame] == versions)
    {
      return;
    }

    m_writtenVersions[currentFrame] = versions;

    // Only this frame's: the others may still be in use
    m_descriptorSet->updateDescriptorSet(currentFrame, [this](const vk::DescriptorSet descriptorSet, size_t)
    {
      return getWrites(descriptorSet);
    });
  }

  Material::WrittenVersions Material::currentVersions() const
  {
    return { .texture = m_texture->getImageVersion(), .specularMap = m_specularMap->getImageVersion() };
  }

  std::array<vk::WriteDescriptorSet, 2> Material::getWrites(const vk::DescriptorSet descriptorSet) const
  {
    return {
      m_texture->getDescriptorSet(0, descriptorSet),
      m_specularMap->getDescriptorSet(1, descriptorSet)
    };
  }

  const std::shared_ptr<Texture>& Material::getTexture() const
  {
    return m_texture;
  }

  const std::shared_ptr<Texture>& Material::getSpecularMap() const
  {
    return m_specularMap;
  }

  vk::DescriptorSet Material::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_descriptorSet->getDescriptorSet(currentFrame);
  }

} // namespace vke
