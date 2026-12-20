#include "SwordfernPipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/renderingManager/renderer3D/foliage/FoliageLayout.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace {

  using SwordfernPushConstant = vke::swordfern::PushConstant;
  using SwordfernGeneratorPushConstant = vke::swordfern::GeneratorPushConstant;

  SwordfernPushConstant makePushConstant(const vke::Swordfern& fern,
                                         const float time)
  {
    return {
      .model = glm::translate(glm::mat4(1.0f), fern.position),
      .frondLength = fern.frondLength,
      .pitch = fern.pitch,
      .bendStrength = fern.bendStrength,
      .time = time
    };
  }

}

namespace vke {

  SwordfernPipeline::SwordfernPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                       const vk::raii::CommandPool& commandPool,
                                       const vk::DescriptorPool descriptorPool,
                                       const std::shared_ptr<DescriptorSet>& lightingDescriptorSet,
                                       const vk::DescriptorSetLayout velocityDescriptorSetLayout)
    : FoliagePipeline(logicalDevice, commandPool, descriptorPool, lightingDescriptorSet, velocityDescriptorSetLayout, {
        .vertexShader = "assets/shaders/foliage/Swordfern.vert.spv",
        .generatorShader = "assets/shaders/foliage/Swordfern.comp.spv",
        .texturePath = "assets/foliage/swordfern.png",
        .pushConstantSize = sizeof(SwordfernPushConstant),
        .generatorPushConstantSize = sizeof(SwordfernGeneratorPushConstant),
        .velocityVertexShader = "assets/shaders/foliage/VelocitySwordfern.vert.spv",
        .velocityPushConstantSize = sizeof(swordfern::VelocityPushConstant)
      })
  {}

  void SwordfernPipeline::render(const RenderInfo* renderInfo,
                                 const std::span<const Swordfern> ferns,
                                 const float time) const
  {
    if (ferns.empty())
    {
      return;
    }

    beginRendering(renderInfo);

    for (const Swordfern& fern : ferns)
    {
      if (swordfern::isEmpty(fern))
      {
        continue;
      }

      pushConstants<SwordfernPushConstant>(renderInfo->commandBuffer, vk::ShaderStageFlagBits::eVertex, 0,
                                           makePushConstant(fern, time));

      renderInfo->commandBuffer->draw(swordfern::stripVertexCount(fern), static_cast<uint32_t>(fern.frondCount), 0, 0);
    }
  }

  void SwordfernPipeline::renderVelocity(const RenderInfo* renderInfo,
                                         const std::span<const Swordfern> ferns,
                                         const vk::DescriptorSet velocityDescriptorSet,
                                         const float time,
                                         const float previousTime) const
  {
    if (ferns.empty())
    {
      return;
    }

    beginVelocityRendering(renderInfo, velocityDescriptorSet);

    for (const Swordfern& fern : ferns)
    {
      if (swordfern::isEmpty(fern))
      {
        continue;
      }

      getVelocityPipeline().pushConstants<swordfern::VelocityPushConstant>(
        renderInfo->commandBuffer, vk::ShaderStageFlagBits::eVertex, 0,
        { .fern = makePushConstant(fern, time), .previousTime = previousTime });

      renderInfo->commandBuffer->draw(swordfern::stripVertexCount(fern), static_cast<uint32_t>(fern.frondCount), 0, 0);
    }
  }

  void SwordfernPipeline::generate(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   const std::span<const Swordfern> ferns,
                                   const std::span<const FoliageGeometryRange> ranges,
                                   const float time,
                                   const vk::DeviceAddress vertices) const
  {
    assert(ferns.size() == ranges.size());

    for (size_t i = 0; i < ferns.size(); ++i)
    {
      if (ranges[i].vertexCount == 0)
      {
        continue;
      }

      const SwordfernGeneratorPushConstant pushConstant {
        .vertices = vertices,
        .firstVertex = ranges[i].firstVertex,
        .vertexCount = ranges[i].vertexCount,
        .fern = makePushConstant(ferns[i], time)
      };

      getGenerator().generate(commandBuffer, pushConstant, ranges[i].vertexCount);
    }
  }

} // namespace vke
