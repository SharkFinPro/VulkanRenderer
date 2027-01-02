#ifndef VKE_LEVELOFDETAIL_H
#define VKE_LEVELOFDETAIL_H

#include <cmath>
#include <cstdint>

namespace vke {

  // How finely models are drawn. A model of a few hundred triangles or more gets coarser levels of detail once it is
  // loaded, made in the background, and each object is drawn at the coarsest one that looks the same from where it is
  // seen. Rays meet the finest level the GPU holds, which is the model itself unless device memory is short.
  // A rig's skin is posed, drawn and traced at one level, which it has only if it was loaded while levels were on.
  struct LevelOfDetail {
    // The most pixels a level may be off the model by. At 1 the picture is about the same; a few pixels suit a weak GPU.
    // 0, or a value that is negative or not finite, draws every model whole and makes no levels.
    float pixelError = 1.0f;
    // The finest level to draw of a model that has it, each about half the triangles of the one before; 0 is the model
    // itself. For a weak GPU, whatever it looks like near by. What is drawn with a pipeline that displaces or adds
    // geometry (curtains, crosses, snake) stays whole.
    uint32_t finestLevel = 0;

    [[nodiscard]] bool isEnabled() const
    {
      return std::isfinite(pixelError) && pixelError > 0.0f;
    }

    [[nodiscard]] bool operator==(const LevelOfDetail&) const = default;
  };

} // namespace vke

#endif //VKE_LEVELOFDETAIL_H
