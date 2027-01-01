#ifndef VKE_LIGHTINGSPACE_H
#define VKE_LIGHTINGSPACE_H

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vke {

  // The values the scene is lit and blended in: those the display takes, or linear light, which sRGB colors are decoded
  // to on the way in and encoded from by the final pass
  enum class LightingSpace : uint8_t { display, linear };

  // IEC 61966-2-1, mirrored by shaders/common/SrgbTransfer.glsl
  [[nodiscard]] inline float linearFromSrgb(const float value)
  {
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
  }

  [[nodiscard]] inline float srgbFromLinear(const float value)
  {
    return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
  }

  // A color above 1 is a display color times a brightness, the largest component, so it keeps its hue and grows linearly
  [[nodiscard]] inline glm::vec3 linearFromSrgb(const glm::vec3& color)
  {
    const float brightness = std::max({ 1.0f, color.x, color.y, color.z });
    const glm::vec3 unit = color / brightness;

    return brightness * glm::vec3(linearFromSrgb(unit.x), linearFromSrgb(unit.y), linearFromSrgb(unit.z));
  }

  // An sRGB color, as an application gives them, as the scene holds it
  [[nodiscard]] inline glm::vec3 sceneColor(const glm::vec3& color,
                                            const LightingSpace space)
  {
    return space == LightingSpace::linear ? linearFromSrgb(color) : color;
  }

  // Alpha is linear and stays
  [[nodiscard]] inline glm::vec4 sceneColor(const glm::vec4& color,
                                            const LightingSpace space)
  {
    return { sceneColor(glm::vec3(color.x, color.y, color.z), space), color.w };
  }

  // Display values with light past white, such as a sky's: each channel keeps what it has above 1, so it clips where it
  // does in the display space. Mirrored by shaders/common/SceneColor.glsl.
  [[nodiscard]] inline glm::vec3 sceneColorPastWhite(const glm::vec3& color,
                                                     const LightingSpace space)
  {
    const glm::vec3 shown(std::min(color.x, 1.0f), std::min(color.y, 1.0f), std::min(color.z, 1.0f));

    return sceneColor(shown, space) + (color - shown);
  }

} // namespace vke

#endif //VKE_LIGHTINGSPACE_H
