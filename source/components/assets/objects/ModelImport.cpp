#include "ModelImport.h"
#include "ModelIOSystem.h"
#include <assimp/Importer.hpp>
#include <assimp/GltfMaterial.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/mat4x4.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

  // The extensions Assimp's glTF importers take
  [[nodiscard]] bool isGltf(const std::string_view path)
  {
    std::string extension(path.substr(std::min(path.rfind('.'), path.size())));
    std::ranges::transform(extension, extension.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });

    constexpr std::array<std::string_view, 3> extensions { ".gltf", ".glb", ".vrm" };

    return std::ranges::find(extensions, extension) != extensions.end();
  }

  void appendVertices(const aiMesh* mesh,
                      const glm::mat4& orientationMatrix,
                      std::vector<vke::Vertex>& vertices)
  {
    for (unsigned int i = 0; i < mesh->mNumVertices; i++)
    {
      vke::Vertex vertex = vke::readMeshVertex(mesh, i);
      vertex.pos = orientationMatrix * glm::vec4(vertex.pos, 1.0f);
      vertex.normal = orientationMatrix * glm::vec4(vertex.normal, 1.0f);

      vertices.push_back(vertex);
    }
  }

  void appendTriangles(const aiMesh* mesh,
                       const uint32_t firstVertex,
                       std::vector<uint32_t>& indices)
  {
    for (unsigned int i = 0; i < mesh->mNumFaces; i++)
    {
      const aiFace& face = mesh->mFaces[i];

      if (face.mNumIndices != 3)
      {
        continue;
      }

      for (unsigned int j = 0; j < 3; j++)
      {
        indices.push_back(firstVertex + face.mIndices[j]);
      }
    }
  }

  [[noreturn]] void throwImportError(const Assimp::Importer& importer,
                                     const std::string& path)
  {
    throw std::runtime_error("Assimp Error (" + path + "): " + std::string(importer.GetErrorString()));
  }

} // namespace

namespace vke {

  const unsigned int sharedModelPostProcessing = aiProcess_Triangulate | aiProcess_GenSmoothNormals |
                                                 aiProcess_FlipUVs | aiProcess_SortByPType;

  const aiScene* readModelScene(Assimp::Importer& importer,
                                const std::string& path,
                                const unsigned int postProcessing)
  {
    if (isGltf(path))
    {
      // The importer deletes its handler
      importer.SetIOHandler(std::make_unique<ModelIOSystem>(path).release());
    }

    const aiScene* scene = importer.ReadFile(path.c_str(), postProcessing);

    if (!scene || !scene->mRootNode)
    {
      throwImportError(importer, path);
    }

    return scene;
  }

  Vertex readMeshVertex(const aiMesh* mesh,
                        const unsigned int index)
  {
    Vertex vertex {
      .pos = {
        mesh->mVertices[index].x,
        mesh->mVertices[index].y,
        mesh->mVertices[index].z
      },
      .normal = { 0.0f, 1.0f, 0.0f },
      .texCoord = { 0.0f, 0.0f }
    };

    if (mesh->HasNormals())
    {
      vertex.normal = { mesh->mNormals[index].x, mesh->mNormals[index].y, mesh->mNormals[index].z };
    }

    if (mesh->HasTextureCoords(0))
    {
      vertex.texCoord = { mesh->mTextureCoords[0][index].x, mesh->mTextureCoords[0][index].y };
    }

    return vertex;
  }

  bool isDoubleSided(const aiScene* scene,
                     const aiMesh* mesh)
  {
    int twoSided = 0;

    return mesh->mMaterialIndex < scene->mNumMaterials &&
           scene->mMaterials[mesh->mMaterialIndex]->Get(AI_MATKEY_TWOSIDED, twoSided) == aiReturn_SUCCESS &&
           twoSided != 0;
  }

  float maskCutoff(const aiScene* scene,
                   const aiMesh* mesh)
  {
    aiString mode;

    if (mesh->mMaterialIndex >= scene->mNumMaterials ||
        scene->mMaterials[mesh->mMaterialIndex]->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) != aiReturn_SUCCESS ||
        std::string_view(mode.C_Str()) != "MASK")
    {
      return 0.0f;
    }

    // glTF's default
    float cutoff = 0.5f;
    static_cast<void>(scene->mMaterials[mesh->mMaterialIndex]->Get(AI_MATKEY_GLTF_ALPHACUTOFF, cutoff));

    return std::isfinite(cutoff) && cutoff > 0.0f ? cutoff : 0.0f;
  }

  std::string absoluteModelPath(const std::string& path)
  {
    try
    {
      const std::u8string absolute = std::filesystem::absolute(std::u8string(path.begin(), path.end())).u8string();

      return { absolute.begin(), absolute.end() };
    }
    catch (const std::exception&)
    {
      return path;
    }
  }

  ImportedModel importModel(const std::string& path,
                            const glm::quat orientation)
  {
    Assimp::Importer importer;
    const aiScene* scene = readModelScene(importer, path,
      sharedModelPostProcessing | aiProcess_CalcTangentSpace | aiProcess_PreTransformVertices);

    if (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE)
    {
      throwImportError(importer, path);
    }

    return importModel(scene, path, orientation);
  }

  ImportedModel importModel(const aiScene* scene,
                            const std::string& name,
                            const glm::quat orientation)
  {
    if (!scene || scene->mNumMeshes == 0)
    {
      throw std::runtime_error("Model has no meshes: " + name);
    }

    const auto orientationMatrix = glm::mat4(orientation);

    ImportedModel model;

    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; meshIndex++)
    {
      const aiMesh* mesh = scene->mMeshes[meshIndex];

      if (!(mesh->mPrimitiveTypes & aiPrimitiveType_TRIANGLE))
      {
        continue;
      }

      const auto firstVertex = static_cast<uint32_t>(model.vertices.size());
      appendVertices(mesh, orientationMatrix, model.vertices);
      appendTriangles(mesh, firstVertex, model.indices);
      model.doubleSided = model.doubleSided || isDoubleSided(scene, mesh);
      model.alphaCutoff = std::max(model.alphaCutoff, maskCutoff(scene, mesh));
    }

    if (model.indices.empty())
    {
      throw std::runtime_error("Model has no triangles: " + name);
    }

    return model;
  }

} // namespace vke
