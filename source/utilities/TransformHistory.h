#ifndef VKE_TRANSFORMHISTORY_H
#define VKE_TRANSFORMHISTORY_H

#include <glm/mat4x4.hpp>
#include <cstdint>

namespace vke {

  // The matrix an object had on the last frame it was submitted before the current one, kept on the object itself so
  // no map keyed by object can dangle. The renderer calls advance at each submission. The first submission of a frame
  // moves the history on and is the one the next frame's previous comes from; a later submission in the same frame
  // with the same matrix sees the same answer, and one with a different matrix has no history of its own (its previous
  // is its matrix, so it shows no motion). Engine-independent: checked by the velocity headless test.
  struct TransformHistory {
    glm::mat4 current { 1.0f };
    glm::mat4 previous { 1.0f };
    uint64_t frame = 0;
    bool seen = false;
    // Whether previous was current as of the first submission of frame
    bool still = false;

    // The matrix to treat as the previous one for a submission of model in frame (frames are counted by the caller and
    // only ever grow). An object seen for the first time, or not submitted in the frame before, has no previous and
    // gets its current matrix.
    [[nodiscard]] glm::mat4 advance(const glm::mat4& model,
                                    const uint64_t submittedFrame)
    {
      if (seen && submittedFrame == frame)
      {
        // The object may have moved for good, which only advance can tell in the next frame
        still = still && model == current;

        return model == current ? previous : model;
      }

      const bool consecutive = seen && submittedFrame == frame + 1;

      previous = consecutive ? current : model;
      current = model;
      frame = submittedFrame;
      seen = true;
      still = previous == current;

      return previous;
    }

    // For an object that was submitted with the same matrix in every frame up to submittedFrame without any of them
    // being counted: counts them. A history that was not at rest is left as it is.
    void restUntil(const uint64_t submittedFrame)
    {
      if (seen && still && submittedFrame > frame)
      {
        frame = submittedFrame;
      }
    }

    // In place of advance, for an object whose matrix is still current: returns true when its previous matrix is that one
    // too, having counted the submission. Otherwise it does nothing, and advance is to be called.
    [[nodiscard]] bool rest(const uint64_t submittedFrame)
    {
      if (!seen || !still || (submittedFrame != frame && submittedFrame != frame + 1))
      {
        return false;
      }

      frame = submittedFrame;

      return true;
    }
  };

} // namespace vke

#endif //VKE_TRANSFORMHISTORY_H
