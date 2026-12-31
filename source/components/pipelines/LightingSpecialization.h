#ifndef VKE_LIGHTINGSPECIALIZATION_H
#define VKE_LIGHTINGSPECIALIZATION_H

#include "utilities/LightingSpace.h"
#include <vulkan/vulkan.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vke {

  // A stage's specialization constants and constant 16, lightsInLinearSpace (shaders/common/SceneColor.glsl), which
  // every pipeline sets. Shaders without it ignore it. Must outlive the creation of the pipeline.
  class LightingSpecialization {
  public:
    // base: the stage's other constants, which may be null and must not include id 16
    LightingSpecialization(const vk::SpecializationInfo* base,
                           const LightingSpace space)
    {
      if (base)
      {
        m_entries.assign(base->pMapEntries, base->pMapEntries + base->mapEntryCount);
        m_data.resize(base->dataSize);
        std::memcpy(m_data.data(), base->pData, base->dataSize);
      }

      append(space == LightingSpace::linear ? vk::True : vk::False);

      m_info.mapEntryCount = static_cast<uint32_t>(m_entries.size());
      m_info.pMapEntries = m_entries.data();
      m_info.dataSize = m_data.size();
      m_info.pData = m_data.data();
    }

    // The info points into the object
    LightingSpecialization(const LightingSpecialization&) = delete;
    LightingSpecialization& operator=(const LightingSpecialization&) = delete;

    [[nodiscard]] const vk::SpecializationInfo* get() const
    {
      return &m_info;
    }

    void applyTo(std::vector<vk::PipelineShaderStageCreateInfo>& stages) const
    {
      for (auto& stage : stages)
      {
        stage.pSpecializationInfo = &m_info;
      }
    }

  private:
    std::vector<vk::SpecializationMapEntry> m_entries;
    std::vector<std::byte> m_data;
    vk::SpecializationInfo m_info;

    void append(const vk::Bool32 value)
    {
      const size_t offset = m_data.size();
      m_data.resize(offset + sizeof(value));
      std::memcpy(m_data.data() + offset, &value, sizeof(value));

      m_entries.push_back({ .constantID = 16, .offset = static_cast<uint32_t>(offset), .size = sizeof(value) });
    }
  };

} // namespace vke

#endif //VKE_LIGHTINGSPECIALIZATION_H
