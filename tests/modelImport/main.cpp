// Headless checks of the model file import: meshes without texture coordinates, files with several meshes, point and
// line elements next to triangles, and files with nothing to draw. Fixture files are written to a temp directory.
// No engine, no GPU: ctest runs this.
#include "source/components/assets/objects/ModelImport.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/geometric.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  std::filesystem::path writeObj(const std::filesystem::path& directory,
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

  vke::ImportedModel load(const std::filesystem::path& path)
  {
    return vke::importModel(path.string(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  }

  bool throwsRuntimeError(const std::filesystem::path& path)
  {
    try
    {
      (void)load(path);
    }
    catch (const std::runtime_error& e)
    {
      std::cout << "  (threw: " << e.what() << ")\n";
      return true;
    }

    return false;
  }

  // Whether the import throws std::runtime_error with the path as given and some reason besides it
  bool failureNamesPath(const std::string& path)
  {
    try
    {
      (void)vke::importModel(path, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    }
    catch (const std::runtime_error& e)
    {
      const std::string message = e.what();
      std::cout << "  (threw: " << message << ")\n";

      const std::string named = "(" + path + "): ";
      const auto at = message.find(named);

      return at != std::string::npos && message.size() > at + named.size();
    }

    return false;
  }

  void checkFailureMessages(const std::filesystem::path& directory)
  {
    check(failureNamesPath((directory / "absent.obj").string()), "missing file: message has the path and a reason");
    check(failureNamesPath(writeObj(directory, "broken.glb", "not a model\n").string()),
          "broken glb: message has the path and a reason");
    check(failureNamesPath(writeObj(directory, "broken.obj", "not a model\n").string()),
          "broken obj: message has the path and a reason");
    check(failureNamesPath(""), "empty path: message has a reason");
  }

  bool indicesInRange(const vke::ImportedModel& model)
  {
    for (const uint32_t index : model.indices)
    {
      if (index >= model.vertices.size())
      {
        return false;
      }
    }

    return true;
  }

  void checkMissingTextureCoordinates(const std::filesystem::path& directory)
  {
    const auto path = writeObj(directory, "nouv.obj",
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\n"
      "f 1 2 3\nf 1 2 4\nf 1 3 4\nf 2 3 4\n");
    const auto model = load(path);

    check(model.indices.size() == 12, "no uv: four triangles");
    check(model.vertices.size() >= 4, "no uv: vertices present");
    check(indicesInRange(model), "no uv: indices in range");

    bool zeroUvs = true;
    bool unitNormals = true;

    for (const auto& vertex : model.vertices)
    {
      zeroUvs = zeroUvs && vertex.texCoord.x == 0.0f && vertex.texCoord.y == 0.0f;
      unitNormals = unitNormals && std::abs(glm::length(vertex.normal) - 1.0f) < 1e-3f;
    }

    check(zeroUvs, "no uv: texture coordinates are zero");
    check(unitNormals, "no uv: normals are unit length");
  }

  void checkTwoObjects(const std::filesystem::path& directory)
  {
    // Two materials: the import pre-transforms vertices, which joins meshes that share a material into one
    (void)writeObj(directory, "two.mtl", "newmtl red\nKd 1 0 0\nnewmtl blue\nKd 0 0 1\n");
    const auto path = writeObj(directory, "two.obj",
      "mtllib two.mtl\n"
      "o near\nusemtl red\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf 1 2 3 4\n"
      "o far\nusemtl blue\nv 10 0 0\nv 11 0 0\nv 11 1 0\nv 10 1 0\nf 5 6 7 8\n");

    Assimp::Importer importer;
    const aiScene* scene = importer.ReadFile(path.string(), aiProcess_Triangulate | aiProcess_PreTransformVertices);
    check(scene && scene->mNumMeshes == 2, "two objects: the fixture imports as two meshes");

    const auto model = load(path);

    check(model.indices.size() == 12, "two objects: four triangles");
    check(indicesInRange(model), "two objects: indices in range");

    int nearTriangles = 0;
    int farTriangles = 0;
    bool consistent = true;

    for (size_t i = 0; i + 2 < model.indices.size(); i += 3)
    {
      const bool a = model.vertices[model.indices[i]].pos.x > 5.0f;
      const bool b = model.vertices[model.indices[i + 1]].pos.x > 5.0f;
      const bool c = model.vertices[model.indices[i + 2]].pos.x > 5.0f;
      consistent = consistent && a == b && b == c;
      (a ? farTriangles : nearTriangles)++;
    }

    check(consistent, "two objects: no triangle mixes the objects' vertices");
    check(nearTriangles == 2 && farTriangles == 2, "two objects: both objects present");
  }

  // glTF's doubleSided reaches the import, one two-sided material being enough for the merged model
  void checkDoubleSided(const std::filesystem::path& directory)
  {
    // One triangle: three positions, then three 16 bit indices
    {
      std::ofstream binary(directory / "sided.bin", std::ios::binary);
      constexpr float positions[9] { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
      constexpr uint16_t indices[4] { 0, 1, 2, 0 };
      binary.write(reinterpret_cast<const char*>(positions), sizeof(positions));
      binary.write(reinterpret_cast<const char*>(indices), sizeof(indices));
    }

    const auto gltf = [](const std::string& materials) {
      const std::string primitive = R"({"attributes":{"POSITION":0},"indices":1,"material":)";

      return std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)") +
             R"("meshes":[{"primitives":[)" + primitive + "0}," + primitive + "1}]}]," +
             R"("materials":[)" + materials + "]," +
             R"("buffers":[{"uri":"sided.bin","byteLength":44}],)" +
             R"("bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],)" +
             R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],)" +
             R"("max":[1,1,0]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";
    };

    const std::string plain = R"({"name":"a"},{"name":"b","doubleSided":false})";
    const std::string mixed = R"({"name":"a"},{"name":"b","doubleSided":true})";

    check(!load(writeObj(directory, "plain.gltf", gltf(plain))).doubleSided, "gltf: one-sided materials");
    check(load(writeObj(directory, "mixed.gltf", gltf(mixed))).doubleSided, "gltf: one double-sided material");
    check(!load(writeObj(directory, "obj.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")).doubleSided,
          "obj: nothing says double-sided");

  // glTF's alphaMode MASK reports its cutoff (0.5 unless given), the largest of the materials', and nothing else does
  const std::string blended = R"({"name":"a","alphaMode":"BLEND","alphaCutoff":0.7},{"name":"b"})";
  const std::string masked = R"({"name":"a","alphaMode":"MASK"},{"name":"b"})";
  const std::string twoMasks =
    R"({"name":"a","alphaMode":"MASK","alphaCutoff":0.25},{"name":"b","alphaMode":"MASK","alphaCutoff":0.75})";
  check(load(writeObj(directory, "blend.gltf", gltf(blended))).alphaCutoff == 0.0f, "gltf: blended is not a mask");
  check(load(writeObj(directory, "mask.gltf", gltf(masked))).alphaCutoff == 0.5f, "gltf: a mask's default cutoff");
  check(load(writeObj(directory, "masks.gltf", gltf(twoMasks))).alphaCutoff == 0.75f, "gltf: the largest cutoff");
  check(load(directory / "obj.obj").alphaCutoff == 0.0f, "obj: nothing says masked");
  }

  void checkLinesAndPoints(const std::filesystem::path& directory)
  {
    const auto path = writeObj(directory, "mixed.obj",
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 2 2 2\nv 3 3 3\n"
      "f 1 2 3\nl 4 5\np 4\n");
    const auto model = load(path);

    check(model.indices.size() == 3, "mixed: only the triangle's indices");
    check(indicesInRange(model), "mixed: indices in range");

    bool onlyTriangleVertices = true;

    for (const auto& vertex : model.vertices)
    {
      onlyTriangleVertices = onlyTriangleVertices && vertex.pos.x <= 1.0f;
    }

    check(onlyTriangleVertices, "mixed: no line or point vertices");
  }

  void checkNothingToDraw(const std::filesystem::path& directory)
  {
    check(throwsRuntimeError(writeObj(directory, "lines.obj", "v 0 0 0\nv 1 0 0\nl 1 2\n")),
          "lines only: throws runtime_error");
    check(throwsRuntimeError(writeObj(directory, "points.obj", "v 0 0 0\nv 1 0 0\np 1\np 2\n")),
          "points only: throws runtime_error");
    check(throwsRuntimeError(writeObj(directory, "vertices.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\n")),
          "vertices only: throws runtime_error");
    check(throwsRuntimeError(directory / "missing.obj"), "missing file: throws runtime_error");

    const aiScene empty;

    try
    {
      (void)vke::importModel(&empty, "empty-model", glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
      check(false, "scene without meshes: throws runtime_error");
    }
    catch (const std::runtime_error& e)
    {
      check(std::string(e.what()).find("empty-model") != std::string::npos,
            "scene without meshes: message names the model");
    }
  }

  void checkTextureCoordinates(const std::filesystem::path& directory)
  {
    const auto path = writeObj(directory, "uv.obj",
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "vt 0.25 0.1\nvt 0.75 0.2\nvt 0.5 0.9\n"
      "vn 0 0 1\n"
      "f 1/1/1 2/2/1 3/3/1\n");
    const auto model = load(path);

    check(model.indices.size() == 3 && model.vertices.size() == 3, "uv: one triangle");

    bool found = false;

    for (const auto& vertex : model.vertices)
    {
      // aiProcess_FlipUVs turns v into 1 - v
      if (vertex.pos.x == 1.0f && vertex.pos.y == 0.0f)
      {
        found = std::abs(vertex.texCoord.x - 0.75f) < 1e-5f && std::abs(vertex.texCoord.y - 0.8f) < 1e-5f;
      }
    }

    check(found, "uv: texture coordinates kept with v flipped");
  }

} // namespace

int main()
{
  const auto directory = std::filesystem::temp_directory_path() /
    ("vke_modelImport_" + std::to_string(std::random_device {}()));
  std::filesystem::create_directories(directory);

  try
  {
    checkMissingTextureCoordinates(directory);
    checkTwoObjects(directory);
    checkDoubleSided(directory);
    checkLinesAndPoints(directory);
    checkNothingToDraw(directory);
    checkTextureCoordinates(directory);
    checkFailureMessages(directory);
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: unexpected exception: " << e.what() << '\n';
    ++g_failures;
  }

  std::error_code ignored;
  std::filesystem::remove_all(directory, ignored);

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
