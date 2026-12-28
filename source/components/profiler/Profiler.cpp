#include "Profiler.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <algorithm>
#include <cassert>
#include <limits>

namespace vke {

  namespace {

    constexpr uint32_t invalidSpan = std::numeric_limits<uint32_t>::max();

    [[nodiscard]] ResidentCounts residentCounts(const LogicalDevice& logicalDevice)
    {
      return {
        .textures = logicalDevice.getResidentCount(ResourceKind::texture),
        .models = logicalDevice.getResidentCount(ResourceKind::model),
        .meshes = logicalDevice.getResidentCount(ResourceKind::mesh),
        .renderObjects = logicalDevice.getResidentCount(ResourceKind::renderObject),
        .materials = logicalDevice.getResidentCount(ResourceKind::material),
        .lights = logicalDevice.getResidentCount(ResourceKind::light),
        .volumeSurfaces = logicalDevice.getResidentCount(ResourceKind::volumeSurface)
      };
    }

    [[nodiscard]] FrameStatistics::Memory memoryUsage(const LogicalDevice& logicalDevice)
    {
      const MemoryStatistics engine = logicalDevice.getMemoryStatistics();

      FrameStatistics::Memory memory = logicalDevice.getPhysicalDevice()->getMemoryUsage();
      memory.engineUsedBytes = engine.usedBytes;
      memory.engineReservedBytes = engine.reservedBytes;
      memory.allocationCount = engine.allocationCount;
      memory.maxAllocationCount = engine.maxAllocationCount;

      return memory;
    }

  } // namespace

  Profiler::Profiler(std::shared_ptr<LogicalDevice> logicalDevice)
    : DeviceObject(std::move(logicalDevice)),
      m_maxFramesInFlight(m_logicalDevice->getMaxFramesInFlight()),
      m_timestamps(m_logicalDevice->getPhysicalDevice()->getTimestampSupport()),
      m_slots(m_maxFramesInFlight)
  {
    if (m_timestamps.supported)
    {
      constexpr vk::QueryPoolCreateInfo queryPoolCreateInfo {
        .queryType = vk::QueryType::eTimestamp,
        .queryCount = queriesPerSlot()
      };

      m_queryPools.reserve(m_maxFramesInFlight);

      for (uint32_t slot = 0; slot < m_maxFramesInFlight; slot++)
      {
        m_queryPools.push_back(m_logicalDevice->createQueryPool(queryPoolCreateInfo));

        // Queries must be reset before their first use
        m_queryPools.back().reset(0, queriesPerSlot());
      }

      m_queryResults.resize(static_cast<size_t>(queriesPerSlot()) * 2);
    }

    for (auto& slot : m_slots)
    {
      slot.cpuSpans.reserve(32);
      slot.gpuSpans.reserve(maxGpuSpansPerFrame);
    }

    m_current.cpuSpans.reserve(32);
    m_current.gpuSpans.reserve(maxGpuSpansPerFrame);
    m_statistics.cpu.spans.reserve(32);
    m_statistics.gpu.spans.reserve(maxGpuSpansPerFrame);
    m_intervals.reserve(maxGpuSpansPerFrame);
  }

  void Profiler::destroyVulkanObjects()
  {
    m_timestamps.supported = false;
    m_gpuFrameOpen = false;
    m_queryPools.clear();
  }

  const FrameStatistics& Profiler::getFrameStatistics() const
  {
    return m_statistics;
  }

  ProfileSpanId Profiler::beginCpuSpan(const std::string_view name,
                                       const bool wait)
  {
    if (!m_frameOpen)
    {
      return {};
    }

    const auto index = static_cast<uint32_t>(m_current.cpuSpans.size());
    const auto position = m_cpuNesting.open(index);

    m_current.cpuSpans.push_back({
      .name = name,
      .depth = position.depth,
      .parent = position.parent,
      .startMilliseconds = millisecondsSinceFrameStart(Clock::now()),
      .durationMilliseconds = 0.0,
      .wait = wait
    });

    return { .frameNumber = m_current.frameNumber, .index = index };
  }

  void Profiler::endCpuSpan(const ProfileSpanId span)
  {
    if (!m_frameOpen || span.frameNumber != m_current.frameNumber || !m_cpuNesting.close(span.index))
    {
      return;
    }

    auto& record = m_current.cpuSpans[span.index];
    record.durationMilliseconds = millisecondsSinceFrameStart(Clock::now()) - record.startMilliseconds;
  }

  void Profiler::beginFrame()
  {
    const auto now = Clock::now();

    if (m_frameOpen)
    {
      // The "Application" span, and any the application left open
      closeOpenCpuSpans(now);

      m_current.frameMilliseconds = millisecondsSinceFrameStart(now);

      // The slot's previous frame was published when this frame freed the slot
      std::swap(m_slots[m_currentSlot], m_current);
    }

    m_frameNumber++;
    m_currentSlot = static_cast<uint32_t>((m_frameNumber - 1) % m_maxFramesInFlight);
    m_frameOpen = true;
    m_gpuFrameOpen = false;

    m_current.frameNumber = m_frameNumber;
    m_current.start = now;
    m_current.frameMilliseconds = 0.0;
    m_current.cpuSpans.clear();
    m_current.gpuSpans.clear();
    m_current.commands = {};
    m_current.resources = {};
    m_current.pendingUploadBytes = 0;
    m_current.memory = {};

    m_cpuNesting.clear();
    m_gpuNesting.clear();
  }

  void Profiler::beginGpuFrame(const uint32_t frameSlot)
  {
    // Profiler and FrameScheduler both count one frame per render() call
    assert(frameSlot == m_currentSlot && "the profiler's frame slot differs from the frame scheduler's");

    if (frameSlot != m_currentSlot || !m_frameOpen)
    {
      return;
    }

    if (const auto& finished = m_slots[m_currentSlot]; finished.frameNumber != 0)
    {
      publish(finished, m_currentSlot);
    }

    if (m_timestamps.supported)
    {
      m_queryPools[m_currentSlot].reset(0, queriesPerSlot());
    }

    m_gpuFrameOpen = true;
  }

  void Profiler::endFrame(const uint64_t pendingUploadBytes)
  {
    if (!m_frameOpen)
    {
      return;
    }

    m_gpuFrameOpen = false;

    if (m_logicalDevice)
    {
      m_current.resources = residentCounts(*m_logicalDevice);
      m_current.memory = memoryUsage(*m_logicalDevice);
    }

    m_current.pendingUploadBytes = pendingUploadBytes;

    // What the application does until the next render() nests under this, closed when that render() starts
    closeOpenCpuSpans(Clock::now());
    beginCpuSpan("Application");
  }

  ProfileSpanId Profiler::beginGpuSpan(const CommandBuffer& commandBuffer,
                                       const std::string_view name)
  {
    if (!m_timestamps.supported || !m_gpuFrameOpen || m_current.gpuSpans.size() >= maxGpuSpansPerFrame)
    {
      return { .frameNumber = 0, .index = invalidSpan };
    }

    const auto index = static_cast<uint32_t>(m_current.gpuSpans.size());
    const auto position = m_gpuNesting.open(index);

    m_current.gpuSpans.push_back({
      .name = name,
      .depth = position.depth,
      .parent = position.parent
    });

    commandBuffer.writeTimestamp(vk::PipelineStageFlagBits2::eTopOfPipe, *m_queryPools[m_currentSlot], 2 * index);

    return { .frameNumber = m_current.frameNumber, .index = index };
  }

  void Profiler::endGpuSpan(const CommandBuffer& commandBuffer,
                            const ProfileSpanId span)
  {
    if (!m_gpuFrameOpen || span.index == invalidSpan || span.frameNumber != m_current.frameNumber ||
        !m_gpuNesting.close(span.index))
    {
      return;
    }

    commandBuffer.writeTimestamp(vk::PipelineStageFlagBits2::eAllCommands, *m_queryPools[m_currentSlot],
                                 2 * span.index + 1);
  }

  void Profiler::addCommandCounts(const CommandCounts& counts)
  {
    m_current.commands += counts;
  }

  double Profiler::millisecondsSinceFrameStart(const Clock::time_point time) const
  {
    return std::chrono::duration<double, std::milli>(time - m_current.start).count();
  }

  void Profiler::closeOpenCpuSpans(const Clock::time_point time)
  {
    const double end = millisecondsSinceFrameStart(time);

    for (const uint32_t index : m_cpuNesting.openSpans())
    {
      auto& span = m_current.cpuSpans[index];
      span.durationMilliseconds = end - span.startMilliseconds;
    }

    m_cpuNesting.clear();
  }

  void Profiler::publish(const FrameRecord& record,
                         const uint32_t slot)
  {
    m_statistics.frameNumber = record.frameNumber;

    m_statistics.cpu.frameMilliseconds = record.frameMilliseconds;
    m_statistics.cpu.spans = record.cpuSpans;
    m_statistics.cpu.waitMilliseconds = waitMilliseconds(m_statistics.cpu.spans);

    m_statistics.gpu.available = m_timestamps.supported;

    if (!readGpuSpans(record, slot))
    {
      m_statistics.gpu.spans.clear();
      m_statistics.gpu.frameMilliseconds = 0.0;
    }

    m_statistics.commands = record.commands;
    m_statistics.resources = record.resources;
    m_statistics.pendingUploadBytes = record.pendingUploadBytes;
    m_statistics.memory = record.memory;
  }

  bool Profiler::readGpuSpans(const FrameRecord& record,
                              const uint32_t slot)
  {
    auto& gpu = m_statistics.gpu;
    gpu.spans.clear();
    gpu.frameMilliseconds = 0.0;

    if (!m_timestamps.supported || record.gpuSpans.empty())
    {
      return true;
    }

    const auto queryCount = static_cast<uint32_t>(record.gpuSpans.size() * 2);

    if (!m_logicalDevice->getQueryPoolResults(*m_queryPools[slot], 0, queryCount, m_queryResults))
    {
      return false;
    }

    // Two values per query: the timestamp, then its availability
    const auto timestamp = [this](const uint32_t query) { return m_queryResults[2 * static_cast<size_t>(query)]; };
    const auto written = [this](const uint32_t query) { return m_queryResults[2 * static_cast<size_t>(query) + 1] != 0; };

    for (uint32_t query = 0; query < queryCount; query++)
    {
      if (!written(query))
      {
        return false;
      }
    }

    // Starts are measured from the first span's, then shifted so the earliest is 0: a span on another queue may have
    // started before it.
    const uint64_t origin = timestamp(0);
    double earliest = 0.0;

    for (uint32_t i = 0; i < record.gpuSpans.size(); i++)
    {
      const auto& source = record.gpuSpans[i];

      const double start = timestampDeltaMilliseconds(origin, timestamp(2 * i), m_timestamps.validBits,
                                                      m_timestamps.periodNanoseconds);
      const double duration = timestampDeltaMilliseconds(timestamp(2 * i), timestamp(2 * i + 1), m_timestamps.validBits,
                                                         m_timestamps.periodNanoseconds);

      gpu.spans.push_back({
        .name = source.name,
        .depth = source.depth,
        .parent = source.parent,
        .startMilliseconds = start,
        .durationMilliseconds = std::max(duration, 0.0),
        .wait = false
      });

      earliest = std::min(earliest, start);
    }

    for (auto& span : gpu.spans)
    {
      span.startMilliseconds -= earliest;
    }

    gpu.frameMilliseconds = coveredMilliseconds(gpu.spans, m_intervals);

    return true;
  }

  CpuProfileScope::CpuProfileScope(Profiler& profiler,
                                   const std::string_view name,
                                   const bool wait)
    : m_profiler(profiler), m_span(profiler.beginCpuSpan(name, wait))
  {
  }

  CpuProfileScope::~CpuProfileScope()
  {
    m_profiler.endCpuSpan(m_span);
  }

  GpuProfileScope::GpuProfileScope(const CommandBuffer& commandBuffer,
                                   const char* name)
    : m_commandBuffer(commandBuffer), m_profiler(commandBuffer.getProfiler())
  {
    m_commandBuffer.beginDebugLabel(name);

    if (m_profiler)
    {
      m_span = m_profiler->beginGpuSpan(m_commandBuffer, name);
    }
  }

  GpuProfileScope::~GpuProfileScope()
  {
    if (m_profiler)
    {
      m_profiler->endGpuSpan(m_commandBuffer, m_span);
    }

    m_commandBuffer.endDebugLabel();
  }

} // namespace vke
