#ifndef VKE_WALKINGCROWD_CHARACTER_H
#define VKE_WALKINGCROWD_CHARACTER_H

#include <source/components/assets/objects/ModelFile.h>
#include <source/components/assets/objects/RiggedModelFile.h>
#include <source/components/assets/objects/RigSkin.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// A figure about 1.8 units tall that faces +z, made here: bones without a turn at rest, and one skin of tubes around
// them

// The bones a walk turns. The left ones are at +x, and each right one is s_rightSide after its left one.
enum BodyBone : size_t {
  hips,
  spine,
  chest,
  neck,
  head,
  upperArm,
  forearm,
  hand,
  thigh,
  shin,
  foot,
  toes
};

constexpr size_t s_rightSide = toes - upperArm + 1;
constexpr size_t s_bodyBones = toes + 1 + s_rightSide;

struct Character {
  vke::RiggedModelFile file;
  // Where each BodyBone is among the file's bones
  std::array<size_t, s_bodyBones> bones {};
};

struct BodySegment {
  const char* name;
  // None for the first
  size_t parent;
  glm::vec3 start;
  glm::vec3 end;
};

inline std::array<BodySegment, s_bodyBones> bodySegments()
{
  std::array<BodySegment, s_bodyBones> segments {{
    { "hips", hips, { 0.0f, 0.95f, 0.0f }, { 0.0f, 1.08f, 0.0f } },
    { "spine", hips, { 0.0f, 1.08f, 0.0f }, { 0.0f, 1.25f, 0.0f } },
    { "chest", spine, { 0.0f, 1.25f, 0.0f }, { 0.0f, 1.48f, 0.0f } },
    { "neck", chest, { 0.0f, 1.48f, 0.0f }, { 0.0f, 1.58f, 0.0f } },
    { "head", neck, { 0.0f, 1.58f, 0.0f }, { 0.0f, 1.80f, 0.0f } },
    { "upperArm", chest, { 0.22f, 1.43f, 0.0f }, { 0.22f, 1.14f, 0.0f } },
    { "forearm", upperArm, { 0.22f, 1.14f, 0.0f }, { 0.22f, 0.88f, 0.0f } },
    { "hand", forearm, { 0.22f, 0.88f, 0.0f }, { 0.22f, 0.70f, 0.0f } },
    { "thigh", hips, { 0.10f, 0.92f, 0.0f }, { 0.10f, 0.50f, 0.0f } },
    { "shin", thigh, { 0.10f, 0.50f, 0.0f }, { 0.10f, 0.09f, 0.0f } },
    { "foot", shin, { 0.10f, 0.045f, 0.0f }, { 0.10f, 0.045f, 0.13f } },
    { "toes", foot, { 0.10f, 0.045f, 0.13f }, { 0.10f, 0.045f, 0.20f } }
  }};

  for (size_t left = upperArm; left <= toes; ++left)
  {
    BodySegment right = segments[left];
    right.start.x = -right.start.x;
    right.end.x = -right.end.x;
    right.parent += right.parent >= upperArm ? s_rightSide : 0;
    segments[left + s_rightSide] = right;
  }

  return segments;
}

// Without a turn at rest, a bone's space is model space moved
inline void appendJoints(Character& character,
                         const std::span<const glm::vec3> starts)
{
  character.file.skin.emplace();

  for (size_t i = 0; i < starts.size(); ++i)
  {
    character.file.skin->joints.push_back({ .bone = static_cast<uint32_t>(i),
                                            .inverseBind = glm::translate(glm::mat4(1.0f), -starts[i]) });
  }
}

// Gives the file as many bones as asked for: each segment is a chain of pieces, of which only the first turns
inline void appendBones(Character& character,
                        const std::span<const BodySegment> segments,
                        const size_t boneCount)
{
  if (boneCount < s_bodyBones || boneCount > vke::maxRigBones)
  {
    throw std::invalid_argument("a figure has " + std::to_string(s_bodyBones) + " to " +
                                std::to_string(vke::maxRigBones) + " bones");
  }

  std::vector<size_t> last(segments.size());
  std::vector<glm::vec3> starts;

  for (size_t i = 0; i < segments.size(); ++i)
  {
    const BodySegment& segment = segments[i];
    const size_t pieces = boneCount / segments.size() + (i < boneCount % segments.size() ? 1 : 0);
    character.bones[i] = character.file.bones.size();

    for (size_t piece = 0; piece < pieces; ++piece)
    {
      const glm::vec3 start = glm::mix(segment.start, segment.end,
                                       static_cast<float>(piece) / static_cast<float>(pieces));
      const bool root = starts.empty();
      const size_t parent = piece == 0 ? last[segment.parent] : starts.size() - 1;

      character.file.bones.push_back({
        .name = std::string(segment.name) + (i > toes ? "Right" : "") + std::to_string(piece),
        .parent = root ? -1 : static_cast<int32_t>(parent),
        .rest = { .translation = root ? start : start - starts[parent] }
      });
      starts.push_back(start);
    }

    last[i] = starts.size() - 1;
  }

  appendJoints(character, starts);
}

// How thick a tube is somewhere along it, across x and across the other way
struct Girth {
  float at;
  float x;
  float other;
};

struct Tube {
  glm::vec3 start;
  glm::vec3 end;
  // The BodyBones it goes along
  std::vector<size_t> segments;
  // Along the tube in units of length
  std::vector<Girth> girths;
  uint32_t rings;
};

inline std::vector<Tube> bodyTubes()
{
  std::vector<Tube> tubes {
    { { 0.0f, 0.84f, 0.0f }, { 0.0f, 1.82f, 0.0f }, { hips, spine, chest, neck, head },
      { { 0.0f, 0.14f, 0.10f }, { 0.12f, 0.17f, 0.115f }, { 0.27f, 0.135f, 0.095f }, { 0.42f, 0.16f, 0.11f },
        { 0.56f, 0.175f, 0.105f }, { 0.65f, 0.10f, 0.075f }, { 0.70f, 0.055f, 0.055f }, { 0.76f, 0.065f, 0.075f },
        { 0.85f, 0.08f, 0.098f }, { 0.98f, 0.065f, 0.08f } }, 72 },
    { { 0.22f, 1.48f, 0.0f }, { 0.22f, 0.70f, 0.0f }, { upperArm, forearm, hand },
      { { 0.0f, 0.055f, 0.06f }, { 0.15f, 0.05f, 0.055f }, { 0.34f, 0.04f, 0.042f }, { 0.42f, 0.042f, 0.046f },
        { 0.60f, 0.026f, 0.03f }, { 0.68f, 0.022f, 0.045f }, { 0.78f, 0.015f, 0.03f } }, 64 },
    { { 0.10f, 0.98f, 0.0f }, { 0.10f, 0.05f, 0.0f }, { thigh, shin },
      { { 0.0f, 0.085f, 0.10f }, { 0.15f, 0.085f, 0.095f }, { 0.46f, 0.055f, 0.06f }, { 0.60f, 0.055f, 0.065f },
        { 0.84f, 0.035f, 0.04f }, { 0.93f, 0.038f, 0.045f } }, 72 },
    { { 0.10f, 0.045f, -0.07f }, { 0.10f, 0.045f, 0.20f }, { foot, toes },
      { { 0.0f, 0.036f, 0.045f }, { 0.10f, 0.042f, 0.045f }, { 0.20f, 0.05f, 0.036f }, { 0.27f, 0.045f, 0.03f } }, 24 }
  };

  for (size_t left = 1; left < 4; ++left)
  {
    Tube right = tubes[left];
    right.start.x = -right.start.x;
    right.end.x = -right.end.x;

    for (size_t& segment : right.segments)
    {
      segment += s_rightSide;
    }

    tubes.push_back(std::move(right));
  }

  return tubes;
}

inline Girth girthAt(const Tube& tube,
                     const float length,
                     const float at)
{
  const auto& girths = tube.girths;
  size_t next = 1;

  while (next + 1 < girths.size() && girths[next].at < at)
  {
    ++next;
  }

  const float between = glm::smoothstep(girths[next - 1].at, girths[next].at, at);
  // Both ends are round
  const float fromEnd = glm::clamp(1.0f - std::min(at, length - at) / 0.05f, 0.0f, 1.0f);
  const float round = std::max(std::sqrt(1.0f - fromEnd * fromEnd), 0.02f);

  return { at, round * glm::mix(girths[next - 1].x, girths[next].x, between),
           round * glm::mix(girths[next - 1].other, girths[next].other, between) };
}

// Bends from one bone to the next around where they meet
inline vke::SkinVertex influencesAt(const std::span<const size_t> bones,
                                    const std::span<const float> starts,
                                    const float length,
                                    const float at)
{
  size_t own = 0;

  while (own + 1 < starts.size() && starts[own + 1] <= at)
  {
    ++own;
  }

  const bool isLast = own + 1 == starts.size();
  const float end = isLast ? length : starts[own + 1];
  const float reach = std::min(0.05f, 0.5f * (end - starts[own]));
  const float before = own == 0 ? 0.0f : 1.0f - glm::smoothstep(starts[own] - reach, starts[own] + reach, at);
  const float after = isLast ? 0.0f : glm::smoothstep(end - reach, end + reach, at);

  std::vector<vke::SkinInfluence> influences;

  const auto add = [&influences, bones](const size_t index, const float weight) {
    if (weight > 0.0f)
    {
      influences.push_back({ .joint = static_cast<uint32_t>(bones[index]), .weight = weight });
    }
  };

  add(own, 1.0f - before - after);
  if (own > 0) add(own - 1, before);
  if (!isLast) add(own + 1, after);

  return vke::packSkinVertex(influences);
}

// The bones a tube goes along, and where on it each starts
struct TubeBones {
  std::vector<size_t> bones;
  std::vector<float> starts;
};

// All pieces of its segments, which follow each other among the bones
inline TubeBones tubeBones(const Character& character,
                           const Tube& tube,
                           const glm::vec3 along)
{
  TubeBones chain;

  for (const size_t segment : tube.segments)
  {
    const size_t next = segment + 1 < s_bodyBones ? character.bones[segment + 1] : character.file.bones.size();

    for (size_t bone = character.bones[segment]; bone < next; ++bone)
    {
      const glm::vec3 start = -glm::vec3(character.file.skin->joints[bone].inverseBind[3]);
      chain.bones.push_back(bone);
      chain.starts.push_back(glm::dot(start - tube.start, along));
    }
  }

  return chain;
}

inline void appendTubeTriangles(vke::ModelGeometry& geometry,
                                const uint32_t first,
                                const uint32_t rings,
                                const uint32_t sides)
{
  for (uint32_t ring = 0; ring < rings; ++ring)
  {
    for (uint32_t side = 0; side < sides; ++side)
    {
      const uint32_t a = first + ring * (sides + 1) + side;
      const uint32_t b = a + sides + 1;

      // Counterclockwise from outside
      geometry.indices.insert(geometry.indices.end(), { a, a + 1, b, a + 1, b + 1, b });
    }
  }
}

inline void appendTube(Character& character,
                       vke::ModelGeometry& geometry,
                       const Tube& tube)
{
  constexpr uint32_t sides = 24;

  const float length = glm::distance(tube.start, tube.end);
  const glm::vec3 along = (tube.end - tube.start) / length;
  const glm::vec3 across(1.0f, 0.0f, 0.0f);
  const glm::vec3 other = glm::cross(along, across);
  const auto [bones, starts] = tubeBones(character, tube, along);

  const auto pointAt = [&](const float at, const float around) {
    const Girth girth = girthAt(tube, length, at);
    return tube.start + at * along + girth.x * std::cos(around) * across + girth.other * std::sin(around) * other;
  };

  const auto first = static_cast<uint32_t>(geometry.vertices.size());

  for (uint32_t ring = 0; ring <= tube.rings; ++ring)
  {
    const float at = length * static_cast<float>(ring) / static_cast<float>(tube.rings);
    const vke::SkinVertex skin = influencesAt(bones, starts, length, at);

    for (uint32_t side = 0; side <= sides; ++side)
    {
      const float around = glm::two_pi<float>() * static_cast<float>(side) / static_cast<float>(sides);
      constexpr float step = 0.002f;
      const glm::vec3 turned = pointAt(at, around + step) - pointAt(at, around - step);
      const glm::vec3 moved = pointAt(std::min(at + step, length), around) - pointAt(std::max(at - step, 0.0f), around);

      geometry.vertices.push_back({
        .pos = pointAt(at, around),
        .normal = glm::normalize(glm::cross(turned, moved)),
        .texCoord = { static_cast<float>(side) / static_cast<float>(sides), at }
      });
      character.file.skin->vertices.push_back(skin);
    }
  }

  appendTubeTriangles(geometry, first, tube.rings, sides);
}

inline Character createCharacter(const size_t boneCount)
{
  Character character;
  const auto segments = bodySegments();
  appendBones(character, segments, boneCount);

  vke::ModelGeometry geometry;

  for (const Tube& tube : bodyTubes())
  {
    appendTube(character, geometry, tube);
  }

  vke::RigSkin& skin = *character.file.skin;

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

  return character;
}

#endif //VKE_WALKINGCROWD_CHARACTER_H
