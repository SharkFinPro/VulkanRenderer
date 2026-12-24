#ifndef VKE_WIN32RESUMABLECALL_H
#define VKE_WIN32RESUMABLECALL_H

#include <exception>
#include <functional>

namespace vke {

  // Runs a call that code inside it can suspend, handing control back to the caller until the next run(). The call runs
  // on a fiber of the calling thread, so to everything it calls, window procedures included, it is the same thread.
  class Win32ResumableCall {
  public:
    Win32ResumableCall() = default;

    // A call still suspended is abandoned: its stack is freed without unwinding.
    ~Win32ResumableCall();

    Win32ResumableCall(const Win32ResumableCall&) = delete;
    Win32ResumableCall& operator=(const Win32ResumableCall&) = delete;

    // Continues the suspended call, or starts this one when none is suspended, and returns once it suspends or ends.
    // What the call throws is thrown here. Made from inside the call, or where no fiber can be created, it simply
    // makes the call.
    void run(const std::function<void()>& call);

    // Returns from run(), and comes back when run() is next called. Does nothing outside the call.
    void suspend();

    [[nodiscard]] bool isSuspended() const;

    // Whether the code running now is inside the call.
    [[nodiscard]] bool isInside() const;

  private:
    void* m_fiber = nullptr;
    void* m_caller = nullptr;

    // The fiber this turned the thread into, to turn back at the end; null when the thread already was one.
    void* m_convertedThread = nullptr;

    std::function<void()> m_call;
    std::exception_ptr m_exception;
    bool m_active = false;

    [[nodiscard]] bool prepare();

    void runCalls();

    static void __stdcall fiberMain(void* self);
  };

} // namespace vke

#endif //VKE_WIN32RESUMABLECALL_H
