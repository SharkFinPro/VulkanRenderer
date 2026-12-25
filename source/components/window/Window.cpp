#include "Window.h"
#include "chrome/WindowChrome.h"
#include "eventPump/EventPump.h"
#include "utilities/RequireArgument.h"
#include <stdexcept>
#include <vector>

namespace vke {

  namespace {

    // GLFW_SCALE_TO_MONITOR only acts on Windows and X11. Elsewhere window sizes are already in points (macOS,
    // Wayland), so a configured size is used as is.
    bool scalesToMonitor()
    {
      const int platform = glfwGetPlatform();
      return platform == GLFW_PLATFORM_WIN32 || platform == GLFW_PLATFORM_X11;
    }

  } // namespace

  Window::Window(const EngineConfig::Window& config)
    : m_closeOnEscape(config.closeOnEscape),
      m_windowedRect{ .width = static_cast<int>(config.width), .height = static_cast<int>(config.height) }
  {
    const bool wantsCustom = config.decoration == WindowDecoration::custom &&
                             supportsCustomDecoration(glfwGetPlatform());

    // The custom decoration restyles the window before it is first shown, so it never appears with the system's
    // title bar or at the wrong size.
    createWindow(config, wantsCustom && customDecorationStartsUndecorated(glfwGetPlatform()), wantsCustom);

    if (wantsCustom)
    {
      m_chrome = createWindowChrome(*this, m_window, config.showSystemControls);
    }

    m_eventPump = createEventPump();
    m_eventPump->addWindow(m_window);

    m_hasWindowedPosition = !config.fullscreen;
    m_windowedSizeIsConfig = config.fullscreen;

    glfwSetWindowUserPointer(m_window, this);
    glfwSetFramebufferSizeCallback(m_window, framebufferResizeCallback);

    glfwSetScrollCallback(m_window, scrollCallback);

    glfwGetCursorPos(m_window, &m_mouseX, &m_mouseY);
    m_previousMouseX = m_mouseX;
    m_previousMouseY = m_mouseY;

    float xscale;
    glfwGetWindowContentScale(m_window, &xscale, nullptr);
    m_contentScale = xscale;

    glfwSetKeyCallback(m_window, keyCallback);

    glfwSetWindowContentScaleCallback(m_window, contentScaleCallback);
    glfwSetDropCallback(m_window, dropCallback);
    glfwSetWindowCloseCallback(m_window, closeCallback);

    glfwSetWindowIconifyCallback(m_window, iconifyCallback);

    glfwSetWindowMaximizeCallback(m_window, maximizeCallback);

    if (wantsCustom)
    {
      glfwShowWindow(m_window);
    }
  }

  void Window::createWindow(const EngineConfig::Window& config,
                            const bool undecorated,
                            const bool hidden)
  {
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);

    glfwWindowHint(GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE);

    glfwWindowHint(GLFW_DECORATED, undecorated ? GLFW_FALSE : GLFW_TRUE);

    glfwWindowHint(GLFW_VISIBLE, hidden ? GLFW_FALSE : GLFW_TRUE);

    if (config.fullscreen)
    {
      glfwWindowHint(GLFW_AUTO_ICONIFY, GL_FALSE);

      GLFWmonitor* primaryMonitor = glfwGetPrimaryMonitor();

      const GLFWvidmode* videoMode = glfwGetVideoMode(primaryMonitor);

      m_window = glfwCreateWindow(videoMode->width, videoMode->height, config.title.c_str(), primaryMonitor, nullptr);
    }
    else
    {
      m_window = glfwCreateWindow(
        static_cast<int>(config.width),
        static_cast<int>(config.height),
        config.title.c_str(),
        nullptr,
        nullptr
      );
    }

    // GLFW keeps hints for every later window, ImGui's detached ones included.
    glfwWindowHint(GLFW_DECORATED, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);

    if (m_window == nullptr)
    {
      glfwTerminate();
      throw std::runtime_error("Failed to create GLFW window");
    }
  }

  Window::~Window()
  {
    shutdown();
  }

  void Window::shutdown()
  {
    // First: a move or resize still in progress has to end while the window and its backend exist.
    m_eventPump.reset();

    // The backend unhooks itself from the native window, which must still exist.
    m_chrome.reset();

    if (m_window)
    {
      glfwDestroyWindow(m_window);
      m_window = nullptr;
    }

    m_inputWindows.clear();
  }

  bool Window::isOpen() const
  {
    return m_window && !glfwWindowShouldClose(m_window);
  }

  void Window::requestClose()
  {
    if (!m_window)
    {
      return;
    }

    glfwSetWindowShouldClose(m_window, GLFW_TRUE);

    emitCloseRequest();
  }

  void Window::cancelClose()
  {
    if (!m_window)
    {
      return;
    }

    glfwSetWindowShouldClose(m_window, GLFW_FALSE);
  }

  void Window::close()
  {
    if (!m_window)
    {
      return;
    }

    glfwSetWindowShouldClose(m_window, GLFW_TRUE);
  }

  void Window::emitCloseRequest()
  {
    // A listener that routes its own closes through requestClose() would otherwise recurse without end.
    if (m_emittingCloseRequest)
    {
      return;
    }

    m_emittingCloseRequest = true;
    emit(CloseRequestEvent{});
    m_emittingCloseRequest = false;
  }

  void Window::update()
  {
    if (!m_window || !m_eventPump)
    {
      return;
    }

    m_scroll = 0;

    m_eventPump->poll();

    if (m_chrome)
    {
      m_chrome->update();
    }

    m_previousMouseX = m_mouseX;
    m_previousMouseY = m_mouseY;
    glfwGetCursorPos(m_window, &m_mouseX, &m_mouseY);
  }

  void Window::waitForEvents()
  {
    if (m_window && m_eventPump)
    {
      m_eventPump->wait();
    }
  }

  void Window::setFullscreen(const bool fullscreen)
  {
    if (!m_window)
    {
      return;
    }

    if (fullscreen == isFullscreen())
    {
      return;
    }

    if (fullscreen)
    {
      enterFullscreen();
    }
    else
    {
      leaveFullscreen();
    }

    // The custom decoration restyles a window coming back from fullscreen now rather than on the next frame.
    if (m_chrome)
    {
      m_chrome->update();
    }

    if (isFullscreen() == fullscreen)
    {
      emit(FullscreenChangeEvent{fullscreen});
    }
  }

  bool Window::isFullscreen() const
  {
    return m_window && glfwGetWindowMonitor(m_window) != nullptr;
  }

  void Window::enterFullscreen()
  {
    int monitorCount = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);

    if (monitorCount == 0)
    {
      return;
    }

    // A minimized or maximized window reports a zero or maximized size, not the placement to come back to. A window
    // minimized from maximized restores to maximized, so check again after restoring it. Restoring is synchronous on
    // Windows; on X11 and Wayland it may not have taken effect yet, and the maximized size is saved instead.
    if (glfwGetWindowAttrib(m_window, GLFW_ICONIFIED) == GLFW_TRUE)
    {
      glfwRestoreWindow(m_window);
    }

    m_windowedMaximized = glfwGetWindowAttrib(m_window, GLFW_MAXIMIZED) == GLFW_TRUE;
    if (m_windowedMaximized)
    {
      glfwRestoreWindow(m_window);
    }

    glfwGetWindowSize(m_window, &m_windowedRect.width, &m_windowedRect.height);
    m_windowedSizeIsConfig = false;

    // Wayland doesn't expose window positions, so neither the window's monitor nor its placement is known there.
    m_hasWindowedPosition = glfwGetPlatform() != GLFW_PLATFORM_WAYLAND;

    GLFWmonitor* monitor = glfwGetPrimaryMonitor();

    if (m_hasWindowedPosition)
    {
      glfwGetWindowPos(m_window, &m_windowedRect.x, &m_windowedRect.y);

      std::vector<WindowRect> monitorRects(monitorCount);
      for (int i = 0; i < monitorCount; ++i)
      {
        glfwGetMonitorPos(monitors[i], &monitorRects[i].x, &monitorRects[i].y);

        // A monitor whose mode can't be read is left empty, so it is never chosen.
        if (const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]); mode != nullptr)
        {
          monitorRects[i].width = mode->width;
          monitorRects[i].height = mode->height;
        }
      }

      if (const auto index = findMostOverlappedArea(m_windowedRect, monitorRects); index.has_value())
      {
        monitor = monitors[*index];
      }
    }

    // Keeping the monitor's current mode avoids a mode switch, so this is borderless fullscreen where the platform
    // offers it. Like a window created fullscreen, it stays on screen when focus moves to another window.
    const GLFWvidmode* mode = glfwGetVideoMode(monitor);
    if (mode == nullptr)
    {
      return;
    }

    glfwSetWindowAttrib(m_window, GLFW_AUTO_ICONIFY, GLFW_FALSE);
    glfwSetWindowMonitor(m_window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
  }

  void Window::leaveFullscreen()
  {
    int monitorCount = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&monitorCount);

    std::vector<WindowRect> workAreas(monitorCount);
    for (int i = 0; i < monitorCount; ++i)
    {
      glfwGetMonitorWorkarea(monitors[i], &workAreas[i].x, &workAreas[i].y, &workAreas[i].width, &workAreas[i].height);
    }

    WindowRect fallback;
    glfwGetMonitorWorkarea(glfwGetWindowMonitor(m_window), &fallback.x, &fallback.y, &fallback.width, &fallback.height);

    float xscale = 1.0f;
    float yscale = 1.0f;
    glfwGetMonitorContentScale(glfwGetWindowMonitor(m_window), &xscale, &yscale);

    const WindowRect rect = chooseLeaveFullscreenRect(m_windowedSizeIsConfig, scalesToMonitor(), m_hasWindowedPosition,
                                                      m_windowedRect, workAreas, fallback, xscale, yscale);

    m_windowedSizeIsConfig = false;

    glfwSetWindowMonitor(m_window, nullptr, rect.x, rect.y, rect.width, rect.height, GLFW_DONT_CARE);

    if (m_windowedMaximized)
    {
      glfwMaximizeWindow(m_window);
    }
  }

  void Window::minimize()
  {
    if (m_window)
    {
      glfwIconifyWindow(m_window);
    }
  }

  void Window::maximize()
  {
    if (m_window)
    {
      glfwMaximizeWindow(m_window);
    }
  }

  void Window::restore()
  {
    if (m_window)
    {
      glfwRestoreWindow(m_window);
    }
  }

  void Window::toggleMaximize()
  {
    if (isMaximized())
    {
      restore();
    }
    else
    {
      maximize();
    }
  }

  bool Window::isMinimized() const
  {
    return m_window && glfwGetWindowAttrib(m_window, GLFW_ICONIFIED) == GLFW_TRUE;
  }

  bool Window::isMaximized() const
  {
    return m_window && glfwGetWindowAttrib(m_window, GLFW_MAXIMIZED) == GLFW_TRUE;
  }

  WindowDecoration Window::getDecoration() const
  {
    return m_chrome ? WindowDecoration::custom : WindowDecoration::standard;
  }

  TitleBarCapabilities Window::getTitleBarCapabilities() const
  {
    return m_chrome ? m_chrome->getCapabilities() : TitleBarCapabilities{};
  }

  void Window::setTitleBarLayout(const TitleBarLayout& layout)
  {
    if (m_chrome)
    {
      m_chrome->setLayout(layout);
    }
  }

  TitleBarControlState Window::getTitleBarControlState(const TitleBarControl control) const
  {
    return m_chrome ? m_chrome->getControlState(control) : TitleBarControlState{};
  }

  std::optional<WindowHit> Window::getResizeCursor() const
  {
    return m_chrome ? m_chrome->getResizeCursor() : std::nullopt;
  }

  void Window::attachTitleBarInput()
  {
    if (m_chrome)
    {
      m_chrome->attachInput();
    }
  }

  void Window::getFramebufferSize(int* width,
                                  int* height) const
  {
    requireArgument(width, "Window::getFramebufferSize", "width");
    requireArgument(height, "Window::getFramebufferSize", "height");

    if (!m_window)
    {
      *width = 0;
      *height = 0;
      return;
    }

    glfwGetFramebufferSize(m_window, width, height);
  }

  bool Window::keyIsPressed(const int key) const
  {
    if (const auto keyNode = m_keysPressed.find(key); keyNode != m_keysPressed.end())
    {
      return keyNode->second;
    }

    return false;
  }

  bool Window::buttonIsPressed(const int button) const
  {
    if (!m_window)
    {
      return false;
    }

    // A press that started a window system move has no release GLFW will see.
    if (glfwGetMouseButton(m_window, button) == GLFW_PRESS &&
        !(m_chrome && m_chrome->isButtonReleasedByWindowSystem(button)))
    {
      return true;
    }

    for (GLFWwindow* inputWindow : m_inputWindows)
    {
      if (glfwGetMouseButton(inputWindow, button) == GLFW_PRESS)
      {
        return true;
      }
    }

    return false;
  }

  void Window::handleKey(const int key,
                         const int scancode,
                         const int action,
                         const int mods)
  {
    // A press or release that arrives through any path settles the key's state, so any secondary window it was
    // recorded against must not release it again later; handleSecondaryWindowKey() re-records its own presses.
    if (action != GLFW_REPEAT)
    {
      m_keyOwnerWindow.erase(key);
    }

    m_keysPressed[key] = action == GLFW_PRESS || action == GLFW_REPEAT;

    emit(KeyCallbackEvent{key, scancode, action, mods});

    if (m_closeOnEscape && key == GLFW_KEY_ESCAPE && action == GLFW_PRESS)
    {
      requestClose();
    }
  }

  void Window::handleScroll(const double xoffset,
                            const double yoffset)
  {
    // One poll can deliver several scroll events; update() resets the total once per frame.
    m_scroll += yoffset;

    emit(ScrollEvent{xoffset, yoffset});
  }

  void Window::handleSecondaryWindowKey(GLFWwindow* sourceWindow,
                                        const int key,
                                        const int scancode,
                                        const int action,
                                        const int mods)
  {
    handleKey(key, scancode, action, mods);

    if (key >= 0 && action == GLFW_PRESS)
    {
      m_keyOwnerWindow[key] = sourceWindow;
    }
  }

  void Window::addInputWindow(GLFWwindow* window)
  {
    m_inputWindows.push_back(window);

    if (m_eventPump)
    {
      m_eventPump->addWindow(window);
    }
  }

  void Window::removeInputWindow(GLFWwindow* window)
  {
    if (m_eventPump)
    {
      m_eventPump->removeWindow(window);
    }

    std::erase(m_inputWindows, window);

    // GLFW will not deliver release events for a window it is about to destroy, so any key still recorded as held
    // through it must be released here first, the same way ImGui_ImplGlfw_DestroyWindow releases its own key state.
    for (auto it = m_keyOwnerWindow.begin(); it != m_keyOwnerWindow.end();)
    {
      if (it->second == window)
      {
        const int key = it->first;
        it = m_keyOwnerWindow.erase(it);
        handleKey(key, 0, GLFW_RELEASE, 0);
      }
      else
      {
        ++it;
      }
    }
  }

  void Window::getCursorPos(double& xpos,
                            double& ypos) const
  {
    xpos = m_mouseX;
    ypos = m_mouseY;
  }

  void Window::getPreviousCursorPos(double& xpos,
                                    double& ypos) const
  {
    xpos = m_previousMouseX;
    ypos = m_previousMouseY;
  }

  double Window::getScroll() const
  {
    return m_scroll;
  }

  float Window::getContentScale() const
  {
    return m_contentScale;
  }

  void Window::scrollCallback(GLFWwindow* window,
                              const double xoffset,
                              const double yoffset)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));
    app->handleScroll(xoffset, yoffset);
  }

  void Window::framebufferResizeCallback(GLFWwindow* window,
                                         const int width,
                                         const int height)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));
    app->emit(FramebufferResizeEvent{width, height});
  }

  void Window::contentScaleCallback(GLFWwindow* window,
                                    const float xscale,
                                    const float yscale)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));

    app->m_contentScale = xscale;

    app->emit(ContentScaleEvent{xscale, yscale});
  }

  GLFWwindow* Window::getWindow() const
  {
    return m_window;
  }

  void Window::keyCallback(GLFWwindow* window,
                           const int key,
                           const int scancode,
                           const int action,
                           const int mods)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));
    app->handleKey(key, scancode, action, mods);
  }

  void Window::dropCallback(GLFWwindow* window,
                            const int pathCount,
                            const char* paths[])
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));

    std::vector<std::string> pathsVec(pathCount);
    for (int i = 0; i < pathCount; ++i)
    {
      pathsVec[i] = paths[i];
    }

    app->emit(DropEvent{ pathsVec });
  }

  void Window::closeCallback(GLFWwindow* window)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));

    // GLFW has already set the close flag, so listeners see the same state as requestClose().
    app->emitCloseRequest();
  }

  void Window::iconifyCallback(GLFWwindow* window,
                               const int iconified)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));
    app->emit(WindowStateEvent{ .minimized = iconified == GLFW_TRUE, .maximized = app->isMaximized() });
  }

  void Window::maximizeCallback(GLFWwindow* window,
                                const int maximized)
  {
    const auto app = static_cast<Window*>(glfwGetWindowUserPointer(window));
    app->emit(WindowStateEvent{ .minimized = app->isMinimized(), .maximized = maximized == GLFW_TRUE });
  }
} // namespace vke