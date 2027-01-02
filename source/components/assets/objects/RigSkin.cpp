#include "RigSkin.h"
#include "RigMatrix.h"
#include "RigPose.h"
#include <glm/common.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace vke {

  namespace {

    using Strongest = std::array<SkinInfluence, s_skinInfluences>;

    // The strongest first, the earlier of equal ones. Returns how many there are.
    [[nodiscard]] size_t findStrongest(const std::span<const SkinInfluence> influences,
                                       Strongest& strongest)
    {
      size_t count = 0;

      for (const SkinInfluence& influence : influences)
      {
        size_t at = count;

        while (at > 0 && strongest[at - 1].weight < influence.weight)
        {
          --at;
        }

        if (at == strongest.size())
        {
          continue;
        }

        count = std::min(count + 1, strongest.size());
        std::shift_right(strongest.begin() + static_cast<std::ptrdiff_t>(at),
                         strongest.begin() + static_cast<std::ptrdiff_t>(count), 1);
        strongest[at] = influence;
      }

      return count;
    }

    void requireBones(const std::span<const SkinJoint> joints,
                      const std::span<const BoneTransform> modelSpace,
                      const char* call)
    {
      for (const SkinJoint& joint : joints)
      {
        if (joint.bone >= modelSpace.size())
        {
          throw std::invalid_argument(std::string(call) + ": no transform for a joint's bone");
        }
      }
    }

  } // namespace

  SkinVertex packSkinVertex(const std::span<const SkinInfluence> influences)
  {
    Strongest strongest {};
    const size_t count = findStrongest(influences, strongest);
    SkinVertex packed;

    if (count == 0)
    {
      packed.weights[0] = s_skinWeightOne;
      return packed;
    }

    double total = 0.0;

    for (const SkinInfluence& influence : strongest)
    {
      total += influence.weight;
    }

    // The others are rounded down and the strongest takes what is left, so that none comes out above it
    int32_t left = s_skinWeightOne;

    for (size_t i = 1; i < count; ++i)
    {
      const auto weight = static_cast<uint16_t>(strongest[i].weight / total * s_skinWeightOne);
      packed.joints[i] = weight > 0 ? static_cast<uint16_t>(strongest[i].joint) : uint16_t { 0 };
      packed.weights[i] = weight;
      left -= weight;
    }

    packed.joints[0] = static_cast<uint16_t>(strongest[0].joint);
    packed.weights[0] = static_cast<uint16_t>(left);

    return packed;
  }

  void resolveSkinMatrices(const std::span<const SkinJoint> joints,
                           const std::span<const BoneTransform> modelSpace,
                           const std::span<glm::mat4> matrices)
  {
    if (matrices.size() != joints.size())
    {
      throw std::invalid_argument("resolveSkinMatrices: not one matrix for every joint");
    }

    requireBones(joints, modelSpace, "resolveSkinMatrices");

    for (size_t i = 0; i < joints.size(); ++i)
    {
      matrices[i] = toMatrix(modelSpace[joints[i].bone]) * joints[i].inverseBind;
    }
  }

  Vertex skinVertex(const Vertex& vertex,
                    const SkinVertex& skin,
                    const std::span<const glm::mat4> matrices)
  {
    glm::mat4 blended(0.0f);

    for (size_t i = 0; i < s_skinInfluences; ++i)
    {
      blended += matrices[skin.joints[i]] * (static_cast<float>(skin.weights[i]) / static_cast<float>(s_skinWeightOne));
    }

    Vertex posed = vertex;
    posed.pos = glm::vec3(blended * glm::vec4(vertex.pos, 1.0f));
    posed.normal = transformNormal(normalTransform(glm::dmat3(glm::mat3(blended))), vertex.normal);

    return posed;
  }

  AABB skinnedBounds(const std::span<const SkinJoint> joints,
                     const std::span<const BoneTransform> modelSpace,
                     const std::span<const ShapeReach> reaches,
                     const std::span<const float> shapeWeights)
  {
    requireBones(joints, modelSpace, "skinnedBounds");

    AABB bounds;
    auto reach = reaches.begin();

    for (size_t i = 0; i < joints.size(); ++i)
    {
      AABB shaped = joints[i].bounds;

      for (; reach != reaches.end() && reach->joint == i; ++reach)
      {
        // A weight below 0 takes the vertices the other way
        const glm::vec3 a = reach->offsets.min * shapeWeights[reach->shape];
        const glm::vec3 b = reach->offsets.max * shapeWeights[reach->shape];
        shaped.min += glm::min(a, b);
        shaped.max += glm::max(a, b);
      }

      const AABB posed = transformAABB(shaped, toMatrix(modelSpace[joints[i].bone]));
      bounds.min = glm::min(bounds.min, posed.min);
      bounds.max = glm::max(bounds.max, posed.max);
    }

    return bounds;
  }

} // namespace vke
