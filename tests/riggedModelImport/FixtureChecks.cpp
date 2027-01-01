// The checks of reading rigged models that write their own files: glTF text over one small buffer, and obj
#include "RigChecks.h"
#include "source/components/assets/objects/ModelImport.h"
#include <glm/geometric.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  template <typename Value, size_t Count>
  void writeValues(std::ofstream& file,
                   const std::array<Value, Count>& values)
  {
    file.write(reinterpret_cast<const char*>(values.data()), sizeof(values));
  }

  // The buffer of the glTF strings: one triangle, its skin weights and a two key translation
  void writeTriangleBuffer(const std::filesystem::path& directory)
  {
    std::ofstream file(directory / "tri.bin", std::ios::binary);
    writeValues(file, std::array<float, 9> { 0, 0, 0, 1, 0, 0, 0, 1, 0 });
    writeValues(file, std::array<float, 9> { 0, 0, 1, 0, 0, 1, 0, 0, 1 });
    writeValues(file, std::array<uint16_t, 4> { 0, 1, 2, 0 });
    writeValues(file, std::array<uint8_t, 12> {});
    writeValues(file, std::array<float, 12> { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 });
    writeValues(file, std::array<float, 12> { 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 });
    const std::array<float, 16> identity { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    writeValues(file, identity);
    writeValues(file, identity);
    writeValues(file, std::array<float, 2> { 0, 1 });
    writeValues(file, std::array<float, 6> { 0, 0, 0, 1, 0, 0 });
    // Mirrors x and leans it along z
    writeValues(file, std::array<float, 16> { -1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 });
    // The second joint twice and the first, as strong as each other, then weaker than the two together
    writeValues(file, std::array<uint8_t, 12> { 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0 });
    writeValues(file, std::array<float, 12> { 0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 0, 0 });
    writeValues(file, std::array<float, 12> { 0.3f, 0.4f, 0.3f, 0, 0.3f, 0.4f, 0.3f, 0, 0.3f, 0.4f, 0.3f, 0 });

    if (!file)
    {
      throw std::runtime_error("cannot write tri.bin");
    }
  }

  // A glTF file over tri.bin with node 0 as its root. parts are the members beside the nodes and the buffer's.
  std::string gltf(const std::string& nodes,
                   const std::string& parts)
  {
    return std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)") +
      R"("buffers":[{"uri":"tri.bin","byteLength":520}],"bufferViews":[)"
      R"({"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},)"
      R"({"buffer":0,"byteOffset":72,"byteLength":6},{"buffer":0,"byteOffset":80,"byteLength":12},)"
      R"({"buffer":0,"byteOffset":92,"byteLength":48},{"buffer":0,"byteOffset":140,"byteLength":48},)"
      R"({"buffer":0,"byteOffset":188,"byteLength":128},{"buffer":0,"byteOffset":316,"byteLength":8},)"
      R"({"buffer":0,"byteOffset":324,"byteLength":24},)"
      R"({"buffer":0,"byteOffset":348,"byteLength":64},{"buffer":0,"byteOffset":412,"byteLength":12},)"
      R"({"buffer":0,"byteOffset":424,"byteLength":48},{"buffer":0,"byteOffset":472,"byteLength":48}],"accessors":[)"
      R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
      R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
      R"({"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"},)"
      R"({"bufferView":3,"componentType":5121,"count":3,"type":"VEC4"},)"
      R"({"bufferView":4,"componentType":5126,"count":3,"type":"VEC4"},)"
      R"({"bufferView":5,"componentType":5126,"count":3,"type":"VEC4"},)"
      R"({"bufferView":6,"componentType":5126,"count":2,"type":"MAT4"},)"
      R"({"bufferView":7,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},)"
      R"({"bufferView":8,"componentType":5126,"count":2,"type":"VEC3"},)"
      R"({"bufferView":9,"componentType":5126,"count":1,"type":"MAT4"},)"
      R"({"bufferView":10,"componentType":5121,"count":3,"type":"VEC4"},)"
      R"({"bufferView":11,"componentType":5126,"count":3,"type":"VEC4"},)"
      R"({"bufferView":12,"componentType":5126,"count":3,"type":"VEC4"}],)" +
      "\"nodes\":[" + nodes + "]" + (parts.empty() ? "" : ",") + parts + "}";
  }

  const std::string s_triangle = R"({"attributes":{"POSITION":0,"NORMAL":1},"indices":2})";
  const std::string s_mesh = R"("meshes":[{"primitives":[)" + s_triangle + "]}]";

  // For a skin that leaves out its bind matrices
  constexpr int s_noMatrices = -1;

  // A triangle under joints; the last three are the accessors of its weights, bind matrices and joint indices
  std::string skinnedGltf(const std::string& nodes,
                          const std::string& joints,
                          const int weights,
                          const int matrices = 6,
                          const int indices = 3)
  {
    const std::string bind = matrices == s_noMatrices ? "" : R"(,"inverseBindMatrices":)" + std::to_string(matrices);

    return gltf(nodes, std::string(R"("meshes":[{"name":"tri","primitives":[{"attributes":)") +
      R"({"POSITION":0,"NORMAL":1,"JOINTS_0":)" + std::to_string(indices) + R"(,"WEIGHTS_0":)" + std::to_string(weights) +
      R"(},"indices":2}]}],"skins":[{"joints":[)" + joints + "]" + bind + "}]");
  }

  const std::string s_skinNodes =
    R"({"name":"root","children":[1,2]},{"name":"joint"},{"name":"skin","mesh":0,"skin":0})";

  struct Fixtures {
    std::filesystem::path directory;

    [[nodiscard]] std::string write(const std::string& name,
                                    const std::string& text) const
    {
      return writeText(directory, name, text).string();
    }
  };

  void checkNames(const Fixtures& fixtures)
  {
    const auto unnamed = readRig(fixtures.write("unnamed.gltf",
      gltf(R"({"children":[1,2]},{"mesh":0},{"children":[3]},{})", s_mesh)));

    check(hasBones(unnamed, { "nodes[0]", "nodes[1]", "nodes[2]", "nodes[3]" }, { -1, 0, 0, 2 }),
          "unnamed nodes: named by their index in the file, depth first");
    check(unnamed.warnings.empty(), "unnamed nodes: no warnings");

    const auto repeated = readRig(fixtures.write("repeated.gltf",
      gltf(R"({"name":"r","mesh":0,"children":[1,2,3]},{"name":"x"},{"name":"x"},{"name":"x"})", s_mesh)));

    check(repeated.warnings == std::vector<std::string> {
      "several nodes are named \"x\": what is bound by name goes to the first"
    }, "repeated name: one warning");
  }

  void checkMergedParts(const Fixtures& fixtures)
  {
    const std::string primitive = R"({"attributes":{"POSITION":0,"NORMAL":1},"indices":2,"material":)";
    const auto merged = readRig(fixtures.write("merged.gltf", gltf(R"({"mesh":0})",
      R"("meshes":[{"primitives":[)" + primitive + "0}," + primitive + "1}," + primitive + "2}]}]," +
      R"("materials":[{"alphaMode":"MASK","alphaCutoff":0.75},{"doubleSided":true},)"
      R"({"alphaMode":"MASK","alphaCutoff":0.25}])")));

    check(merged.parts.size() == 1, "three primitives: one part");

    if (merged.parts.size() == 1)
    {
      const vke::RigPart& part = merged.parts[0];
      check(part.geometry->vertices.size() == 9 && part.geometry->indices.size() == 9, "three primitives: merged");
      check(part.geometry->indices.back() >= 6, "three primitives: indices follow their vertices");
      check(part.doubleSided, "three primitives: one double-sided");
      check(part.alphaCutoff == 0.75f, "three primitives: the largest cutoff");
    }

    const auto twice = readRig(fixtures.write("twice.gltf",
      gltf(R"({"name":"r","children":[1,2]},{"name":"a","mesh":0},{"name":"b","mesh":0})", s_mesh)));

    check(twice.parts.size() == 2 && twice.parts[0].bone == 1 && twice.parts[1].bone == 2,
          "a mesh on two nodes: a part for each");
  }

  struct ScaleCase {
    const char* name;
    const char* transform;
    // How many warnings, the rest's scale and where it turns the x axis
    size_t warnings;
    float scale;
    glm::vec3 xAxis;
  };

  void checkScales(const Fixtures& fixtures)
  {
    const std::array<ScaleCase, 7> cases {{
      { .name = "uniform", .transform = R"("scale":[3,3,3])", .warnings = 0, .scale = 3.0f,
        .xAxis = { 1.0f, 0.0f, 0.0f } },
      { .name = "stretched", .transform = R"("scale":[1,2,1])", .warnings = 1, .scale = 4.0f / 3.0f,
        .xAxis = { 1.0f, 0.0f, 0.0f } },
      { .name = "sheared", .transform = R"("matrix":[1,0,0,0,1,1,0,0,0,0,1,0,0,0,0,1])", .warnings = 1,
        .scale = (2.0f + std::sqrt(2.0f)) / 3.0f, .xAxis = { 0.9238795f, -0.3826834f, 0.0f } },
      // Axes of one length, so that only the angle between them tells
      { .name = "skewed", .transform = R"("matrix":[1,0,0,0,0.6,0.8,0,0,0,0,1,0,0,0,0,1])", .warnings = 1,
        .scale = 1.0f, .xAxis = { 0.9486833f, -0.3162278f, 0.0f } },
      { .name = "zero", .transform = R"("scale":[0,0,0])", .warnings = 0, .scale = 0.0f,
        .xAxis = { 1.0f, 0.0f, 0.0f } },
      { .name = "flat", .transform = R"("scale":[1,0,1])", .warnings = 1, .scale = 2.0f / 3.0f,
        .xAxis = { 1.0f, 0.0f, 0.0f } },
      { .name = "flatTurned", .transform = R"("scale":[1,0,1],"rotation":[0,0,0.70710678,0.70710678])", .warnings = 1,
        .scale = 2.0f / 3.0f, .xAxis = { 0.0f, 1.0f, 0.0f } }
    }};

    for (const ScaleCase& scaleCase : cases)
    {
      const std::string name = std::string(scaleCase.name) + " scale";
      const auto file = readRig(fixtures.write(std::string(scaleCase.name) + ".gltf",
        gltf(std::string(R"({"name":"n","mesh":0,)") + scaleCase.transform + "}", s_mesh)));
      const vke::BoneTransform& rest = file.bones.front().rest;

      check(file.warnings.size() == scaleCase.warnings, name + ": warnings");
      check(std::abs(rest.scale - scaleCase.scale) < 1e-5f, name + ": the scale");
      check(std::abs(glm::length(rest.rotation) - 1.0f) < 1e-5f, name + ": a unit rotation");
      check(isNear(rest.rotation * glm::vec3(1.0f, 0.0f, 0.0f), scaleCase.xAxis), name + ": the rotation");

      for (const std::string& warning : file.warnings)
      {
        check(warning == "bone \"n\" has non-uniform scale or shear, which is dropped", name + ": the warning");
      }
    }
  }

  void checkMirror(const Fixtures& fixtures)
  {
    // A quarter turn about z after mirroring x
    const auto file = readRig(fixtures.write("mirror.gltf", gltf(
      R"({"name":"n","mesh":0,"scale":[-1,1,1],"rotation":[0,0,0.70710678,0.70710678],"translation":[5,0,0]})",
      s_mesh)));
    const vke::BoneTransform& rest = file.bones.front().rest;

    check(file.warnings.empty(), "mirror: no warnings");
    check(std::abs(rest.scale + 1.0f) < 1e-5f, "mirror: a negative scale");
    check(isNear(pointInWorld(file, 0, { 1.0f, 0.0f, 0.0f }), { 5.0f, -1.0f, 0.0f }), "mirror: x axis");
    check(isNear(pointInWorld(file, 0, { 0.0f, 1.0f, 0.0f }), { 4.0f, 0.0f, 0.0f }), "mirror: y axis");
    check(isNear(pointInWorld(file, 0, { 0.0f, 0.0f, 1.0f }), { 5.0f, 0.0f, 1.0f }), "mirror: z axis");
  }

  bool refusesFile(const std::string& path,
                   const std::string& part)
  {
    return throwsError<std::runtime_error>([&path] { (void)readRig(path); }, part);
  }

  // A root with a mesh and that many nodes in all
  std::string manyNodes(const int count)
  {
    std::string children;
    std::string nodes;

    for (int i = 1; i < count; ++i)
    {
      children += (i > 1 ? "," : "") + std::to_string(i);
      nodes += ",{}";
    }

    return gltf(R"({"mesh":0,"children":[)" + children + "]}" + nodes, s_mesh);
  }

  void checkBoneLimit(const Fixtures& fixtures)
  {
    const auto most = readRig(fixtures.write("most.gltf", manyNodes(256)));

    check(most.bones.size() == 256, "256 nodes are read");
    check(refusesFile(fixtures.write("more.gltf", manyNodes(257)), "more than 256 nodes"), "257 nodes are refused");
  }

  void checkJoints(const Fixtures& fixtures)
  {
    const auto gap = readRig(fixtures.write("gap.gltf", skinnedGltf(s_skinNodes, "1", 5)));

    check(gap.warnings == std::vector<std::string> { "mesh \"tri\": 1 vertices have no joint and follow the first one" },
          "unweighted vertex: warned");
    check(gap.parts.size() == 1 && gap.parts[0].bone == 1 && gap.parts[0].geometry->vertices.size() == 3,
          "unweighted vertex: follows the joint");

    const auto unused = readRig(fixtures.write("unused.gltf", skinnedGltf(
      R"({"name":"root","children":[1,2]},{"name":"joint"},{"name":"skin","mesh":0,"skin":0},)"
      R"({"name":"out"})", "1,3", 4)));

    check(unused.parts.size() == 1 && unused.warnings.empty(), "a joint outside the scene without vertices does no harm");

    const auto shared = readRig(fixtures.write("shared.gltf", skinnedGltf(
      R"({"name":"root","children":[1,2,3]},{"name":"joint"},{"name":"a","mesh":0,"skin":0},)"
      R"({"name":"b","mesh":0,"skin":0})", "1", 4)));

    check(shared.parts.size() == 1 && shared.parts[0].geometry->indices.size() == 3 && shared.warnings.size() == 1,
          "a skinned mesh on two nodes: drawn once and warned");

    const auto unnamed = readRig(fixtures.write("unnamedJoint.gltf", skinnedGltf(
      R"({"name":"root","children":[1,2]},{},{"name":"skin","mesh":0,"skin":0})", "1", 4)));

    check(unnamed.parts.size() == 1 && unnamed.parts[0].bone == 1, "an unnamed joint is found");

    const std::string outside =
      R"({"name":"root","children":[2]},{"name":"out"},{"name":"skin","mesh":0,"skin":0})";

    check(refusesFile(fixtures.write("outside.gltf", skinnedGltf(outside, "1", 4)), "\"out\" is no node"),
          "a joint outside the scene is refused");
  }

  std::string littleEndian(const size_t value)
  {
    std::string bytes;

    for (int shift = 0; shift < 32; shift += 8)
    {
      bytes += static_cast<char>(value >> shift & 0xFF);
    }

    return bytes;
  }

  // Of a binary glTF file, its length first
  std::string chunk(const std::string& type,
                    const std::string& data)
  {
    return littleEndian(data.size()) + type + data;
  }

  // The glTF text as a binary file, with tri.bin in it
  std::string glb(const Fixtures& fixtures,
                  std::string json)
  {
    const std::string uri = R"("uri":"tri.bin",)";
    json.erase(json.find(uri), uri.size());
    json.resize((json.size() + 3) / 4 * 4, ' ');

    std::ifstream file(fixtures.directory / "tri.bin", std::ios::binary);
    const std::string buffer(std::istreambuf_iterator<char>(file), {});
    const std::string chunks = chunk("JSON", json) + chunk(std::string("BIN\0", 4), buffer);

    return "glTF" + littleEndian(2) + littleEndian(12 + chunks.size()) + chunks;
  }

  // Valid files that Assimp crashes on, so each reader has to refuse them first
  void checkNoBindMatrices(const Fixtures& fixtures)
  {
    const std::string with = skinnedGltf(s_skinNodes, "1", 4);
    const std::string without = skinnedGltf(s_skinNodes, "1", 4, s_noMatrices);
    const std::string reason = "a skin without inverseBindMatrices is not supported yet";

    check(readRig(fixtures.write("bind.gltf", with)).parts.size() == 1, "bind matrices: read");
    check(readRig(fixtures.write("bind.glb", glb(fixtures, with))).parts.size() == 1, "bind matrices: read from a glb");

    const std::string path = fixtures.write("noBind.gltf", without);
    check(refusesFile(path, reason), "no bind matrices: refused");
    check(refusesFile(path, path), "no bind matrices: the file is named");
    check(refusesFile(fixtures.write("noBind.glb", glb(fixtures, without)), reason), "no bind matrices: a glb is refused");
    // Assimp tells these by their content
    check(readRig(fixtures.write("bind.model", with)).parts.size() == 1, "another extension: read");
    check(refusesFile(fixtures.write("noBind.model", without), reason), "another extension: refused");
    check(throwsError<std::runtime_error>([&path] { (void)vke::modelFileHasRig(path.c_str()); }, reason),
          "no bind matrices: no rig to ask about");
    check(throwsError<std::runtime_error>([&path] { (void)vke::importModel(path, s_identity); }, reason),
          "no bind matrices: no model");
  }

  // The skins are found by where they are in the file, not by the words
  void checkBindMatricesSearch(const Fixtures& fixtures)
  {
    const auto skins = [](const std::string& list) {
      std::string text = skinnedGltf(s_skinNodes, "1", 4);
      return text.replace(text.find("\"skins\":"), std::string::npos, "\"skins\" : [" + list + "]}");
    };
    const std::string good = R"({"joints":[1],"inverseBindMatrices" : 6})";
    const std::string bad = R"({"joints":[1]})";
    const std::string reason = "a skin without inverseBindMatrices";

    check(readRig(fixtures.write("two.gltf", skins(good + "," + good))).parts.size() == 1, "two skins: read");
    check(refusesFile(fixtures.write("second.gltf", skins(good + "," + bad)), reason), "the second skin without: refused");
    check(refusesFile(fixtures.write("first.gltf", skins(bad + "," + good)), reason), "the first skin without: refused");
    check(refusesFile(fixtures.write("named.gltf", skins(R"({"name":"inverseBindMatrices","joints":[1]})")), reason),
          "a skin of that name: refused");
    check(refusesFile(fixtures.write("nested.gltf", skins(R"({"joints":[1],"extras":{"inverseBindMatrices":6}})")),
                      reason), "only in the extras: refused");
    check(readRig(fixtures.write("quoted.gltf", skins(
            R"({"name":"a\"}]{","extras":{"skins":[{}]},"joints":[1],"inverseBindMatrices":6})"))).parts.size() == 1,
          "brackets in a name and skins in the extras: read");
  }

  // glTF 1 names its skins in an object and their matrices by text
  void checkFirstGltf(const Fixtures& fixtures)
  {
    const std::string path = fixtures.write("gltf1.gltf",
      R"({"asset":{"version":"1.0"},"scene":"s","scenes":{"s":{"nodes":["n"]}},"nodes":{"n":{"meshes":["m"]}},)"
      R"("meshes":{"m":{"primitives":[{"attributes":{"POSITION":"p"},"indices":"i"}]}},)"
      R"("skins":{"k":{"jointNames":["n"],"inverseBindMatrices":"b"}},)"
      R"("buffers":{"d":{"uri":"tri.bin","byteLength":520}},"bufferViews":{)"
      R"("v":{"buffer":"d","byteOffset":0,"byteLength":36},"w":{"buffer":"d","byteOffset":72,"byteLength":6},)"
      R"("x":{"buffer":"d","byteOffset":188,"byteLength":64}},"accessors":{)"
      R"("p":{"bufferView":"v","byteOffset":0,"componentType":5126,"count":3,"type":"VEC3"},)"
      R"("i":{"bufferView":"w","byteOffset":0,"componentType":5123,"count":3,"type":"SCALAR"},)"
      R"("b":{"bufferView":"x","byteOffset":0,"componentType":5126,"count":1,"type":"MAT4"}}})");

    check(vke::importModel(path, s_identity).indices.size() == 3, "glTF 1 with a skin: read");
  }

  void checkMirroredJoint(const Fixtures& fixtures)
  {
    const auto file = readRig(fixtures.write("mirroredJoint.gltf", skinnedGltf(s_skinNodes, "1", 4, 9)));

    if (file.parts.size() != 1 || file.parts[0].geometry->indices.size() != 3)
    {
      check(false, "mirrored joint: one triangle");
      return;
    }

    const auto& [vertices, indices] = *file.parts[0].geometry;
    const glm::vec3 a = vertices[indices[0]].pos;
    const glm::vec3 facing = glm::cross(vertices[indices[1]].pos - a, vertices[indices[2]].pos - a);
    const float half = std::sqrt(0.5f);

    check(isNear(vertices[indices[0]].normal, { half, 0.0f, half }), "mirrored joint: the normal");
    check(isNear(glm::normalize(facing), { half, 0.0f, half }), "mirrored joint: the triangle faces along it");
  }

  void checkStrongestJoint(const Fixtures& fixtures)
  {
    const std::string nodes =
      R"({"name":"root","children":[1,2,3]},{"name":"a"},{"name":"b"},{"name":"skin","mesh":0,"skin":0})";
    const auto tied = readRig(fixtures.write("tied.gltf", skinnedGltf(nodes, "1,2", 11, 6, 10)));
    const auto twice = readRig(fixtures.write("twiceWeighted.gltf", skinnedGltf(nodes, "1,2", 12, 6, 10)));

    check(tied.parts.size() == 1 && tied.parts[0].bone == 1, "equal weights: the earlier joint");
    check(twice.parts.size() == 1 && twice.parts[0].bone == 2, "a joint listed twice: its weights add up");
    check(twice.warnings.size() == 1 && twice.warnings[0].find("3 vertices have more") != std::string::npos,
          "a joint listed twice: counted once");
  }

  void checkRigDetection(const Fixtures& fixtures)
  {
    const std::string animation = fixtures.write("animation.gltf", gltf(R"({"name":"n"})",
      R"("animations":[{"samplers":[{"input":7,"output":8}],)"
      R"("channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}])"));

    const auto hasRig = [](const std::string& path) { return vke::modelFileHasRig(path.c_str()); };

    check(!hasRig(assetPath("rig_arm.gltf")), "no rig: meshes on nodes");
    check(!hasRig(assetPath("cube.obj")), "no rig: an obj");
    check(hasRig(assetPath("rig_arm_skinned.gltf")), "a rig: a skinned mesh");
    check(hasRig(assetPath("rig_arm_blended.gltf")), "a rig: blended weights");
    check(hasRig(animation), "a rig: animations without meshes");
    const auto alone = readRig(animation);
    check(alone.bones.size() == 1 && alone.clips.size() == 1 && alone.parts.empty(),
          "animations without meshes: bones and clips, no parts");
    check(refusesFile(fixtures.write("empty.gltf", gltf(R"({"name":"n"})", "")), "Model has no meshes"),
          "neither meshes nor animations: refused");
  }

  void checkRefusals(const Fixtures& fixtures)
  {
    const std::string absent = (fixtures.directory / "absent.gltf").string();
    const std::string lines = fixtures.write("lines.obj", "v 0 0 0\nv 1 0 0\nl 1 2\n");

    check(refusesFile(absent, absent), "missing file: refused");
    check(throwsError<std::runtime_error>([&absent] { (void)vke::modelFileHasRig(absent.c_str()); }, absent),
          "missing file: no rig to ask about");
    check(refusesFile(lines, "lines.obj"), "no triangles: refused");
    check(throwsError<std::invalid_argument>([] { (void)vke::readRiggedModelFile(nullptr, s_identity); },
                                             "readRiggedModelFile: path"), "null path: read");
    check(throwsError<std::invalid_argument>([] { (void)vke::modelFileHasRig(nullptr); },
                                             "modelFileHasRig: path"), "null path: asked");
  }

} // namespace

namespace rigTest {

  void checkFixtureFiles(const std::filesystem::path& directory)
  {
    const Fixtures fixtures { .directory = directory };

    writeTriangleBuffer(directory);
    checkNames(fixtures);
    checkMergedParts(fixtures);
    checkScales(fixtures);
    checkMirror(fixtures);
    checkBoneLimit(fixtures);
    checkJoints(fixtures);
    checkNoBindMatrices(fixtures);
    checkBindMatricesSearch(fixtures);
    checkFirstGltf(fixtures);
    checkMirroredJoint(fixtures);
    checkStrongestJoint(fixtures);
    checkRigDetection(fixtures);
    checkRefusals(fixtures);
  }

} // namespace rigTest
