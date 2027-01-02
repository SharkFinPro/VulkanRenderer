#ifndef VKE_IMAGEACQUISITION_H
#define VKE_IMAGEACQUISITION_H

#include <cstdint>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

namespace vke {

  // Which semaphore each frame in flight acquires its swapchain image with, and the image a frame acquired but never
  // drew to, since an exception ended it. Such an image cannot be given back without presenting it, and its semaphore
  // stays signaled, so the next frame takes over both instead of acquiring. Engine-independent: checked by the
  // frameTimeline headless test.
  class ImageAcquisition {
  public:
    explicit ImageAcquisition(const uint32_t framesInFlight)
      : m_semaphores(framesInFlight)
    {
      std::iota(m_semaphores.begin(), m_semaphores.end(), 0u);
    }

    // The index of the semaphore of the frame slot.
    [[nodiscard]] uint32_t semaphoreOf(const uint32_t slot) const
    {
      return m_semaphores[slot];
    }

    // The image an earlier frame left, which is now the slot's along with its semaphore. The slot's own goes to the
    // earlier frame's slot, and is free: the slot's last frame, which waited on it, has finished.
    [[nodiscard]] std::optional<uint32_t> takeOver(const uint32_t slot)
    {
      if (!m_held)
      {
        return std::nullopt;
      }

      std::swap(m_semaphores[slot], m_semaphores[m_held->slot]);
      m_held->slot = slot;

      return m_held->image;
    }

    // The slot's semaphore will be signaled for the image.
    void acquired(const uint32_t slot,
                  const uint32_t image)
    {
      m_held = Held { .slot = slot, .image = image };
    }

    // A submission waits on the semaphore of the image held.
    void consumed()
    {
      m_held.reset();
    }

    // The index of the semaphore that is signaled, or will be, with no submission waiting on it.
    [[nodiscard]] std::optional<uint32_t> heldSemaphore() const
    {
      return m_held ? std::optional(m_semaphores[m_held->slot]) : std::nullopt;
    }

  private:
    struct Held {
      uint32_t slot;
      uint32_t image;
    };

    std::vector<uint32_t> m_semaphores; // indexed by frame in flight
    std::optional<Held> m_held;
  };

} // namespace vke

#endif //VKE_IMAGEACQUISITION_H
