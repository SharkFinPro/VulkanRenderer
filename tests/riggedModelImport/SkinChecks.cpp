// The checks of the skinning math: a strip of vertices over a chain of bones in a pose, against blends worked out one by
// one, the packing of weights and the bounds
#include "RigChecks.h"
#include "source/components/assets/objects/RigPose.h"
#include "source/components/assets/objects/RigSkin.h"
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  // A vertex a bone, each bone one unit along x from the one before
  struct Strip {
    std::vector<vke::SkinJoint> joints;
    std::vector<vke::Vertex> vertices;
    std::vector<std::vector<vke::SkinInfluence>> influences;
    std::vector<vke::SkinVertex> skin;
    // In model space, each bone turned and moved by its index
    std::vector<vke::BoneTransform> pose;
  };

  // Each vertex follows its own bone and the ones after it, the first ones the strongest
  Strip makeStrip(const uint32_t bones,
                  const uint32_t influences)
  {
    Strip strip;

    for (uint32_t i = 0; i < bones; ++i)
    {
      const auto at = static_cast<float>(i);
      const glm::vec3 axis = glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f));

      strip.joints.push_back({ .bone = i,
                               .inverseBind = glm::translate(glm::mat4(1.0f), { -at, 0.0f, 0.0f }),
                               .bounds = {} });
      strip.pose.push_back({ .rotation = glm::angleAxis(0.3f + 0.4f * at, axis),
                             .translation = { at, 0.5f * at, -0.2f },
                             .scale = 1.0f + 0.1f * at });
      strip.vertices.push_back({ .pos = { at, i % 2 == 0 ? 0.0f : 1.0f, 0.25f },
                                 .normal = { 0.0f, 0.0f, 1.0f },
                                 .texCoord = { at, 0.0f } });

      std::vector<vke::SkinInfluence> ofVertex;

      for (uint32_t j = 0; j < influences; ++j)
      {
        ofVertex.push_back({ .joint = (i + j) % bones, .weight = static_cast<float>(influences - j) });
      }

      strip.skin.push_back(vke::packSkinVertex(ofVertex));
      strip.influences.push_back(ofVertex);
    }

    for (size_t i = 0; i < strip.vertices.size(); ++i)
    {
      for (const vke::SkinInfluence& influence : strip.influences[i])
      {
        vke::SkinJoint& joint = strip.joints[influence.joint];
        joint.bounds.expand(glm::vec3(joint.inverseBind * glm::vec4(strip.vertices[i].pos, 1.0f)));
      }
    }

    return strip;
  }

  std::vector<vke::Vertex> poseStrip(const Strip& strip)
  {
    std::vector<glm::mat4> matrices(strip.joints.size());
    vke::resolveSkinMatrices(strip.joints, strip.pose, matrices);
    std::vector<vke::Vertex> posed;

    for (size_t i = 0; i < strip.vertices.size(); ++i)
    {
      posed.push_back(vke::skinVertex(strip.vertices[i], strip.skin[i], matrices));
    }

    return posed;
  }

  // Where a bone alone would put a vertex
  glm::vec3 placeByBone(const Strip& strip,
                        const uint32_t bone,
                        const glm::vec3 position)
  {
    const vke::BoneTransform& transform = strip.pose[bone];
    const glm::vec3 inBone = position - glm::vec3(static_cast<float>(bone), 0.0f, 0.0f);

    return transform.rotation * (inBone * transform.scale) + transform.translation;
  }

  struct Blend {
    glm::vec3 position { 0.0f };
    // How far off rounding may put it: three weights by up to a step of 1 / 65535 each, which the strongest makes up
    // for, times how far apart the bones would put the vertex, and floats' own rounding at that distance
    float error = 0.0f;
  };

  Blend blendVertex(const Strip& strip,
                    const size_t vertex)
  {
    const glm::vec3 position = strip.vertices[vertex].pos;
    const auto& influences = strip.influences[vertex];
    const glm::vec3 first = placeByBone(strip, influences.front().joint, position);
    Blend blend;
    float total = 0.0f;
    float spread = 0.0f;
    float size = glm::length(first);

    for (const auto& [joint, weight] : influences)
    {
      const glm::vec3 placed = placeByBone(strip, joint, position);
      blend.position += placed * weight;
      total += weight;
      spread = std::max(spread, glm::length(placed - first));
      size = std::max(size, glm::length(placed));
    }

    blend.position /= total;
    blend.error = spread * 3.0f / 65535.0f + (size + 1.0f) * 1e-5f;

    return blend;
  }

  void checkPosedVertices(const uint32_t bones,
                          const uint32_t influences)
  {
    const std::string name = std::to_string(bones) + " bones, " + std::to_string(influences) + " a vertex: ";
    const Strip strip = makeStrip(bones, influences);
    const std::vector<vke::Vertex> posed = poseStrip(strip);
    bool blended = true;
    bool unit = true;
    float farthest = 0.0f;
    vke::AABB exact;

    for (size_t i = 0; i < posed.size(); ++i)
    {
      const Blend expected = blendVertex(strip, i);
      blended = blended && glm::length(posed[i].pos - expected.position) <= expected.error;
      unit = unit && std::abs(glm::length(posed[i].normal) - 1.0f) < 1e-5f;
      farthest = std::max(farthest, glm::length(posed[i].pos - strip.vertices[i].pos));
      exact.expand(posed[i].pos);
    }

    check(blended, name + "each vertex is the mean of where its bones put it");
    check(unit, name + "unit normals");
    check(farthest > 0.5f, name + "the pose moves them");
    check(posed.back().texCoord == strip.vertices.back().texCoord, name + "the texture coordinates stay");

    const vke::AABB bounds = vke::skinnedBounds(strip.joints, strip.pose);
    const float slack = glm::length(exact.max - exact.min) * 1e-5f;

    check(glm::all(glm::lessThanEqual(bounds.min, exact.min + slack)) &&
          glm::all(glm::greaterThanEqual(bounds.max, exact.max - slack)), name + "the bounds hold every vertex");

    // A joint of a single vertex has a box without size, so nothing is added there
    check(influences > 1 || (glm::length(bounds.min - exact.min) < slack && glm::length(bounds.max - exact.max) < slack),
          name + "the bounds are no larger");
  }

  using Influences = std::vector<vke::SkinInfluence>;

  uint32_t total(const vke::SkinVertex& skin)
  {
    return std::accumulate(skin.weights.begin(), skin.weights.end(), 0u);
  }

  void checkPacking()
  {
    const vke::SkinVertex none = vke::packSkinVertex({});
    check(none.joints[0] == 0 && none.weights[0] == 65535 && total(none) == 65535, "packing: none follows joint 0");

    const vke::SkinVertex six = vke::packSkinVertex(Influences {
      { 7, 0.05f }, { 300, 0.3f }, { 2, 0.1f }, { 9, 0.3f }, { 4, 0.2f }, { 5, 0.05f }
    });
    check(six.joints == std::array<uint16_t, 4> { 300, 9, 4, 2 }, "packing: the strongest, the earlier of equal ones");
    check(total(six) == 65535 && std::ranges::is_sorted(six.weights, std::greater {}), "packing: adds up to one");
    check(std::abs(six.weights[2] / 65535.0 - 0.2 / 0.9) < 1e-4, "packing: scaled by what is kept");

    const vke::SkinVertex large = vke::packSkinVertex(Influences { { 1, 3e38f }, { 2, 3e38f }, { 3, 3e38f } });
    check(total(large) == 65535 && std::abs(large.weights[1] - 21845) <= 1, "packing: a sum past a float's range");

    const vke::SkinVertex faint = vke::packSkinVertex(Influences { { 6, 1.0f }, { 8, 1e-9f } });
    check(faint.weights[0] == 65535 && faint.weights[1] == 0 && faint.joints[1] == 0, "packing: too faint to count");
  }

  void checkEqualWeights()
  {
    for (uint32_t count = 2; count <= 4; ++count)
    {
      Influences equal;

      for (uint32_t i = 0; i < count; ++i)
      {
        equal.push_back({ .joint = i + 1, .weight = 1.0f });
      }

      const vke::SkinVertex even = vke::packSkinVertex(equal);
      check(total(even) == 65535 && std::ranges::is_sorted(even.weights, std::greater {}) && even.joints[0] == 1 &&
            even.weights[count - 1] > 0, "packing: " + std::to_string(count) + " equal ones, the first the strongest");
    }
  }

  // A transform that stretches one axis tilts a slope's normal the other way
  void checkStretchedNormal()
  {
    const float half = std::sqrt(0.5f);
    const vke::Vertex vertex { .pos = { 1.0f, 1.0f, 0.0f }, .normal = { half, half, 0.0f }, .texCoord = {} };
    const glm::vec3 tilted = glm::normalize(glm::vec3(0.5f, 1.0f, 0.0f));

    for (const float mirror : { 1.0f, -1.0f })
    {
      const std::array matrices { glm::scale(glm::mat4(1.0f), { 2.0f, 1.0f, mirror }) };
      const vke::Vertex posed = vke::skinVertex(vertex, vke::packSkinVertex({}), matrices);

      check(isNear(posed.pos, { 2.0f, 1.0f, 0.0f }), "stretched: the position");
      check(isNear(posed.normal, tilted), "stretched: the normal stays square to the surface, mirrored or not");
    }
  }

  void checkMatrixArguments()
  {
    const std::vector<vke::SkinJoint> joints { { .bone = 1, .inverseBind = glm::mat4(1.0f), .bounds = {} } };
    std::vector<glm::mat4> matrices(1);
    std::vector<glm::mat4> two(2);
    const std::vector<vke::BoneTransform> pose(2);

    vke::resolveSkinMatrices(joints, pose, matrices);
    check(matrices[0] == glm::mat4(1.0f), "skin matrices: resting bones move nothing");
    check(throwsError<std::invalid_argument>([&] { vke::resolveSkinMatrices(joints, pose, two); }, "every joint"),
          "skin matrices: another number of them is refused");
    check(throwsError<std::invalid_argument>([&] {
      vke::resolveSkinMatrices(joints, std::span(pose).first(1), matrices);
    }, "joint's bone"), "skin matrices: a bone without a transform is refused");
    check(throwsError<std::invalid_argument>([&] { (void)vke::skinnedBounds(joints, std::span(pose).first(1)); },
                                             "skinnedBounds: no transform"),
          "skinned bounds: a bone without a transform is refused");
  }

} // namespace

namespace rigTest {

  void checkSkins()
  {
    checkPosedVertices(12, 1);
    checkPosedVertices(12, 2);
    checkPosedVertices(12, 4);
    checkPosedVertices(200, 4);
    checkPacking();
    checkEqualWeights();
    checkStretchedNormal();
    checkMatrixArguments();
  }

} // namespace rigTest
