#include "CommandBuffer.h"
#include "DrawTriangles.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/profiler/Profiler.h"
#include <string>

namespace vke {
  CommandBuffer::CommandBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const vk::CommandPool commandPool,
                               const std::string_view debugName)
  {
    CommandBuffer::allocateCommandBuffers(logicalDevice, commandPool);

    setDebugNames(*logicalDevice, debugName);
  }

  void CommandBuffer::setDebugNames(const LogicalDevice& logicalDevice,
                                    const std::string_view debugName)
  {
    m_debugLabels = logicalDevice.debugUtilsEnabled();

    if (m_debugLabels && !debugName.empty())
    {
      for (size_t i = 0; i < m_commandBuffers.size(); ++i)
      {
        logicalDevice.setObjectName(*m_commandBuffers[i], std::string(debugName) + " " + std::to_string(i));
      }
    }
  }

  void CommandBuffer::beginDebugLabel(const char* name) const
  {
    if (m_debugLabels)
    {
      const vk::DebugUtilsLabelEXT label {
        .pLabelName = name
      };

      m_commandBuffers[m_currentFrame].beginDebugUtilsLabelEXT(label);
    }
  }

  void CommandBuffer::endDebugLabel() const
  {
    if (m_debugLabels)
    {
      m_commandBuffers[m_currentFrame].endDebugUtilsLabelEXT();
    }
  }

  void CommandBuffer::setCurrentFrame(const uint32_t currentFrame)
  {
    m_currentFrame = currentFrame;
  }

  void CommandBuffer::setProfiler(Profiler* profiler)
  {
    m_profiler = profiler;
  }

  Profiler* CommandBuffer::getProfiler() const
  {
    return m_profiler;
  }

  SpanList* CommandBuffer::getSpanList() const
  {
    return nullptr;
  }

  const CommandCounts& CommandBuffer::getCommandCounts() const
  {
    return m_commandCounts;
  }

  void CommandBuffer::setDrawTopology(const vk::PrimitiveTopology topology) const
  {
    m_drawTopology = topology;
  }

  void CommandBuffer::writeTimestamp(const vk::PipelineStageFlags2 stage,
                                     const vk::QueryPool queryPool,
                                     const uint32_t query) const
  {
    m_commandBuffers[m_currentFrame].writeTimestamp2(stage, queryPool, query);
  }

  void CommandBuffer::reportCommandCounts() const
  {
    if (m_profiler)
    {
      m_profiler->addCommandCounts(m_commandCounts);
    }
  }

  void CommandBuffer::beginRecording() const
  {
    constexpr vk::CommandBufferBeginInfo beginInfo {};

    m_commandBuffers[m_currentFrame].begin(beginInfo);
  }

  void CommandBuffer::endRecording() const
  {
    m_commandBuffers[m_currentFrame].end();
  }

  void CommandBuffer::executeCommands(const CommandBuffer& secondary) const
  {
    m_commandBuffers[m_currentFrame].executeCommands(secondary.getCommandBuffer());

    m_commandCounts += secondary.getCommandCounts();

    if (const SpanList* const spans = secondary.getSpanList(); m_profiler && spans)
    {
      m_profiler->addGpuSpans(*spans);
    }
  }

  void CommandBuffer::resetCommandBuffer() const
  {
    m_commandBuffers[m_currentFrame].reset();
  }

  vk::CommandBuffer CommandBuffer::getCommandBuffer() const
  {
    return *m_commandBuffers[m_currentFrame];
  }

  void CommandBuffer::setViewport(const vk::Viewport& viewport) const
  {
    m_commandBuffers[m_currentFrame].setViewport(0, { viewport });
  }

  void CommandBuffer::setScissor(const vk::Rect2D& scissor) const
  {
    m_commandBuffers[m_currentFrame].setScissor(0, { scissor });
  }

  void CommandBuffer::beginRendering(const vk::RenderingInfo& renderingInfo) const
  {
    m_commandBuffers[m_currentFrame].beginRendering(renderingInfo);
  }

  void CommandBuffer::endRendering() const
  {
    m_commandBuffers[m_currentFrame].endRendering();
  }

  void CommandBuffer::bindPipeline(const vk::PipelineBindPoint pipelineBindPoint,
                                   const vk::Pipeline& pipeline) const
  {
    m_commandBuffers[m_currentFrame].bindPipeline(pipelineBindPoint, pipeline);
  }

  void CommandBuffer::bindDescriptorSets(const vk::PipelineBindPoint pipelineBindPoint,
                                         const vk::PipelineLayout& pipelineLayout,
                                         const uint32_t firstSet,
                                         const vk::ArrayProxy<const vk::DescriptorSet>& descriptorSets) const
  {
    m_commandBuffers[m_currentFrame].bindDescriptorSets(
      pipelineBindPoint,
      pipelineLayout,
      firstSet,
      descriptorSets,
      {}
    );
  }

  void CommandBuffer::dispatch(const uint32_t groupCountX,
                               const uint32_t groupCountY,
                               const uint32_t groupCountZ) const
  {
    m_commandBuffers[m_currentFrame].dispatch(groupCountX, groupCountY, groupCountZ);

    m_commandCounts.dispatches++;
  }

  void CommandBuffer::bindVertexBuffers(const uint32_t firstBinding,
                                        const vk::ArrayProxy<const vk::Buffer>& buffers,
                                        const vk::ArrayProxy<const vk::DeviceSize>& offsets) const
  {
    m_commandBuffers[m_currentFrame].bindVertexBuffers(firstBinding, buffers, offsets);
  }

  void CommandBuffer::bindIndexBuffer(const vk::Buffer& buffer,
                                      const vk::DeviceSize offset,
                                      const vk::IndexType indexType) const
  {
    m_commandBuffers[m_currentFrame].bindIndexBuffer(buffer, offset, indexType);
  }

  void CommandBuffer::draw(const uint32_t vertexCount,
                           const uint32_t instanceCount,
                           const uint32_t firstVertex,
                           const uint32_t firstInstance) const
  {
    m_commandBuffers[m_currentFrame].draw(vertexCount, instanceCount, firstVertex, firstInstance);

    m_commandCounts.drawCalls++;
    m_commandCounts.instances += instanceCount;
    m_commandCounts.triangles += trianglesPerInstance(m_drawTopology, vertexCount) * instanceCount;
  }

  void CommandBuffer::drawIndirect(const vk::Buffer& buffer,
                                   const vk::DeviceSize offset,
                                   const uint32_t drawCount,
                                   const uint32_t stride) const
  {
    m_commandBuffers[m_currentFrame].drawIndirect(buffer, offset, drawCount, stride);

    m_commandCounts.drawCalls += drawCount;
  }

  void CommandBuffer::drawIndexed(const uint32_t indexCount,
                                  const uint32_t instanceCount,
                                  const uint32_t firstIndex,
                                  const int32_t vertexOffset,
                                  const uint32_t firstInstance) const
  {
    m_commandBuffers[m_currentFrame].drawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);

    m_commandCounts.drawCalls++;
    m_commandCounts.instances += instanceCount;
    m_commandCounts.triangles += trianglesPerInstance(m_drawTopology, indexCount) * instanceCount;
  }

  void CommandBuffer::pipelineBarrier(const vk::DependencyInfo& dependencyInfo) const
  {
    m_commandBuffers[m_currentFrame].pipelineBarrier2(dependencyInfo);
  }

  void CommandBuffer::clearAttachments(const vk::ArrayProxy<const vk::ClearAttachment>& clearAttachments,
                                       const vk::ArrayProxy<const vk::ClearRect>& clearRects) const
  {
    m_commandBuffers[m_currentFrame].clearAttachments(clearAttachments, clearRects);
  }

  void CommandBuffer::copyImageToBuffer(const vk::Image& srcImage,
                                        const vk::ImageLayout srcImageLayout,
                                        const vk::Buffer& dstBuffer,
                                        const vk::ArrayProxy<const vk::BufferImageCopy>& regions) const
  {
    m_commandBuffers[m_currentFrame].copyImageToBuffer(srcImage, srcImageLayout, dstBuffer, regions);
  }

  void CommandBuffer::copyBufferToImage(const vk::Buffer& srcBuffer,
                                        const vk::Image& dstImage,
                                        const vk::ImageLayout dstImageLayout,
                                        const vk::ArrayProxy<const vk::BufferImageCopy>& regions) const
  {
    m_commandBuffers[m_currentFrame].copyBufferToImage(srcBuffer, dstImage, dstImageLayout, regions);
  }

  void CommandBuffer::blitImage(const vk::Image& srcImage,
                                const vk::ImageLayout srcImageLayout,
                                const vk::Image& dstImage,
                                const vk::ImageLayout dstImageLayout,
                                const vk::ArrayProxy<const vk::ImageBlit>& regions,
                                const vk::Filter filter) const
  {
    m_commandBuffers[m_currentFrame].blitImage(srcImage, srcImageLayout, dstImage, dstImageLayout, regions, filter);
  }

  void CommandBuffer::clearColorImage(const vk::Image& image,
                                      const vk::ImageLayout imageLayout,
                                      const vk::ClearColorValue& color,
                                      const vk::ArrayProxy<const vk::ImageSubresourceRange>& ranges) const
  {
    m_commandBuffers[m_currentFrame].clearColorImage(image, imageLayout, color, ranges);
  }

  void CommandBuffer::copyBuffer(const vk::Buffer& srcBuffer,
                                 const vk::Buffer& dstBuffer,
                                 const vk::ArrayProxy<const vk::BufferCopy>& regions) const
  {
    m_commandBuffers[m_currentFrame].copyBuffer(srcBuffer, dstBuffer, regions);
  }

  void CommandBuffer::updateBuffer(const vk::Buffer& dstBuffer,
                                   const vk::DeviceSize offset,
                                   const vk::DeviceSize size,
                                   const void* data) const
  {
    // The ArrayProxy overload, since older vulkan-hpp has no pointer-and-size one
    m_commandBuffers[m_currentFrame].updateBuffer<uint8_t>(
      dstBuffer, offset, vk::ArrayProxy<const uint8_t>(static_cast<uint32_t>(size), static_cast<const uint8_t*>(data)));
  }

  void CommandBuffer::buildAccelerationStructure(const vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                                                 const vk::AccelerationStructureBuildRangeInfoKHR* buildRangeInfo) const
  {
    m_commandBuffers[m_currentFrame].buildAccelerationStructuresKHR(
      buildGeometryInfo,
      buildRangeInfo
    );
  }

  void CommandBuffer::buildAccelerationStructures(
    const vk::ArrayProxy<const vk::AccelerationStructureBuildGeometryInfoKHR> builds,
    const vk::ArrayProxy<const vk::AccelerationStructureBuildRangeInfoKHR* const> ranges) const
  {
    m_commandBuffers[m_currentFrame].buildAccelerationStructuresKHR(builds, ranges);
  }

  void CommandBuffer::writeCompactedSize(const vk::AccelerationStructureKHR accelerationStructure,
                                         const vk::QueryPool queryPool,
                                         const uint32_t query) const
  {
    m_commandBuffers[m_currentFrame].resetQueryPool(queryPool, query, 1);

    m_commandBuffers[m_currentFrame].writeAccelerationStructuresPropertiesKHR(
      accelerationStructure,
      vk::QueryType::eAccelerationStructureCompactedSizeKHR,
      queryPool,
      query
    );
  }

  void CommandBuffer::copyAccelerationStructure(const vk::CopyAccelerationStructureInfoKHR& copyInfo) const
  {
    m_commandBuffers[m_currentFrame].copyAccelerationStructureKHR(copyInfo);
  }

  void CommandBuffer::traceRays(const vk::StridedDeviceAddressRegionKHR& raygenShaderBindingTable,
                                const vk::StridedDeviceAddressRegionKHR& missShaderBindingTable,
                                const vk::StridedDeviceAddressRegionKHR& hitShaderBindingTable,
                                const vk::StridedDeviceAddressRegionKHR& callableShaderBindingTable,
                                const uint32_t width,
                                const uint32_t height,
                                const uint32_t depth) const
  {
    m_commandBuffers[m_currentFrame].traceRaysKHR(
      raygenShaderBindingTable,
      missShaderBindingTable,
      hitShaderBindingTable,
      callableShaderBindingTable,
      width,
      height,
      depth
    );

    m_commandCounts.traceRays++;
  }

  void CommandBuffer::copyImage(const vk::Image& srcImage,
                                const vk::ImageLayout srcImageLayout,
                                const vk::Image& dstImage,
                                const vk::ImageLayout dstImageLayout,
                                const vk::ArrayProxy<const vk::ImageCopy>& regions) const
  {
    m_commandBuffers[m_currentFrame].copyImage(srcImage, srcImageLayout, dstImage, dstImageLayout, regions);
  }

  void CommandBuffer::allocateCommandBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                             const vk::CommandPool commandPool)
  {
    const vk::CommandBufferAllocateInfo allocInfo {
      .commandPool = commandPool,
      .level = vk::CommandBufferLevel::ePrimary,
      .commandBufferCount = logicalDevice->getMaxFramesInFlight()
    };

    logicalDevice->allocateCommandBuffers(allocInfo, m_commandBuffers);
  }

} // namespace vke