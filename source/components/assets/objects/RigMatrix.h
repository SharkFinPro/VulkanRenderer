#ifndef VKE_RIGMATRIX_H
#define VKE_RIGMATRIX_H

#include <assimp/matrix4x4.h>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <cmath>

// The matrices of nodes and joints, for reading rigged models and for skinning

namespace vke {

  // Assimp's matrices are row-major, glm's column-major
  [[nodiscard]] inline glm::mat4 toGlm(const aiMatrix4x4& m)
  {
    return {
      m.a1, m.b1, m.c1, m.d1,
      m.a2, m.b2, m.c2, m.d2,
      m.a3, m.b3, m.c3, m.d3,
      m.a4, m.b4, m.c4, m.d4
    };
  }

  [[nodiscard]] inline bool isFiniteMatrix(const glm::mat4& matrix)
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

  struct NormalTransform {
    // Takes normals along, which are to be normalized after
    glm::dmat3 matrix;
    // Whether the transform turns triangles inside out
    bool mirrored = false;
  };

  // The cofactors are the inverse transpose times the determinant, and exist for a singular matrix too
  [[nodiscard]] inline NormalTransform normalTransform(const glm::dmat3& m)
  {
    const glm::dmat3 cofactors(glm::cross(m[1], m[2]), glm::cross(m[2], m[0]), glm::cross(m[0], m[1]));
    const double sign = glm::dot(m[0], cofactors[0]) < 0.0 ? -1.0 : 1.0;

    return { .matrix = cofactors * sign, .mirrored = sign < 0.0 };
  }

  // Up where the transform leaves nothing of the normal
  [[nodiscard]] inline glm::vec3 transformNormal(const NormalTransform& transform,
                                                 const glm::vec3 normal)
  {
    const glm::dvec3 turned = transform.matrix * glm::dvec3(normal);
    const double length = glm::length(turned);

    return length > 0.0 ? glm::vec3(turned / length) : glm::vec3(0.0f, 1.0f, 0.0f);
  }

} // namespace vke

#endif //VKE_RIGMATRIX_H
