// The checks of the skinning shader's math (Skinning.glsl and SkinShapes.glsl, compiled here as C++) against skinVertex
// and shapeVertex, which the other checks hold to blends worked out one by one, and of how the motion gets from it to
// the passes that read it
#include "RigChecks.h"
#include "source/components/assets/objects/RigShapes.h"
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
#include <cstddef>
#include <cstdint>
#include <cstring>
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

#include "source/shaders/skinning/SkinShapes.glsl"

  // Stand for the shader's buffers
  std::span<const uint32_t> s_firstShapeDeltas;
  std::span<const vke::ShapeDelta> s_shapeDeltas;
  std::span<const float> s_shapeWeights;

  uint firstShapeDelta(const uint vertex)
  {
    return s_firstShapeDeltas[vertex];
  }

  ShapeDelta shapeDelta(const uint index)
  {
    return std::bit_cast<ShapeDelta>(s_shapeDeltas[index]);
  }

  float shapeWeight(const uint shape)
  {
    return s_shapeWeights[shape];
  }

#include "source/shaders/skinning/Skinning.glsl"
#include "source/shaders/skinning/SkinMotionMath.glsl"

} // namespace shader

namespace {

  using namespace rigTest;

  // As the shader reads a SkinVertex: two joints, or two weights, a word
  using SkinWords = std::array<uint32_t, 4>;

  // What main of Skin.comp does with a vertex, but for its motion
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

  void checkShapeShader()
  {
    vke::SkinShapes shapes;
    shapes.firstDeltas = { 0, 2, 2, 3 };
    shapes.deltas = {
      { .position = { 1.0f, 2.0f, 3.0f }, .shape = 1, .normal = { 0.5f, 0.0f, -0.25f } },
      { .position = { -4.0f, 0.5f, 0.0f }, .shape = 0, .normal = { 0.0f, 1.0f, 0.0f } },
      { .position = { 7.0f, 8.0f, 9.0f }, .shape = 2, .normal = { 0.0f, 0.0f, 2.0f } }
    };
    const std::array weights { 0.5f, -2.0f, 3.0f };
    const vke::Vertex vertex { .pos = { 1.0f, 1.0f, 1.0f }, .normal = { 0.0f, 0.0f, 1.0f }, .texCoord = {} };

    shader::s_firstShapeDeltas = shapes.firstDeltas;
    shader::s_shapeDeltas = shapes.deltas;
    shader::s_shapeWeights = weights;

    for (uint32_t i = 0; i < 3; ++i)
    {
      const vke::Vertex expected = vke::shapeVertex(vertex, i, shapes, weights);
      const shader::ShapeSum sum = shader::sumShapes(i);

      check(isNear(vertex.pos + sum.position, expected.pos) && isNear(vertex.normal + sum.normal, expected.normal),
            "skinning shader: the shapes of vertex " + std::to_string(i));
    }
  }

  // What main of Skin.comp does with a vertex's motion
  void writeMotion(vke::Vertex& posed,
                   const glm::vec3 last,
                   const bool moved)
  {
    const glm::vec3 motion = shader::skinMotion(posed.pos, last, moved);

    posed.padding1 = motion.x;
    posed.padding2 = motion.y;
    posed.padding3 = { motion.z, 0.0f };
  }

  // What a vertex shader gets at locations 3 to 5, which SkinMotion.glsl reads as x, y and z
  glm::vec3 readMotion(const vke::Vertex& vertex)
  {
    std::array<std::byte, sizeof(vke::Vertex)> bytes {};
    std::memcpy(bytes.data(), &vertex, sizeof(vertex));

    glm::vec3 motion(0.0f);

    for (const vk::VertexInputAttributeDescription& attribute : vke::Vertex::getMotionAttributes())
    {
      const auto component = static_cast<glm::vec3::length_type>(attribute.location - 3);
      std::memcpy(&motion[component], bytes.data() + attribute.offset, sizeof(float));
    }

    return motion;
  }

  void checkMotion()
  {
    const glm::vec3 last(1.0f, 2.0f, 3.0f);
    vke::Vertex posed { .pos = { 1.5f, -2.0f, 10.0f }, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { 0.25f, 0.75f } };

    writeMotion(posed, last, true);
    check(isNear(readMotion(posed), glm::vec3(0.5f, -4.0f, 7.0f)), "skin motion: from the last position to this one");
    check(isNear(shader::beforeSkinMotion(posed.pos, readMotion(posed), true), last), "skin motion: back to the last");
    check(isNear(shader::beforeSkinMotion(posed.pos, readMotion(posed), false), posed.pos),
          "skin motion: another model's bytes are not read as motion");
    check(isNear(posed.normal, { 0.0f, 1.0f, 0.0f }) && posed.texCoord == glm::vec2(0.25f, 0.75f),
          "skin motion: the rest of the vertex stays");

    writeMotion(posed, last, false);
    check(isNear(shader::beforeSkinMotion(posed.pos, readMotion(posed), true), posed.pos),
          "skin motion: none for a mesh that did not move");
  }

} // namespace

namespace rigTest {

  void checkSkinShader()
  {
    checkMotion();
    checkShapeShader();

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
