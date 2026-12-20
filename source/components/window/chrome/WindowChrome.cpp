#include "WindowChrome.h"
#include "components/window/Window.h"
#include <GLFW/glfw3.h>

namespace vke {

  WindowChrome::WindowChrome(Window& owner,
                             GLFWwindow* window)
    : m_owner(owner), m_window(window)
  {}

  void WindowChrome::setLayout(const TitleBarLayout& layout)
  {
    // assign() reuses the vector's capacity, so a layout set every frame allocates only when it grows.
    m_interactive.assign(layout.interactive.begin(), layout.interactive.end());

    m_layout = layout;
    m_layout.interactive = m_interactive;
  }

  TitleBarControlState WindowChrome::getControlState(const TitleBarControl control) const
  {
    return {
      .hovered = m_hovered == control,
      .pressed = m_buttons.pressed() == control
    };
  }

  WindowHit WindowChrome::hitTest(const float x,
                                  const float y) const
  {
    int width = 0;
    int height = 0;
    glfwGetWindowSize(m_window, &width, &height);

    const bool maximized = glfwGetWindowAttrib(m_window, GLFW_MAXIMIZED) == GLFW_TRUE;
    const bool resizable = glfwGetWindowAttrib(m_window, GLFW_RESIZABLE) == GLFW_TRUE;

    const WindowHitFrame frame {
      .width = static_cast<float>(width),
      .height = static_cast<float>(height),
      .resizeBorder = getResizeBorder(),
      .resizable = resizable && !maximized,
      .fullscreen = glfwGetWindowMonitor(m_window) != nullptr
    };

    return hitTestWindow(m_layout, x, y, frame);
  }

  void WindowChrome::activate(const TitleBarControl control)
  {
    switch (control)
    {
      case TitleBarControl::minimize:
        m_owner.minimize();
        break;
      case TitleBarControl::maximize:
        m_owner.toggleMaximize();
        break;
      case TitleBarControl::close:
        m_owner.requestClose();
        break;
    }
  }

  void WindowChrome::updateHoverFromCursor()
  {
    m_hovered.reset();

    if (glfwGetWindowAttrib(m_window, GLFW_HOVERED) != GLFW_TRUE)
    {
      return;
    }

    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(m_window, &x, &y);

    m_hovered = controlForHit(hitTest(static_cast<float>(x), static_cast<float>(y)));
  }

  bool supportsCustomDecoration(const int platform)
  {
#if defined(_WIN32)
    return platform == GLFW_PLATFORM_WIN32;
#elif defined(__APPLE__)
    return platform == GLFW_PLATFORM_COCOA;
#else
    // Wayland: GLFW keeps the xdg_toplevel and the input serial a compositor move or resize needs to itself.
    return platform == GLFW_PLATFORM_X11 && x11SupportsMoveResize();
#endif
  }

  bool customDecorationStartsUndecorated(const int platform)
  {
    return platform == GLFW_PLATFORM_WIN32 || platform == GLFW_PLATFORM_X11;
  }

  std::unique_ptr<WindowChrome> createWindowChrome(Window& owner,
                                                   GLFWwindow* window,
                                                   [[maybe_unused]] const bool showSystemControls)
  {
    if (!supportsCustomDecoration(glfwGetPlatform()))
    {
      return nullptr;
    }

#if defined(_WIN32)
    return createWin32WindowChrome(owner, window);
#elif defined(__APPLE__)
    return createCocoaWindowChrome(owner, window, showSystemControls);
#else
    return createX11WindowChrome(owner, window);
#endif
  }

} // namespace vke
