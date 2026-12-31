#ifndef VKE_LIGHTHIERARCHY_H
#define VKE_LIGHTHIERARCHY_H

#include "LightTiles.h"
#include <glm/common.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace vke {

  // Bounding volume trees over the point and the spot lights that have a range, for finding the lights that reach any
  // world space point without testing every light. shaders/common/LightHierarchy.glsl mirrors the node and walks the
  // trees (headless test lightHierarchy).
  //
  // One buffer holds the point lights' nodes, then the spot lights', then as 32-bit words the indices of the point
  // lights without a range and of the spot lights without one. A tree has one light per leaf and its nodes are in depth
  // first order, so a walk needs no stack: from a node it holds its point in it goes to the next node, else to `next`,
  // the first node past that subtree. Node indices, `next` included, count from the buffer's first node, and a walk only
  // moves forward. Light indices are those of the spans build() is given.

  struct LightNode {
    glm::vec3 boundsMin; // A leaf's light position
    uint32_t next;
    glm::vec3 boundsMax; // A leaf's squared range in x
    int32_t light;       // -1 for an interior node
  };

  static_assert(sizeof(LightNode) == 32 && offsetof(LightNode, next) == 12 && offsetof(LightNode, boundsMax) == 16 &&
                offsetof(LightNode, light) == 28);

  inline constexpr uint32_t s_lightNodeWords = sizeof(LightNode) / sizeof(uint32_t);

  namespace light_hierarchy {

    // The bins along each axis that a split is chosen among
    inline constexpr int s_bins = 8;

    struct Bounds {
      glm::vec3 least { std::numeric_limits<float>::max() };
      glm::vec3 most { std::numeric_limits<float>::lowest() };

      void add(const glm::vec3& low,
               const glm::vec3& high)
      {
        least = glm::min(least, low);
        most = glm::max(most, high);
      }

      // Half the surface area, in double, which no finite bounds overflow
      [[nodiscard]] double area() const
      {
        const double x = static_cast<double>(most.x) - least.x;
        const double y = static_cast<double>(most.y) - least.y;
        const double z = static_cast<double>(most.z) - least.z;

        return x * y + y * z + z * x;
      }
    };

    struct Bin {
      Bounds bounds;
      uint32_t count = 0;
    };

    struct Item {
      Bounds bounds; // Of the light's sphere
      glm::vec3 position;
      float rangeSquared;
      uint32_t light;
    };

    // Items still to be made into a subtree
    struct Subtree {
      uint32_t first;
      uint32_t count;
    };

    // The bounds of a light's sphere, holding every point a leaf of it can hold (lightNodeHolds): a little wider than the
    // shader's slack, and than the distances whose squares underflow to 0. They stay finite, so they hold every finite
    // point even for a range whose square overflows.
    [[nodiscard]] inline Bounds sphereBounds(const glm::vec3& position,
                                             const float rangeSquared)
    {
      constexpr double limit = std::numeric_limits<float>::max();
      const double reach = std::sqrt(static_cast<double>(rangeSquared) * 1.0002) + 1e-18;
      Bounds bounds;

      // Rounding to float is monotonic, so a float point within reach of the position stays within the rounded bounds
      for (int axis = 0; axis < 3; ++axis)
      {
        bounds.least[axis] = static_cast<float>(std::max(position[axis] - reach, -limit));
        bounds.most[axis] = static_cast<float>(std::min(position[axis] + reach, limit));
      }

      return bounds;
    }

    // Which of the bins along an axis, over the positions from least to most, a position is in
    [[nodiscard]] inline int binOf(const float position,
                                   const float least,
                                   const float most)
    {
      const double share = (static_cast<double>(position) - least) / (static_cast<double>(most) - least);

      return std::min(static_cast<int>(share * s_bins), s_bins - 1);
    }

    // The best split of one axis's bins found so far: items in bins up to `last` against the rest
    struct Split {
      double cost = std::numeric_limits<double>::infinity();
      int axis = -1;
      int last = 0;
    };

    inline void findSplit(const std::array<Bin, s_bins>& bins,
                          const uint32_t count,
                          const int axis,
                          Split& best)
    {
      std::array<double, s_bins> above {};
      Bin sum;

      for (int bin = s_bins - 1; bin > 0; --bin)
      {
        sum.bounds.add(bins[bin].bounds.least, bins[bin].bounds.most);
        sum.count += bins[bin].count;
        above[bin] = sum.count > 0 ? sum.bounds.area() * sum.count : 0.0;
      }

      sum = {};

      for (int bin = 0; bin < s_bins - 1; ++bin)
      {
        sum.bounds.add(bins[bin].bounds.least, bins[bin].bounds.most);
        sum.count += bins[bin].count;

        if (sum.count == 0 || sum.count == count)
        {
          continue;
        }

        if (const double cost = sum.bounds.area() * sum.count + above[bin + 1]; cost < best.cost)
        {
          best = { cost, axis, bin };
        }
      }
    }

    // Halves items the bins cannot tell apart, which lie at one position
    [[nodiscard]] inline uint32_t halve(const std::span<Item> items)
    {
      const auto middle = static_cast<uint32_t>(items.size() / 2);
      std::nth_element(items.begin(), items.begin() + middle, items.end(),
                       [](const Item& a, const Item& b) { return a.light < b.light; });

      return middle;
    }

    // Orders two or more items into two subtrees and returns the first one's count: the split of the least summed area
    // times count among the bins of the three axes (a binned surface area heuristic)
    [[nodiscard]] inline uint32_t partitionItems(const std::span<Item> items)
    {
      Bounds positions;

      for (const Item& item : items)
      {
        positions.add(item.position, item.position);
      }

      Split best;

      for (int axis = 0; axis < 3; ++axis)
      {
        const float least = positions.least[axis];
        const float most = positions.most[axis];

        if (!(most > least))
        {
          continue;
        }

        std::array<Bin, s_bins> bins {};

        for (const Item& item : items)
        {
          Bin& bin = bins[binOf(item.position[axis], least, most)];
          bin.bounds.add(item.bounds.least, item.bounds.most);
          ++bin.count;
        }

        findSplit(bins, static_cast<uint32_t>(items.size()), axis, best);
      }

      if (best.axis < 0)
      {
        return halve(items);
      }

      const float least = positions.least[best.axis];
      const float most = positions.most[best.axis];
      const auto middle = std::partition(items.begin(), items.end(), [&](const Item& item) {
        return binOf(item.position[best.axis], least, most) <= best.last;
      });

      return static_cast<uint32_t>(middle - items.begin());
    }

  } // namespace light_hierarchy

  // The trees and lists of one frame. It keeps its scratch, so that building again with no more lights allocates nothing.
  class LightHierarchy {
  public:
    // Lights of a range of 0 have none and are listed; the rest go into their type's tree
    void build(const std::span<const LightSphere> points,
               const std::span<const LightSphere> spots)
    {
      m_nodes.clear();
      m_rangeless.clear();

      addTree(points);
      m_pointNodes = static_cast<uint32_t>(m_nodes.size());
      m_pointRangeless = static_cast<uint32_t>(m_rangeless.size());

      addTree(spots);
    }

    [[nodiscard]] std::span<const LightNode> getNodes() const
    {
      return m_nodes;
    }

    // The point lights' indices without a range, then the spot lights'
    [[nodiscard]] std::span<const uint32_t> getRangeless() const
    {
      return m_rangeless;
    }

    [[nodiscard]] uint32_t getPointNodeCount() const
    {
      return m_pointNodes;
    }

    [[nodiscard]] uint32_t getSpotNodeCount() const
    {
      return static_cast<uint32_t>(m_nodes.size()) - m_pointNodes;
    }

    [[nodiscard]] uint32_t getPointRangelessCount() const
    {
      return m_pointRangeless;
    }

    [[nodiscard]] uint32_t getSpotRangelessCount() const
    {
      return static_cast<uint32_t>(m_rangeless.size()) - m_pointRangeless;
    }

    // The buffer's size in nodes, the lists rounded up to whole ones
    [[nodiscard]] size_t getSlotCount() const
    {
      return m_nodes.size() + (m_rangeless.size() + s_lightNodeWords - 1) / s_lightNodeWords;
    }

    // Writes the buffer, getSlotCount() nodes of it, without reading from destination
    void write(LightNode* destination) const
    {
      if (!m_nodes.empty())
      {
        std::memcpy(destination, m_nodes.data(), m_nodes.size() * sizeof(LightNode));
      }

      if (!m_rangeless.empty())
      {
        std::memcpy(destination + m_nodes.size(), m_rangeless.data(), m_rangeless.size() * sizeof(uint32_t));
      }
    }

  private:
    std::vector<LightNode> m_nodes;
    std::vector<uint32_t> m_rangeless;
    std::vector<light_hierarchy::Item> m_items;
    std::vector<light_hierarchy::Subtree> m_stack;
    uint32_t m_pointNodes = 0;
    uint32_t m_pointRangeless = 0;

    void addTree(const std::span<const LightSphere> lights)
    {
      gather(lights);

      if (m_items.empty())
      {
        return;
      }

      // An explicit stack, since lights far apart at every scale make a deep tree. It never holds more than the items.
      m_stack.clear();
      m_stack.reserve(m_items.size());
      m_stack.push_back({ 0, static_cast<uint32_t>(m_items.size()) });

      while (!m_stack.empty())
      {
        const light_hierarchy::Subtree subtree = m_stack.back();
        m_stack.pop_back();
        addNode(subtree);
      }
    }

    void gather(const std::span<const LightSphere> lights)
    {
      m_items.clear();

      for (uint32_t light = 0; light < lights.size(); ++light)
      {
        const glm::vec3 position = lights[light].position;
        const float range = lights[light].range;

        if (range > 0.0f)
        {
          const float squared = range * range;
          m_items.push_back({ light_hierarchy::sphereBounds(position, squared), position, squared, light });
        }
        else
        {
          m_rangeless.push_back(light);
        }
      }
    }

    // Appends the subtree's root; its two subtrees follow, the first at once
    void addNode(const light_hierarchy::Subtree& subtree)
    {
      const std::span items = std::span(m_items).subspan(subtree.first, subtree.count);
      // A tree of n leaves has 2n - 1 nodes
      const auto next = static_cast<uint32_t>(m_nodes.size()) + 2 * subtree.count - 1;

      if (subtree.count == 1)
      {
        const light_hierarchy::Item& item = items.front();
        m_nodes.push_back({ item.position, next, { item.rangeSquared, 0.0f, 0.0f },
                            static_cast<int32_t>(item.light) });
        return;
      }

      light_hierarchy::Bounds bounds;

      for (const light_hierarchy::Item& item : items)
      {
        bounds.add(item.bounds.least, item.bounds.most);
      }

      m_nodes.push_back({ bounds.least, next, bounds.most, -1 });

      const uint32_t first = light_hierarchy::partitionItems(items);
      m_stack.push_back({ subtree.first + first, subtree.count - first });
      m_stack.push_back({ subtree.first, first });
    }
  };

} // namespace vke

#endif //VKE_LIGHTHIERARCHY_H
