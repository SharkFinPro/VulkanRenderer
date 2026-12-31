#include "Profiler.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <algorithm>
#include <cassert>
#include <limits>
#include <optional>
#include <span>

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
    m_current.residency = {};
    m_current.memory = {};

    m_cpuNesting.clear();
    m_nextQueryPair = 0;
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

  void Profiler::endFrame(const uint64_t pendingUploadBytes,
                          const ResidencyStatistics& residency)
  {
    if (!m_frameOpen)
    {
      return;
    }

    m_gpuFrameOpen = false;

    if (m_logicalDevice)
    {
      m_current.resources = residentCounts(*m_logicalDevice);
      m_current.memory = m_logicalDevice->getMemoryUsage();
    }

    m_current.pendingUploadBytes = pendingUploadBytes;
    m_current.residency = residency;

    // What the application does until the next render() nests under this, closed when that render() starts
    closeOpenCpuSpans(Clock::now());
    beginCpuSpan("Application");
  }

  ProfileSpanId Profiler::beginGpuSpan(const CommandBuffer& commandBuffer,
                                       const std::string_view name)
  {
    constexpr ProfileSpanId untimed { .frameNumber = 0, .index = invalidSpan };

    if (!m_timestamps.supported || !m_gpuFrameOpen)
    {
      return untimed;
    }

    const uint32_t queryPair = m_nextQueryPair.fetch_add(1, std::memory_order_relaxed);

    if (queryPair >= maxGpuSpansPerFrame)
    {
      return untimed;
    }

    const uint32_t index = gpuSpansOf(commandBuffer).open(name, queryPair);

    commandBuffer.writeTimestamp(vk::PipelineStageFlagBits2::eTopOfPipe, *m_queryPools[m_currentSlot], 2 * queryPair);

    return { .frameNumber = m_current.frameNumber, .index = index };
  }

  void Profiler::endGpuSpan(const CommandBuffer& commandBuffer,
                            const ProfileSpanId span)
  {
    if (!m_gpuFrameOpen || span.index == invalidSpan || span.frameNumber != m_current.frameNumber)
    {
      return;
    }

    if (const std::optional<uint32_t> queryPair = gpuSpansOf(commandBuffer).close(span.index))
    {
      commandBuffer.writeTimestamp(vk::PipelineStageFlagBits2::eAllCommands, *m_queryPools[m_currentSlot],
                                   2 * *queryPair + 1);
    }
  }

  void Profiler::addGpuSpans(const SpanList& spans)
  {
    m_current.gpuSpans.append(spans);
  }

  SpanList& Profiler::gpuSpansOf(const CommandBuffer& commandBuffer)
  {
    SpanList* const own = commandBuffer.getSpanList();

    return own ? *own : m_current.gpuSpans;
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
    m_statistics.residency = record.residency;
    m_statistics.memory = record.memory;
  }

  bool Profiler::readGpuSpans(const FrameRecord& record,
                              const uint32_t slot)
  {
    auto& gpu = m_statistics.gpu;
    gpu.spans.clear();
    gpu.frameMilliseconds = 0.0;

    const std::span<const SpanList::Span> recorded = record.gpuSpans.spans();

    if (!m_timestamps.supported || recorded.empty())
    {
      return true;
    }

    // The frame's spans took the pairs from 0 on, in no particular order
    const auto queryCount = static_cast<uint32_t>(recorded.size() * 2);

    if (!m_logicalDevice->getQueryPoolResults(*m_queryPools[slot], 0, queryCount, m_queryResults))
    {
      return false;
    }

    // Two values per query: the timestamp, then its availability
    const auto written = [this](const uint32_t query) { return m_queryResults[2 * static_cast<size_t>(query) + 1] != 0; };

    for (uint32_t query = 0; query < queryCount; query++)
    {
      if (!written(query))
      {
        return false;
      }
    }

    placeGpuSpans(recorded);

    gpu.frameMilliseconds = coveredMilliseconds(gpu.spans, m_intervals);

    return true;
  }

  void Profiler::placeGpuSpans(const std::span<const SpanList::Span> recorded)
  {
    auto& spans = m_statistics.gpu.spans;

    const auto timestamp = [this](const uint32_t query) { return m_queryResults[2 * static_cast<size_t>(query)]; };

    // Starts are measured from the first span's, then shifted so the earliest is 0: a span on another queue may have
    // started before it.
    const uint64_t origin = timestamp(2 * recorded.front().queryPair);
    double earliest = 0.0;

    for (const SpanList::Span& source : recorded)
    {
      const uint64_t began = timestamp(2 * source.queryPair);
      const uint64_t ended = timestamp(2 * source.queryPair + 1);

      const double start = timestampDeltaMilliseconds(origin, began, m_timestamps.validBits,
                                                      m_timestamps.periodNanoseconds);
      const double duration = timestampDeltaMilliseconds(began, ended, m_timestamps.validBits,
                                                         m_timestamps.periodNanoseconds);

      spans.push_back({
        .name = source.name,
        .depth = source.depth,
        .parent = source.parent,
        .startMilliseconds = start,
        .durationMilliseconds = std::max(duration, 0.0),
        .wait = false
      });

      earliest = std::min(earliest, start);
    }

    for (auto& span : spans)
    {
      span.startMilliseconds -= earliest;
    }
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
