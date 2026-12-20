#ifndef VKE_WINDOWCHROME_H
#define VKE_WINDOWCHROME_H

#include "components/window/TitleBar.h"
#include <memory>
#include <optional>
#include <vector>

struct GLFWwindow;

namespace vke {

  class Window;

  // The native side of the custom decoration, one implementation per window system, owned by Window. It maps the
  // application's title bar layout onto the window system's own move, resize, snap and button handling. Only Window
  // uses it; nothing platform-specific leaves the implementation files.
  class WindowChrome {
  public:
    WindowChrome(Window& owner,
                 GLFWwindow* window);

    virtual ~WindowChrome() = default;

    WindowChrome(const WindowChrome&) = delete;
    WindowChrome& operator=(const WindowChrome&) = delete;

    void setLayout(const TitleBarLayout& layout);

    // Once per frame, after events are polled.
    virtual void update() {}

    // After ImGui has installed its GLFW callbacks, so a backend that must see mouse presses before ImGui can chain
    // in front of them.
    virtual void attachInput() {}

    [[nodiscard]] virtual TitleBarCapabilities getCapabilities() const = 0;

    [[nodiscard]] TitleBarControlState getControlState(TitleBarControl control) const;

    // The resize edge under the cursor, where the backend draws edges in the client area and the window system
    // shows no resize cursor of its own (X11).
    [[nodiscard]] virtual std::optional<WindowHit> getResizeCursor() const { return std::nullopt; }

    // True while a mouse button press started a window system move or resize whose release the application will
    // never be told about (X11), so the button must not read as held.
    [[nodiscard]] virtual bool isButtonReleasedByWindowSystem(int /*button*/) const { return false; }

  protected:
    Window& m_owner;
    GLFWwindow* m_window;

    TitleBarButtonTracker m_buttons;
    std::optional<TitleBarControl> m_hovered;

    // Classifies a point in window content coordinates against the stored layout and the window's current state.
    [[nodiscard]] WindowHit hitTest(float x,
                                    float y) const;

    // How far in from the window's edges a press resizes it, in content coordinates; 0 where the window system keeps
    // its own resize border.
    [[nodiscard]] virtual float getResizeBorder() const { return 0.0f; }

    // Runs a click on a window button.
    virtual void activate(TitleBarControl control);

    // Sets m_hovered from the cursor, for backends that read it from GLFW rather than from window messages.
    void updateHoverFromCursor();

  private:
    TitleBarLayout m_layout;
    std::vector<TitleBarRect> m_interactive;
  };

  // Whether the custom decoration is available on the window system GLFW runs on (glfwGetPlatform()).
  [[nodiscard]] bool supportsCustomDecoration(int platform);

  // Whether the custom decoration starts from an undecorated GLFW window there (Windows, X11) rather than a decorated
  // one that the backend restyles (macOS).
  [[nodiscard]] bool customDecorationStartsUndecorated(int platform);

  // The backend for the window system GLFW runs on, or null where the custom decoration is unavailable.
  [[nodiscard]] std::unique_ptr<WindowChrome> createWindowChrome(Window& owner,
                                                                 GLFWwindow* window,
                                                                 bool showSystemControls);

#if defined(_WIN32)
  [[nodiscard]] std::unique_ptr<WindowChrome> createWin32WindowChrome(Window& owner,
                                                                      GLFWwindow* window);
#elif defined(__APPLE__)
  [[nodiscard]] std::unique_ptr<WindowChrome> createCocoaWindowChrome(Window& owner,
                                                                      GLFWwindow* window,
                                                                      bool showSystemControls);
#else
  [[nodiscard]] bool x11SupportsMoveResize();

  [[nodiscard]] std::unique_ptr<WindowChrome> createX11WindowChrome(Window& owner,
                                                                    GLFWwindow* window);
#endif

} // namespace vke

#endif //VKE_WINDOWCHROME_H
