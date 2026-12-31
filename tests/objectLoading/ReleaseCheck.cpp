#include "ReleaseCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/ObjectSubmission.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <utility>

namespace {

  // Enough for retired resources to be destroyed
  constexpr uint32_t s_settleFrames = 10;

  void renderFrames(vke::VulkanEngine& renderer)
  {
    for (uint32_t i = 0; i < s_settleFrames && renderer.isActive(); ++i)
    {
      renderer.render();
    }
  }

  [[nodiscard]] bool require(const bool condition,
                             const char* what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok: " : "FAIL: ") << what << std::endl;

    return condition;
  }

  [[nodiscard]] std::shared_ptr<vke::RenderObject> createObject(vke::AssetManager& assets)
  {
    const auto texture = assets.loadTexture("assets/textures/checker.png");

    return assets.loadRenderObject(texture, texture, assets.loadModel("assets/models/two_cubes.obj", { 0, 0, 0 }));
  }

  // Whether the asset manager still owns the object after it gave memory back. An object it handed to the device's
  // deferred destruction is owned by nothing else some frames later, so it goes with the share taken here.
  [[nodiscard]] bool keepsReleased(vke::VulkanEngine& renderer,
                                   std::shared_ptr<vke::RenderObject> object)
  {
    const auto assets = renderer.getAssetManager();
    const std::weak_ptr<vke::RenderObject> watched = object;

    assets->release(std::move(object));
    assets->retireReleasedGeometry();

    std::shared_ptr<vke::RenderObject> share = watched.lock();
    renderFrames(renderer);
    share.reset();

    const bool kept = !watched.expired();
    renderFrames(renderer);

    return require(watched.expired(), "a released object is destroyed once nothing uses it") && kept;
  }

} // namespace

bool checkRelease(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();
  auto borrowed = createObject(*assets);
  auto unused = createObject(*assets);

  renderFrames(renderer);

  renderer.getRenderingManager()->getRenderer3D()->renderObjects(std::array {
    vke::ObjectSubmission { .object = borrowed.get(), .pipelineType = vke::PipelineType::object }
  });

  const bool borrowedKept = require(keepsReleased(renderer, std::move(borrowed)),
                                    "a released object that the coming frame's batch names is kept");
  const bool unusedRetired = require(!keepsReleased(renderer, std::move(unused)),
                                     "a released object is given back when no batch names any");

  return borrowedKept && unusedRetired;
}
