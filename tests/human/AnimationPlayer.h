#ifndef VKE_TESTS_ANIMATIONPLAYER_H
#define VKE_TESTS_ANIMATIONPLAYER_H

#include "LimbCollision.h"
#include <source/components/assets/objects/RenderObject.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The name of the still pose the run cycle begins on. main.cpp's preset table
// and the clip table below both spell it this way, so the stance and phase 0 of
// the cycle cannot drift apart -- and HUMAN_POSE=Run keeps naming what it
// always named.
inline constexpr const char* RUN_POSE_NAME = "Run";

// One joint's rotation, as both the pose table and the clips take them.
using JointRotation = std::pair<std::string, glm::vec3>;

// Fingers loosely closed, thumb lying along the index. Every clip poses the
// hands this way and the static Run stance borrows it too -- the bind hand is
// dead straight and slightly splayed, which reads as a mannequin's whether the
// figure is moving or not. Two hands written out separately are two hands that
// can quietly stop matching, so there is one copy and this is it.
const std::vector<JointRotation>& curledHandPose();

// Looping clips for the human testbed.
//
// Lives entirely on the test side: all it does is call
// RenderObject::setJointRotationEuler and setPosition once per frame, exactly as
// the pose GUI does, and only while a clip is playing. Picking a still pose
// leaves this dormant.
//
// A standard fixed-timestep loop, so a clip runs at the same speed on any
// framerate and the pose drawn each frame is interpolated between the last two
// steps. A clip is a four-key track per joint sampled by phase, with a joint's
// mirror reading the same track either alongside it or half a cycle later --
// no asset-loaded clips, no blending, no state machine. AGENTS.md covers the
// position offset track and the ground solve, which are the two parts that are
// not obvious; AnimationPlayer.cpp says why each key is what it is.
class AnimationPlayer {
public:
  // `contact` is borrowed rather than owned: the pose GUI writes through the
  // same one. A clip that wrote its joints directly would undo whatever a
  // transition into it had just pushed apart, on its first frame.
  AnimationPlayer(std::shared_ptr<vke::RenderObject> human,
                  LimbCollision& contact);

  // The clips on offer, in the order the GUI should show them. Indices into
  // this are what start() and startPose() take.
  [[nodiscard]] static const std::vector<const char*>& clipNames();

  // The clip of that name, or clipNames().size() if there is none -- so a
  // caller can report a bad name rather than play something arbitrary.
  [[nodiscard]] static std::size_t findClip(std::string_view name);

  // Restarts a clip from its first pose, which for Run is the static Run
  // stance -- so picking the stance and then animating it does not jump.
  void start(std::size_t clip);

  // Writes one frame of a clip and leaves the figure there, rather than playing
  // it. A capture of a *playing* clip lands at whatever phase eight frames took
  // to reach, so it can show that a clip drives the figure and never what any
  // part of that clip looks like; this lands where it is told. The poses worth
  // checking are the ones inside a cycle -- the bottom of a squat, the landing
  // of a jump -- and none of them are phase 0.
  void hold(std::size_t clip, float phase);

  // Sets the figure back down at its base position and stops updating. The pose
  // is left where the clip froze it: whatever stopped the animation (a preset,
  // a slider) writes the pose it wants immediately afterwards, and the two must
  // not fight over who writes last. Safe to call when already stopped.
  void stop();

  // Advances the fixed-step clock and writes this frame's interpolated pose.
  // A no-op while stopped, which is what keeps clips out of the way of the
  // pose sliders.
  void update();

  // A small panel, shown only while a clip is playing.
  void drawGui();

  // The pose the playing clip last wrote, or empty while stopped. This is the
  // only way to find out where the figure actually is while a clip owns it: the
  // pose GUI's slider map holds whatever was last written by hand, and the
  // joints themselves hold quaternions, which do not decompose back to a usable
  // triple. A transition out of a playing clip has to start from here or it
  // snaps to the clip's first pose first.
  [[nodiscard]] std::vector<JointRotation> currentPose() const;

  // The pose a clip begins on, so a caller can move the figure there before
  // handing it over. start() winds the clip back to that same phase, so a
  // transition into one is seamless.
  [[nodiscard]] std::vector<JointRotation> startPose(std::size_t clip) const;

  // Where the figure stands at that first pose. A clip that begins airborne
  // begins off the floor, and a transition that eases the joints into it but
  // not the height arrives with a jolt.
  [[nodiscard]] glm::vec3 startPosition(std::size_t clip) const;

private:
  // Holding is a state rather than a one-shot write, because the position a
  // clip puts the figure at depends on which way it is facing -- so a held pose
  // has to be re-applied as the turntable turns, exactly as a playing one is.
  enum class State { stopped, playing, holding };

  std::shared_ptr<vke::RenderObject> m_human;

  LimbCollision& m_contact;

  // Asked for once: a clip writes every joint the figure has, including the
  // ones it says nothing about.
  std::vector<std::string> m_joints;

  State m_state = State::stopped;

  // Which clip is playing or held. Meaningless while stopped.
  std::size_t m_clip = 0;

  // The phase hold() was given. Meaningful only while holding.
  float m_heldPhase = 0.0f;

  // Where the figure stands when a clip is not moving it. Captured once, at
  // construction, so restarting a clip repeatedly cannot walk it away.
  glm::vec3 m_basePosition;

  // Cycles per second. Taken from the clip on start(), and the GUI slider takes
  // it from there.
  float m_cyclesPerSecond = 1.0f;

  // Position in the cycle, measured in cycles. Kept for the last two fixed
  // steps so a frame landing between them can be interpolated.
  float m_previousPhase = 0.0f;
  float m_currentPhase = 0.0f;

  // The interpolated phase the last frame was actually drawn at, which is what
  // currentPose has to report -- the two fixed steps either side of it are the
  // simulation's, and neither is where the figure was seen.
  float m_lastPhase = 0.0f;

  // Real time the fixed clock has not consumed yet.
  float m_accumulator = 0.0f;

  std::chrono::steady_clock::time_point m_lastFrame;

  void applyPose(float phase);

  // The figure's current orientation, which a clip's offset has to be turned by
  // before it becomes a world-space position.
  [[nodiscard]] glm::quat facing() const;
};

#endif //VKE_TESTS_ANIMATIONPLAYER_H
