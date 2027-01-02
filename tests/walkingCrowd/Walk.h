#ifndef VKE_WALKINGCROWD_WALK_H
#define VKE_WALKINGCROWD_WALK_H

#include "Character.h"
#include <source/components/assets/objects/RigPose.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <span>

// How far a figure gets in one cycle of two steps, so that the foot on the ground stays where it is
constexpr float s_strideLength = 1.3f;

// Turns a bone forward about its joint, as a raised thigh goes
inline void swing(const Character& character,
                  const std::span<vke::BoneTransform> local,
                  const size_t bone,
                  const float forward)
{
  const size_t index = character.bones[bone];
  local[index] = vke::turnFromRest(character.file.bones[index].rest,
                                   glm::angleAxis(-forward, glm::vec3(1.0f, 0.0f, 0.0f)));
}

inline void twist(const Character& character,
                  const std::span<vke::BoneTransform> local,
                  const size_t bone,
                  const float angle)
{
  const size_t index = character.bones[bone];
  local[index] = vke::turnFromRest(character.file.bones[index].rest,
                                   glm::angleAxis(angle, glm::vec3(0.0f, 1.0f, 0.0f)));
}

struct Step {
  // The ankle, ahead of the hips' joint
  float ahead = 0.0f;
  // And above where it is when the foot stands
  float lift = 0.0f;
};

// A leg stands for half a cycle, in which the body passes over the foot at an even speed, and then swings forward.
// cycle is how far it is through that, in cycles.
inline Step stepAt(const float cycle)
{
  constexpr float reach = s_strideLength / 4.0f;
  const float along = 2.0f * (cycle - std::floor(cycle));

  if (along < 1.0f)
  {
    return { .ahead = reach * (1.0f - 2.0f * along) };
  }

  const float angle = glm::pi<float>() * (along - 1.0f);

  return { .ahead = -reach * std::cos(angle), .lift = 0.12f * std::sin(angle) };
}

constexpr float s_thighLength = 0.42f;
// To the foot's own joint
constexpr float s_shinLength = 0.455f;
// From the hips' joint to the ankle of a leg that stands
constexpr float s_legLength = 0.87f;

// How far the hips' joint is above the ankle of a leg that stands
inline float hipHeight(const Step& standing)
{
  return std::sqrt(s_legLength * s_legLength - standing.ahead * standing.ahead);
}

// Bends a leg so that its ankle is where the step has it, with the foot level
inline void placeLeg(const Character& character,
                     const std::span<vke::BoneTransform> local,
                     const size_t side,
                     const Step& step,
                     const float height)
{
  constexpr float squares = s_thighLength * s_thighLength + s_shinLength * s_shinLength;
  const float below = height - step.lift;
  const float distance = std::min(std::hypot(step.ahead, below), s_legLength);
  const float knee = glm::pi<float>() -
                     std::acos((squares - distance * distance) / (2.0f * s_thighLength * s_shinLength));
  const float forward = std::atan2(step.ahead, below) +
                        std::asin(s_shinLength * std::sin(knee) / distance);

  swing(character, local, thigh + side, forward);
  swing(character, local, shin + side, -knee);
  swing(character, local, foot + side, knee - forward);
}

// The pose a part of the way through a cycle, in radians, in model space. local is scratch.
inline void walk(const Character& character,
                 const float phase,
                 const std::span<vke::BoneTransform> local,
                 const std::span<vke::BoneTransform> posed)
{
  std::ranges::transform(character.file.bones, local.begin(), &vke::RigBone::rest);

  // The left leg is the furthest ahead at a quarter of the phase, and stands from there
  const float cycle = phase / glm::two_pi<float>() - 0.25f;
  const Step left = stepAt(cycle);
  const Step right = stepAt(cycle + 0.5f);
  const float height = hipHeight(left.lift > 0.0f ? right : left);
  placeLeg(character, local, 0, left, height);
  placeLeg(character, local, s_rightSide, right, height);

  // The arms go against the legs, and the chest with them
  swing(character, local, upperArm, -0.4f * std::sin(phase));
  swing(character, local, forearm, 0.35f - 0.2f * std::sin(phase));
  swing(character, local, upperArm + s_rightSide, 0.4f * std::sin(phase));
  swing(character, local, forearm + s_rightSide, 0.35f + 0.2f * std::sin(phase));
  twist(character, local, chest, 0.2f * std::sin(phase));
  twist(character, local, head, -0.12f * std::sin(phase));

  // The hips' joints are a little below the hips' own
  constexpr float ankleHeight = 0.045f;
  local[character.bones[hips]].translation.y = ankleHeight + 0.03f + height;

  vke::resolveModelPose(character.file.bones, local, posed);
}

#endif //VKE_WALKINGCROWD_WALK_H
