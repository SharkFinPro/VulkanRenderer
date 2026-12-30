#ifndef VKE_LODSELECTION_H
#define VKE_LODSELECTION_H

#include "Bounds.h"
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

// Which level of detail an object is drawn at: the coarsest one whose error covers at most so many pixels in every view
// that draws it. Everything is squared, so an object costs no square root. Checked by the lodSelection headless test.

namespace vke {

  // An object goes to a coarser level only once its error is this much smaller than it has to be, and back at once when
  // it is not, so that one resting at the boundary does not switch back and forth
  inline constexpr float s_lodHysteresis = 1.2f;

  // A view as the selection sees it
  struct LodCamera {
    glm::vec3 position { 0.0f };
    // The largest error in world units, squared, at distance 1; at any distance where the projection is orthographic
    float allowedErrorSquared = 0.0f;
    bool perspective = true;
  };

  // How many pixels of a view one world unit covers at distance 1, or at any distance for an orthographic projection
  [[nodiscard]] inline float pixelsPerUnit(const glm::mat4& projection,
                                           const float viewportHeight)
  {
    return std::abs(projection[1][1]) * viewportHeight * 0.5f;
  }

  // pixelError is the largest error in pixels
  [[nodiscard]] inline LodCamera makeLodCamera(const glm::vec3 position,
                                               const glm::mat4& projection,
                                               const float viewportHeight,
                                               const float pixelError)
  {
    const float allowed = pixelError / pixelsPerUnit(projection, viewportHeight);

    return { .position = position, .allowedErrorSquared = allowed * allowed, .perspective = projection[2][3] != 0.0f };
  }

  // The largest squared error the view allows an object with these world bounds, by their point nearest the camera: 0
  // with the camera inside them
  [[nodiscard]] inline float allowedLodErrorSquared(const LodCamera& camera,
                                                    const AABB& bounds)
  {
    if (!camera.perspective)
    {
      return camera.allowedErrorSquared;
    }

    const glm::vec3 offset = glm::clamp(camera.position, bounds.min, bounds.max) - camera.position;

    return glm::dot(offset, offset) * camera.allowedErrorSquared;
  }

  // The largest squared error a frame's views allow an object with these world bounds: the smallest any that counts does,
  // or the largest float when none counts. Those that draw the object do, draws(i) for cameras[i]. For one that casts
  // shadows all do: the shadow maps hold it whatever views draw it, and its shadow can fall where any of them looks. Not
  // finite as soon as one view's is not.
  template <typename Draws>
  [[nodiscard]] float allowedLodErrorSquared(const std::span<const LodCamera> cameras,
                                             const AABB& bounds,
                                             const bool castsShadows,
                                             const Draws& draws)
  {
    float smallest = std::numeric_limits<float>::max();

    for (size_t i = 0; i < cameras.size(); ++i)
    {
      if (!castsShadows && !draws(i))
      {
        continue;
      }

      const float allowed = allowedLodErrorSquared(cameras[i], bounds);

      if (!std::isfinite(allowed))
      {
        return allowed;
      }

      smallest = std::min(smallest, allowed);
    }

    return smallest;
  }

  // The square of the most the matrix stretches along one of the object's axes, which scales its errors
  [[nodiscard]] inline float largestScaleSquared(const glm::mat4& model)
  {
    const glm::vec3 x(model[0]);
    const glm::vec3 y(model[1]);
    const glm::vec3 z(model[2]);

    return std::max({ glm::dot(x, x), glm::dot(y, y), glm::dot(z, z) });
  }

  // How many of the errors (squared, never decreasing) are below the allowed one, which is the coarsest level allowed;
  // level 0, the model itself, has no entry. Anything that is not finite allows none.
  [[nodiscard]] inline uint32_t coarsestLod(const std::span<const float> errorsSquared,
                                            const float allowedSquared)
  {
    if (!std::isfinite(allowedSquared))
    {
      return 0;
    }

    uint32_t level = 0;

    while (level < errorsSquared.size() && errorsSquared[level] < allowedSquared)
    {
      ++level;
    }

    return level;
  }

  // The level an object keeps between frames, on the object itself so that no map keyed by object can dangle. In each
  // frame the renderer calls allow or requireWhole for every submission of the object, then select, whose level the whole
  // frame uses: every pass, view and shadow map draws the same triangles.
  struct LodState {
    uint64_t frame = 0;
    float allowedSquared = 0.0f;
    // Whether the frame needs the model itself, which the finest level to draw does not override
    bool whole = false;
    uint8_t level = 0;
    // Whether level, until select replaces it, is the one the frame before drew
    bool hasLevel = false;
    bool selected = false;

    // allowed is a squared error in world units; the smallest of a frame counts, and one that is not finite requires the
    // model itself. Frames are counted from 1.
    void allow(const float allowed,
               const uint64_t currentFrame)
    {
      beginFrame(currentFrame);

      if (std::isfinite(allowed))
      {
        allowedSquared = std::min(allowedSquared, allowed);
      }
      else
      {
        whole = true;
      }
    }

    // In place of allow, for a draw that no coarser level can stand in for
    void requireWhole(const uint64_t currentFrame)
    {
      beginFrame(currentFrame);

      whole = true;
    }

    // The level for this frame. scaleSquared is largestScaleSquared of the model matrix. finest is the finest level
    // to draw, for a model that has it; it applies to an allowed error of 0 too, but not where the model itself is
    // required or the scale is no usable number.
    uint32_t select(const std::span<const float> errorsSquared,
                    const float scaleSquared,
                    const uint32_t finest)
    {
      if (selected)
      {
        return level;
      }

      selected = true;

      const float allowedLocal = allowedSquared / scaleSquared;

      if (whole || !std::isfinite(allowedLocal))
      {
        level = 0;

        return level;
      }

      const uint32_t coarsest = coarsestLod(errorsSquared, allowedLocal);
      uint32_t chosen = coarsest;

      if (hasLevel)
      {
        const uint32_t settled = coarsestLod(errorsSquared, allowedLocal / (s_lodHysteresis * s_lodHysteresis));
        chosen = std::clamp<uint32_t>(level, settled, coarsest);
      }

      const auto levelCount = static_cast<uint32_t>(errorsSquared.size());

      level = static_cast<uint8_t>(std::max(chosen, std::min(finest, levelCount)));

      return level;
    }

  private:
    void beginFrame(const uint64_t currentFrame)
    {
      if (frame == currentFrame)
      {
        return;
      }

      hasLevel = selected && frame + 1 == currentFrame;
      selected = false;
      whole = false;
      frame = currentFrame;
      allowedSquared = std::numeric_limits<float>::max();
    }
  };

} // namespace vke

#endif //VKE_LODSELECTION_H
