#ifndef VKE_RIGCLIPREADER_H
#define VKE_RIGCLIPREADER_H

#include "RiggedModelFile.h"
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// A scene's animations as clips of a rig. Free of the engine and the GPU, as RiggedModelFile.h is.

struct aiScene;

namespace vke {

  struct RigClipSource {
    const aiScene* scene;
    // Only appears in error messages
    const std::string& path;
    const std::unordered_map<std::string, uint32_t>& bonesByName;
    // Their rests are the file's, without the orientation
    const std::vector<RigBone>& bones;
    glm::quat orientation;
    // Finite and above 0
    float sampleRate;
  };

  // All but the shapeTracks (RigShapeReader.h). Appends what is not kept to warnings. Throws std::runtime_error for a
  // key that is not finite, and for a clip of a duration that is negative or not finite, or of more than maxClipSamples
  // samples.
  [[nodiscard]] std::vector<RigClip> readRigClips(const RigClipSource& source,
                                                  std::vector<std::string>& warnings);

} // namespace vke

#endif //VKE_RIGCLIPREADER_H
