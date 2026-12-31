#ifndef VKE_TIMINGSPANS_H
#define VKE_TIMINGSPANS_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace vke {

  // One timed region of a frame. A frame's spans are listed in the order they began, so a span's parent comes before
  // it and its children follow it.
  struct TimingSpan {
    static constexpr uint32_t noParent = std::numeric_limits<uint32_t>::max();

    // Not copied: it must outlive every statistics object that reports the span, so pass a string literal.
    std::string_view name;
    uint32_t depth = 0;
    // Index of the enclosing span in the same list, or noParent.
    uint32_t parent = noParent;
    // From the start of the frame's timeline.
    double startMilliseconds = 0.0;
    double durationMilliseconds = 0.0;
    // Time spent blocked (on the GPU, the swapchain, the frame rate cap) rather than working. CPU spans only.
    bool wait = false;
  };

  // The nesting of spans opened and closed as scopes: gives each new span its depth and parent, and keeps the spans
  // still open. Engine-independent: checked by the frameStatistics headless test.
  class SpanNesting {
  public:
    struct Position {
      uint32_t depth = 0;
      uint32_t parent = TimingSpan::noParent;
    };

    SpanNesting()
    {
      m_open.reserve(16);
    }

    // Opens the span stored at index, nested in the innermost open span.
    Position open(const uint32_t index)
    {
      const Position position {
        .depth = static_cast<uint32_t>(m_open.size()),
        .parent = m_open.empty() ? TimingSpan::noParent : m_open.back()
      };

      m_open.push_back(index);

      return position;
    }

    // Closes the span stored at index. Returns false, closing nothing, unless it is the innermost open span.
    bool close(const uint32_t index)
    {
      if (m_open.empty() || m_open.back() != index)
      {
        return false;
      }

      m_open.pop_back();

      return true;
    }

    [[nodiscard]] std::span<const uint32_t> openSpans() const
    {
      return m_open;
    }

    void clear()
    {
      m_open.clear();
    }

  private:
    std::vector<uint32_t> m_open;
  };

  // The spans of one thread's recording, in the order they began, each naming the queries its times are written to.
  // Engine-independent, like SpanNesting.
  class SpanList {
  public:
    struct Span {
      // As TimingSpan's
      std::string_view name;
      uint32_t depth = 0;
      uint32_t parent = TimingSpan::noParent;
      // The span's queries are this pair of the frame's pool
      uint32_t queryPair = 0;
    };

    void reserve(const size_t count)
    {
      m_spans.reserve(count);
    }

    // Opens a span nested in the innermost open one and returns its index.
    uint32_t open(const std::string_view name,
                  const uint32_t queryPair)
    {
      const auto index = static_cast<uint32_t>(m_spans.size());
      const auto position = m_nesting.open(index);

      m_spans.push_back({ .name = name, .depth = position.depth, .parent = position.parent, .queryPair = queryPair });

      return index;
    }

    // Closes the span at index and returns its query pair; nullopt, closing nothing, unless it is the innermost open one.
    std::optional<uint32_t> close(const uint32_t index)
    {
      if (!m_nesting.close(index))
      {
        return std::nullopt;
      }

      return m_spans[index].queryPair;
    }

    // Adds another list's spans, nested in this one's innermost open span, as if they had been opened here.
    void append(const SpanList& other)
    {
      const auto first = static_cast<uint32_t>(m_spans.size());
      const std::span<const uint32_t> open = m_nesting.openSpans();
      const auto depth = static_cast<uint32_t>(open.size());
      const uint32_t parent = open.empty() ? TimingSpan::noParent : open.back();

      for (const Span& span : other.m_spans)
      {
        m_spans.push_back({
          .name = span.name,
          .depth = span.depth + depth,
          .parent = span.parent == TimingSpan::noParent ? parent : span.parent + first,
          .queryPair = span.queryPair
        });
      }
    }

    [[nodiscard]] std::span<const Span> spans() const
    {
      return m_spans;
    }

    void clear()
    {
      m_spans.clear();
      m_nesting.clear();
    }

  private:
    std::vector<Span> m_spans;
    SpanNesting m_nesting;
  };

  // Time covered by at least one top-level span, so spans that overlap (passes on different queues, or a pass the GPU
  // starts before the previous one ends) count once. scratch is reused to stay allocation-free.
  [[nodiscard]] inline double coveredMilliseconds(const std::span<const TimingSpan> spans,
                                                  std::vector<std::pair<double, double>>& scratch)
  {
    scratch.clear();

    for (const auto& span : spans)
    {
      if (span.depth == 0)
      {
        scratch.emplace_back(span.startMilliseconds, span.startMilliseconds + span.durationMilliseconds);
      }
    }

    std::ranges::sort(scratch);

    double covered = 0.0;
    double coveredUntil = -std::numeric_limits<double>::infinity();

    for (const auto& [start, end] : scratch)
    {
      const double from = std::max(start, coveredUntil);

      if (end > from)
      {
        covered += end - from;
        coveredUntil = end;
      }
    }

    return covered;
  }

  // Time spent in wait spans. A wait nested inside another wait is already counted by it.
  [[nodiscard]] inline double waitMilliseconds(const std::span<const TimingSpan> spans)
  {
    double total = 0.0;

    for (const auto& span : spans)
    {
      if (!span.wait)
      {
        continue;
      }

      bool insideWait = false;

      for (uint32_t parent = span.parent; parent != TimingSpan::noParent && parent < spans.size();
           parent = spans[parent].parent)
      {
        if (spans[parent].wait)
        {
          insideWait = true;
          break;
        }
      }

      if (!insideWait)
      {
        total += span.durationMilliseconds;
      }
    }

    return total;
  }

  // Milliseconds from one GPU timestamp to another. A queue's timestamps have validBits significant bits and tick every
  // periodNanoseconds; the counter may wrap between the two. Negative when to is earlier than from, which is assumed to
  // be within half the counter's range.
  [[nodiscard]] constexpr double timestampDeltaMilliseconds(const uint64_t from,
                                                            const uint64_t to,
                                                            const uint32_t validBits,
                                                            const double periodNanoseconds)
  {
    if (validBits == 0)
    {
      return 0.0;
    }

    if (validBits >= 64)
    {
      return static_cast<double>(static_cast<int64_t>(to - from)) * periodNanoseconds / 1.0e6;
    }

    const uint64_t range = uint64_t{1} << validBits;
    const uint64_t forward = (to - from) & (range - 1);

    const double ticks = forward < range / 2
      ? static_cast<double>(forward)
      : -static_cast<double>(range - forward);

    return ticks * periodNanoseconds / 1.0e6;
  }

} // namespace vke

#endif //VKE_TIMINGSPANS_H
