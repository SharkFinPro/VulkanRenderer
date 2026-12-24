#include "EventPump.h"
#include <GLFW/glfw3.h>

namespace vke {

  void EventPump::poll()
  {
    glfwPollEvents();
  }

  void EventPump::wait()
  {
    glfwWaitEvents();
  }

  std::unique_ptr<EventPump> createEventPump()
  {
#if defined(_WIN32)
    if (glfwGetPlatform() == GLFW_PLATFORM_WIN32)
    {
      return createWin32EventPump();
    }
#endif

    return std::make_unique<EventPump>();
  }

} // namespace vke
