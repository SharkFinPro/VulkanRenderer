#ifndef VKE_POSEUPDATERATE_H
#define VKE_POSEUPDATERATE_H

#include <cmath>
#include <cstdint>

namespace vke {

  // How often skinned rigs take the pose the application gives them, which is what they cost the GPU. Off, every rig
  // takes it in every frame. On, one that looks small keeps its pose for some frames, and the rigs take turns. It still
  // moves, turns and scales in every frame.
  struct PoseUpdateRate {
    // Rigs at least so many pixels large, by the diagonal of the box around all their parts, take every pose; those half
    // as large every second, a third as large every third. 0, or a value that is negative or not finite, turns it off.
    float fullRatePixels = 0.0f;
    // The most frames from one pose to the next, however small the rig; up to 1 turns it off
    uint32_t slowestInterval = 4;

    [[nodiscard]] bool isEnabled() const
    {
      return std::isfinite(fullRatePixels) && fullRatePixels > 0.0f && slowestInterval > 1;
    }

    [[nodiscard]] bool operator==(const PoseUpdateRate&) const = default;
  };

} // namespace vke

#endif //VKE_POSEUPDATERATE_H
