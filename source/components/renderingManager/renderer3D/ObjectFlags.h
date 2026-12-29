#ifndef VKE_OBJECTFLAGS_H
#define VKE_OBJECTFLAGS_H

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <cstdint>

// The per-object bits the shaders read, with no Vulkan so a headless check can compare them with the shaders
// (tests/objectFlags)

namespace vke {

  // ObjectData::flags (objectMirroredFlag in shaders/common/SceneData.glsl): the model matrix mirrors the object. Set for
  // two-sided objects only, whose shaders tell the sides apart by their winding.
  inline constexpr uint32_t s_objectMirroredFlag = 1u;

  // MeshInfo::flags (meshTwoSidedFlag in shaders/rayTracing/HitGeometry.glsl)
  inline constexpr uint32_t s_meshTwoSidedFlag = 1u;

  // ObjectData::flags bit (AlphaCutout::cullsBack): a one-sided object with an alpha cutoff, whose back faces the passes that otherwise draw
  // both sides (picking and the outline mask, shared with the textured plane) discard, or they would show through holes
  inline constexpr uint32_t s_objectCullBackFlag = 2u;

  // ObjectData::flags of an object drawn with this model matrix
  [[nodiscard]] inline uint32_t objectFlags(const glm::mat4& model,
                                            const bool twoSided)
  {
    return twoSided && glm::determinant(glm::mat3(model)) < 0.0f ? s_objectMirroredFlag : 0u;
  }

} // namespace vke

#endif //VKE_OBJECTFLAGS_H
