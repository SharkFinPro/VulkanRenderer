#ifndef VKE_SKINHISTORY_H
#define VKE_SKINHISTORY_H

#include <algorithm>
#include <cstdint>

namespace vke {

  // When the vertices of a skinned mesh are to be written, and whether with how far each moved since the frame before,
  // which the velocity buffer shows. They hold that until they are written again, so for a mesh that keeps its pose it
  // is to be ignored from the next frame on. As with TransformHistory, a mesh that was not drawn the frame before did
  // not move. Engine-independent: checked by the velocity headless test.
  class SkinHistory {
  public:
    enum class Write : uint8_t {
      none,
      // Nor anything, but what they say of how far they moved is out of date
      rest,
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

    // Whether the vertices may stay as they are in a frame that shows nothing of the mesh, though the pose is another
    // one: they hold an older one, not nothing. For such a frame draw is not called.
    [[nodiscard]] bool canWait() const
    {
      return m_drawn && m_outdated;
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

        return Write::rest;
      }

      return Write::none;
    }

  private:
    // The last one it was drawn in
    uint64_t m_frame = 0;
    bool m_drawn = false;
    bool m_outdated = true;
    // Whether the vertices say that they moved
    bool m_moved = false;
  };

  // How many of a skinned mesh's vertices are up to date, from the first on: a coarser level of detail needs fewer
  class PosedVertices {
  public:
    struct Range {
      // How many to write, 0 for none
      uint32_t count = 0;
      // How many of those hold where they were the frame before, and are to say how far they moved
      uint32_t moved = 0;
    };

    // What to write for a level of needed vertices. In the pose they have already, that is all once some are missing.
    [[nodiscard]] Range write(const SkinHistory::Write write,
                              const uint32_t needed)
    {
      const bool posed = write == SkinHistory::Write::still || write == SkinHistory::Write::moved;

      if (!posed && needed <= m_count)
      {
        return {};
      }

      const uint32_t moved = write == SkinHistory::Write::moved ? std::min(m_count, needed) : 0;
      m_count = needed;

      return { .count = needed, .moved = moved };
    }

  private:
    uint32_t m_count = 0;
  };

} // namespace vke

#endif //VKE_SKINHISTORY_H
