#include "RigClipReader.h"
#include <assimp/scene.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  // glTF's times are float seconds turned into float ticks, so a key may miss a sample's time by a little: a fraction
  // of a sample interval, or of the time itself, which counts late in a long clip
  constexpr double s_timeTolerance = 1e-3;
  constexpr double s_timeRounding = 4.0 * std::numeric_limits<float>::epsilon();
  // How far a scale's axes may be from equally long, relative to their length
  constexpr double s_scaleTolerance = 1e-3;
  // Assimp's 0 for a file that does not say
  constexpr double s_defaultTicksPerSecond = 25.0;

  struct Timeline {
    double ticksPerSecond = 0.0;
    double durationTicks = 0.0;
    double duration = 0.0;
    size_t intervals = 0;
    double toleranceTicks = 0.0;
  };

  struct BoneChannel {
    const aiNodeAnim* keys = nullptr;
    // The rotation key is not the file's, whose node has no rotation
    bool unturned = false;
  };

  // A quaternion is kept as x, y, z, w, which is what a cubic spline interpolates
  [[nodiscard]] glm::dvec4 keyValue(const aiQuatKey& key)
  {
    return { key.mValue.x, key.mValue.y, key.mValue.z, key.mValue.w };
  }

  [[nodiscard]] glm::dvec3 keyValue(const aiVectorKey& key)
  {
    return { key.mValue.x, key.mValue.y, key.mValue.z };
  }

  [[nodiscard]] glm::dquat toQuat(const glm::dvec4 value)
  {
    return glm::normalize(glm::dquat(value.w, value.x, value.y, value.z));
  }

  [[nodiscard]] glm::dvec3 mixKeys(const glm::dvec3 a,
                                   const glm::dvec3 b,
                                   const double u)
  {
    return glm::mix(a, b, u);
  }

  [[nodiscard]] glm::dvec4 mixKeys(const glm::dvec4 a,
                                   const glm::dvec4 b,
                                   const double u)
  {
    const glm::dquat turn = glm::slerp(toQuat(a), toQuat(b), u);

    return { turn.x, turn.y, turn.z, turn.w };
  }

  // The value at a tick of a channel's keys, of which there is at least one
  template <typename Key>
  [[nodiscard]] auto sampleKeys(const Key* keys,
                                const size_t count,
                                const double tick,
                                const Timeline& timeline)
  {
    // A cubic spline's key is three with one time: the in-tangent, the value and the out-tangent
    const bool cubic = count % 3 == 0 && keys[0].mInterpolation == aiAnimInterpolation_Cubic_Spline;
    const size_t stride = cubic ? 3 : 1;
    const size_t value = cubic ? 1 : 0;

    const double reach = tick + std::max(timeline.toleranceTicks, tick * s_timeRounding);
    const Key* after = std::upper_bound(keys, keys + count, reach,
                                        [](const double time, const Key& key) { return time < key.mTime; });
    const size_t reached = static_cast<size_t>(after - keys) / stride;

    if (reached == 0)
    {
      return keyValue(keys[value]);
    }

    const size_t start = (reached - 1) * stride;
    const Key& from = keys[start];

    if (reached == count / stride || (!cubic && from.mInterpolation == aiAnimInterpolation_Step))
    {
      return keyValue(keys[start + value]);
    }

    const double ticks = keys[start + stride].mTime - from.mTime;
    const double u = ticks > 0.0 ? std::clamp((tick - from.mTime) / ticks, 0.0, 1.0) : 0.0;

    if (!cubic)
    {
      return mixKeys(keyValue(from), keyValue(keys[start + 1]), u);
    }

    // glTF's Hermite spline, whose tangents are per second
    const double seconds = ticks / timeline.ticksPerSecond;
    const double u2 = u * u;
    const double u3 = u2 * u;

    return keyValue(keys[start + 1]) * (2.0 * u3 - 3.0 * u2 + 1.0) +
           keyValue(keys[start + 2]) * (seconds * (u3 - 2.0 * u2 + u)) +
           keyValue(keys[start + 4]) * (-2.0 * u3 + 3.0 * u2) +
           keyValue(keys[start + 3]) * (seconds * (u3 - u2));
  }

  // The one sign that a scale's axes are given
  [[nodiscard]] double mirrorSign(const glm::dvec3 scale)
  {
    return scale.x * scale.y * scale.z < 0.0 ? -1.0 : 1.0;
  }

  // The proper rotation that is left of a scale's signs once mirrorSign is taken for all three axes
  [[nodiscard]] glm::dquat mirrorTurn(const glm::dvec3 scale)
  {
    const double sign = mirrorSign(scale);
    glm::dvec3 axes(1.0);
    int zero = -1;

    for (int i = 0; i < 3; ++i)
    {
      axes[i] = scale[i] < 0.0 ? -sign : sign;

      if (scale[i] == 0.0)
      {
        axes[i] = 1.0;
        zero = i;
      }
    }

    // A flat axis takes whichever sign leaves no mirror
    if (zero >= 0 && axes.x * axes.y * axes.z < 0.0)
    {
      axes[zero] = -1.0;
    }

    if (axes == glm::dvec3(1.0))
    {
      return { 1.0, 0.0, 0.0, 0.0 };
    }

    // Two axes are turned around: a half turn about the third
    return { 0.0, axes.x > 0.0 ? 1.0 : 0.0, axes.y > 0.0 ? 1.0 : 0.0, axes.z > 0.0 ? 1.0 : 0.0 };
  }

  // For a node without a rotation Assimp makes a key of the node's matrix, in which the turn that a mirror leaves, or
  // whatever a flat matrix gives, is included already. The file's own half turn can give the same matrix; the scale's
  // signs tell them apart, unless the clip changes those of the node's scale.
  [[nodiscard]] bool isUnturned(const aiNodeAnim& channel,
                                const aiNode& node)
  {
    const aiMatrix4x4& m = node.mTransformation;
    const bool diagonal = m.a2 == 0.0f && m.a3 == 0.0f && m.b1 == 0.0f && m.b3 == 0.0f && m.c1 == 0.0f && m.c2 == 0.0f;

    if (!diagonal || channel.mNumRotationKeys != 1)
    {
      return false;
    }

    aiVector3D scaling;
    aiQuaternion rotation;
    aiVector3D position;
    m.Decompose(scaling, rotation, position);

    if (!(channel.mRotationKeys[0].mValue == rotation))
    {
      return false;
    }

    const glm::dvec3 scale(m.a1, m.b2, m.c3);

    return scale.x * scale.y * scale.z == 0.0 ||
           std::any_of(channel.mScalingKeys, channel.mScalingKeys + channel.mNumScalingKeys,
                       [&scale](const aiVectorKey& key) { return mirrorTurn(keyValue(key)) == mirrorTurn(scale); });
  }

  // Agrees with how a node's matrix is taken apart in RiggedModelFile.cpp. Sets uneven where the scale is not uniform.
  [[nodiscard]] vke::BoneTransform sampleBone(const BoneChannel& boneChannel,
                                              const vke::BoneTransform& rest,
                                              const double tick,
                                              const Timeline& timeline,
                                              bool& uneven)
  {
    const aiNodeAnim& channel = *boneChannel.keys;
    const glm::dvec3 translation = channel.mNumPositionKeys > 0
      ? sampleKeys(channel.mPositionKeys, channel.mNumPositionKeys, tick, timeline)
      : glm::dvec3(rest.translation);
    const glm::dvec3 scale = channel.mNumScalingKeys > 0
      ? sampleKeys(channel.mScalingKeys, channel.mNumScalingKeys, tick, timeline)
      : glm::dvec3(rest.scale);
    const glm::dvec3 lengths = glm::abs(scale);
    const double length = (lengths.x + lengths.y + lengths.z) / 3.0;
    const glm::dvec3 stretch = glm::abs(lengths - length);
    glm::dquat rotation(rest.rotation);

    if (boneChannel.unturned)
    {
      rotation = mirrorTurn(scale);
    }
    else if (channel.mNumRotationKeys > 0)
    {
      rotation = toQuat(sampleKeys(channel.mRotationKeys, channel.mNumRotationKeys, tick, timeline)) *
                 mirrorTurn(scale);
    }

    uneven = uneven || std::max({ stretch.x, stretch.y, stretch.z }) > s_scaleTolerance * length;

    return {
      .rotation = glm::quat(rotation),
      .translation = glm::vec3(translation),
      .scale = static_cast<float>(mirrorSign(scale) * length)
    };
  }

  [[nodiscard]] std::vector<vke::BoneTransform> sampleTrack(const vke::RigClipSource& source,
                                                            const BoneChannel& channel,
                                                            const uint32_t bone,
                                                            const Timeline& timeline,
                                                            bool& uneven)
  {
    std::vector<vke::BoneTransform> track(timeline.intervals + 1);

    for (size_t i = 0; i < track.size(); ++i)
    {
      // The last is exactly at the end
      const double tick = timeline.intervals > 0
        ? timeline.durationTicks * (static_cast<double>(i) / static_cast<double>(timeline.intervals))
        : 0.0;
      vke::BoneTransform& sample = track[i];
      sample = sampleBone(channel, source.bones[bone].rest, tick, timeline, uneven);

      if (source.bones[bone].parent < 0)
      {
        sample.rotation = source.orientation * sample.rotation;
        sample.translation = source.orientation * sample.translation;
      }

      if (i > 0 && glm::dot(sample.rotation, track[i - 1].rotation) < 0.0f)
      {
        sample.rotation = -sample.rotation;
      }
    }

    return track;
  }

  template <typename Key>
  [[nodiscard]] bool areFinite(const Key* keys,
                               const size_t count)
  {
    return std::all_of(keys, keys + count, [](const Key& key) {
      const auto value = keyValue(key);
      bool finite = std::isfinite(key.mTime);

      for (int i = 0; i < value.length(); ++i)
      {
        finite = finite && std::isfinite(value[i]);
      }

      return finite;
    });
  }

  void warnOnce(std::vector<std::string>& warnings,
                const std::string& warning)
  {
    if (std::ranges::find(warnings, warning) == warnings.end())
    {
      warnings.push_back(warning);
    }
  }

  // The channel of each bone, without keys where the animation has none
  [[nodiscard]] std::vector<BoneChannel> channelsOfBones(const vke::RigClipSource& source,
                                                         const aiAnimation& animation,
                                                         const std::string& prefix,
                                                         std::vector<std::string>& warnings)
  {
    std::vector<BoneChannel> channels(source.bones.size());

    for (unsigned int i = 0; i < animation.mNumChannels; ++i)
    {
      const aiNodeAnim* channel = animation.mChannels[i];

      if (!areFinite(channel->mPositionKeys, channel->mNumPositionKeys) ||
          !areFinite(channel->mRotationKeys, channel->mNumRotationKeys) ||
          !areFinite(channel->mScalingKeys, channel->mNumScalingKeys))
      {
        throw std::runtime_error("Model has an animation key that is not finite: " + source.path);
      }

      const std::string node = channel->mNodeName.C_Str();
      const auto found = source.bonesByName.find(node);

      if (found == source.bonesByName.end())
      {
        warnOnce(warnings, prefix + "\"" + node + "\" is no node of the scene, its channel is skipped");
      }
      else if (channels[found->second].keys)
      {
        warnOnce(warnings, prefix + "several channels move \"" + node + "\": one is kept");
      }
      else
      {
        // The first of its name, as bonesByName has it
        const aiNode* target = source.scene->mRootNode->FindNode(channel->mNodeName);
        channels[found->second].keys = channel;
        channels[found->second].unturned = target && isUnturned(*channel, *target);
      }
    }

    return channels;
  }

  // Checked before anything is allocated for the samples
  [[nodiscard]] Timeline readTimeline(const vke::RigClipSource& source,
                                      const aiAnimation& animation,
                                      const std::string& name)
  {
    Timeline timeline;
    timeline.ticksPerSecond = animation.mTicksPerSecond > 0.0 ? animation.mTicksPerSecond : s_defaultTicksPerSecond;
    timeline.durationTicks = animation.mDuration;
    timeline.duration = animation.mDuration / timeline.ticksPerSecond;
    const std::string where = "clip \"" + name + "\" in " + source.path;

    if (!std::isfinite(timeline.duration) || timeline.duration < 0.0)
    {
      throw std::runtime_error("Model has an animation whose duration is negative or not finite: " + where);
    }

    const double exact = timeline.duration * source.sampleRate;
    const double intervals = timeline.duration > 0.0
      ? std::max(1.0, std::ceil(exact - std::max(s_timeTolerance, exact * s_timeRounding)))
      : 0.0;

    if (intervals + 1.0 > static_cast<double>(vke::maxClipSamples))
    {
      throw std::runtime_error("Model has an animation of more than " + std::to_string(vke::maxClipSamples) +
                               " samples: " + where);
    }

    timeline.intervals = static_cast<size_t>(intervals);
    const double intervalTicks = timeline.intervals > 0
      ? timeline.durationTicks / intervals
      : timeline.ticksPerSecond / source.sampleRate;
    timeline.toleranceTicks = s_timeTolerance * intervalTicks;

    return timeline;
  }

  [[nodiscard]] vke::RigClip readClip(const vke::RigClipSource& source,
                                      const unsigned int index,
                                      std::vector<std::string>& warnings)
  {
    const aiAnimation& animation = *source.scene->mAnimations[index];

    vke::RigClip clip;
    clip.name = animation.mName.length > 0 ? std::string(animation.mName.C_Str()) : "clip" + std::to_string(index);

    const Timeline timeline = readTimeline(source, animation, clip.name);
    clip.duration = static_cast<float>(timeline.duration);
    clip.sampleRate = timeline.intervals > 0
      ? static_cast<float>(static_cast<double>(timeline.intervals) / timeline.duration)
      : source.sampleRate;

    const std::string prefix = "clip \"" + clip.name + "\": ";

    if (animation.mNumMorphMeshChannels > 0)
    {
      warnings.push_back(prefix + "morph weights are skipped");
    }

    const auto channels = channelsOfBones(source, animation, prefix, warnings);
    clip.tracks.resize(source.bones.size());

    for (uint32_t bone = 0; bone < channels.size(); ++bone)
    {
      if (!channels[bone].keys)
      {
        continue;
      }

      bool uneven = false;
      clip.tracks[bone] = sampleTrack(source, channels[bone], bone, timeline, uneven);

      if (uneven)
      {
        warnings.push_back(prefix + "bone \"" + source.bones[bone].name + "\" has non-uniform scale, which is dropped");
      }
    }

    return clip;
  }

} // namespace

namespace vke {

  std::vector<RigClip> readRigClips(const RigClipSource& source,
                                    std::vector<std::string>& warnings)
  {
    std::vector<RigClip> clips;

    for (unsigned int i = 0; i < source.scene->mNumAnimations; ++i)
    {
      clips.push_back(readClip(source, i, warnings));
    }

    return clips;
  }

} // namespace vke
