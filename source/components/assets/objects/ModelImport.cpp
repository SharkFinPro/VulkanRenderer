#include "ModelImport.h"
#include "ModelIOSystem.h"
#include <assimp/Importer.hpp>
#include <assimp/DefaultIOSystem.h>
#include <assimp/GltfMaterial.h>
#include <assimp/IOStream.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/mat4x4.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <limits>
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

  // Up to that many bytes more of the file, in blocks, since a broken file may claim any length
  [[nodiscard]] std::string readBytes(Assimp::IOStream& file,
                                      size_t left)
  {
    std::string bytes;
    std::array<char, 4096> block {};

    while (left > 0)
    {
      const size_t count = file.Read(block.data(), 1, std::min(left, block.size()));

      if (count == 0)
      {
        break;
      }

      bytes.append(block.data(), count);
      left -= count;
    }

    return bytes;
  }

  // The JSON of a glTF file, which in a binary one is the first chunk. Told by what is in the file, as Assimp does for an
  // extension it does not know. Empty for any other file and for one that cannot be read, which Assimp reports.
  [[nodiscard]] std::string readGltfJson(const std::string& path)
  {
    const std::unique_ptr<Assimp::IOStream> file(Assimp::DefaultIOSystem().Open(path.c_str(), "rb"));

    if (!file)
    {
      return {};
    }

    // The magic, the version and the length of the file, then the length and the type of the chunk
    constexpr size_t headerSize = 20;
    const std::string header = readBytes(*file, headerSize);

    if (!header.starts_with("glTF"))
    {
      return header.find('{') == std::string::npos
        ? std::string()
        : header + readBytes(*file, std::numeric_limits<size_t>::max());
    }

    size_t length = 0;

    for (size_t i = 0; header.size() == headerSize && i < 4; ++i)
    {
      length |= static_cast<size_t>(static_cast<unsigned char>(header[12 + i])) << (8 * i);
    }

    return readBytes(*file, length);
  }

  [[nodiscard]] size_t skipSpaces(const std::string_view json,
                                  const size_t position)
  {
    return std::min(json.find_first_not_of(" \t\r\n", position), json.size());
  }

  // The position of the quote that ends the string starting at the position, or the end of the text
  [[nodiscard]] size_t stringEnd(const std::string_view json,
                                 size_t position)
  {
    for (++position; position < json.size() && json[position] != '"'; ++position)
    {
      if (json[position] == '\\')
      {
        ++position;
      }
    }

    return std::min(position, json.size());
  }

  // Finds a skin without inverseBindMatrices in the JSON of a glTF file, knowing only how deep in it each key is
  class SkinScan {
  public:
    [[nodiscard]] bool findsSkinWithoutBindMatrices(const std::string_view json)
    {
      for (size_t i = 0; i < json.size(); ++i)
      {
        if (json[i] == '"')
        {
          const size_t end = stringEnd(json, i);
          readString(json, json.substr(i + 1, end - i - 1), skipSpaces(json, end + 1));
          i = end;
        }
        else if (json[i] == '{' || json[i] == '[')
        {
          ++m_depth;
          m_hasMatrices = m_hasMatrices && m_depth != s_skinDepth;
        }
        else if ((json[i] == '}' || json[i] == ']') && endsSkinWithoutBindMatrices())
        {
          return true;
        }
      }

      return false;
    }

  private:
    // In the file's object, its array of skins and the skin's object
    static constexpr int s_skinDepth = 3;

    int m_depth = 0;
    bool m_inSkins = false;
    bool m_hasMatrices = false;

    // Leaves an object or an array
    [[nodiscard]] bool endsSkinWithoutBindMatrices()
    {
      return m_depth-- == s_skinDepth && m_inSkins && !m_hasMatrices;
    }

    // next is the position of what follows the string, a colon if it is a key
    void readString(const std::string_view json,
                    const std::string_view text,
                    const size_t next)
    {
      if (next >= json.size() || json[next] != ':')
      {
        return;
      }

      if (m_depth == 1)
      {
        // glTF 1 has an object there, and Assimp does not read its skins
        const size_t value = skipSpaces(json, next + 1);
        m_inSkins = text == "skins" && value < json.size() && json[value] == '[';
      }
      else if (m_depth == s_skinDepth && text == "inverseBindMatrices")
      {
        m_hasMatrices = true;
      }
    }
  };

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
    // glTF lets a skin leave them out, but Assimp 6.0.6 reads through a null pointer then. Remove this, and what it calls,
    // once a release of Assimp has the fix (assimp/assimp#7246).
    if (SkinScan().findsSkinWithoutBindMatrices(readGltfJson(path)))
    {
      throw std::runtime_error("Model cannot be imported: " + path +
                               ": a skin without inverseBindMatrices is not supported yet");
    }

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
