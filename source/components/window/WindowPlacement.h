#ifndef VKE_WINDOWPLACEMENT_H
#define VKE_WINDOWPLACEMENT_H

#include <cstddef>
#include <optional>
#include <span>

namespace vke {

  // A rectangle in the window system's screen coordinates: a window's client area, a monitor or a monitor's work area.
  struct WindowRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
  };

  // The index of the area in areas that window overlaps most, the first of equal overlaps, or nullopt when it overlaps
  // none of them. Picks the monitor a window should go fullscreen on.
  [[nodiscard]] std::optional<size_t> findMostOverlappedArea(const WindowRect& window,
                                                             std::span<const WindowRect> areas);

  // A width by height rectangle centered in area. A rectangle larger than area keeps its size and is placed at area's
  // top-left corner; its frame and title bar lie outside the client rectangle and may still overhang the area.
  [[nodiscard]] WindowRect centerInArea(int width,
                                        int height,
                                        const WindowRect& area);

  // A width by height window size scaled by the content scale of the monitor it opens on, as GLFW_SCALE_TO_MONITOR
  // does for a windowed creation (truncated, as GLFW does), then limited to area's size and centered in it. Only the
  // client size is limited: the frame and title bar sit outside it and may overhang. A non-positive scale counts as 1.
  [[nodiscard]] WindowRect centerScaledInArea(int width,
                                              int height,
                                              float xscale,
                                              float yscale,
                                              const WindowRect& area);

  // Where a window leaving fullscreen goes: saved, its placement before entering, while it still overlaps one of
  // workAreas; otherwise (its monitor was disconnected or rearranged meanwhile) saved's size centered in fallback.
  [[nodiscard]] WindowRect restoreWindowedRect(const WindowRect& saved,
                                               std::span<const WindowRect> workAreas,
                                               const WindowRect& fallback);

  // Where a window leaving fullscreen goes. A size taken from the config (sizeIsConfig) on a platform that scales
  // windows to the monitor (platformScales) is the scaled size centered in fallback; otherwise a remembered position
  // (hasPosition) is restored through restoreWindowedRect; otherwise remembered's size is centered in fallback.
  [[nodiscard]] WindowRect chooseLeaveFullscreenRect(bool sizeIsConfig,
                                                     bool platformScales,
                                                     bool hasPosition,
                                                     const WindowRect& remembered,
                                                     std::span<const WindowRect> workAreas,
                                                     const WindowRect& fallback,
                                                     float xscale,
                                                     float yscale);

} // namespace vke

#endif //VKE_WINDOWPLACEMENT_H
