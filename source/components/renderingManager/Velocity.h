#ifndef VKE_VELOCITY_H
#define VKE_VELOCITY_H

#include <glm/common.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <cmath>

namespace vke {

  // The velocity buffer's convention, mirrored from shaders/common/Velocity.glsl (headless test velocity reads both):
  // a pixel's velocity is its UV now minus its UV in the previous frame, both from unjittered view-projections, so it
  // points from where the surface was to where it is. UV is clip xy / w * 0.5 + 0.5, with the origin at the top left as
  // texture coordinates have it.

  // A clip position at or behind the camera plane has no UV; a pixel with such a current or previous position gets no
  // motion
  inline constexpr float s_velocityMinClipW = 1e-6f;

  // The most a velocity component can be, in UV units: a previous position just in front of the camera plane lands
  // arbitrarily far away, which the half float velocity image cannot hold
  inline constexpr float s_velocityMaxUv = 2.0f;

  [[nodiscard]] inline glm::vec2 clipToUv(const glm::vec4& clip)
  {
    return glm::vec2(clip.x, clip.y) / clip.w * 0.5f + 0.5f;
  }

  [[nodiscard]] inline glm::vec2 velocityFromClip(const glm::vec4& current,
                                                  const glm::vec4& previous)
  {
    if (!(previous.w > s_velocityMinClipW) || !(current.w > s_velocityMinClipW))
    {
      return glm::vec2(0.0f);
    }

    return glm::clamp(clipToUv(current) - clipToUv(previous), glm::vec2(-s_velocityMaxUv), glm::vec2(s_velocityMaxUv));
  }

  // The motion of a pixel at uv and depth that moves with the world (the camera's motion alone), for pixels the
  // velocity buffer holds no geometry for (cleared to 0, with depth 1): the pixel's world position, reprojected with
  // the previous view-projection.
  [[nodiscard]] inline glm::vec2 cameraVelocity(const glm::vec2& uv,
                                                const float depth,
                                                const glm::mat4& inverseViewProjection,
                                                const glm::mat4& previousViewProjection)
  {
    const glm::vec4 clip(uv * 2.0f - 1.0f, depth, 1.0f);
    const glm::vec4 world = inverseViewProjection * clip;

    if (!(std::fabs(world.w) > s_velocityMinClipW))
    {
      return glm::vec2(0.0f);
    }

    return velocityFromClip(clip, previousViewProjection * glm::vec4(glm::vec3(world) / world.w, 1.0f));
  }

  // post/VelocityDebug.frag's push constant block: the motion, in pixels, at which the debug view is fully bright
  struct VelocityDebugPush {
    float fullScalePixels = 4.0f;
  };

  static_assert(sizeof(VelocityDebugPush) == 4);

  // The previous frame's unjittered view-projection of one view. The first advance after construction or reset returns
  // the current matrix, so a new view, a new target after a resize and a camera cut show no motion.
  class MotionHistory {
  public:
    // Returns the previous matrix and keeps current for the next call
    [[nodiscard]] glm::mat4 advance(const glm::mat4& current)
    {
      const glm::mat4 previous = m_valid ? m_previous : current;

      m_previous = current;
      m_valid = true;

      return previous;
    }

    void reset()
    {
      m_valid = false;
    }

    [[nodiscard]] bool hasPrevious() const
    {
      return m_valid;
    }

  private:
    glm::mat4 m_previous { 1.0f };
    bool m_valid = false;
  };

} // namespace vke

#endif //VKE_VELOCITY_H
