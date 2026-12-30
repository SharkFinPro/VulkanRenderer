#include "CompressionCheck.h"
#include "TexelCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/cache/DerivedDataCache.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/residency/ResidencyManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/assets/volume/VolumeSource.h>
#include <source/components/assets/volume/VolumeSurface.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <imgui.h>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

  using vke::MipFormat;
  using vke::Texture2D;

  constexpr const char* s_opaquePath = "assets/textures/viking_room.png";
  constexpr const char* s_alphaPath = "assets/textures/fence.png";
  // Of odd sizes from its third level on, and opaque though it has alpha
  constexpr const char* s_oddPath = "assets/textures/container.png";
  constexpr const char* s_smallPath = "assets/textures/icon_ring.png";
  constexpr uint32_t s_mostFrames = 3000;
  // Until what was replaced is destroyed
  constexpr uint32_t s_settleFrames = 8;
  // Longer than reading and compressing takes, for what is not to happen
  constexpr std::chrono::seconds s_longWatch { 3 };

  bool require(const bool condition,
               const char* what)
  {
    (condition ? std::cout : std::cerr) << (condition ? "ok" : "FAIL") << ": " << what << std::endl;

    return condition;
  }

  // Solid below y = 4
  class Slab final : public vke::VolumeSource {
  public:
    void fill(const vke::VolumeRegion& region,
              uint32_t,
              const std::span<float> distance,
              const std::span<uint8_t> material) const override
    {
      const auto width = static_cast<size_t>(region.max.x - region.min.x);
      const auto height = static_cast<size_t>(region.max.y - region.min.y);

      for (size_t i = 0; i < distance.size(); ++i)
      {
        distance[i] = static_cast<float>(region.min.y) + static_cast<float>(i / width % height) - 3.5f;
        material[i] = 0;
      }
    }

    [[nodiscard]] vke::VolumeRegion bounds() const override
    {
      return { .min = glm::ivec3(0), .max = glm::ivec3(9) };
    }
  };

  class Checker {
  public:
    explicit Checker(vke::VulkanEngine& renderer)
      : m_renderer(renderer),
        m_assets(*renderer.getAssetManager())
    {
      m_specular = load(s_smallPath);
      m_model = m_assets.loadModel("assets/models/two_cubes.obj", { 0, 0, 0 });
    }

    [[nodiscard]] bool run()
    {
      if (!m_renderer.getGpuCapabilities().textureCompression)
      {
        return checkUnsupported();
      }

      bool ok = require(m_assets.getTextureCompression() == vke::TextureCompression::fast, "textures are compressed");
      ok &= checkSwap();
      ok &= checkOthers();
      ok &= checkLevels();
      ok &= checkEarlyChanges();
      ok &= checkMissingFile();
      ok &= checkInterrupted();
      ok &= checkPalette();

      return ok;
    }

  private:
    vke::VulkanEngine& m_renderer;
    vke::AssetManager& m_assets;
    std::shared_ptr<Texture2D> m_specular;
    std::shared_ptr<vke::Model> m_model;
    // Drawn on a cube and by ImGui
    std::shared_ptr<vke::RenderObject> m_object;
    std::shared_ptr<Texture2D> m_shown;
    std::shared_ptr<vke::VolumeSurface> m_surface;

    // An image that no cache has seen. To be removed once it is not needed.
    [[nodiscard]] static std::filesystem::path createFile()
    {
      const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
      auto path = std::filesystem::temp_directory_path() / ("vke-compression-" + std::to_string(now) + ".png");
      std::filesystem::copy_file(s_opaquePath, path);

      return path;
    }

    [[nodiscard]] std::shared_ptr<Texture2D> load(const char* path,
                                                  const bool whole = true) const
    {
      return m_assets.loadTexture(path, true, whole ? vke::TextureResidency::full : vke::TextureResidency::floor);
    }

    void show(const std::shared_ptr<Texture2D>& texture)
    {
      m_object = m_assets.loadRenderObject(texture, m_specular, m_model);
      m_object->setPosition({ 0.0f, 0.0f, 6.0f });
      m_shown = texture;
    }

    void renderFrame() const
    {
      const auto r3d = m_renderer.getRenderingManager()->getRenderer3D();

      ImGui::Begin("Compression");

      if (m_shown)
      {
        ImGui::Image(m_shown->getImGuiTexture(), ImVec2(64, 64));
      }

      ImGui::End();

      if (m_object)
      {
        r3d->renderObject(m_object, vke::PipelineType::object);
      }

      if (m_surface)
      {
        r3d->renderVolumeSurface(m_surface, glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, -3.0f, 6.0f)));
      }

      m_renderer.render();
    }

    void renderFrames(const uint32_t count) const
    {
      for (uint32_t i = 0; i < count && m_renderer.isActive(); ++i)
      {
        renderFrame();
      }
    }

    // Until done() holds. The work is done on workers, for longer than a frame without vsync may take.
    template <typename Done>
    void renderUntil(const Done& done) const
    {
      for (uint32_t i = 0; i < s_mostFrames && m_renderer.isActive() && !done(); ++i)
      {
        renderFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }

    // For what is not to change meanwhile, however short the frames are
    void watch() const
    {
      const auto end = std::chrono::steady_clock::now() + s_longWatch;

      renderUntil([&] { return std::chrono::steady_clock::now() >= end; });
    }

    // Whether it is compressed in the end
    [[nodiscard]] bool compresses(const std::shared_ptr<Texture2D>& texture) const
    {
      renderUntil([&] { return !texture->awaitsCompression(); });
      renderFrames(s_settleFrames);

      return m_assets.getTextureResidency(texture).compressed;
    }

    [[nodiscard]] bool changesTo(const std::shared_ptr<Texture2D>& texture,
                                 const uint32_t levels) const
    {
      m_assets.setResidentMips(texture, levels);
      renderUntil([&] { return !m_assets.isChangingResidentMips(texture); });
      renderFrames(s_settleFrames);

      // By its status it may be changing again, to be compressed with them
      return texture->getResidentMipLevels() == levels;
    }

    [[nodiscard]] vke::FrameStatistics statistics() const
    {
      return m_renderer.getRenderingManager()->getProfiler()->getFrameStatistics();
    }

    [[nodiscard]] bool checkUnsupported()
    {
      show(load(s_opaquePath));
      watch();

      bool ok = require(m_assets.getTextureCompression() == vke::TextureCompression::none,
                        "without device support nothing is to be compressed");
      ok &= require(m_shown->getFormat() == MipFormat::rgba8, "and textures stay as they are");
      ok &= require(!m_shown->awaitsCompression(), "for good");

      return ok;
    }

    [[nodiscard]] bool checkSwap()
    {
      // Those of the scene first, which the statistics say some frames late
      renderFrames(s_settleFrames);
      renderUntil([&] { return statistics().residency.awaitingCompression == 0; });

      const auto before = statistics();
      const std::filesystem::path file = createFile();
      const auto texture = load(file.string().c_str());
      const uint32_t all = texture->getMipLevels();
      const uint64_t whole = m_assets.getTextureResidency(texture).residentBytes;
      const ImTextureID image = texture->getImGuiTexture();
      show(texture);

      bool ok = require(texture->getResidentMipLevels() == all, "a texture has all levels at once");
      ok &= require(texture->awaitsCompression(), "uncompressed at first");
      ok &= require(compresses(texture), "and is compressed while it is drawn");
      ok &= require(texture->getFormat() == MipFormat::bc1, "without alpha, as it has none");
      ok &= require(texture->getResidentMipLevels() == all, "with the same levels");
      ok &= require(texture->getImGuiTexture() != image, "ImGui shows it then");
      ok &= require(holdsItsTexels(m_assets, texture), "every level holds the blocks of its texels");

      const auto after = statistics();
      const uint64_t bytes = m_assets.getTextureResidency(texture).residentBytes;

      ok &= require(bytes > whole / 9, "it takes an eighth");
      ok &= require(bytes < whole / 7, "of what it did");
      ok &= require(after.memory.textureCompressedBytes == before.memory.textureCompressedBytes + bytes,
                    "which the statistics say");
      ok &= require(after.memory.textureResidentBytes == before.memory.textureResidentBytes + bytes,
                    "of all textures too");
      ok &= require(after.memory.engineUsedBytes < before.memory.engineUsedBytes + whole / 2, "and the memory is free");
      ok &= require(after.residency.awaitingCompression == 0, "no other waits for it");
      ok &= checkCached(file);
      std::filesystem::remove(file);

      return ok;
    }

    // What was compressed once is in the cache soon after, if there is one
    [[nodiscard]] bool checkCached(const std::filesystem::path& file) const
    {
      if (m_assets.getCacheStatistics().misses == 0)
      {
        return true;
      }

      std::shared_ptr<Texture2D> again;

      renderUntil([&] {
        again = load(file.string().c_str());

        return again->isCompressed();
      });

      const bool whole = again->isCompressed() && again->getResidentMipLevels() == again->getMipLevels();

      return require(whole && holdsItsTexels(m_assets, again), "a texture in the cache is compressed from the start");
    }

    [[nodiscard]] bool checkOthers()
    {
      const auto texture = load(s_alphaPath);
      show(texture);

      bool ok = require(compresses(texture), "a texture with alpha is compressed");
      ok &= require(texture->getFormat() == MipFormat::bc3, "with its alpha");
      ok &= require(holdsItsTexels(m_assets, texture), "in every level");

      const auto odd = load(s_oddPath);
      show(odd);
      ok &= require(holdsItsTexels(m_assets, odd), "levels of odd sizes are there uncompressed");
      ok &= require(compresses(odd), "and compressed");
      ok &= require(odd->getFormat() == MipFormat::bc1, "as opaque ones");
      ok &= require(holdsItsTexels(m_assets, odd), "with a block for each part of one over the edge");

      watch();
      ok &= require(m_specular->getFormat() == MipFormat::rgba8, "a small one stays as it is");

      return ok;
    }

    [[nodiscard]] bool checkLevels()
    {
      const auto texture = load(s_opaquePath, false);
      const uint32_t all = texture->getMipLevels();
      const uint32_t floor = texture->getFloorMipLevels();
      show(texture);

      m_assets.setResidentMips(texture, all);
      renderUntil([&] { return texture->getResidentMipLevels() > floor; });

      bool ok = require(texture->isCompressed(), "levels that are missing come compressed");
      ok &= require(changesTo(texture, all), "all of them");
      ok &= require(changesTo(texture, floor + 1), "a compressed texture loses levels");
      ok &= require(texture->isCompressed(), "and stays compressed");
      ok &= require(holdsItsTexels(m_assets, texture), "with the blocks of those it keeps");
      ok &= require(changesTo(texture, all), "and gains them again");
      ok &= require(holdsItsTexels(m_assets, texture), "each in its place");

      return ok;
    }

    // Asked for other levels before it is compressed
    [[nodiscard]] bool checkEarlyChanges()
    {
      const auto texture = load(s_opaquePath);
      const uint32_t fewer = texture->getMipLevels() - 2;
      show(texture);

      m_assets.setResidentMips(texture, fewer);
      renderUntil([&] { return texture->getResidentMipLevels() == fewer; });

      bool ok = require(texture->getResidentMipLevels() == fewer, "levels can go before a texture is compressed");
      ok &= require(compresses(texture), "which it is after that");
      ok &= require(texture->getResidentMipLevels() == fewer, "with those it has");

      const auto restless = load(s_opaquePath);
      show(restless);

      for (uint32_t i = 0; i < 40; ++i)
      {
        m_assets.setResidentMips(restless, restless->getMipLevels() - i % 3);
        renderFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }

      ok &= require(changesTo(restless, fewer), "one asked for something else all the time gets there");
      ok &= require(compresses(restless), "and is compressed");

      return ok;
    }

    [[nodiscard]] bool checkMissingFile()
    {
      const std::filesystem::path copy = createFile();
      const auto texture = load(copy.string().c_str());
      std::filesystem::remove(copy);
      show(texture);
      renderUntil([&] { return texture->getResidentMipsStatus() == vke::ResidentMipsStatus::sourceFailed; });
      watch();

      bool ok = require(texture->getResidentMipsStatus() == vke::ResidentMipsStatus::sourceFailed,
                        "a texture whose file is gone says so");
      ok &= require(texture->getResidentMipLevels() == texture->getMipLevels(), "keeps what it has");
      ok &= require(texture->getFormat() == MipFormat::rgba8, "and stays as it is");

      return ok;
    }

    // Released or dropped at every stage of being compressed. Only the validation layer sees an image destroyed too
    // early.
    void interrupt() const
    {
      for (uint32_t frames = 0; frames < 32 && m_renderer.isActive(); ++frames)
      {
        auto texture = load(s_opaquePath);
        renderFrames(frames);

        if (frames % 2 == 0)
        {
          m_assets.release(std::move(texture));
        }

        texture.reset();
        renderFrames(1);
      }

      renderFrames(s_settleFrames);
    }

    [[nodiscard]] bool checkInterrupted()
    {
      m_object.reset();
      m_shown.reset();
      renderFrames(s_settleFrames);

      // The second time, as buffers of the renderer's may grow the first time
      interrupt();
      const uint64_t before = statistics().memory.engineUsedBytes;
      interrupt();

      return require(statistics().memory.engineUsedBytes == before, "textures that go meanwhile leave nothing behind");
    }

    // The array of a palette is uncompressed, so one of these is read again for it
    [[nodiscard]] bool checkPalette()
    {
      const std::filesystem::path file = createFile();
      const auto texture = load(file.string().c_str());
      bool ok = require(compresses(texture), "a texture is compressed before a palette takes it");

      // With the last of what was compressed
      watch();
      const uint64_t entries = m_assets.getCacheStatistics().entriesWritten;

      m_surface = m_assets.createVolumeSurface({}, std::make_shared<Slab>());
      m_surface->setPalette(std::vector<vke::VolumeMaterial> { { .albedo = texture } });
      watch();

      ok &= require(texture->isCompressed(), "a palette takes a compressed texture, which stays so");
      ok &= require(m_assets.getCacheStatistics().entriesWritten == entries, "and caches no uncompressed one");

      std::filesystem::remove(file);
      ok &= require(refusesPalette(texture), "without its file a palette cannot take it");

      return ok;
    }

    [[nodiscard]] bool refusesPalette(const std::shared_ptr<Texture2D>& texture) const
    {
      try
      {
        m_surface->setPalette(std::vector<vke::VolumeMaterial> { { .albedo = texture } });
      }
      catch (const std::runtime_error&)
      {
        renderFrames(s_settleFrames);
        return true;
      }

      return false;
    }
  };

} // namespace

bool checkCompression(vke::VulkanEngine& renderer)
{
  return Checker(renderer).run();
}
