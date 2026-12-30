#ifndef VKE_UVDENSITY_H
#define VKE_UVDENSITY_H

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vke {

  // How far the texture coordinates move over a mesh's surface, which says how finely its textures can show. Engine
  // independent: checked by the textureResidency headless test.

  // The part of a mesh's area whose triangles may be stretched more than leastUvDensitySquared says. Without it one
  // sliver whose corners were rounded, as real models have, would make every texture of the model count as magnified.
  inline constexpr double s_uvOutlierArea = 0.001;

  // The least distance in texture coordinates that one unit along a triangle covers, squared, whichever way it goes:
  // the smaller singular value of the map from its plane to the texture. An anisotropic sampler picks the mip level by
  // the shorter axis of a pixel's footprint, so it is this one that counts. 0 for a triangle that shows a point or a
  // line of the texture. edgeArea is the length of the cross product of the edges, squared, and not 0.
  [[nodiscard]] inline float uvDensitySquared(const glm::vec3 edge1,
                                              const glm::vec3 edge2,
                                              const glm::vec2 uvEdge1,
                                              const glm::vec2 uvEdge2,
                                              const float edgeArea)
  {
    const float uvArea = uvEdge1.x * uvEdge2.y - uvEdge1.y * uvEdge2.x;

    // Both singular values squared: their sum and their product
    const float sum = (glm::dot(uvEdge1, uvEdge1) * glm::dot(edge2, edge2) -
                       2.0f * glm::dot(uvEdge1, uvEdge2) * glm::dot(edge1, edge2) +
                       glm::dot(uvEdge2, uvEdge2) * glm::dot(edge1, edge1)) / edgeArea;
    const float product = uvArea * uvArea / edgeArea;
    const float larger = (sum + std::sqrt(std::max(sum * sum - 4.0f * product, 0.0f))) * 0.5f;

    return larger > 0.0f ? product / larger : 0.0f;
  }

  // The area of a mesh by the density of its triangles, in quarters of a power of two. The first holds 0 and what is next
  // to it.
  class UvDensityHistogram {
  public:
    void add(const float densitySquared,
             const double area)
    {
      m_areas[placeOf(densitySquared)] += area;
      m_total += area;
    }

    // The least density but for that of the most stretched part of the area, rounded down to the start of its quarter
    [[nodiscard]] float leastWithout(const double part) const
    {
      double below = 0.0;

      for (size_t i = 0; i < m_areas.size() && m_total > 0.0; ++i)
      {
        below += m_areas[i];

        if (below > m_total * part)
        {
          const float fraction = 0.5f + 0.5f * static_cast<float>(i % s_quarters) / static_cast<float>(s_quarters);

          return i == 0 ? 0.0f : std::ldexp(fraction, static_cast<int>(i / s_quarters) + s_smallestExponent);
        }
      }

      return 0.0f;
    }

  private:
    static constexpr int s_smallestExponent = -96;
    static constexpr int s_largestExponent = 96;
    static constexpr int s_quarters = 4;

    std::array<double, static_cast<size_t>(s_largestExponent - s_smallestExponent + 1) * s_quarters> m_areas {};
    double m_total = 0.0;

    [[nodiscard]] static size_t placeOf(const float density)
    {
      int exponent = 0;
      const float fraction = std::frexp(density, &exponent);

      if (!std::isfinite(density) || !(density > 0.0f) || exponent <= s_smallestExponent)
      {
        return 0;
      }

      const auto quarter = static_cast<int>((fraction - 0.5f) * 2.0f * static_cast<float>(s_quarters));

      return static_cast<size_t>((std::min(exponent, s_largestExponent) - s_smallestExponent) * s_quarters + quarter);
    }
  };

  // A lower bound of uvDensitySquared over the triangles, rounded down by less than a sixth of a mip level, but for the
  // most stretched s_uvOutlierArea of the area. 0 for a mesh without texture coordinates or area. Vertex has a pos and
  // a texCoord.
  template <typename Vertex>
  [[nodiscard]] float leastUvDensitySquared(const std::span<const Vertex> vertices,
                                            const std::span<const uint32_t> indices)
  {
    UvDensityHistogram histogram;

    for (size_t i = 0; i + 2 < indices.size(); i += 3)
    {
      const Vertex& a = vertices[indices[i]];
      const Vertex& b = vertices[indices[i + 1]];
      const Vertex& c = vertices[indices[i + 2]];
      const glm::vec3 edge1 = b.pos - a.pos;
      const glm::vec3 edge2 = c.pos - a.pos;
      const glm::vec3 cross = glm::cross(edge1, edge2);
      const float edgeArea = glm::dot(cross, cross);

      // Not drawn, and not finite would be neither
      if (!(edgeArea > 0.0f) || !std::isfinite(edgeArea))
      {
        continue;
      }

      histogram.add(uvDensitySquared(edge1, edge2, b.texCoord - a.texCoord, c.texCoord - a.texCoord, edgeArea),
                    std::sqrt(edgeArea));
    }

    return histogram.leastWithout(s_uvOutlierArea);
  }

} // namespace vke

#endif //VKE_UVDENSITY_H
