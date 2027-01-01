// The checks of what is warned of in a skin that is bound badly (RigDefects.h). Each writes a glTF file with up to
// eight joints a vertex, so that the weights are what Assimp makes of them.
#include "RigChecks.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

  using namespace rigTest;

  constexpr size_t s_slots = 8;
  constexpr size_t s_joints = 6;

  // Column-major, as glTF has it
  using Matrix = std::array<float, 16>;

  constexpr Matrix s_identityMatrix { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

  struct SkinPoint {
    glm::vec3 position;
    // Joints and what they weigh
    std::vector<std::pair<uint8_t, float>> weights;
  };

  struct Skin {
    std::vector<SkinPoint> points;
    std::vector<uint16_t> indices;
    std::array<Matrix, s_joints> binds {
      s_identityMatrix, s_identityMatrix, s_identityMatrix, s_identityMatrix, s_identityMatrix, s_identityMatrix
    };
  };

  // Writes the values and describes them as the next accessor, each in a view of its own
  class BufferWriter {
  public:
    explicit BufferWriter(const std::filesystem::path& path)
      : m_file(path, std::ios::binary)
    {}

    template <typename Value>
    void add(const std::vector<Value>& values,
             const size_t count,
             const std::string& type)
    {
      const size_t bytes = values.size() * sizeof(Value);
      const std::string separator = m_views.empty() ? "" : ",";

      m_views += separator + R"({"buffer":0,"byteOffset":)" + std::to_string(m_size) + R"(,"byteLength":)" +
                 std::to_string(bytes) + "}";
      m_accessors += separator + R"({"bufferView":)" + std::to_string(m_count++) + R"(,"count":)" +
                     std::to_string(count) + "," + type + "}";

      m_file.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(bytes));
      m_size += bytes;

      for (; m_size % 4 != 0; ++m_size)
      {
        m_file.put('\0');
      }

      if (!m_file)
      {
        throw std::runtime_error("cannot write the buffer of a skin");
      }
    }

    [[nodiscard]] std::string describe(const std::string& uri) const
    {
      return R"("buffers":[{"uri":")" + uri + R"(","byteLength":)" + std::to_string(m_size) + R"(}],"bufferViews":[)" +
             m_views + R"(],"accessors":[)" + m_accessors + "]";
    }

  private:
    std::ofstream m_file;
    std::string m_views;
    std::string m_accessors;
    size_t m_size = 0;
    size_t m_count = 0;
  };

  // Accessors 0 to 2 are the positions, the indices and the bind matrices, then the joints and weights of each set
  std::string writeBuffer(const std::filesystem::path& path,
                          const Skin& skin)
  {
    const size_t count = skin.points.size();
    BufferWriter buffer(path);

    std::vector<float> positions;
    std::vector<float> binds;

    for (const SkinPoint& point : skin.points)
    {
      positions.insert(positions.end(), { point.position.x, point.position.y, point.position.z });
    }

    for (const Matrix& bind : skin.binds)
    {
      binds.insert(binds.end(), bind.begin(), bind.end());
    }

    buffer.add(positions, count, R"("componentType":5126,"type":"VEC3")");
    buffer.add(skin.indices, skin.indices.size(), R"("componentType":5123,"type":"SCALAR")");
    buffer.add(binds, s_joints, R"("componentType":5126,"type":"MAT4")");

    for (size_t first = 0; first < s_slots; first += 4)
    {
      std::vector<uint8_t> joints(count * 4);
      std::vector<float> weights(count * 4);

      for (size_t i = 0; i < count; ++i)
      {
        for (size_t slot = first; slot < first + 4 && slot < skin.points[i].weights.size(); ++slot)
        {
          joints[i * 4 + slot - first] = skin.points[i].weights[slot].first;
          weights[i * 4 + slot - first] = skin.points[i].weights[slot].second;
        }
      }

      buffer.add(joints, count, R"("componentType":5121,"type":"VEC4")");
      buffer.add(weights, count, R"("componentType":5126,"type":"VEC4")");
    }

    return buffer.describe(path.filename().string());
  }

  // The warnings of the skin but for the one that its joints blend, which is not a defect. Keeping it whole warns
  // of them too, and may add that a vertex whose weight is not finite has no joint.
  std::vector<std::string> defects(const std::filesystem::path& directory,
                                   const Skin& skin)
  {
    const std::string buffer = writeBuffer(directory / "defect.bin", skin);
    const auto path = writeText(directory, "defect.gltf",
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
      R"("nodes":[{"name":"root","children":[1,2,3,4,5,6,7]},)"
      R"({"name":"j0"},{"name":"j1"},{"name":"j2"},{"name":"j3"},{"name":"j4"},{"name":"j5"},)"
      R"({"name":"skin","mesh":0,"skin":0}],"skins":[{"joints":[1,2,3,4,5,6],"inverseBindMatrices":2}],)"
      R"("meshes":[{"name":"m","primitives":[{"attributes":{"POSITION":0,"JOINTS_0":3,"WEIGHTS_0":4,"JOINTS_1":5,)"
      R"("WEIGHTS_1":6},"indices":1}]}],)" + buffer + "}");

    std::vector<std::string> warnings = readRig(path.string()).warnings;
    std::erase_if(warnings, [](const std::string& warning) {
      return warning.find("until skinned meshes are supported") != std::string::npos;
    });

    const auto kept = vke::readRiggedModelFile(path.string().c_str(), s_identity, vke::defaultClipSampleRate,
                                               vke::SkinnedMeshes::keep);
    const bool warned = std::ranges::all_of(warnings, [&kept](const std::string& warning) {
      return std::ranges::find(kept.warnings, warning) != kept.warnings.end();
    });

    check(kept.skin && warned, "kept whole: warned of the same defects");

    return warnings;
  }

  // A triangle with these weights at each corner
  Skin triangle(const std::vector<std::pair<uint8_t, float>>& weights)
  {
    return {
      .points = { { { 0, 0, 0 }, weights }, { { 1, 0, 0 }, weights }, { { 0, 1, 0 }, weights } },
      .indices = { 0, 1, 2 }
    };
  }

  // Two triangles side by side whose shared edge is split, as along a texture seam
  Skin seam(const std::vector<std::pair<uint8_t, float>>& left,
            const std::vector<std::pair<uint8_t, float>>& right)
  {
    return {
      .points = { { { -1, 0, 0 }, left }, { { 0, 0, 0 }, left }, { { 0, 1, 0 }, left },
                  { { 1, 0, 0 }, right }, { { 0, 1, 0 }, right }, { { -0.0f, 0, 0 }, right } },
      .indices = { 0, 1, 2, 3, 4, 5 }
    };
  }

  using Warnings = std::vector<std::string>;

  void checkWeightCounts(const std::filesystem::path& directory)
  {
    const Warnings crowded {
      "mesh \"m\": 3 vertices have more than 4 joints: a skinned mesh keeps the 4 strongest"
    };

    check(defects(directory, triangle({ { 0, 0.25f }, { 1, 0.25f }, { 2, 0.25f }, { 3, 0.25f } })).empty(),
          "four joints: no defect");
    check(defects(directory, triangle({ { 0, 0.2f }, { 1, 0.2f }, { 2, 0.2f }, { 3, 0.2f }, { 4, 0.2f } })) == crowded,
          "five joints: warned");
    check(defects(directory, triangle({ { 0, 0.2f }, { 1, 0.2f }, { 2, 0.2f }, { 3, 0.2f }, { 0, 0.2f } })).empty(),
          "four joints, one of them twice: no defect");
  }

  void checkWeightSums(const std::filesystem::path& directory)
  {
    const Warnings unnormalized { "mesh \"m\": 3 vertices have weights that do not add up to 1" };

    check(defects(directory, triangle({ { 0, 0.6f }, { 1, 0.395f } })).empty(), "a sum within rounding: no defect");
    check(defects(directory, triangle({ { 0, 0.5f }, { 1, 0.4f } })) == unnormalized, "a sum below 1: warned");
    check(defects(directory, triangle({ { 0, 1.0f }, { 1, 1.0f } })) == unnormalized, "a sum above 1: warned");
    check(defects(directory, triangle({ { 0, 1.2f }, { 1, -0.2f } })) == unnormalized,
          "a sum above 1 without the negative weight: warned");
    check(defects(directory, triangle({ { 0, std::numeric_limits<float>::infinity() } })) == unnormalized,
          "an infinite weight: warned");

    Skin one = triangle({ { 0, 1.0f } });
    one.points[1].weights[0].second = 0.5f;
    check(defects(directory, one) == Warnings { "mesh \"m\": 1 vertices have weights that do not add up to 1" },
          "one vertex of three: counted");
  }

  void checkSeams(const std::filesystem::path& directory)
  {
    const Warnings torn {
      "mesh \"m\": 2 places have vertices of different weights, which come apart there as the joints move"
    };

    check(defects(directory, seam({ { 0, 0.5f }, { 1, 0.5f } }, { { 1, 0.5f }, { 0, 0.5f } })).empty(),
          "a seam of the same weights in another order: no defect");
    check(defects(directory, seam({ { 0, 0.5f }, { 1, 0.5f } }, { { 0, 0.505f }, { 1, 0.495f } })).empty(),
          "a seam within rounding: no defect");
    check(defects(directory, seam({ { 0, 0.5f }, { 1, 0.5f } }, { { 0, 0.6f }, { 1, 0.4f } })) == torn,
          "a seam of other weights: warned, 0 and -0 being one place");
    check(defects(directory, seam({ { 0, 1.0f } }, { { 1, 1.0f } })) == torn, "a seam of other joints: warned");

    Skin apart = seam({ { 0, 1.0f } }, { { 1, 1.0f } });
    apart.points[4].position.z = 1.0f;
    apart.points[5].position.z = 1.0f;
    check(defects(directory, apart).empty(), "pieces that do not touch: no defect");
  }

  void checkBridges(const std::filesystem::path& directory)
  {
    const Warnings bridging {
      "mesh \"m\": 1 triangles have corners that share no joint, and stretch or come off as the joints move"
    };

    for (size_t corner = 0; corner < 3; ++corner)
    {
      Skin skin = triangle({ { 0, 1.0f } });
      skin.points[corner].weights = { { 1, 1.0f } };
      check(defects(directory, skin) == bridging, "corner " + std::to_string(corner) + " of another joint: warned");

      skin.points[corner].weights = { { 0, 0.1f }, { 1, 0.9f } };
      check(defects(directory, skin).empty(), "corner " + std::to_string(corner) + " that shares a joint: no defect");
    }

    // The unweighted corner follows joint 0
    Skin unweighted = triangle({ { 1, 1.0f } });
    unweighted.points[2].weights.clear();
    check(defects(directory, unweighted) == Warnings {
      "mesh \"m\": 1 vertices have no joint and follow the first one", bridging.front()
    }, "an unweighted corner: bridges to the first joint");
  }

  void checkBinds(const std::filesystem::path& directory)
  {
    Skin skin = triangle({ { 1, 0.5f }, { 2, 0.5f } });

    // Turned, mirrored, stretched and small, yet of a volume
    skin.binds[1] = { 0, 1e-3f, 0, 0, 1e-3f, 0, 0, 0, 0, 0, 5e-3f, 0, 3, 4, 5, 1 };
    check(defects(directory, skin).empty(), "a turned, mirrored and small bind: no defect");

    const Matrix flat { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    skin.binds[0] = flat;
    check(defects(directory, skin).empty(), "a flat bind of a joint that moves nothing: no defect");

    skin.binds[2] = flat;
    check(defects(directory, skin) == Warnings {
      "mesh \"m\": 1 joints have an inverse bind matrix that flattens what they move, the first \"j2\""
    }, "a flat bind: warned");

    // Axes of a length in one plane
    skin.binds[1] = { 1, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 1 };
    check(defects(directory, skin) == Warnings {
      "mesh \"m\": 2 joints have an inverse bind matrix that flattens what they move, the first \"j1\""
    }, "two flat binds: counted");
  }

} // namespace

namespace rigTest {

  void checkDefects(const std::filesystem::path& directory)
  {
    checkWeightCounts(directory);
    checkWeightSums(directory);
    checkSeams(directory);
    checkBridges(directory);
    checkBinds(directory);
  }

} // namespace rigTest
