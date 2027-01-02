#include "RigSmoothing.h"
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace vke {

  float measureSmoothingStep(const std::span<const Vertex> vertices,
                             const std::span<const uint32_t> indices)
  {
    if (indices.size() % 3 != 0)
    {
      throw std::invalid_argument("measureSmoothingStep: the indices are not of whole triangles");
    }

    if (std::ranges::any_of(indices, [&vertices](const uint32_t index) { return index >= vertices.size(); }))
    {
      throw std::invalid_argument("measureSmoothingStep: an index is of no vertex");
    }

    double sum = 0.0;
    size_t count = 0;

    // An edge between two triangles counts twice, as it does in the means of the smoothing itself
    for (size_t first = 0; first < indices.size(); first += 3)
    {
      const std::array<glm::dvec3, 3> corners {
        glm::dvec3(vertices[indices[first]].pos),
        glm::dvec3(vertices[indices[first + 1]].pos),
        glm::dvec3(vertices[indices[first + 2]].pos)
      };

      for (size_t i = 0; i < corners.size(); ++i)
      {
        const glm::dvec3 edge = corners[(i + 1) % corners.size()] - corners[i];
        const double squared = glm::dot(edge, edge);

        if (squared > 0.0 && std::isfinite(squared))
        {
          sum += squared;
          ++count;
        }
      }
    }

    return count > 0 ? static_cast<float>(std::sqrt(sum / static_cast<double>(count))) : 0.0f;
  }

  uint32_t countSmoothingPasses(const float step,
                                const float reach)
  {
    if (!std::isfinite(step) || step < 0.0f || !std::isfinite(reach) || reach < 0.0f)
    {
      throw std::invalid_argument("countSmoothingPasses: the step and the reach have to be finite and not negative");
    }

    if (step == 0.0f || step > reach)
    {
      return 0;
    }

    const double steps = double { reach } / step;
    const double pairs = std::min(std::round(steps * steps / 2.0), s_maxSmoothingPasses / 2.0);

    return 2 * static_cast<uint32_t>(pairs);
  }

} // namespace vke
