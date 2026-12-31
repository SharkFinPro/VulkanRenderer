#include "FogPipeline.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/renderingManager/Fog.h"
#include "components/renderingManager/FogTarget.h"
#include "utilities/ComputeDispatch.h"
#include <memory>
#include <stdexcept>
#include <utility>

namespace vke {

  namespace {

    constexpr vk::PipelineStageFlags2 computeStage = vk::PipelineStageFlagBits2::eComputeShader;
    constexpr vk::PipelineStageFlags2 fragmentStage = vk::PipelineStageFlagBits2::eFragmentShader;
    constexpr vk::AccessFlags2 storageRead = vk::AccessFlagBits2::eShaderStorageRead;
    constexpr vk::AccessFlags2 storageWrite = vk::AccessFlagBits2::eShaderStorageWrite;
    constexpr vk::AccessFlags2 sampledRead = vk::AccessFlagBits2::eShaderSampledRead;

    struct Scope {
      vk::PipelineStageFlags2 stage;
      vk::AccessFlags2 access;
      vk::ImageLayout layout;
    };

    [[nodiscard]] vk::ImageMemoryBarrier2 imageBarrier(const vk::Image image,
                                                       const Scope& from,
                                                       const Scope& to)
    {
      return {
        .srcStageMask = from.stage,
        .srcAccessMask = from.access,
        .dstStageMask = to.stage,
        .dstAccessMask = to.access,
        .oldLayout = from.layout,
        .newLayout = to.layout,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = {
          .aspectMask = vk::ImageAspectFlagBits::eColor,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };
    }

    void barrier(const CommandBuffer& commandBuffer,
                 const vk::ArrayProxy<const vk::ImageMemoryBarrier2>& images)
    {
      commandBuffer.pipelineBarrier({
        .imageMemoryBarrierCount = images.size(),
        .pImageMemoryBarriers = images.data()
      });
    }

    constexpr vk::ImageLayout general = vk::ImageLayout::eGeneral;
    constexpr vk::ImageLayout sampled = vk::ImageLayout::eShaderReadOnlyOptimal;

    // The volumes' contents are rewritten each frame, so their old contents are discarded, after the previous frame's
    // reads of them
    void beginVolumes(const CommandBuffer& commandBuffer,
                      const FogTarget& target)
    {
      const Scope integratedBefore { computeStage | fragmentStage, {}, vk::ImageLayout::eUndefined };
      const Scope scatteringBefore { computeStage, {}, vk::ImageLayout::eUndefined };
      const Scope write { computeStage, storageWrite, general };

      barrier(commandBuffer, { imageBarrier(target.getScatteringImage(), scatteringBefore, write),
                               imageBarrier(target.getIntegratedImage(), integratedBefore, write) });
    }

  } // namespace

  FogPipeline::Pass::Pass(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          std::vector<vk::DescriptorSetLayout> layouts,
                          const char* shader,
                          const char* debugName,
                          const vk::SpecializationInfo* specializationInfo)
  {
    const ComputePipelineOptions options {
      .shaders { .computeShader = shader },
      .specializationInfo = specializationInfo,
      .descriptorSetLayouts = std::move(layouts)
    };

    ComputePipeline::createPipeline(logicalDevice, options);

    setDebugName(*logicalDevice, debugName);
  }

  void FogPipeline::Pass::bind(const CommandBuffer& commandBuffer,
                               const vk::ArrayProxy<const vk::DescriptorSet>& sets) const
  {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, m_pipeline);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, m_pipelineLayout, 0, sets);
  }

  FogPipeline::FogPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                           const vk::DescriptorSetLayout fogDescriptorSetLayout,
                           const vk::DescriptorSetLayout lightingDescriptorSetLayout,
                           const vk::DescriptorSetLayout rayTracingDescriptorSetLayout)
    : m_logicalDevice(logicalDevice),
      m_fogLayout(fogDescriptorSetLayout),
      m_lightingLayout(lightingDescriptorSetLayout),
      m_rayTracingLayout(rayTracingDescriptorSetLayout),
      m_inject(logicalDevice, { fogDescriptorSetLayout, lightingDescriptorSetLayout },
               "assets/shaders/post/FogInject.comp.spv", "fogInject"),
      m_integrate(logicalDevice, { fogDescriptorSetLayout }, "assets/shaders/post/FogIntegrate.comp.spv",
                  "fogIntegrate")
  {
  }

  void FogPipeline::prepareTraced(const bool alphaCutouts)
  {
    auto& pass = m_tracedInject[alphaCutouts ? 1 : 0];

    if (!pass)
    {
      // constant_id 0 of the shader, hasAlphaCutouts
      const vk::Bool32 value = alphaCutouts;
      constexpr vk::SpecializationMapEntry entry { .constantID = 0, .offset = 0, .size = sizeof(vk::Bool32) };

      const vk::SpecializationInfo specialization {
        .mapEntryCount = 1,
        .pMapEntries = &entry,
        .dataSize = sizeof(value),
        .pData = &value
      };

      pass = std::make_unique<Pass>(
        m_logicalDevice, std::vector { m_rayTracingLayout, m_lightingLayout, m_fogLayout },
        "assets/shaders/post/FogInjectTraced.comp.spv", alphaCutouts ? "fogInjectTracedCutouts" : "fogInjectTraced",
        &specialization);
    }
  }

  void FogPipeline::record(const FogRecordInfo& info) const
  {
    const CommandBuffer& commandBuffer = *info.commandBuffer;
    const FogTarget& target = info.target;
    const vk::DescriptorSet fogSet = target.getDescriptorSet(info.currentFrame);
    const FogGrid grid = target.getGrid();
    const uint32_t columnsX = dispatchGroupCount(grid.width, s_fogGroupSize);
    const uint32_t columnsY = dispatchGroupCount(grid.height, s_fogGroupSize);

    beginVolumes(commandBuffer, target);

    if (info.rayTracingSet)
    {
      const std::unique_ptr<Pass>& tracedInject = m_tracedInject[info.alphaCutouts ? 1 : 0];

      if (!tracedInject)
      {
        throw std::logic_error("FogPipeline::record: the traced inject pass was not prepared");
      }

      tracedInject->bind(commandBuffer, { info.rayTracingSet, info.lightingSet, fogSet });
    }
    else
    {
      m_inject.bind(commandBuffer, { fogSet, info.lightingSet });
    }

    commandBuffer.dispatch(columnsX, columnsY, grid.slices);

    barrier(commandBuffer, imageBarrier(target.getScatteringImage(), { computeStage, storageWrite, general },
                                        { computeStage, storageRead, general }));

    m_integrate.bind(commandBuffer, { fogSet });

    commandBuffer.dispatch(columnsX, columnsY, 1);

    barrier(commandBuffer, imageBarrier(target.getIntegratedImage(), { computeStage, storageWrite, general },
                                        { fragmentStage, sampledRead, sampled }));
  }

} // namespace vke
