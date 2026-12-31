#include "VolumePalette.h"
#include "components/assets/textures/Texture2D.h"
#include "components/assets/textures/Texture2DArray.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "utilities/Buffers.h"
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

namespace vke {

  struct VolumePalette::Layers {
    std::vector<Texture2DArrayLayer> albedo;
    std::vector<Texture2DArrayLayer> specular;
    std::vector<float> scales;
  };

  namespace {

    constexpr glm::vec4 s_white { 1.0f };

    // The layers are copied texel by texel into arrays of colors
    void requireColor(const std::shared_ptr<Texture2D>& texture)
    {
      if (texture && texture->getContent() == TextureContent::data)
      {
        throw std::invalid_argument("A volume surface palette takes color textures, not data textures.");
      }
    }

  } // namespace

  VolumePalette::VolumePalette(const VolumePaletteContext& context,
                               const std::span<const VolumeMaterial> materials)
    : VolumePalette(context, [materials] {
        validateVolumePalette(materials);

        if (materials.empty())
        {
          throw std::invalid_argument("A volume surface palette needs at least one material.");
        }

        Layers layers;

        for (const VolumeMaterial& material : materials)
        {
          requireColor(material.albedo);
          requireColor(material.specular);

          layers.albedo.push_back({ .source = material.albedo, .fill = albedoFill(material) });
          layers.specular.push_back({ .source = material.specular, .fill = s_white });
          layers.scales.push_back(material.textureScale);
        }

        return layers;
      }())
  {
  }

  VolumePalette::VolumePalette(const VolumePaletteContext& context,
                               Layers&& layers)
    : DeviceObject(context.logicalDevice),
      m_albedo(std::make_shared<Texture2DArray>(context.logicalDevice, context.commandPool, layers.albedo,
                                                vk::SamplerAddressMode::eRepeat, context.jobPool.lock().get())),
      m_specular(std::make_shared<Texture2DArray>(context.logicalDevice, context.commandPool, layers.specular,
                                                  vk::SamplerAddressMode::eRepeat, context.jobPool.lock().get()))
  {
    createUniformBuffer(context.logicalDevice, layers.scales);

    m_descriptorSet = std::make_shared<DescriptorSet>(context.logicalDevice, context.descriptorAllocator, context.layout);

    writeDescriptorSet();
  }

  void VolumePalette::createUniformBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                          const std::span<const float> scales)
  {
    VolumePaletteData data {};
    data.materialCount = static_cast<uint32_t>(scales.size());

    for (size_t i = 0; i < scales.size(); i++)
    {
      data.textureScales[i] = glm::vec4(scales[i], 0.0f, 0.0f, 0.0f);
    }

    // Only the ray tracer reads the address, and the device enables buffer device addresses only with ray tracing
    const bool rayTracing = logicalDevice->getPhysicalDevice()->supportsRayTracing();
    const vk::BufferUsageFlags usage = rayTracing ? vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
                                                  : vk::BufferUsageFlagBits::eUniformBuffer;

    Buffers::createBuffer(logicalDevice, sizeof(VolumePaletteData), usage,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          m_buffer, m_bufferMemory);

    Buffers::doMappedMemoryOperation(m_bufferMemory, [&data](void* mapped) {
      std::memcpy(mapped, &data, sizeof(VolumePaletteData));
    });

    if (rayTracing)
    {
      m_dataAddress = logicalDevice->getBufferDeviceAddress(*m_buffer);
    }
  }

  void VolumePalette::writeDescriptorSet() const
  {
    const vk::DescriptorBufferInfo bufferInfo {
      .buffer = *m_buffer,
      .offset = 0,
      .range = sizeof(VolumePaletteData)
    };

    m_descriptorSet->updateDescriptorSets([this, &bufferInfo](const vk::DescriptorSet descriptorSet,
                                                              [[maybe_unused]] const size_t frame)
    {
      return std::array {
        m_albedo->getDescriptorSet(0, descriptorSet),
        m_specular->getDescriptorSet(1, descriptorSet),
        vk::WriteDescriptorSet {
          .dstSet = descriptorSet,
          .dstBinding = 2,
          .dstArrayElement = 0,
          .descriptorCount = 1,
          .descriptorType = vk::DescriptorType::eUniformBuffer,
          .pBufferInfo = &bufferInfo
        }
      };
    });
  }

  void VolumePalette::destroyVulkanObjects()
  {
    m_buffer.clear();
    m_bufferMemory.clear();
    m_dataAddress = 0;
  }

  VolumePalette::~VolumePalette()
  {
    if (!m_logicalDevice)
    {
      return;
    }

    // Frames in flight may still sample the arrays and read the buffer
    m_logicalDevice->retire(std::move(m_albedo));
    m_logicalDevice->retire(std::move(m_specular));
    // One item, so the buffer is destroyed before its memory is returned
    struct Retired {
      PooledMemory memory;
      vk::raii::Buffer buffer;
    };

    m_logicalDevice->retireHandles(Retired { .memory = std::move(m_bufferMemory), .buffer = std::move(m_buffer) });
  }

  std::shared_ptr<VolumePalette> VolumePalette::createDefault(const VolumePaletteContext& context)
  {
    Layers layers;

    for (const glm::vec3& color : s_defaultVolumeColors)
    {
      layers.albedo.push_back({ .source = nullptr, .fill = glm::vec4(color, 1.0f) });
      layers.specular.push_back({ .source = nullptr, .fill = s_white });
      layers.scales.push_back(1.0f);
    }

    return std::shared_ptr<VolumePalette>(new VolumePalette(context, std::move(layers)));
  }

  vk::DeviceAddress VolumePalette::getDataAddress() const
  {
    return m_dataAddress;
  }

  vk::DescriptorImageInfo VolumePalette::getAlbedoImageInfo() const
  {
    return m_albedo->getImageInfo();
  }

  vk::DescriptorImageInfo VolumePalette::getSpecularImageInfo() const
  {
    return m_specular->getImageInfo();
  }

  vk::DescriptorSet VolumePalette::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_descriptorSet->getDescriptorSet(currentFrame);
  }

} // namespace vke
