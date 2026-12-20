#ifndef VKE_TRANSFORMHISTORY_H
#define VKE_TRANSFORMHISTORY_H

#include <glm/mat4x4.hpp>
#include <cstdint>

namespace vke {

  // The matrix an object had on the last frame it was submitted before the current one, kept on the object itself so
  // no map keyed by object can dangle. The renderer calls advance at each submission; the first of a frame moves the
  // history on and later ones in the same frame see the same answer. Engine-independent: checked by the velocity
  // headless test.
  struct TransformHistory {
    glm::mat4 current { 1.0f };
    glm::mat4 previous { 1.0f };
    uint64_t frame = 0;
    bool seen = false;

    // The matrix to treat as the previous one for a submission of model in frame (frames are counted by the caller and
    // only ever grow). An object seen for the first time, or not submitted in the frame before, has no previous and
    // gets its current matrix.
    [[nodiscard]] glm::mat4 advance(const glm::mat4& model,
                                    const uint64_t submittedFrame)
    {
      if (seen && submittedFrame == frame)
      {
        return previous;
      }

      const bool consecutive = seen && submittedFrame == frame + 1;

      previous = consecutive ? current : model;
      current = model;
      frame = submittedFrame;
      seen = true;

      return previous;
    }
  };

} // namespace vke

#endif //VKE_TRANSFORMHISTORY_H
