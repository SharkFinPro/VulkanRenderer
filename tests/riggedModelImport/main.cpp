// Headless checks of reading a model file as a skeleton with rigid parts: bones and their rest transforms, parts in
// bone space, skinned meshes cut by joint, clips, and what is warned of or refused. The arm files are in
// tests/assets/models and checked here; FixtureChecks.cpp, ClipChecks.cpp and DefectChecks.cpp, which has the skins that
// are bound badly, write the others to a temp directory. PoseChecks.cpp checks the pose math and the parts as models'
// files, BlendChecks.cpp the blending of poses, RestChecks.cpp turning bones from their rest, SkinChecks.cpp the
// skinning math and SkinFileChecks.cpp skinned meshes kept whole. No engine, no GPU: ctest runs this.
#include "RigChecks.h"
#include "source/components/assets/objects/ModelImport.h"
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <system_error>
#include <vector>

namespace {

  using namespace rigTest;

  // A quaternion and its negation turn alike
  bool isSameTurn(const glm::quat a,
                  const glm::quat b)
  {
    return std::abs(glm::dot(a, b)) > 1.0f - 1e-5f;
  }

  bool hasPositions(const vke::RigPart& part,
                    const std::vector<glm::vec3>& positions)
  {
    const auto& vertices = part.geometry->vertices;

    return vertices.size() == positions.size() &&
           std::equal(vertices.begin(), vertices.end(), positions.begin(), [](const vke::Vertex& v, const glm::vec3 p) {
             return isNear(v.pos, p);
           });
  }

  const std::vector<glm::vec3> s_upperQuad {
    { 0.0f, -0.1f, 0.0f }, { 1.0f, -0.1f, 0.0f }, { 1.0f, 0.1f, 0.0f }, { 0.0f, 0.1f, 0.0f }
  };
  const std::vector<glm::vec3> s_foreQuad {
    { 0.0f, -0.2f, 0.0f }, { 1.5f, -0.2f, 0.0f }, { 1.5f, 0.2f, 0.0f }, { 0.0f, 0.2f, 0.0f }
  };

  void checkRest(const vke::BoneTransform& rest,
                 const glm::vec3 translation,
                 const glm::quat rotation,
                 const float scale,
                 const std::string& name)
  {
    check(isNear(rest.translation, translation), name + ": rest translation");
    check(isSameTurn(rest.rotation, rotation), name + ": rest rotation");
    check(std::abs(rest.scale - scale) < 1e-5f, name + ": rest scale");
  }

  // upperArm is the bone at first, forearm the next
  void checkArmRests(const vke::RiggedModelFile& file,
                     const size_t first,
                     const std::string& name)
  {
    const glm::quat aboutZ = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    const glm::quat aboutX = glm::angleAxis(glm::radians(45.0f), glm::vec3(1.0f, 0.0f, 0.0f));

    checkRest(file.bones[first].rest, { 1.0f, 2.0f, 3.0f }, aboutZ, 2.0f, name + " upperArm");
    checkRest(file.bones[first + 1].rest, { 2.0f, 0.0f, 0.0f }, aboutX, 0.5f, name + " forearm");
  }

  void checkArmParts(const vke::RiggedModelFile& file,
                     const uint32_t first,
                     const std::string& name)
  {
    check(file.parts.size() == 2, name + ": two parts");

    if (file.parts.size() != 2)
    {
      return;
    }

    check(file.parts[0].bone == first && file.parts[1].bone == first + 1, name + ": the parts' bones");
    check(hasPositions(file.parts[0], s_upperQuad), name + ": upper arm vertices in bone space");
    check(hasPositions(file.parts[1], s_foreQuad), name + ": forearm vertices in bone space");

    for (const vke::RigPart& part : file.parts)
    {
      check(part.geometry->indices.size() == 6, name + ": two triangles a part");
      check(std::ranges::all_of(part.geometry->vertices, [](const vke::Vertex& v) {
        return isNear(v.normal, { 0.0f, 0.0f, 1.0f });
      }), name + ": normals in bone space");
      check(!part.doubleSided && part.alphaCutoff == 0.0f, name + ": plain material");
    }

    check(isNear(file.parts[1].bounds.min, s_foreQuad[0]) && isNear(file.parts[1].bounds.max, s_foreQuad[2]),
          name + ": the part's bounds");
  }

  void checkArm()
  {
    const std::string path = assetPath("rig_arm.gltf");
    const auto file = readRig(path);

    check(hasBones(file, { "upperArm", "forearm" }, { -1, 0 }), "arm: bones");

    if (file.bones.size() != 2)
    {
      return;
    }

    checkArmRests(file, 0, "arm");
    checkArmParts(file, 0, "arm");
    check(file.warnings.empty(), "arm: no warnings");
    check(file.clips.empty(), "arm: no clips");
    check(file.path == vke::absoluteModelPath(path), "arm: the absolute path");

    // The same arm flattened, as a model has it
    const auto model = vke::importModel(path, s_identity);
    check(model.vertices.size() == 8 && model.indices.size() == 12, "arm: importModel merges the arm");

    for (const vke::RigPart& part : file.parts)
    {
      for (const vke::Vertex& vertex : part.geometry->vertices)
      {
        const glm::vec3 world = pointInWorld(file, part.bone, vertex.pos);
        check(std::ranges::any_of(model.vertices, [world](const vke::Vertex& v) { return isNear(v.pos, world); }),
              "arm: importModel has the vertex where the rest pose does");
      }
    }

    check(std::ranges::any_of(model.vertices, [](const vke::Vertex& v) { return isNear(v.pos, { 1.2f, 4.0f, 3.0f }); }),
          "arm: importModel is in world space");
  }

  void checkOrientation()
  {
    const glm::quat turn = glm::angleAxis(glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    const auto path = assetPath("rig_arm.gltf");
    const auto plain = readRig(path);
    const auto turned = vke::readRiggedModelFile(path.c_str(), turn);

    if (plain.bones.size() != 2 || turned.bones.size() != 2)
    {
      check(false, "orientation: two bones");
      return;
    }

    const vke::BoneTransform& root = plain.bones[0].rest;
    const vke::BoneTransform& child = plain.bones[1].rest;

    check(turned.orientation == turn, "orientation: kept");
    checkRest(turned.bones[0].rest, turn * root.translation, turn * root.rotation, root.scale, "orientation root");
    checkRest(turned.bones[1].rest, child.translation, child.rotation, child.scale, "orientation child");
    check(turned.parts.size() == 2 && hasPositions(turned.parts[0], s_upperQuad), "orientation: parts stay");
  }

  void checkSkinnedArm()
  {
    const auto file = readRig(assetPath("rig_arm_skinned.gltf"));

    check(hasBones(file, { "arm", "upperArm", "forearm", "skin" }, { -1, 0, 1, 0 }), "skinned: bones");

    if (file.bones.size() != 4)
    {
      return;
    }

    checkArmRests(file, 1, "skinned");
    checkArmParts(file, 1, "skinned");
    check(file.warnings.empty(), "skinned: no warnings");
  }

  void checkBlendedArm()
  {
    const auto file = readRig(assetPath("rig_arm_blended.gltf"));

    check(file.warnings == std::vector<std::string> {
      "mesh \"arm\": 3 vertices have more than one joint and will show gaps at joints until skinned meshes are supported"
    }, "blended: one warning with the count");

    if (file.parts.size() != 2 || file.parts[1].geometry->vertices.size() != 6)
    {
      check(false, "blended: the spanning triangle adds two vertices to the forearm");
      return;
    }

    const vke::RigPart& upper = file.parts[0];
    const vke::RigPart& fore = file.parts[1];

    // Two of its vertices are the upper arm's, which the first is not
    check(fore.geometry->indices == std::vector<uint32_t> { 0, 1, 2, 0, 2, 3, 0, 4, 5 },
          "blended: the spanning triangle goes with its first vertex");
    check(hasPositions(upper, s_upperQuad) && upper.geometry->indices.size() == 6, "blended: the upper arm keeps its own");

    const auto& vertices = fore.geometry->vertices;

    for (size_t i = 0; i < s_foreQuad.size(); ++i)
    {
      check(isNear(vertices[i].pos, s_foreQuad[i]), "blended: the forearm's own vertices");
    }

    check(isNear(pointInWorld(file, fore.bone, vertices[4].pos), pointInWorld(file, upper.bone, s_upperQuad[2])) &&
          isNear(pointInWorld(file, fore.bone, vertices[5].pos), pointInWorld(file, upper.bone, s_upperQuad[1])),
          "blended: the other joint's vertices are in the forearm's space");
  }

} // namespace

int main()
{
  using namespace rigTest;

  const auto directory = std::filesystem::temp_directory_path() /
    ("vke_riggedModelImport_" + std::to_string(std::random_device {}()));
  std::filesystem::create_directories(directory);

  try
  {
    checkArm();
    checkOrientation();
    checkSkinnedArm();
    checkBlendedArm();
    checkFixtureFiles(directory);
    checkDefects(directory);
    checkClips(directory);
    checkPoses();
    checkBlends();
    checkRests();
    checkShapes(directory);
    checkSkins();
    checkSkinShader();
    checkSkinLevels();
    checkSmoothing();
    checkShells();
    checkSmoothingShader();
    checkSkinFiles(directory);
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
