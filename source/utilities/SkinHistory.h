#ifndef VKE_SKINHISTORY_H
#define VKE_SKINHISTORY_H

#include <cstdint>

namespace vke {

  // When the vertices of a skinned mesh are to be written, and whether with how far each moved since the frame before,
  // which the velocity buffer shows. They hold that until they are written again, so a mesh that stops moving is
  // written once more without it, unless nothing reads it. As with TransformHistory, a mesh that was not drawn the
  // frame before did not move. Engine-independent: checked by the velocity headless test.
  class SkinHistory {
  public:
    enum class Write : uint8_t {
      none,
      // In the pose, as if it had been there the frame before
      still,
      // In the pose, moved from what the vertices hold
      moved
    };

    // The pose is another one than the vertices have
    void changePose()
    {
      m_outdated = true;
    }

    // Whether the next draw of another frame writes the vertices
    [[nodiscard]] bool isPending(const bool velocity) const
    {
      return m_outdated || (m_moved && velocity);
    }

    // What to do with the vertices of a mesh that is drawn in frame, which the caller counts and which only ever grows.
    // For a later draw in the same frame that is nothing. velocity is whether anything reads how far they moved.
    [[nodiscard]] Write draw(const uint64_t frame,
                             const bool velocity)
    {
      if (m_drawn && frame == m_frame)
      {
        return Write::none;
      }

      const bool consecutive = m_drawn && frame == m_frame + 1;
      m_drawn = true;
      m_frame = frame;

      if (m_outdated)
      {
        m_outdated = false;
        m_moved = consecutive;

        return consecutive ? Write::moved : Write::still;
      }

      if (m_moved && velocity)
      {
        m_moved = false;

        return Write::still;
      }

      return Write::none;
    }

  private:
    // The last one it was drawn in
    uint64_t m_frame = 0;
    bool m_drawn = false;
    bool m_outdated = true;
    // Whether the vertices hold that they moved
    bool m_moved = false;
  };

} // namespace vke

#endif //VKE_SKINHISTORY_H
