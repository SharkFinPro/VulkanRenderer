// Headless checks of UploadSchedule, the FIFO with a per-frame byte budget behind the upload queue, and of how large
// uploads and textures' mip levels are split to fit it. No engine, no GPU: ctest runs this.
#include "source/utilities/UploadSchedule.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <random>
#include <span>
#include <vector>

namespace {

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

  using Schedule = vke::UploadSchedule<int>;

  // Takes one frame's share and returns the ids in the order they were taken.
  std::vector<int> takeFrame(Schedule& schedule,
                             const uint64_t budget,
                             uint64_t* bytesTaken = nullptr)
  {
    std::vector<int> ids;
    const uint64_t bytes = schedule.take(budget, [&ids](int&& id) {
      ids.push_back(id);
    });

    if (bytesTaken != nullptr)
    {
      *bytesTaken = bytes;
    }

    return ids;
  }

  void checkEmpty()
  {
    Schedule schedule;
    int calls = 0;

    const uint64_t bytes = schedule.take(100, [&calls](int&&) {
      ++calls;
    });

    check(bytes == 0, "empty take returns 0");
    check(calls == 0, "empty take calls nothing");
    check(schedule.empty() && schedule.size() == 0 && schedule.pendingBytes() == 0, "empty bookkeeping");
  }

  void checkOrderWithinAndAcrossFrames()
  {
    Schedule schedule;
    for (int id = 0; id < 6; ++id)
    {
      schedule.push(id, 10);
    }

    check(takeFrame(schedule, 30) == std::vector<int> { 0, 1, 2 }, "first frame takes the oldest three");
    check(takeFrame(schedule, 30) == std::vector<int> { 3, 4, 5 }, "second frame continues in order");
    check(schedule.empty(), "all taken");
  }

  void checkExactBudget()
  {
    Schedule schedule;
    schedule.push(0, 40);
    schedule.push(1, 60);
    schedule.push(2, 1);

    uint64_t bytes = 0;
    check(takeFrame(schedule, 100, &bytes) == std::vector<int> { 0, 1 }, "items summing to exactly the budget are taken");
    check(bytes == 100, "exact budget reports the bytes");
    check(takeFrame(schedule, 100) == std::vector<int> { 2 }, "the next item waits for the next frame");
  }

  void checkCarryOver()
  {
    Schedule schedule;
    schedule.push(0, 60);
    schedule.push(1, 60);

    check(takeFrame(schedule, 100) == std::vector<int> { 0 }, "the second item does not fit");

    schedule.push(2, 10);

    // 2 would fit beside 1 only if it jumped the queue; 1 goes first.
    check(takeFrame(schedule, 100) == std::vector<int> { 1, 2 }, "what waited is taken before newer items");
    check(schedule.empty(), "carry-over drained");
  }

  void checkNoSkippingAhead()
  {
    Schedule schedule;
    schedule.push(0, 50);
    schedule.push(1, 80);
    schedule.push(2, 10);

    check(takeFrame(schedule, 100) == std::vector<int> { 0 }, "stops at the first item that does not fit");
    check(schedule.size() == 2 && schedule.pendingBytes() == 90, "skipped-over items stay queued");
    check(takeFrame(schedule, 100) == std::vector<int> { 1, 2 }, "the small item stays behind the big one");
  }

  void checkOversizedHead()
  {
    Schedule schedule;
    schedule.push(0, 500);
    schedule.push(1, 1);

    uint64_t bytes = 0;
    check(takeFrame(schedule, 100, &bytes) == std::vector<int> { 0 }, "an oversized head goes alone");
    check(bytes == 500, "the oversized upload reports its own size");
    check(takeFrame(schedule, 100) == std::vector<int> { 1 }, "the next frame resumes normally");
  }

  void checkOversizedBehindSmallerWaits()
  {
    Schedule schedule;
    schedule.push(0, 10);
    schedule.push(1, 500);
    schedule.push(2, 10);

    check(takeFrame(schedule, 100) == std::vector<int> { 0 }, "an oversized item behind a smaller one waits");
    check(takeFrame(schedule, 100) == std::vector<int> { 1 }, "then goes alone in a frame of its own");
    check(takeFrame(schedule, 100) == std::vector<int> { 2 }, "and the item behind it follows");
  }

  void checkZeroBudget()
  {
    Schedule schedule;
    for (int id = 0; id < 4; ++id)
    {
      schedule.push(id, 8);
    }

    for (int id = 0; id < 4; ++id)
    {
      check(takeFrame(schedule, 0) == std::vector<int> { id }, "a zero budget takes exactly one per call");
    }

    check(schedule.empty(), "zero budget drains one at a time");
  }

  void checkBookkeeping()
  {
    Schedule schedule;
    schedule.push(0, 30);
    schedule.push(1, 20);
    schedule.push(2, 10);

    check(schedule.size() == 3 && schedule.pendingBytes() == 60 && !schedule.empty(), "bookkeeping after push");

    static_cast<void>(takeFrame(schedule, 50));

    check(schedule.size() == 1 && schedule.pendingBytes() == 10, "bookkeeping after take");

    schedule.clear();

    check(schedule.empty() && schedule.pendingBytes() == 0, "bookkeeping after clear");
  }

  void checkMoveOnlyItems()
  {
    vke::UploadSchedule<std::unique_ptr<int>> schedule;
    schedule.push(std::make_unique<int>(7), 4);

    int value = 0;
    schedule.take(4, [&value](std::unique_ptr<int>&& item) {
      value = *item;
    });

    check(value == 7, "move-only items are taken");
  }

  // What an abandoned frame recorded must come again, whole and alone
  void checkBatches()
  {
    Schedule schedule;
    std::vector<int> done;
    const auto confirm = [&] { schedule.confirmBatch([&](const int item) { done.push_back(item); }); };
    const auto batch = [&](const uint64_t budget) {
      const std::span<int> items = schedule.takeBatch(budget);

      return std::vector<int>(items.begin(), items.end());
    };

    check(batch(100).empty() && schedule.empty(), "an empty schedule has an empty batch");

    schedule.push(1, 40);
    schedule.push(2, 50);
    schedule.push(3, 60);

    check(batch(100) == std::vector { 1, 2 }, "a batch holds what the budget allows");
    check(schedule.size() == 3 && schedule.pendingBytes() == 150, "a batch stays pending until it is confirmed");

    schedule.push(4, 5);
    check(batch(1000) == std::vector { 1, 2 }, "a batch that was not confirmed comes again, with nothing added");

    confirm();
    check(done == std::vector { 1, 2 }, "confirming hands out the batch in order");
    check(schedule.size() == 2 && schedule.pendingBytes() == 65, "a confirmed batch is no longer pending");

    confirm();
    check(done.size() == 2, "confirming without a batch does nothing");

    check(batch(100) == std::vector { 3, 4 }, "the next batch goes on behind the last one");
    schedule.clear();
    check(schedule.empty() && schedule.pendingBytes() == 0 && batch(100).empty(), "clear drops the batch too");
  }

  void checkUploadPart()
  {
    constexpr uint64_t least = vke::s_minUploadPart;
    constexpr uint64_t budget = least * 8;

    check(vke::nextUploadPart(budget * 5, 0, budget) == budget, "a large upload's part is the budget");
    check(vke::nextUploadPart(100, 0, budget) == 100, "a small upload is one part");
    check(vke::nextUploadPart(budget * 5, least * 3, budget) == least * 5, "a part leaves room for what is pending");
    check(vke::nextUploadPart(budget * 5, budget, budget) == 0, "a full frame takes no part");
    check(vke::nextUploadPart(budget * 5, budget * 9, budget) == 0, "nor does one with more pending than its budget");
    check(vke::nextUploadPart(budget * 5, budget - least + 1, budget) == 0, "a sliver of room is not worth a part");
    check(vke::nextUploadPart(100, budget - 100, budget) == 100, "unless it holds the rest");
    check(vke::nextUploadPart(0, 0, budget) == 0, "nothing left is no part");
    check(vke::nextUploadPart(budget, 0, 0) == least, "a tiny budget still makes progress");
    check(vke::nextUploadPart(budget, 1, 0) == 0, "one part at a time");
  }

  // An upload in parts beside others, frame by frame as the model levels' are made
  void checkPartsKeepToTheBudget()
  {
    constexpr uint64_t budget = vke::s_minUploadPart * 4;
    constexpr uint64_t total = budget * 6 + 12;

    Schedule schedule;
    uint64_t remaining = total;
    uint64_t largestFrame = 0;
    uint64_t arrived = 0;
    int parts = 0;

    // Bounded, so a rule that stops making progress fails here instead of hanging
    for (int frame = 0; frame < 100 && (remaining > 0 || !schedule.empty()); ++frame)
    {
      schedule.push(-1, budget / 4);

      const uint64_t part = vke::nextUploadPart(remaining, schedule.pendingBytes(), budget);

      if (part > 0)
      {
        schedule.push(static_cast<int>(part), part);
        remaining -= part;
        ++parts;
      }

      uint64_t bytes = 0;

      for (const int id : takeFrame(schedule, budget, &bytes))
      {
        arrived += id > 0 ? static_cast<uint64_t>(id) : 0;
      }

      largestFrame = std::max(largestFrame, bytes);
    }

    check(remaining == 0 && arrived == total, "an upload in parts arrives whole");
    check(largestFrame == budget, "no frame uploads more than its budget, and full ones all of it");
    check(parts == 9, "in no more parts than the room beside the other uploads needs");
  }

  // Follows the rows a cursor gives, which must be those of every level exactly once, coarsest level first
  struct MipRowFollower {
    uint32_t width = 0;
    uint32_t height = 0;
    // The row that must come next
    uint32_t level = 0;
    uint32_t row = 0;
    // Of the current part
    uint64_t offset = 0;
    uint32_t rowsInPart = 0;
    bool inOrder = true;
    bool packed = true;

    void operator()(const vke::MipRows& taken)
    {
      const uint64_t rowBytes = static_cast<uint64_t>(std::max(width >> taken.level, 1u)) * 4;

      inOrder = inOrder && taken.level == level && taken.firstRow == row;
      packed = packed && taken.offset == offset && taken.bytes == taken.rowCount * rowBytes;
      offset += taken.bytes;
      rowsInPart += taken.rowCount;
      row += taken.rowCount;

      if (row == std::max(height >> level, 1u))
      {
        row = 0;
        --level;
      }
    }
  };

  void checkMipParts(const uint32_t width,
                     const uint32_t height,
                     const uint32_t levels,
                     const uint64_t allowed)
  {
    vke::MipUploadCursor cursor(width, height, levels, {});
    MipRowFollower rows { .width = width, .height = height, .level = levels - 1 };
    const uint64_t total = cursor.remainingBytes();
    uint64_t arrived = 0;
    bool bounded = true;

    for (int part = 0; part < 100000 && cursor.remainingBytes() > 0; ++part)
    {
      const uint64_t announced = cursor.nextPartBytes(allowed);

      rows.offset = 0;
      rows.rowsInPart = 0;

      const uint64_t bytes = cursor.take(allowed, rows);

      bounded = bounded && bytes > 0 && bytes == announced && (bytes <= allowed || rows.rowsInPart == 1);
      arrived += bytes;
    }

    check(rows.inOrder, "mip rows go coarsest level first, each once");
    check(rows.packed, "the rows of a part are packed");
    check(bounded, "a part keeps to what is allowed, unless a row is larger");
    check(arrived == total && cursor.remainingBytes() == 0 && rows.level == 0xFFFFFFFFu, "every level arrives whole");
  }

  void checkMipUpload()
  {
    check(vke::MipUploadCursor(4, 4, 3, {}).remainingBytes() == 84, "the bytes of a chain");
    check(vke::MipUploadCursor(1024, 512, 1, {}).remainingBytes() == 1024 * 512 * 4, "and of its finest level alone");

    checkMipParts(256, 256, 9, uint64_t { 1 } << 40);
    checkMipParts(256, 256, 9, 10000);
    checkMipParts(613, 2030, 4, 65536);
    checkMipParts(1, 37, 6, 12);
    checkMipParts(37, 1, 6, 12);
    checkMipParts(64, 64, 2, 1);

    vke::MipUploadCursor cursor(64, 64, 2, {});
    int calls = 0;

    check(cursor.take(0, [&calls](const vke::MipRows&) { ++calls; }) == 0 && calls == 0, "nothing allowed, no rows");
    check(vke::MipUploadCursor(64, 64, 0, {}).take(100, [&calls](const vke::MipRows&) { ++calls; }) == 0 && calls == 0,
          "no levels, no rows");

    // The coarser level whole and the rest of the part from the finer one
    std::vector<vke::MipRows> rows;
    cursor.take(32 * 32 * 4 + 64 * 4 * 5 + 3, [&rows](const vke::MipRows& taken) { rows.push_back(taken); });

    check(rows.size() == 2 && rows[0].level == 1 && rows[0].rowCount == 32 && rows[1].level == 0 &&
          rows[1].rowCount == 5 && rows[1].width == 64 && rows[1].offset == 32 * 32 * 4, "a part may span levels");
  }

  struct RandomRun {
    std::vector<uint64_t> sizes;
    std::vector<int> taken;
    uint64_t bytesIn = 0;
    uint64_t bytesOut = 0;
    bool budgetRespected = true;
    bool bookkeepingMatches = true;
  };

  void runRandomFrames(Schedule& schedule,
                       RandomRun& run)
  {
    std::mt19937 random(12345);
    std::uniform_int_distribution<uint64_t> sizeDistribution(0, 300);
    std::uniform_int_distribution<int> pushDistribution(0, 5);
    std::uniform_int_distribution<uint64_t> budgetDistribution(0, 400);

    for (int frame = 0; frame < 5000; ++frame)
    {
      const int pushes = pushDistribution(random);
      for (int i = 0; i < pushes; ++i)
      {
        const uint64_t bytes = sizeDistribution(random);
        schedule.push(static_cast<int>(run.sizes.size()), bytes);
        run.sizes.push_back(bytes);
        run.bytesIn += bytes;
      }

      const uint64_t budget = budgetDistribution(random);
      uint64_t frameBytes = 0;
      const std::vector<int> ids = takeFrame(schedule, budget, &frameBytes);

      uint64_t sum = 0;
      for (const int id : ids)
      {
        run.taken.push_back(id);
        sum += run.sizes[static_cast<size_t>(id)];
      }

      run.bytesOut += frameBytes;
      run.bookkeepingMatches = run.bookkeepingMatches && sum == frameBytes &&
                               schedule.pendingBytes() == run.bytesIn - run.bytesOut &&
                               schedule.size() == run.sizes.size() - run.taken.size();

      // Within budget, unless a single oversized item went alone.
      if (sum > budget && ids.size() != 1)
      {
        run.budgetRespected = false;
      }
    }
  }

  // Bounded, so a take() that stops making progress fails here instead of hanging.
  void drainRemaining(Schedule& schedule,
                      RandomRun& run)
  {
    for (int frame = 0; frame < 100000 && !schedule.empty(); ++frame)
    {
      uint64_t frameBytes = 0;
      for (const int id : takeFrame(schedule, 250, &frameBytes))
      {
        run.taken.push_back(id);
      }

      run.bytesOut += frameBytes;
    }
  }

  void checkRandomized()
  {
    Schedule schedule;
    RandomRun run;

    runRandomFrames(schedule, run);
    drainRemaining(schedule, run);

    bool inOrder = run.taken.size() == run.sizes.size();
    for (size_t i = 0; inOrder && i < run.taken.size(); ++i)
    {
      inOrder = run.taken[i] == static_cast<int>(i);
    }

    check(schedule.empty(), "everything drains");
    check(inOrder, "every id taken exactly once, in order");
    check(run.bytesIn == run.bytesOut, "bytes in equal bytes taken");
    check(run.budgetRespected, "no frame exceeds the budget except a lone oversized item");
    check(run.bookkeepingMatches, "bookkeeping matches every frame");
    check(schedule.pendingBytes() == 0, "nothing pending at the end");
  }

} // namespace

int main()
{
  checkEmpty();
  checkOrderWithinAndAcrossFrames();
  checkExactBudget();
  checkCarryOver();
  checkNoSkippingAhead();
  checkOversizedHead();
  checkOversizedBehindSmallerWaits();
  checkZeroBudget();
  checkBookkeeping();
  checkMoveOnlyItems();
  checkBatches();
  checkUploadPart();
  checkPartsKeepToTheBudget();
  checkMipUpload();
  checkRandomized();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
