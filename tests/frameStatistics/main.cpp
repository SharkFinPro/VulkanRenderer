// Headless check of the profiler's arithmetic: nesting of scopes, the GPU frame time as the union of top-level spans,
// the CPU wait total, timestamp deltas across counter wrap, triangles per draw by topology, and the statistics
// struct's helpers. No engine, no GPU: ctest runs this.
#include "source/components/commandBuffer/DrawTriangles.h"
#include "source/components/profiler/FrameStatistics.h"
#include "source/utilities/TimingSpans.h"
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  bool near(const double a,
            const double b)
  {
    return std::abs(a - b) < 1.0e-9;
  }

  vke::TimingSpan span(const uint32_t depth,
                       const uint32_t parent,
                       const double start,
                       const double duration,
                       const bool wait = false)
  {
    return {
      .name = "span",
      .depth = depth,
      .parent = parent,
      .startMilliseconds = start,
      .durationMilliseconds = duration,
      .wait = wait
    };
  }

  constexpr uint32_t none = vke::TimingSpan::noParent;

  void checkNesting()
  {
    vke::SpanNesting nesting;

    const auto root = nesting.open(0);
    check(root.depth == 0 && root.parent == none, "a first span is top-level");

    const auto child = nesting.open(1);
    check(child.depth == 1 && child.parent == 0, "a span opened inside another is its child");

    const auto grandchild = nesting.open(2);
    check(grandchild.depth == 2 && grandchild.parent == 1, "nesting goes deeper");

    check(!nesting.close(1), "closing a span that is not innermost is refused");
    check(nesting.openSpans().size() == 3, "a refused close leaves every span open");

    check(nesting.close(2) && nesting.close(1), "spans close innermost first");

    const auto sibling = nesting.open(3);
    check(sibling.depth == 1 && sibling.parent == 0, "a span opened after a closed one is its sibling");

    check(nesting.close(3) && nesting.close(0), "the rest close");
    check(!nesting.close(0), "closing with nothing open is refused");

    const auto next = nesting.open(4);
    check(next.depth == 0 && next.parent == none, "a span after every other closed is top-level again");

    nesting.clear();
    check(nesting.openSpans().empty(), "clear closes everything");
  }

  void checkCovered()
  {
    std::vector<std::pair<double, double>> scratch;

    check(near(vke::coveredMilliseconds({}, scratch), 0.0), "no spans cover nothing");

    const std::vector disjoint { span(0, none, 0.0, 2.0), span(0, none, 5.0, 1.0) };
    check(near(vke::coveredMilliseconds(disjoint, scratch), 3.0), "disjoint spans add up");

    const std::vector overlapping { span(0, none, 4.0, 4.0), span(0, none, 0.0, 6.0) };
    check(near(vke::coveredMilliseconds(overlapping, scratch), 8.0), "overlap counts once, in any order");

    const std::vector contained { span(0, none, 0.0, 10.0), span(0, none, 2.0, 3.0) };
    check(near(vke::coveredMilliseconds(contained, scratch), 10.0), "a span inside another adds nothing");

    const std::vector touching { span(0, none, 0.0, 1.0), span(0, none, 1.0, 1.0) };
    check(near(vke::coveredMilliseconds(touching, scratch), 2.0), "touching spans add up");

    // Children are inside their parent; one that reports past it (pipelined GPU work) must not extend the frame.
    const std::vector nested { span(0, none, 0.0, 4.0), span(1, 0, 1.0, 5.0), span(0, none, 10.0, 1.0) };
    check(near(vke::coveredMilliseconds(nested, scratch), 5.0), "only top-level spans count");

    const std::vector empty { span(0, none, 3.0, 0.0) };
    check(near(vke::coveredMilliseconds(empty, scratch), 0.0), "a zero-length span covers nothing");
  }

  void checkWaits()
  {
    check(near(vke::waitMilliseconds({}), 0.0), "no spans wait for nothing");

    // 0 work (10), 1 wait inside it (3), 2 wait (2) with 3 a wait inside it (1), 4 work inside 2
    const std::vector spans {
      span(0, none, 0.0, 10.0),
      span(1, 0, 1.0, 3.0, true),
      span(0, none, 10.0, 2.0, true),
      span(1, 2, 10.5, 1.0, true),
      span(1, 2, 11.5, 0.5)
    };

    check(near(vke::waitMilliseconds(spans), 5.0), "a wait inside work counts, one inside a wait does not");

    const std::vector deep {
      span(0, none, 0.0, 4.0, true),
      span(1, 0, 0.0, 3.0),
      span(2, 1, 0.0, 2.0, true)
    };

    check(near(vke::waitMilliseconds(deep), 4.0), "a wait under any waiting ancestor is counted by it");
  }

  void checkTimestamps()
  {
    using vke::timestampDeltaMilliseconds;

    check(near(timestampDeltaMilliseconds(1'000, 2'001'000, 64, 1.0), 2.0), "ticks of 1 ns");
    check(near(timestampDeltaMilliseconds(0, 1'000'000, 64, 0.5), 0.5), "the period scales ticks");
    check(near(timestampDeltaMilliseconds(500, 400, 64, 1.0e6), -100.0), "an earlier timestamp gives a negative delta");

    constexpr uint64_t max = std::numeric_limits<uint64_t>::max();
    check(near(timestampDeltaMilliseconds(max - 9, 5, 64, 1.0e6), 15.0), "a 64-bit counter wraps");

    constexpr uint64_t range36 = uint64_t{1} << 36;
    check(near(timestampDeltaMilliseconds(range36 - 100, 50, 36, 1.0e6), 150.0), "a 36-bit counter wraps");
    check(near(timestampDeltaMilliseconds(50, range36 - 100, 36, 1.0e6), -150.0),
          "a wrapped counter read in reverse is negative");
    check(near(timestampDeltaMilliseconds(10, 20, 36, 1.0e6), 10.0), "no wrap with fewer valid bits");

    check(near(timestampDeltaMilliseconds(10, 20, 0, 1.0), 0.0), "a queue without timestamps measures nothing");
  }

  void checkTriangles()
  {
    using vke::trianglesPerInstance;
    using Topology = vk::PrimitiveTopology;

    check(trianglesPerInstance(Topology::eTriangleList, 36) == 12, "a list has a triangle per three vertices");
    check(trianglesPerInstance(Topology::eTriangleList, 4) == 1, "a list ignores a partial triangle");
    check(trianglesPerInstance(Topology::eTriangleStrip, 4) == 2, "a strip has one triangle per vertex after two");
    check(trianglesPerInstance(Topology::eTriangleStrip, 2) == 0, "a strip of two vertices has none");
    check(trianglesPerInstance(Topology::eTriangleFan, 5) == 3, "a fan counts like a strip");
    check(trianglesPerInstance(Topology::eTriangleListWithAdjacency, 12) == 2, "a list with adjacency uses six each");
    check(trianglesPerInstance(Topology::eTriangleStripWithAdjacency, 8) == 2, "a strip with adjacency");
    check(trianglesPerInstance(Topology::ePointList, 5'000'000) == 0, "points are not triangles");
    check(trianglesPerInstance(Topology::eLineList, 6) == 0, "lines are not triangles");
  }

  void checkStatistics()
  {
    vke::CommandCounts total { .drawCalls = 1, .instances = 2, .triangles = 3, .dispatches = 4, .traceRays = 5 };
    total += vke::CommandCounts { .drawCalls = 10, .instances = 20, .triangles = 30, .dispatches = 40, .traceRays = 50 };

    check(total.drawCalls == 11 && total.instances == 22 && total.triangles == 33 && total.dispatches == 44 &&
          total.traceRays == 55, "command counts add field by field");

    vke::FrameStatistics statistics;
    statistics.cpu.frameMilliseconds = 16.0;
    statistics.cpu.waitMilliseconds = 12.5;

    check(near(statistics.cpu.workMilliseconds(), 3.5), "CPU work is the frame minus its waits");
    check(statistics.frameNumber == 0 && !statistics.gpu.available, "nothing is published before the first frame");
  }

} // namespace

int main()
{
  checkNesting();
  checkCovered();
  checkWaits();
  checkTimestamps();
  checkTriangles();
  checkStatistics();

  std::cout << (g_checks - g_failures) << "/" << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
