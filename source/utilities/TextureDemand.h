#ifndef VKE_TEXTUREDEMAND_H
#define VKE_TEXTUREDEMAND_H

#include "DemandAlerts.h"
#include "LodSelection.h"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

// Which mip levels the draws of a frame need of their textures, estimated on the CPU from where the objects are. Engine
// independent: checked by the textureResidency headless test. The estimate errs toward finer levels: what a sampler
// picks is at least as coarse, so a texture without the levels finer than this looks the same.

namespace vke {

  // What was asked of a texture since the last look at it. The renderer notes every use of it, so this costs two
  // comparisons.
  struct TextureDemand {
    // The least distance in texture coordinates from one pixel to the next, squared. The largest float: nothing drew
    // it.
    float coordsPerPixelSquared = std::numeric_limits<float>::max();
    // One of the draws was in a view, not only near one
    bool seen = false;

    // Whom to tell once, and by which index, when a draw asks for more than this distance, squared
    float alertBelow = 0.0f;
    uint32_t alertIndex = 0;
    DemandAlerts* alerts = nullptr;

    // Anything that is not finite, or NaN, needs every level
    void note(const float squared,
              const bool inView)
    {
      coordsPerPixelSquared = std::isfinite(squared) ? std::min(coordsPerPixelSquared, squared) : 0.0f;
      seen = seen || inView;

      if (coordsPerPixelSquared < alertBelow)
      {
        alertBelow = 0.0f;
        alerts->add(alertIndex);
      }
    }

    // For a use whose size on screen is not known
    void noteWhole()
    {
      note(0.0f, true);
    }

    // Returns what was asked and starts over
    [[nodiscard]] TextureDemand take()
    {
      TextureDemand taken;
      taken.coordsPerPixelSquared = std::exchange(coordsPerPixelSquared, taken.coordsPerPixelSquared);
      taken.seen = std::exchange(seen, false);

      return taken;
    }

    [[nodiscard]] bool isNone() const
    {
      return coordsPerPixelSquared == std::numeric_limits<float>::max();
    }
  };

  // A view as the demand sees it: allowedErrorSquared is the least distance in the world from one pixel to the next,
  // squared, at distance 1. Away from the middle of a perspective view pixels are closer together than there, by up to
  // 1 / cos^2 of the angle to the view direction, so what holds at the view's corners is taken for all of it. The
  // aspect ratio is the projection's, whose pixels are square.
  [[nodiscard]] inline LodCamera makeTextureCamera(const glm::vec3 position,
                                                   const glm::mat4& projection,
                                                   const float viewportHeight)
  {
    const float x = 1.0f / projection[0][0];
    const float y = 1.0f / projection[1][1];
    const float corner = projection[2][3] != 0.0f ? 1.0f + x * x + y * y : 1.0f;

    return makeLodCamera(position, projection, viewportHeight, 1.0f / corner);
  }

  // The distance in texture coordinates from one pixel to the next on an object, squared. pixelSquared is
  // allowedLodErrorSquared of a texture camera, uvDensitySquared the model's (UvDensity.h), scaleSquared the largest
  // scale of the model matrix, and textureScale the object's texture transform's.
  [[nodiscard]] inline float coordsPerPixelSquared(const float pixelSquared,
                                                   const float uvDensitySquared,
                                                   const float scaleSquared,
                                                   const glm::vec2 textureScale)
  {
    const float uvScale = std::min(std::abs(textureScale.x), std::abs(textureScale.y));

    return pixelSquared * uvDensitySquared * uvScale * uvScale / scaleSquared;
  }

  // How many levels of a texture, counted from the coarsest, the demand needs: up to the finest a sampler reads, the
  // finer one of the two it blends. levels is the number of the whole chain. 0 without demand.
  [[nodiscard]] inline uint32_t demandedMipLevels(const TextureDemand& demand,
                                                  const uint32_t width,
                                                  const uint32_t height,
                                                  const uint32_t levels)
  {
    if (demand.isNone())
    {
      return 0;
    }

    const auto side = static_cast<float>(std::min(width, height));
    const float texelsSquared = demand.coordsPerPixelSquared * side * side;

    // Level n is for 2^n texels a pixel
    const uint32_t finest = texelsSquared < 1.0f ? 0 : static_cast<uint32_t>(std::ilogb(std::min(
      texelsSquared, std::numeric_limits<float>::max()))) / 2;

    return levels - std::min(finest, levels - 1);
  }

  // The distance in texture coordinates from one pixel to the next, squared, below which demandedMipLevels is more than
  // known levels. 0 when none is.
  [[nodiscard]] inline float coordsForMoreLevels(const uint32_t known,
                                                 const uint32_t width,
                                                 const uint32_t height,
                                                 const uint32_t levels)
  {
    const auto side = static_cast<float>(std::min(width, height));

    return known < levels ? std::ldexp(1.0f, static_cast<int>(levels - known) * 2) / (side * side) : 0.0f;
  }

} // namespace vke

#endif //VKE_TEXTUREDEMAND_H
