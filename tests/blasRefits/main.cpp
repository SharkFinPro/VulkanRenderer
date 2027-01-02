// Headless checks of when the acceleration structure of a mesh that changes shape is refitted and when built again, and
// of where builds that run at once have their scratch memory, and of noticing builds that never ran. No engine, no
// GPU: ctest runs this.
#include "utilities/BlasRefits.h"
#include "utilities/SubmissionWatch.h"
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

namespace {

  using vke::BlasRefits;
  using vke::ScratchBatches;
  using Action = BlasRefits::Action;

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

  // Refits it as often as it may be before it is due
  void refitUntilDue(BlasRefits& refits)
  {
    size_t none = 0;
    bool refitted = true;

    for (uint32_t i = 0; i < BlasRefits::s_maxRefits; ++i)
    {
      refits.changeShape();
      refitted = refits.update(none) == Action::refit && refitted;
    }

    check(refitted, "each change is a refit");
  }

  void testOne()
  {
    BlasRefits refits;
    size_t none = 0;

    check(refits.isOutdated(), "a new one is to be built");
    check(refits.update(none) == Action::build && none == 0, "the first build needs no leave");
    check(!refits.isOutdated() && refits.update(none) == Action::none, "a mesh that holds still costs nothing");

    refitUntilDue(refits);

    refits.changeShape();
    check(refits.update(none) == Action::refit, "due, but no build is left in the frame");

    size_t rebuilds = 2;
    check(refits.update(rebuilds) == Action::none && rebuilds == 2, "due, but it holds still");

    refits.changeShape();
    check(refits.update(rebuilds) == Action::build && rebuilds == 1, "due, and built again");

    refits.changeShape();
    check(refits.update(rebuilds) == Action::refit && rebuilds == 1, "then refitted again");
  }

  // As when a skin goes to another level of detail
  void testOtherTriangles()
  {
    BlasRefits refits;
    size_t none = 0;
    check(refits.update(none) == Action::build, "other triangles: built first");

    refits.changeTriangles();
    check(refits.isOutdated() && refits.update(none) == Action::build, "other triangles: built again without leave");

    refits.changeShape();
    check(refits.update(none) == Action::refit, "other triangles: then refitted");

    refits.changeTriangles();
    refits.changeShape();
    check(refits.update(none) == Action::build, "other triangles: in another shape too");
  }

  void testDueAtOnce()
  {
    BlasRefits refits;
    size_t rebuilds = 1;
    check(refits.update(rebuilds) == Action::build && rebuilds == 1, "the first build takes none of the frame's");

    refitUntilDue(refits);

    refits.changeShape();
    check(refits.update(rebuilds) == Action::build && rebuilds == 0, "the change after the last refit is a build");
  }

  void testSubmissions()
  {
    vke::SubmissionWatch watch;

    watch.record();
    watch.submit();
    watch.record();
    check(watch.getLosses() == 0, "nothing is lost while every recording is submitted");

    watch.record();
    check(watch.getLosses() == 1, "a recording after one that was not submitted tells of it");

    watch.submit();
    watch.record();
    check(watch.getLosses() == 1, "and only once");

    watch.beginFrame();
    watch.submit();
    check(watch.getLosses() == 2, "the submission of a later frame, which recorded nothing, does not settle it");

    watch.beginFrame();
    watch.record();
    watch.submit();
    watch.beginFrame();
    check(watch.getLosses() == 2, "a frame after one that was submitted finds nothing lost");
  }

  // Many that start together and change in every frame
  void testMany(const size_t count)
  {
    std::vector<BlasRefits> all(count);
    std::vector<size_t> sinceBuild(count, 0);
    const size_t allowed = BlasRefits::rebuildsPerFrame(count);
    size_t mostBuilt = 0;
    size_t longest = 0;

    for (size_t frame = 0; frame < 1000; ++frame)
    {
      size_t rebuilds = allowed;
      size_t built = 0;

      for (size_t i = 0; i < count; ++i)
      {
        all[i].changeShape();
        const bool build = all[i].update(rebuilds) == Action::build;
        built += build ? 1 : 0;
        sinceBuild[i] = build ? 0 : sinceBuild[i] + 1;
        longest = std::max(longest, sinceBuild[i]);
      }

      mostBuilt = frame == 0 ? 0 : std::max(mostBuilt, built);
      check(frame > 0 || built == count, "all are built in the first frame");
    }

    const std::string of = " of " + std::to_string(count);
    check(mostBuilt == allowed, "no frame builds more than its share" + of);
    check(longest >= BlasRefits::s_maxRefits && longest <= 2 * BlasRefits::s_maxRefits, "none waits for long" + of);
  }

  void testShare()
  {
    check(BlasRefits::rebuildsPerFrame(0) == 1 && BlasRefits::rebuildsPerFrame(1) == 1, "one may always be built");
    check(BlasRefits::rebuildsPerFrame(60) == 1 && BlasRefits::rebuildsPerFrame(61) == 2, "the share rounds up");
  }

  void testScratch()
  {
    constexpr size_t alignment = ScratchBatches::s_alignment;

    check(ScratchBatches::align(0) == 0 && ScratchBatches::align(1) == alignment &&
          ScratchBatches::align(alignment) == alignment, "sizes are aligned");

    ScratchBatches scratch(4 * alignment);
    const auto first = scratch.place(alignment + 1);
    const auto second = scratch.place(2 * alignment);
    const auto third = scratch.place(1);
    const auto fourth = scratch.place(4 * alignment);

    check(first.offset == 0 && !first.startsBatch, "the first is at the start");
    check(second.offset == 2 * alignment && !second.startsBatch, "the second fills the buffer up");
    check(third.offset == 0 && third.startsBatch, "the third needs another batch");
    check(fourth.offset == 0 && fourth.startsBatch, "and so does one as large as the buffer");
  }

  void testCapacity()
  {
    constexpr size_t batch = ScratchBatches::s_batchBytes;

    check(ScratchBatches::capacityFor(1024, 512) == 1024, "a few builds run at once");
    check(ScratchBatches::capacityFor(10 * batch, 512) == batch, "many take no more than a batch");
    check(ScratchBatches::capacityFor(3 * batch, 2 * batch) == 2 * batch, "but the largest fits");
  }

} // namespace

int main()
{
  testOne();
  testOtherTriangles();
  testDueAtOnce();
  testSubmissions();
  testShare();
  testMany(1);
  testMany(200);
  testMany(1000);
  testScratch();
  testCapacity();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
