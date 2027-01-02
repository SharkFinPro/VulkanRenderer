#include "RiggedModelFile.h"
#include "ModelFile.h"
#include "ModelImport.h"
#include "RigClipReader.h"
#include "RigDefects.h"
#include "RigMatrix.h"
#include "RigPose.h"
#include "RigShapeReader.h"
#include "RigSkinReader.h"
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
#include <limits>
#include <memory>
#include <optional>
#include <span>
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
  constexpr uint32_t s_none = std::numeric_limits<uint32_t>::max();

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
    // Where skinned meshes are kept whole
    std::optional<vke::RigSkinReader> skin;
    // The first bone of each name, and the names that more than one has
    std::unordered_map<std::string, uint32_t> bonesByName;
    std::unordered_set<std::string> repeatedNames;
    // How many nodes have had each skinned mesh
    std::unordered_map<unsigned int, unsigned int> skinnedUses;
  };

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
    const glm::mat4 matrix = vke::toGlm(node->mTransformation);
    vke::BoneTransform rest;
    const bool finite = vke::isFiniteMatrix(matrix);
    const bool exact = finite && decompose(matrix, rest);

    if (!finite || !std::isfinite(rest.scale))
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
                    const std::string& name,
                    const uint32_t bone)
  {
    if (!reader.bonesByName.try_emplace(name, bone).second && reader.repeatedNames.insert(name).second)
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
    registerName(reader, name, bone);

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

  // The joint each vertex follows, by its index in the mesh
  struct VertexJoints {
    std::vector<uint32_t> joint;
    size_t blended = 0;
    size_t unweighted = 0;
  };

  // What the joints seen so far weigh on a vertex
  struct Influence {
    // The last joint that had the vertex, what it weighs there in all, and how many joints have had it
    uint32_t last = s_none;
    float sum = 0.0f;
    uint32_t joints = 0;
    float strongest = 0.0f;
  };

  // Joints come one after another, so that the earlier of two equal ones stays. strongest is the vertex's joint.
  void addWeight(Influence& influence,
                 const uint32_t joint,
                 const float weight,
                 uint32_t& strongest)
  {
    if (influence.last != joint)
    {
      influence.last = joint;
      influence.sum = 0.0f;
      ++influence.joints;
    }

    influence.sum += weight;

    if (influence.sum > influence.strongest)
    {
      influence.strongest = influence.sum;
      strongest = joint;
    }
  }

  [[nodiscard]] VertexJoints strongestJoints(const aiMesh* mesh)
  {
    VertexJoints result { .joint = std::vector<uint32_t>(mesh->mNumVertices, s_none) };
    std::vector<Influence> influences(mesh->mNumVertices);

    for (unsigned int joint = 0; joint < mesh->mNumBones; ++joint)
    {
      const aiBone* bone = mesh->mBones[joint];

      for (unsigned int i = 0; i < bone->mNumWeights; ++i)
      {
        const aiVertexWeight& weight = bone->mWeights[i];

        // Assimp gives a joint without vertices one weight of 0
        if (weight.mVertexId < mesh->mNumVertices && weight.mWeight > 0.0f)
        {
          addWeight(influences[weight.mVertexId], joint, weight.mWeight, result.joint[weight.mVertexId]);
        }
      }
    }

    result.blended = static_cast<size_t>(std::ranges::count_if(influences, [](const Influence& influence) {
      return influence.joints > 1;
    }));
    result.unweighted = static_cast<size_t>(std::ranges::count(result.joint, s_none));
    std::ranges::replace(result.joint, s_none, 0u);

    return result;
  }

  void warnOfJoints(RigReader& reader,
                    const aiMesh* mesh,
                    const VertexJoints& joints)
  {
    const std::string name = "mesh \"" + std::string(mesh->mName.C_Str()) + "\": ";

    if (joints.unweighted > 0)
    {
      reader.file.warnings.push_back(name + std::to_string(joints.unweighted) +
                                     " vertices have no joint and follow the first one");
    }

    if (joints.blended > 0)
    {
      reader.file.warnings.push_back(name + std::to_string(joints.blended) + " vertices have more than one joint and "
                                     "will show gaps at joints until skinned meshes are supported");
    }
  }

  // The rig's bone for each joint that a vertex follows
  [[nodiscard]] std::vector<uint32_t> bonesOfJoints(const RigReader& reader,
                                                    const aiMesh* mesh,
                                                    const VertexJoints& joints)
  {
    std::vector<uint32_t> bones(mesh->mNumBones, s_none);

    for (const uint32_t joint : joints.joint)
    {
      if (bones[joint] != s_none)
      {
        continue;
      }

      bones[joint] = vke::boneOfJoint(mesh, joint, reader.bonesByName, reader.path);
    }

    return bones;
  }

  // Takes a mesh's vertices into a joint's space
  struct JointSpace {
    glm::mat4 position;
    vke::NormalTransform normal;
  };

  [[nodiscard]] JointSpace jointSpace(const RigReader& reader,
                                      const aiBone* joint)
  {
    const glm::mat4 bind = vke::toGlm(joint->mOffsetMatrix);

    if (!vke::isFiniteMatrix(bind))
    {
      throw std::runtime_error("Model has an inverse bind matrix that is not finite: " + reader.path);
    }

    return { .position = bind, .normal = vke::normalTransform(glm::dmat3(glm::mat3(bind))) };
  }

  [[nodiscard]] vke::Vertex toJointSpace(vke::Vertex vertex,
                                         const JointSpace& space)
  {
    vertex.pos = glm::vec3(space.position * glm::vec4(vertex.pos, 1.0f));
    vertex.normal = vke::transformNormal(space.normal, vertex.normal);

    return vertex;
  }

  // The mesh's triangles by the joint of their first vertex
  [[nodiscard]] std::vector<std::vector<const aiFace*>> trianglesOfJoints(const aiMesh* mesh,
                                                                          const VertexJoints& joints)
  {
    std::vector<std::vector<const aiFace*>> triangles(mesh->mNumBones);

    for (unsigned int i = 0; i < mesh->mNumFaces; ++i)
    {
      const aiFace& face = mesh->mFaces[i];

      if (face.mNumIndices == 3)
      {
        triangles[joints.joint[face.mIndices[0]]].push_back(&face);
      }
    }

    return triangles;
  }

  // remap holds s_none for every vertex of the mesh, before and after
  void appendJointTriangles(const aiMesh* mesh,
                            const std::vector<const aiFace*>& triangles,
                            const JointSpace& space,
                            std::vector<uint32_t>& remap,
                            PartBuilder& builder)
  {
    std::vector<unsigned int> used;

    for (const aiFace* face : triangles)
    {
      for (unsigned int i = 0; i < 3; ++i)
      {
        // A mirrored triangle is turned around, so that it still faces along its normals as a part's others do
        const unsigned int vertex = face->mIndices[space.normal.mirrored ? 2 - i : i];

        if (remap[vertex] == s_none)
        {
          remap[vertex] = static_cast<uint32_t>(builder.vertices.size());
          used.push_back(vertex);
          builder.vertices.push_back(toJointSpace(vke::readMeshVertex(mesh, vertex), space));
        }

        builder.indices.push_back(remap[vertex]);
      }
    }

    for (const unsigned int vertex : used)
    {
      remap[vertex] = s_none;
    }
  }

  void appendSkinnedMesh(RigReader& reader,
                         const aiMesh* mesh)
  {
    const VertexJoints joints = strongestJoints(mesh);
    warnOfJoints(reader, mesh, joints);
    vke::describeSkinDefects(*mesh, reader.file.warnings);

    const std::vector<uint32_t> bones = bonesOfJoints(reader, mesh, joints);
    const auto triangles = trianglesOfJoints(mesh, joints);
    std::vector<uint32_t> remap(mesh->mNumVertices, s_none);

    for (unsigned int joint = 0; joint < mesh->mNumBones; ++joint)
    {
      if (triangles[joint].empty())
      {
        continue;
      }

      PartBuilder& builder = reader.builders[bones[joint]];
      const JointSpace space = jointSpace(reader, mesh->mBones[joint]);
      appendJointTriangles(mesh, triangles[joint], space, remap, builder);
      addMaterial(reader, mesh, builder);
    }
  }

  void warnOfShapes(RigReader& reader,
                    const aiMesh* mesh)
  {
    if (mesh->mNumAnimMeshes > 0)
    {
      reader.file.warnings.push_back("mesh \"" + std::string(mesh->mName.C_Str()) +
                                     "\": only a skin that is kept whole has shape keys, its are skipped");
    }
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

    if (!mesh->HasBones())
    {
      appendRigidMesh(reader, mesh, reader.builders[bone]);
      warnOfShapes(reader, mesh);
      return;
    }

    // Its joints place it, whichever node has it
    const unsigned int uses = ++reader.skinnedUses[meshIndex];

    if (uses == 1 && reader.skin)
    {
      reader.skin->append(mesh, bone, reader.file.warnings);
    }
    else if (uses == 1)
    {
      appendSkinnedMesh(reader, mesh);
      warnOfShapes(reader, mesh);
    }
    else if (uses == 2)
    {
      reader.file.warnings.push_back("mesh \"" + std::string(mesh->mName.C_Str()) +
                                     "\" is skinned and on several nodes: it is read once, with one skin");
    }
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

  void readClips(RigReader& reader,
                 const glm::quat orientation,
                 const float sampleRate)
  {
    reader.file.clips = vke::readRigClips({ .scene = reader.scene,
                                            .path = reader.path,
                                            .bonesByName = reader.bonesByName,
                                            .bones = reader.file.bones,
                                            .orientation = orientation,
                                            .sampleRate = sampleRate },
                                          reader.file.warnings);
  }

  void readShapeWeights(RigReader& reader)
  {
    const std::span<const vke::SkinShape> shapes = reader.file.skin ? reader.file.skin->shapes.shapes
                                                                    : std::span<const vke::SkinShape>();
    vke::readShapeTracks(reader.scene, reader.path, reader.bonesByName, shapes, reader.file.clips,
                         reader.file.warnings);
  }

  void readParts(RigReader& reader,
                 const vke::SkinnedMeshes skinnedMeshes)
  {
    if (skinnedMeshes == vke::SkinnedMeshes::keep)
    {
      reader.skin.emplace(reader.scene, reader.path, reader.bonesByName,
                          vke::resolveRestPose(reader.file.bones));
    }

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

    if (reader.skin)
    {
      reader.file.skin = reader.skin->finish();
    }

    if (reader.file.parts.empty() && !reader.file.skin)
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
                                      const glm::quat orientation,
                                      const float sampleRate,
                                      const SkinnedMeshes skinnedMeshes)
  {
    requireArgument(path, "readRiggedModelFile", "path");

    if (!std::isfinite(sampleRate) || sampleRate <= 0.0f)
    {
      throw std::invalid_argument("readRiggedModelFile: sampleRate must be finite and above 0");
    }

    Assimp::Importer importer;
    RigReader reader;
    reader.path = path;
    reader.scene = readModelScene(importer, path, sharedModelPostProcessing);

    // A file of animations alone has no meshes, and is flagged incomplete for that
    const bool hasMeshes = reader.scene->mNumMeshes > 0;

    if (!hasMeshes && !reader.scene->HasAnimations())
    {
      throw std::runtime_error("Model has no meshes: " + reader.path);
    }

    if (hasMeshes && (reader.scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE))
    {
      throw std::runtime_error("Model is incomplete: " + reader.path);
    }

    appendBones(reader, reader.scene->mRootNode, -1, "node");

    // Before the root's rest is turned, as the clips turn what they sample themselves
    readClips(reader, orientation, sampleRate);

    BoneTransform& root = reader.file.bones.front().rest;
    root.rotation = orientation * root.rotation;
    root.translation = orientation * root.translation;

    if (hasMeshes)
    {
      readParts(reader, skinnedMeshes);
    }

    // Once the skin has its shapes
    readShapeWeights(reader);

    reader.file.path = absoluteModelPath(path);
    reader.file.orientation = orientation;

    return std::move(reader.file);
  }

} // namespace vke
