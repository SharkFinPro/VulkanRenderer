#include "RigShapes.h"
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>

namespace vke {

  namespace {

    [[noreturn]] void refuse(const char* call,
                             const char* why)
    {
      throw std::invalid_argument(std::string(call) + ": " + why);
    }

    [[nodiscard]] bool isFinite(const glm::vec3 v)
    {
      return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    [[nodiscard]] bool comesBefore(const ShapeReach& a,
                                   const ShapeReach& b)
    {
      return std::tie(a.joint, a.shape) < std::tie(b.joint, b.shape);
    }

    void requireRanges(const RigSkin& skin,
                       const char* call)
    {
      const std::vector<uint32_t>& first = skin.shapes.firstDeltas;

      if (first.empty() && skin.shapes.deltas.empty())
      {
        return;
      }

      if (first.size() != skin.vertices.size() + 1 || first.front() != 0 ||
          first.back() != skin.shapes.deltas.size() || !std::ranges::is_sorted(first))
      {
        refuse(call, "the shapes do not have a range of deltas for every vertex");
      }
    }

    void requireDeltas(const SkinShapes& shapes,
                       const char* call)
    {
      for (const ShapeDelta& delta : shapes.deltas)
      {
        if (delta.shape >= shapes.shapes.size())
        {
          refuse(call, "a delta's shape is out of range");
        }

        if (!isFinite(delta.position) || !isFinite(delta.normal))
        {
          refuse(call, "a shape's delta is not finite");
        }
      }
    }

    void requireReaches(const RigSkin& skin,
                        const char* call)
    {
      const SkinShapes& shapes = skin.shapes;

      for (const ShapeReach& reach : shapes.reaches)
      {
        if (reach.joint >= skin.joints.size() || reach.shape >= shapes.shapes.size())
        {
          refuse(call, "a shape's reach is of a joint or a shape the skin does not have");
        }

        if (!isFinite(reach.offsets.min) || !isFinite(reach.offsets.max))
        {
          refuse(call, "a shape's reach is not finite");
        }
      }

      // It would be culled where the shapes take it
      if (shapes.reaches.empty() && !shapes.deltas.empty())
      {
        refuse(call, "the shapes have deltas and no reaches");
      }

      if (!std::ranges::is_sorted(shapes.reaches, comesBefore))
      {
        refuse(call, "the shapes' reaches are not in order");
      }
    }

  } // namespace

  Vertex shapeVertex(const Vertex& vertex,
                     const size_t index,
                     const SkinShapes& shapes,
                     const std::span<const float> weights)
  {
    Vertex shaped = vertex;

    if (shapes.firstDeltas.empty())
    {
      return shaped;
    }

    for (uint32_t i = shapes.firstDeltas[index]; i < shapes.firstDeltas[index + 1]; ++i)
    {
      const ShapeDelta& delta = shapes.deltas[i];
      shaped.pos += delta.position * weights[delta.shape];
      shaped.normal += delta.normal * weights[delta.shape];
    }

    return shaped;
  }

  std::vector<ShapeReach> findShapeReaches(const RigSkin& skin)
  {
    std::vector<ShapeReach> reaches;
    // Where in reaches the one of a joint and a shape is
    std::unordered_map<uint64_t, size_t> places;

    const auto expand = [&](const uint32_t joint, const ShapeDelta& delta) {
      const auto [place, added] = places.try_emplace(uint64_t { joint } << 32 | delta.shape, reaches.size());

      if (added)
      {
        // The joint's other vertices may stay
        reaches.push_back({ .joint = joint, .shape = delta.shape, .offsets = {} });
        reaches.back().offsets.expand(glm::vec3(0.0f));
      }

      reaches[place->second].offsets.expand(glm::mat3(skin.joints[joint].inverseBind) * delta.position);
    };

    for (size_t vertex = 0; vertex + 1 < skin.shapes.firstDeltas.size(); ++vertex)
    {
      const SkinVertex& influences = skin.vertices[vertex];

      for (uint32_t i = skin.shapes.firstDeltas[vertex]; i < skin.shapes.firstDeltas[vertex + 1]; ++i)
      {
        for (size_t j = 0; j < s_skinInfluences; ++j)
        {
          if (influences.weights[j] > 0)
          {
            expand(influences.joints[j], skin.shapes.deltas[i]);
          }
        }
      }
    }

    std::ranges::sort(reaches, comesBefore);

    return reaches;
  }

  void requireShapes(const RigSkin& skin,
                     const char* call)
  {
    if (!std::ranges::all_of(skin.shapes.shapes, [](const SkinShape& shape) {
          return std::isfinite(shape.restWeight);
        }))
    {
      refuse(call, "a shape's rest weight is not finite");
    }

    requireRanges(skin, call);
    requireDeltas(skin.shapes, call);
    requireReaches(skin, call);
  }

  void requireShapeWeights(const std::span<const float> weights,
                           const size_t shapeCount,
                           const char* call)
  {
    if (weights.size() != shapeCount)
    {
      refuse(call, "not one weight for every shape");
    }

    if (!std::ranges::all_of(weights, [](const float weight) { return std::isfinite(weight); }))
    {
      refuse(call, "a shape's weight is not finite");
    }
  }

} // namespace vke
