#ifndef VKE_TESTS_MODELFILE_H
#define VKE_TESTS_MODELFILE_H

#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// Writes triangles as a binary glTF file, which is read much faster than text
class ModelFile {
public:
  static void write(const std::filesystem::path& path,
                    const std::vector<vke::Vertex>& vertices,
                    const std::vector<uint32_t>& indices)
  {
    std::vector<float> values;
    values.reserve(vertices.size() * s_vertexFloats);

    for (const vke::Vertex& vertex : vertices)
    {
      values.insert(values.end(), { vertex.pos.x, vertex.pos.y, vertex.pos.z, vertex.normal.x, vertex.normal.y,
                                    vertex.normal.z, vertex.texCoord.x, vertex.texCoord.y });
    }

    const auto vertexBytes = static_cast<uint32_t>(values.size() * sizeof(float));
    const auto indexBytes = static_cast<uint32_t>(indices.size() * sizeof(uint32_t));
    const std::string json = describe(vertices.size(), indices.size(), vertexBytes, indexBytes);
    const uint32_t binaryBytes = vertexBytes + indexBytes;

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    writeNumbers(file, { s_magic, 2, static_cast<uint32_t>(28 + json.size() + binaryBytes) });
    writeNumbers(file, { static_cast<uint32_t>(json.size()), s_jsonChunk });
    file.write(json.data(), static_cast<std::streamsize>(json.size()));
    writeNumbers(file, { binaryBytes, s_binaryChunk });
    file.write(reinterpret_cast<const char*>(values.data()), vertexBytes);
    file.write(reinterpret_cast<const char*>(indices.data()), indexBytes);
    file.close();

    if (file.fail())
    {
      throw std::runtime_error("Failed to write " + path.string());
    }
  }

private:
  static constexpr size_t s_vertexFloats = 8;
  static constexpr uint32_t s_magic = 0x46546C67;
  static constexpr uint32_t s_jsonChunk = 0x4E4F534A;
  static constexpr uint32_t s_binaryChunk = 0x004E4942;

  static void writeNumbers(std::ofstream& file,
                           const std::vector<uint32_t>& numbers)
  {
    file.write(reinterpret_cast<const char*>(numbers.data()),
               static_cast<std::streamsize>(numbers.size() * sizeof(uint32_t)));
  }

  // Padded with spaces to a multiple of four bytes
  static std::string describe(const size_t vertexCount,
                              const size_t indexCount,
                              const uint32_t vertexBytes,
                              const uint32_t indexBytes)
  {
    std::ostringstream json;

    json << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
         << R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}],)"
         << R"("accessors":[{"bufferView":0,"componentType":5126,"count":)" << vertexCount
         << R"(,"type":"VEC3","min":[-2,-2,-2],"max":[2,2,2]},)"
         << R"({"bufferView":0,"byteOffset":12,"componentType":5126,"count":)" << vertexCount << R"(,"type":"VEC3"},)"
         << R"({"bufferView":0,"byteOffset":24,"componentType":5126,"count":)" << vertexCount << R"(,"type":"VEC2"},)"
         << R"({"bufferView":1,"componentType":5125,"count":)" << indexCount << R"(,"type":"SCALAR"}],)"
         << R"("bufferViews":[{"buffer":0,"byteLength":)" << vertexBytes << R"(,"byteStride":32},)"
         << R"({"buffer":0,"byteOffset":)" << vertexBytes << R"(,"byteLength":)" << indexBytes << R"(}],)"
         << R"("buffers":[{"byteLength":)" << vertexBytes + indexBytes << "}]}";

    std::string text = json.str();
    text.resize((text.size() + 3) / 4 * 4, ' ');

    return text;
  }
};

#endif //VKE_TESTS_MODELFILE_H
