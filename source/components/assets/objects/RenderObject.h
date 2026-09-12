#ifndef VKE_RENDEROBJECT_H
#define VKE_RENDEROBJECT_H

// Included rather than forward declared: DualQuaternion is stored by value in a
// vector member below, so the complete type is needed here.
#include "Skeleton.h"
#include "../../pipelines/uniformBuffers/UniformBuffer.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string>
#include <vector>

namespace vke {

  class CommandBuffer;
  class DescriptorSet;
  class LogicalDevice;
  class Model;
  class Skeleton;
  class SkinnedGeometry;
  class Texture;
  struct Vertex;

  class RenderObject {
  public:
    // One entry per submesh in each vector, parallel to the model's mesh list.
    // AssetManager resolves these from the model's own materials, using the
    // caller's textures wherever a material declares none.
    RenderObject(const std::shared_ptr<LogicalDevice>& logicalDevice,
                 vk::CommandPool commandPool,
                 vk::DescriptorPool descriptorPool,
                 vk::DescriptorSetLayout descriptorSetLayout,
                 std::vector<std::shared_ptr<Texture>> textures,
                 std::vector<std::shared_ptr<Texture>> specularMaps,
                 std::vector<std::shared_ptr<Texture>> normalMaps,
                 std::vector<std::shared_ptr<Texture>> metallicRoughnessMaps,
                 std::shared_ptr<Texture> skinLut,
                 std::shared_ptr<Model> model);

    // Declared so SkinnedGeometry can stay an incomplete type in this header;
    // defined in the .cpp, where it is complete.
    ~RenderObject();

    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
              const vk::PipelineLayout& pipelineLayout,
              uint32_t currentFrame) const;

    void draw(const std::shared_ptr<CommandBuffer>& commandBuffer) const;

    void updateUniformBuffer(uint32_t currentFrame,
                             const glm::mat4& viewMatrix,
                             const glm::mat4& projectionMatrix) const;

    // 0 disables it. Matched by glTF material name rather than index, so callers
    // never depend on the order submeshes happen to load in.
    void setSubsurfaceStrength(const std::string& materialName,
                               float strength);

    // --- Posing (skinned models only; no-ops otherwise) ---

    [[nodiscard]] bool isSkinned() const;

    // Replaces a joint's local rotation, keeping its bind-pose translation.
    // Rotating a parent carries its children.
    void setJointRotation(const std::string& jointName,
                          glm::quat rotation);

    void setJointRotationEuler(const std::string& jointName,
                               glm::vec3 eulerDegrees);

    [[nodiscard]] glm::quat getJointRotation(const std::string& jointName) const;

    void resetPose();

    // In palette order.
    [[nodiscard]] std::vector<std::string> getJointNames() const;

    void setPosition(glm::vec3 position);
    void setScale(glm::vec3 scale);
    void setScale(float scale);
    void setOrientationEuler(glm::vec3 orientation);
    void setOrientationQuat(glm::quat orientation);

    [[nodiscard]] glm::vec3 getPosition() const;
    [[nodiscard]] glm::vec3 getScale() const;
    [[nodiscard]] glm::vec3 getOrientationEuler() const;
    [[nodiscard]] glm::quat getOrientationQuat() const;

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame,
                                                     size_t meshIndex = 0) const;

    [[nodiscard]] std::shared_ptr<Model> getModel() const;

    [[nodiscard]] glm::mat4 getModelMatrix() const;

    // --- Posed geometry ---
    //
    // Ray tracing never runs the vertex shader, so a skinned object has to hand
    // out posed geometry rather than the model's bind pose. Both getters below
    // fall back to the mesh's own data for an unskinned object, so callers do
    // not branch on it.

    // Records the re-skin, and the acceleration structure refits where the device
    // supports them. The caller must submit before anything reads posed geometry.
    void updateSkinnedGeometry(const CommandBuffer& commandBuffer) const;

    [[nodiscard]] vk::AccelerationStructureKHR getBLAS(size_t meshIndex) const;

    // The posed buffer for a skinned object, the model's own for anything else.
    [[nodiscard]] vk::Buffer getVertexBuffer(size_t meshIndex) const;

    [[nodiscard]] uint32_t getVertexCount(size_t meshIndex) const;

    [[nodiscard]] std::shared_ptr<Texture> getTexture(size_t meshIndex = 0) const;

    [[nodiscard]] std::shared_ptr<Texture> getSpecularMap(size_t meshIndex = 0) const;

    [[nodiscard]] std::shared_ptr<Texture> getNormalMap(size_t meshIndex = 0) const;

    [[nodiscard]] std::shared_ptr<Texture> getMetallicRoughnessMap(size_t meshIndex = 0) const;

    [[nodiscard]] float getSubsurfaceStrength(size_t meshIndex = 0) const;

    void setReflectivity(float reflectivity);

    [[nodiscard]] float getReflectivity() const;

    void setRefractivity(float refractivity);

    [[nodiscard]] float getRefractivity() const;

    void setIndexOfRefraction(float indexOfRefraction);

    [[nodiscard]] float getIndexOfRefraction() const;

  private:
    std::vector<std::shared_ptr<DescriptorSet>> m_descriptorSets;

    std::vector<std::shared_ptr<Texture>> m_textures;
    std::vector<std::shared_ptr<Texture>> m_specularMaps;
    std::vector<std::shared_ptr<Texture>> m_normalMaps;
    std::vector<std::shared_ptr<Texture>> m_metallicRoughnessMaps;
    // One per submesh: the glTF scalar factors the PBR shader multiplies its
    // sampled maps by.
    std::vector<std::unique_ptr<UniformBuffer>> m_materialUniforms;
    std::shared_ptr<Texture> m_skinLut;
    std::shared_ptr<Model> m_model;

    glm::vec3 m_position = glm::vec3(0);
    glm::vec3 m_scale = glm::vec3(1);
    glm::quat m_orientation = glm::quat(1, 0, 0, 0);

    std::unique_ptr<UniformBuffer> m_transformUniform;

    // Null unless the model is skinned, which is what the getters branch on.
    std::unique_ptr<SkinnedGeometry> m_skinnedGeometry;

    std::shared_ptr<Skeleton> m_skeleton;
    std::vector<glm::mat4> m_localPose;
    // Scratch for the palette conversion below.
    mutable std::vector<glm::mat4> m_bonePalette;
    // What actually reaches the GPU: the palette converted to rigid dual
    // quaternions, which is what the skinned shaders blend.
    mutable std::vector<DualQuaternion> m_boneDualQuaternions;
    // Per-bone deviation from the bind pose, uploaded with the palette so the
    // shaders can swell muscles and crease skin as joints close.
    mutable std::vector<float> m_boneFlex;
    // Whether m_localPose has moved since m_boneDualQuaternions was built.
    // Starts set so the bind pose is converted once before the first draw.
    mutable bool m_poseChanged = true;

    std::vector<float> m_subsurfaceStrengths;
    uint32_t m_framesInFlight = 0;

    float m_reflectivity = 0.0f;
    float m_refractivity = 0.0f;
    float m_indexOfRefraction = 1.0f;

    void createDescriptorSets(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              vk::DescriptorPool descriptorPool,
                              vk::DescriptorSetLayout descriptorSetLayout);

    // Rebuilds m_boneDualQuaternions when the pose has moved.
    void refreshBonePalette() const;
    void uploadMaterial(size_t meshIndex) const;
  };

} // namespace vke

#endif //VKE_RENDEROBJECT_H
