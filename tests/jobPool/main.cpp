// Headless checks of the job pool, cancellation tokens and completion queue. No engine, no GPU: ctest runs this.
// Every wait has a timeout that records a failure instead of hanging.
#include "Allocations.h"
#include "source/utilities/CompletionQueue.h"
#include "source/utilities/JobPool.h"
#include "source/utilities/ParallelFor.h"
#include "source/utilities/ParallelRanges.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

  using vke::CancellationToken;
  using vke::CompletionQueue;
  using vke::Job;
  using vke::JobPool;

  constexpr auto TIMEOUT = std::chrono::seconds(10);

  // Timed waits use the system clock: GCC 11's ThreadSanitizer does not see steady-clock waits release their mutex
  // and reports false races.
  std::chrono::system_clock::time_point timeoutDeadline()
  {
    return std::chrono::system_clock::now() + TIMEOUT;
  }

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

  // Blocks jobs until released.
  class Gate {
  public:
    void release()
    {
      {
        const std::lock_guard lock(m_mutex);
        m_open = true;
      }

      m_cv.notify_all();
    }

    bool wait()
    {
      std::unique_lock lock(m_mutex);
      return m_cv.wait_until(lock, timeoutDeadline(), [this] { return m_open; });
    }

  private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_open = false;
  };

  // Counts events and lets the main thread wait for a number of them.
  class Counter {
  public:
    void add()
    {
      {
        const std::lock_guard lock(m_mutex);
        ++m_count;
      }

      m_cv.notify_all();
    }

    bool waitFor(const int target)
    {
      std::unique_lock lock(m_mutex);
      return m_cv.wait_until(lock, timeoutDeadline(), [this, target] { return m_count >= target; });
    }

  private:
    std::mutex m_mutex;
    std::condition_variable m_cv;
    int m_count = 0;
  };

  // Occupies a pool's worker until the gate opens; returns once the worker is inside the job.
  void blockWorker(JobPool& pool,
                   Gate& gate,
                   Counter& started)
  {
    pool.submit([&gate, &started] {
      started.add();
      gate.wait();
    });
  }

  void checkEveryJobRunsOnce()
  {
    constexpr int N = 10000;
    std::vector<std::atomic<int>> counts(N);
    Counter done;

    {
      JobPool pool(4);

      for (int i = 0; i < N; ++i)
      {
        pool.submit([&counts, &done, i] {
          ++counts[i];
          done.add();
        });
      }

      check(done.waitFor(N), "all jobs finish");
      check(pool.pendingCount() == 0, "nothing is pending once all jobs finished");
    }

    int total = 0;
    bool allOnce = true;
    for (const auto& count : counts)
    {
      total += count.load();
      allOnce = allOnce && count.load() == 1;
    }

    check(allOnce, "every job ran exactly once");
    check(total == N, "the run count equals the submit count");
  }

  void checkCompletionQueue()
  {
    constexpr int N = 5000;
    CompletionQueue<int> queue;
    std::vector<int> seen(N, 0);
    int received = 0;

    {
      JobPool pool(4);

      for (int i = 0; i < N; ++i)
      {
        pool.submit([&queue, i] { queue.push(i); });
      }

      const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
      while (received < N && std::chrono::steady_clock::now() < deadline)
      {
        queue.drain([&seen, &received](const int index) {
          ++seen[index];
          ++received;
        });
        std::this_thread::yield();
      }
    }

    check(received == N, "every result reaches the completion queue");
    check(std::all_of(seen.begin(), seen.end(), [](const int count) { return count == 1; }),
          "every result is delivered exactly once");
    check(queue.size() == 0, "nothing is left in the completion queue");

  }

  void checkCompletionQueueDrain()
  {
    CompletionQueue<int> ordered;
    for (int i = 0; i < 10; ++i)
    {
      ordered.push(i);
    }

    std::vector<int> order;
    ordered.drain([&order](const int value) { order.push_back(value); });
    std::vector<int> expected(10);
    std::iota(expected.begin(), expected.end(), 0);
    check(order == expected, "drain delivers in push order");

    // A callback that pushes would deadlock if drain held the lock; the push must land in the next drain.
    CompletionQueue<int> reentrant;
    reentrant.push(1);
    std::vector<int> first;
    reentrant.drain([&reentrant, &first](const int value) {
      first.push_back(value);
      reentrant.push(value + 1);
    });
    check(first == std::vector<int>{ 1 }, "a push made while draining is not delivered by the same drain");
    check(reentrant.size() == 1, "a push made while draining waits for the next drain");

    std::vector<int> second;
    reentrant.drain([&second](const int value) { second.push_back(value); });
    check(second == std::vector<int>{ 2 }, "a push made while draining arrives on the next drain");

    CompletionQueue<std::unique_ptr<int>> moveOnly;
    moveOnly.push(std::make_unique<int>(5));
    int got = 0;
    moveOnly.drain([&got](std::unique_ptr<int>& value) { got = *value; });
    check(got == 5, "the completion queue holds move-only results");
  }

  void checkPriorityOrder()
  {
    Gate gate;
    Counter started;
    Counter done;
    std::mutex orderMutex;
    std::vector<int> order;
    JobPool pool(1);

    blockWorker(pool, gate, started);
    check(started.waitFor(1), "the gate job starts");

    const auto record = [&](const int id) {
      return [&, id] {
        {
          const std::lock_guard lock(orderMutex);
          order.push_back(id);
        }

        done.add();
      };
    };

    const int priorities[] = { 0, 5, 0, 10, 5, 10, -1 };
    for (int id = 0; id < 7; ++id)
    {
      pool.submit(record(id), priorities[id]);
    }
    // No priority given means 0, after the earlier priority 0 jobs
    pool.submit(record(7));

    check(pool.pendingCount() == 8, "queued jobs are pending while the worker is blocked");

    gate.release();
    check(done.waitFor(8), "prioritized jobs finish");

    const std::vector<int> expected = { 3, 5, 1, 4, 0, 2, 7, 6 };
    check(order == expected, "higher priority runs first, FIFO within a priority");
  }

  void checkBatchSubmit()
  {
    Gate gate;
    Counter started;
    Counter done;
    std::mutex orderMutex;
    std::vector<int> order;
    CancellationToken token;
    JobPool pool(1);

    blockWorker(pool, gate, started);
    check(started.waitFor(1), "the batch's gate job starts");

    const auto record = [&](const int id) {
      return [&, id] {
        {
          const std::lock_guard lock(orderMutex);
          order.push_back(id);
        }

        done.add();
      };
    };

    std::vector<vke::PrioritizedJob> batch;
    batch.push_back({ record(0), 1 });
    batch.push_back({ vke::Job(), 9 });
    batch.push_back({ record(1), 2 });
    batch.push_back({ record(2), 1 });
    pool.submit(batch, token);

    check(pool.pendingCount() == 3, "a batch queues every job that is not empty");

    gate.release();
    check(done.waitFor(3), "batched jobs run");
    check(order == std::vector<int>({ 1, 0, 2 }), "in priority order, FIFO within a priority");

    token.cancel();
    batch.clear();
    batch.push_back({ record(3), 0 });
    pool.submit(batch, token);
    pool.submit(record(4));
    check(done.waitFor(4), "a job after a cancelled batch runs");
    check(order.back() == 4 && pool.cancelledCount() == 1, "the batch's token cancels its jobs");
  }

  // Many jobs, so the heap has to keep ties in submission order
  void checkFifoAcrossManyJobs()
  {
    constexpr int N = 600;
    Gate gate;
    Counter started;
    Counter done;
    std::mutex orderMutex;
    std::vector<int> order;
    JobPool pool(1);

    blockWorker(pool, gate, started);
    check(started.waitFor(1), "the second gate job starts");

    std::vector<int> expected(N);
    std::iota(expected.begin(), expected.end(), 0);

    for (int id = 0; id < N; ++id)
    {
      pool.submit([&, id] {
        {
          const std::lock_guard lock(orderMutex);
          order.push_back(id);
        }

        done.add();
      }, id % 3);
    }

    std::stable_sort(expected.begin(), expected.end(), [](const int a, const int b) { return a % 3 > b % 3; });

    gate.release();
    check(done.waitFor(N), "the many prioritized jobs finish");
    check(order == expected, "ties keep submission order across many jobs");
  }

  void checkCancellation()
  {
    // Declared before the pool, so they outlive its workers
    Gate gate;
    Counter started;
    Counter done;
    std::atomic<int> cancelledRan{ 0 };
    std::atomic<int> keptRan{ 0 };
    JobPool pool(1);

    blockWorker(pool, gate, started);
    check(started.waitFor(1), "the gate job starts before cancellation");

    CancellationToken token;
    check(!token.isCancelled(), "a new token is not cancelled");

    for (int i = 0; i < 5; ++i)
    {
      pool.submit([&cancelledRan] { ++cancelledRan; }, token);
    }

    const CancellationToken liveToken;
    pool.submit([&keptRan, &done] {
      ++keptRan;
      done.add();
    }, liveToken);

    pool.submit([&keptRan, &done] {
      ++keptRan;
      done.add();
    });

    // A copy shares the flag, and cancelling twice is harmless
    const CancellationToken copy = token;
    copy.cancel();
    token.cancel();
    check(token.isCancelled() && copy.isCancelled(), "cancelling a copy cancels every copy");

    gate.release();
    check(done.waitFor(2), "jobs queued after the cancelled ones run");

    check(cancelledRan == 0, "cancelled jobs never ran");
    check(pool.cancelledCount() == 5, "cancelledCount counts the dropped jobs");
    check(keptRan == 2, "uncancelled jobs ran");
    check(pool.failedCount() == 0, "a cancelled job is not a failure");
    check(!liveToken.isCancelled(), "cancelling one token leaves others alone");
  }

  void checkDestructionWithFullQueue()
  {
    constexpr int WORKERS = 2;
    constexpr int QUEUED = 1000;
    const auto sentinel = std::make_shared<int>(0);
    std::atomic<int> ran{ 0 };
    Gate gate;
    std::thread releaser;

    Counter started;

    {
      JobPool pool(WORKERS);

      for (int i = 0; i < WORKERS; ++i)
      {
        blockWorker(pool, gate, started);
      }

      check(started.waitFor(WORKERS), "both workers are blocked by gate jobs");

      for (int i = 0; i < QUEUED; ++i)
      {
        pool.submit([sentinel, &ran] { ++ran; });
      }

      check(pool.pendingCount() == QUEUED, "the queue is full when the pool is destroyed");

      // Opens the gate well after the destructor below has requested stop
      releaser = std::thread([&gate] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        gate.release();
      });
    }

    releaser.join();

    check(sentinel.use_count() == 1, "queued jobs are destroyed with the pool");
    check(ran < QUEUED, "queued jobs are not run by the destructor");
  }

  void checkThrowingJobs()
  {
    Counter done;
    std::atomic<bool> ran{ false };
    JobPool pool(1);

    pool.submit([] { throw std::runtime_error("expected failure from a test job"); });
    pool.submit([] { throw 42; });
    pool.submit([&ran, &done] {
      ran = true;
      done.add();
    });

    check(done.waitFor(1), "a job after throwing jobs still runs");
    check(ran, "the worker survived the throwing jobs");
    check(pool.failedCount() == 2, "both throwing jobs are counted as failures");
  }

  void checkWorkerCounts()
  {
    check(JobPool::defaultWorkerCount() >= 1, "the default worker count is at least one");

    {
      const JobPool pool(3);
      check(pool.workerCount() == 3, "an explicit worker count is honored");
    }

    {
      const JobPool pool(0);
      check(pool.workerCount() == JobPool::defaultWorkerCount(), "zero means the default worker count");
    }
  }

  void checkJobIsMoveOnly()
  {
    static_assert(!std::is_copy_constructible_v<Job>);
    static_assert(std::is_nothrow_move_constructible_v<Job>);

    int result = 0;
    Job job([&result, value = std::make_unique<int>(7)] { result = *value; });
    check(static_cast<bool>(job), "a job holding a move-only callable is valid");

    Job moved = std::move(job);
    check(!job && static_cast<bool>(moved), "moving a job empties the source");

    moved();
    check(result == 7, "a moved job calls the callable");

    check(!Job(), "a default job is empty");

    Counter done;
    std::atomic<int> poolResult{ 0 };
    {
      JobPool pool(1);
      pool.submit([&poolResult, &done, value = std::make_unique<int>(9)] {
        poolResult = *value;
        done.add();
      });
      check(done.waitFor(1), "a move-only job can be submitted");
    }
    check(poolResult == 9, "a submitted move-only job ran");
  }

  void checkEmptyJobIsIgnored()
  {
    Counter done;
    JobPool pool(1);

    pool.submit(Job{});
    pool.submit(Job{}, CancellationToken{}, 3);
    check(pool.pendingCount() == 0, "an empty job is not queued");

    pool.submit([&done] { done.add(); });
    check(done.waitFor(1), "the worker survives an empty job submit");
    check(pool.failedCount() == 0, "an empty job is not a failure");
  }

  // Drains, throwing at the result 2; returns whether the exception reached the caller.
  bool drainThrowingAtTwo(CompletionQueue<int>& queue,
                          std::vector<int>& delivered)
  {
    try
    {
      queue.drain([&delivered](const int value) {
        delivered.push_back(value);
        if (value == 2)
        {
          throw std::runtime_error("drain callback failed");
        }
      });
    }
    catch (const std::runtime_error&)
    {
      return true;
    }

    return false;
  }

  void checkParallelFor()
  {
    JobPool pool(4);
    std::vector<int> runs(1000, 0);

    // Not atomic: each index is one thread's alone, and the call is over only when all are written
    for (int round = 0; round < 50; ++round)
    {
      vke::parallelFor(pool, static_cast<uint32_t>(runs.size()), 0, [&runs](const uint32_t i) { ++runs[i]; });
    }

    check(std::ranges::all_of(runs, [](const int count) { return count == 50; }), "parallelFor runs every index once");

    vke::parallelFor(pool, 0, 0, [&runs](uint32_t) { runs.clear(); });
    check(!runs.empty(), "parallelFor of nothing runs nothing");
  }

  // The caller does all of it while the only worker is held up elsewhere
  void checkParallelForWithoutWorkers()
  {
    Gate gate;
    std::atomic<bool> started { false };
    int runs = 0;

    JobPool pool(1);
    pool.submit(Job([&gate, &started] {
      started = true;
      gate.wait();
    }));

    while (!started)
    {
      std::this_thread::yield();
    }

    vke::parallelFor(pool, 8, 0, [&runs](uint32_t) { ++runs; });
    check(runs == 8, "a busy pool does not hold parallelFor up");

    gate.release();
  }

  // A job that is submitted while all workers take part in long work of a lower priority
  void checkParallelForLetsOthersIn()
  {
    constexpr uint32_t count = 300;
    std::atomic<uint32_t> done { 0 };
    std::atomic<uint32_t> doneBefore { count };

    // Destroyed first, so that no job outlives what it uses
    JobPool pool(2);

    vke::parallelFor(pool, count, -1, [&](const uint32_t i) {
      if (i == 30)
      {
        pool.submit(Job([&] { doneBefore = done.load(); }), 0);
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      ++done;
    });

    check(done == count, "parallelFor runs every index though its helpers take turns");
    check(doneBefore < count / 2, "which lets a job of a higher priority start soon");
  }

  // Whether parallelFor returns with every index run once while the caller's allocations after the first few fail
  bool runsAllWithAllocations(const int allocations)
  {
    std::vector<std::atomic<int>> runs(64);
    bool returned = true;

    // Destroyed first, so that no job outlives what it uses
    JobPool pool(4);

    failAllocations(allocations);

    try
    {
      vke::parallelFor(pool, static_cast<uint32_t>(runs.size()), 0, [&runs](const uint32_t i) {
        // So that the workers get some of it
        std::this_thread::yield();
        ++runs[i];
      });
    }
    catch (const std::bad_alloc&)
    {
      returned = false;
    }

    failAllocations(-1);

    return returned && std::ranges::all_of(runs, [](const std::atomic<int>& count) { return count == 1; });
  }

  // The first allocation is the shared state. What follows is for the helpers, of which the first few are queued.
  void checkParallelForWithoutMemoryForHelpers()
  {
    for (int allocations = 1; allocations <= 8; ++allocations)
    {
      check(runsAllWithAllocations(allocations), "parallelFor does without the helpers it cannot submit");
    }

    check(!runsAllWithAllocations(0), "parallelFor throws without memory for its own state");
  }

  // A helper whose turn is over cannot queue itself again
  void checkParallelForWithoutMemoryInHelpers()
  {
    const std::thread::id caller = std::this_thread::get_id();
    std::vector<std::atomic<int>> runs(40);
    std::atomic<bool> helped { false };

    JobPool pool(2);

    vke::parallelFor(pool, static_cast<uint32_t>(runs.size()), 0, [&](const uint32_t i) {
      if (std::this_thread::get_id() != caller)
      {
        failAllocations(0);
        helped = true;
      }

      // The caller would do all of it before a worker that is slow to wake takes part
      while (!helped)
      {
        std::this_thread::yield();
      }

      // Longer than a turn
      std::this_thread::sleep_for(std::chrono::milliseconds(3));
      ++runs[i];
    });

    check(std::ranges::all_of(runs, [](const std::atomic<int>& count) { return count == 1; }),
          "parallelFor runs every index without the helpers that cannot go on");
    check(pool.failedCount() == 0, "which is no failed job");
  }

  // Whether the call was one run of the whole range on the caller, or none at all for an empty one
  bool runsSerially(JobPool* const pool,
                    const uint32_t count,
                    const uint32_t grain)
  {
    const std::thread::id caller = std::this_thread::get_id();
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    bool onCaller = true;

    vke::parallelRanges(pool, count, grain, [&](const uint32_t begin, const uint32_t end) {
      ranges.emplace_back(begin, end);
      onCaller = onCaller && std::this_thread::get_id() == caller;
    });

    if (count == 0)
    {
      return ranges.empty();
    }

    return onCaller && ranges == std::vector<std::pair<uint32_t, uint32_t>>{ { 0u, count } };
  }

  void checkParallelRangesSerial()
  {
    JobPool pool(4);

    check(runsSerially(nullptr, 1000, 10), "parallelRanges without a pool is one call on the caller");
    check(runsSerially(nullptr, 0, 10), "parallelRanges of nothing without a pool runs nothing");
    check(runsSerially(&pool, 10, 10), "parallelRanges of one grain is one call on the caller");
    check(runsSerially(&pool, 9, 10), "parallelRanges of less than a grain is one call on the caller");
    check(runsSerially(&pool, 0, 10), "parallelRanges of nothing runs nothing");
  }

  // The piece math where counting up to the limit would take too long to run
  constexpr uint32_t s_most = std::numeric_limits<uint32_t>::max();
  using vke::ParallelRangesDetail::pieceCount;
  using vke::ParallelRangesDetail::pieceEnd;

  static_assert(pieceCount(0, 8) == 0 && pieceCount(1, 8) == 1 && pieceCount(8, 8) == 1 && pieceCount(9, 8) == 2);
  static_assert(pieceCount(s_most, 1) == s_most && pieceCount(s_most, 2) == s_most / 2 + 1);
  static_assert(pieceCount(s_most, 1024) == s_most / 1024 + 1 && pieceCount(s_most, s_most) == 1);
  static_assert(pieceEnd((pieceCount(s_most, 1024) - 1) * 1024, s_most, 1024) == s_most);
  static_assert(pieceEnd(0, s_most, s_most) == s_most && pieceEnd(s_most - 1, s_most, 8) == s_most);
  static_assert(pieceEnd(8, 100, 8) == 16);

  void checkParallelRangesGrain()
  {
    JobPool pool(2);

    for (JobPool* const either : { static_cast<JobPool*>(nullptr), &pool })
    {
      bool refused = false;

      try
      {
        vke::parallelRanges(either, 10, 0, [](uint32_t, uint32_t) {});
      }
      catch (const std::invalid_argument&)
      {
        refused = true;
      }

      check(refused, "parallelRanges refuses a grain of 0");
    }
  }

  // Whether every index below count was visited once, in pieces of at most grain
  bool coversOnce(JobPool& pool,
                  const uint32_t count,
                  const uint32_t grain)
  {
    std::vector<std::atomic<int>> visits(count);
    std::atomic<bool> pieces { true };

    vke::parallelRanges(&pool, count, grain, [&](const uint32_t begin, const uint32_t end) {
      if (begin >= end || end > count || end - begin > grain)
      {
        pieces = false;
        return;
      }

      for (uint32_t i = begin; i < end; ++i)
      {
        ++visits[i];
      }
    });

    return pieces && std::ranges::all_of(visits, [](const std::atomic<int>& visit) { return visit == 1; });
  }

  void checkParallelRangesCoverage()
  {
    JobPool pool(4);

    for (const uint32_t count : { 2u, 7u, 100u, 1000u, 1001u, 4096u, 4097u })
    {
      for (const uint32_t grain : { 1u, 3u, 64u, 1000u })
      {
        check(coversOnce(pool, count, grain), "parallelRanges visits every index once");
      }
    }
  }

  void checkThrowingParallelRanges()
  {
    constexpr uint32_t count = 1000;
    constexpr uint32_t grain = 10;

    JobPool pool(4);
    std::atomic<uint32_t> visited { 0 };
    bool caught = false;

    try
    {
      vke::parallelRanges(&pool, count, grain, [&visited](const uint32_t begin, const uint32_t end) {
        if (begin == 500)
        {
          throw std::runtime_error("piece");
        }

        visited += end - begin;
      });
    }
    catch (const std::runtime_error&)
    {
      caught = true;
    }

    check(caught, "an exception of a piece reaches the caller of parallelRanges");
    check(visited == count - grain, "the other pieces run all the same");

    caught = false;

    try
    {
      vke::parallelRanges(&pool, count, grain, [](uint32_t, uint32_t) { throw std::runtime_error("every piece"); });
    }
    catch (const std::runtime_error&)
    {
      caught = true;
    }

    check(caught, "one exception reaches the caller when every piece throws");
    check(coversOnce(pool, count, grain), "the pool is still usable after a throwing parallelRanges");
  }

  void checkThrowingDrain()
  {
    CompletionQueue<int> queue;
    queue.push(1);
    queue.push(2);
    queue.push(3);

    std::vector<int> delivered;
    check(drainThrowingAtTwo(queue, delivered), "an exception from the drain callback propagates");
    check(delivered == std::vector<int>{ 1, 2 }, "a throwing drain stops at the failing result");

    queue.push(4);
    std::vector<int> next;
    queue.drain([&next](const int value) { next.push_back(value); });
    check(next == std::vector<int>{ 4 }, "results from a throwing drain are not delivered again");
  }

} // namespace

int main()
{
  checkEveryJobRunsOnce();
  checkCompletionQueue();
  checkCompletionQueueDrain();
  checkPriorityOrder();
  checkBatchSubmit();
  checkFifoAcrossManyJobs();
  checkCancellation();
  checkDestructionWithFullQueue();
  checkThrowingJobs();
  checkWorkerCounts();
  checkJobIsMoveOnly();
  checkEmptyJobIsIgnored();
  checkThrowingDrain();
  checkParallelFor();
  checkParallelForWithoutWorkers();
  checkParallelForLetsOthersIn();
  checkParallelForWithoutMemoryForHelpers();
  checkParallelForWithoutMemoryInHelpers();
  checkParallelRangesSerial();
  checkParallelRangesGrain();
  checkParallelRangesCoverage();
  checkThrowingParallelRanges();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
