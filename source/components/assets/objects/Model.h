#ifndef VKE_MODEL_H
#define VKE_MODEL_H

#include "../../pipelines/implementations/vertexInputs/Vertex.h"
#include <assimp/matrix4x4.h>
#include <assimp/mesh.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string>
#include <vector>

struct aiNode;
struct aiScene;

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class Mesh;
  class Skeleton;

  // Texture paths declared by one of the source file's materials, already
  // resolved against the model's own directory. Any may be empty, which means
  // the material declared no such map and the caller should fall back to
  // whatever texture it was given.
  //
  // The scalar factors follow the glTF metallic-roughness convention: they
  // multiply the sampled maps, so a material with no maps at all is still fully
  // described by the factors alone.
  struct MaterialDesc {
    // The name the source file gave this material. Callers key off it to apply
    // per-material settings without depending on submesh ordering.
    std::string name;
    std::string diffusePath;
    std::string specularPath;
    std::string normalPath;
    std::string metallicRoughnessPath;

    glm::vec4 baseColorFactor { 1.0f, 1.0f, 1.0f, 1.0f };
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
  };

  // A loaded source file: one or more Mesh submeshes plus the material table
  // they index into. Multi-mesh is the norm rather than the exception -- a
  // character arrives as separate body, eye and clothing meshes.
  class Model {
  public:
    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          const char* path,
          glm::vec3 rotation);

    Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
          const vk::CommandPool& commandPool,
          const char* path,
          glm::quat orientation);

    // Draws every submesh. Used by the passes that only need geometry and bind
    // no per-material state of their own (shadow maps, mouse picking).
    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    [[nodiscard]] const std::vector<std::shared_ptr<Mesh>>& getMeshes() const;

    [[nodiscard]] const std::vector<MaterialDesc>& getMaterials() const;

    // Returns an empty descriptor when the index is out of range, so callers
    // can treat a mesh with no usable material the same as one with no maps.
    [[nodiscard]] const MaterialDesc& getMaterial(uint32_t materialIndex) const;

    // Null for a model with no bones, which is how callers tell whether the
    // skinned render path applies.
    [[nodiscard]] const std::shared_ptr<Skeleton>& getSkeleton() const;

    [[nodiscard]] bool isSkinned() const;

  private:
    std::vector<std::shared_ptr<Mesh>> m_meshes;
    std::vector<MaterialDesc> m_materials;

    std::shared_ptr<Skeleton> m_skeleton;

    std::string m_directory;

    void loadModel(const std::shared_ptr<LogicalDevice>& logicalDevice,
                   const vk::CommandPool& commandPool,
                   const char* path,
                   glm::quat orientation);

    void loadMaterials(const aiScene* scene);

    // Builds m_skeleton from every node named by a mesh bone. Must run before
    // meshes are processed, since vertex influences index into it.
    void loadSkeleton(const aiScene* scene);

    void processNode(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     const vk::CommandPool& commandPool,
                     const aiNode* node,
                     const aiScene* scene,
                     const glm::mat4& parentTransform);

    void processMesh(const std::shared_ptr<LogicalDevice>& logicalDevice,
                     const vk::CommandPool& commandPool,
                     const aiMesh* mesh,
                     const glm::mat4& transform);

    [[nodiscard]] static std::vector<Vertex> loadVertices(const aiMesh* mesh,
                                                          const glm::mat4& transform);

    [[nodiscard]] static std::vector<uint32_t> loadIndices(const aiMesh* mesh);

    void applyBoneWeights(const aiMesh* mesh,
                          std::vector<Vertex>& vertices) const;
  };

} // namespace vke

#endif //VKE_MODEL_H
