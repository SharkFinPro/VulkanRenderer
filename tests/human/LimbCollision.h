#ifndef VKE_TESTS_LIMBCOLLISION_H
#define VKE_TESTS_LIMBCOLLISION_H

#include <source/components/assets/objects/RenderObject.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vke {
  class Skeleton;
}

// A whole figure's worth of angles, by joint name -- the same shape the pose
// GUI's slider map and a clip's sampled pose both already have, so neither has
// to be converted before it can be written.
using JointAngles = std::map<std::string, glm::vec3>;

// Stops the figure putting one limb through another.
//
// Sits between whoever is writing a pose and the figure: given the pose that was
// asked for, it writes the nearest one that has no limb inside another. A pose
// that was already possible passes through untouched.
//
// Limbs are approximated as capsules and the trunk does not move, so this cannot
// route a limb *around* an obstacle, only out of it -- see AGENTS.md for what
// that does and does not buy.
class LimbCollision {
public:
  // Measures the body from the model's own skin weights, so the capsules track
  // the asset rather than a table of numbers that goes stale when the generator
  // changes. Costs one pass over the vertices, once.
  //
  // A model with no skeleton, or one whose joints are named differently, gets
  // no capsules and apply() becomes a pass-through.
  explicit LimbCollision(std::shared_ptr<vke::RenderObject> human);

  // Writes `pose` to the figure, holding any limb that has been driven into
  // another out of it. Joints the body model says nothing about -- fingers,
  // toes -- are written through untouched.
  //
  // `pose` describes the whole figure: a joint it leaves out goes to bind, not
  // to wherever it happens to be standing. Anything less is not a body, and the
  // question being answered here is about the whole of one.
  //
  // `deltaTime` is the frame's, and is what makes this frame-rate independent:
  // both the rate the correction may change at and the rate an unneeded one
  // fades out are per second, not per frame.
  void apply(const JointAngles& pose, float deltaTime);

  // Draws into the current window rather than opening its own, so it can sit
  // under the pose GUI's other posing controls instead of adding a third panel
  // to a screen that already has several.
  //
  // Returns true on the frame the switch is thrown. Nothing rewrites the pose
  // while the figure is just standing there, so without that the figure would
  // keep whatever it was last given -- turning the constraint off would leave
  // the limbs held apart by a correction that no longer applies.
  bool drawGui();

private:
  // One collision primitive: a segment in a bone's local space, plus a radius.
  //
  // A capsule is round and a torso is not -- the chest measures 159 mm across
  // and 92 mm deep -- so a bone that needs it carries three of these side by
  // side rather than one fat one. A single capsule wide enough to cover the
  // chest would swallow both upper arms where they hang at rest. Three keeps
  // the maths capsule-to-capsule, which is exact, instead of introducing an
  // ellipse, which is not.
  struct Capsule {
    int bone = -1;
    glm::vec3 a { 0.0f };
    glm::vec3 b { 0.0f };
    float radius = 0.0f;
  };

  // Two bones that may touch, and the capsule pairs that have to be tested to
  // find out. Grouped this way so a bone carrying three capsules produces one
  // contact rather than nine -- nine would push it nine times as hard.
  struct BonePair {
    int first = -1;
    int second = -1;
    std::vector<std::pair<int, int>> capsules;
  };

  // A limb driven into something, at one instant.
  struct Contact {
    int first = -1;
    int second = -1;
    // On each of the two bones, in model space.
    glm::vec3 pointFirst { 0.0f };
    glm::vec3 pointSecond { 0.0f };
    // Unit, pointing from the second bone towards the first.
    glm::vec3 normal { 0.0f };
    float depth = 0.0f;
  };

  std::shared_ptr<vke::RenderObject> m_human;
  std::shared_ptr<vke::Skeleton> m_skeleton;

  std::vector<Capsule> m_capsules;
  std::vector<BonePair> m_bonePairs;

  // Per bone: which limb it belongs to, or `trunkGroup` for the body it hangs
  // off. -1 for a bone with no capsule, which is most of them -- the fingers.
  std::vector<int> m_group;

  // Per bone: the joints a correction to it may turn, root first. A forearm
  // pushed aside swings from the shoulder and bends at the elbow; nothing above
  // the shoulder moves, because the trunk is the reference.
  std::vector<std::vector<int>> m_chain;

  // Per bone, in its parent's frame: how far this joint is being held away from
  // the angle that was asked for. Carried between frames -- see the .cpp for
  // why that is what stops two limbs swapping sides.
  std::vector<glm::quat> m_correction;

  // Scratch, kept as members so a frame allocates nothing.
  mutable std::vector<glm::quat> m_globalRotation;
  mutable std::vector<glm::vec3> m_globalPosition;
  mutable std::vector<glm::vec3> m_restTranslation;
  mutable std::vector<glm::quat> m_requested;
  mutable std::vector<glm::quat> m_delta;
  mutable std::vector<glm::quat> m_previous;
  mutable std::vector<Contact> m_contacts;

  bool m_enabled = true;

  // What the last apply() had to push apart, for the GUI.
  int m_contactCount = 0;
  float m_deepest = 0.0f;

  // Fills m_capsules and m_group by measuring the skin.
  void buildBody();

  // Fills m_bonePairs from m_capsules and m_group.
  void buildPairs();

  void runForwardKinematics() const;

  // Fills m_contacts with at most one entry per bone pair, deepest first come.
  void findContacts() const;

  // Turns `chain`'s joints so that `point` moves along `push`, sharing the work
  // out by lever arm, and accumulates the result into m_delta.
  void pushOut(const std::vector<int>& chain,
               glm::vec3 point,
               glm::vec3 push) const;
};

#endif //VKE_TESTS_LIMBCOLLISION_H
