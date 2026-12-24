// The event pump on Windows. Moving or resizing a window runs a modal loop inside DefWindowProc, so the event call that
// dispatched the press does not return until the button is released. The event call therefore runs as a resumable call:
// while a modal loop runs, the windows' procedures suspend it once the loop has handled its pending input, the frame
// loop gets a frame, and the next poll carries on inside the modal loop.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "EventPump.h"
#include "Win32ResumableCall.h"

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <commctrl.h>
#include <windowsx.h>

#include <chrono>
#include <exception>
#include <iostream>
#include <utility>
#include <vector>

namespace vke {

  namespace {

    constexpr UINT_PTR SUBCLASS_ID = 0x564B4550; // "VKEP"
    constexpr UINT_PTR TIMER_ID = 0x564B4550;

    // How long steady input may keep a modal loop from going idle before a frame is due anyway.
    constexpr std::chrono::milliseconds MAX_INPUT_TIME { 8 };

    // Canceled, a modal loop ends the next time it runs. The limit only keeps a shutdown from hanging if it does not.
    constexpr int MAX_CANCEL_ATTEMPTS = 100;

    class Win32EventPump final : public EventPump {
    public:
      ~Win32EventPump() override
      {
        cancelModalLoop();

        if (m_cancelException)
        {
          std::cerr << "An event listener threw while its window closed; no event call is left to report it to\n";
        }

        for (const HWND hwnd : m_windows)
        {
          RemoveWindowSubclass(hwnd, subclassProc, SUBCLASS_ID);
        }
      }

      void poll() override
      {
        m_framesWanted = true;
        processEvents(glfwPollEvents);
      }

      void wait() override
      {
        // No frame is drawn, so a modal loop is left to wait for input, with only the timer to suspend it.
        m_framesWanted = false;
        processEvents(glfwWaitEvents);
      }

      void addWindow(GLFWwindow* window) override
      {
        const HWND hwnd = glfwGetWin32Window(window);

        if (SetWindowSubclass(hwnd, subclassProc, SUBCLASS_ID, reinterpret_cast<DWORD_PTR>(this)))
        {
          m_windows.push_back(hwnd);
        }
      }

      void removeWindow(GLFWwindow* window) override
      {
        const HWND hwnd = glfwGetWin32Window(window);

        // The suspended call is inside this window's procedure, which must return before the window goes.
        if (hwnd == m_modalWindow)
        {
          cancelModalLoop();
        }

        RemoveWindowSubclass(hwnd, subclassProc, SUBCLASS_ID);
        std::erase(m_windows, hwnd);
      }

    private:
      Win32ResumableCall m_call;

      std::vector<HWND> m_windows;

      // The window being moved or resized, or null.
      HWND m_modalWindow = nullptr;

      // What a listener threw while a modal loop was canceled.
      std::exception_ptr m_cancelException;

      bool m_framesWanted = true;
      std::chrono::steady_clock::time_point m_resumeTime;

      void processEvents(void (*call)())
      {
        if (m_cancelException)
        {
          std::rethrow_exception(std::exchange(m_cancelException, nullptr));
        }

        try
        {
          m_call.run(call);
        }
        catch (...)
        {
          // The exception unwound any modal loop, so its end is never announced.
          leaveModalLoop();
          throw;
        }
      }

      // Ending the loop delivers pending events. This runs while a window or the engine is torn down, so what a listener
      // throws waits for the next poll.
      void cancelModalLoop()
      {
        for (int i = 0; i < MAX_CANCEL_ATTEMPTS && m_call.isSuspended(); ++i)
        {
          if (m_modalWindow != nullptr)
          {
            SendMessageW(m_modalWindow, WM_CANCELMODE, 0, 0);
          }

          try
          {
            processEvents(glfwPollEvents);
          }
          catch (...)
          {
            m_cancelException = std::current_exception();
            return;
          }
        }
      }

      void enterModalLoop(const HWND hwnd)
      {
        m_modalWindow = hwnd;
        m_resumeTime = std::chrono::steady_clock::now();

        // WM_PAINT is what normally gives the frame loop its turn. The timer stands in when no paint arrives.
        SetTimer(hwnd, TIMER_ID, USER_TIMER_MINIMUM, nullptr);
        requestTurn();
      }

      void leaveModalLoop()
      {
        if (m_modalWindow != nullptr)
        {
          KillTimer(m_modalWindow, TIMER_ID);
          m_modalWindow = nullptr;
        }
      }

      // Windows hands out WM_PAINT only when no input is waiting, so the modal loop handles its input first, as a poll
      // would, and then comes back at once.
      void requestTurn() const
      {
        if (m_framesWanted && m_modalWindow != nullptr)
        {
          RedrawWindow(m_modalWindow, nullptr, nullptr, RDW_INTERNALPAINT);
        }
      }

      void giveTurn()
      {
        // Messages also arrive from calls the frame loop makes, which are not inside the event call.
        if (m_modalWindow == nullptr || !m_call.isInside())
        {
          return;
        }

        m_call.suspend();

        m_resumeTime = std::chrono::steady_clock::now();
        requestTurn();
      }

      // Input that never lets up would hold back WM_PAINT and the timer alike.
      void giveOverdueTurn()
      {
        if (std::chrono::steady_clock::now() - m_resumeTime >= MAX_INPUT_TIME)
        {
          giveTurn();
        }
      }

      // On a press on the caption Windows waits for the mouse to move, or half a second, before the modal loop starts,
      // and dispatches nothing meanwhile. A move message ends that wait.
      static void skipDragWait(const HWND hwnd,
                               const LPARAM screenPosition)
      {
        POINT point { GET_X_LPARAM(screenPosition), GET_Y_LPARAM(screenPosition) };
        ScreenToClient(hwnd, &point);
        PostMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
      }

      LRESULT handle(const HWND hwnd,
                     const UINT message,
                     const WPARAM wParam,
                     const LPARAM lParam)
      {
        switch (message)
        {
          case WM_NCLBUTTONDOWN:
            if (wParam == HTCAPTION)
            {
              skipDragWait(hwnd, lParam);
            }
            break;

          case WM_ENTERSIZEMOVE:
            enterModalLoop(hwnd);
            break;

          case WM_EXITSIZEMOVE:
            leaveModalLoop();
            break;

          case WM_MOVING:
          case WM_SIZING:
            giveOverdueTurn();
            break;

          case WM_PAINT:
          {
            // Validates the window first, or the paint would repeat.
            const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
            giveTurn();
            return result;
          }

          case WM_TIMER:
            if (wParam == TIMER_ID)
            {
              giveTurn();
              return 0;
            }
            break;

          default:
            break;
        }

        return DefSubclassProc(hwnd, message, wParam, lParam);
      }

      static LRESULT CALLBACK subclassProc(HWND hwnd,
                                           UINT message,
                                           WPARAM wParam,
                                           LPARAM lParam,
                                           UINT_PTR /*id*/,
                                           DWORD_PTR data)
      {
        return reinterpret_cast<Win32EventPump*>(data)->handle(hwnd, message, wParam, lParam);
      }
    };

  } // namespace

  std::unique_ptr<EventPump> createWin32EventPump()
  {
    return std::make_unique<Win32EventPump>();
  }

} // namespace vke
