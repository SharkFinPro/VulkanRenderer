#ifndef VKE_TEXTURESCROLL_H
#define VKE_TEXTURESCROLL_H

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <cmath>
#include <stdexcept>
#include <string>

namespace vke {

  // The texture repeats the scrolled offset wraps by. Two rather than one, so that neither a repeating nor a mirrored
  // repeating sampler can tell that it wrapped.
  inline constexpr double s_textureScrollWrap = 2.0;

  // Throws std::invalid_argument, naming function, unless both components are finite
  inline void requireFiniteTextureValue(const glm::vec2 value,
                                        const char* function)
  {
    if (!std::isfinite(value.x) || !std::isfinite(value.y))
    {
      throw std::invalid_argument(std::string(function) + ": both components must be finite");
    }
  }

  // How far an object's texture has scrolled, accumulated so that changing the speed never moves the texture, and kept
  // small in double precision so it stays exact after hours. Engine-independent: checked by the textureScroll test.
  struct TextureScroll {
    glm::dvec2 offset { 0.0 };
    double time = 0.0;
    bool running = false;

    // Adds speed (texture repeats per second) over the time since the previous call. Calls with the same time add
    // nothing, so any number of submissions in a frame advance once, and a gap counts in full at the speed of the call
    // that ends it, as if the texture had kept moving. A zero speed holds the offset and forgets the time.
    void advance(const glm::vec2 speed,
                 const double now)
    {
      if (speed.x == 0.0f && speed.y == 0.0f)
      {
        running = false;

        return;
      }

      if (running)
      {
        const glm::dvec2 moved = offset + glm::dvec2(speed) * (now - time);

        // fmod keeps the sign, so a slow backwards scroll stays near zero rather than jumping to the far end
        offset = { std::fmod(moved.x, s_textureScrollWrap), std::fmod(moved.y, s_textureScrollWrap) };
      }

      time = now;
      running = true;
    }
  };

  // The transform the shaders apply (shaders/common/TextureTransform.glsl): the scale in xy, the whole offset in zw
  [[nodiscard]] inline glm::vec4 packTextureTransform(const glm::vec2 scale,
                                                      const glm::vec2 offset,
                                                      const glm::dvec2 scrolled)
  {
    return { scale, glm::vec2(glm::dvec2(offset) + scrolled) };
  }

} // namespace vke

#endif //VKE_TEXTURESCROLL_H
