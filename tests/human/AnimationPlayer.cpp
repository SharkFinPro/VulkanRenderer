#include "AnimationPlayer.h"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace {

  // How often a clip advances. Fixed, and deliberately finer than any framerate
  // the test is likely to run at, so the interpolation below is filling small
  // gaps rather than inventing most of the motion.
  constexpr float FIXED_STEP = 1.0f / 120.0f;

  // A stall -- a resize, a breakpoint, the first frame while pipelines warm up
  // -- otherwise queues up hundreds of steps and stalls the frame after it too.
  // The clip loses that time instead, which is the right trade for a testbed.
  constexpr float MAX_FRAME_TIME = 0.25f;

  // Keys per cycle, evenly spaced in phase.
  constexpr int CYCLE_KEYS = 4;

  // One joint's angles at phases 0, 1/4, 1/2 and 3/4 of a cycle. Also used for
  // a clip's vertical and fore-aft offset, which is sampled the same way.
  using Track = std::array<glm::vec3, CYCLE_KEYS>;

  // The skeleton is mirrored across X, so a right-side joint takes the
  // left-side angle with Y and Z negated -- see main.cpp for why X carries over
  // unchanged. Written out here as well as there rather than shared: it is
  // three lines, and a header passing pose maths between two files that
  // otherwise have nothing to say to each other buys nothing.
  glm::vec3 mirrored(const glm::vec3 euler)
  {
    return { euler.x, -euler.y, -euler.z };
  }

  // A whole figure's worth of angles, by joint name. The same type the contact
  // solver takes, so a sampled clip pose goes straight to it.
  using Pose = JointAngles;

  // poseAt curls every finger before a clip's tracks run, which is right for a
  // hand with nothing to do and wrong for a wave: a wave is the palm, and a
  // half-closed one reads as a fist being shaken. This puts one hand back to the
  // bind pose's open fingers and leaves the other curled, so the arm that is not
  // waving still hangs like a hand rather than a rig.
  std::vector<JointRotation> withOpenHand(std::vector<JointRotation> joints,
                                          const std::string& side)
  {
    for (const char* finger : { "index", "middle", "ring", "pinky", "thumb" })
    {
      joints.emplace_back(finger + ("." + side), glm::vec3(0.0f));
      joints.emplace_back(finger + ("2." + side), glm::vec3(0.0f));
    }

    return joints;
  }

  // One leg of the rest skeleton, read out of humanoid.gltf. The only asset
  // measurements in this file -- every other number here is an angle, which
  // does not care how long a bone is. **Re-read these if the generator's
  // proportions change**; they decide where the floor is, and the symptom of
  // their being stale is a figure that squats through it.
  constexpr glm::vec3 KNEE_FROM_HIP { 0.010f, -0.390f, 0.0f };
  constexpr glm::vec3 ANKLE_FROM_KNEE { 0.005f, -0.425f, 0.0f };

  // One joint's track, and the joint on the other side that reads it mirrored.
  // `mirrorJoint` is null for a joint on the midline, which has no other side.
  struct JointTrack {
    const char* joint;
    const char* mirrorJoint;
    Track keys;
  };

  // A looping clip. Everything about how the figure moves is in here; the
  // player below only advances a clock and samples it.
  struct AnimationClip {
    const char* name;

    // Starting rate. The GUI slider takes it from there.
    float cyclesPerSecond;

    // How far behind the mirrored side reads the same track: half a cycle for a
    // stride, where both legs do the same thing out of step, and none at all
    // for a clip both sides do together.
    float mirrorPhase;

    std::vector<JointTrack> tracks;

    // Joints the clip holds still for its whole length.
    std::vector<JointRotation> held;

    // Whether to drop the figure each frame so its lower foot rests at the
    // height it stood at. The figure is posed from its pelvis down, so bending
    // or spreading a leg lifts the foot rather than lowering the body, and a
    // clip that means to stay on the floor has to put that back.
    //
    // Solved from the pose actually being drawn rather than written into the
    // offset below, and that is not a refinement -- it is the difference
    // between feet that stay put and feet that bounce. The correction follows
    // the cosine of the joint angles while any track between two keys is a
    // cubic through them, so a compensation authored at the keys is right four
    // times a cycle and wrong everywhere else: measured on the squat, 15 mm of
    // sink and 14 mm of fore-aft slip at the phases in between.
    bool groundFeet = false;

    // Metres from the base position, in the figure's own frame: motion the clip
    // means to have, on top of wherever grounding puts it. A jump, a run's bob,
    // a breath. Grounding measures from the floor, so a jump's height here is
    // honestly a height above the floor.
    Track offset;
  };

  // A joint that travels along a line between two poses, passing the same
  // midpoint going each way -- which is why its two middle keys are equal. Most
  // of a symmetric clip is written this way. A leg mid-stride is not, and the
  // run's tracks below say why.
  Track swing(const glm::vec3 from, const glm::vec3 to)
  {
    const glm::vec3 middle = (from + to) * 0.5f;

    return { from, middle, to, middle };
  }

  // A joint that does its thing twice a cycle rather than once -- for a clip
  // that lands twice, whose feet care about the landings and not about which
  // pose it landed in.
  Track alternate(const glm::vec3 a, const glm::vec3 b)
  {
    return { a, b, a, b };
  }

  // Catmull-Rom around the keys, wrapping at both ends so a track closes on
  // itself with no corner at the seam. Catmull-Rom rather than an eased lerp
  // between neighbours because that kind of ease arrives at every key with zero
  // velocity, and a limb that stops dead four times a cycle reads as clockwork.
  // It passes exactly through each key, which is what lets key 0 double as a
  // still pose.
  glm::vec3 sampleTrack(const Track& keys, const float phase)
  {
    const float scaled = (phase - std::floor(phase)) * static_cast<float>(CYCLE_KEYS);
    const int segment = static_cast<int>(scaled);
    const float t = scaled - static_cast<float>(segment);

    const auto key = [&](const int offset) -> const glm::vec3& {
      return keys[(segment + offset + CYCLE_KEYS) % CYCLE_KEYS];
    };

    const glm::vec3 p0 = key(-1);
    const glm::vec3 p1 = key(0);
    const glm::vec3 p2 = key(1);
    const glm::vec3 p3 = key(2);

    return 0.5f * (2.0f * p1
                 + (-p0 + p2) * t
                 + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t
                 + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
  }

  // No deliberate motion of its own: whatever height the clip has comes from
  // keeping its feet on the floor.
  Track still()
  {
    return { glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f) };
  }

  // Where one leg's ankle ends up relative to its hip, posed like this. The
  // same walk the engine makes down the bone chain -- a joint rotation replaces
  // a bone's rotation and leaves its rest offset alone -- so this agrees with
  // what is actually drawn rather than approximating it.
  glm::vec3 ankleFromHip(const glm::vec3 hipEuler, const glm::vec3 kneeEuler)
  {
    const glm::quat hip = glm::quat(glm::radians(hipEuler));
    const glm::quat knee = hip * glm::quat(glm::radians(kneeEuler));

    return hip * KNEE_FROM_HIP + knee * ANKLE_FROM_KNEE;
  }

  // How far to move the figure so that its lower foot sits where it stood.
  //
  // The right leg's geometry is the left's mirrored in X, and mirroring does
  // not touch Y or Z, so both sides go through the same left-handed chain --
  // the right's angles just have to be mirrored back first.
  glm::vec3 grounding(const Pose& pose)
  {
    const auto angles = [&pose](const char* joint) {
      const auto entry = pose.find(joint);

      return entry == pose.end() ? glm::vec3(0.0f) : entry->second;
    };

    const glm::vec3 left = ankleFromHip(angles("hip.L"), angles("knee.L"));
    const glm::vec3 right = ankleFromHip(mirrored(angles("hip.R")), mirrored(angles("knee.R")));

    // The lower of the two is the one carrying the figure. For a stance where
    // both are level -- which is every clip that grounds today -- either will
    // do, and they agree.
    const glm::vec3 planted = left.y <= right.y ? left : right;

    const glm::vec3 standing = KNEE_FROM_HIP + ANKLE_FROM_KNEE;

    // Nothing across: the feet spread symmetrically, so following one of them
    // sideways would drag the figure off its own centre line.
    return { 0.0f, standing.y - planted.y, standing.z - planted.z };
  }

  // Poses the clips borrow.
  //
  // Several of these are lifted from main.cpp's preset table, where they were
  // solved from the pair of directions that actually defines a pose -- where
  // the limb points and which way the palm faces -- rather than dialled in on
  // three sliders. That work does not want repeating per clip, and an arm at
  // the top of a jumping jack is an arm at the top of a star jump.
  //
  // They are copied rather than shared through the header, because a clip does
  // not have to follow if one of those presets is later retuned. What a clip
  // does have to keep in step with is the still stance it starts from, and only
  // Run has one -- see its keys below.
  const glm::vec3 HANGING_SHOULDER { -1.3f, -0.8f, -22.8f };   // Fist's, an arm at rest
  const glm::vec3 HANGING_ELBOW { -21.6f, 3.7f, -1.6f };
  const glm::vec3 STAR_SHOULDER { -69.8f, 44.1f, 69.0f };      // Star's, arms up in a V
  const glm::vec3 STAR_ELBOW { -6.7f, -4.4f, 0.3f };
  const glm::vec3 STAR_HIP { -0.3f, 11.0f, 22.5f };
  const glm::vec3 SEATED_SHOULDER { 12.5f, -51.5f, -11.1f };   // Sit's, hands on the thighs
  const glm::vec3 SEATED_ELBOW { -42.3f, -49.6f, 41.3f };
  const glm::vec3 SEATED_WRIST { 24.1f, 20.0f, 35.9f };
  const glm::vec3 REACH_CLAVICLE { 0.0f, 0.0f, 15.0f };        // Reach's, arms overhead
  const glm::vec3 REACH_SHOULDER { -164.4f, 7.0f, 13.8f };
  const glm::vec3 REACH_ELBOW { -5.0f, -3.3f, 0.1f };

  // Wave's, on the raised side. The static preset raises the *right* arm, so
  // every one of these is mirrored at the point of use rather than written out
  // right-handed -- the rest of this file reads left-side and it is not worth
  // one clip breaking that.
  const glm::vec3 WAVE_CLAVICLE { 0.0f, 0.0f, 10.0f };
  const glm::vec3 WAVE_SHOULDER { -112.4f, 14.0f, 1.6f };
  const glm::vec3 WAVE_REST_SHOULDER { -0.9f, -0.6f, -20.8f };  // and the arm that hangs
  const glm::vec3 WAVE_REST_ELBOW { -19.9f, 4.7f, -1.5f };

  // The two ends of the wave itself, solved rather than dialled in: Wave's elbow
  // triple pre-rotated by +-20 degrees about the world's depth axis, taken at the
  // elbow. That is a rotation the elbow's own three numbers cannot express as
  // anything tidy, because the arm is raised and none of X, Y or Z lines up with
  // the forearm any more.
  //
  // The axis is what makes this read as a wave, and it is the second thing tried.
  // Rotating about the *upper arm* is the anatomically honest version -- a raised
  // arm really does wave by rotating the humerus -- and it looks wrong: the hand
  // travels round a cone, so it screws forward and back as much as it goes from
  // side to side (measured, 50% of the motion each way) and the palm rolls 35
  // degrees while it does it. What that reads as is a hand being turned over, not
  // waved. Rotating about depth instead tips the forearm in the frontal plane,
  // which is the motion a person actually sees: 92% of the travel is sideways,
  // the hand holds its depth to the millimetre, the palm keeps facing the viewer
  // to within 24 degrees, and the elbow still does not move at all.
  const glm::vec3 WAVE_ELBOW_IN { -87.4f, -58.2f, 84.4f };      // hand toward the head
  const glm::vec3 WAVE_ELBOW_OUT { -22.5f, -50.6f, 44.9f };     // and tipped away from it

  // A function with a local static rather than a table, because main.cpp's pose
  // table is itself built during static initialisation and the order that runs
  // in across two translation units is not defined. As a table this read back
  // empty, and silently: the Run stance simply kept the bind pose's open hands.
  const std::vector<AnimationClip>& clips()
  {
    static const std::vector<AnimationClip> table {
      // A run cycle.
      //
      // Keys 0 and 2 of each track are main.cpp's static Run preset, its left
      // and right sides respectively, so phase 0 reproduces that stance exactly
      // and switching the animation on does not jump. Keys 1 and 3 are the two
      // poses that preset could not express: midstance, with the leg under the
      // body carrying the weight, and recovery, with the knee driving through
      // and the heel tucked up.
      //
      // For the legs those two keys are the difference between a run and a
      // scissor. Two poses alone can only be interpolated along the line
      // between them, and halfway along that line both sides hold the *same*
      // angle -- legs merged, arms hanging -- so the figure passes through a
      // limp standing pose twice a cycle. A leg has to travel a loop, not a
      // line: the foot goes forward under the body and back around above it,
      // and it cannot do both on one line. So these are not swing() tracks.
      //
      // The arms are the exception, and their middle keys are deliberately
      // equal -- an arm really does swing along a line and pass the same place
      // going each way.
      {
        .name = RUN_POSE_NAME,
        // One cycle is a full stride -- both feet -- so this is half the step
        // rate. 1.6 is a jog; a sprint is nearer 2.5.
        .cyclesPerSecond = 1.6f,
        // Both legs do the same thing, out of step by half a stride. That
        // offset is the whole idea.
        .mirrorPhase = 0.5f,
        .tracks {
          // Negative X is forward for a hip. Reach, midstance, extended behind,
          // then swinging through past the body.
          { "hip.L", "hip.R", {{
            { -45.0f, 0.0f, 0.0f }, { -5.0f, 0.0f, 0.0f }, { 30.0f, 0.0f, 0.0f }, { -55.0f, 0.0f, 0.0f }
          }} },
          // Nearly straight while it carries the weight, folded hard on the way
          // through -- the heel-to-backside tuck is most of what reads as a run
          // rather than a march.
          { "knee.L", "knee.R", {{
            { 40.0f, 0.0f, 0.0f }, { 18.0f, 0.0f, 0.0f }, { 65.0f, 0.0f, 0.0f }, { 105.0f, 0.0f, 0.0f }
          }} },
          // Opposite the leg on the same side, so this track is the hip's
          // shifted by half a cycle: driven back, through, forward, through.
          //
          // Every key holds the palm facing the ribs. That has to be solved
          // into the shoulder rather than left to the swing: the arm's twist
          // and its swing come out of the same three numbers, so a track that
          // only writes X rolls the hand over as it goes, and the arm arrives
          // at the front of the stride palm up, carrying an invisible tray.
          { "shoulder.L", "shoulder.R", {{
            { 22.0f, 26.7f, -17.7f }, { -23.7f, 15.6f, -33.2f },
            { -57.4f, -9.6f, -34.2f }, { -23.7f, 15.6f, -33.2f }
          }} },
          // Pure flexion, closing as the arm comes through to the front and
          // opening as it drives back -- roughly 70 degrees behind the body to
          // 95 in front. The triples look nothing like a hinge because the
          // elbow's axis is not a world axis: the bind arm hangs diagonally, so
          // a plain X rotation there is part flexion and part twist.
          { "elbow.L", "elbow.R", {{
            { -68.7f, -31.8f, 22.0f }, { -78.0f, -33.1f, 27.1f },
            { -96.0f, -33.5f, 37.0f }, { -78.0f, -33.1f, 27.1f }
          }} },
        },
        .held {
          { "spine", { 10.0f, 0.0f, 0.0f } },
        },
        // Twice a cycle, since the body rises once per footfall rather than
        // once per stride. Lowest at the quarter phases, which are the two
        // midstance keys -- the moments a foot is actually carrying the figure
        // -- and highest at the keys either side of them, when both feet are
        // off the ground. So the run does sit above the static stance on
        // average; that is the stance being a flight pose, not an offset to
        // tune out. It does more to sell the run than any of the joint angles
        // above: without it the figure reads as a puppet slid along a rail.
        //
        // 5 cm. The figure is ~1.8 m and a real run lifts nearer 8, but nothing
        // here solves ground contact, so an honest amplitude just floats the
        // planted foot.
        .offset = alternate({ 0.0f, 0.05f, 0.0f }, { 0.0f, 0.0f, 0.0f })
      },

      // Jumping jacks.
      //
      // Both sides move together, so unlike the run this reads its tracks at
      // the same phase on the left and the right. The cycle is two jumps: keys
      // 0 and 2 are the landings -- feet together arms down, then feet apart
      // arms up -- and keys 1 and 3 are the moments in the air between them.
      //
      // The arms are the part that swing() describes: they travel along a line
      // in the frontal plane and pass the same place going each way, so their
      // airborne keys are just the midpoint of the two landings.
      //
      // Nothing about the legs works that way, and that is the whole of what
      // makes this read as jumping rather than as a figure being stretched.
      // A leg absorbs both landings and extends for both flights, so its knee
      // and ankle cycle *twice* while the spread cycles once. The knee cannot
      // simply bend, either: flexing it alone swings the shin backwards and
      // takes the foot with it, so the figure rocks fore and aft twice a
      // second. The hip flexes half as far in the opposite direction, which is
      // what a body does landing from a hop and what puts the ankle back under
      // the hip -- solved against the rest skeleton (0.390 thigh, 0.425 shin)
      // rather than dialled in: 20 degrees of knee against 10.4 of hip leaves
      // the ankle 0.5 mm from where it stood.
      {
        .name = "Jumping Jacks",
        // One cycle is two jumps, so this is half the jump rate.
        .cyclesPerSecond = 0.9f,
        .mirrorPhase = 0.0f,
        .tracks {
          // The spread swings once a cycle and the landing flexion twice, so
          // this is the one track here that is neither a swing nor an
          // alternation and has to be written out.
          { "hip.L", "hip.R", {{
            { -15.7f, 0.0f, 0.0f },                 // landed, feet together
            { -2.6f, 5.5f, 11.25f },                // airborne, half spread
            { -15.7f, STAR_HIP.y, STAR_HIP.z },     // landed, feet apart
            { -2.6f, 5.5f, 11.25f }
          }} },
          // 30 degrees of knee against 15.7 of hip. Never locked straight, not
          // even in the air -- a leg that reaches full extension between hops
          // reads as a pair of scissors.
          { "knee.L", "knee.R", alternate({ 30.0f, 0.0f, 0.0f }, { 5.0f, 0.0f, 0.0f }) },
          // Flat on landing -- the sole is level exactly when the ankle undoes
          // the hip and knee above it -- and pointed in the air.
          { "ankle.L", "ankle.R", alternate({ -14.3f, 0.0f, 0.0f }, { 15.0f, 0.0f, 0.0f }) },
          { "shoulder.L", "shoulder.R", swing(HANGING_SHOULDER, STAR_SHOULDER) },
          { "elbow.L", "elbow.R", swing(HANGING_ELBOW, STAR_ELBOW) },
        },
        .held {},
        // Grounding takes care of everything that shortens a leg -- spreading
        // it 22.5 degrees lifts the foot 62 mm, the landing crouch another 28
        // -- so all that is left to write is the jump. Which is the whole point
        // of solving it rather than authoring it: the figure ends up standing
        // *lower* with its feet apart than together, which looks like a mistake
        // written down and is exactly what a body does.
        .groundFeet = true,
        // 90 mm off the floor at the two airborne keys, nothing at the
        // landings. alternate() is a smoothstep between its two values, so the
        // feet leave and meet the ground without a corner.
        .offset = alternate({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.090f, 0.0f })
      },

      // Squats. The deepest joint bends in the test -- 85 degrees at the hip
      // and 105 at the knee, held there for a quarter of every cycle -- which
      // is where linear blend skinning collapses and Delta Mush earns its
      // place. The run reaches 105 at the knee only in passing.
      //
      // The arms come forward as the figure drops, which is what a squat does
      // for balance. They borrow Sit's, and that is not a coincidence: Sit's
      // hip is also flexed 85 degrees, so its thighs are horizontal too and the
      // arms that reach along them there reach along them here. Only the shins
      // differ between the two poses.
      //
      // The sole stays flat throughout, and by construction rather than by
      // tuning: the foot is level exactly when the ankle undoes the hip and
      // knee above it, ankle = -(hip + knee), and that holds at every key here.
      // Catmull-Rom is linear in its keys, so a relation that holds at all four
      // holds at every phase between them.
      {
        .name = "Squat",
        .cyclesPerSecond = 0.5f,
        .mirrorPhase = 0.0f,
        .tracks {
          { "hip.L", "hip.R", swing({ 0.0f, 0.0f, 0.0f }, { -85.0f, 0.0f, 0.0f }) },
          { "knee.L", "knee.R", swing({ 0.0f, 0.0f, 0.0f }, { 105.0f, 0.0f, 0.0f }) },
          { "ankle.L", "ankle.R", swing({ 0.0f, 0.0f, 0.0f }, { -20.0f, 0.0f, 0.0f }) },
          { "shoulder.L", "shoulder.R", swing(HANGING_SHOULDER, SEATED_SHOULDER) },
          { "elbow.L", "elbow.R", swing(HANGING_ELBOW, SEATED_ELBOW) },
          { "wrist.L", "wrist.R", swing({ 0.0f, 0.0f, 0.0f }, SEATED_WRIST) },
          // A squat leans forward or it falls over backwards -- the hips travel
          // back, and the chest has to come over the feet to answer them. 22
          // degrees between the two, which is a bodyweight squat's lean; a
          // loaded one folds nearer 40 and stops looking like this.
          { "spine", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { 14.0f, 0.0f, 0.0f }) },
          { "chest", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { 8.0f, 0.0f, 0.0f }) },
          // Eyes forward rather than at the floor, which is most of what stops
          // a lean reading as a stumble.
          { "neck", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { -12.0f, 0.0f, 0.0f }) },
        },
        .held {},
        // The whole of this clip's height, and the only one of the four where
        // that is true. Grounding both lowers the figure -- the ankle is 0.815 m
        // below the hip standing and 0.433 at the bottom -- and sits it back
        // over its heels, since the same fold puts the ankle 0.243 m in front
        // of the hip. Without the fore-aft half it sinks straight down with its
        // shins through the floor.
        .groundFeet = true,
        .offset = still()
      },

      // Breathing. Every angle here is under five degrees, which is the point:
      // the other clips ask what the skinning does when a joint is driven hard,
      // and this one asks whether a figure that is barely moving still reads as
      // alive rather than as a statue with a wobble. It is also the only clip
      // that leaves the arms hanging, so nothing distracts from the torso.
      //
      // The chest rises further than the spine below it and the head tips
      // gently the other way, which is what stops a breath reading as the whole
      // figure rocking backward. All three are on the midline and have no
      // mirror, which is what the null second joint means.
      {
        .name = "Idle",
        // One breath every four seconds. Slower than it sounds written down --
        // a resting adult is nearer three.
        .cyclesPerSecond = 0.25f,
        .mirrorPhase = 0.0f,
        .tracks {
          { "spine", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { -1.5f, 0.0f, 0.0f }) },
          { "chest", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { -2.5f, 0.0f, 0.0f }) },
          { "head", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }) },
          // The girdle rides up with the ribcage under it. Leaving it out is
          // what makes a breathing figure look like it is being inflated.
          { "clavicle.L", "clavicle.R", swing({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 4.0f }) },
          { "shoulder.L", "shoulder.R", swing(HANGING_SHOULDER, { -2.5f, -0.8f, -23.5f }) },
        },
        .held {
          { "elbow.L", HANGING_ELBOW },
          { "elbow.R", mirrored(HANGING_ELBOW) },
        },
        // 4 mm. The ribcage lifts the whole figure very slightly; without it
        // the shoulders rise out of a torso that is nailed down.
        .offset = swing({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.004f, 0.0f })
      },

      // A wave.
      //
      // The only clip here that moves one arm and not the other, which is the
      // point of it: everything else is symmetric or half a cycle out of step,
      // and neither of those shows what happens when one shoulder is worked hard
      // and its opposite number is not. The figure holds the static Wave preset
      // and only the forearm moves -- see WAVE_ELBOW_IN for why that is a
      // rotation about the upper arm rather than the elbow opening.
      //
      // Holding the rest of the body dead still is deliberate. A wave with a
      // sympathetic shoulder roll looks better and tells you less: with the
      // upper arm pinned, anything that moves at the shoulder is the skinning
      // and not the pose.
      {
        .name = "Wave",
        // alternate() puts two waves in a cycle, so this is half the wave rate.
        .cyclesPerSecond = 0.8f,
        .mirrorPhase = 0.0f,
        .tracks {
          { "elbow.R", nullptr,
            alternate(mirrored(WAVE_ELBOW_IN), mirrored(WAVE_ELBOW_OUT)) },
        },
        .held = withOpenHand({
          { "clavicle.R", mirrored(WAVE_CLAVICLE) },
          { "shoulder.R", mirrored(WAVE_SHOULDER) },
          { "shoulder.L", WAVE_REST_SHOULDER },
          { "elbow.L", WAVE_REST_ELBOW },
          // The counterweight the static preset has, and for the same reason:
          // without it the raised arm reads as bolted to a mannequin.
          { "spine", { 0.0f, 0.0f, -4.0f } },
          { "head", { 0.0f, -8.0f, 6.0f } },
        }, "R"),
        .offset = still()
      },

      // Both arms swept from hanging to fully overhead and back.
      //
      // This is the clip that exercises the shoulder over its whole range rather
      // than at a point, and it is here because the limb root is the hardest
      // thing on the figure to skin: the arm has to hand over to the trunk
      // across a few centimetres of surface, and what that costs scales with the
      // angle. Nothing else here asks for more than about 70 degrees at a
      // shoulder. This asks for 165, which is where a limb root fails if it is
      // going to, and sweeping through means the failure appears gradually
      // instead of being a pose that either works or does not.
      //
      // Slow on purpose. A stretch taken at speed hides exactly the frames worth
      // looking at.
      {
        .name = "Reach",
        .cyclesPerSecond = 0.35f,
        // Both arms go up together -- a stretch, not a stroke.
        .mirrorPhase = 0.0f,
        .tracks {
          // The girdle rides up under the arm. Leaving it out does not stop the
          // arm getting overhead, it just makes the shoulder do all of it.
          { "clavicle.L", "clavicle.R", swing({ 0.0f, 0.0f, 0.0f }, REACH_CLAVICLE) },
          { "shoulder.L", "shoulder.R", swing(HANGING_SHOULDER, REACH_SHOULDER) },
          { "elbow.L", "elbow.R", swing(HANGING_ELBOW, REACH_ELBOW) },
          // A reach that keeps the spine straight is a diagram; the lean back is
          // most of what makes it read as a stretch.
          { "spine", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { -8.0f, 0.0f, 0.0f }) },
          { "head", nullptr, swing({ 0.0f, 0.0f, 0.0f }, { -6.0f, 0.0f, 0.0f }) },
        },
        .held {},
        .offset = still()
      },

      // The torso turning left and right over planted feet.
      //
      // The one clip that rotates anything about Y. Every other clip on the
      // figure flexes joints in the sagittal plane -- hips, knees, elbows and
      // spine all fold forward and back -- so the trunk's weights have never
      // been asked to carry a twist, which is a different deformation entirely:
      // the surface shears around the body instead of creasing across it.
      //
      // The arms are held hanging rather than given a swing of their own. They
      // are children of the chest and come round with it, so this shows the
      // trunk turning under them and nothing else.
      {
        .name = "Twist",
        .cyclesPerSecond = 0.4f,
        .mirrorPhase = 0.0f,
        .tracks {
          // Split between the two so the turn accumulates up the spine the way a
          // real one does, rather than pivoting all at once at the waist. 40
          // degrees between them, which is a comfortable seated twist; a forced
          // one reaches nearer 60 and takes the pelvis with it.
          { "spine", nullptr, swing({ 0.0f, -22.0f, 0.0f }, { 0.0f, 22.0f, 0.0f }) },
          { "chest", nullptr, swing({ 0.0f, -18.0f, 0.0f }, { 0.0f, 18.0f, 0.0f }) },
          // Counter-rotated, so the head lags the shoulders instead of being
          // carried round rigidly with them. A twist where the eyes arrive first
          // reads as the whole figure being rotated by something off-screen.
          { "neck", nullptr, swing({ 0.0f, 12.0f, 0.0f }, { 0.0f, -12.0f, 0.0f }) },
          { "head", nullptr, swing({ 0.0f, 10.0f, 0.0f }, { 0.0f, -10.0f, 0.0f }) },
        },
        .held {
          { "shoulder.L", HANGING_SHOULDER },
          { "shoulder.R", mirrored(HANGING_SHOULDER) },
          { "elbow.L", HANGING_ELBOW },
          { "elbow.R", mirrored(HANGING_ELBOW) },
        },
        .offset = still()
      },

      // A lunge, held and ridden up and down -- the feet never move.
      //
      // The deepest *asymmetric* pose here, and that is what it is for: the squat
      // drives both hips to 85 degrees together, so the two sides deform
      // identically and a fault common to both reads as the shape being what it
      // is. Here the front hip is folded 50 degrees while the back one trails 9
      // behind it, 40 degrees apart, and the buttock -- which spans the trunk and
      // the thigh, and is the other limb root on the figure -- carries both at
      // once for the whole cycle rather than in passing.
      //
      // It began as alternating lunges, stepping from one side to the other, and
      // that is what this is not. Stepping through means both legs pass standing
      // at the same instant twice a cycle, so the figure snaps upright between
      // lunges and reads as the clip jumping back to its first frame -- which,
      // twice a cycle, is exactly what it was doing. Holding one stance and
      // moving only up and down has no such moment in it, and it is the better
      // test anyway: the asymmetry is sustained instead of being a pose the
      // figure passes through on its way somewhere symmetric.
      //
      // The two legs therefore do different things, so neither track is the
      // other's mirror and both are written out. That costs nothing here -- these
      // are all rotations about X, and mirroring carries X across unchanged.
      //
      // Every joint angle is solved from where the feet have to be rather than
      // dialled in: a 44 cm stance and a pelvis riding 10 cm, placed to better
      // than 0.2 mm at all four keys. That is what lets the feet stay planted --
      // each ankle holds the same fore-aft offset at every phase, so grounding
      // has nothing to correct and neither foot slides.
      //
      // The front foot is then solved 5 mm *lower* than the back one, and that
      // deliberate asymmetry is load-bearing. grounding() plants whichever ankle
      // is lower, and the two were level to 0.03 mm at the extremes: between keys
      // the interpolation put first one and then the other in front by a few
      // tenths of a millimetre, so the planted foot changed twice a cycle and the
      // figure jumped the whole 44 cm of its own stance fore-aft each time.
      // Biasing the front foot down settles it -- measured over 500 phases, the
      // front stays lower at every one and the back floats at most 1.9 mm, which
      // is nothing next to the 83 mm of foot below the ankle.
      {
        .name = "Lunge",
        .cyclesPerSecond = 0.4f,
        // Both legs are written out, so there is no mirrored side to delay.
        .mirrorPhase = 0.0f,
        .tracks {
          // Front leg -- the planted one.
          { "hip.L", nullptr, swing({ -29.3f, 0.0f, 0.0f }, { -49.0f, 0.0f, 0.0f }) },
          { "knee.L", nullptr, swing({ 30.7f, 0.0f, 0.0f }, { 64.7f, 0.0f, 0.0f }) },
          { "ankle.L", nullptr, swing({ -1.5f, 0.0f, 0.0f }, { -15.6f, 0.0f, 0.0f }) },
          // Back leg. Its hip is the one that reads as a lunge: extended behind
          // the body at the top, trailing under it at the bottom.
          { "hip.R", nullptr, swing({ 8.8f, 0.0f, 0.0f }, { -9.4f, 0.0f, 0.0f }) },
          { "knee.R", nullptr, swing({ 19.4f, 0.0f, 0.0f }, { 59.1f, 0.0f, 0.0f }) },
          { "ankle.R", nullptr, swing({ -28.2f, 0.0f, 0.0f }, { -49.6f, 0.0f, 0.0f }) },
        },
        .held {
          { "shoulder.L", HANGING_SHOULDER },
          { "shoulder.R", mirrored(HANGING_SHOULDER) },
          { "elbow.L", HANGING_ELBOW },
          { "elbow.R", mirrored(HANGING_ELBOW) },
        },
        // The whole of this clip's height, and none of it authored: it falls out
        // of keeping the planted foot where it stood.
        .groundFeet = true,
        .offset = still()
      },
    };

    return table;
  }

  // Every joint the figure has, at one point in a clip.
  //
  // Joints the clip says nothing about come back at bind rather than being left
  // out, so a clip describes the whole figure. Without that it inherits
  // whatever the pose GUI left behind -- a run carrying the Slump preset's head
  // and clavicles, which is a pose no button produces and none can clear. The
  // preset buttons avoid it by zeroing everything before they write; this is
  // the same rule, and it is what makes phase 0 of Run and the still Run stance
  // the same pose rather than nearly the same pose.
  Pose poseAt(const AnimationClip& clip,
              const float phase,
              const std::vector<std::string>& joints)
  {
    Pose pose;

    for (const auto& joint : joints)
    {
      pose[joint] = glm::vec3(0.0f);
    }

    // Before the tracks, so a clip that wanted to articulate fingers could just
    // write them. None does.
    for (const auto& [joint, euler] : curledHandPose())
    {
      pose[joint] = euler;
    }

    for (const auto& [joint, mirrorJoint, keys] : clip.tracks)
    {
      pose[joint] = sampleTrack(keys, phase);

      if (mirrorJoint != nullptr)
      {
        pose[mirrorJoint] = mirrored(sampleTrack(keys, phase + clip.mirrorPhase));
      }
    }

    for (const auto& [joint, euler] : clip.held)
    {
      pose[joint] = euler;
    }

    return pose;
  }

  // Where the figure stands for that pose, relative to its base position and in
  // its own frame: what the clip asks for, plus whatever it takes to keep its
  // feet on the floor.
  glm::vec3 offsetAt(const AnimationClip& clip, const Pose& pose, const float phase)
  {
    const glm::vec3 authored = sampleTrack(clip.offset, phase);

    return clip.groundFeet ? authored + grounding(pose) : authored;
  }

} // namespace

const std::vector<JointRotation>& curledHandPose()
{
  // A light curl -- roughly half a fist. The thumb is not on the fingers' curl
  // axis, so its triple is solved from where the tip has to rest rather than
  // dialled in; curled like a finger it just points away from the hand.
  static const std::vector<JointRotation> hands {
    { "index.L", { 0.0f, 0.0f, -45.0f } },  { "index2.L", { 0.0f, 0.0f, -52.0f } },
    { "middle.L", { 0.0f, 0.0f, -48.0f } }, { "middle2.L", { 0.0f, 0.0f, -55.0f } },
    { "ring.L", { 0.0f, 0.0f, -46.0f } },   { "ring2.L", { 0.0f, 0.0f, -53.0f } },
    { "pinky.L", { 0.0f, 0.0f, -42.0f } },  { "pinky2.L", { 0.0f, 0.0f, -50.0f } },
    { "thumb.L", { 39.2f, 13.7f, 25.8f } }, { "thumb2.L", { 4.1f, 0.0f, 1.3f } },
    { "index.R", mirrored({ 0.0f, 0.0f, -45.0f }) },  { "index2.R", mirrored({ 0.0f, 0.0f, -52.0f }) },
    { "middle.R", mirrored({ 0.0f, 0.0f, -48.0f }) }, { "middle2.R", mirrored({ 0.0f, 0.0f, -55.0f }) },
    { "ring.R", mirrored({ 0.0f, 0.0f, -46.0f }) },   { "ring2.R", mirrored({ 0.0f, 0.0f, -53.0f }) },
    { "pinky.R", mirrored({ 0.0f, 0.0f, -42.0f }) },  { "pinky2.R", mirrored({ 0.0f, 0.0f, -50.0f }) },
    { "thumb.R", mirrored({ 39.2f, 13.7f, 25.8f }) }, { "thumb2.R", mirrored({ 4.1f, 0.0f, 1.3f }) },
  };

  return hands;
}

AnimationPlayer::AnimationPlayer(std::shared_ptr<vke::RenderObject> human,
                                 LimbCollision& contact)
  : m_human(std::move(human)),
    m_contact(contact),
    m_joints(m_human->getJointNames()),
    m_basePosition(m_human->getPosition())
{}

const std::vector<const char*>& AnimationPlayer::clipNames()
{
  static const std::vector<const char*> names = [] {
    std::vector<const char*> collected;
    collected.reserve(clips().size());

    for (const auto& clip : clips())
    {
      collected.push_back(clip.name);
    }

    return collected;
  }();

  return names;
}

std::size_t AnimationPlayer::findClip(const std::string_view name)
{
  const auto& names = clipNames();

  const auto match = std::ranges::find_if(names, [name](const char* candidate) {
    return std::string_view(candidate) == name;
  });

  return static_cast<std::size_t>(std::distance(names.begin(), match));
}

void AnimationPlayer::start(const std::size_t clip)
{
  if (clip >= clips().size())
  {
    return;
  }

  m_state = State::playing;
  m_clip = clip;
  m_cyclesPerSecond = clips()[clip].cyclesPerSecond;
  m_previousPhase = 0.0f;
  m_currentPhase = 0.0f;
  m_lastPhase = 0.0f;
  m_accumulator = 0.0f;

  // Now, rather than whenever this object was constructed, or the first frame
  // would jump forward by however long the window took to open.
  m_lastFrame = std::chrono::steady_clock::now();
}

void AnimationPlayer::hold(const std::size_t clip, const float phase)
{
  if (clip >= clips().size())
  {
    return;
  }

  // Hands the position back first, since applyPose adds the clip's offset to
  // the base rather than to wherever a previously playing clip left the figure.
  stop();

  m_state = State::holding;
  m_clip = clip;
  m_heldPhase = phase;

  applyPose(phase);
}

void AnimationPlayer::stop()
{
  // Guarded so this stays idempotent: the pose GUI calls it on every preset and
  // every slider drag, and the position is not this object's to hand back
  // unless it borrowed it in the first place.
  if (m_state == State::stopped)
  {
    return;
  }

  m_state = State::stopped;

  m_human->setPosition(m_basePosition);
}

void AnimationPlayer::update()
{
  // A held pose is rewritten rather than left where hold() put it: the figure
  // may have been turned since, and the clip's offset is measured in its own
  // frame. Nothing else here moves, so there is no clock to advance.
  if (m_state == State::holding)
  {
    applyPose(m_heldPhase);

    return;
  }

  if (m_state != State::playing)
  {
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  const float frameTime = std::chrono::duration<float>(now - m_lastFrame).count();
  m_lastFrame = now;

  m_accumulator += std::min(frameTime, MAX_FRAME_TIME);

  while (m_accumulator >= FIXED_STEP)
  {
    m_previousPhase = m_currentPhase;
    m_currentPhase += FIXED_STEP * m_cyclesPerSecond;
    m_accumulator -= FIXED_STEP;

    // Both wound back together, so the two stay exactly one step apart and the
    // interpolation below never has to reason about the seam. The previous
    // phase goes slightly negative for one frame each cycle; sampleTrack wraps.
    if (m_currentPhase >= 1.0f)
    {
      m_currentPhase -= 1.0f;
      m_previousPhase -= 1.0f;
    }
  }

  // What is left in the accumulator is time the fixed clock has not reached, so
  // the frame is drawn that far between the last two steps. This is the half of
  // a fixed timestep that is easy to leave out: without it the pose stutters
  // whenever the framerate and the step rate do not divide evenly, even though
  // the simulation underneath is perfectly smooth.
  const float alpha = m_accumulator / FIXED_STEP;

  m_lastPhase = std::lerp(m_previousPhase, m_currentPhase, alpha);

  applyPose(m_lastPhase);
}

void AnimationPlayer::drawGui()
{
  // Nothing while a pose is merely held: that is a scripted capture's state,
  // reached only through HUMAN_PHASE, and a rate slider means nothing there.
  if (m_state != State::playing)
  {
    return;
  }

  ImGui::Begin("Animation");

  ImGui::Text("%s, as a fixed-step cycle.", clips()[m_clip].name);

  ImGui::SliderFloat("Cycles/sec", &m_cyclesPerSecond, 0.1f, 4.0f);

  // Freezes the figure wherever it is, which is the useful behaviour for
  // looking at a single frame of a cycle. Any pose preset also stops it.
  if (ImGui::Button("Stop"))
  {
    stop();
  }

  ImGui::End();
}

std::vector<JointRotation> AnimationPlayer::currentPose() const
{
  // Empty rather than the clip's first pose, so a caller does not have to ask
  // whether anything is playing before merging this over its own pose.
  if (m_state == State::stopped)
  {
    return {};
  }

  const float phase = m_state == State::holding ? m_heldPhase : m_lastPhase;

  const auto pose = poseAt(clips()[m_clip], phase - std::floor(phase), m_joints);

  return { pose.begin(), pose.end() };
}

std::vector<JointRotation> AnimationPlayer::startPose(const std::size_t clip) const
{
  if (clip >= clips().size())
  {
    return {};
  }

  const auto pose = poseAt(clips()[clip], 0.0f, m_joints);

  return { pose.begin(), pose.end() };
}

glm::vec3 AnimationPlayer::startPosition(const std::size_t clip) const
{
  if (clip >= clips().size())
  {
    return m_basePosition;
  }

  const auto& first = clips()[clip];

  return m_basePosition + facing() * offsetAt(first, poseAt(first, 0.0f, m_joints), 0.0f);
}

void AnimationPlayer::applyPose(const float phase)
{
  const auto& clip = clips()[m_clip];

  const float wrapped = phase - std::floor(phase);

  const auto pose = poseAt(clip, wrapped, m_joints);

  // Through the contact solver rather than joint by joint, so a clip is held to
  // the same rule a transition is -- otherwise a clip would be the one place
  // the figure could still put a limb through another.
  //
  // Seven of the eight clips are untouched by it, at every phase: captured both
  // ways at eight phases each, the images are identical to the byte. The
  // exception is the bottom of the squat, and it is not a false positive -- the
  // arms that reach along the thighs there reach *into* them, 60 mm at the hand
  // and 38 mm at the forearm, on a thigh 72 mm thick. That was authored before
  // there was anything to notice it and looks like what it is: the forearms
  // disappear into the legs and the hands come back out at the knees. They now
  // lie along the thigh instead.
  //
  // ImGui's frame time rather than this clip's: the solver is measuring how
  // long since it last ran, and while a clip is playing that is once a frame,
  // not once a fixed step.
  m_contact.apply(pose, ImGui::GetIO().DeltaTime);

  m_human->setPosition(m_basePosition + facing() * offsetAt(clip, pose, wrapped));
}

glm::quat AnimationPlayer::facing() const
{
  // A clip's offset is written in the figure's own frame -- a squat sits back
  // over its heels, which is only "back" relative to the way it is facing --
  // but the model matrix is translate * rotate, so setPosition lands outside
  // the turntable's rotation and has to be turned to match.
  //
  // Straight up and down is the only offset that does not care, which is why
  // the run never showed this and the squat did: at the default view its 24 cm
  // of sit-back pointed at the camera instead of behind the figure, and moving
  // toward a camera that looks slightly down reads as rising. A side-on capture
  // is exactly the view that cannot show it -- there the error points into the
  // screen -- so check this one from the front.
  return m_human->getOrientationQuat();
}
