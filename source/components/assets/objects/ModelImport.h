#ifndef VKE_MODEL_IMPORT_H
#define VKE_MODEL_IMPORT_H

#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <string>
#include <vector>

struct aiMesh;
struct aiScene;

namespace Assimp {
  class Importer;
}

namespace vke {

  // The CPU side of a model file: every triangle mesh of the scene merged into one vertex and one index array.
  struct ImportedModel {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    // Whether any of the meshes' materials is two-sided (glTF's doubleSided)
    bool doubleSided = false;
    // The largest cutoff of the meshes' alpha masked materials (glTF's alphaMode MASK), 0 where none is masked
    float alphaCutoff = 0.0f;
  };

  // The path with the working directory in it, so that it still names the file when that changes; UTF-8 both, as the
  // importer takes it. As it was given where that is no path.
  [[nodiscard]] std::string absoluteModelPath(const std::string& path);

  // Reads a model file with Assimp. Only triangles are kept; a missing texture coordinate is zero and a missing normal
  // is up. Throws std::runtime_error if the file fails to import, has no meshes or has no triangles.
  // The path is UTF-8. The references of a glTF file may be percent-encoded (ModelIOSystem.h).
  [[nodiscard]] ImportedModel importModel(const std::string& path,
                                          glm::quat orientation);

  // The same for a scene that is already imported; name only appears in error messages.
  [[nodiscard]] ImportedModel importModel(const aiScene* scene,
                                          const std::string& name,
                                          glm::quat orientation);

  // What both readers of model files, this one and RiggedModelFile.h, ask of Assimp
  extern const unsigned int sharedModelPostProcessing;

  // Reads the file, UTF-8 its path, into the importer, which owns the scene. Throws std::runtime_error if it fails to
  // import, has no root node or is a glTF file with a skin without inverseBindMatrices, which Assimp crashes on. The
  // scene may be flagged incomplete, as a glTF file of animations without meshes is.
  [[nodiscard]] const aiScene* readModelScene(Assimp::Importer& importer,
                                              const std::string& path,
                                              unsigned int postProcessing);

  // The vertex as the file has it, not transformed; a missing texture coordinate is zero and a missing normal is up.
  [[nodiscard]] Vertex readMeshVertex(const aiMesh* mesh,
                                      unsigned int index);

  // Whether the mesh's material is two-sided
  [[nodiscard]] bool isDoubleSided(const aiScene* scene,
                                   const aiMesh* mesh);

  // The cutoff of the mesh's material, 0 unless it is alpha masked
  [[nodiscard]] float maskCutoff(const aiScene* scene,
                                 const aiMesh* mesh);

} // namespace vke

#endif //VKE_MODEL_IMPORT_H
