#include "ParticleExclusion.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <glm/vector_relational.hpp>

#include <cmath>
#include <cstddef>
#include <stdexcept>

namespace vke {
  namespace {
    bool isFinite(const glm::dmat4& matrix)
    {
      for (int column = 0; column < 4; ++column)
      {
        for (int row = 0; row < 4; ++row)
        {
          if (!std::isfinite(matrix[column][row]))
          {
            return false;
          }
        }
      }

      return true;
    }

    void checkTransform(std::vector<std::string>& problems,
                        const std::string& field,
                        const glm::mat4& transform)
    {
      const glm::dmat4 matrix(transform);

      if (!isFinite(matrix))
      {
        problems.push_back(field + " must be finite");
      }
      else if (matrix[0][3] != 0.0 || matrix[1][3] != 0.0 || matrix[2][3] != 0.0 || matrix[3][3] != 1.0)
      {
        problems.push_back(field + " must be affine (last row 0, 0, 0, 1)");
      }
      else if (glm::determinant(matrix) == 0.0 || !isFinite(glm::inverse(matrix)))
      {
        problems.push_back(field + " must be invertible");
      }
    }
  }

  std::vector<std::string> findParticleExclusionProblems(const std::span<const ParticleExclusionVolume> volumes)
  {
    std::vector<std::string> problems;

    if (volumes.size() > MAX_PARTICLE_EXCLUSION_VOLUMES)
    {
      problems.push_back("volumes has " + std::to_string(volumes.size()) + " boxes, more than the maximum of " +
                         std::to_string(MAX_PARTICLE_EXCLUSION_VOLUMES));
    }

    for (size_t i = 0; i < volumes.size(); ++i)
    {
      const std::string field = "volumes[" + std::to_string(i) + "]";
      const glm::vec3 size = volumes[i].size;

      checkTransform(problems, field + ".transform", volumes[i].transform);

      for (int axis = 0; axis < 3; ++axis)
      {
        if (!std::isfinite(size[axis]) || !(size[axis] > 0.0f))
        {
          problems.push_back(field + ".size component " + std::to_string(axis) + " must be finite and greater than 0");
        }
      }
    }

    return problems;
  }

  void validateParticleExclusionVolumes(const std::span<const ParticleExclusionVolume> volumes)
  {
    const std::vector<std::string> problems = findParticleExclusionProblems(volumes);

    if (problems.empty())
    {
      return;
    }

    std::string message = "Invalid particle exclusion volumes: ";

    for (size_t i = 0; i < problems.size(); ++i)
    {
      message += i == 0 ? "" : "; ";
      message += problems[i];
    }

    throw std::invalid_argument(message);
  }

  glm::dmat4 particleExclusionFromWorld(const ParticleExclusionVolume& volume)
  {
    const glm::dmat4 unit = glm::scale(glm::dmat4(1.0), 1.0 / glm::dvec3(volume.size));

    return unit * glm::inverse(glm::dmat4(volume.transform));
  }

  bool particlePathEntersExclusion(const glm::mat4& boxFromParticle,
                                   const glm::vec3 from,
                                   const glm::vec3 to)
  {
    const glm::vec3 a(boxFromParticle * glm::vec4(from, 1.0f));
    const glm::vec3 b(boxFromParticle * glm::vec4(to, 1.0f));
    const glm::vec3 middle = (a + b) * 0.5f;
    const glm::vec3 halfStep = (b - a) * 0.5f;
    glm::vec3 extent = glm::abs(halfStep);

    // Separating axes: the box's faces, then its edges crossed with the segment. A NaN is no overlap.
    if (!glm::all(glm::lessThanEqual(glm::abs(middle), 0.5f + extent)))
    {
      return false;
    }

    extent += 1e-6f;

    const glm::vec3 separation = glm::abs(glm::cross(middle, halfStep));
    const glm::vec3 reach = 0.5f * glm::vec3(extent.y + extent.z, extent.x + extent.z, extent.x + extent.y);

    return glm::all(glm::lessThanEqual(separation, reach));
  }
}
