#include "TitleBar.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace vke {

  bool TitleBarRect::isEmpty() const
  {
    return !(width > 0.0f && height > 0.0f);
  }

  bool TitleBarRect::contains(const float px,
                              const float py) const
  {
    return !isEmpty() && px >= x && px < x + width && py >= y && py < y + height;
  }

  namespace {

    // 0 inside, 1 on the near border (left or top), 2 on the far one (right or bottom).
    int borderBand(const float position,
                   const float extent,
                   const float border)
    {
      if (position < border)
      {
        return 1;
      }

      return position >= extent - border ? 2 : 0;
    }

    std::optional<WindowHit> hitResizeEdge(const float x,
                                           const float y,
                                           const WindowHitFrame& frame)
    {
      if (!frame.resizable || frame.resizeBorder <= 0.0f)
      {
        return std::nullopt;
      }

      // Indexed by vertical band * 3 + horizontal band; corners take precedence over the edges they join.
      static constexpr std::array<std::optional<WindowHit>, 9> EDGES {
        std::nullopt, WindowHit::resizeLeft, WindowHit::resizeRight,
        WindowHit::resizeTop, WindowHit::resizeTopLeft, WindowHit::resizeTopRight,
        WindowHit::resizeBottom, WindowHit::resizeBottomLeft, WindowHit::resizeBottomRight
      };

      const int horizontal = borderBand(x, frame.width, frame.resizeBorder);
      const int vertical = borderBand(y, frame.height, frame.resizeBorder);

      return EDGES[static_cast<std::size_t>(vertical * 3 + horizontal)];
    }

    std::optional<WindowHit> hitButton(const TitleBarLayout& layout,
                                       const float x,
                                       const float y)
    {
      if (layout.closeButton.contains(x, y))
      {
        return WindowHit::closeButton;
      }

      if (layout.maximizeButton.contains(x, y))
      {
        return WindowHit::maximizeButton;
      }

      if (layout.minimizeButton.contains(x, y))
      {
        return WindowHit::minimizeButton;
      }

      return std::nullopt;
    }

  } // namespace

  WindowHit hitTestWindow(const TitleBarLayout& layout,
                          const float x,
                          const float y,
                          const WindowHitFrame& frame)
  {
    const bool inside = x >= 0.0f && y >= 0.0f && x < frame.width && y < frame.height;
    if (frame.fullscreen || !inside)
    {
      return WindowHit::client;
    }

    if (const auto edge = hitResizeEdge(x, y, frame))
    {
      return *edge;
    }

    if (const auto button = hitButton(layout, x, y))
    {
      return *button;
    }

    const bool interactive = std::ranges::any_of(layout.interactive, [&](const TitleBarRect& rect) {
      return rect.contains(x, y);
    });

    return !interactive && layout.caption.contains(x, y) ? WindowHit::caption : WindowHit::client;
  }

  bool isResizeHit(const WindowHit hit)
  {
    return hit >= WindowHit::resizeLeft;
  }

  std::optional<TitleBarControl> controlForHit(const WindowHit hit)
  {
    switch (hit)
    {
      case WindowHit::minimizeButton:
        return TitleBarControl::minimize;
      case WindowHit::maximizeButton:
        return TitleBarControl::maximize;
      case WindowHit::closeButton:
        return TitleBarControl::close;
      default:
        return std::nullopt;
    }
  }

  std::optional<int> netWmMoveResizeDirection(const WindowHit hit)
  {
    // _NET_WM_MOVERESIZE_SIZE_TOPLEFT (0) clockwise to _SIZE_LEFT (7), then _MOVE (8).
    switch (hit)
    {
      case WindowHit::resizeTopLeft:
        return 0;
      case WindowHit::resizeTop:
        return 1;
      case WindowHit::resizeTopRight:
        return 2;
      case WindowHit::resizeRight:
        return 3;
      case WindowHit::resizeBottomRight:
        return 4;
      case WindowHit::resizeBottom:
        return 5;
      case WindowHit::resizeBottomLeft:
        return 6;
      case WindowHit::resizeLeft:
        return 7;
      case WindowHit::caption:
        return 8;
      default:
        return std::nullopt;
    }
  }

  void TitleBarButtonTracker::press(const WindowHit hit)
  {
    m_pressed = controlForHit(hit);
  }

  std::optional<TitleBarControl> TitleBarButtonTracker::release(const WindowHit hit)
  {
    const auto pressedControl = m_pressed;
    m_pressed.reset();

    if (pressedControl && pressedControl == controlForHit(hit))
    {
      return pressedControl;
    }

    return std::nullopt;
  }

  void TitleBarButtonTracker::cancel()
  {
    m_pressed.reset();
  }

  std::optional<TitleBarControl> TitleBarButtonTracker::pressed() const
  {
    return m_pressed;
  }

  DoubleClickDetector::DoubleClickDetector(const double interval,
                                           const float distance)
    : m_interval(interval), m_distance(distance)
  {}

  bool DoubleClickDetector::press(const double time,
                                  const float x,
                                  const float y)
  {
    const bool isDouble = m_lastTime && time - *m_lastTime <= m_interval && std::abs(x - m_lastX) <= m_distance &&
                          std::abs(y - m_lastY) <= m_distance;

    if (isDouble)
    {
      m_lastTime.reset();
      return true;
    }

    m_lastTime = time;
    m_lastX = x;
    m_lastY = y;
    return false;
  }

  void DoubleClickDetector::reset()
  {
    m_lastTime.reset();
  }

} // namespace vke
