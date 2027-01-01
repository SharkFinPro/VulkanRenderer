// The checks of the pose math and of a rig's parts as models' files, over rigs made in memory
#include "RigChecks.h"
#include "source/components/assets/objects/RigPose.h"
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

  using namespace rigTest;

  const float s_nan = std::numeric_limits<float>::quiet_NaN();
  const float s_infinity = std::numeric_limits<float>::infinity();

  glm::quat turn(const float degrees,
                 const glm::vec3 axis)
  {
    return glm::angleAxis(glm::radians(degrees), axis);
  }

  std::shared_ptr<const vke::ModelGeometry> triangle()
  {
    const auto vertex = [](const float x, const float y) {
      return vke::Vertex { .pos = { x, y, 0.5f }, .normal = { 0.0f, 0.0f, 1.0f } };
    };

    vke::ModelGeometry geometry;
    geometry.vertices = { vertex(1.0f, 1.0f), vertex(2.0f, 1.0f), vertex(1.0f, 3.0f) };
    geometry.indices = { 0, 1, 2 };

    return std::make_shared<const vke::ModelGeometry>(std::move(geometry));
  }

  vke::RigPart trianglePart(const uint32_t bone)
  {
    vke::RigPart part;
    part.bone = bone;
    part.geometry = triangle();
    part.doubleSided = true;
    part.alphaCutoff = 0.25f;
    part.bounds = { .min = { 1.0f, 1.0f, 0.5f }, .max = { 2.0f, 3.0f, 0.5f } };
    part.uvDensitySquared = 4.0f;

    return part;
  }

  // Three bones, the second mirrored and with a rotation that is not unit, and a part for each of the first two
  vke::RiggedModelFile makeRig()
  {
    vke::RiggedModelFile file;
    file.path = "rig.gltf";
    file.orientation = turn(30.0f, { 0.0f, 1.0f, 0.0f });

    const glm::quat aboutX = turn(90.0f, { 1.0f, 0.0f, 0.0f });

    file.bones.push_back({ .name = "root",
                           .parent = -1,
                           .rest = { .rotation = turn(90.0f, { 0.0f, 0.0f, 1.0f }),
                                     .translation = { 1.0f, 2.0f, 3.0f },
                                     .scale = 2.0f } });
    file.bones.push_back({ .name = "child",
                           .parent = 0,
                           .rest = { .rotation = glm::quat(aboutX.w * 3.0f, aboutX.x * 3.0f, aboutX.y * 3.0f,
                                                           aboutX.z * 3.0f),
                                     .translation = { 1.0f, 0.0f, 0.0f },
                                     .scale = -0.5f } });
    file.bones.push_back({ .name = "tip",
                           .parent = 1,
                           .rest = { .translation = { 0.0f, 2.0f, 0.0f }, .scale = 3.0f } });
    file.parts = { trianglePart(0), trianglePart(1) };

    return file;
  }

  bool isSame(const vke::BoneTransform& transform,
              const glm::quat rotation,
              const glm::vec3 translation,
              const float scale)
  {
    return std::abs(glm::dot(transform.rotation, rotation)) > 1.0f - 1e-5f &&
           isNear(transform.translation, translation) && std::abs(transform.scale - scale) < 1e-5f;
  }

  void checkResolved(const std::vector<vke::BoneTransform>& pose,
                     const std::string& name)
  {
    const glm::quat aboutZ = turn(90.0f, { 0.0f, 0.0f, 1.0f });
    const glm::quat both = aboutZ * turn(90.0f, { 1.0f, 0.0f, 0.0f });

    check(pose.size() == 3, name + ": a transform a bone");

    if (pose.size() != 3)
    {
      return;
    }

    check(isSame(pose[0], aboutZ, { 1.0f, 2.0f, 3.0f }, 2.0f), name + ": the root is its local");
    check(isSame(pose[1], both, { 1.0f, 4.0f, 3.0f }, -1.0f), name + ": the child under its parent");
    check(isSame(pose[2], both, { 1.0f, 4.0f, 1.0f }, -3.0f), name + ": the grandchild under a mirrored parent");
    check(std::abs(glm::length(pose[1].rotation) - 1.0f) < 1e-5f, name + ": the rotation is made unit");
  }

  void checkResolve()
  {
    const vke::RiggedModelFile file = makeRig();
    std::vector<vke::BoneTransform> local;

    for (const vke::RigBone& bone : file.bones)
    {
      local.push_back(bone.rest);
    }

    std::vector<vke::BoneTransform> model(local.size());
    vke::resolveModelPose(file.bones, local, model);
    checkResolved(model, "resolve");

    vke::resolveModelPose(file.bones, local, local);
    checkResolved(local, "resolve in place");
    checkResolved(vke::resolveRestPose(file.bones), "rest pose");

    const glm::mat4 matrix = vke::toMatrix(file.bones[0].rest);
    check(isNear(glm::vec3(matrix * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)), { 1.0f, 4.0f, 3.0f }),
          "toMatrix: scaled, then turned, then moved");

    vke::BoneTransform blended = file.bones[1].rest;
    const glm::mat4 unit = vke::toMatrix(blended);
    blended.rotation = glm::normalize(blended.rotation);
    check(isNear(glm::vec3(unit[1]), glm::vec3(vke::toMatrix(blended)[1])), "toMatrix: the rotation is made unit");
  }

  void checkResolveRefusals()
  {
    vke::RiggedModelFile file = makeRig();
    const std::vector<vke::BoneTransform> three(3);
    std::vector<vke::BoneTransform> two(2);
    std::vector<vke::BoneTransform> out(3);

    const auto refused = [&](std::span<const vke::BoneTransform> local, std::span<vke::BoneTransform> model) {
      return throwsError<std::invalid_argument>([&] { vke::resolveModelPose(file.bones, local, model); },
                                                "resolveModelPose");
    };

    check(refused(two, out), "resolve: too few local transforms");
    check(refused(three, two), "resolve: too few model transforms");

    file.bones[2].parent = -1;
    check(!refused(three, out), "resolve: a second root is taken");

    for (const int32_t parent : { 2, -2 })
    {
      file.bones[2].parent = parent;
      check(refused(three, out), "resolve: a parent that is not below its bone");
      check(throwsError<std::invalid_argument>([&] { static_cast<void>(vke::resolveRestPose(file.bones)); }, "parent"),
            "rest pose: a parent that is not below its bone");
    }
  }

  void checkPoseRefusals()
  {
    const auto refused = [](const std::vector<vke::BoneTransform>& pose) {
      return throwsError<std::invalid_argument>([&] { vke::requirePose(pose, 2, "theCall"); }, "theCall: ");
    };

    std::vector<vke::BoneTransform> pose(2);
    check(!refused(pose), "pose: a good one is taken");
    check(refused(std::vector<vke::BoneTransform>(1)), "pose: too few");
    check(refused(std::vector<vke::BoneTransform>(3)), "pose: too many");

    pose[1].translation.y = s_nan;
    check(refused(pose), "pose: a translation that is not finite");
    pose[1] = {};
    pose[1].rotation.z = s_infinity;
    check(refused(pose), "pose: a rotation that is not finite");
    pose[1] = {};
    pose[1].scale = s_infinity;
    check(refused(pose), "pose: a scale that is not finite");
  }

  using Change = std::function<void(vke::RiggedModelFile&)>;

  void addBones(vke::RiggedModelFile& file,
                const size_t total)
  {
    file.bones.resize(total, { .name = "more", .parent = 0, .rest = {} });
  }

  bool isRefused(const Change& change)
  {
    vke::RiggedModelFile file = makeRig();
    change(file);

    return throwsError<std::invalid_argument>([&] { vke::requireRig(file, "theCall"); }, "theCall: ");
  }

  void setGeometry(vke::RiggedModelFile& file,
                   const std::vector<uint32_t>& indices)
  {
    vke::ModelGeometry geometry = *triangle();
    geometry.indices = indices;
    file.parts[1].geometry = std::make_shared<const vke::ModelGeometry>(std::move(geometry));
  }

  void checkRigRefusals()
  {
    check(!isRefused([](vke::RiggedModelFile&) {}), "rig: a good one is taken");
    check(!isRefused([](vke::RiggedModelFile& f) { addBones(f, vke::maxRigBones); }), "rig: maxRigBones are taken");

    const std::vector<std::pair<std::string, Change>> changes {
      { "no bones", [](vke::RiggedModelFile& f) { f.bones.clear(); } },
      { "too many bones", [](vke::RiggedModelFile& f) { addBones(f, vke::maxRigBones + 1); } },
      { "a bad parent", [](vke::RiggedModelFile& f) { f.bones[1].parent = 1; } },
      { "a rest that is not finite", [](vke::RiggedModelFile& f) { f.bones[2].rest.scale = s_nan; } },
      { "no parts", [](vke::RiggedModelFile& f) { f.parts.clear(); } },
      { "a part's bone out of range", [](vke::RiggedModelFile& f) { f.parts[1].bone = 3; } },
      { "two parts of one bone", [](vke::RiggedModelFile& f) { f.parts[1].bone = 0; } },
      { "no geometry", [](vke::RiggedModelFile& f) { f.parts[1].geometry = nullptr; } },
      { "no indices", [](vke::RiggedModelFile& f) { setGeometry(f, {}); } },
      { "an index out of range", [](vke::RiggedModelFile& f) { setGeometry(f, { 0, 1, 3 }); } }
    };

    for (const auto& [name, change] : changes)
    {
      check(isRefused(change), "rig: " + name);
    }
  }

  // Whether every triangle faces along its first vertex's normal
  bool facesItsNormals(const vke::ModelGeometry& geometry)
  {
    const auto& vertices = geometry.vertices;

    for (size_t i = 0; i < geometry.indices.size(); i += 3)
    {
      const vke::Vertex& a = vertices[geometry.indices[i]];
      const glm::vec3 b = vertices[geometry.indices[i + 1]].pos;
      const glm::vec3 c = vertices[geometry.indices[i + 2]].pos;

      if (glm::dot(glm::cross(b - a.pos, c - a.pos), a.normal) <= 0.0f)
      {
        return false;
      }
    }

    return true;
  }

  // The part drawn with partMatrix is the file's geometry drawn with the bone's matrix
  void checkPlaced(const vke::ModelFile& part,
                   const vke::ModelGeometry& original,
                   const vke::BoneTransform& bone,
                   const bool reflected,
                   const std::string& name)
  {
    const glm::mat4 matrix = vke::partMatrix(bone, reflected);
    const glm::mat4 plain = vke::toMatrix(bone);

    for (size_t i = 0; i < original.vertices.size(); ++i)
    {
      const glm::vec3 placed(matrix * glm::vec4(part.geometry->vertices[i].pos, 1.0f));
      const glm::vec3 expected(plain * glm::vec4(original.vertices[i].pos, 1.0f));
      check(isNear(placed, expected), name + ": a vertex is where the bone has it");

      const glm::vec3 normal = glm::mat3(matrix) * part.geometry->vertices[i].normal;
      check(isNear(normal, glm::mat3(plain) * original.vertices[i].normal), name + ": and so is its normal");
    }

    check(facesItsNormals(*part.geometry), name + ": triangles face along their normals");
    check((glm::determinant(glm::mat3(plain)) < 0.0f) == reflected, name + ": reflected where the bone mirrors");
    check(glm::determinant(glm::mat3(matrix)) > 0.0f, name + ": what places the part does not mirror");
  }

  void checkDescribed(const vke::ModelFile& part,
                      const vke::RiggedModelFile& file,
                      const uint32_t bone,
                      const std::string& name)
  {
    check(part.path == file.path && part.orientation == file.orientation, name + ": the file's");
    check(part.doubleSided && part.alphaCutoff == 0.25f && part.uvDensitySquared == 4.0f, name + ": the material");
    check(part.rigBone == bone, name + ": the bone");
  }

  void checkPartFiles()
  {
    const vke::RiggedModelFile file = makeRig();
    const std::vector<vke::BoneTransform> rest = vke::resolveRestPose(file.bones);
    const vke::ModelFile plain = vke::rigPartFile(file, 0, rest);
    const vke::ModelFile mirrored = vke::rigPartFile(file, 1, rest);

    checkDescribed(plain, file, 0, "plain part");
    checkDescribed(mirrored, file, 1, "mirrored part");
    check(plain.geometry == file.parts[0].geometry, "plain part: the geometry is shared");
    check(plain.bounds.min == file.parts[0].bounds.min && plain.bounds.max == file.parts[0].bounds.max,
          "plain part: bounds");
    check(mirrored.geometry != file.parts[1].geometry, "mirrored part: the geometry is a copy");
    check(mirrored.bounds.min == glm::vec3(-2.0f, -3.0f, -0.5f) &&
          mirrored.bounds.max == glm::vec3(-1.0f, -1.0f, -0.5f), "mirrored part: bounds");

    checkPlaced(plain, *file.parts[0].geometry, rest[0], false, "plain part");
    checkPlaced(mirrored, *file.parts[1].geometry, rest[1], true, "mirrored part");
  }

} // namespace

namespace rigTest {

  void checkPoses()
  {
    checkResolve();
    checkResolveRefusals();
    checkPoseRefusals();
    checkRigRefusals();
    checkPartFiles();
  }

} // namespace rigTest
