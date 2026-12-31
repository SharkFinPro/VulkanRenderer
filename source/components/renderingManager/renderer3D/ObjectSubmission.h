#ifndef VKE_OBJECTSUBMISSION_H
#define VKE_OBJECTSUBMISSION_H

#include "PipelineParameters.h"
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "components/renderingManager/ViewMask.h"

namespace vke {

  class RenderObject;

  // One submission of Renderer3D::renderObjects; the fields mean what renderObject's arguments of the same names do
  struct ObjectSubmission {
    // Not owned; one that a std::shared_ptr owns, as those of AssetManager::loadRenderObject are
    RenderObject* object = nullptr;
    PipelineType pipelineType = PipelineType::object;
    ViewMask viewMask;
    // As renderPickableObject; a mousePicked flag implies it
    bool pickable = false;
    bool* mousePicked = nullptr;
    // Null for the pipeline's defaults; read during the call only
    const PipelineParameters* parameters = nullptr;
  };

  static_assert(sizeof(void*) != 8 || sizeof(ObjectSubmission) <= 40);

} // namespace vke

#endif //VKE_OBJECTSUBMISSION_H
