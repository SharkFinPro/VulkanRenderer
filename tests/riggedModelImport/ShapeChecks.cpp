// The checks of shape keys: what a file's morph targets make of its skin against blends worked out from the file, their
// animation and the bounds
#include "RigChecks.h"
#include "source/components/assets/objects/RigPose.h"
#include "source/components/assets/objects/RigShapes.h"
#include "source/components/assets/objects/RigSkin.h"
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  struct Target {
    std::array<glm::vec3, 3> positions {};
    std::array<glm::vec3, 3> normals {};
  };

  // Of each of the file's triangles
  const std::array<glm::vec3, 3> s_positions {{ { 0.0f, 0.0f, 0.0f }, { 2.0f, 0.0f, 0.0f }, { 2.0f, 3.0f, 0.5f } }};
  const glm::vec3 s_normal(0.6f, 0.0f, 0.8f);

  // The second vertex moves with both, the first with none
  const std::array<Target, 2> s_targets {{
    { .positions = {{ {}, { 0.5f, 1.0f, 0.0f }, {} }}, .normals = {{ {}, { -0.6f, 0.5f, 0.0f }, {} }} },
    { .positions = {{ {}, { 0.0f, -2.0f, 1.0f }, { 1.0f, 0.0f, -1.0f } }},
      .normals = {{ {}, {}, { 0.0f, -0.25f, 0.0f } }} }
  }};

  // The second and third vertex follow both joints
  const std::array<glm::vec4, 3> s_weights {{ { 1, 0, 0, 0 }, { 0.75f, 0.25f, 0, 0 }, { 0.5f, 0.5f, 0, 0 } }};

  // The meshes are bound in units that are half as large along x and z
  const glm::vec3 s_unit(0.5f, 1.0f, 0.5f);

  struct Options {
    // A factor of the targets' second vertex
    float reach = 1.0f;
    std::string animations;
    // Values the animations have from accessor 11 on, each a list of scalars
    std::vector<std::vector<float>> values;
    bool skinned = true;
    bool normals = true;
    std::string secondJoint = "b";
    std::string secondMesh = "hair";
  };

  // A glTF file's buffer and what describes it
  struct FileBuffer {
    std::string bytes;
    std::string views;
    std::string accessors;
    int count = 0;

    template <typename Value>
    void add(const std::vector<Value>& values,
             const int componentType,
             const std::string& type,
             const size_t elements)
    {
      const std::string comma = count > 0 ? "," : "";
      views += comma + R"({"buffer":0,"byteOffset":)" + std::to_string(bytes.size()) + R"(,"byteLength":)" +
               std::to_string(values.size() * sizeof(Value)) + "}";
      accessors += comma + R"({"bufferView":)" + std::to_string(count) + R"(,"componentType":)" +
                   std::to_string(componentType) + R"(,"count":)" + std::to_string(elements) + R"(,"type":")" + type +
                   "\"}";
      bytes.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(Value));
      bytes.resize((bytes.size() + 3) / 4 * 4);
      ++count;
    }

    template <typename Vectors>
    void addVectors(const Vectors& vectors,
                    const std::string& type)
    {
      std::vector<float> values;

      for (const auto& vector : vectors)
      {
        for (int i = 0; i < vector.length(); ++i)
        {
          values.push_back(vector[i]);
        }
      }

      add(values, 5126, type, vectors.size());
    }
  };

  void addAccessors(FileBuffer& buffer,
                    const Options& options)
  {
    buffer.addVectors(s_positions, "VEC3");
    buffer.addVectors(std::array<glm::vec3, 3> {{ s_normal, s_normal, s_normal }}, "VEC3");
    buffer.add(std::vector<uint8_t> { 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0 }, 5121, "VEC4", 3);
    buffer.addVectors(s_weights, "VEC4");
    buffer.add(std::vector<uint16_t> { 0, 1, 2 }, 5123, "SCALAR", 3);

    // The joints are at the origin and one along x
    buffer.add(std::vector<float> { s_unit.x, 0, 0, 0, 0, s_unit.y, 0, 0, 0, 0, s_unit.z, 0, 0, 0, 0, 1,
                                    s_unit.x, 0, 0, 0, 0, s_unit.y, 0, 0, 0, 0, s_unit.z, 0, -1, 0, 0, 1 },
               5126, "MAT4", 2);

    for (Target target : s_targets)
    {
      target.positions[1] *= options.reach;
      buffer.addVectors(target.positions, "VEC3");
      buffer.addVectors(target.normals, "VEC3");
    }

    // Accessor 10: times
    buffer.add(std::vector<float> { 0.0f, 1.0f }, 5126, "SCALAR", 2);

    for (const std::vector<float>& values : options.values)
    {
      buffer.add(values, 5126, "SCALAR", values.size());
    }
  }

  // "face" has a mesh of two primitives with both targets, and "hair" one with the second target alone, named as the
  // first of the face's
  vke::RiggedModelFile readShapes(const std::filesystem::path& directory,
                                  const std::string& name,
                                  const Options& options = {},
                                  const vke::SkinnedMeshes skinnedMeshes = vke::SkinnedMeshes::keep)
  {
    FileBuffer buffer;
    addAccessors(buffer, options);
    std::ofstream(directory / (name + ".bin"), std::ios::binary) << buffer.bytes;

    const std::string joints = options.skinned ? R"(,"JOINTS_0":2,"WEIGHTS_0":3)" : "";
    const std::string normals = options.normals ? R"(,"NORMAL":1)" : "";
    const std::string skin = options.skinned ? R"(,"skin":0)" : "";
    const std::string mesh = R"({"attributes":{"POSITION":0)" + normals + joints + R"(},"indices":4,"targets":[)";
    const std::string second = R"({"POSITION":8,"NORMAL":9})";
    const std::string face = mesh + R"({"POSITION":6,"NORMAL":7},)" + second + "]}";

    const auto path = writeText(directory, name + ".gltf",
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[
        {"name":"root","children":[1,2,3,4]},{"name":"a"},
        {"name":")" + options.secondJoint + R"(","translation":[1,0,0]},
        {"name":"face","mesh":0)" + skin + R"(},{"name":")" + options.secondMesh + R"(","mesh":1)" + skin + R"(}],
        "meshes":[{"name":"face","primitives":[)" + face + "," + face + R"(],"weights":[0,0.25],
        "extras":{"targetNames":["smile","blink"]}},{"name":"hair","primitives":[)" + mesh + second + R"(]}],
        "extras":{"targetNames":["smile"]}}],
        "skins":[{"joints":[1,2],"inverseBindMatrices":5}],"animations":[)" + options.animations +
      R"(],"buffers":[{"uri":")" + name + R"(.bin","byteLength":)" + std::to_string(buffer.bytes.size()) +
      R"(}],"bufferViews":[)" + buffer.views + R"(],"accessors":[)" + buffer.accessors + "]}");

    return vke::readRiggedModelFile(path.string().c_str(), s_identity, 4.0f, skinnedMeshes);
  }

  // A pose of the file's five bones, in model space
  using Pose = std::vector<vke::BoneTransform>;

  Pose bentPose()
  {
    Pose pose(5);
    pose[1] = { .rotation = glm::angleAxis(0.7f, glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f))),
                .translation = { 0.1f, -0.2f, 0.3f }, .scale = 1.5f };
    pose[2] = { .rotation = glm::angleAxis(-1.1f, glm::normalize(glm::vec3(0.2f, 0.1f, 1.0f))),
                .translation = { 1.2f, 0.4f, 0.0f } };

    return pose;
  }

  // The blend of a vertex of one of the three primitives, from what the file was made of
  vke::Vertex expectedVertex(const Pose& pose,
                             const size_t primitive,
                             const size_t corner,
                             const std::vector<float>& weights)
  {
    glm::vec3 position = s_positions[corner];
    glm::vec3 normal = s_normal;
    const auto move = [&](const Target& target, const float weight) {
      position += target.positions[corner] * weight;
      normal += target.normals[corner] * weight;
    };

    if (primitive < 2)
    {
      move(s_targets[0], weights[0]);
      move(s_targets[1], weights[1]);
    }
    else
    {
      move(s_targets[1], weights[2]);
    }

    const glm::vec3 placed = position * s_unit;
    const auto& influences = s_weights[corner];
    const glm::mat4 blended = vke::toMatrix(pose[1]) * influences.x +
                              vke::toMatrix(pose[2]) * glm::mat4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 1) *
                                influences.y;
    const glm::mat3 whole = glm::mat3(blended) * glm::mat3(s_unit.x, 0, 0, 0, s_unit.y, 0, 0, 0, s_unit.z);

    return { .pos = glm::vec3(blended * glm::vec4(placed, 1.0f)),
             .normal = glm::normalize(glm::transpose(glm::inverse(whole)) * normal) };
  }

  std::vector<vke::Vertex> poseShapes(const vke::RigSkin& skin,
                                      const Pose& pose,
                                      const std::vector<float>& weights)
  {
    std::vector<glm::mat4> matrices(skin.joints.size());
    vke::resolveSkinMatrices(skin.joints, pose, matrices);
    std::vector<vke::Vertex> posed;

    for (size_t i = 0; i < skin.vertices.size(); ++i)
    {
      const vke::Vertex shaped = vke::shapeVertex(skin.geometry->vertices[i], i, skin.shapes, weights);
      posed.push_back(vke::skinVertex(shaped, skin.vertices[i], matrices));
    }

    return posed;
  }

  const std::vector<std::vector<float>> s_weightSets {
    { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.3f, 0.6f, 0.9f }, { -0.5f, 1.5f, 1.0f }, { 2.0f, -1.0f, -2.0f }
  };

  void checkNames(const vke::RigSkin& skin)
  {
    const auto& shapes = skin.shapes.shapes;
    check(shapes.size() == 3 && shapes[0].name == "smile" && shapes[1].name == "blink" && shapes[2].name == "smile",
          "shapes: of both meshes, those of a mesh's primitives once");
    check(shapes.size() == 3 && shapes[0].bone == 3 && shapes[1].bone == 3 && shapes[2].bone == 4,
          "shapes: the nodes of their meshes");
    check(shapes.size() == 3 && shapes[0].restWeight == 0.0f && shapes[1].restWeight == 0.25f,
          "shapes: their weights at rest");
    // Of a face: two of the second vertex and one of the third. Of the hair: one each.
    check(skin.shapes.deltas.size() == 8 && skin.shapes.firstDeltas.size() == 10, "shapes: only what moves is kept");
  }

  void checkBlended(const vke::RigSkin& skin)
  {
    for (const std::vector<float>& weights : s_weightSets)
    {
      const auto posed = poseShapes(skin, bentPose(), weights);
      bool near = posed.size() == 9;

      for (size_t i = 0; near && i < posed.size(); ++i)
      {
        const vke::Vertex expected = expectedVertex(bentPose(), i / 3, i % 3, weights);
        near = isNear(posed[i].pos, expected.pos) && isNear(posed[i].normal, expected.normal);
      }

      check(near, "shapes: blended by " + std::to_string(weights[0]) + " and bent");
    }
  }

  void checkBounds(const vke::RigSkin& skin)
  {
    const vke::AABB still = vke::skinnedBounds(skin.joints, bentPose());

    for (const std::vector<float>& weights : s_weightSets)
    {
      const vke::AABB bounds = vke::skinnedBounds(skin.joints, bentPose(), skin.shapes.reaches, weights);
      bool held = true;

      for (const vke::Vertex& vertex : poseShapes(skin, bentPose(), weights))
      {
        held = held && glm::all(glm::lessThanEqual(bounds.min, vertex.pos + 1e-4f)) &&
               glm::all(glm::greaterThanEqual(bounds.max, vertex.pos - 1e-4f));
      }

      const bool moved = weights != s_weightSets.front();
      check(held, "shapes: bounds hold every vertex");
      check(moved != (isNear(bounds.min, still.min) && isNear(bounds.max, still.max)),
            "shapes: bounds grow with the weights alone");
    }
  }

  // In the space of a bone that is turned and scaled at rest, from none to the one vertex's offset
  void checkReach()
  {
    vke::RigSkin skin;
    skin.joints.push_back({ .bone = 0, .inverseBind = glm::mat4(0, 2, 0, 0, -2, 0, 0, 0, 0, 0, 2, 0, 5, 6, 7, 1),
                            .bounds = {} });
    skin.vertices.push_back(vke::packSkinVertex({}));
    skin.shapes.shapes.push_back({ .name = "s" });
    skin.shapes.deltas.push_back({ .position = { 1.0f, 3.0f, -2.0f } });
    skin.shapes.firstDeltas = { 0, 1 };

    const auto reaches = vke::findShapeReaches(skin);
    check(reaches.size() == 1 && isNear(reaches[0].offsets.min, { -6.0f, 0.0f, -4.0f }) &&
          isNear(reaches[0].offsets.max, { 0.0f, 2.0f, 0.0f }), "a shape's reach: in the bone's space");
  }

  void checkWeights()
  {
    const std::vector<float> weights { -3.0f, 0.0f };
    vke::requireShapeWeights(weights, 2, "theCall");
    check(throwsError<std::invalid_argument>([&] { vke::requireShapeWeights(weights, 3, "theCall"); },
                                             "theCall: not one weight for every shape"), "weights: one for each shape");

    const std::vector<float> endless { 0.0f, std::numeric_limits<float>::quiet_NaN() };
    check(throwsError<std::invalid_argument>([&] { vke::requireShapeWeights(endless, 2, "theCall"); },
                                             "theCall: a shape's weight is not finite"), "weights: finite");
  }

  void checkRequired(const vke::RiggedModelFile& file)
  {
    vke::requireRig(file, "theCall");

    const auto refused = [&file](const std::string& why, const auto& breakShapes) {
      auto broken = file;
      breakShapes(broken.skin->shapes);
      check(throwsError<std::invalid_argument>([&broken] { vke::requireRig(broken, "theCall"); }, "theCall: " + why),
            "required shapes: " + why);
    };
    const std::string ranges = "the shapes do not have a range of deltas for every vertex";

    refused(ranges, [](vke::SkinShapes& shapes) { shapes.firstDeltas.pop_back(); });
    refused(ranges, [](vke::SkinShapes& shapes) { shapes.firstDeltas.clear(); });
    refused(ranges, [](vke::SkinShapes& shapes) { shapes.deltas.pop_back(); });
    refused(ranges, [](vke::SkinShapes& shapes) { shapes.firstDeltas[3] = 100; });
    refused("a delta's shape is out of range", [](vke::SkinShapes& shapes) { shapes.deltas.back().shape = 3; });
    refused("a shape's delta is not finite",
            [](vke::SkinShapes& shapes) { shapes.deltas[0].normal.y = std::numeric_limits<float>::infinity(); });
    refused("a shape's reach is of a joint or a shape", [](vke::SkinShapes& shapes) { shapes.reaches[0].joint = 2; });
    refused("a shape's rest weight is not finite",
            [](vke::SkinShapes& shapes) { shapes.shapes[0].restWeight = std::numeric_limits<float>::quiet_NaN(); });
    refused("a shape's reach is not finite",
            [](vke::SkinShapes& shapes) { shapes.reaches[0].offsets.max.z = std::numeric_limits<float>::infinity(); });
    refused("the shapes have deltas and no reaches", [](vke::SkinShapes& shapes) { shapes.reaches.clear(); });
    refused("the shapes' reaches are not in order",
            [](vke::SkinShapes& shapes) { std::ranges::reverse(shapes.reaches); });
  }

  std::string weightClip(const std::string& name,
                         const int node,
                         const int values,
                         const std::string& interpolation)
  {
    return R"({"name":")" + name + R"(","samplers":[{"input":10,"output":)" + std::to_string(values) +
           R"(,"interpolation":")" + interpolation + R"("}],"channels":[{"sampler":0,"target":{"node":)" +
           std::to_string(node) + R"(,"path":"weights"}}]})";
  }

  bool isTrack(const std::vector<float>& track,
               const std::vector<float>& expected)
  {
    return std::ranges::equal(track, expected, [](const float a, const float b) { return std::abs(a - b) < 1e-5f; });
  }

  void checkTracks(const std::filesystem::path& directory)
  {
    const auto file = readShapes(directory, "shapeClips", {
      .animations = weightClip("linear", 3, 11, "LINEAR") + "," + weightClip("cubic", 3, 12, "CUBICSPLINE") + "," +
                    weightClip("cubicOfOne", 4, 13, "CUBICSPLINE") + "," + weightClip("none", 1, 11, "LINEAR"),
      // A cubic spline's key has the in-tangents of every target, the weights and the out-tangents
      .values = { { 0.0f, 1.0f, 1.0f, 0.5f },
                  { 7, 8, 0.0f, 1.0f, 9, 10, 11, 12, 1.0f, 0.5f, 13, 14 },
                  { 7, 0.25f, 8, 9, 0.75f, 10 } }
    });

    if (file.clips.size() != 4 || !std::ranges::all_of(file.clips, [](const vke::RigClip& clip) {
          return clip.shapeTracks.size() == 3;
        }))
    {
      check(false, "shape tracks: one for every shape");
      return;
    }

    const std::vector<float> rising { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    const std::vector<float> falling { 1.0f, 0.875f, 0.75f, 0.625f, 0.5f };

    for (const size_t clip : { 0, 1 })
    {
      const auto& tracks = file.clips[clip].shapeTracks;
      check(isTrack(tracks[0], rising) && isTrack(tracks[1], falling), "shape tracks: " + file.clips[clip].name);
      check(tracks[2].empty(), "shape tracks: none for another mesh's shape");
    }

    const auto& one = file.clips[2].shapeTracks;
    check(one[0].empty() && isTrack(one[2], { 0.25f, 0.375f, 0.5f, 0.625f, 0.75f }),
          "shape tracks: cubic of one shape");
    check(file.warnings == std::vector<std::string> {
      "clip \"none\": \"a\" has no skin with the shape keys of its weights, which are skipped"
    }, "shape tracks: those of no shape are warned of");
  }

  // Nodes of one name
  void checkSharedNames(const std::filesystem::path& directory)
  {
    const std::vector<std::vector<float>> values { { 0.0f, 1.0f, 1.0f, 0.5f }, { 0.25f, 0.75f } };
    const auto joint = readShapes(directory, "jointOfTheName", {
      .animations = weightClip("x", 3, 11, "LINEAR"), .values = values, .secondJoint = "face"
    });
    check(joint.clips.size() == 1 && joint.clips[0].shapeTracks.size() == 3 &&
          joint.clips[0].shapeTracks[0].size() == 5 && joint.warnings.size() == 1,
          "a joint of a mesh's name: the mesh's weights are read");

    const auto meshes = readShapes(directory, "meshesOfOneName", {
      .animations = R"({"name":"x","samplers":[{"input":10,"output":11},{"input":10,"output":11}],"channels":[
        {"sampler":0,"target":{"node":3,"path":"weights"}},{"sampler":1,"target":{"node":4,"path":"weights"}}]})",
      .values = values, .secondMesh = "face"
    });
    const std::string warning = "clip \"x\": several channels have the weights of \"face\": one is kept";
    check(std::ranges::count(meshes.warnings, warning) == 1, "two meshes of one name: warned of");
  }

  void checkNoNormals(const std::filesystem::path& directory)
  {
    const auto file = readShapes(directory, "noNormals", { .normals = false });
    check(file.skin && file.skin->shapes.deltas.size() == 8, "shapes of a mesh without normals: read");
  }

  void checkLeftOut(const std::filesystem::path& directory)
  {
    const auto shapeWarnings = [](const vke::RiggedModelFile& file) {
      return std::ranges::count_if(file.warnings, [](const std::string& warning) {
        return warning.find("only a skin that is kept whole has shape keys") != std::string::npos;
      });
    };

    const auto cut = readShapes(directory, "cutShapes", {}, vke::SkinnedMeshes::cut);
    check(!cut.skin && shapeWarnings(cut) == 3, "shapes of a cut skin: warned of");

    const auto rigid = readShapes(directory, "rigidShapes", { .skinned = false });
    check(!rigid.skin && shapeWarnings(rigid) == 3, "shapes of a rigid mesh: warned of");

    const auto endless = [&directory] {
      (void)readShapes(directory, "endlessShapes", { .reach = std::numeric_limits<float>::max() });
    };
    check(throwsError<std::runtime_error>(endless, "a shape key that is not finite"), "an endless shape: refused");

    const auto endlessKey = [&directory] {
      (void)readShapes(directory, "endlessWeight", {
        .animations = weightClip("x", 3, 11, "LINEAR"),
        .values = { { 0.0f, 1.0f, std::numeric_limits<float>::infinity(), 0.5f } }
      });
    };
    check(throwsError<std::runtime_error>(endlessKey, "an animation key that is not finite"),
          "an endless weight: refused");
  }

} // namespace

namespace rigTest {

  void checkShapes(const std::filesystem::path& directory)
  {
    const auto file = readShapes(directory, "shapes");

    if (!file.skin || file.skin->vertices.size() != 9 || file.skin->joints.size() != 2)
    {
      check(false, "shapes: a skin of three triangles and two joints");
      return;
    }

    check(file.warnings.empty(), "shapes: nothing to warn of");
    checkNames(*file.skin);
    checkBlended(*file.skin);
    checkBounds(*file.skin);
    checkReach();
    checkWeights();
    checkRequired(file);
    checkTracks(directory);
    checkSharedNames(directory);
    checkNoNormals(directory);
    checkLeftOut(directory);
  }

} // namespace rigTest
