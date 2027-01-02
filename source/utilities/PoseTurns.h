#ifndef VKE_POSETURNS_H
#define VKE_POSETURNS_H

#include <algorithm>
#include <cmath>
#include <cstdint>

// In which frames a skinned rig takes a new pose. Engine-independent: checked by the poseTurns headless test.
namespace vke {

  // From how many frames a rig takes one pose. sizeSquared is that of its box's diagonal, and pixelSquared that of what
  // one pixel covers where it is nearest to a camera. Where there is no telling, it takes each.
  [[nodiscard]] inline uint32_t poseInterval(const float sizeSquared,
                                             const float pixelSquared,
                                             const float fullRatePixels,
                                             const uint32_t slowestInterval)
  {
    const float interval = std::ceil(fullRatePixels * std::sqrt(pixelSquared / sizeSquared));

    // Also where it is not a number
    if (!(interval > 1.0f))
    {
      return 1;
    }

    return interval < static_cast<float>(slowestInterval) ? static_cast<uint32_t>(interval)
                                                          : std::max(slowestInterval, 1u);
  }

  // Of one rig. Rigs with consecutive phases and the same interval are spread evenly over the frames.
  class PoseTurns {
  public:
    explicit PoseTurns(const uint32_t phase)
      : m_phase(phase)
    {}

    // There is a new pose
    void change()
    {
      m_pending = true;
    }

    // As change, but for what the next frame is to show
    void require()
    {
      m_pending = true;
      m_required = true;
    }

    // Whether the rig, which is drawn in frame, takes the new pose now. It waits for less than interval frames since the
    // last one, and not at all when it was not drawn the frame before. Frames are counted by the caller and only grow.
    [[nodiscard]] bool take(const uint64_t frame,
                            const uint32_t interval)
    {
      const bool consecutive = m_seen && frame <= m_frame + 1;
      m_seen = true;
      m_frame = frame;

      const bool waits = !m_required && consecutive && frame < m_taken + interval && (frame + m_phase) % interval != 0;

      if (!m_pending || waits)
      {
        return false;
      }

      m_pending = false;
      m_required = false;
      m_taken = frame;

      return true;
    }

  private:
    uint32_t m_phase;
    bool m_pending = false;
    bool m_required = false;
    bool m_seen = false;
    // The last one it was drawn in
    uint64_t m_frame = 0;
    // The last one it took a pose in
    uint64_t m_taken = 0;
  };

} // namespace vke

#endif //VKE_POSETURNS_H
