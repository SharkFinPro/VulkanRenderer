#ifndef VKE_WINDOW_H
#define VKE_WINDOW_H

#include "EngineConfig.h"
#include "TitleBar.h"
#include "WindowPlacement.h"
#include "utilities/EventSystem.h"
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace vke {

  struct WindowConfig;
  class EventPump;
  class WindowChrome;

  struct ContentScaleEvent {
    float xscale;
    float yscale;
  };

  struct FramebufferResizeEvent {
    int width;
    int height;
  };

  struct KeyCallbackEvent {
    int key;
    int scancode;
    int action;
    int mods;
  };

  struct ScrollEvent {
    double xoffset;
    double yoffset;
  };

  struct DropEvent {
    std::vector<std::string> paths;
  };

  struct CloseRequestEvent {};

  struct FullscreenChangeEvent {
    bool fullscreen;
  };

  // The window was minimized, maximized or restored, by the application or by the window system.
  struct WindowStateEvent {
    bool minimized;
    bool maximized;
  };

  class Window : public EventSystem<ContentScaleEvent, FramebufferResizeEvent, KeyCallbackEvent, ScrollEvent, DropEvent,
                                    CloseRequestEvent, FullscreenChangeEvent, WindowStateEvent> {
  public:
    explicit Window(const EngineConfig::Window& config);
    ~Window();

    // Destroys the GLFW window and leaves this inert: it reads as closed, and what would act on the window does
    // nothing. Idempotent, and run by the destructor; the engine calls it before it terminates GLFW, so a Window the
    // application keeps never touches GLFW afterwards.
    void shutdown();

    [[nodiscard]] bool isOpen() const;

    // Marks the window to close and emits CloseRequestEvent. A listener may call cancelClose() to veto; the decision
    // must be made inside the listener, because the frame loop checks isOpen() before any GUI code runs again.
    void requestClose();

    void cancelClose();

    // Closes without emitting CloseRequestEvent, for when the application has already confirmed.
    void close();

    // Processes the pending events. Returns also while the user is still moving or resizing a window, on every
    // platform but macOS, where a resize holds it until it ends.
    void update();

    // Waits for an event and processes it, for a frame loop with nothing to draw. Events are never processed by
    // calling GLFW directly: on Windows that would take the input of a move or resize in progress.
    void waitForEvents();

    // Enters fullscreen at the current video mode of the monitor the window overlaps most, or leaves it for the
    // windowed placement it had before (centered on the monitor instead when that placement is no longer on any
    // monitor, or when the window was created fullscreen, in which case the configured size is scaled by the monitor's
    // content scale where GLFW_SCALE_TO_MONITOR would have). Emits FullscreenChangeEvent when the mode changes; the
    // swapchain follows through the framebuffer resize this causes.
    void setFullscreen(bool fullscreen);

    [[nodiscard]] bool isFullscreen() const;

    void minimize();

    void maximize();

    // Leaves the minimized or maximized state.
    void restore();

    // Maximizes a window that is not maximized, and restores one that is.
    void toggleMaximize();

    [[nodiscard]] bool isMinimized() const;

    [[nodiscard]] bool isMaximized() const;

    // The decoration in effect: custom only when EngineConfig::Window::decoration asked for it and the window system
    // supports it.
    [[nodiscard]] WindowDecoration getDecoration() const;

    [[nodiscard]] TitleBarCapabilities getTitleBarCapabilities() const;

    // Where the application draws its title bar, in content coordinates (as getCursorPos). Set it again whenever it
    // moves; every frame is fine. Ignored with the standard decoration.
    void setTitleBarLayout(const TitleBarLayout& layout);

    // Hover and press on a window button the application draws. The engine handles the click itself, natively.
    [[nodiscard]] TitleBarControlState getTitleBarControlState(TitleBarControl control) const;

    // The resize edge under the cursor where the window system shows no resize cursor of its own over the client
    // area (X11 with the custom decoration), for the UI layer to show one.
    [[nodiscard]] std::optional<WindowHit> getResizeCursor() const;

    // Called by the engine once ImGui has installed its GLFW callbacks.
    void attachTitleBarInput();

    // Throws std::invalid_argument on a null width or height.
    void getFramebufferSize(int* width,
                            int* height) const;

    [[nodiscard]] bool keyIsPressed(int key) const;

    [[nodiscard]] bool buttonIsPressed(int button) const;

    // The state update and KeyCallbackEvent emission shared by the main window's own keyCallback and
    // handleSecondaryWindowKey() below.
    void handleKey(int key,
                   int scancode,
                   int action,
                   int mods);

    // Same as handleKey(), for scroll events from a detached window.
    void handleScroll(double xoffset,
                      double yoffset);

    // Entry point for a key event from a GLFW window other than the main one (a detached ImGui viewport). Records
    // which window a pressed key came from, so removeInputWindow() can synthesize its release: GLFW never delivers
    // one for a window it is about to destroy, so without this a key held when its window closes would stay "down"
    // forever (e.g. a stuck WASD key after redocking the scene view).
    void handleSecondaryWindowKey(GLFWwindow* sourceWindow,
                                  int key,
                                  int scancode,
                                  int action,
                                  int mods);

    // Registers a GLFW window (a detached ImGui viewport) whose mouse buttons buttonIsPressed() should also check.
    // GLFW tracks per-window button state regardless of callbacks, so no event needs forwarding for it. Moving or
    // resizing the window then doesn't hold up the frame loop either.
    void addInputWindow(GLFWwindow* window);

    // Unregisters the window, releasing (through handleKey(), so KeyCallbackEvent still fires) every key still
    // recorded as held through it.
    void removeInputWindow(GLFWwindow* window);

    void getCursorPos(double& xpos,
                      double& ypos) const;

    void getPreviousCursorPos(double& xpos,
                              double& ypos) const;

    [[nodiscard]] double getScroll() const;

    [[nodiscard]] float getContentScale() const;

    static void scrollCallback(GLFWwindow* window,
                               double xoffset,
                               double yoffset);

    static void framebufferResizeCallback(GLFWwindow* window,
                                          int width,
                                          int height);

    static void contentScaleCallback(GLFWwindow* window,
                                     float xscale,
                                     float yscale);

    [[nodiscard]] GLFWwindow* getWindow() const;

  private:
    GLFWwindow* m_window;

    // The custom decoration's native side; null with the standard decoration.
    std::unique_ptr<WindowChrome> m_chrome;

    std::unique_ptr<EventPump> m_eventPump;

    double m_previousMouseX;
    double m_previousMouseY;
    double m_mouseX = 0.0;
    double m_mouseY = 0.0;

    double m_scroll = 0.0;

    std::unordered_map<int, bool> m_keysPressed;

    std::vector<GLFWwindow*> m_inputWindows;

    // Which registered input window last pressed a given key, so removeInputWindow() knows what to release.
    std::unordered_map<int, GLFWwindow*> m_keyOwnerWindow;

    float m_contentScale = 1.0f;

    const bool m_closeOnEscape;

    // The placement to restore when leaving fullscreen. A window created fullscreen has only a size, from its config,
    // which still needs the monitor's content scale applied (m_windowedSizeIsConfig); a size read from a windowed
    // window already includes it.
    WindowRect m_windowedRect;
    bool m_windowedSizeIsConfig = false;
    bool m_hasWindowedPosition = false;
    bool m_windowedMaximized = false;

    bool m_emittingCloseRequest = false;

    void emitCloseRequest();

    void enterFullscreen();

    void leaveFullscreen();

    static void keyCallback(GLFWwindow* window,
                            int key,
                            int scancode,
                            int action,
                            int mods);

    static void dropCallback(GLFWwindow* window,
                             int pathCount,
                             const char* paths[]);

    static void closeCallback(GLFWwindow* window);

    static void iconifyCallback(GLFWwindow* window,
                                int iconified);

    static void maximizeCallback(GLFWwindow* window,
                                 int maximized);

    void createWindow(const EngineConfig::Window& config,
                      bool undecorated,
                      bool hidden);
  };

} // namespace vke

#endif //VKE_WINDOW_H
