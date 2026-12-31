#ifndef VKE_SECONDARYCOMMANDBUFFER_H
#define VKE_SECONDARYCOMMANDBUFFER_H

#include "CommandBuffer.h"
#include "utilities/TimingSpans.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string_view>
#include <vector>

namespace vke {

  // A command buffer that CommandBuffer::executeCommands runs from another one, recorded outside render passes, which it
  // may begin and end itself. It has command pools of its own, one per frame in flight, and keeps its GPU spans and
  // command counts to itself until it is executed, so one thread can record it while others record other buffers.
  class SecondaryCommandBuffer final : public CommandBuffer {
  public:
    explicit SecondaryCommandBuffer(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                    std::string_view debugName = {});

    ~SecondaryCommandBuffer() override;

    SecondaryCommandBuffer(const SecondaryCommandBuffer&) = delete;
    SecondaryCommandBuffer& operator=(const SecondaryCommandBuffer&) = delete;
    SecondaryCommandBuffer(SecondaryCommandBuffer&&) = delete;
    SecondaryCommandBuffer& operator=(SecondaryCommandBuffer&&) = delete;

    [[nodiscard]] SpanList* getSpanList() const override;

  private:
    // Per frame in flight, each with that frame's buffer alone, so resetting one gives back all of its memory
    std::vector<vk::raii::CommandPool> m_commandPools;

    mutable SpanList m_spans;

    // Resets the frame's pool too, so the frame that last used it must have completed
    void beginRecording() const override;

    // Counted with the buffer that executes this one
    void reportCommandCounts() const override;
  };

} // namespace vke

#endif //VKE_SECONDARYCOMMANDBUFFER_H
