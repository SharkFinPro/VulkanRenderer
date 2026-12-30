#ifndef VKE_PROFILER_H
#define VKE_PROFILER_H

#include "FrameStatistics.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "utilities/TimingSpans.h"
#include <vulkan/vulkan_raii.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;

  // Identifies an open span; returned by Profiler::beginCpuSpan. A default one closes nothing.
  struct ProfileSpanId {
    uint64_t frameNumber = 0;
    uint32_t index = 0;
  };

  // Times each frame's CPU stages and GPU passes and gathers its command, resource and memory statistics. The engine
  // drives it from VulkanEngine::render(); an application reads getFrameStatistics() and may time its own work with
  // CpuProfileScope. See docs/architecture/profiling.md.
  class Profiler final : public DeviceObject {
  public:
    // GPU spans one frame can time; the ones after them are not timed. Each rendered view adds about seven
    // and each point or spot light shadow map one, so this covers the most shadow maps of both types (256 each) and
    // dozens of views.
    static constexpr uint32_t maxGpuSpansPerFrame = 1024;

    explicit Profiler(std::shared_ptr<LogicalDevice> logicalDevice);

    // The latest frame the GPU has finished; frameNumber 0 until the first one is.
    [[nodiscard]] const FrameStatistics& getFrameStatistics() const;

    // Opens a CPU span in the current frame, nested in the innermost open one; between render() calls that is the
    // frame's "Application" span. name is not copied: pass a string literal. Spans opened before the first render()
    // are not timed. A span still open when the next render() starts is closed then.
    ProfileSpanId beginCpuSpan(std::string_view name,
                               bool wait = false);

    // Does nothing for a span of an earlier frame, or one that is not the innermost open span.
    void endCpuSpan(ProfileSpanId span);

  protected:
    void destroyVulkanObjects() override;

  private:
    using Clock = std::chrono::steady_clock;

    struct GpuSpanRecord {
      std::string_view name;
      uint32_t depth = 0;
      uint32_t parent = TimingSpan::noParent;
    };

    // Everything gathered for one frame until it is published.
    struct FrameRecord {
      uint64_t frameNumber = 0;
      Clock::time_point start;
      double frameMilliseconds = 0.0;
      std::vector<TimingSpan> cpuSpans;
      // Span i uses the queries 2i and 2i + 1 of the frame's slot's pool
      std::vector<GpuSpanRecord> gpuSpans;
      CommandCounts commands;
      ResidentCounts resources;
      uint64_t pendingUploadBytes = 0;
      ResidencyStatistics residency;
      FrameStatistics::Memory memory;
    };

    uint32_t m_maxFramesInFlight;

    TimestampSupport m_timestamps;

    // One per frame-in-flight slot, so resetting one never touches a pool another frame's commands still use
    std::vector<vk::raii::QueryPool> m_queryPools;

    // The frame being recorded
    FrameRecord m_current;

    // Per frame-in-flight slot, the last frame recorded in it, waiting for its GPU work to finish
    std::vector<FrameRecord> m_slots;

    uint64_t m_frameNumber = 0;

    uint32_t m_currentSlot = 0;

    bool m_frameOpen = false;

    // Set once the current frame's slot has been freed, so its queries may be written
    bool m_gpuFrameOpen = false;

    SpanNesting m_cpuNesting;

    SpanNesting m_gpuNesting;

    FrameStatistics m_statistics;

    // Reused every frame, so publishing allocates nothing once warmed up
    std::vector<uint64_t> m_queryResults;
    std::vector<std::pair<double, double>> m_intervals;

    // The engine's frame boundaries, called by VulkanEngine::render(): first thing, right after FrameScheduler::beginFrame
    // (when the slot's previous frame has finished on the GPU) and last thing.
    void beginFrame();

    void beginGpuFrame(uint32_t frameSlot);

    void endFrame(uint64_t pendingUploadBytes,
                  const ResidencyStatistics& residency);

    // GPU spans, written into the command buffer as timestamps. Through GpuProfileScope.
    ProfileSpanId beginGpuSpan(const CommandBuffer& commandBuffer,
                               std::string_view name);

    void endGpuSpan(const CommandBuffer& commandBuffer,
                    ProfileSpanId span);

    // Through CommandBuffer, after each recording.
    void addCommandCounts(const CommandCounts& counts);

    [[nodiscard]] double millisecondsSinceFrameStart(Clock::time_point time) const;

    void closeOpenCpuSpans(Clock::time_point time);

    void publish(const FrameRecord& record,
                 uint32_t slot);

    // Fills m_statistics.gpu from the slot's queries; false when any of them was not written.
    bool readGpuSpans(const FrameRecord& record,
                      uint32_t slot);

    [[nodiscard]] static constexpr uint32_t queriesPerSlot()
    {
      return maxGpuSpansPerFrame * 2;
    }

    friend class CommandBuffer;
    friend class GpuProfileScope;
    friend class VulkanEngine;
  };

  // Times the enclosing scope as a CPU span of the current frame; see Profiler::beginCpuSpan.
  class CpuProfileScope {
  public:
    CpuProfileScope(Profiler& profiler,
                    std::string_view name,
                    bool wait = false);

    ~CpuProfileScope();

    CpuProfileScope(const CpuProfileScope&) = delete;
    CpuProfileScope& operator=(const CpuProfileScope&) = delete;

  private:
    Profiler& m_profiler;
    ProfileSpanId m_span;
  };

  // Labels the commands recorded into commandBuffer within the enclosing scope as a debug region, and times them as a
  // GPU span when the buffer has a profiler (CommandBuffer::setProfiler). name is not copied: pass a string literal.
  class GpuProfileScope {
  public:
    GpuProfileScope(const CommandBuffer& commandBuffer,
                    const char* name);

    ~GpuProfileScope();

    GpuProfileScope(const GpuProfileScope&) = delete;
    GpuProfileScope& operator=(const GpuProfileScope&) = delete;

  private:
    const CommandBuffer& m_commandBuffer;
    Profiler* m_profiler;
    ProfileSpanId m_span;
  };

} // namespace vke

#endif //VKE_PROFILER_H
