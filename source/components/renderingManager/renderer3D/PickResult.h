#ifndef VKE_PICKRESULT_H
#define VKE_PICKRESULT_H

#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>

namespace vke {

  class RenderObject;
  class RiggedObject;
  class VolumeSurface;

  struct PickResult {
    // Exactly one of renderObject, riggedObject and volumeSurface is set.
    std::shared_ptr<RenderObject> renderObject;

    std::shared_ptr<RiggedObject> riggedObject;

    std::shared_ptr<VolumeSurface> volumeSurface;

    // Triangle number within the object's draw (indices 3n to 3n + 2 of Model::getIndices, since a model is one draw). It
    // is the model's own even where a coarser level of detail of it is on screen, and always while level is 0. Where it
    // is not, the number is of another, coarser list of triangles: it must not be looked up in Model::getIndices.
    // For a volume surface it is the triangle within one chunk's mesh, which is internal and has no stable meaning, and
    // for a rigged object within one of its parts, likewise.
    uint32_t triangleIndex;

    glm::vec3 worldPosition;

    // 0..1 depth the picking pass wrote at the pixel.
    float depth;

    // The level of detail the triangle is of: 0 for the model itself, which it is whenever the GPU holds that. Else
    // the finest one it holds, while device memory is short or AssetManager::setFinestModelLod keeps finer ones out.
    // An application that needs the model's own triangles of an object pins its model (AssetManager::pinModel). Of a
    // rig's skin it is the one it is drawn at, which only LevelOfDetail can keep at 0, for all objects.
    uint32_t level = 0;
  };

} // namespace vke

#endif //VKE_PICKRESULT_H
