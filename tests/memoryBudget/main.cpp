// Headless checks of the device memory budget (MemoryBudget.h), the message of an allocation that fails for good
// (MemoryShortage.h) and what happens before it does (MemoryReclaimer.h), with a fake heap and frame timeline and the
// engine's own deferred destruction queue. No engine, no GPU: ctest runs this.
#include <components/logicalDevice/DeferredDestructionQueue.h>
#include <components/logicalDevice/MemoryBudget.h>
#include <components/logicalDevice/MemoryReclaimer.h>
#include <components/logicalDevice/MemoryShortage.h>
#include <algorithm>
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

    bool allocate(const uint64_t bytes)
    {
      return tryAllocate(bytes) || reclaimer.retry([this, bytes] { return tryAllocate(bytes); },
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
    device.reclaimer.add([&reclaims] { ++reclaims; });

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

    const auto id = device.reclaimer.add([&device, &released] {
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

  void testReentry()
  {
    FakeDevice device;
    device.beginFrame();
    device.submitFrame();
    device.retired.push(makeResource(device, 90));

    int calls = 0;
    bool nested = true;

    device.reclaimer.add([&device, &calls, &nested] {
      ++calls;
      nested = device.allocate(50);
    });

    CHECK(device.allocate(95));
    CHECK(calls == 1);
    CHECK(!nested);
  }

  void testThrowingReclaimer()
  {
    FakeDevice device;
    device.usedBytes = 100;
    const auto id = device.reclaimer.add([] { throw std::runtime_error("reclaim"); });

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

} // namespace

int main()
{
  testEffectiveBudget();
  testPressure();
  testDescription();
  testRetiredMemoryComesBack();
  testFinishedFramesNeedNoWait();
  testWhileRecording();
  testPreviousFrameWhileRecording();
  testNothingToFree();
  testReclaimersGoAgain();
  testReentry();
  testThrowingReclaimer();
  testOtherThread();

  if (s_failures > 0)
  {
    std::cerr << s_failures << " checks failed" << std::endl;
    return EXIT_FAILURE;
  }

  std::cout << "memoryBudget: all checks passed" << std::endl;

  return EXIT_SUCCESS;
}
