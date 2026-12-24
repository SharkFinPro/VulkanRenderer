// Headless checks of the resumable call that keeps frames coming while Windows moves or resizes a window
// (Win32ResumableCall.h). Windows only. No engine, no GPU: ctest runs this.
#include "source/components/window/eventPump/Win32ResumableCall.h"
#include <windows.h>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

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

  void checkPlainCall()
  {
    vke::Win32ResumableCall call;
    int runs = 0;
    bool inside = false;

    call.run([&] { ++runs; inside = call.isInside(); });
    call.run([&] { ++runs; });

    check(runs == 2, "a call that never suspends runs once per run()");
    check(inside, "the call knows it is inside");
    check(!call.isInside() && !call.isSuspended(), "nothing is left suspended after it");

    call.suspend();
    check(!call.isSuspended(), "suspending outside the call does nothing");
  }

  // The shape of a modal loop: one call that stays inside for several frames.
  void checkSuspendedCall()
  {
    vke::Win32ResumableCall call;
    std::string order;
    const DWORD thread = GetCurrentThreadId();
    bool sameThread = true;

    const auto modalLoop = [&] {
      for (int i = 0; i < 3; ++i)
      {
        order += 'm';
        sameThread = sameThread && GetCurrentThreadId() == thread;
        call.suspend();
      }
      order += 'e';
    };

    for (int frame = 0; frame < 3; ++frame)
    {
      call.run(modalLoop);
      check(call.isSuspended(), "the call is suspended between frames");
      order += 'f';
    }

    bool otherRan = false;
    call.run([&] { otherRan = true; });

    check(order == "mfmfmfe", "each run() continues the suspended call where it stopped");
    check(!otherRan, "a suspended call is continued instead of starting another");
    check(!call.isSuspended(), "the call ends");
    check(sameThread, "the call stays on the caller's thread");
  }

  void checkExceptions()
  {
    vke::Win32ResumableCall call;
    const auto throwing = [&] {
      call.suspend();
      throw std::runtime_error("listener");
    };

    call.run(throwing);

    std::string message;
    try
    {
      call.run(throwing);
    }
    catch (const std::runtime_error& e)
    {
      message = e.what();
    }

    check(message == "listener", "an exception reaches the caller of run()");

    bool ran = false;
    call.run([&] { ran = true; });
    check(ran, "the next call runs after an exception");
  }

  void checkNestedRun()
  {
    vke::Win32ResumableCall call;
    bool nested = false;

    call.run([&] { call.run([&] { nested = true; call.suspend(); }); });
    check(nested && call.isSuspended(), "a run() inside the call makes the call directly, and can suspend");

    call.run([] {});
    check(!call.isSuspended(), "the outer call ends");
  }

  void checkThreadState()
  {
    check(!IsThreadAFiber(), "the thread is a plain thread again once the calls are gone");

    {
      vke::Win32ResumableCall abandoned;
      abandoned.run([&] { abandoned.suspend(); });
    }
    check(!IsThreadAFiber(), "also after a call that was still suspended");

    // An application may run its frame loop on a fiber of its own.
    void* fiber = ConvertThreadToFiber(nullptr);
    {
      vke::Win32ResumableCall call;
      call.run([&] { call.suspend(); });
      call.run([] {});
      check(GetCurrentFiber() == fiber, "control returns to the caller's own fiber");
    }
    check(IsThreadAFiber(), "a thread that already was a fiber stays one");
    ConvertFiberToThread();
  }

} // namespace

int main()
{
  checkPlainCall();
  checkSuspendedCall();
  checkExceptions();
  checkNestedRun();
  checkThreadState();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
