#ifndef VKE_RIGGEDMODEL_SLEEVES_H
#define VKE_RIGGEDMODEL_SLEEVES_H

#include <source/components/assets/objects/ModelFile.h>
#include <source/components/assets/objects/RiggedModelFile.h>
#include <source/components/assets/objects/RigPose.h>
#include <source/components/assets/objects/RigShapes.h>
#include <source/components/assets/objects/RigSkin.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <glm/common.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

// The swinging rig's arms as skinned tubes, for --skin

// Around and along a tube
constexpr uint32_t s_sleeveSides = 24;
constexpr uint32_t s_sleeveRings = 48;

// RigSkin::smoothingReach for tubes of this size
constexpr float s_sleeveSmoothing = 0.15f;

inline uint32_t sleeveBone(const vke::RiggedModelFile& file,
                           const std::string_view name)
{
  for (size_t i = 0; i < file.bones.size(); ++i)
  {
    if (file.bones[i].name == name) return static_cast<uint32_t>(i);
  }

  throw std::runtime_error("the rig has no such bone");
}

// With so much of the second joint, and the rest of the first
inline vke::SkinVertex blendSleeve(const std::array<uint16_t, 2> joints,
                                   const float second)
{
  std::vector<vke::SkinInfluence> influences;
  if (second < 1.0f) influences.push_back({ .joint = joints[0], .weight = 1.0f - second });
  if (second > 0.0f) influences.push_back({ .joint = joints[1], .weight = second });

  return vke::packSkinVertex(influences);
}

// A tube along x from the first joint's bone, as long as both bones. It bends from the first joint to the second around
// its middle, from one ring to the next if hard, or follows the first alone where they are one.
inline void appendSleeve(vke::RigSkin& skin,
                         vke::ModelGeometry& geometry,
                         const glm::mat4& placement,
                         const std::array<uint16_t, 2> joints,
                         const float length,
                         const bool hard)
{
  const auto first = static_cast<uint32_t>(geometry.vertices.size());
  const bool mirrored = glm::determinant(glm::mat3(placement)) < 0.0f;

  for (uint32_t ring = 0; ring <= s_sleeveRings; ++ring)
  {
    const float along = length * static_cast<float>(ring) / static_cast<float>(s_sleeveRings);
    const float second = joints[0] == joints[1] ? 0.0f : hard ? (along > 0.5f * length ? 1.0f : 0.0f)
                         : glm::smoothstep(0.35f, 0.65f, along / length);

    for (uint32_t side = 0; side <= s_sleeveSides; ++side)
    {
      const float around = glm::two_pi<float>() * static_cast<float>(side) / static_cast<float>(s_sleeveSides);
      const glm::vec3 normal(0.0f, std::cos(around), std::sin(around));
      const glm::vec3 position = glm::vec3(along, 0.0f, 0.0f) + 0.16f * normal;

      geometry.vertices.push_back({
        .pos = glm::vec3(placement * glm::vec4(position, 1.0f)),
        .normal = glm::normalize(glm::mat3(placement) * normal),
        .texCoord = { along, static_cast<float>(side) / static_cast<float>(s_sleeveSides) }
      });

      skin.vertices.push_back(blendSleeve(joints, second));
    }
  }

  for (uint32_t ring = 0; ring < s_sleeveRings; ++ring)
  {
    for (uint32_t side = 0; side < s_sleeveSides; ++side)
    {
      const uint32_t a = first + ring * (s_sleeveSides + 1) + side;
      const uint32_t b = a + s_sleeveSides + 1;

      // Counterclockwise from outside
      const std::array<uint32_t, 6> quad { a, a + 1, b, a + 1, b + 1, b };

      for (size_t i = 0; i < quad.size(); ++i)
      {
        geometry.indices.push_back(quad[mirrored ? quad.size() - 1 - i : i]);
      }
    }
  }
}

// How far a shape key takes a tube's surface outward, from one place along it to another, and how fast that grows
struct Swelling {
  float from;
  float to;
  float height;

  [[nodiscard]] glm::vec2 at(const float along) const
  {
    const float turn = glm::two_pi<float>() * glm::clamp((along - from) / (to - from), 0.0f, 1.0f);

    return { 0.5f * height * (1.0f - std::cos(turn)),
             0.5f * height * std::sin(turn) * glm::two_pi<float>() / (to - from) };
  }
};

// Shape keys for the first tube, whose vertices are the skin's first ones: a muscle of the upper arm on one side and a
// ring around the forearm
inline void addSwellings(vke::RigSkin& skin,
                         const vke::ModelGeometry& geometry,
                         const glm::mat4& placement)
{
  constexpr std::array swellings { Swelling { 0.2f, 0.9f, 0.2f }, Swelling { 1.2f, 1.7f, 0.15f } };
  constexpr uint32_t tubeVertices = (s_sleeveRings + 1) * (s_sleeveSides + 1);

  skin.shapes.shapes = { { .name = "muscle" }, { .name = "ring" } };

  for (uint32_t i = 0; i < geometry.vertices.size(); ++i)
  {
    skin.shapes.firstDeltas.push_back(static_cast<uint32_t>(skin.shapes.deltas.size()));

    for (uint32_t shape = 0; shape < swellings.size() && i < tubeVertices; ++shape)
    {
      const glm::vec3 outward = glm::inverse(glm::mat3(placement)) * geometry.vertices[i].normal;
      const float side = shape == 0 ? glm::max(glm::normalize(outward).y, 0.0f) : 1.0f;
      const glm::vec2 swell = swellings[shape].at(geometry.vertices[i].texCoord.x) * side;

      if (swell.x > 0.0f)
      {
        skin.shapes.deltas.push_back({
          .position = glm::mat3(placement) * (glm::normalize(outward) * swell.x),
          .shape = shape,
          .normal = glm::normalize(glm::mat3(placement)[0]) * -swell.y
        });
      }
    }
  }

  skin.shapes.firstDeltas.push_back(static_cast<uint32_t>(skin.shapes.deltas.size()));
  skin.shapes.reaches = vke::findShapeReaches(skin);
}

// Gives the file tubes in the place of its arms, and keeps the body a rigid part
inline void wearSleeves(vke::RiggedModelFile& file,
                        const bool hard)
{
  const auto rest = vke::resolveRestPose(file.bones);
  const std::array bones { sleeveBone(file, "upperArm"), sleeveBone(file, "forearm"), sleeveBone(file, "mirroredArm") };

  vke::RigSkin skin;
  vke::ModelGeometry geometry;

  for (const uint32_t bone : bones)
  {
    skin.joints.push_back({ .bone = bone, .inverseBind = glm::inverse(vke::toMatrix(rest[bone])), .bounds = {} });
  }

  appendSleeve(skin, geometry, vke::toMatrix(rest[bones[0]]), { 0, 1 }, 2.0f, hard);
  appendSleeve(skin, geometry, vke::toMatrix(rest[bones[2]]), { 2, 2 }, 1.0f, hard);
  addSwellings(skin, geometry, vke::toMatrix(rest[bones[0]]));

  for (size_t i = 0; i < geometry.vertices.size(); ++i)
  {
    for (size_t j = 0; j < vke::s_skinInfluences; ++j)
    {
      if (skin.vertices[i].weights[j] == 0) continue;

      vke::SkinJoint& joint = skin.joints[skin.vertices[i].joints[j]];
      joint.bounds.expand(glm::vec3(joint.inverseBind * glm::vec4(geometry.vertices[i].pos, 1.0f)));
    }
  }

  const vke::ModelMeasures measures = vke::measureModelGeometry(geometry);
  skin.bounds = measures.bounds;
  skin.uvDensitySquared = measures.uvDensitySquared;
  skin.geometry = std::make_shared<const vke::ModelGeometry>(std::move(geometry));

  std::erase_if(file.parts, [&bones](const vke::RigPart& part) {
    return part.bone == bones[0] || part.bone == bones[1] || part.bone == bones[2];
  });
  file.skin = std::move(skin);
}

#endif //VKE_RIGGEDMODEL_SLEEVES_H
