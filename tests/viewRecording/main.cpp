// Headless check of recording a frame's views on several threads: the draws and the GPU spans come out as they do when
// one thread records the views in turn. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/ViewRecording.h"
#include "source/utilities/JobPool.h"
#include "source/utilities/TimingSpans.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

  using vke::SpanList;
  using vke::TimingSpan;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  struct Draw {
    uint32_t view = 0;
    uint32_t pass = 0;
    uint32_t firstInstance = 0;

    [[nodiscard]] bool operator==(const Draw&) const = default;
  };

  // Stands in for a command buffer: what was recorded into it, and its GPU spans
  struct Recording {
    std::vector<Draw> draws;
    SpanList spans;

    void execute(const Recording& other)
    {
      draws.insert(draws.end(), other.draws.begin(), other.draws.end());
      spans.append(other.spans);
    }
  };

  constexpr uint32_t VIEW_COUNT = 3;
  constexpr std::string_view PASS_NAMES[] { "G-buffer", "Scene", "Post" };

  // Each view has a different number of draws, so the threads finish out of order
  [[nodiscard]] uint32_t drawCount(const uint32_t view)
  {
    return 400 * (VIEW_COUNT - view);
  }

  // The caller and the workers take query pairs from one counter, as Profiler does
  void recordView(Recording& target,
                  const uint32_t view,
                  std::atomic<uint32_t>& nextQueryPair)
  {
    const uint32_t viewSpan = target.spans.open("View", nextQueryPair++);

    for (uint32_t pass = 0; pass < std::size(PASS_NAMES); ++pass)
    {
      const uint32_t passSpan = target.spans.open(PASS_NAMES[pass], nextQueryPair++);

      for (uint32_t draw = 0; draw < drawCount(view); ++draw)
      {
        target.draws.push_back({ .view = view, .pass = pass, .firstInstance = draw });
      }

      target.spans.close(passSpan);
    }

    target.spans.close(viewSpan);
  }

  [[nodiscard]] Recording recordSerially()
  {
    Recording primary;
    std::atomic<uint32_t> nextQueryPair = 0;

    const uint32_t frame = primary.spans.open("Offscreen", nextQueryPair++);

    for (uint32_t view = 0; view < VIEW_COUNT; ++view)
    {
      recordView(primary, view, nextQueryPair);
    }

    primary.spans.close(frame);

    return primary;
  }

  [[nodiscard]] Recording recordApart(vke::JobPool& pool)
  {
    Recording primary;
    std::vector<Recording> views(VIEW_COUNT);
    std::atomic<uint32_t> nextQueryPair = 0;

    const uint32_t frame = primary.spans.open("Offscreen", nextQueryPair++);

    vke::recordViewsApart(pool, VIEW_COUNT,
      [&](const uint32_t view) { recordView(views[view], view, nextQueryPair); },
      [&](const uint32_t view) { primary.execute(views[view]); });

    primary.spans.close(frame);

    return primary;
  }

  // The same spans in the same order and nesting, each with a query pair of its own among the first ones
  [[nodiscard]] bool sameSpans(const std::span<const SpanList::Span> a,
                               const std::span<const SpanList::Span> b)
  {
    if (a.size() != b.size())
    {
      return false;
    }

    std::vector<bool> taken(b.size(), false);

    for (size_t i = 0; i < a.size(); ++i)
    {
      if (a[i].name != b[i].name || a[i].depth != b[i].depth || a[i].parent != b[i].parent ||
          b[i].queryPair >= taken.size() || taken[b[i].queryPair])
      {
        return false;
      }

      taken[b[i].queryPair] = true;
    }

    return true;
  }

  void checkMatchesSerial()
  {
    const Recording serial = recordSerially();

    for (const uint32_t workers : { 1u, 2u, 7u })
    {
      vke::JobPool pool(workers);

      bool sameDraws = true;
      bool sameSpanTree = true;

      for (int frame = 0; frame < 50; ++frame)
      {
        const Recording apart = recordApart(pool);

        sameDraws = sameDraws && apart.draws == serial.draws;
        sameSpanTree = sameSpanTree && sameSpans(serial.spans.spans(), apart.spans.spans());
      }

      check(sameDraws, "three views record the serial path's draws in its order");
      check(sameSpanTree, "three views record the serial path's spans");
    }
  }

  void checkFailure()
  {
    vke::JobPool pool(2);

    Recording primary;
    std::vector<Recording> views(VIEW_COUNT);
    bool thrown = false;

    try
    {
      vke::recordViewsApart(pool, VIEW_COUNT,
        [&](const uint32_t view) {
          views[view].draws.push_back({ .view = view });

          if (view == 1)
          {
            throw std::runtime_error("view 1");
          }
        },
        [&](const uint32_t view) { primary.execute(views[view]); });
    }
    catch (const std::runtime_error&)
    {
      thrown = true;
    }

    check(thrown, "a view that fails to record throws on the caller");
    check(primary.draws.empty(), "no view is executed after a failure");
  }

  void checkChoice()
  {
    using vke::recordsViewsApart;
    using vke::s_parallelViewDraws;

    check(!recordsViewsApart(0, 0), "no views are recorded in turn");
    check(!recordsViewsApart(1, 100 * s_parallelViewDraws), "one view is recorded in turn, however many draws it has");
    check(!recordsViewsApart(4, s_parallelViewDraws - 1), "few draws are recorded in turn");
    check(recordsViewsApart(2, s_parallelViewDraws), "two views with many draws are recorded apart");
  }

  void checkSpanList()
  {
    SpanList frame;
    SpanList view;

    const uint32_t viewSpan = view.open("View", 7);
    const uint32_t sceneSpan = view.open("Scene", 3);

    check(!view.close(viewSpan), "a span that is not innermost does not close");
    check(view.close(sceneSpan) == 3u && view.close(viewSpan) == 7u, "closing gives the span's query pair");

    frame.append(view);

    check(frame.spans()[0].depth == 0 && frame.spans()[0].parent == TimingSpan::noParent,
          "a list appended with nothing open stays at the top");

    const uint32_t outer = frame.open("Offscreen", 0);

    frame.append(view);

    check(frame.spans().size() == 5, "appending adds every span");
    check(frame.spans()[3].depth == 1 && frame.spans()[3].parent == outer && frame.spans()[3].queryPair == 7,
          "an appended top-level span nests in the open one");
    check(frame.spans()[4].depth == 2 && frame.spans()[4].parent == 3 && frame.spans()[4].queryPair == 3,
          "a nested span keeps its parent");
    check(frame.close(outer) == 0u, "appending opens nothing");

    frame.clear();

    check(frame.spans().empty() && frame.open("Next", 1) == 0, "a cleared list starts again");
  }

} // namespace

int main()
{
  checkMatchesSerial();
  checkFailure();
  checkChoice();
  checkSpanList();

  std::cout << (g_checks - g_failures) << "/" << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
