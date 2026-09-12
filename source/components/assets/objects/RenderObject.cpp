#include "RenderObject.h"
#include "Mesh.h"
#include "Model.h"
#include "Skeleton.h"
#include "SkinnedGeometry.h"
#include "../../commandBuffer/CommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"
#include "../../physicalDevice/PhysicalDevice.h"
#include "../../pipelines/descriptorSets/DescriptorSet.h"
#include "../../assets/textures/Texture.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <vector>

namespace {

  struct TransformUniform {
    alignas(16) glm::mat4 model;
    alignas(16) glm::mat4 view;
    alignas(16) glm::mat4 proj;
  };

  struct MaterialUniform {
    alignas(16) glm::vec4 baseColorFactor;
    alignas(4) float metallicFactor;
    alignas(4) float roughnessFactor;
    // 0 disables the subsurface path entirely, so non-skin materials sharing
    // the PBR pipeline pay nothing for it.
    alignas(4) float subsurfaceStrength;
  };

}

namespace vke {

  RenderObject::RenderObject(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const vk::CommandPool commandPool,
                             const vk::DescriptorPool descriptorPool,
                             const vk::DescriptorSetLayout descriptorSetLayout,
                             std::vector<std::shared_ptr<Texture>> textures,
                             std::vector<std::shared_ptr<Texture>> specularMaps,
                             std::vector<std::shared_ptr<Texture>> normalMaps,
                             std::vector<std::shared_ptr<Texture>> metallicRoughnessMaps,
                             std::shared_ptr<Texture> skinLut,
                             std::shared_ptr<Model> model)
    : m_textures(std::move(textures)),
      m_specularMaps(std::move(specularMaps)),
      m_normalMaps(std::move(normalMaps)),
      m_metallicRoughnessMaps(std::move(metallicRoughnessMaps)),
      m_skinLut(std::move(skinLut)),
      m_model(std::move(model)),
      m_transformUniform(std::make_unique<UniformBuffer>(logicalDevice, sizeof(TransformUniform)))
  {
    m_skeleton = m_model->getSkeleton();

    if (m_skeleton)
    {
      m_localPose = m_skeleton->makeRestPose();
    }

    const auto& meshes = m_model->getMeshes();

    m_framesInFlight = logicalDevice->getMaxFramesInFlight();

    m_materialUniforms.reserve(meshes.size());
    m_subsurfaceStrengths.assign(meshes.size(), 0.0f);

    for (size_t i = 0; i < meshes.size(); i++)
    {
      m_materialUniforms.push_back(std::make_unique<UniformBuffer>(logicalDevice, sizeof(MaterialUniform)));

      uploadMaterial(i);
    }

    createDescriptorSets(logicalDevice, descriptorPool, descriptorSetLayout);

    // Every skinned model, not just on a ray tracing device. The posed buffer is
    // what *both* render paths draw from now, so it has to exist wherever the
    // model does; only the acceleration structures built over it are ray
    // tracing's business, and SkinnedGeometry omits those on a device that
    // cannot use them.
    if (m_model->isSkinned())
    {
      m_skinnedGeometry = std::make_unique<SkinnedGeometry>(
        logicalDevice, commandPool, m_model,
        logicalDevice->getPhysicalDevice()->supportsRayTracing());
    }
  }

  RenderObject::~RenderObject() = default;

  void RenderObject::uploadMaterial(const size_t meshIndex) const
  {
    const auto& mesh = m_model->getMeshes()[meshIndex];
    const auto& material = m_model->getMaterial(mesh->getMaterialIndex());

    const MaterialUniform materialUBO {
      .baseColorFactor = material.baseColorFactor,
      .metallicFactor = material.metallicFactor,
      .roughnessFactor = material.roughnessFactor,
      .subsurfaceStrength = m_subsurfaceStrengths[meshIndex]
    };

    // Material factors are static, so every frame's copy is written at once
    // rather than re-uploaded each frame.
    for (uint32_t frame = 0; frame < m_framesInFlight; frame++)
    {
      m_materialUniforms[meshIndex]->update(frame, &materialUBO);
    }
  }

  void RenderObject::setSubsurfaceStrength(const std::string& materialName,
                                           const float strength)
  {
    const auto& meshes = m_model->getMeshes();

    for (size_t i = 0; i < meshes.size(); i++)
    {
      if (m_model->getMaterial(meshes[i]->getMaterialIndex()).name != materialName)
      {
        continue;
      }

      m_subsurfaceStrengths[i] = strength;

      uploadMaterial(i);
    }
  }

  bool RenderObject::isSkinned() const
  {
    return m_model->isSkinned();
  }

  void RenderObject::setJointRotation(const std::string& jointName,
                                      const glm::quat rotation)
  {
    if (!m_skeleton)
    {
      return;
    }

    const int index = m_skeleton->findBone(jointName);
    if (index < 0)
    {
      return;
    }

    // The bind pose positions the joint relative to its parent; posing only
    // replaces the rotation, so the limb pivots rather than detaching.
    const glm::vec3 origin = glm::vec3(m_skeleton->getBones()[index].restLocal[3]);

    glm::mat4 local = glm::mat4_cast(glm::normalize(rotation));
    local[3] = glm::vec4(origin, 1.0f);

    m_localPose[index] = local;
    m_poseChanged = true;
  }

  void RenderObject::setJointRotationEuler(const std::string& jointName,
                                           const glm::vec3 eulerDegrees)
  {
    setJointRotation(jointName, glm::quat(glm::radians(eulerDegrees)));
  }

  glm::quat RenderObject::getJointRotation(const std::string& jointName) const
  {
    if (!m_skeleton)
    {
      return glm::quat(1, 0, 0, 0);
    }

    const int index = m_skeleton->findBone(jointName);
    if (index < 0)
    {
      return glm::quat(1, 0, 0, 0);
    }

    return glm::quat_cast(m_localPose[index]);
  }

  void RenderObject::resetPose()
  {
    if (!m_skeleton)
    {
      return;
    }

    m_localPose = m_skeleton->makeRestPose();
    m_poseChanged = true;
  }

  std::vector<std::string> RenderObject::getJointNames() const
  {
    std::vector<std::string> names;

    if (!m_skeleton)
    {
      return names;
    }

    names.reserve(m_skeleton->getBoneCount());

    for (const auto& bone : m_skeleton->getBones())
    {
      names.push_back(bone.name);
    }

    return names;
  }

  void RenderObject::refreshBonePalette() const
  {
    // Derived from m_localPose alone, so it only has to be rebuilt when a joint
    // moves. The per-frame *upload* below is separate: each frame in flight owns
    // its own buffer copy, and those still have to be written every frame.
    if (!m_skeleton || !m_poseChanged)
    {
      return;
    }

    m_skeleton->computePalette(m_localPose, m_bonePalette);
    m_skeleton->computeFlex(m_localPose, m_boneFlex);

    // The shaders skin with dual quaternions, so the matrices are converted
    // once here rather than per vertex.
    m_boneDualQuaternions.resize(m_bonePalette.size());

    for (size_t i = 0; i < m_bonePalette.size(); i++)
    {
      m_boneDualQuaternions[i] = Skeleton::toDualQuaternion(m_bonePalette[i], m_boneFlex[i]);
    }

    m_poseChanged = false;
  }

  void RenderObject::updateSkinnedGeometry(const CommandBuffer& commandBuffer) const
  {
    if (!m_skinnedGeometry)
    {
      return;
    }

    // Ray tracing can run in a frame where nothing drew this object through a
    // raster pipeline, so the palette is refreshed here rather than relied on
    // from updateUniformBuffer.
    refreshBonePalette();

    m_skinnedGeometry->update(commandBuffer, m_boneDualQuaternions);
  }

  vk::AccelerationStructureKHR RenderObject::getBLAS(const size_t meshIndex) const
  {
    return m_skinnedGeometry ? m_skinnedGeometry->getBLAS(meshIndex)
                             : m_model->getMeshes().at(meshIndex)->getBLAS();
  }

  vk::Buffer RenderObject::getVertexBuffer(const size_t meshIndex) const
  {
    return m_skinnedGeometry ? m_skinnedGeometry->getPosedBuffer(meshIndex)
                             : m_model->getMeshes().at(meshIndex)->getVertexBuffer();
  }

  uint32_t RenderObject::getVertexCount(const size_t meshIndex) const
  {
    return m_skinnedGeometry
      ? m_skinnedGeometry->getVertexCount(meshIndex)
      : static_cast<uint32_t>(m_model->getMeshes().at(meshIndex)->getVertices().size());
  }

  void RenderObject::draw(const std::shared_ptr<CommandBuffer>& commandBuffer,
                          const vk::PipelineLayout& pipelineLayout,
                          const uint32_t currentFrame) const
  {
    const auto& meshes = m_model->getMeshes();

    for (size_t i = 0; i < meshes.size(); i++)
    {
      commandBuffer->bindDescriptorSets(
        vk::PipelineBindPoint::eGraphics,
        pipelineLayout,
        0,
        { m_descriptorSets[i]->getDescriptorSet(currentFrame) }
      );

      // The posed buffer for a skinned object. Both render paths draw from it,
      // so the vertex shader no longer skins -- the pose already happened.
      meshes[i]->draw(commandBuffer, getVertexBuffer(i));
    }
  }

  void RenderObject::draw(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    // Not Model::draw: that binds the model's bind-pose buffers, and this
    // overload is what the shadow passes and mouse picking use. A posed
    // character has to cast a posed shadow.
    const auto& meshes = m_model->getMeshes();

    for (size_t i = 0; i < meshes.size(); i++)
    {
      meshes[i]->draw(commandBuffer, getVertexBuffer(i));
    }
  }

  void RenderObject::updateUniformBuffer(const uint32_t currentFrame,
                                         const glm::mat4& viewMatrix,
                                         const glm::mat4& projectionMatrix) const
  {
    const TransformUniform transformUBO {
      .model = getModelMatrix(),
      .view = viewMatrix,
      .proj = projectionMatrix
    };

    m_transformUniform->update(currentFrame, &transformUBO);
  }

  void RenderObject::setPosition(const glm::vec3 position)
  {
    m_position = position;
  }

  void RenderObject::setScale(const glm::vec3 scale)
  {
    m_scale = scale;
  }

  void RenderObject::setScale(const float scale)
  {
    m_scale = glm::vec3(scale);
  }

  void RenderObject::setOrientationEuler(const glm::vec3 orientation)
  {
    m_orientation = glm::quat(glm::radians(orientation));
  }

  void RenderObject::setOrientationQuat(const glm::quat orientation)
  {
    m_orientation = glm::normalize(orientation);
  }

  glm::vec3 RenderObject::getPosition() const
  {
    return m_position;
  }

  glm::vec3 RenderObject::getScale() const
  {
    return m_scale;
  }

  glm::vec3 RenderObject::getOrientationEuler() const
  {
    return glm::degrees(glm::eulerAngles(m_orientation));
  }

  glm::quat RenderObject::getOrientationQuat() const
  {
    return m_orientation;
  }

  vk::DescriptorSet RenderObject::getDescriptorSet(const uint32_t currentFrame,
                                                   const size_t meshIndex) const
  {
    return m_descriptorSets.at(meshIndex)->getDescriptorSet(currentFrame);
  }

  std::shared_ptr<Model> RenderObject::getModel() const
  {
    return m_model;
  }

  glm::mat4 RenderObject::getModelMatrix() const
  {
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), m_position)
                            * glm::mat4(m_orientation)
                            * glm::scale(glm::mat4(1.0f), m_scale);

    return model;
  }

  std::shared_ptr<Texture> RenderObject::getTexture(const size_t meshIndex) const
  {
    return m_textures.at(meshIndex);
  }

  std::shared_ptr<Texture> RenderObject::getSpecularMap(const size_t meshIndex) const
  {
    return m_specularMaps.at(meshIndex);
  }

  std::shared_ptr<Texture> RenderObject::getNormalMap(const size_t meshIndex) const
  {
    return m_normalMaps.at(meshIndex);
  }

  std::shared_ptr<Texture> RenderObject::getMetallicRoughnessMap(const size_t meshIndex) const
  {
    return m_metallicRoughnessMaps.at(meshIndex);
  }

  float RenderObject::getSubsurfaceStrength(const size_t meshIndex) const
  {
    return m_subsurfaceStrengths.at(meshIndex);
  }

  void RenderObject::setReflectivity(const float reflectivity)
  {
    m_reflectivity = reflectivity;
  }

  float RenderObject::getReflectivity() const
  {
    return m_reflectivity;
  }

  void RenderObject::setRefractivity(const float refractivity)
  {
    m_refractivity = refractivity;
  }

  float RenderObject::getRefractivity() const
  {
    return m_refractivity;
  }

  void RenderObject::setIndexOfRefraction(const float indexOfRefraction)
  {
    m_indexOfRefraction = indexOfRefraction;
  }

  float RenderObject::getIndexOfRefraction() const
  {
    return m_indexOfRefraction;
  }

  void RenderObject::createDescriptorSets(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                          vk::DescriptorPool descriptorPool,
                                          vk::DescriptorSetLayout descriptorSetLayout)
  {
    // Every submesh shares this object's transform but binds its own material,
    // so each needs its own descriptor set.
    const size_t meshCount = m_model->getMeshes().size();

    m_descriptorSets.reserve(meshCount);

    for (size_t i = 0; i < meshCount; i++)
    {
      auto descriptorSet = std::make_shared<DescriptorSet>(logicalDevice, descriptorPool, descriptorSetLayout);

      descriptorSet->updateDescriptorSets([this, i](const vk::DescriptorSet set, const size_t frame)
      {
        std::vector descriptorWrites{{
          m_transformUniform->getDescriptorSet(0, set, frame),
          m_textures[i]->getDescriptorSet(1, set),
          m_normalMaps[i]->getDescriptorSet(2, set),
          m_metallicRoughnessMaps[i]->getDescriptorSet(3, set),
          m_specularMaps[i]->getDescriptorSet(4, set),
          m_materialUniforms[i]->getDescriptorSet(6, set, frame),
          m_skinLut->getDescriptorSet(7, set)
        }};

        return descriptorWrites;
      });

      m_descriptorSets.push_back(std::move(descriptorSet));
    }
  }

} // namespace vke