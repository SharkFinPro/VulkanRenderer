#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Win32ResumableCall.h"
#include <windows.h>
#include <cassert>
#include <utility>

namespace vke {

  Win32ResumableCall::~Win32ResumableCall()
  {
    // Deleting the running fiber would end the thread.
    assert(!isInside() && "a resumable call was destroyed from inside itself");

    if (m_fiber != nullptr)
    {
      DeleteFiber(m_fiber);
    }

    if (m_convertedThread != nullptr && IsThreadAFiber() && GetCurrentFiber() == m_convertedThread)
    {
      ConvertFiberToThread();
    }
  }

  void Win32ResumableCall::run(const std::function<void()>& call)
  {
    if (isInside() || !prepare())
    {
      call();
      return;
    }

    if (!m_active)
    {
      m_call = call;
      m_active = true;
    }

    // Read each time: the application may run its frame loop on fibers of its own.
    m_caller = GetCurrentFiber();

    SwitchToFiber(m_fiber);

    if (m_exception)
    {
      std::rethrow_exception(std::exchange(m_exception, nullptr));
    }
  }

  void Win32ResumableCall::suspend()
  {
    if (isInside())
    {
      SwitchToFiber(m_caller);
    }
  }

  bool Win32ResumableCall::isSuspended() const
  {
    return m_active && !isInside();
  }

  bool Win32ResumableCall::isInside() const
  {
    return m_fiber != nullptr && IsThreadAFiber() && GetCurrentFiber() == m_fiber;
  }

  bool Win32ResumableCall::prepare()
  {
    if (!IsThreadAFiber())
    {
      m_convertedThread = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);

      if (m_convertedThread == nullptr)
      {
        return false;
      }
    }

    if (m_fiber == nullptr)
    {
      // Event listeners run on this stack, so it gets the executable's default size, as the main thread's does.
      m_fiber = CreateFiberEx(0, 0, FIBER_FLAG_FLOAT_SWITCH, fiberMain, this);
    }

    return m_fiber != nullptr;
  }

  void Win32ResumableCall::runCalls()
  {
    // A fiber that returned would end the thread, so it waits here for the next call instead.
    while (true)
    {
      try
      {
        m_call();
      }
      catch (...)
      {
        m_exception = std::current_exception();
      }

      // Outside the handler: the exception being handled is state of the thread, not of the fiber.
      m_active = false;
      SwitchToFiber(m_caller);
    }
  }

  void __stdcall Win32ResumableCall::fiberMain(void* self)
  {
    static_cast<Win32ResumableCall*>(self)->runCalls();
  }

} // namespace vke
