// Headless checks of the device memory budget (MemoryBudget.h), the message of an allocation that fails for good
// (MemoryShortage.h), what happens before it does (MemoryReclaimer.h), with a fake heap and frame timeline and the
// engine's own deferred destruction queue, and when work that went without memory asks again (MemoryRetry.h). No engine,
// no GPU: ctest runs this.
#include <components/logicalDevice/DeferredDestructionQueue.h>
#include <components/logicalDevice/MemoryBudget.h>
#include <components/logicalDevice/MemoryReclaimer.h>
#include <components/logicalDevice/MemoryRecovery.h>
#include <components/logicalDevice/MemoryRetry.h>
#include <components/logicalDevice/MemoryShortage.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

  int s_failures = 0;

  void check(const bool condition,
             const char* what,
             const int line)
  {
    if (!condition)
    {
      std::cerr << "FAIL line " << line << ": " << what << std::endl;
      ++s_failures;
    }
  }

#define CHECK(condition) check((condition), #condition, __LINE__)

  constexpr uint64_t MiB = 1024 * 1024;

  void testEffectiveBudget()
  {
    // The driver's budget less the headroom, or three quarters of the heap
    CHECK(vke::effectiveMemoryBudget(true, 6400 * MiB, 0) == 6000 * MiB);
    CHECK(vke::effectiveMemoryBudget(false, 8000 * MiB, 0) == 6000 * MiB);

    // A request is taken as it is, up to what there is
    CHECK(vke::effectiveMemoryBudget(true, 6400 * MiB, 1000 * MiB) == 1000 * MiB);
    CHECK(vke::effectiveMemoryBudget(true, 6400 * MiB, 6300 * MiB) == 6300 * MiB);
    CHECK(vke::effectiveMemoryBudget(true, 6400 * MiB, 9000 * MiB) == 6400 * MiB);
    CHECK(vke::effectiveMemoryBudget(false, 8000 * MiB, 7000 * MiB) == 7000 * MiB);

    CHECK(vke::effectiveMemoryBudget(true, 0, 0) == 0);
  }

  void testPressure()
  {
    using enum vke::MemoryPressure;

    CHECK(vke::memoryPressure(0, 1000) == comfortable);
    CHECK(vke::memoryPressure(899, 1000) == comfortable);
    CHECK(vke::memoryPressure(900, 1000) == nearBudget);
    CHECK(vke::memoryPressure(1000, 1000) == nearBudget);
    CHECK(vke::memoryPressure(1001, 1000) == overBudget);
    CHECK(vke::memoryPressure(1, 0) == overBudget);

    CHECK(vke::memoryPressureName(overBudget) == std::string("over budget"));
  }

  void testRoom()
  {
    CHECK(vke::memoryRoom(300, 1000) == 700);
    CHECK(vke::memoryRoom(1000, 1000) == 0);
    CHECK(vke::memoryRoom(1200, 1000) == 0);
  }

  // Frames until the retry is due, up to most
  int framesUntilDue(vke::MemoryRetry& retry,
                     const uint64_t roomBytes,
                     const int most)
  {
    int frames = 0;

    while (frames < most && !retry.isDue(roomBytes))
    {
      ++frames;
    }

    return frames;
  }

  void testRetryWaits()
  {
    vke::MemoryRetry retry(4, 10);
    CHECK(retry.isDue(0));
    CHECK(!retry.hasFailed());

    // Twice as long after each failure in a row, up to the longest
    for (const int wait : { 4, 8, 10, 10 })
    {
      retry.fail(0);
      CHECK(retry.hasFailed());
      CHECK(framesUntilDue(retry, 0, 100) == wait);
      CHECK(retry.isDue(0));
    }

    retry.succeed();
    CHECK(retry.isDue(0));
    CHECK(!retry.hasFailed());

    retry.fail(0);
    CHECK(framesUntilDue(retry, 0, 100) == 4);
  }

  void testRetryNeedsRoom()
  {
    vke::MemoryRetry retry(4, 1000);
    retry.fail(80 * MiB);

    // What does not fit is never tried again, however long it takes
    CHECK(framesUntilDue(retry, 99 * MiB, 10'000) == 10'000);
    CHECK(retry.isDue(100 * MiB));

    // Room alone is not enough: it was there when the allocation failed, so the budget is not what stands in the way
    retry.fail(80 * MiB);
    CHECK(framesUntilDue(retry, 1000 * MiB, 100) == 8);
  }

  void testDescription()
  {
    const std::string message = vke::describeMemoryShortage({
      .requestBytes = 1536 * MiB,
      .image = false,
      .deviceLocal = true,
      .engineUsedBytes = 5000 * MiB,
      .engineReservedBytes = 5100 * MiB + MiB / 2,
      .allocationCount = 321,
      .maxAllocationCount = 4096,
      .usageBytes = 5400 * MiB,
      .budgetBytes = 6000 * MiB
    });

    for (const char* part : { "a buffer of 1536.0 MiB (device-local)", "5000.0 MiB", "5100.5 MiB", "321 of 4096",
                              "5400.0 MiB", "6000.0 MiB" })
    {
      CHECK(message.find(part) != std::string::npos);
    }

    CHECK(vke::describeMemoryShortage({ .image = true, .deviceLocal = false }).find("an image of 0.0 MiB (host-visible)") !=
          std::string::npos);
  }

  // Frames, deferred destruction and a heap that refuses what doesn't fit, wired as LogicalDevice wires them
  struct FakeDevice {
    uint64_t heapBytes = 100;
    uint64_t usedBytes = 0;
    uint64_t currentFrame = 0;
    uint64_t submittedFrame = 0;
    uint64_t completedFrame = 0;
    int waits = 0;
    int attempts = 0;
    vke::DeferredDestructionQueue retired;
    vke::MemoryReclaimer reclaimer;

    void beginFrame()
    {
      retired.beginFrame(++currentFrame, completedFrame);
    }

    void submitFrame()
    {
      submittedFrame = currentFrame;
    }

    bool tryAllocate(const uint64_t bytes)
    {
      ++attempts;

      if (usedBytes + bytes > heapBytes)
      {
        return false;
      }

      usedBytes += bytes;

      return true;
    }

    bool allocate(const uint64_t bytes,
                  const vke::MemoryRecovery recovery = vke::MemoryRecovery::reclaim)
    {
      return tryAllocate(bytes) || reclaimer.retry(recovery, bytes,
                                                   [this, bytes] { return tryAllocate(bytes); },
                                                   [this](const bool wait) { return drain(wait); },
                                                   [this] { return currentFrame == submittedFrame; });
    }

    size_t drain(const bool wait)
    {
      if (retired.empty())
      {
        return 0;
      }

      if (wait)
      {
        ++waits;
        completedFrame = std::max(completedFrame, submittedFrame);
      }

      return retired.destroyCompleted(completedFrame);
    }
  };

  // Memory given back when the last reference goes, like a buffer's
  std::shared_ptr<void> makeResource(FakeDevice& device,
                                     const uint64_t bytes)
  {
    CHECK(device.allocate(bytes));

    return { &device, [bytes](FakeDevice* owner) { owner->usedBytes -= bytes; } };
  }

  void testRetiredMemoryComesBack()
  {
    FakeDevice device;
    device.beginFrame();
    device.retired.push(makeResource(device, 60));
    device.submitFrame();

    CHECK(device.allocate(80));
    CHECK(device.waits == 1);
    CHECK(device.usedBytes == 80);
    CHECK(device.retired.empty());
  }

  void testFinishedFramesNeedNoWait()
  {
    FakeDevice device;
    device.beginFrame();
    device.retired.push(makeResource(device, 60));
    device.submitFrame();
    device.completedFrame = 1;

    CHECK(device.allocate(80));
    CHECK(device.waits == 0);
  }

  // While a frame is recorded, what it may use stays, and only the frames before it are waited for
  void testWhileRecording()
  {
    FakeDevice device;
    int reclaims = 0;
    device.reclaimer.add([&reclaims](uint64_t) { ++reclaims; return false; });

    device.beginFrame();
    device.retired.push(makeResource(device, 40));
    device.submitFrame();
    device.beginFrame();
    device.retired.push(makeResource(device, 40));

    CHECK(device.allocate(60));
    CHECK(device.usedBytes == 100);
    CHECK(device.completedFrame == 1);

    CHECK(!device.allocate(10));
    CHECK(!device.retired.empty());
    CHECK(reclaims == 0);
  }

  // A resource the frame being recorded has not used comes back within it
  void testPreviousFrameWhileRecording()
  {
    FakeDevice device;
    device.beginFrame();
    auto resource = makeResource(device, 60);
    device.submitFrame();
    device.beginFrame();
    device.retired.pushFromPreviousFrame(std::move(resource));

    CHECK(device.allocate(80));
    CHECK(device.waits == 1);
    CHECK(device.completedFrame == 1);
  }

  // A caller with a fallback pays for the attempt alone, though there is memory to get back
  void testWithoutRecovery()
  {
    FakeDevice device;
    int reclaims = 0;
    device.reclaimer.add([&reclaims](uint64_t) { ++reclaims; return false; });

    device.beginFrame();
    device.retired.push(makeResource(device, 60));
    device.submitFrame();
    device.completedFrame = 1;

    CHECK(!device.allocate(80, vke::MemoryRecovery::none));
    CHECK(device.attempts == 2);
    CHECK(device.waits == 0);
    CHECK(reclaims == 0);
    CHECK(!device.retired.empty());

    CHECK(device.allocate(40, vke::MemoryRecovery::none));
    CHECK(device.allocate(60));
  }

  void testNothingToFree()
  {
    FakeDevice device;
    CHECK(!device.allocate(101));
    CHECK(device.attempts == 1);
    CHECK(device.waits == 0);

    // Freed, but not enough: gives up rather than going round
    device.retired.push(makeResource(device, 60));
    CHECK(!device.allocate(101));
    CHECK(device.usedBytes == 0);
  }

  // The owner can retire the model only once the render object that holds it is destroyed
  void testReclaimersGoAgain()
  {
    FakeDevice device;
    device.beginFrame();
    device.submitFrame();

    struct Object {
      std::shared_ptr<void> model;
    };

    std::vector<std::shared_ptr<void>> released { makeResource(device, 90) };
    released.push_back(std::make_shared<Object>(Object { released.front() }));

    const auto id = device.reclaimer.add([&device, &released](uint64_t) {
      std::vector<std::shared_ptr<void>> kept;

      for (auto& resource : released)
      {
        if (resource.use_count() == 1)
        {
          device.retired.push(std::move(resource));
        }
        else
        {
          kept.push_back(std::move(resource));
        }
      }

      released = std::move(kept);

      return false;
    });

    CHECK(device.allocate(50));
    CHECK(released.empty());
    CHECK(device.usedBytes == 50);

    device.reclaimer.remove(id);
    device.usedBytes = 0;
    released.push_back(makeResource(device, 90));
    CHECK(!device.allocate(50));
    CHECK(released.size() == 1);
  }

  // The second gives up something in use, so it is asked only when the first had too little, and again until it is enough
  void testReclaimersInOrder()
  {
    FakeDevice device;
    device.beginFrame();
    device.submitFrame();

    std::shared_ptr<void> released = makeResource(device, 30);
    device.usedBytes += 70;

    uint64_t wanted = 0;
    int calls = 0;
    int left = 2;

    device.reclaimer.add([&device, &released](uint64_t) {
      if (released)
      {
        device.retired.push(std::move(released));
      }

      return false;
    });

    // Frees it itself, a part at a time
    device.reclaimer.add([&](const uint64_t bytes) {
      ++calls;
      wanted = bytes;

      if (left == 0)
      {
        return false;
      }

      --left;
      device.usedBytes -= 20;

      return true;
    });

    CHECK(device.allocate(20));
    CHECK(calls == 0);

    CHECK(device.allocate(45));
    CHECK(calls == 2);
    CHECK(wanted == 45);

    // Nothing is left, so it ends
    CHECK(!device.allocate(50));
    CHECK(calls == 3);
  }

  void testReentry()
  {
    FakeDevice device;
    device.beginFrame();
    device.submitFrame();
    device.retired.push(makeResource(device, 90));

    int calls = 0;
    bool nested = true;

    device.reclaimer.add([&device, &calls, &nested](uint64_t) {
      ++calls;
      nested = device.allocate(200);

      return false;
    });

    CHECK(!device.allocate(105));
    CHECK(calls == 2);
    CHECK(!nested);
    CHECK(device.allocate(95));
    CHECK(calls == 2);
  }

  void testThrowingReclaimer()
  {
    FakeDevice device;
    device.usedBytes = 100;
    const auto id = device.reclaimer.add([](uint64_t) -> bool { throw std::runtime_error("reclaim"); });

    bool thrown = false;

    try
    {
      static_cast<void>(device.allocate(10));
    }
    catch (const std::runtime_error&)
    {
      thrown = true;
    }

    CHECK(thrown);

    // The next failure reclaims as usual
    device.reclaimer.remove(id);
    device.usedBytes = 0;
    device.retired.push(makeResource(device, 100));
    CHECK(device.allocate(10));
  }

  void testOtherThread()
  {
    FakeDevice device;
    device.retired.push(makeResource(device, 60));

    bool allocated = true;
    std::thread([&device, &allocated] { allocated = device.allocate(80); }).join();

    CHECK(!allocated);
    CHECK(device.attempts == 2);
    CHECK(!device.retired.empty());
    CHECK(device.allocate(80));
  }

  // The other thread starts before the retry and is let go by a relaxed flag, so nothing but the reclaimer itself orders
  // its call with the retry: a thread sanitizer reports what the two share
  void testOtherThreadDuringRetry()
  {
    vke::MemoryReclaimer reclaimer;
    std::atomic<bool> retrying = false;
    bool refused = false;
    int calls = 0;

    std::thread other([&reclaimer, &retrying, &refused, &calls] {
      while (!retrying.load(std::memory_order_relaxed))
      {
        std::this_thread::yield();
      }

      refused = !reclaimer.retry(vke::MemoryRecovery::reclaim, 1,
                                 [&calls] { ++calls; return true; },
                                 [&calls](bool) { ++calls; return size_t { 1 }; },
                                 [&calls] { ++calls; return true; });
    });

    const bool allocated = reclaimer.retry(vke::MemoryRecovery::reclaim, 1,
                                           [] { return true; },
                                           [&retrying, &other](bool) {
                                             retrying.store(true, std::memory_order_relaxed);
                                             other.join();

                                             return size_t { 1 };
                                           },
                                           [] { return true; });

    CHECK(allocated);
    CHECK(refused);
    CHECK(calls == 0);
  }

} // namespace

int main()
{
  testEffectiveBudget();
  testPressure();
  testRoom();
  testRetryWaits();
  testRetryNeedsRoom();
  testDescription();
  testRetiredMemoryComesBack();
  testFinishedFramesNeedNoWait();
  testWhileRecording();
  testPreviousFrameWhileRecording();
  testWithoutRecovery();
  testNothingToFree();
  testReclaimersGoAgain();
  testReclaimersInOrder();
  testReentry();
  testThrowingReclaimer();
  testOtherThread();
  testOtherThreadDuringRetry();

  if (s_failures > 0)
  {
    std::cerr << s_failures << " checks failed" << std::endl;
    return EXIT_FAILURE;
  }

  std::cout << "memoryBudget: all checks passed" << std::endl;

  return EXIT_SUCCESS;
}
