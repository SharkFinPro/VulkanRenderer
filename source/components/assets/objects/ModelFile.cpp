#include "ModelFile.h"
#include "ModelImport.h"
#include "utilities/UvDensity.h"
#include <utility>

namespace vke {

  ModelMeasures measureModelGeometry(const ModelGeometry& geometry)
  {
    ModelMeasures measures;

    for (const Vertex& vertex : geometry.vertices)
    {
      measures.bounds.expand(vertex.pos);
    }

    measures.uvDensitySquared = leastUvDensitySquared<Vertex>(geometry.vertices, geometry.indices);

    return measures;
  }

  ModelFile readModelFile(const char* path,
                          const glm::quat orientation)
  {
    ImportedModel imported = importModel(path, orientation);

    ModelFile file;
    file.geometry = std::make_shared<const ModelGeometry>(ModelGeometry {
      .vertices = std::move(imported.vertices),
      .indices = std::move(imported.indices)
    });
    file.path = absoluteModelPath(path);
    file.orientation = orientation;
    file.doubleSided = imported.doubleSided;
    file.alphaCutoff = imported.alphaCutoff;

    const ModelMeasures measures = measureModelGeometry(*file.geometry);
    file.bounds = measures.bounds;
    file.uvDensitySquared = measures.uvDensitySquared;

    return file;
  }

} // namespace vke
