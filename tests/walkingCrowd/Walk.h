#ifndef VKE_WALKINGCROWD_WALK_H
#define VKE_WALKINGCROWD_WALK_H

#include "Character.h"
#include <source/components/assets/objects/RigPose.h>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <span>

// How far a figure gets in one cycle of two steps, so that the foot on the ground stays where it is
constexpr float s_strideLength = 1.5f;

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

// Swings a leg and returns how far its ankle is below the hips' joint. The leg goes back while it carries the body and
// bends its knee on the way forward.
inline float swingLeg(const Character& character,
                      const std::span<vke::BoneTransform> local,
                      const size_t side,
                      const float phase)
{
  const float forward = 0.06f + 0.42f * std::sin(phase);
  const float lift = std::max(std::cos(phase), 0.0f);
  const float knee = 0.1f + 0.85f * lift * lift;

  swing(character, local, thigh + side, forward);
  swing(character, local, shin + side, -knee);
  // Mostly level
  swing(character, local, foot + side, -0.75f * (forward - knee));

  return 0.03f + 0.42f * std::cos(forward) + 0.41f * std::cos(forward - knee);
}

// The pose a part of the way through a cycle, in radians, in model space. local is scratch.
inline void walk(const Character& character,
                 const float phase,
                 const std::span<vke::BoneTransform> local,
                 const std::span<vke::BoneTransform> posed)
{
  std::ranges::transform(character.file.bones, local.begin(), &vke::RigBone::rest);

  const float left = swingLeg(character, local, 0, phase);
  const float right = swingLeg(character, local, s_rightSide, phase + glm::pi<float>());

  // The arms go against the legs, and the chest with them
  swing(character, local, upperArm, -0.4f * std::sin(phase));
  swing(character, local, forearm, 0.35f - 0.2f * std::sin(phase));
  swing(character, local, upperArm + s_rightSide, 0.4f * std::sin(phase));
  swing(character, local, forearm + s_rightSide, 0.35f + 0.2f * std::sin(phase));
  twist(character, local, hips, -0.08f * std::sin(phase));
  twist(character, local, chest, 0.2f * std::sin(phase));
  twist(character, local, head, -0.12f * std::sin(phase));

  // The longer leg stands on the ground
  constexpr float ankleHeight = 0.09f;
  local[character.bones[hips]].translation.y = ankleHeight + std::max(left, right);

  vke::resolveModelPose(character.file.bones, local, posed);
}

#endif //VKE_WALKINGCROWD_WALK_H
