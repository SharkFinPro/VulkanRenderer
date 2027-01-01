// The checks of the skinning shader's math (Skinning.glsl, compiled here as C++) against skinVertex, which the other
// checks hold to blends worked out one by one
#include "RigChecks.h"
#include "source/components/assets/objects/RigSkin.h"
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <string>

namespace shader {

  using namespace glm;
  using uint = glm::uint;

  // Stands for the shader's buffer
  std::span<const glm::mat4> s_jointMatrices;

  mat4 jointMatrix(const uint joint)
  {
    return s_jointMatrices[joint];
  }

#include "source/shaders/skinning/Skinning.glsl"

} // namespace shader

namespace {

  using namespace rigTest;

  // As the shader reads a SkinVertex: two joints, or two weights, a word
  using SkinWords = std::array<uint32_t, 4>;

  // What main of Skin.comp does with a vertex
  vke::Vertex skinAsShader(const vke::Vertex& vertex,
                           const vke::SkinVertex& skin,
                           const std::span<const glm::mat4> matrices)
  {
    shader::s_jointMatrices = matrices;

    const auto words = std::bit_cast<SkinWords>(skin);
    const glm::mat4 blended = shader::blendSkin({ words[0], words[1] }, { words[2], words[3] });

    vke::Vertex posed = vertex;
    posed.pos = shader::skinPosition(blended, vertex.pos);
    posed.normal = shader::skinNormal(glm::mat3(blended), vertex.normal);

    return posed;
  }

  void checkAgainstSkinVertex(const vke::SkinVertex& skin,
                              const std::span<const glm::mat4> matrices,
                              const std::string& name)
  {
    const vke::Vertex vertex { .pos = { 0.5f, -1.0f, 2.0f },
                               .normal = glm::normalize(glm::vec3(1.0f, 2.0f, -0.5f)),
                               .texCoord = { 0.25f, 0.75f } };
    const vke::Vertex expected = vke::skinVertex(vertex, skin, matrices);
    const vke::Vertex posed = skinAsShader(vertex, skin, matrices);

    check(isNear(posed.pos, expected.pos), "skinning shader: the position, " + name);
    check(isNear(posed.normal, expected.normal), "skinning shader: the normal, " + name);
  }

} // namespace

namespace rigTest {

  void checkSkinShader()
  {
    const glm::mat4 one(1.0f);
    const std::array matrices {
      glm::rotate(glm::translate(one, { 1.0f, 2.0f, 3.0f }), 0.7f, glm::vec3(0.0f, 1.0f, 0.0f)),
      glm::scale(one, { 2.0f, 1.0f, 0.5f }),
      glm::scale(one, { -1.0f, 1.0f, 3.0f }),
      glm::translate(one, { -4.0f, 0.0f, 1.0f }),
      glm::scale(one, { 1.0f, 0.0f, 1.0f }),
      glm::mat4(0.0f)
    };

    // Each joint and weight another number, so that none can stand for another
    checkAgainstSkinVertex({ .joints = { 3, 0, 1, 2 }, .weights = { 30000, 20000, 10000, 5535 } }, matrices,
                           "four joints");
    checkAgainstSkinVertex({ .joints = { 3, 0, 1, 2 }, .weights = { 30000, 20000, 15535, 0 } }, matrices,
                           "three joints");
    checkAgainstSkinVertex({ .joints = { 1, 0, 0, 0 }, .weights = { 65535, 0, 0, 0 } }, matrices, "one joint");
    checkAgainstSkinVertex({ .joints = { 2, 0, 0, 0 }, .weights = { 65535, 0, 0, 0 } }, matrices, "a mirroring joint");
    checkAgainstSkinVertex({ .joints = { 4, 0, 0, 0 }, .weights = { 65535, 0, 0, 0 } }, matrices, "a flattening joint");
    checkAgainstSkinVertex({ .joints = { 5, 0, 0, 0 }, .weights = { 65535, 0, 0, 0 } }, matrices, "a joint of scale 0");
  }

} // namespace rigTest
