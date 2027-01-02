// The checks of skinned meshes kept whole: what a pose makes of them against their cut parts and against blends worked
// out from the file, merged meshes, many bones and the bounds
#include "RigChecks.h"
#include "source/components/assets/objects/RigPose.h"
#include "source/components/assets/objects/RigSkin.h"
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  vke::RiggedModelFile readSkin(const std::string& path,
                                const glm::quat orientation = s_identity)
  {
    return vke::readRiggedModelFile(path.c_str(), orientation, vke::defaultClipSampleRate, vke::SkinnedMeshes::keep);
  }

  // The skin's vertices in a pose relative to the parents
  std::vector<vke::Vertex> poseSkin(const vke::RiggedModelFile& file,
                                    const std::vector<vke::BoneTransform>& local)
  {
    std::vector<vke::BoneTransform> model(local.size());
    vke::resolveModelPose(file.bones, local, model);

    std::vector<glm::mat4> matrices(file.skin->joints.size());
    vke::resolveSkinMatrices(file.skin->joints, model, matrices);

    std::vector<vke::Vertex> posed;

    for (size_t i = 0; i < file.skin->vertices.size(); ++i)
    {
      posed.push_back(vke::skinVertex(file.skin->geometry->vertices[i], file.skin->vertices[i], matrices));
    }

    return posed;
  }

  std::vector<vke::BoneTransform> restOf(const vke::RiggedModelFile& file)
  {
    std::vector<vke::BoneTransform> local;

    for (const vke::RigBone& bone : file.bones)
    {
      local.push_back(bone.rest);
    }

    return local;
  }

  // Each bone turned and moved by its index
  std::vector<vke::BoneTransform> bentPose(const vke::RiggedModelFile& file)
  {
    std::vector<vke::BoneTransform> local = restOf(file);

    for (size_t i = 0; i < local.size(); ++i)
    {
      const float angle = 0.3f + 0.4f * static_cast<float>(i);
      local[i].rotation = local[i].rotation * glm::angleAxis(angle, glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f)));
      local[i].translation += glm::vec3(0.1f, -0.2f, 0.05f * static_cast<float>(i));
    }

    return local;
  }

  bool allNear(const std::vector<vke::Vertex>& a,
               const std::vector<vke::Vertex>& b)
  {
    return a.size() == b.size() && !a.empty() &&
           std::equal(a.begin(), a.end(), b.begin(), [](const vke::Vertex& x, const vke::Vertex& y) {
             return isNear(x.pos, y.pos) && isNear(x.normal, y.normal);
           });
  }

  // The parts' vertices, one part after another, as the pose places them
  std::vector<vke::Vertex> poseParts(const vke::RiggedModelFile& file,
                                     const std::vector<vke::BoneTransform>& local)
  {
    std::vector<vke::BoneTransform> model(local.size());
    vke::resolveModelPose(file.bones, local, model);
    std::vector<vke::Vertex> posed;

    for (const vke::RigPart& part : file.parts)
    {
      const glm::mat4 matrix = vke::partMatrix(model[part.bone], false);

      for (vke::Vertex vertex : part.geometry->vertices)
      {
        vertex.pos = glm::vec3(matrix * glm::vec4(vertex.pos, 1.0f));
        vertex.normal = glm::normalize(glm::mat3(matrix) * vertex.normal);
        posed.push_back(vertex);
      }
    }

    return posed;
  }

  // Where no joints blend, the whole mesh and its parts are one shape in every pose
  void checkAgainstParts()
  {
    const std::string path = assetPath("rig_arm_skinned.gltf");
    const glm::quat turn = glm::angleAxis(glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));

    for (const glm::quat orientation : { s_identity, turn })
    {
      const auto cut = vke::readRiggedModelFile(path.c_str(), orientation);
      const auto kept = readSkin(path, orientation);

      check(!cut.skin, "kept arm: no skin unless asked for");

      if (!kept.skin)
      {
        check(false, "kept arm: a skin");
        return;
      }

      check(kept.parts.empty() && kept.warnings.empty(), "kept arm: no parts and no warnings");
      check(kept.skin->vertices.size() == 8 && kept.skin->geometry->indices.size() == 12, "kept arm: one mesh");
      check(kept.skin->joints.size() == 2 && kept.skin->joints[0].bone == 1 && kept.skin->joints[1].bone == 2,
            "kept arm: its joints' bones");
      check(allNear(kept.skin->geometry->vertices, poseParts(cut, restOf(cut))), "kept arm: at rest as it is stored");
      check(allNear(poseSkin(kept, restOf(kept)), poseParts(cut, restOf(cut))), "kept arm: the rest pose");
      check(allNear(poseSkin(kept, bentPose(kept)), poseParts(cut, bentPose(cut))), "kept arm: another pose");
      check(!allNear(poseSkin(kept, bentPose(kept)), poseParts(cut, restOf(cut))), "kept arm: the poses differ");
    }
  }

  void checkBlend()
  {
    const auto file = readSkin(assetPath("rig_arm_blended.gltf"));

    if (!file.skin || file.skin->vertices.size() != 8)
    {
      check(false, "kept blend: a skin of eight vertices");
      return;
    }

    check(file.warnings.empty(), "kept blend: nothing to warn of");

    // The file's second vertex follows the upper arm by 3/4 and the forearm by 1/4
    const vke::SkinVertex& skin = file.skin->vertices[1];
    check(skin.joints[0] == 0 && skin.joints[1] == 1 && skin.weights[0] == 49152 && skin.weights[1] == 16383,
          "kept blend: the weights");

    const auto local = bentPose(file);
    std::vector<vke::BoneTransform> model(local.size());
    vke::resolveModelPose(file.bones, local, model);
    const auto rest = vke::resolveRestPose(file.bones);

    const glm::vec4 bound(1.2f, 4.0f, 3.0f, 1.0f);
    const auto moved = [&](const size_t bone) {
      return glm::vec3(vke::toMatrix(model[bone]) * glm::inverse(vke::toMatrix(rest[bone])) * bound);
    };
    const glm::vec3 expected = 0.75f * moved(1) + 0.25f * moved(2);

    check(glm::length(moved(1) - moved(2)) > 0.1f, "kept blend: the joints pull apart");
    check(isNear(poseSkin(file, local)[1].pos, expected), "kept blend: between its joints");
  }

  // What a broken skin is refused with
  void checkRequired()
  {
    const auto file = readSkin(assetPath("rig_arm_blended.gltf"));

    if (!file.skin)
    {
      check(false, "required skin: one");
      return;
    }

    vke::requireRig(file, "theCall");
    check(file.parts.empty(), "required skin: enough without parts");

    const auto refused = [&file](const std::string& why, const auto& breakSkin) {
      auto broken = file;
      breakSkin(*broken.skin);
      check(throwsError<std::invalid_argument>([&broken] { vke::requireRig(broken, "theCall"); }, "theCall: " + why),
            "required skin: " + why);
    };

    refused("the skin does not have joints for every vertex", [](vke::RigSkin& skin) { skin.vertices.pop_back(); });
    refused("the skin does not have joints for every vertex", [](vke::RigSkin& skin) { skin.geometry = nullptr; });
    refused("the skin's smoothing reach", [](vke::RigSkin& skin) { skin.smoothingReach = -1.0f; });
    refused("the skin's smoothing reach",
            [](vke::RigSkin& skin) { skin.smoothingReach = std::numeric_limits<float>::quiet_NaN(); });
    refused("a joint's bone is out of range", [](vke::RigSkin& skin) { skin.joints.back().bone = 200; });
    refused("a joint's inverse bind matrix is not finite",
            [](vke::RigSkin& skin) { skin.joints.back().inverseBind[3][1] = std::numeric_limits<float>::infinity(); });
    refused("a joint has no bounds around the vertices it moves",
            [](vke::RigSkin& skin) { skin.joints.front().bounds = {}; });
    // Of no weight, and read by the shader all the same
    refused("a vertex names a joint the skin does not have",
            [](vke::RigSkin& skin) { skin.vertices.front().joints[3] = 2; });
  }

  template <typename Value>
  void append(std::string& bytes,
              const std::vector<Value>& values)
  {
    bytes.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(Value));
  }

  struct StripFile {
    int joints;
    // Of vertex i, its joints are i to i + influences - 1, the first ones the strongest
    int influences = 1;
    // A second mesh of the same shape, in units so many times smaller and bound with its own skin
    float secondScale = 0.0f;
    // Whether the second mesh has the first one's skin
    bool sharedSkin = false;
    // Whether the second mesh leaves the first joint without vertices: its vertex i follows joint 1 + i % (joints - 1)
    bool secondSkipsFirst = false;
    // How far each joint is turned about z at rest, times its number from 1, which the inverse bind matrices leave out
    float turn = 0.0f;
    // What the first inverse bind matrix scales by
    float firstScale = 1.0f;
    float weightScale = 1.0f;
  };

  // A file of a strip along x, one vertex a joint, each joint a node of its own one unit after the last one
  class StripWriter {
  public:
    explicit StripWriter(const StripFile& strip)
      : m_strip(strip)
    {}

    std::string write(const std::filesystem::path& directory,
                      const std::string& name)
    {
      addMesh(1.0f, 0);
      addSkin(1.0f);

      if (m_strip.secondScale > 0.0f)
      {
        addMesh(m_strip.secondScale, m_strip.sharedSkin ? 0 : 1);

        if (!m_strip.sharedSkin)
        {
          addSkin(m_strip.secondScale);
        }
      }

      std::ofstream(directory / (name + ".bin"), std::ios::binary) << m_bytes;

      return writeText(directory, name + ".gltf",
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[)" + nodes() + R"(],"meshes":[)" +
        m_meshes + R"(],"skins":[)" + m_skins + R"(],"buffers":[{"uri":")" + name + R"(.bin","byteLength":)" +
        std::to_string(m_bytes.size()) + R"(}],"bufferViews":[)" + m_views + R"(],"accessors":[)" + m_accessors +
        "]}").string();
    }

  private:
    StripFile m_strip;
    std::string m_bytes;
    std::string m_views;
    std::string m_accessors;
    std::string m_meshes;
    std::string m_skins;
    std::string m_skinNodes;
    int m_accessorCount = 0;
    int m_meshCount = 0;

    template <typename Value>
    std::string accessor(const std::vector<Value>& values,
                         const int componentType,
                         const std::string& type,
                         const size_t count,
                         const std::string& more = "")
    {
      m_bytes.resize((m_bytes.size() + 3) / 4 * 4);
      const std::string comma = m_accessorCount > 0 ? "," : "";
      m_views += comma + R"({"buffer":0,"byteOffset":)" + std::to_string(m_bytes.size()) + R"(,"byteLength":)" +
                 std::to_string(values.size() * sizeof(Value)) + "}";
      m_accessors += comma + R"({"bufferView":)" + std::to_string(m_accessorCount) + R"(,"componentType":)" +
                     std::to_string(componentType) + R"(,"count":)" + std::to_string(count) + R"(,"type":")" + type +
                     "\"" + more + "}";
      append(m_bytes, values);

      return std::to_string(m_accessorCount++);
    }

    void addMesh(const float scale,
                 const int skin)
    {
      const auto count = static_cast<size_t>(m_strip.joints);
      std::vector<float> positions;
      std::vector<uint16_t> indices;

      for (int i = 0; i < m_strip.joints; ++i)
      {
        positions.insert(positions.end(), { static_cast<float>(i) / scale, static_cast<float>(i % 2) / scale, 0.0f });
      }

      for (uint16_t i = 0; i + 2 < m_strip.joints; ++i)
      {
        indices.insert(indices.end(), { i, static_cast<uint16_t>(i + 1), static_cast<uint16_t>(i + 2) });
      }

      const std::string most = std::to_string(static_cast<float>(m_strip.joints - 1) / scale);
      std::string attributes = R"("POSITION":)" + accessor(positions, 5126, "VEC3", count,
        R"(,"min":[0,0,0],"max":[)" + most + "," + std::to_string(1.0f / scale) + ",0]");

      for (int set = 0; set * 4 < m_strip.influences; ++set)
      {
        attributes += weightSet(set);
      }

      const std::string comma = m_meshCount > 0 ? "," : "";
      m_meshes += comma + R"({"name":"strip)" + std::to_string(m_meshCount) + R"(","primitives":[{"attributes":{)" +
                  attributes + R"(},"indices":)" + accessor(indices, 5123, "SCALAR", indices.size()) + "}]}";
      m_skinNodes += R"(,{"mesh":)" + std::to_string(m_meshCount) + R"(,"skin":)" + std::to_string(skin) + "}";
      ++m_meshCount;
    }

    int jointOf(const int index) const
    {
      return m_strip.secondSkipsFirst && m_meshCount > 0 ? 1 + index % (m_strip.joints - 1) : index % m_strip.joints;
    }

    std::string weightSet(const int set)
    {
      std::vector<uint8_t> joints;
      std::vector<float> weights;

      for (int vertex = 0; vertex < m_strip.joints; ++vertex)
      {
        for (int i = set * 4; i < set * 4 + 4; ++i)
        {
          const bool used = i < m_strip.influences;
          joints.push_back(static_cast<uint8_t>(used ? jointOf(vertex + i) : 0));
          weights.push_back(used ? static_cast<float>(m_strip.influences - i) * m_strip.weightScale : 0.0f);
        }
      }

      const auto count = static_cast<size_t>(m_strip.joints);
      const std::string number = std::to_string(set);

      return R"(,"JOINTS_)" + number + "\":" + accessor(joints, 5121, "VEC4", count) + R"(,"WEIGHTS_)" + number + "\":" +
             accessor(weights, 5126, "VEC4", count);
    }

    void addSkin(const float scale)
    {
      std::vector<float> matrices;
      std::string joints;

      for (int i = 0; i < m_strip.joints; ++i)
      {
        const float axis = i == 0 ? scale * m_strip.firstScale : scale;
        matrices.insert(matrices.end(), { axis, 0, 0, 0, 0, axis, 0, 0, 0, 0, axis, 0,
                                          -static_cast<float>(i), 0, 0, 1 });
        joints += (i > 0 ? "," : "") + std::to_string(i + 1);
      }

      m_skins += std::string(m_skins.empty() ? "" : ",") + R"({"joints":[)" + joints + R"(],"inverseBindMatrices":)" +
                 accessor(matrices, 5126, "MAT4", static_cast<size_t>(m_strip.joints)) + "}";
    }

    std::string nodes() const
    {
      std::string children;
      std::string joints;

      for (int i = 0; i < m_strip.joints; ++i)
      {
        const float angle = 0.5f * m_strip.turn * static_cast<float>(i + 1);
        children += std::to_string(i + 1) + ",";
        joints += R"(,{"name":"j)" + std::to_string(i) + R"(","translation":[)" + std::to_string(i) +
                  R"(,0,0],"rotation":[0,0,)" + std::to_string(std::sin(angle)) + "," + std::to_string(std::cos(angle)) +
                  "]}";
      }

      for (int i = 0; i < m_meshCount; ++i)
      {
        children += std::to_string(m_strip.joints + 1 + i) + (i + 1 < m_meshCount ? "," : "");
      }

      return R"({"name":"root","children":[)" + children + "]}" + joints + m_skinNodes;
    }
  };

  void checkManyBones(const std::filesystem::path& directory)
  {
    const auto file = readSkin(StripWriter({ .joints = 200 }).write(directory, "strip200"));

    if (!file.skin || file.skin->vertices.size() != 200)
    {
      check(false, "200 bones: a skin of 200 vertices");
      return;
    }

    check(file.skin->joints.size() == 200, "200 bones: a joint for each");

    // Each joint lifted by its own amount
    auto local = restOf(file);

    for (size_t i = 1; i < local.size(); ++i)
    {
      local[i].translation.y = static_cast<float>(i) * 0.5f;
    }

    const auto posed = poseSkin(file, local);
    bool follows = true;

    for (size_t i = 0; i < posed.size(); ++i)
    {
      const auto at = static_cast<float>(i);
      follows = follows && isNear(posed[i].pos, { at, static_cast<float>(i % 2) + (at + 1.0f) * 0.5f, 0.0f });
    }

    check(follows, "200 bones: each vertex follows its own");
  }

  void checkManyInfluences(const std::filesystem::path& directory)
  {
    const auto file = readSkin(StripWriter({ .joints = 8, .influences = 6 }).write(directory, "strip6"));

    check(file.warnings == std::vector<std::string> {
      "mesh \"strip0\": 8 vertices have more than 4 joints: a skinned mesh keeps the 4 strongest",
      "mesh \"strip0\": 8 vertices have weights that do not add up to 1"
    }, "six joints a vertex: warned of with the count, as are their sums");

    if (!file.skin || file.skin->vertices.empty())
    {
      check(false, "six joints a vertex: a skin");
      return;
    }

    // Of the weights 6, 5, 4, 3, 2 and 1
    const vke::SkinVertex& first = file.skin->vertices[0];
    check(first.joints == std::array<uint16_t, 4> { 0, 1, 2, 3 } &&
          std::abs(first.weights[0] / 65535.0 - 6.0 / 18.0) < 1e-4, "six joints a vertex: the strongest four");
  }

  // Of two strips of five
  bool samePlaces(const std::vector<vke::Vertex>& vertices)
  {
    return vertices.size() == 10 && std::equal(vertices.begin(), vertices.begin() + 5, vertices.begin() + 5,
      [](const vke::Vertex& a, const vke::Vertex& b) { return isNear(a.pos, b.pos); });
  }

  // Not in the pose the meshes were bound in, each joint says another place for them
  void checkSharedJoints(const std::filesystem::path& directory)
  {
    constexpr float turn = 0.3f;
    const auto file = readSkin(StripWriter({ .joints = 5, .secondScale = 1.0f, .sharedSkin = true,
                                             .secondSkipsFirst = true, .turn = turn }).write(directory, "stripTurned"));

    if (!file.skin || file.skin->vertices.size() != 10)
    {
      check(false, "meshes with other joints of one skin: one mesh");
      return;
    }

    check(file.skin->joints.size() == 5, "meshes with other joints of one skin: no joint twice");

    const auto posed = poseSkin(file, restOf(file));
    bool follows = true;

    for (int i = 0; i < 10; ++i)
    {
      const int vertex = i % 5;
      const int joint = i < 5 ? vertex : 1 + vertex % 4;
      const auto at = static_cast<float>(joint);
      const glm::vec3 fromJoint(static_cast<float>(vertex) - at, static_cast<float>(vertex % 2), 0.0f);
      const glm::quat turned = glm::angleAxis(turn * (at + 1.0f), glm::vec3(0.0f, 0.0f, 1.0f));
      follows = follows && isNear(posed[static_cast<size_t>(i)].pos, glm::vec3(at, 0.0f, 0.0f) + turned * fromJoint);
    }

    check(follows, "meshes with other joints of one skin: each vertex where its joint has it");
  }

  void checkOddMatrices(const std::filesystem::path& directory)
  {
    const auto flat = readSkin(StripWriter({ .joints = 5, .secondScale = 0.01f, .firstScale = 0.0f })
      .write(directory, "stripFlat"));
    check(flat.skin && samePlaces(flat.skin->geometry->vertices), "a joint that flattens: another one places the mesh");

    const std::string path = StripWriter({ .joints = 5, .firstScale = std::numeric_limits<float>::quiet_NaN() })
      .write(directory, "stripNotFinite");
    check(throwsError<std::runtime_error>([&path] { (void)readSkin(path); }, "not finite"),
          "an inverse bind matrix that is not finite: refused");
  }

  // Each joint is there twice, the first two with more together than a float holds
  void checkHugeWeights(const std::filesystem::path& directory)
  {
    const auto file = readSkin(StripWriter({ .joints = 4, .influences = 8, .weightScale = 4e37f })
      .write(directory, "stripHuge"));

    if (!file.skin || file.skin->vertices.size() != 4)
    {
      check(false, "huge weights: a skin");
      return;
    }

    const auto& weights = file.skin->vertices[0].weights;
    check(weights[0] + weights[1] + weights[2] + weights[3] == 65535 && std::abs(weights[0] - weights[1]) <= 4 &&
          weights[1] > weights[2] && weights[2] > weights[3] && weights[3] > 0, "huge weights: shared out");
  }

  void checkMergedMeshes(const std::filesystem::path& directory)
  {
    const auto shared = readSkin(StripWriter({ .joints = 5, .secondScale = 1.0f, .sharedSkin = true })
      .write(directory, "stripShared"));

    check(shared.skin && shared.skin->vertices.size() == 10 && shared.skin->joints.size() == 5,
          "two meshes of one skin: one mesh with the joints of one");

    const auto scaled = readSkin(StripWriter({ .joints = 5, .secondScale = 0.01f }).write(directory, "stripScaled"));

    if (!scaled.skin || scaled.skin->vertices.size() != 10)
    {
      check(false, "two meshes of other units: one mesh");
      return;
    }

    check(samePlaces(scaled.skin->geometry->vertices), "two meshes of other units: stored in the model's");
    check(samePlaces(poseSkin(scaled, bentPose(scaled))), "two meshes of other units: posed alike");
    check(std::ranges::all_of(std::vector<uint32_t>(scaled.skin->geometry->indices.begin() + 9,
                                                   scaled.skin->geometry->indices.end()),
                              [](const uint32_t index) { return index >= 5; }),
          "two meshes of other units: the second's indices are its own");
  }

  void checkBounds(const std::filesystem::path& directory)
  {
    for (const int influences : { 1, 4 })
    {
      const std::string name = "bounds of " + std::to_string(influences) + " joints a vertex: ";
      const auto file = readSkin(StripWriter({ .joints = 12, .influences = influences })
        .write(directory, "stripBounds" + std::to_string(influences)));

      if (!file.skin)
      {
        check(false, name + "a skin");
        continue;
      }

      const auto local = bentPose(file);
      std::vector<vke::BoneTransform> model(local.size());
      vke::resolveModelPose(file.bones, local, model);

      const vke::AABB bounds = vke::skinnedBounds(file.skin->joints, model);
      vke::AABB exact;

      for (const vke::Vertex& vertex : poseSkin(file, local))
      {
        exact.expand(vertex.pos);
      }

      constexpr float slack = 1e-4f;
      check(glm::all(glm::lessThanEqual(bounds.min, exact.min + slack)) &&
            glm::all(glm::greaterThanEqual(bounds.max, exact.max - slack)), name + "hold every vertex");

      // A joint of a single vertex has a box without size, so nothing is added there
      check(influences > 1 || (isNear(bounds.min, exact.min) && isNear(bounds.max, exact.max)), name + "no larger");
    }
  }

  // tri.bin and the file's mirroring bind matrix are checkFixtureFiles'
  void checkMirroredBind(const std::filesystem::path& directory)
  {
    const auto file = readSkin((directory / "mirroredJoint.gltf").string());

    if (!file.skin || file.skin->geometry->indices.size() != 3)
    {
      check(false, "kept mirrored bind: one triangle");
      return;
    }

    const auto posed = poseSkin(file, restOf(file));
    const auto& indices = file.skin->geometry->indices;
    const glm::vec3 a = posed[indices[0]].pos;
    const glm::vec3 facing = glm::cross(posed[indices[1]].pos - a, posed[indices[2]].pos - a);
    const float half = std::sqrt(0.5f);

    check(isNear(posed[indices[0]].normal, { half, 0.0f, half }), "kept mirrored bind: the normal");
    check(isNear(glm::normalize(facing), { half, 0.0f, half }), "kept mirrored bind: the triangle faces along it");
  }

  void checkOddWeights(const std::filesystem::path& directory)
  {
    const auto gap = readSkin((directory / "gap.gltf").string());
    check(gap.skin && gap.warnings == std::vector<std::string> {
      "mesh \"tri\": 1 vertices have no joint and follow the first one"
    }, "kept unweighted vertex: warned");

    const auto twice = readSkin((directory / "twiceWeighted.gltf").string());
    check(twice.skin && twice.warnings.empty() && twice.skin->joints[twice.skin->vertices[0].joints[0]].bone == 2 &&
          twice.skin->vertices[0].weights[2] == 0, "kept joint listed twice: its weights add up");

    const auto unused = readSkin((directory / "unused.gltf").string());
    check(unused.skin && unused.skin->joints.size() == 1, "kept joint without vertices: left out");

    check(throwsError<std::runtime_error>([&directory] { (void)readSkin((directory / "outside.gltf").string()); },
                                          "\"out\" is no node"), "kept joint outside the scene: refused");

    const auto rigid = readSkin(assetPath("rig_arm.gltf"));
    check(!rigid.skin && rigid.parts.size() == 2, "a file without skinned meshes: parts and no skin");
  }

} // namespace

namespace rigTest {

  void checkSkinFiles(const std::filesystem::path& directory)
  {
    checkAgainstParts();
    checkBlend();
    checkRequired();
    checkManyBones(directory);
    checkManyInfluences(directory);
    checkMergedMeshes(directory);
    checkSharedJoints(directory);
    checkOddMatrices(directory);
    checkHugeWeights(directory);
    checkBounds(directory);
    checkMirroredBind(directory);
    checkOddWeights(directory);
  }

} // namespace rigTest
