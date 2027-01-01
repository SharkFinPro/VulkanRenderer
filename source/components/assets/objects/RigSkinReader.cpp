#include "RigSkinReader.h"
#include "ModelFile.h"
#include "ModelImport.h"
#include "RigMatrix.h"
#include "RigPose.h"
#include "RigSkin.h"
#include <assimp/scene.h>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace {

  // What a SkinVertex can name
  constexpr size_t s_maxJoints = size_t { std::numeric_limits<uint16_t>::max() } + 1;
  // The determinant of unit axes below which a matrix counts as singular
  constexpr double s_dependentAxes = 1e-6;

  struct Weight {
    uint32_t vertex;
    vke::SkinInfluence influence;
  };

  // By vertex, then by joint, with one weight for each of a vertex's joints
  [[nodiscard]] std::vector<Weight> readWeights(const aiMesh* mesh)
  {
    std::vector<Weight> weights;

    for (unsigned int joint = 0; joint < mesh->mNumBones; ++joint)
    {
      const aiBone* bone = mesh->mBones[joint];

      for (unsigned int i = 0; i < bone->mNumWeights; ++i)
      {
        const aiVertexWeight& weight = bone->mWeights[i];

        // Assimp gives a joint without vertices one weight of 0
        if (weight.mVertexId < mesh->mNumVertices && weight.mWeight > 0.0f && std::isfinite(weight.mWeight))
        {
          weights.push_back({ .vertex = weight.mVertexId, .influence = { .joint = joint, .weight = weight.mWeight } });
        }
      }
    }

    std::ranges::stable_sort(weights, [](const Weight& a, const Weight& b) {
      return std::tie(a.vertex, a.influence.joint) < std::tie(b.vertex, b.influence.joint);
    });

    size_t count = 0;

    for (const Weight& weight : weights)
    {
      if (count > 0 && weights[count - 1].vertex == weight.vertex &&
          weights[count - 1].influence.joint == weight.influence.joint)
      {
        // Two finite weights may add up to more than a float holds
        float& sum = weights[count - 1].influence.weight;
        sum = std::min(sum + weight.influence.weight, std::numeric_limits<float>::max());
      }
      else
      {
        weights[count++] = weight;
      }
    }

    weights.resize(count);

    return weights;
  }

  struct MeshSkin {
    // Their joints are the mesh's
    std::vector<vke::SkinVertex> vertices;
    size_t unweighted = 0;
    // How many have more joints than are kept
    size_t reduced = 0;
  };

  [[nodiscard]] MeshSkin packWeights(const aiMesh* mesh)
  {
    const std::vector<Weight> weights = readWeights(mesh);
    MeshSkin skin;
    skin.vertices.reserve(mesh->mNumVertices);
    std::vector<vke::SkinInfluence> influences;
    auto next = weights.begin();

    for (uint32_t vertex = 0; vertex < mesh->mNumVertices; ++vertex)
    {
      influences.clear();

      for (; next != weights.end() && next->vertex == vertex; ++next)
      {
        influences.push_back(next->influence);
      }

      skin.unweighted += influences.empty() ? 1 : 0;
      skin.reduced += influences.size() > vke::s_skinInfluences ? 1 : 0;
      skin.vertices.push_back(vke::packSkinVertex(influences));
    }

    return skin;
  }

  void warnOfWeights(const aiMesh* mesh,
                     const MeshSkin& skin,
                     std::vector<std::string>& warnings)
  {
    const std::string name = "mesh \"" + std::string(mesh->mName.C_Str()) + "\": ";

    if (skin.unweighted > 0)
    {
      warnings.push_back(name + std::to_string(skin.unweighted) + " vertices have no joint and follow the first one");
    }

    if (skin.reduced > 0)
    {
      warnings.push_back(name + std::to_string(skin.reduced) + " vertices have more than " +
                         std::to_string(vke::s_skinInfluences) + " joints, of which the strongest are kept");
    }
  }

  // Whether each of the mesh's joints has a vertex
  [[nodiscard]] std::vector<bool> usedJoints(const aiMesh* mesh,
                                             const MeshSkin& skin)
  {
    std::vector<bool> used(mesh->mNumBones, false);

    for (const vke::SkinVertex& vertex : skin.vertices)
    {
      for (size_t i = 0; i < vke::s_skinInfluences; ++i)
      {
        if (vertex.weights[i] > 0)
        {
          used[vertex.joints[i]] = true;
        }
      }
    }

    return used;
  }

  [[nodiscard]] bool isInvertible(const glm::dmat4& matrix)
  {
    const glm::dmat3 linear(matrix);
    const double lengths = glm::length(linear[0]) * glm::length(linear[1]) * glm::length(linear[2]);

    return std::abs(glm::determinant(linear)) > s_dependentAxes * lengths;
  }

} // namespace

namespace vke {

  uint32_t boneOfJoint(const aiMesh* mesh,
                       const unsigned int joint,
                       const BonesByName& bonesByName,
                       const std::string& path)
  {
    const std::string name = mesh->mBones[joint]->mName.C_Str();
    const auto found = bonesByName.find(name);

    if (found == bonesByName.end())
    {
      throw std::runtime_error("Model's joint \"" + name + "\" is no node of the scene: " + path);
    }

    return found->second;
  }

  RigSkinReader::RigSkinReader(const aiScene* scene,
                               const std::string& path,
                               const BonesByName& bonesByName,
                               std::vector<BoneTransform> restPose)
    : m_scene(scene),
      m_path(path),
      m_bonesByName(bonesByName),
      m_restPose(std::move(restPose))
  {}

  std::vector<RigSkinReader::MeshJoint> RigSkinReader::readJoints(const aiMesh* mesh,
                                                                  const std::vector<bool>& used) const
  {
    std::vector<MeshJoint> joints(mesh->mNumBones);

    for (unsigned int i = 0; i < mesh->mNumBones; ++i)
    {
      if (!used[i])
      {
        continue;
      }

      const glm::mat4 inverseBind = toGlm(mesh->mBones[i]->mOffsetMatrix);

      if (!isFiniteMatrix(inverseBind))
      {
        throw std::runtime_error("Model has an inverse bind matrix that is not finite: " + m_path);
      }

      joints[i] = { .bone = boneOfJoint(mesh, i, m_bonesByName, m_path), .inverseBind = glm::dmat4(inverseBind) };
    }

    return joints;
  }

  const RigSkinReader::BoundJoint* RigSkinReader::findBound(const MeshJoint& joint) const
  {
    const auto found = std::ranges::find_if(m_boundJoints, [&joint](const BoundJoint& bound) {
      return joint.bone == bound.bone && joint.inverseBind == bound.inverseBind;
    });

    return found == m_boundJoints.end() ? nullptr : &*found;
  }

  glm::dmat4 RigSkinReader::placeMesh(const std::vector<MeshJoint>& joints) const
  {
    for (const MeshJoint& joint : joints)
    {
      if (const BoundJoint* bound = findBound(joint))
      {
        return bound->placement;
      }
    }

    // By the first joint that says: all do where the mesh was bound in the rest pose
    for (const MeshJoint& joint : joints)
    {
      if (!joint.bone)
      {
        continue;
      }

      const glm::dmat4 placement = glm::dmat4(toMatrix(m_restPose[*joint.bone])) * joint.inverseBind;

      if (isInvertible(placement))
      {
        return placement;
      }
    }

    return glm::dmat4(1.0);
  }

  uint32_t RigSkinReader::takeJoint(const uint32_t bone,
                                    const glm::mat4& inverseBind)
  {
    // Meshes placed alike give the very same matrices (placeMesh); near ones only cost a joint more
    const auto found = std::ranges::find_if(m_skin.joints, [bone, &inverseBind](const SkinJoint& joint) {
      return joint.bone == bone && joint.inverseBind == inverseBind;
    });
    const auto index = static_cast<uint32_t>(found - m_skin.joints.begin());

    if (found == m_skin.joints.end())
    {
      if (index >= s_maxJoints)
      {
        throw std::runtime_error("Model has too many joints: " + m_path);
      }

      m_skin.joints.push_back({ .bone = bone, .inverseBind = inverseBind });
    }

    return index;
  }

  void RigSkinReader::appendTriangles(const aiMesh* mesh,
                                      const uint32_t firstVertex,
                                      const bool mirrored)
  {
    for (unsigned int i = 0; i < mesh->mNumFaces; ++i)
    {
      const aiFace& face = mesh->mFaces[i];

      if (face.mNumIndices != 3)
      {
        continue;
      }

      for (unsigned int j = 0; j < 3; ++j)
      {
        // A mirrored triangle is turned around, so that it still faces along its normals
        m_geometry.indices.push_back(firstVertex + face.mIndices[mirrored ? 2 - j : j]);
      }
    }
  }

  void RigSkinReader::appendVertices(const aiMesh* mesh,
                                     const std::vector<SkinVertex>& vertices,
                                     const std::vector<uint32_t>& joints,
                                     const glm::dmat4& placement)
  {
    const NormalTransform normals = normalTransform(glm::dmat3(placement));

    for (unsigned int i = 0; i < mesh->mNumVertices; ++i)
    {
      Vertex vertex = readMeshVertex(mesh, i);
      vertex.pos = glm::vec3(placement * glm::dvec4(vertex.pos, 1.0));
      vertex.normal = transformNormal(normals, vertex.normal);

      SkinVertex skin = vertices[i];

      for (size_t j = 0; j < s_skinInfluences; ++j)
      {
        if (skin.weights[j] == 0)
        {
          // Of a joint that is there, as whoever skins the vertex may read its matrix
          skin.joints[j] = skin.joints[0];
          continue;
        }

        skin.joints[j] = static_cast<uint16_t>(joints[skin.joints[j]]);
        SkinJoint& joint = m_skin.joints[skin.joints[j]];
        joint.bounds.expand(glm::vec3(joint.inverseBind * glm::vec4(vertex.pos, 1.0f)));
      }

      m_geometry.vertices.push_back(vertex);
      m_skin.vertices.push_back(skin);
    }
  }

  void RigSkinReader::append(const aiMesh* mesh,
                             std::vector<std::string>& warnings)
  {
    if (mesh->mNumBones > s_maxJoints)
    {
      throw std::runtime_error("Model has too many joints: " + m_path);
    }

    const MeshSkin skin = packWeights(mesh);
    warnOfWeights(mesh, skin, warnings);

    const std::vector<MeshJoint> meshJoints = readJoints(mesh, usedJoints(mesh, skin));

    // The joints take back what the vertices are moved by
    const glm::dmat4 placement = placeMesh(meshJoints);
    const glm::dmat4 fromPlacement = glm::inverse(placement);
    std::vector<uint32_t> joints(meshJoints.size(), 0);

    for (size_t i = 0; i < joints.size(); ++i)
    {
      const MeshJoint& joint = meshJoints[i];

      if (!joint.bone)
      {
        continue;
      }

      joints[i] = takeJoint(*joint.bone, glm::mat4(joint.inverseBind * fromPlacement));

      // One that flattens the mesh is the same in any units, so it does not tell where a mesh goes
      if (isInvertible(joint.inverseBind) && !findBound(joint))
      {
        m_boundJoints.push_back({ .bone = *joint.bone, .inverseBind = joint.inverseBind, .placement = placement });
      }
    }

    const auto firstVertex = static_cast<uint32_t>(m_geometry.vertices.size());
    appendVertices(mesh, skin.vertices, joints, placement);
    appendTriangles(mesh, firstVertex, normalTransform(glm::dmat3(placement)).mirrored);

    m_skin.doubleSided = m_skin.doubleSided || isDoubleSided(m_scene, mesh);
    m_skin.alphaCutoff = std::max(m_skin.alphaCutoff, maskCutoff(m_scene, mesh));
  }

  std::optional<RigSkin> RigSkinReader::finish()
  {
    RigSkin skin = std::exchange(m_skin, {});
    ModelGeometry geometry = std::exchange(m_geometry, {});
    m_boundJoints.clear();

    if (geometry.indices.empty())
    {
      return std::nullopt;
    }

    requireTriangles(geometry.vertices, geometry.indices, "readRiggedModelFile");

    const ModelMeasures measures = measureModelGeometry(geometry);
    skin.bounds = measures.bounds;
    skin.uvDensitySquared = measures.uvDensitySquared;
    skin.geometry = std::make_shared<const ModelGeometry>(std::move(geometry));

    return skin;
  }

} // namespace vke
