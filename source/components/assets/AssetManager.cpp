#include "AssetManager.h"
#include "fonts/Font.h"
#include "objects/Cloud.h"
#include "objects/Material.h"
#include "objects/Mesh.h"
#include "objects/Model.h"
#include "objects/ModelLodBuilder.h"
#include "objects/ModelStreamer.h"
#include "objects/RenderObject.h"
#include "objects/RigPose.h"
#include "objects/RiggedModel.h"
#include "objects/RiggedObject.h"
#include "objects/SkinGeometry.h"
#include "objects/SkinLevels.h"
#include "particleSystems/ParticleSystem.h"
#include "particleSystems/SmokeSystem.h"
#include "volume/VolumePalette.h"
#include "volume/VolumeSource.h"
#include "volume/VolumeSurface.h"
#include "components/assets/cache/DerivedDataCache.h"
#include "components/assets/residency/ResidencyManager.h"
#include "components/assets/textures/Texture2D.h"
#include "components/assets/textures/TextureStreamer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorAllocator.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/profiler/Profiler.h"
#include "components/uploadQueue/UploadQueue.h"
#include "utilities/RequireArgument.h"
#include <algorithm>
#include <cstddef>
#include <array>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace vke {

  namespace {
    constexpr size_t particleSpriteBinding = 5;

    // The particle system set: the simulation's buffers, the sprite texture, then the sort list
    constexpr std::array particleSystemBindings {
      vk::DescriptorSetLayoutBinding { // Parameters
        .binding = 0,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eVertex |
                      vk::ShaderStageFlagBits::eFragment
      },
      vk::DescriptorSetLayoutBinding { // Input particles
        .binding = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      vk::DescriptorSetLayoutBinding { // Output particles, which the draw reads
        .binding = 2,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eVertex
      },
      vk::DescriptorSetLayoutBinding { // Counters and the indirect draw
        .binding = 3,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      vk::DescriptorSetLayoutBinding { // Dead and alive lists; the draw reads the alive one
        .binding = 4,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eVertex
      },
      vk::DescriptorSetLayoutBinding { // Sprite texture, bound only when the description has one
        .binding = 5,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment
      },
      vk::DescriptorSetLayoutBinding { // Live particles in a view's drawing order, written by the sort
        .binding = 6,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eVertex
      }
    };
    static_assert(particleSystemBindings[particleSpriteBinding].descriptorType ==
                  vk::DescriptorType::eCombinedImageSampler);
  }

  AssetManager::AssetManager(std::shared_ptr<LogicalDevice> logicalDevice,
                             std::shared_ptr<UploadQueue> uploadQueue,
                             const std::shared_ptr<JobPool>& jobPool,
                             std::shared_ptr<DerivedDataCache> cache,
                             const ResidencySettings& residency,
                             const TextureCompression textureCompression)
    : DeviceObject(std::move(logicalDevice)),
      m_uploadQueue(std::move(uploadQueue)),
      m_jobPool(jobPool),
      m_textureCompression(usableCompression(textureCompression,
                                             m_logicalDevice->getPhysicalDevice()->supportsTextureCompression())),
      m_cache(std::move(cache)),
      m_modelLodBuilder(std::make_unique<ModelLodBuilder>(jobPool, m_uploadQueue)),
      m_textureStreamer(std::make_unique<TextureStreamer>(
        jobPool, m_uploadQueue, m_logicalDevice->getPhysicalDevice()->getDeviceProperties().limits.maxImageDimension2D)),
      m_modelStreamer(std::make_unique<ModelStreamer>(jobPool, m_uploadQueue))
  {
    createCommandPool();

    m_residency = std::make_unique<ResidencyManager>(*m_logicalDevice, *m_textureStreamer, *m_modelStreamer,
                                                     *m_commandPool, residency);

    m_descriptorAllocator = std::make_shared<DescriptorAllocator>(*m_logicalDevice);

    createDescriptorSetLayouts();

    // What nobody needs before what somebody does
    m_geometryReclaimerId = m_logicalDevice->addMemoryReclaimer([this](uint64_t) {
      retireReleasedGeometry();
      return false;
    });

    m_residencyReclaimerId = m_logicalDevice->addMemoryReclaimer([this](const uint64_t bytes) {
      return m_residency->reclaim(bytes);
    });
  }

  AssetManager::~AssetManager() = default;

  std::shared_ptr<Texture2D> AssetManager::loadTexture(const char* path,
                                                       const bool repeat)
  {
    return loadTexture(path, repeat, TextureResidency::full);
  }

  std::shared_ptr<Texture2D> AssetManager::loadTexture(const char* path,
                                                       const bool repeat,
                                                       const TextureResidency residency)
  {
    return loadTexture(path, repeat, residency, TextureContent::color);
  }

  std::shared_ptr<Texture2D> AssetManager::loadTexture(const char* path,
                                                       const bool repeat,
                                                       const TextureResidency residency,
                                                       const TextureContent content)
  {
    requireActive("AssetManager::loadTexture");
    requireArgument(path, "AssetManager::loadTexture", "path");

    auto texture = std::make_shared<Texture2D>(
      m_logicalDevice,
      *m_commandPool,
      TextureSource { .path = path, .cache = m_cache, .compression = m_textureCompression },
      repeat ? vk::SamplerAddressMode::eRepeat : vk::SamplerAddressMode::eClampToEdge,
      m_residency->neededForLoad(residency == TextureResidency::full ? s_allMips : 0),
      m_jobPool.lock().get(),
      content
    );

    m_residency->add(texture);

    return texture;
  }

  void AssetManager::setResidentMips(const std::shared_ptr<Texture2D>& texture,
                                     const uint32_t mipLevels)
  {
    requireActive("AssetManager::setResidentMips");
    requireArgument(texture, "AssetManager::setResidentMips", "texture");

    m_residency->setResidentLevels(*texture, mipLevels);
  }

  bool AssetManager::isChangingResidentMips(const std::shared_ptr<Texture2D>& texture) const
  {
    requireActive("AssetManager::isChangingResidentMips");
    requireArgument(texture, "AssetManager::isChangingResidentMips", "texture");

    return texture->getResidentMipsStatus() == ResidentMipsStatus::changing;
  }

  bool AssetManager::preloadTexture(const std::shared_ptr<Texture2D>& texture,
                                    const uint32_t mipLevels)
  {
    requireActive("AssetManager::preloadTexture");
    requireArgument(texture, "AssetManager::preloadTexture", "texture");

    return m_residency->preload(*texture, mipLevels);
  }

  void AssetManager::pinTexture(const std::shared_ptr<Texture2D>& texture)
  {
    requireActive("AssetManager::pinTexture");
    requireArgument(texture, "AssetManager::pinTexture", "texture");

    m_residency->pin(*texture);
  }

  void AssetManager::unpinTexture(const std::shared_ptr<Texture2D>& texture)
  {
    requireActive("AssetManager::unpinTexture");
    requireArgument(texture, "AssetManager::unpinTexture", "texture");

    m_residency->unpin(*texture);
  }

  TextureResidencyState AssetManager::getTextureResidency(const std::shared_ptr<Texture2D>& texture) const
  {
    requireActive("AssetManager::getTextureResidency");
    requireArgument(texture, "AssetManager::getTextureResidency", "texture");

    return m_residency->getState(*texture);
  }

  MipChain AssetManager::readTexture(const std::shared_ptr<Texture2D>& texture) const
  {
    requireActive("AssetManager::readTexture");
    requireArgument(texture, "AssetManager::readTexture", "texture");

    return texture->readBack(*m_commandPool);
  }

  void AssetManager::setTextureResidencyEnabled(const bool enabled)
  {
    requireActive("AssetManager::setTextureResidencyEnabled");

    m_residency->setEnabled(enabled);
  }

  bool AssetManager::isTextureResidencyEnabled() const
  {
    return m_residency && m_residency->isEnabled();
  }

  void AssetManager::setMaxTextureDimension(const uint32_t maxTextureDimension)
  {
    requireActive("AssetManager::setMaxTextureDimension");

    m_residency->setMaxDimension(maxTextureDimension);
  }

  TextureCompression AssetManager::getTextureCompression() const
  {
    return m_textureCompression;
  }

  std::shared_ptr<JobPool> AssetManager::getJobPool() const
  {
    return m_jobPool.lock();
  }

  uint32_t AssetManager::getMaxTextureDimension() const
  {
    return m_residency ? m_residency->getMaxDimension() : 0;
  }

  bool AssetManager::preloadModel(const std::shared_ptr<Model>& model,
                                  const uint32_t finest)
  {
    requireActive("AssetManager::preloadModel");
    requireArgument(model, "AssetManager::preloadModel", "model");

    return m_residency->preload(*model, finest);
  }

  void AssetManager::pinModel(const std::shared_ptr<Model>& model)
  {
    requireActive("AssetManager::pinModel");
    requireArgument(model, "AssetManager::pinModel", "model");

    m_residency->pin(*model);
  }

  void AssetManager::unpinModel(const std::shared_ptr<Model>& model)
  {
    requireActive("AssetManager::unpinModel");
    requireArgument(model, "AssetManager::unpinModel", "model");

    m_residency->unpin(*model);
  }

  ModelResidencyState AssetManager::getModelResidency(const std::shared_ptr<Model>& model) const
  {
    requireActive("AssetManager::getModelResidency");
    requireArgument(model, "AssetManager::getModelResidency", "model");

    return m_residency->getState(*model);
  }

  void AssetManager::setFinestModelLod(const uint32_t level)
  {
    requireActive("AssetManager::setFinestModelLod");

    m_residency->setFinestModelLod(level);
  }

  uint32_t AssetManager::getFinestModelLod() const
  {
    return m_residency ? m_residency->getFinestModelLod() : 0;
  }

  bool AssetManager::beginDemand()
  {
    return m_residency && m_residency->beginDemand();
  }

  void AssetManager::noteCoarserObjects(const uint32_t count)
  {
    if (m_residency)
    {
      m_residency->noteCoarserObjects(count);
    }
  }

  ResidencyStatistics AssetManager::getResidencyStatistics() const
  {
    return m_residency ? m_residency->getStatistics() : ResidencyStatistics {};
  }

  std::shared_ptr<Model> AssetManager::loadModel(const char* path,
                                                 glm::vec3 rotation)
  {
    requireActive("AssetManager::loadModel");
    requireArgument(path, "AssetManager::loadModel", "path");

    auto model = std::make_shared<Model>(
      m_logicalDevice,
      *m_commandPool,
      path,
      rotation,
      m_residency->neededForModel(m_cache)
    );

    addModel(model);

    return model;
  }

  ModelFile AssetManager::readModelFile(const char* path,
                                        const glm::vec3 rotation)
  {
    requireArgument(path, "AssetManager::readModelFile", "path");

    return vke::readModelFile(path, glm::quat(glm::radians(rotation)));
  }

  std::shared_ptr<Model> AssetManager::loadModel(ModelFile file)
  {
    requireActive("AssetManager::loadModel");
    requireArgument(file.geometry, "AssetManager::loadModel", "file");
    requireTriangles(file.geometry->vertices, file.geometry->indices, "AssetManager::loadModel");

    auto model = std::make_shared<Model>(
      m_logicalDevice,
      *m_commandPool,
      std::move(file),
      m_residency->neededForModel(m_cache)
    );

    addModel(model);

    return model;
  }

  std::shared_ptr<Model> AssetManager::createModel(const std::span<const Vertex> vertices,
                                                   const std::span<const uint32_t> indices)
  {
    requireActive("AssetManager::createModel");

    auto model = std::make_shared<Model>(
      m_logicalDevice,
      *m_commandPool,
      vertices,
      indices,
      m_residency->neededForModel(m_cache)
    );

    addModel(model);

    return model;
  }

  void AssetManager::addModel(const std::shared_ptr<Model>& model)
  {
    m_modelLodBuilder->add(model);
    m_residency->add(model);
    m_residency->relieve();
  }

  std::shared_ptr<Mesh> AssetManager::createMesh(const MeshCreateInfo& createInfo)
  {
    requireActive("AssetManager::createMesh");

    return std::make_shared<Mesh>(m_logicalDevice, m_uploadQueue, createInfo);
  }

  std::shared_ptr<VolumeSurface> AssetManager::createVolumeSurface(const VolumeSurfaceDescription& description,
                                                                   std::shared_ptr<const VolumeSource> source)
  {
    requireActive("AssetManager::createVolumeSurface");
    requireArgument(source, "AssetManager::createVolumeSurface", "source");

    const VolumePaletteContext paletteContext {
      .logicalDevice = m_logicalDevice,
      .commandPool = *m_commandPool,
      .descriptorAllocator = m_descriptorAllocator,
      .layout = *m_volumeMaterialDescriptorSetLayout,
      .jobPool = m_jobPool
    };

    if (!m_defaultVolumePalette)
    {
      m_defaultVolumePalette = VolumePalette::createDefault(paletteContext);
    }

    auto surface = std::make_shared<VolumeSurface>(m_logicalDevice, m_uploadQueue, m_jobPool, description,
                                                   std::move(source), paletteContext, m_defaultVolumePalette);

    std::erase_if(m_volumeSurfaces, [](const std::weak_ptr<VolumeSurface>& weak) {
      return weak.expired();
    });

    m_volumeSurfaces.push_back(surface);

    return surface;
  }

  std::shared_ptr<RenderObject> AssetManager::loadRenderObject(
    const std::shared_ptr<Texture2D>& texture,
    const std::shared_ptr<Texture2D>& specularMap,
    const std::shared_ptr<Model>& model)
  {
    requireActive("AssetManager::loadRenderObject");
    requireArgument(texture, "AssetManager::loadRenderObject", "texture");
    requireArgument(specularMap, "AssetManager::loadRenderObject", "specularMap");
    requireArgument(model, "AssetManager::loadRenderObject", "model");

    return std::make_shared<RenderObject>(
      m_logicalDevice,
      getMaterial(texture, specularMap),
      model
    );
  }

  std::shared_ptr<RiggedModel> AssetManager::loadRiggedModel(RiggedModelFile file)
  {
    requireActive("AssetManager::loadRiggedModel");
    requireRig(file, "AssetManager::loadRiggedModel");

    const auto warn = [&file](const std::vector<std::string>& warnings) {
      for (const std::string& warning : warnings)
      {
        std::cerr << "Rigged model " << file.path << ": " << warning << std::endl;
      }
    };

    warn(file.warnings);

    std::vector<BoneTransform> restPose = resolveRestPose(file.bones);
    std::vector<RiggedModel::Part> parts;
    parts.reserve(file.parts.size());

    for (size_t i = 0; i < file.parts.size(); ++i)
    {
      const uint32_t bone = file.parts[i].bone;

      parts.push_back({ .bone = bone,
                        .reflected = isReflectedPart(restPose[bone]),
                        .model = loadModel(rigPartFile(file, i, restPose)) });
    }

    std::shared_ptr<const SkinGeometry> skin;

    if (file.skin)
    {
      // Its vertices are ordered by them, so they are made before it is uploaded
      std::vector<std::string> smoothingWarnings;
      SmoothedSkin smoothed = smoothSkin(*file.skin, &smoothingWarnings);
      warn(smoothingWarnings);

      const ModelLods lods = m_modelLodBuilder && m_modelLodBuilder->isEnabled()
        ? loadModelLods(file.skin->geometry->vertices, file.skin->geometry->indices, m_cache.get(), {}, nullptr,
                        makeSkinLodPoses(file.bones, *file.skin, smoothed))
        : ModelLods {};

      skin = std::make_shared<SkinGeometry>(m_logicalDevice, *m_commandPool, std::move(*file.skin),
                                            std::move(smoothed), lods);
    }

    return std::make_shared<RiggedModel>(std::move(file.bones), std::move(restPose), std::move(parts), std::move(skin));
  }

  std::shared_ptr<RiggedObject> AssetManager::loadRiggedObject(const std::shared_ptr<Texture2D>& texture,
                                                               const std::shared_ptr<Texture2D>& specularMap,
                                                               const std::shared_ptr<RiggedModel>& riggedModel)
  {
    requireActive("AssetManager::loadRiggedObject");
    requireArgument(texture, "AssetManager::loadRiggedObject", "texture");
    requireArgument(specularMap, "AssetManager::loadRiggedObject", "specularMap");
    requireArgument(riggedModel, "AssetManager::loadRiggedObject", "riggedModel");

    std::vector<std::shared_ptr<RenderObject>> parts;
    parts.reserve(riggedModel->getParts().size() + 1);

    for (const RiggedModel::Part& part : riggedModel->getParts())
    {
      parts.push_back(loadRenderObject(texture, specularMap, part.model));
    }

    if (const std::shared_ptr<const SkinGeometry>& skin = riggedModel->getSkin())
    {
      parts.push_back(loadRenderObject(texture, specularMap, std::make_shared<Model>(m_logicalDevice, skin)));
    }

    return RiggedObject::create(riggedModel, std::move(parts));
  }

  void AssetManager::release(std::shared_ptr<RenderObject> renderObject)
  {
    queueRelease(m_releasedObjects, std::move(renderObject));
  }

  void AssetManager::release(std::shared_ptr<Model> model)
  {
    queueRelease<void>(m_releasedGeometry, std::move(model));
  }

  void AssetManager::release(std::shared_ptr<RiggedModel> riggedModel)
  {
    queueRelease<void>(m_releasedGeometry, std::move(riggedModel));
  }

  void AssetManager::release(std::shared_ptr<RiggedObject> riggedObject)
  {
    queueRelease(m_releasedRigs, std::move(riggedObject));
  }

  void AssetManager::release(std::shared_ptr<Mesh> mesh)
  {
    queueRelease<void>(m_releasedGeometry, std::move(mesh));
  }

  void AssetManager::release(std::shared_ptr<VolumeSurface> surface)
  {
    if (surface)
    {
      surface->cancel();
    }

    queueRelease<void>(m_releasedResources, std::move(surface));
  }

  void AssetManager::release(std::shared_ptr<Texture> texture)
  {
    queueRelease<void>(m_releasedResources, std::move(texture));
  }

  void AssetManager::release(std::shared_ptr<Texture2D> texture)
  {
    queueRelease<void>(m_releasedResources, std::move(texture));
  }

  void AssetManager::updateVolumeSurfaces(const std::span<const VolumeView> views,
                                          const double meshBudgetSeconds)
  {
    if (isShutDown())
    {
      return;
    }

    // Not empty when the last update threw
    m_updatingSurfaces.clear();

    std::erase_if(m_volumeSurfaces, [this](const std::weak_ptr<VolumeSurface>& weak) {
      std::shared_ptr<VolumeSurface> surface = weak.lock();
      const bool expired = !surface;

      if (surface)
      {
        m_updatingSurfaces.push_back(std::move(surface));
      }

      return expired;
    });

    for (const auto& surface : m_updatingSurfaces)
    {
      surface->beginUpdate(views);
    }

    m_volumeMeshPacer.beginFrame(meshBudgetSeconds);

    buildVolumeEditMeshes();

    buildVolumeLoadMeshes();

    for (const auto& surface : m_updatingSurfaces)
    {
      surface->endUpdate();
    }

    m_updatingSurfaces.clear();
  }

  void AssetManager::buildVolumeEditMeshes()
  {
    // Each frame starts at the next surface, so that with more edited surfaces than guaranteed meshes none is left out
    if (m_updatingSurfaces.size() > 1)
    {
      const auto first = static_cast<std::ptrdiff_t>(m_volumeEditTurn++ % m_updatingSurfaces.size());

      std::rotate(m_updatingSurfaces.begin(), m_updatingSurfaces.begin() + first, m_updatingSurfaces.end());
    }

    bool built = true;

    while (built)
    {
      built = false;

      for (const auto& surface : m_updatingSurfaces)
      {
        const std::optional<size_t> bytes = surface->nextEditBytes();

        if (bytes && m_volumeMeshPacer.allows(VolumeMeshPacer::Kind::edit, *bytes))
        {
          surface->buildNextEdit(m_volumeMeshPacer);
          built = true;
        }
      }
    }
  }

  void AssetManager::buildVolumeLoadMeshes()
  {
    constexpr auto kind = VolumeMeshPacer::Kind::firstBuild;

    while (true)
    {
      VolumeSurface* best = nullptr;
      std::pair<float, size_t> next;

      for (const auto& surface : m_updatingSurfaces)
      {
        const auto load = surface->nextLoad();

        if (load && (best == nullptr || load->first < next.first))
        {
          best = surface.get();
          next = *load;
        }
      }

      // With a frame's worth of uploads already waiting, more meshes would only queue up behind them, out of reach of
      // a camera that turns
      const bool backlogged = m_uploadQueue->getPendingBytes() >= m_uploadQueue->getBytesPerFrame();

      if (best == nullptr || (backlogged && m_volumeMeshPacer.hasBuilt(kind)) ||
          !m_volumeMeshPacer.allows(kind, next.second))
      {
        return;
      }

      best->buildNextLoad(m_volumeMeshPacer);
    }
  }

  void AssetManager::setModelLodsEnabled(const bool enabled) const
  {
    if (m_modelLodBuilder)
    {
      m_modelLodBuilder->setEnabled(enabled);
      m_residency->setModelLodsEnabled(enabled);
    }
  }

  void AssetManager::updateLevels(const uint32_t currentFrame,
                                  Profiler& profiler)
  {
    if (isShutDown())
    {
      return;
    }

    {
      const CpuProfileScope residencyScope(profiler, "Asset residency");

      m_residency->update();
    }

    updateTextures(currentFrame);
    m_modelStreamer->update();
    m_modelLodBuilder->update();
  }

  void AssetManager::updateTextures(const uint32_t currentFrame)
  {
    m_textureStreamer->update(m_replacedTextures);

    const uint32_t allSlots = (1u << m_logicalDevice->getMaxFramesInFlight()) - 1;

    for (const std::shared_ptr<Texture2D>& texture : m_replacedTextures)
    {
      for (const std::weak_ptr<Material>& material : texture->getMaterials())
      {
        m_staleMaterials.push_back({ .material = material, .slots = allSlots });
      }
    }

    m_replacedTextures.clear();

    std::erase_if(m_staleMaterials, [currentFrame](StaleMaterial& stale) {
      const std::shared_ptr<Material> material = stale.material.lock();

      if (material)
      {
        material->refreshDescriptorSet(currentFrame);
      }

      stale.slots &= ~(1u << currentFrame);

      return !material || stale.slots == 0;
    });
  }

  void AssetManager::cancelJobs() const
  {
    if (m_modelLodBuilder)
    {
      m_modelLodBuilder->cancel();
    }

    if (m_textureStreamer)
    {
      m_textureStreamer->cancel();
    }

    if (m_modelStreamer)
    {
      m_modelStreamer->cancel();
    }

    if (m_cache)
    {
      m_cache->cancel();
    }
  }

  CacheStatistics AssetManager::getCacheStatistics() const
  {
    return m_cache ? m_cache->getStatistics() : CacheStatistics {};
  }

  void AssetManager::clearCache() const
  {
    if (m_cache)
    {
      m_cache->clear();
    }
  }

  bool AssetManager::destroyReleasedResources()
  {
    if (isShutDown())
    {
      return false;
    }

    // A retired render object leaves its texture and model sole-owned only once the device destroys it, so
    // they are retired by a later call.
    const bool retiredObjects = retireSoleOwned(m_releasedObjects);
    const bool retiredRigs = retireSoleOwned(m_releasedRigs);
    const bool retiredGeometry = retireSoleOwned(m_releasedGeometry);
    const bool retiredResources = retireSoleOwned(m_releasedResources);

    return retiredObjects || retiredRigs || retiredGeometry || retiredResources;
  }

  void AssetManager::retireReleasedGeometry()
  {
    if (!m_holdsReleasedObjects)
    {
      for (const std::shared_ptr<RenderObject>& object : m_releasedObjects)
      {
        if (object.use_count() == 1)
        {
          queueRelease<void>(m_releasedResources, object->getMaterial());
        }
      }

      retireSoleOwned(m_releasedObjects);
    }

    for (const std::shared_ptr<RiggedObject>& rig : m_releasedRigs)
    {
      if (rig.use_count() == 1)
      {
        queueRelease<void>(m_releasedResources, rig->getMaterial());
      }
    }

    retireSoleOwned(m_releasedRigs);
    retireSoleOwned(m_releasedGeometry);
  }

  void AssetManager::destroyVulkanObjects()
  {
    m_logicalDevice->removeMemoryReclaimer(m_residencyReclaimerId);
    m_logicalDevice->removeMemoryReclaimer(m_geometryReclaimerId);

    m_modelLodBuilder.reset();
    m_residency.reset();
    m_textureStreamer.reset();
    m_modelStreamer.reset();
    m_volumeSurfaces.clear();
    m_updatingSurfaces.clear();
    m_materials.clear();
    m_staleMaterials.clear();
    m_fonts.clear();
    m_releasedObjects.clear();
    m_releasedRigs.clear();
    m_releasedGeometry.clear();
    m_releasedResources.clear();
    m_defaultVolumePalette.reset();

    // The pools and the sets in them go; what the application still holds of those is inert
    m_descriptorAllocator->shutdown();
    m_descriptorAllocator.reset();

    m_rayTracingDescriptorSetLayout.clear();
    m_particleSystemDescriptorSetLayout.clear();
    m_smokeSystemDescriptorSetLayout.clear();
    m_fontDescriptorSetLayout.clear();
    m_volumeMaterialDescriptorSetLayout.clear();
    m_materialDescriptorSetLayout.clear();
    m_commandPool.clear();

    m_uploadQueue.reset();
  }

  void AssetManager::registerFont(std::string fontName, std::string fontPath)
  {
    m_fontNames.insert({ std::move(fontName), std::move(fontPath) });
  }

  std::shared_ptr<Font> AssetManager::getFont(const std::string& fontName,
                                              const uint32_t fontSize)
  {
    requireActive("AssetManager::getFont");

    const FontKey key { fontName, fontSize };

    auto font = m_fonts.find(key);

    if (font == m_fonts.end())
    {
      loadFont(fontName, fontSize);

      font = m_fonts.find(key);
    }

    return font->second;
  }

  std::shared_ptr<SmokeSystem> AssetManager::createSmokeSystem(glm::vec3 position,
                                                               uint32_t numParticles)
  {
    requireActive("AssetManager::createSmokeSystem");

    return std::make_shared<SmokeSystem>(
      m_logicalDevice,
      *m_commandPool,
      m_descriptorAllocator,
      *m_smokeSystemDescriptorSetLayout,
      position,
      numParticles
    );
  }

  std::shared_ptr<ParticleSystem> AssetManager::createParticleSystem(const ParticleEmitterDescription& description,
                                                                     const uint32_t seed)
  {
    requireActive("AssetManager::createParticleSystem");

    return std::make_shared<ParticleSystem>(
      m_logicalDevice,
      m_descriptorAllocator,
      *m_particleSystemDescriptorSetLayout,
      description,
      seed
    );
  }

  std::shared_ptr<Cloud> AssetManager::createCloud()
  {
    requireActive("AssetManager::createCloud");

    return std::make_shared<Cloud>(m_logicalDevice, *m_commandPool);
  }

  vk::DescriptorSetLayout AssetManager::getMaterialDescriptorSetLayout() const
  {
    return *m_materialDescriptorSetLayout;
  }

  vk::DescriptorSetLayout AssetManager::getVolumeMaterialDescriptorSetLayout() const
  {
    return *m_volumeMaterialDescriptorSetLayout;
  }

  vk::DescriptorSetLayout AssetManager::getFontDescriptorSetLayout() const
  {
    return *m_fontDescriptorSetLayout;
  }

  vk::DescriptorSetLayout AssetManager::getSmokeSystemDescriptorSetLayout() const
  {
    return *m_smokeSystemDescriptorSetLayout;
  }

  vk::DescriptorSetLayout AssetManager::getParticleSystemDescriptorSetLayout() const
  {
    return *m_particleSystemDescriptorSetLayout;
  }

  vk::DescriptorSetLayout AssetManager::getRayTracingDescriptorSetLayout() const
  {
    return *m_rayTracingDescriptorSetLayout;
  }

  void AssetManager::createDescriptorSetLayouts()
  {
    createMaterialDescriptorSetLayout();

    createVolumeMaterialDescriptorSetLayout();

    createFontDescriptorSetLayout();

    createSmokeSystemDescriptorSetLayout();

    createParticleSystemDescriptorSetLayout();

    createRayTracingDescriptorSetLayout();
  }

  void AssetManager::createMaterialDescriptorSetLayout()
  {
    constexpr vk::DescriptorSetLayoutBinding textureLayout {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    constexpr vk::DescriptorSetLayoutBinding specularLayout {
      .binding = 1,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    constexpr std::array materialBindings {
      textureLayout,
      specularLayout
    };

    const vk::DescriptorSetLayoutCreateInfo materialLayoutCreateInfo {
      .bindingCount = static_cast<uint32_t>(materialBindings.size()),
      .pBindings = materialBindings.data()
    };

    m_materialDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout(materialLayoutCreateInfo);
  }

  void AssetManager::createVolumeMaterialDescriptorSetLayout()
  {
    constexpr std::array bindings {
      vk::DescriptorSetLayoutBinding {
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment
      },
      vk::DescriptorSetLayoutBinding {
        .binding = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment
      },
      vk::DescriptorSetLayoutBinding {
        .binding = 2,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment
      }
    };

    const vk::DescriptorSetLayoutCreateInfo layoutCreateInfo {
      .bindingCount = static_cast<uint32_t>(bindings.size()),
      .pBindings = bindings.data()
    };

    m_volumeMaterialDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout(layoutCreateInfo);
  }

  void AssetManager::createFontDescriptorSetLayout()
  {
    constexpr vk::DescriptorSetLayoutBinding glyphBinding {
      .binding = 0,
      .descriptorType = vk::DescriptorType::eCombinedImageSampler,
      .descriptorCount = 1,
      .stageFlags = vk::ShaderStageFlagBits::eFragment
    };

    constexpr std::array bindings { glyphBinding };

    const vk::DescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo {
      .bindingCount = static_cast<uint32_t>(bindings.size()),
      .pBindings = bindings.data()
    };

    m_fontDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout(descriptorSetLayoutCreateInfo);
  }

  void AssetManager::createSmokeSystemDescriptorSetLayout()
  {
    constexpr std::array smokeBindings {
      vk::DescriptorSetLayoutBinding { // DT
        .binding = 0,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      vk::DescriptorSetLayoutBinding { // Last frame SB
        .binding = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      vk::DescriptorSetLayoutBinding { // Current frame SB
        .binding = 2,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      },
      vk::DescriptorSetLayoutBinding { // Transform
        .binding = 3,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eVertex |
                      vk::ShaderStageFlagBits::eFragment
      },
      vk::DescriptorSetLayoutBinding { // Smoke
        .binding = 4,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute
      }
    };

    const vk::DescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo {
      .bindingCount = static_cast<uint32_t>(smokeBindings.size()),
      .pBindings = smokeBindings.data()
    };

    m_smokeSystemDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout(descriptorSetLayoutCreateInfo);
  }

  void AssetManager::createParticleSystemDescriptorSetLayout()
  {
    // Only the sprite texture is partially bound
    std::array<vk::DescriptorBindingFlags, particleSystemBindings.size()> bindingFlags {};
    bindingFlags[particleSpriteBinding] = vk::DescriptorBindingFlagBits::ePartiallyBound;

    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flagsInfo {
      .bindingCount = static_cast<uint32_t>(bindingFlags.size()),
      .pBindingFlags = bindingFlags.data()
    };

    const vk::DescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo {
      .pNext = &flagsInfo,
      .bindingCount = static_cast<uint32_t>(particleSystemBindings.size()),
      .pBindings = particleSystemBindings.data()
    };

    m_particleSystemDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout(descriptorSetLayoutCreateInfo);
  }

  void AssetManager::createRayTracingDescriptorSetLayout()
  {
    if (!m_logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      return;
    }

    // eCompute on what the ray query shading (shaders/rayTracing/RayQueryShading.glsl) and the traced fog
    // (shaders/post/FogInjectTraced.comp) read
    const std::array rayTracingBindings {
      vk::DescriptorSetLayoutBinding {
        .binding = 0,
        .descriptorType = vk::DescriptorType::eAccelerationStructureKHR,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eRaygenKHR |
                      vk::ShaderStageFlagBits::eClosestHitKHR
      },
      vk::DescriptorSetLayoutBinding {
        .binding = 2,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eRaygenKHR |
                      vk::ShaderStageFlagBits::eClosestHitKHR |
                      vk::ShaderStageFlagBits::eAnyHitKHR
      },
      vk::DescriptorSetLayoutBinding { // Buffer addresses, textures and material values of the traced objects
        .binding = 5,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eClosestHitKHR |
                      vk::ShaderStageFlagBits::eAnyHitKHR
      },
      vk::DescriptorSetLayoutBinding {
        .binding = 6,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eClosestHitKHR
      },
      vk::DescriptorSetLayoutBinding { // The view's sky (VKE_SKY_BINDING in shaders/common/Sky.glsl)
        .binding = 7,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eClosestHitKHR |
                      vk::ShaderStageFlagBits::eMissKHR
      },
      vk::DescriptorSetLayoutBinding { // Vertex and index addresses of the volume surface chunks
        .binding = 8,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eClosestHitKHR
      },
      vk::DescriptorSetLayoutBinding { // Albedo and specular arrays of the traced volume surface palettes
        .binding = 9,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 64,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eClosestHitKHR
      },
      vk::DescriptorSetLayoutBinding { // Vertex addresses and textures of the traced foliage geometries
        .binding = 10,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eClosestHitKHR |
                      vk::ShaderStageFlagBits::eAnyHitKHR
      },
      vk::DescriptorSetLayoutBinding {
        .binding = 11,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = m_logicalDevice->getPhysicalDevice()->getRayTracingTextureCapacity(),
        .stageFlags = vk::ShaderStageFlagBits::eCompute |
                      vk::ShaderStageFlagBits::eClosestHitKHR |
                      vk::ShaderStageFlagBits::eAnyHitKHR
      }
    };

    // The traced images are not here: each view's render target has them in set 2 of the pipeline. Binding 9 is
    // partially bound; binding 11, the last, uses variable descriptor count and partial binding (a
    // variable count binding must be the highest numbered).
    constexpr std::array bindingFlags {
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlags { vk::DescriptorBindingFlagBits::ePartiallyBound },
      vk::DescriptorBindingFlags {},
      vk::DescriptorBindingFlagBits::eVariableDescriptorCount | vk::DescriptorBindingFlagBits::ePartiallyBound
    };

    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flagsInfo {
      .bindingCount = static_cast<uint32_t>(bindingFlags.size()),
      .pBindingFlags = bindingFlags.data()
    };

    const vk::DescriptorSetLayoutCreateInfo descriptorSetLayoutCreateInfo {
      .pNext = &flagsInfo,
      .bindingCount = static_cast<uint32_t>(rayTracingBindings.size()),
      .pBindings = rayTracingBindings.data()
    };

    m_rayTracingDescriptorSetLayout = m_logicalDevice->createDescriptorSetLayout(descriptorSetLayoutCreateInfo);
  }

  void AssetManager::loadFont(const std::string& fontName,
                              const uint32_t fontSize)
  {
    const auto fontPath = m_fontNames.find(fontName);

    if (fontPath == m_fontNames.end())
    {
      throw std::runtime_error("Font not found: " + fontName);
    }

    auto font = std::make_shared<Font>(
      m_logicalDevice,
      fontPath->second,
      fontSize,
      *m_commandPool,
      m_descriptorAllocator,
      *m_fontDescriptorSetLayout
    );

    m_fonts.emplace(FontKey{ fontName, fontSize }, std::move(font));
  }

  void AssetManager::createCommandPool()
  {
    const vk::CommandPoolCreateInfo poolInfo {
      .queueFamilyIndex = m_logicalDevice->getPhysicalDevice()->getQueueFamilies().graphicsFamily.value()
    };

    m_commandPool = m_logicalDevice->createCommandPool(poolInfo);
  }

  template <typename T>
  void AssetManager::queueRelease(std::vector<std::shared_ptr<T>>& queue,
                                  std::shared_ptr<T> resource) const
  {
    // After shutdown the resource is simply dropped: it has nothing left to destroy
    if (!resource || isShutDown())
    {
      return;
    }

    const auto alreadyQueued = std::ranges::any_of(queue, [&resource](const std::shared_ptr<T>& queued) {
      return !queued.owner_before(resource) && !resource.owner_before(queued);
    });

    if (!alreadyQueued)
    {
      queue.push_back(std::move(resource));
    }
  }

  template <typename T>
  bool AssetManager::retireSoleOwned(std::vector<std::shared_ptr<T>>& queue) const
  {
    const auto firstSoleOwned = std::stable_partition(queue.begin(), queue.end(), [](const std::shared_ptr<T>& resource) {
      return resource.use_count() != 1;
    });

    const bool retiredAny = firstSoleOwned != queue.end();

    for (auto it = firstSoleOwned; it != queue.end(); ++it)
    {
      m_logicalDevice->retire(std::move(*it));
    }

    queue.erase(firstSoleOwned, queue.end());

    return retiredAny;
  }

  std::shared_ptr<Material> AssetManager::getMaterial(const std::shared_ptr<Texture2D>& texture,
                                                      const std::shared_ptr<Texture2D>& specularMap)
  {
    const std::pair<const Texture*, const Texture*> key { texture.get(), specularMap.get() };

    // A live material keeps its textures alive, so a key can only be reused for other textures once its entry has expired.
    auto& cached = m_materials[key];

    if (auto material = cached.lock())
    {
      return material;
    }

    auto material = std::make_shared<Material>(m_logicalDevice, m_descriptorAllocator, *m_materialDescriptorSetLayout,
                                               texture, specularMap);
    cached = material;

    texture->addMaterial(material);
    specularMap->addMaterial(material);

    if (m_materials.size() >= m_materialPruneThreshold)
    {
      std::erase_if(m_materials, [](const auto& entry) {
        return entry.second.expired();
      });

      m_materialPruneThreshold = std::max<size_t>(64, m_materials.size() * 2);
    }

    return material;
  }

} // namespace vke
