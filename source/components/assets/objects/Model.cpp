#include "Model.h"
#include "Mesh.h"
#include "Skeleton.h"
#include "../../commandBuffer/CommandBuffer.h"
#include "../../logicalDevice/LogicalDevice.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>

namespace {

  const vke::MaterialDesc EMPTY_MATERIAL{};

  // Assimp stores matrices row-major; glm's constructor takes columns.
  glm::mat4 toGlm(const aiMatrix4x4& m)
  {
    return {
      m.a1, m.b1, m.c1, m.d1,
      m.a2, m.b2, m.c2, m.d2,
      m.a3, m.b3, m.c3, m.d3,
      m.a4, m.b4, m.c4, m.d4
    };
  }

}

namespace vke {

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::vec3 rotation)
  {
    loadModel(logicalDevice, commandPool, path, glm::quat(glm::radians(rotation)));
  }

  Model::Model(const std::shared_ptr<LogicalDevice>& logicalDevice,
               const vk::CommandPool& commandPool,
               const char* path,
               const glm::quat orientation)
  {
    loadModel(logicalDevice, commandPool, path, glm::normalize(orientation));
  }

  void Model::loadModel(const std::shared_ptr<LogicalDevice>& logicalDevice,
                        const vk::CommandPool& commandPool,
                        const char* path,
                        const glm::quat orientation)
  {
    Assimp::Importer importer;

    // aiProcess_PreTransformVertices is deliberately absent: it flattens the
    // node graph, which both collapses distinct submeshes and destroys the
    // hierarchy that skinning needs. Node transforms are applied here instead.
    constexpr auto sceneFlags = aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_FlipUVs |
                                aiProcess_CalcTangentSpace;

    const aiScene* scene = importer.ReadFile(path, sceneFlags);

    if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
    {
      throw std::runtime_error("Assimp Error: " + std::string(importer.GetErrorString()));
    }

    m_directory = std::filesystem::path(path).parent_path().string();

    loadMaterials(scene);

    loadSkeleton(scene);

    processNode(logicalDevice, commandPool, scene->mRootNode, scene, glm::mat4(orientation));

    if (m_meshes.empty())
    {
      throw std::runtime_error("Model contains no meshes: " + std::string(path));
    }
  }

  void Model::loadMaterials(const aiScene* scene)
  {
    m_materials.reserve(scene->mNumMaterials);

    const auto resolve = [this](const aiString& texturePath) -> std::string {
      const std::string relative = texturePath.C_Str();

      // Assimp reports embedded textures (common in .glb) as "*0". Those need
      // to be read out of the scene rather than off disk, which is not
      // supported yet, so treat them as absent and let the caller fall back.
      if (relative.empty() || relative.front() == '*')
      {
        return {};
      }

      std::filesystem::path resolved(relative);
      if (resolved.is_absolute() || m_directory.empty())
      {
        return resolved.string();
      }

      return (std::filesystem::path(m_directory) / resolved).string();
    };

    for (unsigned int i = 0; i < scene->mNumMaterials; i++)
    {
      const aiMaterial* material = scene->mMaterials[i];

      MaterialDesc desc;
      aiString texturePath;

      if (aiString name; material->Get(AI_MATKEY_NAME, name) == AI_SUCCESS)
      {
        desc.name = name.C_Str();
      }

      if (material->GetTexture(aiTextureType_DIFFUSE, 0, &texturePath) == AI_SUCCESS)
      {
        desc.diffusePath = resolve(texturePath);
      }

      if (material->GetTexture(aiTextureType_SPECULAR, 0, &texturePath) == AI_SUCCESS)
      {
        desc.specularPath = resolve(texturePath);
      }

      if (material->GetTexture(aiTextureType_NORMALS, 0, &texturePath) == AI_SUCCESS)
      {
        desc.normalPath = resolve(texturePath);
      }

      // glTF packs occlusion/roughness/metallic into one image. Assimp surfaces
      // it under either PBR slot depending on importer version, so try both.
      if (material->GetTexture(aiTextureType_METALNESS, 0, &texturePath) == AI_SUCCESS ||
          material->GetTexture(aiTextureType_DIFFUSE_ROUGHNESS, 0, &texturePath) == AI_SUCCESS)
      {
        desc.metallicRoughnessPath = resolve(texturePath);
      }

      if (aiColor4D baseColor; material->Get(AI_MATKEY_BASE_COLOR, baseColor) == AI_SUCCESS)
      {
        desc.baseColorFactor = { baseColor.r, baseColor.g, baseColor.b, baseColor.a };
      }

      if (float metallic; material->Get(AI_MATKEY_METALLIC_FACTOR, metallic) == AI_SUCCESS)
      {
        desc.metallicFactor = metallic;
      }

      if (float roughness; material->Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness) == AI_SUCCESS)
      {
        desc.roughnessFactor = roughness;
      }

      m_materials.push_back(std::move(desc));
    }
  }

  void Model::loadSkeleton(const aiScene* scene)
  {
    // Assimp attaches bones to meshes, but the hierarchy lives in the node
    // tree. Collect the bone names first, then walk the nodes so that parents
    // are always emitted before their children.
    std::unordered_map<std::string, glm::mat4> inverseBinds;

    for (unsigned int i = 0; i < scene->mNumMeshes; i++)
    {
      const aiMesh* mesh = scene->mMeshes[i];

      for (unsigned int j = 0; j < mesh->mNumBones; j++)
      {
        const aiBone* bone = mesh->mBones[j];

        inverseBinds.emplace(bone->mName.C_Str(), toGlm(bone->mOffsetMatrix));
      }
    }

    if (inverseBinds.empty())
    {
      return;
    }

    m_skeleton = std::make_shared<Skeleton>();

    // parentIndex is the nearest ancestor that is itself a bone, so nodes that
    // merely sit between bones do not occupy palette slots. Their transforms
    // are folded into the child's rest local below.
    const auto walk = [&](auto&& self, const aiNode* node, const int parentIndex,
                          const glm::mat4& carried) -> void {
      const glm::mat4 local = carried * toGlm(node->mTransformation);

      int index = parentIndex;
      glm::mat4 passDown = local;

      if (const auto found = inverseBinds.find(node->mName.C_Str()); found != inverseBinds.end())
      {
        m_skeleton->addBone({
          .name = node->mName.C_Str(),
          .parentIndex = parentIndex,
          .inverseBind = found->second,
          .restLocal = local
        });

        index = static_cast<int>(m_skeleton->getBoneCount()) - 1;
        passDown = glm::mat4(1.0f);
      }

      for (unsigned int i = 0; i < node->mNumChildren; i++)
      {
        self(self, node->mChildren[i], index, passDown);
      }
    };

    walk(walk, scene->mRootNode, -1, glm::mat4(1.0f));

    if (m_skeleton->getBoneCount() > MAX_BONES)
    {
      throw std::runtime_error(
        "Skeleton has " + std::to_string(m_skeleton->getBoneCount()) +
        " bones, which exceeds MAX_BONES (" + std::to_string(MAX_BONES) + ")"
      );
    }
  }

  void Model::processNode(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          const vk::CommandPool& commandPool,
                          const aiNode* node,
                          const aiScene* scene,
                          const glm::mat4& parentTransform)
  {
    const glm::mat4 transform = parentTransform * toGlm(node->mTransformation);

    for (unsigned int i = 0; i < node->mNumMeshes; i++)
    {
      processMesh(logicalDevice, commandPool, scene->mMeshes[node->mMeshes[i]], transform);
    }

    for (unsigned int i = 0; i < node->mNumChildren; i++)
    {
      processNode(logicalDevice, commandPool, node->mChildren[i], scene, transform);
    }
  }

  void Model::processMesh(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          const vk::CommandPool& commandPool,
                          const aiMesh* mesh,
                          const glm::mat4& transform)
  {
    // A skinned mesh's vertices are already in the space its bone offset
    // matrices expect, so the node transform must not be baked in -- the
    // palette places the geometry instead. Posing a pre-transformed skinned
    // mesh would deform it about the wrong origin.
    const bool skinned = mesh->HasBones() && m_skeleton;

    auto vertices = loadVertices(mesh, skinned ? glm::mat4(1.0f) : transform);
    auto indices = loadIndices(mesh);

    if (vertices.empty() || indices.empty())
    {
      return;
    }

    if (skinned)
    {
      applyBoneWeights(mesh, vertices);
    }

    m_meshes.push_back(std::make_shared<Mesh>(
      logicalDevice,
      commandPool,
      std::move(vertices),
      std::move(indices),
      mesh->mMaterialIndex
    ));
  }

  std::vector<Vertex> Model::loadVertices(const aiMesh* mesh,
                                          const glm::mat4& transform)
  {
    // Normals need the inverse transpose so that a non-uniformly scaled node
    // does not shear them away from the surface.
    const auto normalMatrix = glm::mat3(glm::transpose(glm::inverse(transform)));

    const bool hasNormals = mesh->HasNormals();
    const bool hasTexCoords = mesh->HasTextureCoords(0);
    const bool hasTangents = mesh->HasTangentsAndBitangents();
    const bool hasColours = mesh->HasVertexColors(0);

    std::vector<Vertex> vertices;
    vertices.reserve(mesh->mNumVertices);

    for (unsigned int i = 0; i < mesh->mNumVertices; i++)
    {
      const auto position = transform * glm::vec4(
        mesh->mVertices[i].x,
        mesh->mVertices[i].y,
        mesh->mVertices[i].z,
        1.0f
      );

      Vertex vertex {
        .pos = glm::vec3(position)
      };

      if (hasNormals)
      {
        vertex.normal = glm::normalize(normalMatrix * glm::vec3(
          mesh->mNormals[i].x,
          mesh->mNormals[i].y,
          mesh->mNormals[i].z
        ));
      }

      // A mesh without UVs is legal; sampling a texture with (0, 0) is far
      // better than dereferencing a null channel, which is what the loader
      // used to do.
      if (hasTexCoords)
      {
        vertex.texCoord = {
          mesh->mTextureCoords[0][i].x,
          mesh->mTextureCoords[0][i].y
        };
      }

      // COLOR_0 carries baked ambient occlusion for this model set. Only the
      // red channel is read; the generator writes grey.
      if (hasColours)
      {
        vertex.occlusion = mesh->mColors[0][i].r;
        // Green carries the pose response, remapped out of [0, 1] because
        // vertex colours cannot store the negative half directly.
        vertex.flexResponse = mesh->mColors[0][i].g * 2.0f - 1.0f;
      }

      if (hasTangents)
      {
        const auto tangent = glm::normalize(normalMatrix * glm::vec3(
          mesh->mTangents[i].x,
          mesh->mTangents[i].y,
          mesh->mTangents[i].z
        ));

        const auto bitangent = normalMatrix * glm::vec3(
          mesh->mBitangents[i].x,
          mesh->mBitangents[i].y,
          mesh->mBitangents[i].z
        );

        // Store handedness rather than the bitangent itself; the shader
        // reconstructs it with a cross product, which is cheaper than another
        // vertex attribute and stays orthogonal after interpolation.
        const float handedness = glm::dot(glm::cross(vertex.normal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;

        vertex.tangent = glm::vec4(tangent, handedness);
      }

      vertices.push_back(vertex);
    }

    return vertices;
  }

  std::vector<uint32_t> Model::loadIndices(const aiMesh* mesh)
  {
    std::vector<uint32_t> indices;
    indices.reserve(static_cast<size_t>(mesh->mNumFaces) * 3);

    for (unsigned int i = 0; i < mesh->mNumFaces; i++)
    {
      const aiFace face = mesh->mFaces[i];

      for (unsigned int j = 0; j < face.mNumIndices; j++)
      {
        indices.push_back(face.mIndices[j]);
      }
    }

    return indices;
  }

  void Model::applyBoneWeights(const aiMesh* mesh,
                               std::vector<Vertex>& vertices) const
  {
    // Tracks how many influences each vertex has taken so far. Vertex carries
    // four slots; anything beyond that is dropped and the rest renormalised,
    // which is standard for linear blend skinning.
    std::vector<uint32_t> influenceCounts(vertices.size(), 0);

    for (unsigned int i = 0; i < mesh->mNumBones; i++)
    {
      const aiBone* bone = mesh->mBones[i];

      const int boneIndex = m_skeleton->findBone(bone->mName.C_Str());
      if (boneIndex < 0)
      {
        continue;
      }

      for (unsigned int j = 0; j < bone->mNumWeights; j++)
      {
        const aiVertexWeight& weight = bone->mWeights[j];

        if (weight.mVertexId >= vertices.size() || weight.mWeight <= 0.0f)
        {
          continue;
        }

        uint32_t& slot = influenceCounts[weight.mVertexId];
        if (slot >= 4)
        {
          continue;
        }

        Vertex& vertex = vertices[weight.mVertexId];
        vertex.boneIds[static_cast<glm::length_t>(slot)] = static_cast<uint32_t>(boneIndex);
        vertex.boneWeights[static_cast<glm::length_t>(slot)] = weight.mWeight;

        slot++;
      }
    }

    for (auto& vertex : vertices)
    {
      const float total = vertex.boneWeights.x + vertex.boneWeights.y +
                          vertex.boneWeights.z + vertex.boneWeights.w;

      if (total > 0.0f)
      {
        vertex.boneWeights /= total;
      }
    }
  }

  void Model::draw(const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    for (const auto& mesh : m_meshes)
    {
      mesh->draw(commandBuffer);
    }
  }

  const std::vector<std::shared_ptr<Mesh>>& Model::getMeshes() const
  {
    return m_meshes;
  }

  const std::vector<MaterialDesc>& Model::getMaterials() const
  {
    return m_materials;
  }

  const MaterialDesc& Model::getMaterial(const uint32_t materialIndex) const
  {
    if (materialIndex >= m_materials.size())
    {
      return EMPTY_MATERIAL;
    }

    return m_materials[materialIndex];
  }

  const std::shared_ptr<Skeleton>& Model::getSkeleton() const
  {
    return m_skeleton;
  }

  bool Model::isSkinned() const
  {
    return m_skeleton != nullptr && m_skeleton->getBoneCount() > 0;
  }

} // namespace vke
