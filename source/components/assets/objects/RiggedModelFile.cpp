#include "RiggedModelFile.h"
#include "ModelFile.h"
#include "ModelImport.h"
#include "utilities/RequireArgument.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

  // How far a transform's axes may be from equally long and square to each other, relative to their length
  constexpr double s_shearTolerance = 1e-3;
  // The determinant of unit axes below which they count as dependent
  constexpr double s_dependentAxes = 1e-6;
  // Enough for axes that are barely independent; others settle in a few
  constexpr int s_polarIterations = 32;

  struct PartBuilder {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
    bool doubleSided = false;
    float alphaCutoff = 0.0f;
  };

  struct RigReader {
    std::string path;
    const aiScene* scene = nullptr;
    vke::RiggedModelFile file;
    // One of each for every bone
    std::vector<const aiNode*> nodes;
    std::vector<PartBuilder> builders;
    // How many bones have each name
    std::unordered_map<std::string, uint32_t> names;
    std::unordered_set<unsigned int> skinnedMeshes;
  };

  // Assimp's matrices are row-major, glm's column-major
  [[nodiscard]] glm::mat4 toGlm(const aiMatrix4x4& m)
  {
    return {
      m.a1, m.b1, m.c1, m.d1,
      m.a2, m.b2, m.c2, m.d2,
      m.a3, m.b3, m.c3, m.d3,
      m.a4, m.b4, m.c4, m.d4
    };
  }

  [[nodiscard]] bool isFinite(const glm::mat4& matrix)
  {
    for (int column = 0; column < 4; ++column)
    {
      for (int row = 0; row < 4; ++row)
      {
        if (!std::isfinite(matrix[column][row]))
        {
          return false;
        }
      }
    }

    return true;
  }

  // Whether the unit axes are square to each other and were equally long
  [[nodiscard]] bool isSimilarity(const glm::dmat3& axes,
                                  const glm::dvec3 lengths,
                                  const double length)
  {
    const glm::dvec3 stretch = glm::abs(lengths - length);
    const glm::dvec3 shear = glm::abs(glm::dvec3(glm::dot(axes[0], axes[1]),
                                                 glm::dot(axes[1], axes[2]),
                                                 glm::dot(axes[2], axes[0])));

    return std::max({ stretch.x, stretch.y, stretch.z }) <= s_shearTolerance * length &&
           std::max({ shear.x, shear.y, shear.z }) <= s_shearTolerance;
  }

  // Newton's iteration for the polar decomposition, for axes of a positive determinant
  [[nodiscard]] glm::dmat3 nearestRotation(glm::dmat3 rotation)
  {
    for (int i = 0; i < s_polarIterations; ++i)
    {
      rotation = (rotation + glm::transpose(glm::inverse(rotation))) * 0.5;
    }

    return rotation;
  }

  // False if the matrix has more than a BoneTransform holds, which is then dropped
  [[nodiscard]] bool decompose(const glm::mat4& matrix,
                               vke::BoneTransform& transform)
  {
    const glm::dmat3 linear { glm::mat3(matrix) };
    const glm::dvec3 lengths { glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2]) };
    const double sign = glm::determinant(linear) < 0.0 ? -1.0 : 1.0;
    const double length = (lengths.x + lengths.y + lengths.z) / 3.0;

    transform.translation = glm::vec3(matrix[3]);
    transform.scale = static_cast<float>(sign * length);

    if (length == 0.0)
    {
      return true;
    }

    // A mirror is left to the sign of the scale
    glm::dmat3 axes(0.0);

    for (int i = 0; i < 3; ++i)
    {
      axes[i] = lengths[i] > 0.0 ? linear[i] / (sign * lengths[i]) : glm::dvec3(0.0);
    }

    // The two axes of a flat transform give the third
    for (int i = 0; i < 3; ++i)
    {
      axes[i] = lengths[i] > 0.0 ? axes[i] : glm::cross(axes[(i + 1) % 3], axes[(i + 2) % 3]);
    }

    if (std::abs(glm::determinant(axes)) < s_dependentAxes)
    {
      return false;
    }

    transform.rotation = glm::quat(glm::normalize(glm::quat_cast(nearestRotation(axes))));

    return isSimilarity(axes, lengths, length);
  }

  [[nodiscard]] vke::BoneTransform readRest(RigReader& reader,
                                            const aiNode* node,
                                            const std::string& name)
  {
    const glm::mat4 matrix = toGlm(node->mTransformation);
    vke::BoneTransform rest;
    const bool exact = isFinite(matrix) && decompose(matrix, rest);

    if (!isFinite(matrix) || !std::isfinite(rest.scale))
    {
      throw std::runtime_error("Model has a node transform that is not finite: " + reader.path);
    }

    if (!exact)
    {
      reader.file.warnings.push_back("bone \"" + name + "\" has non-uniform scale or shear, which is dropped");
    }

    return rest;
  }

  void registerName(RigReader& reader,
                    const std::string& name)
  {
    if (++reader.names[name] == 2)
    {
      reader.file.warnings.push_back("several nodes are named \"" + name +
                                     "\": what is bound by name goes to the first");
    }
  }

  // Depth first, each node before its children. unnamed is the name the node gets if it has none.
  void appendBones(RigReader& reader,
                   const aiNode* node,
                   const int32_t parent,
                   const std::string& unnamed)
  {
    if (reader.nodes.size() >= vke::maxRigBones)
    {
      throw std::runtime_error("Model has more than " + std::to_string(vke::maxRigBones) + " nodes: " + reader.path);
    }

    const auto bone = static_cast<uint32_t>(reader.nodes.size());
    const std::string name = node->mName.length > 0 ? std::string(node->mName.C_Str()) : unnamed;

    reader.nodes.push_back(node);
    reader.file.bones.push_back({ .name = name, .parent = parent, .rest = readRest(reader, node, name) });
    registerName(reader, name);

    for (unsigned int i = 0; i < node->mNumChildren; ++i)
    {
      appendBones(reader, node->mChildren[i], static_cast<int32_t>(bone), unnamed + "_" + std::to_string(i));
    }
  }

  void addMaterial(const RigReader& reader,
                   const aiMesh* mesh,
                   PartBuilder& builder)
  {
    builder.doubleSided = builder.doubleSided || vke::isDoubleSided(reader.scene, mesh);
    builder.alphaCutoff = std::max(builder.alphaCutoff, vke::maskCutoff(reader.scene, mesh));
  }

  void appendRigidMesh(const RigReader& reader,
                       const aiMesh* mesh,
                       PartBuilder& builder)
  {
    const auto firstVertex = static_cast<uint32_t>(builder.vertices.size());

    for (unsigned int i = 0; i < mesh->mNumVertices; ++i)
    {
      builder.vertices.push_back(vke::readMeshVertex(mesh, i));
    }

    for (unsigned int i = 0; i < mesh->mNumFaces; ++i)
    {
      const aiFace& face = mesh->mFaces[i];

      if (face.mNumIndices != 3)
      {
        continue;
      }

      for (unsigned int j = 0; j < 3; ++j)
      {
        builder.indices.push_back(firstVertex + face.mIndices[j]);
      }
    }

    addMaterial(reader, mesh, builder);
  }

  void appendMesh(RigReader& reader,
                  const unsigned int meshIndex,
                  const uint32_t bone)
  {
    const aiMesh* mesh = reader.scene->mMeshes[meshIndex];

    if (!(mesh->mPrimitiveTypes & aiPrimitiveType_TRIANGLE))
    {
      return;
    }

    if (mesh->HasBones() && reader.skinnedMeshes.insert(meshIndex).second)
    {
      reader.file.warnings.push_back("mesh \"" + std::string(mesh->mName.C_Str()) +
                                     "\" is skinned: it moves with its node, not with its joints");
    }

    appendRigidMesh(reader, mesh, reader.builders[bone]);
  }

  [[nodiscard]] vke::RigPart finishPart(PartBuilder& builder,
                                        const uint32_t bone)
  {
    vke::RigPart part;
    part.bone = bone;
    part.geometry = std::make_shared<const vke::ModelGeometry>(vke::ModelGeometry {
      .vertices = std::move(builder.vertices),
      .indices = std::move(builder.indices)
    });
    part.doubleSided = builder.doubleSided;
    part.alphaCutoff = builder.alphaCutoff;

    vke::requireTriangles(part.geometry->vertices, part.geometry->indices, "readRiggedModelFile");

    const vke::ModelMeasures measures = vke::measureModelGeometry(*part.geometry);
    part.bounds = measures.bounds;
    part.uvDensitySquared = measures.uvDensitySquared;

    return part;
  }

  void readParts(RigReader& reader)
  {
    reader.builders.resize(reader.nodes.size());

    for (uint32_t bone = 0; bone < reader.nodes.size(); ++bone)
    {
      const aiNode* node = reader.nodes[bone];

      for (unsigned int i = 0; i < node->mNumMeshes; ++i)
      {
        appendMesh(reader, node->mMeshes[i], bone);
      }
    }

    for (uint32_t bone = 0; bone < reader.builders.size(); ++bone)
    {
      if (!reader.builders[bone].indices.empty())
      {
        reader.file.parts.push_back(finishPart(reader.builders[bone], bone));
      }
    }

    if (reader.file.parts.empty())
    {
      throw std::runtime_error("Model has no triangles: " + reader.path);
    }
  }

} // namespace

namespace vke {

  bool modelFileHasRig(const char* path)
  {
    requireArgument(path, "modelFileHasRig", "path");

    Assimp::Importer importer;
    const aiScene* scene = readModelScene(importer, path, 0);

    return scene->HasAnimations() ||
           std::any_of(scene->mMeshes, scene->mMeshes + scene->mNumMeshes, [](const aiMesh* mesh) {
             return mesh->HasBones();
           });
  }

  RiggedModelFile readRiggedModelFile(const char* path,
                                      const glm::quat orientation)
  {
    requireArgument(path, "readRiggedModelFile", "path");

    Assimp::Importer importer;
    RigReader reader;
    reader.path = path;
    reader.scene = readModelScene(importer, path, sharedModelPostProcessing);

    if (reader.scene->mNumMeshes == 0)
    {
      throw std::runtime_error("Model has no meshes: " + reader.path);
    }

    if (reader.scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE)
    {
      throw std::runtime_error("Model is incomplete: " + reader.path);
    }

    appendBones(reader, reader.scene->mRootNode, -1, "node");

    BoneTransform& root = reader.file.bones.front().rest;
    root.rotation = orientation * root.rotation;
    root.translation = orientation * root.translation;

    readParts(reader);

    reader.file.path = absoluteModelPath(path);
    reader.file.orientation = orientation;

    return std::move(reader.file);
  }

} // namespace vke
