#ifndef VKE_RIGGEDMODEL_SLEEVES_H
#define VKE_RIGGEDMODEL_SLEEVES_H

#include <source/components/assets/objects/ModelFile.h>
#include <source/components/assets/objects/RiggedModelFile.h>
#include <source/components/assets/objects/RigPose.h>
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

inline uint32_t sleeveBone(const vke::RiggedModelFile& file,
                           const std::string_view name)
{
  for (size_t i = 0; i < file.bones.size(); ++i)
  {
    if (file.bones[i].name == name) return static_cast<uint32_t>(i);
  }

  throw std::runtime_error("the rig has no such bone");
}

// A tube along x from the first joint's bone, as long as both bones. It bends from the first joint to the second around
// its middle, or follows the first alone where they are one.
inline void appendSleeve(vke::RigSkin& skin,
                         vke::ModelGeometry& geometry,
                         const glm::mat4& placement,
                         const std::array<uint16_t, 2> joints,
                         const float length)
{
  const auto first = static_cast<uint32_t>(geometry.vertices.size());
  const bool mirrored = glm::determinant(glm::mat3(placement)) < 0.0f;

  for (uint32_t ring = 0; ring <= s_sleeveRings; ++ring)
  {
    const float along = length * static_cast<float>(ring) / static_cast<float>(s_sleeveRings);
    const float second = joints[0] == joints[1] ? 0.0f : glm::smoothstep(0.35f, 0.65f, along / length);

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

      std::vector<vke::SkinInfluence> influences;
      if (second < 1.0f) influences.push_back({ .joint = joints[0], .weight = 1.0f - second });
      if (second > 0.0f) influences.push_back({ .joint = joints[1], .weight = second });
      skin.vertices.push_back(vke::packSkinVertex(influences));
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

// Gives the file tubes in the place of its arms, and keeps the body a rigid part
inline void wearSleeves(vke::RiggedModelFile& file)
{
  const auto rest = vke::resolveRestPose(file.bones);
  const std::array bones { sleeveBone(file, "upperArm"), sleeveBone(file, "forearm"), sleeveBone(file, "mirroredArm") };

  vke::RigSkin skin;
  vke::ModelGeometry geometry;

  for (const uint32_t bone : bones)
  {
    skin.joints.push_back({ .bone = bone, .inverseBind = glm::inverse(vke::toMatrix(rest[bone])), .bounds = {} });
  }

  appendSleeve(skin, geometry, vke::toMatrix(rest[bones[0]]), { 0, 1 }, 2.0f);
  appendSleeve(skin, geometry, vke::toMatrix(rest[bones[2]]), { 2, 2 }, 1.0f);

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
