#ifndef VKE_ASSETMANAGER_H
#define VKE_ASSETMANAGER_H

#include "particleSystems/SmokeCapacity.h"
#include "textures/TextureCompression.h"
#include "volume/VolumeLoading.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/vec3.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vke {

  struct CacheStatistics;
  class Cloud;
  class DerivedDataCache;
  class DescriptorAllocator;
  class Font;
  class JobPool;
  class LogicalDevice;
  class MipChain;
  class Material;
  struct MeshCreateInfo;
  class Mesh;
  class Model;
  struct ModelFile;
  class ModelLodBuilder;
  struct ModelResidencyState;
  class ModelStreamer;
  class RenderObject;
  class RiggedModel;
  struct RiggedModelFile;
  class RiggedObject;
  struct ParticleEmitterDescription;
  class ParticleSystem;
  class Profiler;
  class ResidencyManager;
  struct ResidencySettings;
  struct ResidencyStatistics;
  class SmokeSystem;
  class Texture;
  class Texture2D;
  enum class TextureContent : uint8_t;
  enum class TextureResidency : uint8_t;
  struct TextureResidencyState;
  class TextureStreamer;
  class UploadQueue;
  class VolumePalette;
  class VolumeSource;
  class VolumeSurface;
  struct VolumeSurfaceDescription;

  struct FontKey {
    std::string name;
    uint32_t size;

    bool operator==(const FontKey& other) const
    {
      return name == other.name && size == other.size;
    }
  };

  struct FontKeyHash {
    std::size_t operator()(const FontKey& key) const
    {
      const std::size_t h1 = std::hash<std::string>{}(key.name);
      const std::size_t h2 = std::hash<uint32_t>{}(key.size);

      return h1 ^ (h2 << 1);
    }
  };

  // After shutdown() it is inert: every call that loads or creates a resource throws std::logic_error, releasing is
  // a no-op, and the layout getters return null handles. What it created is shut down with it (see DeviceObject).
  // A null pointer argument throws std::invalid_argument, except to release().
  class AssetManager final : public DeviceObject {
  public:
    // Without a cache everything is made from the asset files each time
    AssetManager(std::shared_ptr<LogicalDevice> logicalDevice,
                 std::shared_ptr<UploadQueue> uploadQueue,
                 const std::shared_ptr<JobPool>& jobPool,
                 std::shared_ptr<DerivedDataCache> cache,
                 const ResidencySettings& residency,
                 TextureCompression textureCompression);

    ~AssetManager() override;

    // Loads every mip level before it returns, but for those over setMaxTextureDimension and, when device memory is
    // nearly at its budget, those that do not fit: the engine adds what draws need later (setTextureResidencyEnabled).
    // Throws std::runtime_error with the path and reason if the file cannot be read or decoded, or if the image is
    // larger than the device allows. In the coarser levels of an image with varying alpha each texel's color counts by
    // its alpha, as coverage; a file that keeps something else there, such as a roughness beside a specular color,
    // should be split. With EngineConfig::Assets::textureCompression it is compressed, images shown through ImGui
    // included, which can also tint a gray map slightly. Load data (normals, masks, packed channels) as
    // TextureContent::data, which does neither.
    [[nodiscard]] std::shared_ptr<Texture2D> loadTexture(const char* path,
                                                         bool repeat = true);

    // The same with a choice of the levels that are there at first. The engine adds the others when something drawn needs
    // them, or setResidentMips does.
    [[nodiscard]] std::shared_ptr<Texture2D> loadTexture(const char* path,
                                                         bool repeat,
                                                         TextureResidency residency);

    // The same with what the texture holds; the others load colors. TextureContent is in Texture2D.h.
    [[nodiscard]] std::shared_ptr<Texture2D> loadTexture(const char* path,
                                                         bool repeat,
                                                         TextureResidency residency,
                                                         TextureContent content);

    // Has the GPU hold only the coarsest mipLevels levels of the texture's Texture2D::getMipLevels(), at least its
    // floor and within setMaxTextureDimension: fewer free the memory of the rest, and more are read from the file again
    // on the job pool. Never waits; the texture is drawn as it was until the change is complete, some frames later, and
    // stays so if it fails. Texture2D::getResidentMipsStatus says how it stands. More levels fail at once when the file
    // cannot be read or there is no memory, and are not tried again; fewer wait until there is. Asking again while a
    // change is under way is cheap and does not start it over. From then on the engine leaves the texture's levels to the
    // application, until unpinTexture, pinTexture or preloadTexture. Nothing needs to call this for a scene to look
    // right.
    void setResidentMips(const std::shared_ptr<Texture2D>& texture,
                         uint32_t mipLevels);

    // Whether a change of the texture's levels is still under way (ResidentMipsStatus::changing)
    [[nodiscard]] bool isChangingResidentMips(const std::shared_ptr<Texture2D>& texture) const;

    // Begins to load the coarsest mipLevels levels of the texture, all by default, before anything draws it. For the next
    // 600 frames they count as drawn in a view, whatever else is drawn of it: like all that is, they give way only when
    // the scene does not fit in the memory budget. Returns false, having changed nothing, when they do not fit beside all
    // that is there. Never waits: Texture2D::getResidentMipsStatus says how it stands. Ends setResidentMips, not
    // pinTexture.
    [[nodiscard]] bool preloadTexture(const std::shared_ptr<Texture2D>& texture,
                                      uint32_t mipLevels = std::numeric_limits<uint32_t>::max());

    // Keeps the engine from taking levels away from the texture, whatever else needs the memory. It still gains those it
    // is drawn with. Pinned textures count in the budget, so the others have less.
    void pinTexture(const std::shared_ptr<Texture2D>& texture);

    // Leaves the texture's levels to the engine again, after pinTexture and setResidentMips
    void unpinTexture(const std::shared_ptr<Texture2D>& texture);

    // TextureResidencyState is in components/assets/residency/ResidencyManager.h
    [[nodiscard]] TextureResidencyState getTextureResidency(const std::shared_ptr<Texture2D>& texture) const;

    // The mip levels the GPU holds of the texture, copied back from it as they are stored there. For tests and tools,
    // as it waits for the GPU. Between frames only. MipChain is in components/assets/textures/MipChain.h.
    [[nodiscard]] MipChain readTexture(const std::shared_ptr<Texture2D>& texture) const;

    // Whether the engine decides how many mip levels each texture has, and which levels of detail each model: it takes
    // levels nothing shows away when device memory is nearly at its budget (EngineConfig::Memory), and adds those that are
    // drawn. Turned off, both keep what they have, and loading loads all levels whatever the budget. See
    // docs/architecture/resources.md, Texture residency and Geometry residency.
    void setTextureResidencyEnabled(bool enabled);

    [[nodiscard]] bool isTextureResidencyEnabled() const;

    // The largest side of a mip level that loadTexture's textures have, 0 (the default) for no limit. Finer ones are
    // neither uploaded nor kept, nor read when the derived data cache has the texture. Textures loaded before lose them,
    // or get them back when drawn, over the next frames. At least the levels of up to 64 texels stay. What the engine
    // loads itself is not limited: the palettes of volume surfaces, the leaves of the foliage, cube maps and fonts.
    void setMaxTextureDimension(uint32_t maxTextureDimension);

    [[nodiscard]] uint32_t getMaxTextureDimension() const;

    // How loadTexture's textures are stored: EngineConfig::Assets::textureCompression, or none where the device cannot
    // sample compressed ones (GpuCapabilities::textureCompression). ResidencyStatistics::awaitingCompression says how
    // many are still to be compressed, and TextureResidencyState::compressed whether one is.
    [[nodiscard]] TextureCompression getTextureCompression() const;

    // Engine side: the engine's pool, for work a frame splits; null once the engine has let go of it. Do not keep it, as
    // the engine destroys the pool before the device.
    [[nodiscard]] std::shared_ptr<JobPool> getJobPool() const;

    // Begins to load the model's levels of detail from finest on (0, the default, is the model itself) before anything
    // draws it, as preloadTexture does for a texture. True for a model that has all of them already or none to lose.
    // Model::getResidentLevelsStatus says how it stands.
    [[nodiscard]] bool preloadModel(const std::shared_ptr<Model>& model,
                                    uint32_t finest = 0);

    // Keeps the engine from taking levels away from the model, whatever else needs the memory. It still gains those it is
    // drawn with. Without levels of detail (Renderer3D::setLevelOfDetail) no model loses any.
    void pinModel(const std::shared_ptr<Model>& model);

    void unpinModel(const std::shared_ptr<Model>& model);

    // ModelResidencyState is in components/assets/residency/ResidencyManager.h
    [[nodiscard]] ModelResidencyState getModelResidency(const std::shared_ptr<Model>& model) const;

    // The finest level of detail the GPU holds of any model, 0 (the default) for the model itself and each further level
    // about half as many triangles: less detail for less memory. A model keeps at least its coarsest level, and those too
    // small for levels stay whole. loadModel makes the levels before it returns then, or reads them from the derived data
    // cache. Models loaded before lose what is finer, or get it back when drawn, over the next frames once they have
    // levels of detail. The CPU's copy of a model (Model::getVertices) is not limited.
    void setFinestModelLod(uint32_t level);

    [[nodiscard]] uint32_t getFinestModelLod() const;

    // Called by the renderer in each frame that draws objects: whether to note what they need of their textures and
    // models (Texture::getDemand, Model::getDemand)
    [[nodiscard]] bool beginDemand();

    // Called by the renderer after that: how many objects got a coarser level of detail than was chosen for them
    void noteCoarserObjects(uint32_t count);

    // Of the last updateLevels
    [[nodiscard]] ResidencyStatistics getResidencyStatistics() const;

    // Throws std::runtime_error with the path and reason if the file cannot be read or has nothing to draw. When device
    // memory is nearly at its budget, only the levels of detail that fit are uploaded, and textures and other models may
    // give up levels before it returns; all get back what they show once they are drawn (setTextureResidencyEnabled).
    [[nodiscard]] std::shared_ptr<Model> loadModel(const char* path,
                                                   glm::vec3 rotation = { 0, 0, 0 });

    // The part of loadModel that reads the file, for an application that loads many models at once: it uses nothing
    // of the engine, so it runs on any thread, several at a time. Throws what loadModel throws for the file.
    [[nodiscard]] static ModelFile readModelFile(const char* path,
                                                 glm::vec3 rotation = { 0, 0, 0 });

    // The rest of loadModel, for a file readModelFile read. Throws std::invalid_argument for one without
    // geometry, or with geometry createModel would refuse.
    [[nodiscard]] std::shared_ptr<Model> loadModel(ModelFile file);

    // Builds the same buffers and BLAS as loadModel from triangle data in memory. The data is copied, so the spans
    // need not outlive the call. Throws std::invalid_argument on empty input, an index count that is not a multiple
    // of three or an out-of-range index. Release it with release(std::shared_ptr<Model>) like any model.
    [[nodiscard]] std::shared_ptr<Model> createModel(std::span<const Vertex> vertices,
                                                     std::span<const uint32_t> indices);

    // A lightweight mesh uploaded through the upload queue (see UploadQueue). Never waits on the GPU or builds on the
    // frame's queue, so it may be called at any point in the frame. The copies are recorded at the start of the next
    // offscreen pass, within the per-frame upload budget, and the mesh is ready (Mesh::isReady) from the frame after;
    // drawing it before that is skipped. The data is copied. Throws std::invalid_argument on invalid input (see Mesh).
    // Release it with release(std::shared_ptr<Mesh>).
    [[nodiscard]] std::shared_ptr<Mesh> createMesh(const MeshCreateInfo& createInfo);

    // The zero surface of a signed distance field the application owns (see VolumeSource), chunked, extracted on the job
    // pool and drawn with Renderer3D::renderVolumeSurface. Schedules every chunk, so the surface appears over the
    // following frames. Throws std::invalid_argument on a null source, a cell size that is not finite and positive, an
    // invalid chunk size or bounds, or sample bounds that do not contain the bounds. Release it with
    // release(std::shared_ptr<VolumeSurface>).
    [[nodiscard]] std::shared_ptr<VolumeSurface> createVolumeSurface(const VolumeSurfaceDescription& description,
                                                                     std::shared_ptr<const VolumeSource> source);

    [[nodiscard]] std::shared_ptr<RenderObject> loadRenderObject(const std::shared_ptr<Texture2D>& texture,
                                                                 const std::shared_ptr<Texture2D>& specularMap,
                                                                 const std::shared_ptr<Model>& model);

    // Uploads each part of a file readRiggedModelFile read as a model of its own, with its levels of detail and
    // streaming as any model's, and its skin, which has neither. Throws std::invalid_argument for a rig without bones,
    // one without parts and skin, with more than maxRigBones bones, a parent that is not below its bone, a rest that
    // is not finite, a part of no bone or of another part's, or a part or skin without geometry createModel would
    // take; and for a skin that requireRig (RigPose.h) refuses, as for vertices of joints it does not have. The parts'
    // bounds and texture density are taken as they are, so whoever changes a part's geometry measures it again
    // (measureModelGeometry). Nor can such a part be read from the file again, or one whose bone a changed rest
    // mirrors: once the CPU let go of it and the derived data cache lost it, its levels stay as they are
    // (ResidentLevelsStatus::sourceFailed).
    // The file's warnings are said on std::cerr: clear them first to handle them some other way.
    [[nodiscard]] std::shared_ptr<RiggedModel> loadRiggedModel(RiggedModelFile file);

    // The model in its rest pose, at the origin
    [[nodiscard]] std::shared_ptr<RiggedObject> loadRiggedObject(const std::shared_ptr<Texture2D>& texture,
                                                                 const std::shared_ptr<Texture2D>& specularMap,
                                                                 const std::shared_ptr<RiggedModel>& riggedModel);

    // Hands over the caller's reference. Nothing is destroyed here, so this is safe at any point in the frame: the
    // resource is destroyed after the last frame that could use it has finished on the GPU, once nothing else holds
    // it (a render object keeps its texture and model alive). Handles taken from it, such as an ImTextureID from
    // getImGuiTexture(), must not be used after the frame it is released in. Releasing null does nothing, like delete.
    void release(std::shared_ptr<RenderObject> renderObject);

    void release(std::shared_ptr<Model> model);

    // The models of its parts go with it
    void release(std::shared_ptr<RiggedModel> riggedModel);

    void release(std::shared_ptr<RiggedObject> riggedObject);

    void release(std::shared_ptr<Mesh> mesh);

    // Stops the surface's work first, then retires it like the others.
    void release(std::shared_ptr<VolumeSurface> surface);

    void release(std::shared_ptr<Texture> texture);

    void release(std::shared_ptr<Texture2D> texture);

    // Called by the engine once per frame, right after the upload queue marks the previous frame's meshes ready, so
    // those can swap in this frame: takes finished chunk extractions, spends meshBudgetSeconds creating meshes for all
    // volume surfaces together (the views order the first build, see VolumeMeshPacer for the budget) and shows what is
    // ready.
    void updateVolumeSurfaces(std::span<const VolumeView> views,
                              double meshBudgetSeconds);

    // Called by the engine once per frame, after updateVolumeSurfaces and before anything is recorded: decides which
    // textures and models gain and lose levels (ResidencyManager), carries that on (TextureStreamer, ModelStreamer), points
    // the frame's material sets at the images textures have now, and gives models their levels of detail, which are made on
    // the job pool (ModelLodBuilder).
    void updateLevels(uint32_t currentFrame,
                      Profiler& profiler);

    // Whether models get levels of detail; off until Renderer3D::setLevelOfDetail says so. Models loaded while it was off
    // get theirs once it is on.
    void setModelLodsEnabled(bool enabled) const;

    // Called by the engine before it waits for the job pool's running jobs: makes them return at their next step, before
    // decoding an image or making a level.
    void cancelJobs() const;

    // What the derived data cache (EngineConfig::Assets::Cache) did so far; all zero without one. At any time, after
    // shutdown() too. CacheStatistics is in components/assets/cache/DerivedDataCache.h.
    [[nodiscard]] CacheStatistics getCacheStatistics() const;

    // Deletes all that the derived data cache keeps on disk, on a worker: CacheStatistics::busy says when that is done.
    // Nothing stored before is used from now on, and what is loaded after this is stored again. Textures and models that
    // are loaded stay as they are. Does nothing without a cache and after shutdown().
    void clearCache() const;

    // Called by the engine at the end of each frame and before teardown. Hands every released resource nothing
    // else holds to the logical device's deferred destruction; returns whether it handed over any. Not for the
    // application: between Renderer3D::renderObjects and render() it would hand over objects the frame draws.
    bool destroyReleasedResources();

    // Called when device memory runs out between frames, when a scene released since the last one still waits for the
    // end of the next: hands over the render objects, rigged ones too, models and meshes now. Textures wait, as ImGui
    // may draw them in the coming frame, those of the render objects included.
    void retireReleasedGeometry();

    // Called by the renderer: true while its draw list names objects it does not own (Renderer3D::renderObjects), when
    // retireReleasedGeometry leaves the released render objects alone
    void holdReleasedObjects(const bool holds) { m_holdsReleasedObjects = holds; }

    void registerFont(std::string fontName,
                      std::string fontPath);

    // Throws std::runtime_error naming an unregistered font, or with the file's path and reason if a font cannot be
    // built from it at this size.
    [[nodiscard]] std::shared_ptr<Font> getFont(const std::string& fontName,
                                                uint32_t fontSize);

    // numParticles must be at least 1 and fit the device's maxStorageBufferRange and maxMemoryAllocationSize (32 bytes
    // a particle) and maxComputeWorkGroupCount (256 particles a group), or it throws std::invalid_argument. The default
    // fits the smallest limits Vulkan guarantees.
    [[nodiscard]] std::shared_ptr<SmokeSystem> createSmokeSystem(glm::vec3 position = glm::vec3(0.0f),
                                                                 uint32_t numParticles = SMOKE_DEFAULT_PARTICLES);

    // Validates the description (std::invalid_argument listing every problem) and creates a particle system that
    // emits as it says. seed makes its random numbers repeat; see ParticleSystem.
    [[nodiscard]] std::shared_ptr<ParticleSystem> createParticleSystem(const ParticleEmitterDescription& description,
                                                                       uint32_t seed = 0);

    // The material set (set 1 of the object pipelines): a texture at binding 0 and a specular map at binding 1.
    [[nodiscard]] vk::DescriptorSetLayout getMaterialDescriptorSetLayout() const;

    // The volume surface palette set (set 1 of the volume surface pipeline): the albedo array at binding 0, the specular
    // array at binding 1 and the palette uniform block at binding 2.
    [[nodiscard]] vk::DescriptorSetLayout getVolumeMaterialDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getFontDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getSmokeSystemDescriptorSetLayout() const;

    // A particle system's set (set 0 of the particle pipeline): its parameters at binding 0, the input particles at 1,
    // the output particles at 2 and the alive counter at 3.
    [[nodiscard]] vk::DescriptorSetLayout getParticleSystemDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getRayTracingDescriptorSetLayout() const;

    [[nodiscard]] std::shared_ptr<Cloud> createCloud();

  protected:
    void destroyVulkanObjects() override;

  private:
    std::shared_ptr<UploadQueue> m_uploadQueue;

    // Weak, so surfaces never keep the pool alive past the engine
    std::weak_ptr<JobPool> m_jobPool;

    TextureCompression m_textureCompression;

    // Null when it is off
    std::shared_ptr<DerivedDataCache> m_cache;

    std::vector<std::weak_ptr<VolumeSurface>> m_volumeSurfaces;

    VolumeMeshPacer m_volumeMeshPacer;

    // The updates so far, which decide the surface whose edits come first
    size_t m_volumeEditTurn = 0;

    // The surfaces being updated; scratch reused every frame
    std::vector<std::shared_ptr<VolumeSurface>> m_updatingSurfaces;

    // Edits first, taking the surfaces in turn
    void buildVolumeEditMeshes();

    // Then the first builds, the chunk ranked first of all surfaces each time
    void buildVolumeLoadMeshes();

    std::unique_ptr<ModelLodBuilder> m_modelLodBuilder;

    std::unique_ptr<TextureStreamer> m_textureStreamer;

    std::unique_ptr<ModelStreamer> m_modelStreamer;

    // Uses the streamers
    std::unique_ptr<ResidencyManager> m_residency;

    // A material of a texture that has another image, and a bit for each frame slot whose set may hold the last one
    struct StaleMaterial {
      std::weak_ptr<Material> material;
      uint32_t slots = 0;
    };

    std::vector<StaleMaterial> m_staleMaterials;

    // Of the frame being updated; scratch reused every frame
    std::vector<std::shared_ptr<Texture2D>> m_replacedTextures;

    void updateTextures(uint32_t currentFrame);

    void addModel(const std::shared_ptr<Model>& model);

    vk::raii::CommandPool m_commandPool { nullptr };

    std::shared_ptr<DescriptorAllocator> m_descriptorAllocator;

    vk::raii::DescriptorSetLayout m_materialDescriptorSetLayout = nullptr;

    vk::raii::DescriptorSetLayout m_volumeMaterialDescriptorSetLayout = nullptr;

    // Built on the first volume surface and shared by all of them
    std::shared_ptr<VolumePalette> m_defaultVolumePalette;

    vk::raii::DescriptorSetLayout m_fontDescriptorSetLayout = nullptr;

    vk::raii::DescriptorSetLayout m_smokeSystemDescriptorSetLayout = nullptr;

    vk::raii::DescriptorSetLayout m_particleSystemDescriptorSetLayout = nullptr;

    vk::raii::DescriptorSetLayout m_rayTracingDescriptorSetLayout = nullptr;

    std::unordered_map<std::string, std::string> m_fontNames;
    std::unordered_map<FontKey, std::shared_ptr<Font>, FontKeyHash> m_fonts;

    // Released resources that something else may still hold, the render objects and geometry (models and meshes) apart
    // for retireReleasedGeometry
    std::vector<std::shared_ptr<RenderObject>> m_releasedObjects;
    bool m_holdsReleasedObjects = false;
    // The renderer takes a share of one it draws, so these need no holding back
    std::vector<std::shared_ptr<RiggedObject>> m_releasedRigs;
    std::vector<std::shared_ptr<void>> m_releasedGeometry;
    std::vector<std::shared_ptr<void>> m_releasedResources;

    uint64_t m_geometryReclaimerId = 0;
    uint64_t m_residencyReclaimerId = 0;

    // Materials by texture and specular map, so render objects with the same textures share one. Weak, so a material
    // lives as long as a render object uses it; expired entries are pruned as the map grows.
    std::map<std::pair<const Texture*, const Texture*>, std::weak_ptr<Material>> m_materials;
    size_t m_materialPruneThreshold = 64;

    void createDescriptorSetLayouts();

    void createMaterialDescriptorSetLayout();

    void createVolumeMaterialDescriptorSetLayout();

    void createFontDescriptorSetLayout();

    void createSmokeSystemDescriptorSetLayout();

    void createParticleSystemDescriptorSetLayout();

    void createRayTracingDescriptorSetLayout();

    void loadFont(const std::string& fontName,
                  uint32_t fontSize);

    void createCommandPool();

    template <typename T>
    void queueRelease(std::vector<std::shared_ptr<T>>& queue,
                      std::shared_ptr<T> resource) const;

    // Retires the resources of the queue nothing else holds; returns whether there were any
    template <typename T>
    bool retireSoleOwned(std::vector<std::shared_ptr<T>>& queue) const;

    [[nodiscard]] std::shared_ptr<Material> getMaterial(const std::shared_ptr<Texture2D>& texture,
                                                        const std::shared_ptr<Texture2D>& specularMap);
  };

} // namespace vke

#endif //VKE_ASSETMANAGER_H
