// The custom decoration on Windows. GLFW creates the window undecorated, so its size math assumes no frame; this
// subclass puts back the styles Windows keys its window management on (caption, sizing frame, minimize and maximize
// boxes: Aero Snap, Snap Layouts, the minimize and maximize animations, the system menu) while WM_NCCALCSIZE keeps
// the client area the whole window, so GLFW's assumption stays true. WM_NCHITTEST then tells Windows which parts of
// the client are caption, buttons and resize border, and Windows does the rest itself.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "WindowChrome.h"
#include "components/window/Window.h"

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <array>
#include <cstddef>

namespace vke {

  namespace {

    constexpr UINT_PTR SUBCLASS_ID = 0x564B4543; // "VKEC"

    // DWMWA_WINDOW_CORNER_PREFERENCE and DWMWCP_ROUND, from the Windows 11 SDK; older SDKs lack the names, and older
    // Windows ignores the attribute.
    constexpr DWORD CORNER_PREFERENCE_ATTRIBUTE = 33;
    constexpr DWORD CORNER_ROUND = 2;

    // Windows 11 is build 22000 or later. RtlGetVersion reports the real version, where GetVersionEx reports what the
    // executable's manifest claims to support.
    bool isWindows11OrLater()
    {
      using RtlGetVersionFunction = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);

      const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
      if (ntdll == nullptr)
      {
        return false;
      }

      const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFunction>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
      if (rtlGetVersion == nullptr)
      {
        return false;
      }

      RTL_OSVERSIONINFOW info{};
      info.dwOSVersionInfoSize = sizeof(info);
      if (rtlGetVersion(&info) != 0)
      {
        return false;
      }

      return info.dwMajorVersion > 10 || (info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000);
    }

    // Indexed by WindowHit, in its declaration order.
    constexpr std::array<LRESULT, 13> HIT_CODES {
      HTCLIENT, HTCAPTION, HTMINBUTTON, HTMAXBUTTON, HTCLOSE, HTLEFT, HTRIGHT, HTTOP, HTBOTTOM, HTTOPLEFT, HTTOPRIGHT,
      HTBOTTOMLEFT, HTBOTTOMRIGHT
    };

    LRESULT toHitCode(const WindowHit hit)
    {
      return HIT_CODES[static_cast<std::size_t>(hit)];
    }

    WindowHit fromButtonHitCode(const WPARAM code)
    {
      switch (code)
      {
        case HTMINBUTTON:
          return WindowHit::minimizeButton;
        case HTMAXBUTTON:
          return WindowHit::maximizeButton;
        case HTCLOSE:
          return WindowHit::closeButton;
        default:
          return WindowHit::client;
      }
    }

    bool isButtonHitCode(const WPARAM code)
    {
      return code == HTMINBUTTON || code == HTMAXBUTTON || code == HTCLOSE;
    }

    class Win32WindowChrome final : public WindowChrome {
    public:
      Win32WindowChrome(Window& owner,
                        GLFWwindow* window)
        : WindowChrome(owner, window), m_hwnd(glfwGetWin32Window(window)), m_snapLayouts(isWindows11OrLater())
      {
        SetWindowSubclass(m_hwnd, subclassProc, SUBCLASS_ID, reinterpret_cast<DWORD_PTR>(this));

        applyStyles();

        // The client area covers the frame, so DWM would draw no shadow; one pixel of frame extended into it brings
        // the shadow back, under the swapchain's opaque content.
        constexpr MARGINS shadowMargins { 1, 1, 1, 1 };
        DwmExtendFrameIntoClientArea(m_hwnd, &shadowMargins);

        DwmSetWindowAttribute(m_hwnd, CORNER_PREFERENCE_ATTRIBUTE, &CORNER_ROUND, sizeof(CORNER_ROUND));
      }

      ~Win32WindowChrome() override
      {
        if (m_hwnd != nullptr)
        {
          RemoveWindowSubclass(m_hwnd, subclassProc, SUBCLASS_ID);
        }
      }

      Win32WindowChrome(const Win32WindowChrome&) = delete;
      Win32WindowChrome& operator=(const Win32WindowChrome&) = delete;

      void update() override
      {
        // GLFW resets the style when the resizable attribute changes, and a window created fullscreen comes back
        // from it with the undecorated style GLFW gave it.
        applyStyles();

        // A press on a button released outside the window reaches it as no message at all.
        if (m_buttons.pressed() && (GetKeyState(VK_LBUTTON) & 0x8000) == 0)
        {
          m_buttons.cancel();
        }
      }

      [[nodiscard]] TitleBarCapabilities getCapabilities() const override
      {
        TitleBarCapabilities capabilities;
        capabilities.customTitleBar = true;
        capabilities.snapLayouts = m_snapLayouts;
        return capabilities;
      }

    protected:
      [[nodiscard]] float getResizeBorder() const override
      {
        // The width of the sizing frame Windows would give this window at its DPI.
        const UINT dpi = GetDpiForWindow(m_hwnd);
        return static_cast<float>(GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                                  GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi));
      }

      void activate(const TitleBarControl control) override
      {
        // The same system commands the standard buttons send, so animations, Snap and close requests follow the
        // native path. Posted, since this runs inside a mouse message.
        WPARAM command = SC_CLOSE;
        switch (control)
        {
          case TitleBarControl::minimize:
            command = SC_MINIMIZE;
            break;
          case TitleBarControl::maximize:
            command = IsZoomed(m_hwnd) ? SC_RESTORE : SC_MAXIMIZE;
            break;
          case TitleBarControl::close:
            command = SC_CLOSE;
            break;
        }

        PostMessageW(m_hwnd, WM_SYSCOMMAND, command, 0);
      }

    private:
      HWND m_hwnd;
      bool m_snapLayouts;
      bool m_trackingLeave = false;

      [[nodiscard]] bool isFullscreen() const
      {
        return glfwGetWindowMonitor(m_window) != nullptr;
      }

      void applyStyles() const
      {
        if (isFullscreen())
        {
          return;
        }

        const auto style = static_cast<DWORD>(GetWindowLongW(m_hwnd, GWL_STYLE));

        DWORD wanted = (style & ~static_cast<DWORD>(WS_POPUP)) | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        if (glfwGetWindowAttrib(m_window, GLFW_RESIZABLE) == GLFW_TRUE)
        {
          wanted |= WS_THICKFRAME | WS_MAXIMIZEBOX;
        }
        else
        {
          wanted &= ~static_cast<DWORD>(WS_THICKFRAME | WS_MAXIMIZEBOX);
        }

        if (wanted == style)
        {
          return;
        }

        SetWindowLongW(m_hwnd, GWL_STYLE, static_cast<LONG>(wanted));
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
      }

      [[nodiscard]] WindowHit hitTestScreen(const LPARAM lParam) const
      {
        POINT point { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(m_hwnd, &point);

        // GLFW's window coordinates on Windows are client pixels.
        return hitTest(static_cast<float>(point.x), static_cast<float>(point.y));
      }

      void trackLeave()
      {
        if (m_trackingLeave)
        {
          return;
        }

        TRACKMOUSEEVENT track {
          .cbSize = sizeof(TRACKMOUSEEVENT),
          .dwFlags = TME_LEAVE | TME_NONCLIENT,
          .hwndTrack = m_hwnd,
          .dwHoverTime = 0
        };
        m_trackingLeave = TrackMouseEvent(&track) != FALSE;
      }

      // The client area is the whole window. A maximized window can overhang its monitor by the sizing frame, so it
      // is held to the work area instead.
      void calculateClientArea(NCCALCSIZE_PARAMS& params) const
      {
        if (!IsZoomed(m_hwnd) || isFullscreen())
        {
          return;
        }

        MONITORINFO monitorInfo { .cbSize = sizeof(MONITORINFO) };
        if (!GetMonitorInfoW(MonitorFromRect(&params.rgrc[0], MONITOR_DEFAULTTONEAREST), &monitorInfo))
        {
          return;
        }

        if (RECT clamped; IntersectRect(&clamped, &params.rgrc[0], &monitorInfo.rcWork))
        {
          params.rgrc[0] = clamped;
        }
      }

      // Hover over the buttons. Never handled here: Windows times the Snap Layouts flyout from these messages.
      void trackHover(const UINT message,
                      const WPARAM wParam)
      {
        switch (message)
        {
          case WM_NCMOUSEMOVE:
            m_hovered = isButtonHitCode(wParam) ? controlForHit(fromButtonHitCode(wParam)) : std::nullopt;
            trackLeave();
            break;
          case WM_NCMOUSELEAVE:
            m_trackingLeave = false;
            m_hovered.reset();
            break;
          case WM_MOUSEMOVE:
            m_hovered.reset();
            break;
          case WM_LBUTTONUP:
            // A press on a button released over the client area.
            m_buttons.cancel();
            break;
          default:
            break;
        }
      }

      // Presses and releases on the buttons, which Windows would otherwise track as classic caption buttons and
      // paint a Windows 95 style button over the application's. Returns whether the message was taken.
      bool handleButton(const UINT message,
                        const WPARAM wParam)
      {
        if (!isButtonHitCode(wParam))
        {
          m_buttons.cancel();
          return false;
        }

        if (message == WM_NCLBUTTONUP)
        {
          if (const auto clicked = m_buttons.release(fromButtonHitCode(wParam)))
          {
            activate(*clicked);
          }
        }
        else
        {
          m_buttons.press(fromButtonHitCode(wParam));
        }

        return true;
      }

      // Returns whether the message is fully handled here; result is its return value then.
      bool handle(const UINT message,
                  const WPARAM wParam,
                  const LPARAM lParam,
                  LRESULT& result)
      {
        result = 0;

        switch (message)
        {
          case WM_NCCALCSIZE:
            // Without wParam, lParam is the window rectangle, and leaving it as is makes it the client area too.
            if (wParam != FALSE)
            {
              calculateClientArea(*reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam));
            }
            return true;

          case WM_NCHITTEST:
            result = toHitCode(hitTestScreen(lParam));
            return true;

          case WM_NCLBUTTONDOWN:
          case WM_NCLBUTTONDBLCLK:
          case WM_NCLBUTTONUP:
            return handleButton(message, wParam);

          case WM_NCDESTROY:
            RemoveWindowSubclass(m_hwnd, subclassProc, SUBCLASS_ID);
            m_hwnd = nullptr;
            return false;

          default:
            trackHover(message, wParam);
            return false;
        }
      }

      static LRESULT CALLBACK subclassProc(HWND hwnd,
                                           UINT message,
                                           WPARAM wParam,
                                           LPARAM lParam,
                                           UINT_PTR /*id*/,
                                           DWORD_PTR data)
      {
        auto* chrome = reinterpret_cast<Win32WindowChrome*>(data);

        if (LRESULT result = 0; chrome->handle(message, wParam, lParam, result))
        {
          return result;
        }

        return DefSubclassProc(hwnd, message, wParam, lParam);
      }
    };

  } // namespace

  std::unique_ptr<WindowChrome> createWin32WindowChrome(Window& owner,
                                                        GLFWwindow* window)
  {
    return std::make_unique<Win32WindowChrome>(owner, window);
  }

} // namespace vke
