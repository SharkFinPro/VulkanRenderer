#include "ModelFileCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

  bool require(const bool condition,
               const std::string& what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok: " : "FAIL: ") << what << std::endl;

    return condition;
  }

  // One two-sided, alpha masked triangle, which none of the test models is
  std::string writeMaskedTriangle()
  {
    const auto path = std::filesystem::temp_directory_path() / "vke_objectLoading_masked.gltf";

    std::ofstream(path) <<
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
      R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],)"
      R"("materials":[{"doubleSided":true,"alphaMode":"MASK","alphaCutoff":0.25}],)"
      R"("buffers":[{"byteLength":42,"uri":"data:application/octet-stream;base64,)"
      R"(AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA"}],)"
      R"("bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],)"
      R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
      R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";

    return path.string();
  }

  bool sameModel(vke::AssetManager& assets,
                 const std::string& path,
                 const glm::vec3 rotation)
  {
    const auto fromPath = assets.loadModel(path.c_str(), rotation);
    const auto fromFile = assets.loadModel(vke::AssetManager::readModelFile(path.c_str(), rotation));

    return require(fromPath->getBounds().min == fromFile->getBounds().min &&
                   fromPath->getBounds().max == fromFile->getBounds().max, path + ": the same bounds") &
           require(fromPath->isDoubleSided() == fromFile->isDoubleSided(), path + ": the same sidedness") &
           require(fromPath->getAlphaCutoff() == fromFile->getAlphaCutoff(), path + ": the same alpha cutoff") &
           require(fromPath->getVertices().size() == fromFile->getVertices().size(), path + ": as many vertices") &
           require(fromPath->getIndices().size() == fromFile->getIndices().size(), path + ": as many indices");
  }

  bool refusesBadGeometry(vke::AssetManager& assets)
  {
    vke::ModelFile file = vke::AssetManager::readModelFile("assets/models/cube.obj");
    vke::ModelGeometry geometry = *file.geometry;
    geometry.indices.back() = static_cast<uint32_t>(geometry.vertices.size());
    file.geometry = std::make_shared<const vke::ModelGeometry>(std::move(geometry));

    try
    {
      static_cast<void>(assets.loadModel(file));
    }
    catch (const std::invalid_argument& e)
    {
      return require(std::string(e.what()) == "AssetManager::loadModel: index out of range",
                     std::string("a bad file is refused: ") + e.what());
    }

    return require(false, "a bad file is refused");
  }

  bool hasMatrix(const vke::RenderObject& object,
                 const glm::vec3 position,
                 const glm::quat orientation,
                 const glm::vec3 scale,
                 const std::string& after)
  {
    const glm::mat4 expected = glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(orientation) *
                               glm::scale(glm::mat4(1.0f), scale);
    const glm::mat4 actual = object.getModelMatrix();
    bool same = true;

    for (int column = 0; column < 4; ++column)
    {
      for (int row = 0; row < 4; ++row)
      {
        same = same && std::abs(actual[column][row] - expected[column][row]) < 1e-5f;
      }
    }

    return require(same, "the model matrix " + after);
  }

  bool checkRenderObject(vke::AssetManager& assets)
  {
    const auto texture = assets.loadTexture("assets/textures/blank_specular.png");
    const auto object = assets.loadRenderObject(texture, texture, assets.loadModel("assets/models/cube.obj"));
    const glm::vec3 position(1.0f, -2.0f, 3.0f);
    const glm::vec3 euler(30.0f, 45.0f, 60.0f);
    const glm::quat turned = glm::angleAxis(1.0f, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f)));
    const glm::quat upright(glm::radians(euler));
    const glm::quat none(1.0f, 0.0f, 0.0f, 0.0f);

    bool ok = hasMatrix(*object, glm::vec3(0.0f), none, glm::vec3(1.0f), "of a new object");

    object->setPosition(position);
    ok &= hasMatrix(*object, position, none, glm::vec3(1.0f), "after setPosition");
    object->setScale(glm::vec3(2.0f, 3.0f, 4.0f));
    ok &= hasMatrix(*object, position, none, glm::vec3(2.0f, 3.0f, 4.0f), "after setScale with a vector");
    object->setScale(5.0f);
    ok &= hasMatrix(*object, position, none, glm::vec3(5.0f), "after setScale with a number");
    object->setOrientationEuler(euler);
    ok &= hasMatrix(*object, position, upright, glm::vec3(5.0f), "after setOrientationEuler");
    // Twice as long, which the setter normalizes
    object->setOrientationQuat(glm::quat(2.0f * turned.w, 2.0f * turned.x, 2.0f * turned.y, 2.0f * turned.z));
    ok &= hasMatrix(*object, position, turned, glm::vec3(5.0f), "after setOrientationQuat");

    // What the renderer takes its share of an object it did not by
    ok &= require(object->weak_from_this().lock() == object, "a loaded render object knows its shared_ptr");

    return ok;
  }

  // Whether the call gives the object another revision
  bool raisesRevision(vke::RenderObject& object,
                      void (*set)(vke::RenderObject&))
  {
    const uint64_t before = object.getRevision();
    set(object);

    return object.getRevision() != before;
  }

  // Each setter raises the revision for a value the object does not have, and leaves it for one it has
  bool checkRevisions(vke::AssetManager& assets)
  {
    const auto texture = assets.loadTexture("assets/textures/blank_specular.png");
    const auto object = assets.loadRenderObject(texture, texture, assets.loadModel("assets/models/cube.obj"));

    struct Setter {
      const char* name;
      void (*set)(vke::RenderObject&);
    };

    const std::array setters {
      Setter { "setPosition", [](vke::RenderObject& o) { o.setPosition({ 1.0f, 2.0f, 3.0f }); } },
      Setter { "setScale with a vector", [](vke::RenderObject& o) { o.setScale({ 2.0f, 3.0f, 4.0f }); } },
      Setter { "setScale with a number", [](vke::RenderObject& o) { o.setScale(5.0f); } },
      Setter { "setOrientationEuler", [](vke::RenderObject& o) { o.setOrientationEuler({ 30.0f, 0.0f, 0.0f }); } },
      Setter { "setOrientationQuat", [](vke::RenderObject& o) { o.setOrientationQuat({ 1.0f, 1.0f, 0.0f, 1.0f }); } },
      Setter { "setTextureOffset", [](vke::RenderObject& o) { o.setTextureOffset({ 0.5f, 0.0f }); } },
      Setter { "setTextureScale with a vector", [](vke::RenderObject& o) { o.setTextureScale({ 2.0f, 3.0f }); } },
      Setter { "setTextureScale with a number", [](vke::RenderObject& o) { o.setTextureScale(4.0f); } },
      Setter { "setTextureScroll", [](vke::RenderObject& o) { o.setTextureScroll({ 1.0f, 0.0f }); } },
      Setter { "setReflectivity", [](vke::RenderObject& o) { o.setReflectivity(0.5f); } },
      Setter { "setRefractivity", [](vke::RenderObject& o) { o.setRefractivity(0.5f); } },
      Setter { "setIndexOfRefraction", [](vke::RenderObject& o) { o.setIndexOfRefraction(1.5f); } },
      Setter { "setTwoSided", [](vke::RenderObject& o) { o.setTwoSided(true); } },
      Setter { "setAlphaCutoff", [](vke::RenderObject& o) { o.setAlphaCutoff(0.5f); } }
    };

    bool ok = require(object->getRevision() != 0, "a new render object has a revision");

    for (const Setter& setter : setters)
    {
      ok &= require(raisesRevision(*object, setter.set),
                    std::string(setter.name) + " raises the revision for a new value");
      ok &= require(!raisesRevision(*object, setter.set), std::string(setter.name) + " leaves it for an equal one");
    }

    return ok;
  }

} // namespace

bool checkModelFiles(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();

  bool ok = sameModel(*assets, "assets/models/viking_room.obj", { -90, 0, 0 });
  const std::string masked = writeMaskedTriangle();
  ok &= sameModel(*assets, masked, { 0, 0, 0 });
  std::filesystem::remove(masked);
  ok &= refusesBadGeometry(*assets);
  ok &= checkRenderObject(*assets);
  ok &= checkRevisions(*assets);

  return ok;
}
