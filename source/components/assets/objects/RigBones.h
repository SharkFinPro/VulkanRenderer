#ifndef VKE_RIGBONES_H
#define VKE_RIGBONES_H

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The bones and clips of a rigged model. Includes only glm and the standard library, so that an application can use
// them without Vulkan's headers (rigBones check).

namespace vke {

  // The most bones, which are the file's nodes, that a rigged model may have
  inline constexpr size_t maxRigBones = 256;

  // Samples a second that clips are read at unless another rate is asked for
  inline constexpr float defaultClipSampleRate = 30.0f;

  // The most samples a clip may have
  inline constexpr size_t maxClipSamples = 65536;

  // A bone relative to its parent: scaled, then rotated, then moved
  struct BoneTransform {
    glm::quat rotation { 1.0f, 0.0f, 0.0f, 0.0f };
    glm::vec3 translation { 0.0f };
    // Negative where the bone is mirrored
    float scale = 1.0f;

    [[nodiscard]] bool operator==(const BoneTransform&) const = default;
  };

  struct RigBone {
    // The node's, or one made of its place in the file, such as "nodes[3]", where it has none
    std::string name;
    // The parent's index, which is below the bone's own; -1 for the root
    int32_t parent = -1;
    BoneTransform rest;
  };

  struct RigClip {
    // The animation's, or one made of its place in the file, such as "clip0", where it has none
    std::string name;
    // In seconds
    float duration = 0.0f;
    // Samples a second: what was asked for, raised until a whole number of intervals fills the duration, so sample i is
    // at i / sampleRate and the last at duration. A clip shorter than an interval has two samples, and one of no
    // duration a single sample and the asked rate.
    float sampleRate = 0.0f;
    // One for every bone: every sample of the bone's whole local transform, which replaces its rest, or empty where no
    // channel of the clip moves the bone. Channels find their bone by its node's name. Neighboring rotations are in one
    // hemisphere, so they can be interpolated as they are. The root's include the orientation, as its rest does.
    std::vector<std::vector<BoneTransform>> tracks;
    // One for every shape key of the file's skin (SkinShapes::shapes): its weight at every sample, which replaces its
    // rest weight, or empty where the clip does not change it
    std::vector<std::vector<float>> shapeTracks;
  };

} // namespace vke

#endif //VKE_RIGBONES_H
