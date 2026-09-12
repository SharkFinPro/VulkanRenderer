#ifndef VULKANPROJECT_RAYTRACER_H
#define VULKANPROJECT_RAYTRACER_H

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <vector>

namespace vke {

  class AssetManager;
  class Cloud;
  class DescriptorSet;
  class ImageResource;
  class LightingManager;
  class LogicalDevice;
  class PipelineManager;
  struct RenderInfo;
  class RenderObject;
  class Texture;
  class UniformBuffer;
  struct Vertex;

  // Mirrored by the GLSL MeshInfo in shaders/rayTracing/object.rchit, which
  // reads it with scalar block layout. Keep the two in step.
  //
  // This carries the same material description the raster path uses. It
  // previously fed the *specular* map in as though it were the ORM packing,
  // which meant every ray traced surface sampled roughness from a black texture
  // and came out mirror smooth.
  struct MeshInfo {
    uint32_t vertexOffset = 0;
    uint32_t indexOffset = 0;
    uint32_t baseColorIndex = 0;
    uint32_t normalIndex = 0;
    uint32_t ormIndex = 0;
    uint32_t skinLutIndex = 0;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    glm::vec4 baseColorFactor { 1.0f, 1.0f, 1.0f, 1.0f };
    float subsurfaceStrength = 0.0f;
    float reflectivity = 0.0f;
    float refractivity = 0.0f;
    float indexOfRefraction = 1.0f;
  };

  // One submesh's slice of the merged vertex buffer, as a device-to-device
  // copy. The scene's vertices are assembled on the GPU because that is the
  // only place a pose exists: skinning runs in compute and nothing reads it
  // back, so there is no host-side copy left to concatenate.
  struct VertexCopy {
    vk::Buffer source = nullptr;
    uint32_t vertexCount = 0;
    uint32_t firstVertex = 0;
  };

  class RayTracer {
  public:
    explicit RayTracer(std::shared_ptr<LogicalDevice> logicalDevice,
                       const std::shared_ptr<AssetManager>& assetManager,
                       vk::CommandPool commandPool,
                       vk::DescriptorPool descriptorPool);

    void doRayTracing(const RenderInfo* renderInfo,
                      const std::shared_ptr<PipelineManager>& pipelineManager,
                      const std::shared_ptr<LightingManager>& lightingManager,
                      const ImageResource& imageResource,
                      const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                      const std::shared_ptr<Cloud>& cloud,
                      const glm::vec3& viewPosition,
                      const glm::mat4& viewMatrix);

  private:
    std::shared_ptr<LogicalDevice> m_logicalDevice;

    vk::CommandPool m_commandPool;

    vk::raii::Buffer m_tlasInstanceBuffer = nullptr;
    vk::raii::DeviceMemory m_tlasInstanceBufferMemory = nullptr;

    vk::raii::Buffer m_tlasBuffer = nullptr;
    vk::raii::DeviceMemory m_tlasBufferMemory = nullptr;

    vk::raii::AccelerationStructureKHR m_tlas = nullptr;
    vk::WriteDescriptorSetAccelerationStructureKHR m_tlasInfo{};

    std::shared_ptr<UniformBuffer> m_cameraUniformRT;

    std::shared_ptr<DescriptorSet> m_rayTracingDescriptorSet;

    vk::raii::Buffer m_mergedVertexBuffer = nullptr;
    vk::raii::DeviceMemory m_mergedVertexBufferMemory = nullptr;

    vk::raii::Buffer m_mergedIndexBuffer = nullptr;
    vk::raii::DeviceMemory m_mergedIndexBufferMemory = nullptr;

    vk::raii::Buffer m_meshInfoBuffer = nullptr;
    vk::raii::DeviceMemory m_meshInfoBufferMemory = nullptr;

    vk::DescriptorBufferInfo m_vertexBufferInfo = { nullptr, 0, vk::WholeSize };
    vk::DescriptorBufferInfo m_indexBufferInfo = { nullptr, 0, vk::WholeSize };
    vk::DescriptorBufferInfo m_meshInfoInfo = { nullptr, 0, vk::WholeSize };

    std::vector<vk::DescriptorImageInfo> m_textureImageInfos;

    // Shared by every skin material; registered into the bindless array like
    // any other texture so the hit shader needs no extra binding.
    std::shared_ptr<Texture> m_skinLut;

    std::shared_ptr<UniformBuffer> m_cloudUniform;

    float m_speed = 1.0f;

    void createTLAS(const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                    const std::shared_ptr<Cloud>& cloud);

    [[nodiscard]] uint32_t createTLASInstanceBuffer(const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                                                    const std::shared_ptr<Cloud>& cloud);

    void populateInstanceArray(std::vector<vk::AccelerationStructureInstanceKHR>& instances,
                               const std::vector<std::shared_ptr<RenderObject>>& renderObjects,
                               const std::shared_ptr<Cloud>& cloud) const;

    void buildTLAS(vk::AccelerationStructureBuildGeometryInfoKHR& buildGeometryInfo,
                   const vk::AccelerationStructureBuildSizesInfoKHR& buildSizesInfo,
                   uint32_t primitiveCount);

    void updateRTSceneInfo(const std::vector<std::shared_ptr<RenderObject>>& renderObjects);

    void uploadRTSceneInfoBuffers(const std::vector<VertexCopy>& vertexCopies,
                                  uint32_t mergedVertexCount,
                                  const std::vector<uint32_t>& mergedIndices,
                                  const std::vector<MeshInfo>& meshInfos);

    void updateRTDescriptorSets(const ImageResource& imageResource,
                                uint32_t currentFrame);

    void updateRTDescriptorSetData(vk::Extent2D extent,
                                   uint32_t currentFrame,
                                   const glm::vec3& viewPosition,
                                   const glm::mat4& viewMatrix);
  };
} // vke

#endif //VULKANPROJECT_RAYTRACER_H