#ifndef VKE_EVENTPUMP_H
#define VKE_EVENTPUMP_H

#include <memory>

struct GLFWwindow;

namespace vke {

  // Processes window events for Window, which alone uses it. The base class calls GLFW directly. Where the window system
  // holds the event call for as long as the user moves or resizes a window (Windows), the implementation returns to the
  // frame loop meanwhile, so frames keep coming.
  class EventPump {
  public:
    EventPump() = default;

    virtual ~EventPump() = default;

    EventPump(const EventPump&) = delete;
    EventPump& operator=(const EventPump&) = delete;

    // Processes the pending events.
    virtual void poll();

    // Waits for an event if none is pending, then processes the pending ones.
    virtual void wait();

    // Every window whose move or resize must not hold up the frame loop, from its creation until removeWindow, which
    // must come before the window is destroyed.
    virtual void addWindow(GLFWwindow* /*window*/) {}

    virtual void removeWindow(GLFWwindow* /*window*/) {}
  };

  // The implementation for the window system GLFW runs on.
  [[nodiscard]] std::unique_ptr<EventPump> createEventPump();

#if defined(_WIN32)
  [[nodiscard]] std::unique_ptr<EventPump> createWin32EventPump();
#endif

} // namespace vke

#endif //VKE_EVENTPUMP_H
