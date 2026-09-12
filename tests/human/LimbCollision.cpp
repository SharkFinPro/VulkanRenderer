#include "LimbCollision.h"
#include <source/components/assets/objects/Mesh.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/Skeleton.h>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace {

  // The bones that carry a capsule.
  //
  // The trunk is one rigid group: it never moves, and everything else is pushed
  // out of it. That is not a simplification of a solver that could do better --
  // it is the only reference the figure has. A spine that gave way when an arm
  // leaned on it would leave nothing standing still, and the pose asked for
  // would stop being recognisable.
  constexpr std::array TRUNK_JOINTS { "hips", "spine", "chest", "neck", "head" };

  // Each limb, root first. A correction to a segment may turn the joints above
  // it as far as the root and no further, so pushing a hand aside swings the
  // whole arm from the shoulder -- which is what an arm does -- rather than
  // folding the wrist back on itself.
  //
  // The arm stops at the wrist and the leg at the ankle, so neither the fingers
  // nor the toes carry a capsule. Their flesh is not lost: every vertex belongs
  // to the nearest collider at or above the bone that owns it, so the hand's is
  // measured into the wrist's capsule and the hand comes out 171 mm long rather
  // than the 89 mm of bare wrist.
  //
  // Going one further and giving the palm its own capsule looks like an
  // improvement and is not. A capsule takes its length from the bone's first
  // child, and the palm's is a finger -- which points across the hand, not down
  // it -- so the hand's 170 mm of length is measured as *girth*: the palm comes
  // out a 46 mm sphere, as thick as an upper arm, and the figure cannot bring
  // its hands within 9 cm of each other.
  constexpr std::array LIMB_JOINTS {
    std::array { "shoulder.L", "elbow.L", "wrist.L" },
    std::array { "shoulder.R", "elbow.R", "wrist.R" },
    std::array { "hip.L", "knee.L", "ankle.L" },
    std::array { "hip.R", "knee.R", "ankle.R" },
  };

  constexpr int TRUNK_GROUP = 0;

  // How thick a segment is taken to be: this fraction of its flesh lies inside
  // the capsule's cross-section.
  //
  // Calibrated rather than picked, and the ceiling is sharp. A capsule is round
  // and a limb tapers, so a single radius cannot both cover the elbow end of a
  // forearm and stay out of the wrist end; the higher this goes the more of the
  // skin is enclosed and the sooner two limbs are held apart, until it starts
  // reporting poses that are simply *touching*. Measured across the eleven
  // presets: 0.88 leaves every one of them clear, 0.90 reports Sit's hands
  // resting on its thighs, and 0.92 reports Arms crossed's lower forearm lying
  // on the belly. 0.90 with the allowance below covers both of those, which is
  // the better trade -- a hand resting on a thigh really does sink into it, and
  // 0.90 encloses 65% of the skin against 0.80's 48%.
  constexpr float RADIUS_PERCENTILE = 0.90f;

  // How far along the bone the flesh is taken to run. Not 0 and 1: a handful of
  // stray vertices at either end of a segment would stretch every capsule past
  // the joint it belongs to.
  constexpr float EXTENT_LOW = 0.02f;
  constexpr float EXTENT_HIGH = 0.98f;

  // Below this, a segment is round enough to be one capsule. Above it, three.
  constexpr float SPREAD_MINIMUM = 0.004f;

  // How far two limbs may overlap before they are pushed apart -- so they meet
  // and press rather than stopping dead a visible gap short of each other.
  //
  // The number is not a feel: it is what the authored poses need. The deepest
  // contact any of them holds is Sit's hands on its thighs at 14.5 mm, and a
  // pose that was drawn deliberately must not be corrected. That it also gives
  // flesh somewhere to go is the point of measuring it there -- 15 mm on a
  // 58 mm pair of forearms is a quarter of their thickness, which is about what
  // two arms pressed together actually give.
  constexpr float ALLOWANCE = 0.015f;

  // Passes per frame. The solve is a fixed point rather than a step, so this
  // bounds how deep a crossing can be undone in one frame and nothing else;
  // beyond about sixteen it converges and further passes change nothing.
  constexpr int ITERATIONS = 16;

  // How much of each pass's measured overlap to take out. Below 1 because
  // several contacts are resolved together and a limb pinned between two of
  // them would otherwise be thrown past both.
  constexpr float GAIN = 0.8f;

  // Caps on one joint's correction: per pass, and in total. The total is what
  // keeps a pose recognisable -- past about this much the limb is no longer
  // where it was asked to be in any useful sense, and holding a crossing open
  // is the lesser fault.
  constexpr float MAX_STEP = glm::radians(8.0f);
  constexpr float MAX_TOTAL = glm::radians(75.0f);

  // How quickly a correction that is no longer needed fades, and the ceiling on
  // how fast one may change at all. Both per second, so the figure behaves the
  // same at 30 fps and at 144.
  constexpr float RELAX_SECONDS = 0.12f;
  constexpr float MAX_RATE = glm::radians(720.0f);

  // A stall -- a resize, a breakpoint -- would otherwise fade the whole
  // correction in one step and drop the limbs back through each other.
  constexpr float MAX_DELTA_TIME = 0.1f;

  float rotationAngle(const glm::quat& rotation)
  {
    return 2.0f * std::acos(std::clamp(std::abs(rotation.w), 0.0f, 1.0f));
  }

  // The same rotation, turned no further than `limit`.
  glm::quat clampAngle(const glm::quat& rotation, const float limit)
  {
    if (rotationAngle(rotation) <= limit)
    {
      return rotation;
    }

    // Negated where necessary so the axis belongs to the short way round; a
    // quaternion and its negation are the same rotation but not the same pair
    // of axis and angle.
    const glm::quat shortest = rotation.w < 0.0f ? -rotation : rotation;
    const glm::vec3 axis { shortest.x, shortest.y, shortest.z };
    const float length = glm::length(axis);

    return length < 1e-9f ? glm::quat(1.0f, 0.0f, 0.0f, 0.0f)
                          : glm::angleAxis(limit, axis / length);
  }

  // The value below which `fraction` of the samples fall. Reorders `values`.
  float percentile(std::vector<float>& values, const float fraction)
  {
    if (values.empty())
    {
      return 0.0f;
    }

    const auto span = static_cast<float>(values.size() - 1);
    const auto index = static_cast<size_t>(fraction * span + 0.5f);

    std::nth_element(values.begin(), values.begin() + static_cast<long>(index), values.end());

    return values[index];
  }

  // Closest points between two segments -- Ericson, Real-Time Collision
  // Detection. Both degenerate cases matter here: the neck's capsule is 22 mm
  // long and rounds to a point next to a 400 mm shin.
  void closestPoints(const glm::vec3& a1, const glm::vec3& b1,
                     const glm::vec3& a2, const glm::vec3& b2,
                     glm::vec3& out1, glm::vec3& out2)
  {
    const glm::vec3 d1 = b1 - a1;
    const glm::vec3 d2 = b2 - a2;
    const glm::vec3 between = a1 - a2;

    const float length1 = glm::dot(d1, d1);
    const float length2 = glm::dot(d2, d2);
    const float projected2 = glm::dot(d2, between);

    float s = 0.0f;
    float t = 0.0f;

    if (length1 <= 1e-12f && length2 <= 1e-12f)
    {
      out1 = a1;
      out2 = a2;

      return;
    }

    if (length1 <= 1e-12f)
    {
      t = std::clamp(projected2 / length2, 0.0f, 1.0f);
    }
    else
    {
      const float projected1 = glm::dot(d1, between);

      if (length2 <= 1e-12f)
      {
        s = std::clamp(-projected1 / length1, 0.0f, 1.0f);
      }
      else
      {
        const float dot = glm::dot(d1, d2);
        const float denominator = length1 * length2 - dot * dot;

        s = denominator > 1e-12f
          ? std::clamp((dot * projected2 - projected1 * length2) / denominator, 0.0f, 1.0f)
          : 0.0f;

        t = (dot * s + projected2) / length2;

        if (t < 0.0f)
        {
          t = 0.0f;
          s = std::clamp(-projected1 / length1, 0.0f, 1.0f);
        }
        else if (t > 1.0f)
        {
          t = 1.0f;
          s = std::clamp((dot - projected1) / length1, 0.0f, 1.0f);
        }
      }
    }

    out1 = a1 + d1 * s;
    out2 = a2 + d2 * t;
  }

} // namespace

LimbCollision::LimbCollision(std::shared_ptr<vke::RenderObject> human)
  : m_human(std::move(human))
{
  // HUMAN_COLLISION=0 turns it off, for the same reason HUMAN_POSE exists: the
  // question this answers -- whether a pose is being corrected -- is asked by
  // capturing the same pose both ways and comparing, and that cannot be done
  // from a checkbox. On by default; the GUI still toggles it interactively.
  if (const char* setting = std::getenv("HUMAN_COLLISION");
      setting && std::string_view(setting) == "0")
  {
    m_enabled = false;
  }

  const auto model = m_human ? m_human->getModel() : nullptr;

  m_skeleton = model ? model->getSkeleton() : nullptr;

  if (!m_skeleton || m_skeleton->getBoneCount() == 0)
  {
    return;
  }

  const size_t bones = m_skeleton->getBoneCount();

  m_correction.assign(bones, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  m_previous.assign(bones, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  m_requested.assign(bones, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  m_delta.assign(bones, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  m_globalRotation.assign(bones, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  m_globalPosition.assign(bones, glm::vec3(0.0f));
  m_restTranslation.reserve(bones);

  for (const auto& bone : m_skeleton->getBones())
  {
    m_restTranslation.emplace_back(bone.restLocal[3]);
  }

  buildBody();
  buildPairs();
}

void LimbCollision::buildBody()
{
  const auto& bones = m_skeleton->getBones();

  m_group.assign(bones.size(), -1);
  m_chain.assign(bones.size(), {});

  for (const char* joint : TRUNK_JOINTS)
  {
    if (const int index = m_skeleton->findBone(joint); index >= 0)
    {
      m_group[index] = TRUNK_GROUP;
    }
  }

  for (size_t limb = 0; limb < LIMB_JOINTS.size(); limb++)
  {
    std::vector<int> chain;

    for (const char* joint : LIMB_JOINTS[limb])
    {
      const int index = m_skeleton->findBone(joint);

      if (index < 0)
      {
        continue;
      }

      m_group[index] = static_cast<int>(limb) + 1;

      chain.push_back(index);

      // Root first, down to and including this joint -- exactly the joints a
      // correction to this segment may turn.
      m_chain[index] = chain;
    }
  }

  // Every vertex to the nearest collider at or above the bone that owns it, so
  // no flesh is left unmodelled between one capsule and the next: the fingers
  // become part of the hand, the toes part of the foot, the collarbone part of
  // the chest.
  std::vector<int> owner(bones.size(), -1);

  for (size_t i = 0; i < bones.size(); i++)
  {
    int walk = static_cast<int>(i);

    while (walk >= 0 && m_group[walk] < 0)
    {
      walk = bones[walk].parentIndex;
    }

    owner[i] = walk;
  }

  // Measured in each bone's own space, which is the space the capsules are
  // stored in and the space the skinning itself works in -- so the body model
  // agrees with what is drawn rather than approximating it.
  std::vector<std::vector<glm::vec3>> flesh(bones.size());

  for (const auto& mesh : m_human->getModel()->getMeshes())
  {
    for (const auto& vertex : mesh->getVertices())
    {
      int dominant = -1;
      float heaviest = 0.0f;

      for (int influence = 0; influence < 4; influence++)
      {
        if (vertex.boneWeights[influence] > heaviest)
        {
          heaviest = vertex.boneWeights[influence];
          dominant = static_cast<int>(vertex.boneIds[influence]);
        }
      }

      if (dominant < 0 || dominant >= static_cast<int>(bones.size()))
      {
        continue;
      }

      const int collider = owner[dominant];

      if (collider < 0)
      {
        continue;
      }

      flesh[collider].emplace_back(bones[collider].inverseBind * glm::vec4(vertex.pos, 1.0f));
    }
  }

  std::vector<float> scratch;

  for (size_t bone = 0; bone < bones.size(); bone++)
  {
    if (m_group[bone] < 0 || flesh[bone].empty())
    {
      continue;
    }

    // Down the bone: towards its first child, which for every chain here is the
    // next joint along. A bone with no child left in the skeleton -- a leaf
    // whose tip carried no weights and so was never loaded -- follows the
    // direction it arrived from instead.
    glm::vec3 down { 0.0f, -1.0f, 0.0f };

    for (size_t child = bone + 1; child < bones.size(); child++)
    {
      if (bones[child].parentIndex == static_cast<int>(bone))
      {
        down = glm::vec3(bones[child].restLocal[3]);

        break;
      }
    }

    if (glm::length(down) < 1e-6f)
    {
      down = { 0.0f, -1.0f, 0.0f };
    }

    const glm::vec3 axis = glm::normalize(down);

    // Any two directions across the bone. Which two does not matter: the pair
    // of half-extents below is measured on whatever they turn out to be, and
    // the wider of the two becomes the direction the capsules spread along.
    glm::vec3 across = std::abs(axis.x) < 0.9f ? glm::vec3(1.0f, 0.0f, 0.0f)
                                               : glm::vec3(0.0f, 0.0f, 1.0f);
    across = glm::normalize(across - axis * glm::dot(across, axis));

    const glm::vec3 other = glm::cross(axis, across);

    scratch.clear();
    for (const auto& point : flesh[bone]) { scratch.push_back(glm::dot(point, axis)); }
    const float low = percentile(scratch, EXTENT_LOW);
    const float high = percentile(scratch, EXTENT_HIGH);

    scratch.clear();
    for (const auto& point : flesh[bone])
    {
      scratch.push_back(std::abs(glm::dot(point - axis * glm::dot(point, axis), across)));
    }
    const float halfAcross = percentile(scratch, RADIUS_PERCENTILE);

    scratch.clear();
    for (const auto& point : flesh[bone])
    {
      scratch.push_back(std::abs(glm::dot(point - axis * glm::dot(point, axis), other)));
    }
    const float halfOther = percentile(scratch, RADIUS_PERCENTILE);

    const float radius = std::min(halfAcross, halfOther);
    const float spread = std::max(halfAcross, halfOther) - radius;
    const glm::vec3 spreadAxis = halfAcross > halfOther ? across : other;

    const glm::vec3 startPoint = axis * low;
    const glm::vec3 endPoint = axis * high;

    if (spread < SPREAD_MINIMUM)
    {
      m_capsules.push_back({ static_cast<int>(bone), startPoint, endPoint, radius });

      continue;
    }

    for (const int side : { -1, 0, 1 })
    {
      const glm::vec3 offset = spreadAxis * spread * static_cast<float>(side);

      m_capsules.push_back({ static_cast<int>(bone), startPoint + offset, endPoint + offset, radius });
    }
  }
}

void LimbCollision::buildPairs()
{
  for (size_t first = 0; first < m_capsules.size(); first++)
  {
    for (size_t second = first + 1; second < m_capsules.size(); second++)
    {
      const int boneFirst = m_capsules[first].bone;
      const int boneSecond = m_capsules[second].bone;

      if (boneFirst == boneSecond)
      {
        continue;
      }

      // Two segments of the same limb overlap at the joint between them by
      // construction, and the trunk overlaps itself all the way up.
      if (m_group[boneFirst] == m_group[boneSecond])
      {
        continue;
      }

      // A limb's root segment lives *inside* the trunk -- the head of the femur
      // is well inside the pelvis and the head of the humerus inside the
      // shoulder. Measured on the bind pose, the thigh is 95 mm into the hips
      // capsule and the upper arm 14 mm into the chest, and no amount of
      // pushing will fix that because it is anatomy. So the pair is not tested.
      // What the trunk does stop is everything below the root: a forearm swung
      // into the ribs, a shin driven into the belly.
      const bool rootFirst = !m_chain[boneFirst].empty() && m_chain[boneFirst].front() == boneFirst;
      const bool rootSecond = !m_chain[boneSecond].empty() && m_chain[boneSecond].front() == boneSecond;

      if ((m_group[boneFirst] == TRUNK_GROUP && rootSecond) ||
          (m_group[boneSecond] == TRUNK_GROUP && rootFirst))
      {
        continue;
      }

      const auto existing = std::ranges::find_if(m_bonePairs, [&](const BonePair& pair) {
        return pair.first == boneFirst && pair.second == boneSecond;
      });

      if (existing == m_bonePairs.end())
      {
        m_bonePairs.push_back({ boneFirst, boneSecond, {{ static_cast<int>(first), static_cast<int>(second) }} });
      }
      else
      {
        existing->capsules.emplace_back(static_cast<int>(first), static_cast<int>(second));
      }
    }
  }
}

void LimbCollision::runForwardKinematics() const
{
  const auto& bones = m_skeleton->getBones();

  for (size_t i = 0; i < bones.size(); i++)
  {
    const glm::quat local = m_correction[i] * m_requested[i];
    const int parent = bones[i].parentIndex;

    if (parent < 0)
    {
      m_globalRotation[i] = local;
      m_globalPosition[i] = m_restTranslation[i];

      continue;
    }

    m_globalRotation[i] = m_globalRotation[parent] * local;
    m_globalPosition[i] = m_globalPosition[parent] + m_globalRotation[parent] * m_restTranslation[i];
  }
}

void LimbCollision::findContacts() const
{
  m_contacts.clear();

  for (const auto& pair : m_bonePairs)
  {
    Contact deepest;

    for (const auto& [first, second] : pair.capsules)
    {
      const Capsule& one = m_capsules[first];
      const Capsule& two = m_capsules[second];

      const glm::vec3 a1 = m_globalPosition[one.bone] + m_globalRotation[one.bone] * one.a;
      const glm::vec3 b1 = m_globalPosition[one.bone] + m_globalRotation[one.bone] * one.b;
      const glm::vec3 a2 = m_globalPosition[two.bone] + m_globalRotation[two.bone] * two.a;
      const glm::vec3 b2 = m_globalPosition[two.bone] + m_globalRotation[two.bone] * two.b;

      glm::vec3 point1;
      glm::vec3 point2;
      closestPoints(a1, b1, a2, b2, point1, point2);

      const glm::vec3 between = point1 - point2;
      const float distance = glm::length(between);
      const float depth = one.radius + two.radius - ALLOWANCE - distance;

      if (depth <= deepest.depth)
      {
        continue;
      }

      // Straight down the line between the closest points, except when the two
      // segments actually meet and there is no such line. Carrying the
      // correction between frames is what keeps that from happening -- the
      // limbs are held apart before they can reach it -- but a pose written
      // outright can still land there, and the bones' own origins give a
      // direction where the contact points do not.
      glm::vec3 normal = m_globalPosition[one.bone] - m_globalPosition[two.bone];

      if (distance > 1e-6f)
      {
        normal = between / distance;
      }
      else if (glm::length(normal) > 1e-6f)
      {
        normal = glm::normalize(normal);
      }
      else
      {
        normal = { 0.0f, 1.0f, 0.0f };
      }

      deepest = { pair.first, pair.second, point1, point2, normal, depth };
    }

    if (deepest.depth > 0.0f)
    {
      m_contacts.push_back(deepest);
    }
  }
}

void LimbCollision::pushOut(const std::vector<int>& chain,
                            const glm::vec3 point,
                            const glm::vec3 push) const
{
  float total = 0.0f;

  for (const int joint : chain)
  {
    total += glm::length(point - m_globalPosition[joint]);
  }

  if (total < 1e-6f)
  {
    return;
  }

  for (const int joint : chain)
  {
    const glm::vec3 lever = point - m_globalPosition[joint];
    const float reach = glm::length(lever);

    if (reach < 1e-4f)
    {
      continue;
    }

    // Shared out by lever arm, so the joint that can produce the displacement
    // with the least rotation does most of it. Split evenly instead and the
    // wrist -- with a tenth of the shoulder's reach -- has to turn ten times as
    // far for its share, which is how a pushed hand ends up snapping over
    // rather than the arm swinging aside.
    const glm::vec3 want = push * (reach / total);

    // A rotation moves a point across its lever and never along it, so only the
    // part of the push perpendicular to the lever is achievable here. What is
    // left over is not lost: the other joints in the chain see the same point
    // from a different direction, and the next pass measures what remains.
    const glm::vec3 perpendicular = want - lever * (glm::dot(want, lever) / (reach * reach));
    const glm::vec3 axis = glm::cross(lever, perpendicular);
    const float axisLength = glm::length(axis);

    if (axisLength < 1e-9f)
    {
      continue;
    }

    const float angle = std::min(glm::length(perpendicular) / reach, MAX_STEP);

    if (angle < 1e-6f)
    {
      continue;
    }

    m_delta[joint] = glm::angleAxis(angle, axis / axisLength) * m_delta[joint];
  }
}

void LimbCollision::apply(const JointAngles& pose, const float deltaTime)
{
  if (!m_skeleton)
  {
    for (const auto& [joint, euler] : pose)
    {
      m_human->setJointRotationEuler(joint, euler);
    }

    return;
  }

  const auto& bones = m_skeleton->getBones();
  constexpr glm::quat none { 1.0f, 0.0f, 0.0f, 0.0f };

  for (size_t i = 0; i < bones.size(); i++)
  {
    const auto found = pose.find(bones[i].name);

    m_requested[i] = found == pose.end() ? none : glm::quat(glm::radians(found->second));
  }

  m_contactCount = 0;
  m_deepest = 0.0f;

  if (m_enabled && !m_bonePairs.empty())
  {
    const float step = std::clamp(deltaTime, 0.0f, MAX_DELTA_TIME);

    m_previous = m_correction;

    // Last frame's correction, faded. Starting from it rather than from the
    // pose as asked for is the whole of what makes contact behave like contact.
    // Solved fresh each frame, the push direction is whatever the closest points
    // happen to say, and once two limbs have been driven right through each
    // other that is a coin toss -- measured on the move into Arms crossed, the
    // forearms' axes meet exactly, and the pair separates one way on one frame
    // and the other way on the next: a 73 mm flick, twice. Carried forward, the
    // query never sees a crossed pair at all, because the limbs were already
    // being held apart when they met. Which side each went is then decided once,
    // on the frame they touched, and it stays decided.
    const float fade = std::exp(-step / RELAX_SECONDS);

    for (auto& correction : m_correction)
    {
      correction = glm::slerp(none, correction, fade);
    }

    for (int iteration = 0; iteration < ITERATIONS; iteration++)
    {
      runForwardKinematics();
      findContacts();

      if (iteration == 0)
      {
        m_contactCount = static_cast<int>(m_contacts.size());

        for (const auto& contact : m_contacts)
        {
          m_deepest = std::max(m_deepest, contact.depth);
        }
      }

      if (m_contacts.empty())
      {
        break;
      }

      std::ranges::fill(m_delta, none);

      for (const auto& contact : m_contacts)
      {
        const auto& chainFirst = m_chain[contact.first];
        const auto& chainSecond = m_chain[contact.second];

        // Half each between two limbs, and all of it on the limb when the other
        // side is the trunk.
        const float share = !chainFirst.empty() && !chainSecond.empty() ? 0.5f : 1.0f;
        const float move = contact.depth * share * GAIN;

        if (!chainFirst.empty())
        {
          pushOut(chainFirst, contact.pointFirst, contact.normal * move);
        }

        if (!chainSecond.empty())
        {
          pushOut(chainSecond, contact.pointSecond, -contact.normal * move);
        }
      }

      bool moved = false;

      for (size_t i = 0; i < bones.size(); i++)
      {
        if (rotationAngle(m_delta[i]) < 1e-6f)
        {
          continue;
        }

        moved = true;

        // The push was measured in model space; a joint's correction sits in
        // its parent's, which is where its own rotation lives.
        const int parent = bones[i].parentIndex;
        const glm::quat frame = parent < 0 ? none : m_globalRotation[parent];

        m_correction[i] = clampAngle(glm::conjugate(frame) * m_delta[i] * frame * m_correction[i],
                                     MAX_TOTAL);
      }

      if (!moved)
      {
        break;
      }
    }

    // However suddenly the contacts change, the correction may only turn so
    // fast. A contact that ends abruptly otherwise releases the whole thing on
    // one frame, and an arm that was being held aside snaps back through the
    // space it was being kept out of.
    const float limit = MAX_RATE * step;

    for (size_t i = 0; i < bones.size(); i++)
    {
      const glm::quat change = m_correction[i] * glm::conjugate(m_previous[i]);

      if (rotationAngle(change) > limit)
      {
        m_correction[i] = clampAngle(change, limit) * m_previous[i];
      }
    }
  }
  else
  {
    std::ranges::fill(m_correction, none);
  }

  for (size_t i = 0; i < bones.size(); i++)
  {
    m_human->setJointRotation(bones[i].name, m_correction[i] * m_requested[i]);
  }
}

bool LimbCollision::drawGui()
{
  if (m_bonePairs.empty())
  {
    return false;
  }

  const bool changed = ImGui::Checkbox("Limb collision", &m_enabled);

  if (ImGui::IsItemHovered())
  {
    ImGui::SetTooltip("%zu capsules over %zu segment pairs.\n"
                      "Limbs are held out of each other and out of the trunk,\n"
                      "overlapping by at most %.0f mm.",
                      m_capsules.size(), m_bonePairs.size(), ALLOWANCE * 1000.0f);
  }

  // Only while something is actually being held apart: a line reading "0
  // contacts" on every frame of every pose is a line nobody reads.
  if (m_enabled && m_contactCount > 0)
  {
    ImGui::SameLine();
    ImGui::Text("(%d holding, %.0f mm)", m_contactCount, m_deepest * 1000.0f);
  }

  return changed;
}
