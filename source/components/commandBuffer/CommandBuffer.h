#ifndef VKE_COMMANDBUFFER_H
#define VKE_COMMANDBUFFER_H

#include "components/profiler/FrameStatistics.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string_view>
#include <vector>

namespace vke {

  class LogicalDevice;
  class Profiler;
  class SpanList;

  class CommandBuffer {
  public:
    CommandBuffer() = default;

    CommandBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                  vk::CommandPool commandPool,
                  std::string_view debugName = {});

    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;

    CommandBuffer(CommandBuffer&&) noexcept = default;
    CommandBuffer& operator=(CommandBuffer&&) noexcept = default;

    virtual ~CommandBuffer() = default;

    void setCurrentFrame(uint32_t currentFrame);

    // A template so a lambda with a large capture never allocates. Subclasses change what happens around the
    // callback through beginRecording and endRecording.
    template<typename RecordFunction>
    void record(RecordFunction&& recordFunction) const
    {
      m_commandCounts = {};
      m_drawTopology = vk::PrimitiveTopology::eTriangleList;
      beginRecording();
      recordFunction();
      endRecording();
      reportCommandCounts();
    }

    // The profiler that GpuProfileScopes in this buffer write timestamps for, and that each recording's command counts
    // are added to; nullptr for none. Not owned: whoever sets it keeps it alive while this buffer records.
    void setProfiler(Profiler* profiler);

    [[nodiscard]] Profiler* getProfiler() const;

    // The list this buffer's GPU spans are recorded into until another buffer executes it; null when they go into the
    // frame's own.
    [[nodiscard]] virtual SpanList* getSpanList() const;

    // Draws, dispatches and traces recorded since the last record() began, those of executed buffers included.
    [[nodiscard]] const CommandCounts& getCommandCounts() const;

    // The topology of the bound graphics pipeline, which decides how many triangles later draws count;
    // GraphicsPipeline::bind sets it.
    void setDrawTopology(vk::PrimitiveTopology topology) const;

    // Opens and closes a region in the debugger's view of this buffer; no-ops without VK_EXT_debug_utils.
    void beginDebugLabel(const char* name) const;

    void endDebugLabel() const;

    void writeTimestamp(vk::PipelineStageFlags2 stage,
                        vk::QueryPool queryPool,
                        uint32_t query) const;

    // Runs the commands recorded into a secondary buffer, whose current frame is this one's, and takes over its command
    // counts and GPU spans. Outside a render pass; what was bound and set here before is lost.
    void executeCommands(const CommandBuffer& secondary) const;

    void resetCommandBuffer() const;

    [[nodiscard]] vk::CommandBuffer getCommandBuffer() const;

    void setViewport(const vk::Viewport& viewport) const;

    void setScissor(const vk::Rect2D& scissor) const;

    void beginRendering(const vk::RenderingInfo& renderingInfo) const;

    void endRendering() const;

    void bindPipeline(vk::PipelineBindPoint pipelineBindPoint,
                      const vk::Pipeline& pipeline) const;

    void bindDescriptorSets(vk::PipelineBindPoint pipelineBindPoint,
                            const vk::PipelineLayout& pipelineLayout,
                            uint32_t firstSet,
                            const vk::ArrayProxy<const vk::DescriptorSet>& descriptorSets) const;

    void dispatch(uint32_t groupCountX,
                  uint32_t groupCountY,
                  uint32_t groupCountZ) const;

    void bindVertexBuffers(uint32_t firstBinding,
                           const vk::ArrayProxy<const vk::Buffer>& buffers,
                           const vk::ArrayProxy<const vk::DeviceSize>& offsets) const;

    void bindIndexBuffer(const vk::Buffer& buffer,
                         vk::DeviceSize offset,
                         vk::IndexType indexType) const;

    void draw(uint32_t vertexCount,
              uint32_t instanceCount,
              uint32_t firstVertex,
              uint32_t firstInstance) const;

    // The instance count is on the GPU, so it adds draws but no instances or triangles to the counts
    void drawIndirect(const vk::Buffer& buffer,
                      vk::DeviceSize offset,
                      uint32_t drawCount,
                      uint32_t stride) const;

    void drawIndexed(uint32_t indexCount,
                     uint32_t instanceCount,
                     uint32_t firstIndex,
                     int32_t vertexOffset,
                     uint32_t firstInstance) const;

    template<typename T>
    void pushConstants(const vk::PipelineLayout& layout,
                       vk::ShaderStageFlags stageFlags,
                       uint32_t offset,
                       const T& data) const;

    void pipelineBarrier(const vk::DependencyInfo& dependencyInfo) const;

    void clearAttachments(const vk::ArrayProxy<const vk::ClearAttachment>& clearAttachments,
                          const vk::ArrayProxy<const vk::ClearRect>& clearRects) const;

    void copyImageToBuffer(const vk::Image& srcImage,
                           vk::ImageLayout srcImageLayout,
                           const vk::Buffer& dstBuffer,
                           const vk::ArrayProxy<const vk::BufferImageCopy>& regions) const;

    void copyBufferToImage(const vk::Buffer& srcBuffer,
                           const vk::Image& dstImage,
                           vk::ImageLayout dstImageLayout,
                           const vk::ArrayProxy<const vk::BufferImageCopy>& regions) const;

    void blitImage(const vk::Image& srcImage,
                   vk::ImageLayout srcImageLayout,
                   const vk::Image& dstImage,
                   vk::ImageLayout dstImageLayout,
                   const vk::ArrayProxy<const vk::ImageBlit>& regions,
                   vk::Filter filter) const;

    void clearColorImage(const vk::Image& image,
                         vk::ImageLayout imageLayout,
                         const vk::ClearColorValue& color,
                         const vk::ArrayProxy<const vk::ImageSubresourceRange>& ranges) const;

    void copyBuffer(const vk::Buffer& srcBuffer,
                    const vk::Buffer& dstBuffer,
                    const vk::ArrayProxy<const vk::BufferCopy>& regions) const;

    // Outside a render pass. size must be a multiple of 4 and at most 65536.
    void updateBuffer(const vk::Buffer& dstBuffer,
                      vk::DeviceSize offset,
                      vk::DeviceSize size,
                      const void* data) const;

    void buildAccelerationStructure(const vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                                    const vk::AccelerationStructureBuildRangeInfoKHR* buildRangeInfo) const;

    // Builds that may run at once, each with the ranges of its geometries
    void buildAccelerationStructures(vk::ArrayProxy<const vk::AccelerationStructureBuildGeometryInfoKHR> builds,
                                     vk::ArrayProxy<const vk::AccelerationStructureBuildRangeInfoKHR* const> ranges) const;

    // Writes the size a compacted copy of a built acceleration structure needs into the pool's query, which it resets.
    // The build must allow compaction and be made visible to acceleration structure reads in the build stage.
    void writeCompactedSize(vk::AccelerationStructureKHR accelerationStructure,
                            vk::QueryPool queryPool,
                            uint32_t query) const;

    void copyAccelerationStructure(const vk::CopyAccelerationStructureInfoKHR& copyInfo) const;

    void traceRays(const vk::StridedDeviceAddressRegionKHR& raygenShaderBindingTable,
                   const vk::StridedDeviceAddressRegionKHR& missShaderBindingTable,
                   const vk::StridedDeviceAddressRegionKHR& hitShaderBindingTable,
                   const vk::StridedDeviceAddressRegionKHR& callableShaderBindingTable,
                   uint32_t width,
                   uint32_t height,
                   uint32_t depth) const;

    void copyImage(const vk::Image& srcImage,
                   vk::ImageLayout srcImageLayout,
                   const vk::Image& dstImage,
                   vk::ImageLayout dstImageLayout,
                   const vk::ArrayProxy<const vk::ImageCopy>& regions) const;

    friend class ImGuiInstance;

  protected:
    std::vector<vk::raii::CommandBuffer> m_commandBuffers;

    uint32_t m_currentFrame = 0;

    Profiler* m_profiler = nullptr;

    bool m_debugLabels = false;

    mutable CommandCounts m_commandCounts;

    mutable vk::PrimitiveTopology m_drawTopology = vk::PrimitiveTopology::eTriangleList;

    // Names every frame's buffer in captures; nothing for an empty name
    void setDebugNames(const LogicalDevice& logicalDevice,
                       std::string_view debugName);

    virtual void reportCommandCounts() const;

    virtual void beginRecording() const;

    virtual void endRecording() const;

    virtual void allocateCommandBuffers(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                        vk::CommandPool commandPool);
  };

  template<typename T>
  void CommandBuffer::pushConstants(const vk::PipelineLayout& layout,
                                    const vk::ShaderStageFlags stageFlags,
                                    const uint32_t offset,
                                    const T& data) const
  {
    m_commandBuffers[m_currentFrame].pushConstants<T>(layout, stageFlags, offset, data);
  }
} // namespace vke

#endif //VKE_COMMANDBUFFER_H