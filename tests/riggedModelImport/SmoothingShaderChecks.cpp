// The checks of what the smoothing shaders do with a pose (SmoothingMath.glsl, compiled here as C++): a tube of two
// joints goes through their stages
#include "RigChecks.h"
#include "source/components/assets/objects/RigSkin.h"
#include "source/components/assets/objects/RigSmoothing.h"
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace smoothingShader {

  using namespace glm;
  using uint = glm::uint;

  // Stands for the shader's buffer
  std::span<const glm::mat4> s_jointMatrices;

  mat4 jointMatrix(const uint joint)
  {
    return s_jointMatrices[joint];
  }

#include "source/shaders/skinning/Skinning.glsl"
#include "source/shaders/skinning/SmoothingMath.glsl"

  std::span<const vke::SmoothedPart> s_parts;

  SmoothedPart smoothedPart(const uint index)
  {
    return std::bit_cast<SmoothedPart>(s_parts[index]);
  }

} // namespace smoothingShader

namespace {

  using namespace rigTest;

  constexpr uint32_t s_sides = 16;
  constexpr uint32_t s_rings = 40;
  constexpr float s_radius = 1.0f;
  constexpr float s_length = 12.0f;
  constexpr uint32_t s_passes = 8;

  struct Tube {
    std::vector<vke::Vertex> vertices;
    std::vector<vke::SkinVertex> skin;
    std::vector<uint32_t> indices;
  };

  // Along x, around the joints' place at 0, where the first joint's vertices end and the second's begin. Its last side
  // has copies of the first one's vertices.
  Tube makeTube()
  {
    Tube tube;

    for (uint32_t i = 0; i < (s_rings + 1) * (s_sides + 1); ++i)
    {
      const float along = s_length * (static_cast<float>(i / (s_sides + 1)) / static_cast<float>(s_rings) - 0.5f);
      const float angle = glm::two_pi<float>() * static_cast<float>(i % (s_sides + 1) % s_sides) / s_sides;
      const glm::vec3 normal(0.0f, std::cos(angle), std::sin(angle));
      const std::array influences { vke::SkinInfluence { .joint = along > 0.01f ? 1u : 0u, .weight = 1.0f } };

      tube.vertices.push_back({ .pos = glm::vec3(along, 0.0f, 0.0f) + s_radius * normal, .normal = normal,
                                .texCoord = {} });
      tube.skin.push_back(vke::packSkinVertex(influences));
    }

    for (uint32_t i = 0; i < s_rings * (s_sides + 1); ++i)
    {
      if (i % (s_sides + 1) < s_sides)
      {
        const uint32_t next = i + s_sides + 1;
        tube.indices.insert(tube.indices.end(), { i, i + 1, next, i + 1, next + 1, next });
      }
    }

    return tube;
  }

  vke::SmoothedSkin makeSkin(const Tube& tube)
  {
    return vke::makeSmoothedSkin(vke::makeSmoothingMesh(tube.vertices, tube.skin, tube.indices), tube.vertices,
                                 tube.skin, s_passes);
  }

  // What Skin.comp makes of the tube
  std::vector<vke::Vertex> smoothTube(const Tube& tube,
                                      const std::span<const glm::mat4> matrices,
                                      const glm::vec3 shape = glm::vec3(0.0f))
  {
    const vke::SmoothedSkin skin = makeSkin(tube);
    smoothingShader::s_jointMatrices = matrices;
    smoothingShader::s_parts = skin.parts;

    std::vector<vke::Vertex> smoothed;

    for (size_t i = 0; i < tube.vertices.size(); ++i)
    {
      vke::Vertex vertex = tube.vertices[i];
      vertex.pos += shape;
      vertex = vke::skinVertex(vertex, tube.skin[i], matrices);

      if (const uint32_t point = skin.vertices[i]; point != vke::s_notSmoothed)
      {
        const auto pose = smoothingShader::poseSmoothed(skin.points[point].firstPart, skin.points[point + 1].firstPart);
        vertex.pos = smoothingShader::smoothedPosition(pose, skin.points[point].offset, shape);
        vertex.normal = smoothingShader::skinNormal(pose.turn, tube.vertices[i].normal);
      }

      smoothed.push_back(vertex);
    }

    return smoothed;
  }

  std::vector<vke::Vertex> skinTube(const Tube& tube,
                                    const std::span<const glm::mat4> matrices)
  {
    std::vector<vke::Vertex> skinned;

    for (size_t i = 0; i < tube.vertices.size(); ++i)
    {
      skinned.push_back(vke::skinVertex(tube.vertices[i], tube.skin[i], matrices));
    }

    return skinned;
  }

  // Of all edges, how many times longer than at rest
  float worstStretch(const Tube& tube,
                     const std::vector<vke::Vertex>& posed)
  {
    float worst = 0.0f;

    for (size_t i = 0; i < tube.indices.size(); ++i)
    {
      const uint32_t a = tube.indices[i];
      const uint32_t b = tube.indices[i - i % 3 + (i + 1) % 3];
      worst = std::max(worst, glm::length(posed[a].pos - posed[b].pos) /
                              glm::length(tube.vertices[a].pos - tube.vertices[b].pos));
    }

    return worst;
  }

  // Triangles that face away from where their joints turn them
  size_t countFolds(const Tube& tube,
                    const std::vector<vke::Vertex>& posed,
                    const float angle)
  {
    const auto faceOf = [&](const std::vector<vke::Vertex>& vertices, const size_t i) {
      const glm::vec3 first = vertices[tube.indices[i]].pos;

      return glm::cross(vertices[tube.indices[i + 1]].pos - first, vertices[tube.indices[i + 2]].pos - first);
    };

    size_t folds = 0;

    for (size_t i = 0; i < tube.indices.size(); i += 3)
    {
      // Halfway, as the joint is
      const glm::vec3 rest = faceOf(tube.vertices, i);
      folds += glm::dot(glm::angleAxis(0.5f * angle, glm::vec3(0.0f, 0.0f, 1.0f)) * rest, faceOf(posed, i)) < 0.0f;
    }

    return folds;
  }

  // A pose that does not bend the tube only moves it, whatever the passes do
  void checkRigid(const Tube& tube,
                  const glm::mat4& matrix,
                  const std::string& name)
  {
    const std::array matrices { matrix, matrix };
    const std::vector<vke::Vertex> smoothed = smoothTube(tube, matrices);
    const std::vector<vke::Vertex> skinned = skinTube(tube, matrices);
    float position = 0.0f;
    float normal = 0.0f;

    for (size_t i = 0; i < smoothed.size(); ++i)
    {
      position = std::max(position, glm::length(smoothed[i].pos - skinned[i].pos));
      normal = std::max(normal, glm::length(smoothed[i].normal - skinned[i].normal));
    }

    // Shape keys move a vertex as far as its joints take it
    constexpr glm::vec3 shape(0.1f, 0.3f, -0.2f);
    const std::vector<vke::Vertex> shaped = smoothTube(tube, matrices, shape);
    const glm::vec3 moved = glm::mat3(matrix) * shape;
    float shapes = 0.0f;

    for (size_t i = 0; i < shaped.size(); ++i)
    {
      shapes = std::max(shapes, glm::length(shaped[i].pos - smoothed[i].pos - moved));
    }

    check(shapes < 1e-4f, "smoothing shader: shape keys are not smoothed, " + name);
    check(position < 1e-4f, "smoothing shader: positions stay, " + name);
    check(normal < 2e-3f, "smoothing shader: normals stay, " + name);
  }

  void checkBend(const Tube& tube)
  {
    const std::array matrices { glm::mat4(1.0f),
                                glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f)) };
    const std::vector<vke::Vertex> smoothed = smoothTube(tube, matrices);

    check(worstStretch(tube, skinTube(tube, matrices)) > 1.5f * worstStretch(tube, smoothed),
          "smoothing shader: an abrupt joint stretches the mesh less");

    bool closed = true;
    bool unit = true;

    for (size_t i = 0; i < smoothed.size(); ++i)
    {
      const size_t side = i % (s_sides + 1);
      closed = closed && (side != s_sides || smoothed[i].pos == smoothed[i - s_sides].pos);
      unit = unit && std::abs(glm::length(smoothed[i].normal) - 1.0f) < 1e-4f;
    }

    check(closed, "smoothing shader: the seam stays closed");
    check(unit, "smoothing shader: normals are of unit length");

    // Far from the joint, where no pass gets to
    const size_t end = smoothed.size() - 1;
    check(isNear(smoothed[end].normal, glm::vec3(matrices[1] * glm::vec4(tube.vertices[end].normal, 0.0f))),
          "smoothing shader: an end follows its joint");
  }

  // An abrupt joint bent by 50 degrees has its skin fold over itself
  void checkFolds(const Tube& tube)
  {
    constexpr float angle = glm::radians(50.0f);
    const std::array matrices { glm::mat4(1.0f), glm::rotate(glm::mat4(1.0f), angle, glm::vec3(0.0f, 0.0f, 1.0f)) };

    check(countFolds(tube, skinTube(tube, matrices), angle) > 0 &&
          countFolds(tube, smoothTube(tube, matrices), angle) == 0, "smoothing shader: a bend does not fold");
  }

  void checkTurn()
  {
    const glm::mat3 first = glm::mat3_cast(glm::angleAxis(0.3f, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f))));
    const glm::mat3 second = first * glm::mat3_cast(glm::angleAxis(2.0f, glm::vec3(0.0f, 0.0f, 1.0f)));
    const glm::mat3 between = first * glm::mat3_cast(glm::angleAxis(1.0f, glm::vec3(0.0f, 0.0f, 1.0f)));
    const auto isTurn = [](const glm::mat3& a, const glm::mat3& b) {
      return isNear(a[0], b[0]) && isNear(a[1], b[1]) && isNear(a[2], b[2]);
    };

    check(isTurn(smoothingShader::smoothingTurn((first + second) * 1.5f, 3.0f), between),
          "smoothing turn: halfway between two turns, whatever their scale");
    check(isTurn(smoothingShader::smoothingTurn(-2.0f * first, 2.0f), -first), "smoothing turn: keeps a mirroring");
    // A joint blended about evenly with a mirrored one
    check(isTurn(smoothingShader::smoothingTurn(first * glm::mat3(glm::scale(glm::mat4(1.0f), { 0.002f, 1.0f, 1.0f })),
                                                1.0f), first), "smoothing turn: of a nearly flat matrix");
    check(isTurn(smoothingShader::smoothingTurn(glm::mat3(0.0f), 0.0f), glm::mat3(0.0f)),
          "smoothing turn: nothing for a joint of scale 0");

  }

  // Normals come from the joints alone, and have to be about those of the surface they make
  void checkNormals(const Tube& tube)
  {
    const std::array matrices { glm::mat4(1.0f),
                                glm::rotate(glm::mat4(1.0f), glm::radians(50.0f), glm::vec3(0.0f, 0.0f, 1.0f)) };
    const std::vector<vke::Vertex> smoothed = smoothTube(tube, matrices);
    std::vector<glm::vec3> surface(smoothed.size(), glm::vec3(0.0f));

    for (size_t i = 0; i < tube.indices.size(); ++i)
    {
      const size_t triangle = i - i % 3;
      const glm::vec3 first = smoothed[tube.indices[triangle]].pos;
      const glm::vec3 face = glm::cross(smoothed[tube.indices[triangle + 1]].pos - first,
                                        smoothed[tube.indices[triangle + 2]].pos - first);
      // Both sides of the seam have the normals of both
      const uint32_t vertex = tube.indices[i];
      surface[vertex] += face;

      if (vertex % (s_sides + 1) == 0) surface[vertex + s_sides] += face;
      if (vertex % (s_sides + 1) == s_sides) surface[vertex - s_sides] += face;
    }

    float worst = 1.0f;

    for (size_t i = 0; i < smoothed.size(); ++i)
    {
      worst = std::min(worst, glm::dot(smoothed[i].normal, glm::normalize(surface[i])));
    }

    check(worst > std::cos(glm::radians(20.0f)),
          "smoothing shader: normals are about those of the surface");
  }

  // Joint space is turned, moved and in other units than the mesh
  std::vector<vke::SkinJoint> bindTube(const Tube& tube)
  {
    const glm::mat4 bind = glm::scale(glm::rotate(glm::translate(glm::mat4(1.0f), { 3.0f, -5.0f, 2.0f }), 0.7f,
                                                  glm::vec3(0.0f, 1.0f, 0.0f)), glm::vec3(0.01f));
    std::vector<vke::SkinJoint> joints { { .bone = 0, .inverseBind = bind, .bounds = {} },
                                         { .bone = 1, .inverseBind = bind, .bounds = {} } };

    for (size_t i = 0; i < tube.vertices.size(); ++i)
    {
      joints[tube.skin[i].joints[0]].bounds.expand(glm::vec3(bind * glm::vec4(tube.vertices[i].pos, 1.0f)));
    }

    return joints;
  }

  // Every smoothed vertex is in the box that culling goes by
  void checkMargin(const Tube& tube)
  {
    const vke::SmoothedSkin skin = makeSkin(tube);
    float largest = 0.0f;

    for (const vke::SmoothedPoint& point : skin.points)
    {
      largest = std::max(largest, glm::length(point.offset));
    }

    std::vector<vke::SkinJoint> joints = bindTube(tube);
    const glm::vec3 before = joints[0].bounds.max - joints[0].bounds.min;
    vke::growJointBounds(skin.parts, joints);
    check(glm::length(joints[0].bounds.max - joints[0].bounds.min) < 1.5f * glm::length(before),
          "smoothing margin: boxes grow by little");

    const std::array<vke::BoneTransform, 2> pose {
      vke::BoneTransform { .scale = 2.0f },
      vke::BoneTransform { .rotation = glm::angleAxis(2.0f, glm::vec3(0.0f, 0.0f, 1.0f)), .scale = 2.0f }
    };
    std::array<glm::mat4, 2> matrices {};
    vke::resolveSkinMatrices(joints, pose, matrices);

    const vke::AABB bounds = vke::skinnedBounds(joints, pose, {}, {});
    const float margin = vke::measureSmoothingMargin(joints, pose, largest, {}, {});
    bool inside = true;

    for (const vke::Vertex& vertex : smoothTube(tube, matrices))
    {
      inside = inside && glm::all(glm::greaterThanEqual(vertex.pos, bounds.min - margin - 1e-5f)) &&
               glm::all(glm::lessThanEqual(vertex.pos, bounds.max + margin + 1e-5f));
    }

    check(inside, "smoothing margin: every vertex is in the box");
    check(std::abs(margin - 0.02f * largest) < 1e-5f, "smoothing margin: the largest offset in the pose's scale");

    const std::array lengths { 3.0f, 1.0f };
    const std::array weights { -0.5f, 2.0f };
    check(std::abs(vke::measureSmoothingMargin(joints, pose, 1.0f, lengths, weights) - 0.09f) < 1e-5f,
          "smoothing margin: shape keys add to it");
  }

} // namespace

namespace rigTest {

  void checkSmoothingShader()
  {
    const Tube tube = makeTube();
    const glm::mat4 one(1.0f);
    const glm::mat4 turned = glm::rotate(glm::translate(one, { 1.0f, 2.0f, 3.0f }), 2.5f,
                                         glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f)));

    checkTurn();
    checkRigid(tube, one, "at rest");
    checkRigid(tube, turned, "turned");
    checkRigid(tube, glm::scale(turned, glm::vec3(0.5f)), "scaled");
    checkRigid(tube, glm::scale(turned, glm::vec3(-1.0f)), "mirrored");
    checkBend(tube);
    checkFolds(tube);
    checkNormals(tube);
    checkMargin(tube);
  }

} // namespace rigTest
