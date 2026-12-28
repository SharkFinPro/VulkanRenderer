#include "AllocationCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Mesh.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/VulkanEngine.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <vector>

namespace {

  constexpr uint32_t s_meshCount = 10000;
  constexpr uint32_t s_textureCount = 2000;
  constexpr uint32_t s_modelCount = 1500;
  constexpr uint64_t s_maxAllocations = 200;
  constexpr uint64_t s_idleCapBytes = 256ull * 1024 * 1024;
  constexpr uint32_t s_maxUploadFrames = 2000;
  // Enough for retired resources to be destroyed and the statistics of a later frame to be published
  constexpr uint32_t s_settleFrames = 10;

  struct Resources {
    std::vector<std::shared_ptr<vke::Mesh>> meshes;
    std::vector<std::shared_ptr<vke::Texture2D>> textures;
    std::vector<std::shared_ptr<vke::Model>> models;
  };

  void renderFrames(vke::VulkanEngine& renderer,
                    const uint32_t count)
  {
    for (uint32_t i = 0; i < count && renderer.isActive(); ++i)
    {
      renderer.render();
    }
  }

  [[nodiscard]] vke::FrameStatistics statisticsOf(const vke::VulkanEngine& renderer)
  {
    return renderer.getRenderingManager()->getProfiler()->getFrameStatistics();
  }

  void print(const char* when,
             const vke::FrameStatistics::Memory& memory)
  {
    constexpr double mebibyte = 1024.0 * 1024.0;

    std::cout << when << ": engine used " << memory.engineUsedBytes / mebibyte << " MiB, reserved "
              << memory.engineReservedBytes / mebibyte << " MiB in " << memory.allocationCount << " allocations (limit "
              << memory.maxAllocationCount << "); driver usage " << memory.deviceLocalUsageBytes / mebibyte
              << " MiB device local, " << memory.hostUsageBytes / mebibyte << " MiB host" << std::endl;
  }

  void create(vke::AssetManager& assets,
              Resources& resources)
  {
    constexpr std::array positions { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    constexpr std::array<uint32_t, 3> indices { 0, 1, 2 };
    const std::array<vke::Vertex, 3> vertices {{
      { .pos = { 0.0f, 0.0f, 0.0f }, .normal = { 0.0f, 0.0f, 1.0f } },
      { .pos = { 1.0f, 0.0f, 0.0f }, .normal = { 0.0f, 0.0f, 1.0f } },
      { .pos = { 0.0f, 1.0f, 0.0f }, .normal = { 0.0f, 0.0f, 1.0f } }
    }};

    for (uint32_t i = 0; i < s_meshCount; ++i)
    {
      resources.meshes.push_back(assets.createMesh({
        .vertexData = std::as_bytes(std::span(positions)),
        .vertexStride = 3 * sizeof(float),
        .indices = indices,
        .buildBLAS = true
      }));
    }

    for (uint32_t i = 0; i < s_textureCount; ++i)
    {
      resources.textures.push_back(assets.loadTexture("assets/textures/checker.png"));
    }

    for (uint32_t i = 0; i < s_modelCount; ++i)
    {
      resources.models.push_back(assets.createModel(vertices, indices));
    }
  }

  [[nodiscard]] bool uploaded(const Resources& resources)
  {
    return std::ranges::all_of(resources.meshes, [](const auto& mesh) { return mesh->isReady(); });
  }

  void release(vke::AssetManager& assets,
               Resources& resources)
  {
    for (auto& mesh : resources.meshes)
    {
      assets.release(std::move(mesh));
    }

    for (auto& texture : resources.textures)
    {
      assets.release(std::move(texture));
    }

    for (auto& model : resources.models)
    {
      assets.release(std::move(model));
    }

    resources = {};
  }

  [[nodiscard]] bool require(const bool condition,
                             const char* what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok: " : "FAIL: ") << what << std::endl;

    return condition;
  }

} // namespace

bool checkAllocations(vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();

  renderFrames(renderer, s_settleFrames);
  const auto start = statisticsOf(renderer).memory;
  print("Start", start);

  Resources resources;
  create(*assets, resources);

  for (uint32_t i = 0; i < s_maxUploadFrames && !uploaded(resources) && renderer.isActive(); ++i)
  {
    renderer.render();
  }

  const bool allUploaded = uploaded(resources);
  renderFrames(renderer, s_settleFrames);
  const auto loaded = statisticsOf(renderer).memory;
  print("Loaded", loaded);

  release(*assets, resources);
  renderFrames(renderer, s_settleFrames);
  const auto released = statisticsOf(renderer).memory;
  print("Released", released);

  bool ok = require(allUploaded, "every mesh was uploaded");
  ok &= require(loaded.allocationCount < s_maxAllocations, "fewer than 200 device allocations while loaded");
  ok &= require(loaded.engineUsedBytes <= loaded.engineReservedBytes, "used bytes within reserved bytes");
  ok &= require(loaded.engineUsedBytes > start.engineUsedBytes, "the resources are counted");
  ok &= require(released.engineUsedBytes == start.engineUsedBytes, "used bytes back to the starting value");
  ok &= require(released.engineReservedBytes <= start.engineReservedBytes + s_idleCapBytes,
                "reserved bytes within the idle cap of the starting value");

  return ok;
}
