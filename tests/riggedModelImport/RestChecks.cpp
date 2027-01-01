// The checks of turning bones from their rest and of measuring how far a pose has them from it, over the arm file,
// whose bones are turned at rest
#include "RigChecks.h"
#include "source/components/assets/objects/RigPose.h"
#include <glm/trigonometric.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  const glm::vec3 s_x(1.0f, 0.0f, 0.0f);
  const glm::vec3 s_z(0.0f, 0.0f, 1.0f);

  glm::quat turn(const float degrees,
                 const glm::vec3 axis)
  {
    return glm::angleAxis(glm::radians(degrees), axis);
  }

  glm::quat scaled(const glm::quat rotation,
                   const float by)
  {
    return glm::quat(rotation.w * by, rotation.x * by, rotation.y * by, rotation.z * by);
  }

  bool isAlike(const vke::BoneTransform& a,
               const vke::BoneTransform& b)
  {
    return std::abs(glm::dot(a.rotation, b.rotation)) > 1.0f - 1e-5f && isNear(a.translation, b.translation) &&
           std::abs(a.scale - b.scale) < 1e-5f;
  }

  bool isAngle(const float angle,
               const float degrees)
  {
    return std::abs(angle - glm::radians(degrees)) < 1e-5f;
  }

  void checkNoTurn(const std::vector<vke::RigBone>& bones)
  {
    for (const vke::RigBone& bone : bones)
    {
      const vke::BoneTransform still = vke::turnFromRest(bone.rest, s_identity);

      check(isAlike(still, bone.rest), bone.name + ": no turn leaves the rest");
      check(vke::angleFromRest(bone.rest, still) < 1e-6f, bone.name + ": no turn measures 0");
      check(vke::angleFromRest(bone.rest, bone.rest) < 1e-6f, bone.name + ": the rest measures 0");

      // What a pose that replaces the rest does to a bone that is turned at rest
      check(vke::angleFromRest(bone.rest, {}) > glm::radians(40.0f), bone.name + ": the file turns the bone at rest");
    }
  }

  // The forearm's rest is 45 degrees about x under an upper arm of 90 about z and scale 2
  void checkOwnAxes(const std::vector<vke::RigBone>& bones)
  {
    std::array<vke::BoneTransform, 2> pose { bones[0].rest, vke::turnFromRest(bones[1].rest, turn(90.0f, s_z)) };
    vke::resolveModelPose(bones, pose, pose);

    const std::vector<vke::BoneTransform> rest = vke::resolveRestPose(bones);

    check(isNear(pose[1].translation, rest[1].translation), "own axes: the joint stays");
    check(std::abs(pose[1].scale - rest[1].scale) < 1e-5f, "own axes: the scale stays");
    check(isNear(pose[1].rotation * s_z, rest[1].rotation * s_z), "own axes: the axis is the bone's at rest");
    check(isNear(pose[1].rotation * s_x, rest[1].rotation * glm::vec3(0.0f, 1.0f, 0.0f)),
          "own axes: x goes to where y was");
  }

  void checkAngles(const vke::BoneTransform& rest)
  {
    const auto measure = [&rest](const glm::quat rotation) {
      return vke::angleFromRest(rest, vke::turnFromRest(rest, rotation));
    };

    for (const float degrees : { 0.01f, 30.0f, 90.0f, 179.0f })
    {
      const std::string name = "angle " + std::to_string(degrees);

      check(isAngle(measure(turn(degrees, s_z)), degrees), name);
      check(isAngle(measure(turn(-degrees, s_z)), degrees), name + " the other way");
      check(isAngle(measure(-turn(degrees, s_z)), degrees), name + " negated");
      check(isAngle(measure(scaled(turn(degrees, s_z), 3.0f)), degrees), name + " of a turn that is not unit");
    }

    check(isAngle(measure(turn(270.0f, s_x)), 90.0f), "angle: the shorter way round");
  }

  void checkOtherParts()
  {
    const vke::BoneTransform rest { .rotation = scaled(turn(60.0f, s_x), 2.0f),
                                    .translation = { 1.0f, 2.0f, 3.0f },
                                    .scale = -0.5f };
    const vke::BoneTransform turned = vke::turnFromRest(rest, turn(30.0f, s_x));

    check(isAlike(turned, { .rotation = turn(90.0f, s_x), .translation = rest.translation, .scale = rest.scale }),
          "a mirrored bone keeps its place and scale");
    check(std::abs(glm::length(turned.rotation) - 1.0f) < 1e-5f, "the rotation is made unit");
    check(isAngle(vke::angleFromRest(rest, turned), 30.0f), "a rest that is not unit is measured");

    vke::BoneTransform moved = rest;
    moved.translation = { 9.0f, 9.0f, 9.0f };
    moved.scale = 4.0f;
    check(vke::angleFromRest(rest, moved) < 1e-6f, "moving and scaling are no turn");
  }

} // namespace

namespace rigTest {

  void checkRests()
  {
    const vke::RiggedModelFile file = readRig(assetPath("rig_arm.gltf"));
    check(file.bones.size() == 2, "rests: two bones");

    if (file.bones.size() != 2)
    {
      return;
    }

    checkNoTurn(file.bones);
    checkOwnAxes(file.bones);
    checkAngles(file.bones[1].rest);
    checkOtherParts();
  }

} // namespace rigTest
