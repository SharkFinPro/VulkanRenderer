// The custom decoration on X11. The window is undecorated, so the window manager draws nothing; a press on the
// application's caption or resize border is handed to the window manager with _NET_WM_MOVERESIZE (EWMH), which then
// moves or resizes the window itself, with its own snapping, edge resistance and keyboard handling.
#include "WindowChrome.h"
#include "components/window/Window.h"

#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <X11/Xatom.h>

#include <algorithm>

namespace vke {

  namespace {

    // GTK's default double-click time; X11 itself defines none.
    constexpr double DOUBLE_CLICK_SECONDS = 0.4;
    constexpr float DOUBLE_CLICK_DISTANCE = 4.0f;

    // The resize border drawn inside the client area, before the content scale.
    constexpr float RESIZE_BORDER = 6.0f;

    // _NET_WM_MOVERESIZE source indication: a normal application.
    constexpr long SOURCE_APPLICATION = 1;

    class X11WindowChrome;

    // The one window with the custom decoration, for the GLFW callback, whose user pointer is the Window.
    X11WindowChrome* g_activeChrome = nullptr;

    class X11WindowChrome final : public WindowChrome {
    public:
      X11WindowChrome(Window& owner,
                      GLFWwindow* window)
        : WindowChrome(owner, window), m_doubleClick(DOUBLE_CLICK_SECONDS, DOUBLE_CLICK_DISTANCE)
      {
        g_activeChrome = this;
      }

      ~X11WindowChrome() override
      {
        if (g_activeChrome == this)
        {
          g_activeChrome = nullptr;
        }
      }

      X11WindowChrome(const X11WindowChrome&) = delete;
      X11WindowChrome& operator=(const X11WindowChrome&) = delete;

      void attachInput() override
      {
        // Installed after ImGui's callback and chaining to it, so a press that starts a window manager move never
        // reaches ImGui: its release goes to the window manager, and ImGui would see the button held.
        m_previousButtonCallback = glfwSetMouseButtonCallback(m_window, buttonCallback);
      }

      void update() override
      {
        updateHoverFromCursor();

        m_resizeCursor.reset();
        if (glfwGetWindowAttrib(m_window, GLFW_HOVERED) == GLFW_TRUE)
        {
          double x = 0.0;
          double y = 0.0;
          glfwGetCursorPos(m_window, &x, &y);

          if (const WindowHit hit = hitTest(static_cast<float>(x), static_cast<float>(y)); isResizeHit(hit))
          {
            m_resizeCursor = hit;
          }
        }
      }

      [[nodiscard]] TitleBarCapabilities getCapabilities() const override
      {
        TitleBarCapabilities capabilities;
        capabilities.customTitleBar = true;
        return capabilities;
      }

      [[nodiscard]] std::optional<WindowHit> getResizeCursor() const override
      {
        return m_resizeCursor;
      }

      [[nodiscard]] bool isButtonReleasedByWindowSystem(const int button) const override
      {
        return m_windowManagerButton == button;
      }

    protected:
      [[nodiscard]] float getResizeBorder() const override
      {
        float xscale = 1.0f;
        glfwGetWindowContentScale(m_window, &xscale, nullptr);
        return RESIZE_BORDER * xscale;
      }

    private:
      GLFWmousebuttonfun m_previousButtonCallback = nullptr;
      DoubleClickDetector m_doubleClick;
      std::optional<WindowHit> m_resizeCursor;
      std::optional<int> m_windowManagerButton;

      // A release ends a click on a window button; returns whether it was one.
      bool handleRelease(const WindowHit hit)
      {
        if (!m_buttons.pressed())
        {
          return false;
        }

        if (const auto clicked = m_buttons.release(hit))
        {
          activate(*clicked);
        }

        return true;
      }

      // Returns whether the press was taken by the title bar.
      bool handlePress(const WindowHit hit,
                       const float x,
                       const float y)
      {
        if (controlForHit(hit))
        {
          m_buttons.press(hit);
          return true;
        }

        if (hit != WindowHit::caption)
        {
          m_doubleClick.reset();
        }
        else if (m_doubleClick.press(glfwGetTime(), x, y))
        {
          m_owner.toggleMaximize();
          return true;
        }

        const auto direction = netWmMoveResizeDirection(hit);
        if (!direction)
        {
          return false;
        }

        startMoveResize(*direction);
        m_windowManagerButton = GLFW_MOUSE_BUTTON_LEFT;
        return true;
      }

      // Returns whether the press or release was taken by the title bar.
      bool handleButton(const int button,
                        const int action)
      {
        // Any event for the button ends a window manager move's hold on it: the release went to the window
        // manager, and this is the next real press or release.
        if (m_windowManagerButton == button)
        {
          m_windowManagerButton.reset();
        }

        if (button != GLFW_MOUSE_BUTTON_LEFT)
        {
          return false;
        }

        double x = 0.0;
        double y = 0.0;
        glfwGetCursorPos(m_window, &x, &y);
        const WindowHit hit = hitTest(static_cast<float>(x), static_cast<float>(y));

        if (action == GLFW_RELEASE)
        {
          return handleRelease(hit);
        }

        return handlePress(hit, static_cast<float>(x), static_cast<float>(y));
      }

      void startMoveResize(const int direction) const
      {
        Display* display = glfwGetX11Display();
        const ::Window window = glfwGetX11Window(m_window);

        ::Window root = 0;
        ::Window child = 0;
        int rootX = 0;
        int rootY = 0;
        int windowX = 0;
        int windowY = 0;
        unsigned int mask = 0;
        XQueryPointer(display, window, &root, &child, &rootX, &rootY, &windowX, &windowY, &mask);

        // The press's implicit grab must end, or the window manager can't take the pointer.
        XUngrabPointer(display, CurrentTime);

        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.window = window;
        event.xclient.message_type = XInternAtom(display, "_NET_WM_MOVERESIZE", False);
        event.xclient.format = 32;
        event.xclient.data.l[0] = rootX;
        event.xclient.data.l[1] = rootY;
        event.xclient.data.l[2] = direction;
        event.xclient.data.l[3] = Button1;
        event.xclient.data.l[4] = SOURCE_APPLICATION;

        XSendEvent(display, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
        XFlush(display);
      }

      static void buttonCallback(GLFWwindow* window,
                                 const int button,
                                 const int action,
                                 const int mods)
      {
        X11WindowChrome* chrome = g_activeChrome;
        if (chrome == nullptr || chrome->m_window != window)
        {
          return;
        }

        if (chrome->handleButton(button, action))
        {
          return;
        }

        if (chrome->m_previousButtonCallback != nullptr)
        {
          chrome->m_previousButtonCallback(window, button, action, mods);
        }
      }
    };

  } // namespace

  namespace {

    // Whether an atom list property of the root window holds the atom.
    bool rootAtomListContains(Display* display,
                              const Atom property,
                              const Atom atom)
    {
      Atom actualType = 0;
      int actualFormat = 0;
      unsigned long count = 0;
      unsigned long bytesAfter = 0;
      unsigned char* data = nullptr;

      const int status = XGetWindowProperty(display, DefaultRootWindow(display), property, 0, 4096, False, XA_ATOM,
                                            &actualType, &actualFormat, &count, &bytesAfter, &data);
      if (data == nullptr)
      {
        return false;
      }

      bool found = false;
      if (status == Success && actualType == XA_ATOM && actualFormat == 32)
      {
        const auto* atoms = reinterpret_cast<const Atom*>(data);
        found = std::find(atoms, atoms + count, atom) != atoms + count;
      }

      XFree(data);
      return found;
    }

  } // namespace

  bool x11SupportsMoveResize()
  {
    // A window manager that implements EWMH lists what it supports in _NET_SUPPORTED on the root window.
    Display* display = glfwGetX11Display();
    if (display == nullptr)
    {
      return false;
    }

    const Atom supportedAtom = XInternAtom(display, "_NET_SUPPORTED", True);
    const Atom moveResizeAtom = XInternAtom(display, "_NET_WM_MOVERESIZE", True);

    return supportedAtom != 0 && moveResizeAtom != 0 && rootAtomListContains(display, supportedAtom, moveResizeAtom);
  }

  std::unique_ptr<WindowChrome> createX11WindowChrome(Window& owner,
                                                      GLFWwindow* window)
  {
    return std::make_unique<X11WindowChrome>(owner, window);
  }

} // namespace vke
