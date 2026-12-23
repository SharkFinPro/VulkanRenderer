#ifndef VKE_LIGHTVALUES_H
#define VKE_LIGHTVALUES_H

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace vke {

  // A spot light's cone angle in degrees, from its axis to its edge; both ends are allowed. Its shadow projection's
  // field of view is twice this, so it has to stay above 0 and below 90.
  inline constexpr float s_minSpotConeAngle = 0.1f;
  inline constexpr float s_maxSpotConeAngle = 89.9f;

  // The shortest text that reads back as the value, for messages
  [[nodiscard]] inline std::string lightValueText(const float value)
  {
    std::array<char, 32> text{};
    const auto result = std::to_chars(text.data(), text.data() + text.size(), value);

    return { text.data(), result.ptr };
  }

  inline void requireFinite(const float value,
                            const char* function,
                            const char* argument)
  {
    if (!std::isfinite(value))
    {
      throw std::invalid_argument(std::string(function) + ": " + argument + " must be finite");
    }
  }

  inline void requireFinite(const glm::vec3& value,
                            const char* function,
                            const char* argument)
  {
    requireFinite(value.x, function, argument);
    requireFinite(value.y, function, argument);
    requireFinite(value.z, function, argument);
  }

  inline void requireSpotConeAngle(const float degrees,
                                   const char* function)
  {
    // Written so that NaN fails too
    if (!(degrees >= s_minSpotConeAngle && degrees <= s_maxSpotConeAngle))
    {
      throw std::invalid_argument(std::string(function) + ": the cone angle must be from " +
                                  lightValueText(s_minSpotConeAngle) + " to " + lightValueText(s_maxSpotConeAngle) +
                                  " degrees, got " + lightValueText(degrees));
    }
  }

  // The unit vector along a light's direction, which must be finite and not zero
  [[nodiscard]] inline glm::vec3 normalizedLightDirection(const glm::vec3& direction,
                                                          const char* function)
  {
    requireFinite(direction, function, "the direction");

    // In double no finite float direction underflows or overflows
    const glm::dvec3 wide(direction);
    const double lengthSquared = glm::dot(wide, wide);

    if (!(lengthSquared > 0.0))
    {
      throw std::invalid_argument(std::string(function) + ": the direction must not have zero length");
    }

    // Unit already, to the precision float can hold: kept bit for bit, so writing back what was read never drifts
    if (std::abs(lengthSquared - 1.0) <= 8.0 * std::numeric_limits<float>::epsilon())
    {
      return direction;
    }

    return glm::vec3(wide / std::sqrt(lengthSquared));
  }

} // namespace vke

#endif //VKE_LIGHTVALUES_H
