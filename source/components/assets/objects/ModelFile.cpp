#include "ModelFile.h"
#include "ModelImport.h"
#include "utilities/UvDensity.h"
#include <stdexcept>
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

  void requireTriangles(const std::span<const Vertex> vertices,
                        const std::span<const uint32_t> indices,
                        const char* call)
  {
    const auto refuse = [call](const char* reason) {
      throw std::invalid_argument(std::string(call) + ": " + reason);
    };

    if (vertices.empty())
    {
      refuse("no vertices");
    }

    if (indices.empty())
    {
      refuse("no indices");
    }

    if (indices.size() % 3 != 0)
    {
      refuse("index count is not a multiple of three");
    }

    for (const uint32_t index : indices)
    {
      if (index >= vertices.size())
      {
        refuse("index out of range");
      }
    }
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
