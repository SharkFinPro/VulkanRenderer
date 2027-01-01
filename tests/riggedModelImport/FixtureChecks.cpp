// The checks that write their own files: glTF text over one small buffer
#include "RigChecks.h"
#include "source/components/assets/objects/RiggedModelFile.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

  using namespace rigTest;

  std::filesystem::path writeText(const std::filesystem::path& directory,
                                  const std::string& name,
                                  const std::string& text)
  {
    const auto path = directory / name;
    std::ofstream file(path);
    file << text;

    if (!file)
    {
      throw std::runtime_error("cannot write fixture " + path.string());
    }

    return path;
  }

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
      R"("buffers":[{"uri":"tri.bin","byteLength":348}],"bufferViews":[)"
      R"({"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},)"
      R"({"buffer":0,"byteOffset":72,"byteLength":6},{"buffer":0,"byteOffset":80,"byteLength":12},)"
      R"({"buffer":0,"byteOffset":92,"byteLength":48},{"buffer":0,"byteOffset":140,"byteLength":48},)"
      R"({"buffer":0,"byteOffset":188,"byteLength":128},{"buffer":0,"byteOffset":316,"byteLength":8},)"
      R"({"buffer":0,"byteOffset":324,"byteLength":24}],"accessors":[)"
      R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
      R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
      R"({"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"},)"
      R"({"bufferView":3,"componentType":5121,"count":3,"type":"VEC4"},)"
      R"({"bufferView":4,"componentType":5126,"count":3,"type":"VEC4"},)"
      R"({"bufferView":5,"componentType":5126,"count":3,"type":"VEC4"},)"
      R"({"bufferView":6,"componentType":5126,"count":2,"type":"MAT4"},)"
      R"({"bufferView":7,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},)"
      R"({"bufferView":8,"componentType":5126,"count":2,"type":"VEC3"}],)" +
      "\"nodes\":[" + nodes + "]" + (parts.empty() ? "" : ",") + parts + "}";
  }

  const std::string s_triangle = R"({"attributes":{"POSITION":0,"NORMAL":1},"indices":2})";
  const std::string s_mesh = R"("meshes":[{"primitives":[)" + s_triangle + "]}]";

  // A triangle under a joint; weights is the accessor of the weights
  std::string skinnedGltf(const std::string& nodes,
                          const std::string& joints,
                          const int weights)
  {
    return gltf(nodes, std::string(R"("meshes":[{"name":"tri","primitives":[{"attributes":)") +
      R"({"POSITION":0,"NORMAL":1,"JOINTS_0":3,"WEIGHTS_0":)" + std::to_string(weights) +
      R"(},"indices":2}]}],"skins":[{"joints":[)" + joints + R"(],"inverseBindMatrices":6}])");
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

  template <typename Exception, typename Call>
  bool throwsError(const Call& call,
                   const std::string& part)
  {
    try
    {
      call();
    }
    catch (const Exception& e)
    {
      std::cout << "  (threw: " << e.what() << ")\n";
      return std::string(e.what()).find(part) != std::string::npos;
    }

    return false;
  }

  void checkRigDetection(const Fixtures& fixtures)
  {
    const auto hasRig = [](const std::string& path) { return vke::modelFileHasRig(path.c_str()); };

    check(!hasRig(assetPath("cube.obj")), "no rig: an obj");
    check(!hasRig(fixtures.write("nodes.gltf",
                                 gltf(R"({"name":"a","mesh":0,"children":[1]},{"name":"b","mesh":0})", s_mesh))),
          "no rig: meshes on nodes");
    check(hasRig(fixtures.write("skinned.gltf", skinnedGltf(s_skinNodes, "1", 4))), "a rig: a skinned mesh");
    check(hasRig(fixtures.write("animation.gltf", gltf(R"({"name":"n"})",
      R"("animations":[{"samplers":[{"input":7,"output":8}],)"
      R"("channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}])"))),
          "a rig: animations without meshes");
  }

  void checkRefusals(const Fixtures& fixtures)
  {
    const std::string absent = (fixtures.directory / "absent.gltf").string();

    check(throwsError<std::runtime_error>([&absent] { (void)vke::modelFileHasRig(absent.c_str()); }, absent),
          "missing file: no rig to ask about");
    check(throwsError<std::invalid_argument>([] { (void)vke::modelFileHasRig(nullptr); },
                                             "modelFileHasRig: path"), "null path: asked");
  }

} // namespace

namespace rigTest {

  void checkFixtureFiles(const std::filesystem::path& directory)
  {
    const Fixtures fixtures { .directory = directory };

    writeTriangleBuffer(directory);
    checkRigDetection(fixtures);
    checkRefusals(fixtures);
  }

} // namespace rigTest
