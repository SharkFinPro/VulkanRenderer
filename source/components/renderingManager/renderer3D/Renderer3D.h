#ifndef VULKANPROJECT_RENDERER3D_H
#define VULKANPROJECT_RENDERER3D_H

#include "DrawOrder.h"
#include "DrawRun.h"
#include "RayTracer.h"
#include "PickResult.h"
#include "RayViewClasses.h"
#include "TracedSummary.h"
#include "ObjectBatch.h"
#include "ObjectSubmission.h"
#include "PipelineParameters.h"
#include "SubmittedObjects.h"
#include "TracedInputs.h"
#include "RayQueryShading.h"
#include "KeptShadowLists.h"
#include "SlotBlocks.h"
#include "SlotChanges.h"
#include "SlotDemand.h"
#include "SlotLevels.h"
#include "SlotVisits.h"
#include "components/assets/particleSystems/ParticleSystemSubmission.h"
#include "components/lighting/lights/DirectionalShadow.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "components/pipelines/implementations/vertexInputs/LineInstance.h"
#include "components/renderingManager/ViewMask.h"
#include "DebugShapes.h"
#include "foliage/Swordfern.h"
#include "skinning/RigVisibility.h"
#include "skinning/SkinningPass.h"
#include "skinning/SkinTracer.h"
#include "components/renderingManager/LevelOfDetail.h"
#include "components/renderingManager/PoseUpdateRate.h"
#include "utilities/Bounds.h"
#include "utilities/Frustum.h"
#include "utilities/LodSelection.h"
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vke {
  class Cloud;

  class AssetManager;
  class CommandBuffer;
  class DescriptorSet;
  class Frustum;
  class LightingManager;
  class LogicalDevice;
  class Material;
  class Mesh;
  class Model;
  class MousePicker;
  struct ObjectData;
  class ObjectTable;
  class PipelineManager;
  struct RenderInfo;
  class RenderObject;
  class RiggedObject;
  class SmokeSystem;
  class Texture3D;
  class TextureCubemap;
  class UniformBuffer;
  class VolumeSurface;

  // How many of the displayed chunks of the submitted volume surfaces the main pass drew
  struct VolumeChunkCounts {
    uint32_t drawn = 0;
    uint32_t total = 0;
  };

  // How a debug shape's lines look; the fields mean what they do for renderLine.
  struct DebugStyle {
    glm::vec4 color = { 0.0f, 1.0f, 0.0f, 1.0f };
    float width = 1.0f;
    float lifetimeSeconds = 0.0f;
    DebugDepth depth = DebugDepth::tested;
    // The views that draw the lines
    ViewMask viewMask;
  };

  // After shutdown() it is inert: submitting anything to render throws std::logic_error.
  // Submitting null throws std::invalid_argument unless the call says what null means.
  class Renderer3D final : public DeviceObject {
  public:
    // The mask holds a color's index plus one in 8 bits
    static constexpr uint32_t s_maxOutlineColors = 255;

    Renderer3D(std::shared_ptr<LogicalDevice> logicalDevice,
               std::shared_ptr<AssetManager> assetManager);

    // Writes the frame's object table (one entry per render submission, then one per outline, then one per volume surface
    // submission and outline) and the draw slots of every pass's sorted draw list, which every pass that draws render
    // objects reads through the scene descriptor set, and what the frame's draws share: the outline colors, the lines and
    // the smoke simulation. views holds each rendered view's camera, in the order they are drawn. The point and spot
    // light shadow lists are shared; each view has its own lists, culled against its camera, and its own fit of the
    // directional lights' cascades with their lists, and the picking lists are built once against the view at pickingView.
    // The lists are culled against the view they are drawn from (see the member comments), so the lights must already be
    // submitted. A view's lists, and the picking lists, leave out the submissions whose view mask does not include the
    // view; the shadow lists and the TLAS's light bits go by each light's mask (shadowsLight).
    // Everything is written before the first pass records, since the buffers must not be replaced afterwards. Call once
    // per frame, after the frame's command buffer slot is known to be free and before the first pass that draws objects.
    // views is not empty. When rayTraced (which shadows with rays, the fog too) no view has a cascade fitted or a
    // cascade list built, so the directional lights read as having no map.
    void updateSceneData(std::span<const RenderInfo> views,
                         size_t pickingView,
                         const std::shared_ptr<LightingManager>& lightingManager,
                         const std::shared_ptr<PipelineManager>& pipelineManager,
                         bool rayTraced);

    // Records the uniforms that depend on the view into its command buffer: the scene camera, the lighting camera
    // position, the directional lights (with the view's cascades), the foliage view projection, the smoke transforms and,
    // when rayTracing, the ray tracing camera, and then sorts the alpha blended particle systems the view draws for its
    // camera. viewIndex is the view's place in updateSceneData's views. Every view
    // of a frame shares the frame's buffers, so they are written by commands, between a barrier that waits for the earlier
    // views' reads and one that makes the writes visible. Call once per view, outside a render pass, before its passes.
    // The cameras take the view's jitter (RenderInfo::getJitteredProjectionMatrix), except the scene camera of a view
    // whose picking pass follows (picking, with picking active): that pass reads it unjittered, and
    // recordJitteredSceneCamera writes it after the pass.
    void recordViewUniforms(const RenderInfo& viewInfo,
                            const std::shared_ptr<LightingManager>& lightingManager,
                            const std::shared_ptr<PipelineManager>& pipelineManager,
                            size_t viewIndex,
                            bool rayTracing,
                            bool picking) const;

    // Rewrites the scene camera with the view's jitter, behind a barrier after every read and write of the earlier one
    // and before the passes that read this one. Outside a render pass, after the picking pass of a view that
    // recordViewUniforms was told picks.
    void recordJitteredSceneCamera(const RenderInfo& viewInfo) const;

    // The velocity pass of the view at viewIndex, inside a pass over the view's VelocityTarget: the opaque geometry
    // of the view's own lists (the scene pass's, culled and sorted once) through the velocity pipelines, and the
    // foliage, less what the view's G-buffer holds (gbufferPipelineFor), which renderGBuffer draws. Particles, smoke,
    // lines, the grid, outlines, 2D and the sky are not drawn, nor are the crosses and snake pipelines, so their pixels
    // keep the cleared velocity and depth. Only for a view whose RenderInfo::velocity was set when updateSceneData and
    // recordViewUniforms ran.
    void renderVelocity(const RenderInfo* renderInfo,
                        const std::shared_ptr<PipelineManager>& pipelineManager,
                        size_t viewIndex) const;

    // The G-buffer pass of the view at viewIndex, inside a pass over the view's GBufferTarget, before the scene pass
    // and renderVelocity: what gbufferPipelineFor names of the same lists. Only for a view whose RenderInfo::gbuffer
    // was set.
    void renderGBuffer(const RenderInfo* renderInfo,
                       const std::shared_ptr<PipelineManager>& pipelineManager,
                       size_t viewIndex) const;

    // Poses the skinned rigs of the frame's submissions, once, before any pass that draws them
    void recordSkinning(const CommandBuffer& commandBuffer,
                        const PipelineManager& pipelineManager,
                        uint32_t currentFrame) const;

    // At the start of each frame: what an earlier one recorded and never submitted is lost
    void beginFrame() const;

    // Once the frame's offscreen command buffer is submitted. What was recorded into one that never is, as in a frame
    // that was abandoned, is recorded again.
    void submitted() const;

    // Draws the point and spot light lists updateSceneData built, once per frame
    void renderShadowMaps(const std::shared_ptr<LightingManager>& lightingManager,
                          const std::shared_ptr<CommandBuffer>& commandBuffer,
                          const std::shared_ptr<PipelineManager>& pipelineManager,
                          uint32_t currentFrame) const;

    // Whether the view has a directional light with a shadow map to draw
    [[nodiscard]] bool hasDirectionalShadowMaps(size_t viewIndex) const;

    // Draws the directional light cascades fitted to the view, from the view's lists, into the lights' maps; once per
    // raster view, after its recordViewUniforms and before the passes that sample the maps
    void renderDirectionalShadowMaps(const std::shared_ptr<LightingManager>& lightingManager,
                                     const std::shared_ptr<CommandBuffer>& commandBuffer,
                                     const std::shared_ptr<PipelineManager>& pipelineManager,
                                     size_t viewIndex,
                                     uint32_t currentFrame) const;

    // Whether this frame has a picking pass to draw: false in on-request mode with no request active.
    [[nodiscard]] bool isMousePickingActive() const;

    // For a frame without a picking pass: keeps MousePicker::canMousePick current.
    void updateMousePickingHover() const;

    void renderMousePicking(const RenderInfo* renderInfo,
                            const std::shared_ptr<PipelineManager>& pipelineManager) const;

    // Records the one-pixel picking readback into the frame's command buffer, after the picking pass.
    void recordMousePickingReadback(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                    vk::Image image,
                                    uint32_t currentFrame) const;

    // Reads the result of the frame that last used this frame-in-flight slot; call once it is known to be complete.
    void resolveMousePicking(uint32_t currentFrame) const;

    [[nodiscard]] bool hasOutlines() const;

    // Draws the objects submitted with renderOutline into the mask the outline composite reads, one value per color, from
    // the lists of the view at viewIndex in updateSceneData's views.
    void renderOutlineMask(const RenderInfo* renderInfo,
                           const std::shared_ptr<PipelineManager>& pipelineManager,
                           size_t viewIndex) const;

    // Draws the outlines around the masked objects, in the scene pass.
    void renderOutlines(const RenderInfo* renderInfo,
                        const std::shared_ptr<PipelineManager>& pipelineManager,
                        vk::DescriptorSet maskDescriptorSet) const;

    // Fills the scene pass with the sky the ray tracer's miss shader shows. Call first in the scene pass.
    void renderSky(const RenderInfo* renderInfo,
                   const std::shared_ptr<PipelineManager>& pipelineManager) const;

    // Whether render() draws anything in the view at viewIndex whose fragments read the view's light tiles, after
    // updateSceneData, the deferred lighting pass of what the view's G-buffer holds included. renderViewOnly and
    // renderBlended draw nothing that does.
    [[nodiscard]] bool drawsWithLightTiles(size_t viewIndex) const;

    // The scene pass of the view at viewIndex. In a deferred view (RenderInfo::deferred) its objects and volume
    // surfaces are lit by a full screen pass from gbufferSet (GBufferTarget), drawn first, and the rest is drawn forward
    // over it; gbufferSet is null otherwise.
    void render(const RenderInfo* renderInfo,
                const std::shared_ptr<PipelineManager>& pipelineManager,
                const std::shared_ptr<LightingManager>& lightingManager,
                size_t viewIndex,
                vk::DescriptorSet gbufferSet) const;

    // Draws what blends over the opaque scene: smoke, particle systems, tested and x-ray lines, the grid. Call after
    // render or renderViewOnly, in the same pass or, in a view with fog, after the fog's apply draw, whose volume these
    // sample (RenderInfo::fogSet).
    void renderBlended(const RenderInfo* renderInfo,
                       const std::shared_ptr<PipelineManager>& pipelineManager) const;

    // Draws the lines submitted with DebugDepth::onTop. Call after everything else in the scene pass, outlines
    // included, so that nothing covers them.
    void renderOnTopLines(const RenderInfo* renderInfo,
                          const std::shared_ptr<PipelineManager>& pipelineManager) const;

    // Draws the objects of view-only pipelines, which the ray tracer does not model, over a ray traced image. Call after
    // renderRayTracingComposite.
    void renderViewOnly(const RenderInfo* renderInfo,
                        const std::shared_ptr<PipelineManager>& pipelineManager,
                        const std::shared_ptr<LightingManager>& lightingManager,
                        size_t viewIndex) const;

    // RenderingManager::setStaticShadowCasterMerging; nothing without ray tracing support
    void setStaticShadowCasterMerging(bool merges) const;

    // RenderingManager::setLevelOfDetail
    void setLevelOfDetail(const LevelOfDetail& levelOfDetail);

    [[nodiscard]] const LevelOfDetail& getLevelOfDetail() const;

    // RenderingManager::setPoseUpdateRate
    void setPoseUpdateRate(const PoseUpdateRate& rate);

    [[nodiscard]] const PoseUpdateRate& getPoseUpdateRate() const;

    // What ray tracing does once per frame whatever the views: the foliage triangles, the geometry, the TLAS. renderInfo
    // gives the command buffer and the frame. Returns false when there was nothing to trace, in which case traceView must
    // not be called.
    [[nodiscard]] bool prepareRayTracing(const RenderInfo* renderInfo,
                                         const std::shared_ptr<PipelineManager>& pipelineManager);

    // The frame's ray tracing set, after prepareRayTracing returned true
    [[nodiscard]] vk::DescriptorSet getRayTracingDescriptorSet(uint32_t currentFrame) const;

    // The cutoff the traced views cut the traced object at this index with, 0 for none
    [[nodiscard]] float tracedAlphaCutoff(size_t object) const;

    // Summarizes what the frame's traced objects are, which tracesAlphaCutouts, chooseViewRayTracedPath,
    // prepareTraceView and updateSceneData ask. Once the frame's submissions are in, before any of those.
    void summarizeTracedObjects();

    // Whether any of the frame's traced objects is cut out
    [[nodiscard]] bool tracesAlphaCutouts() const;

    // Widens the view's rayFeatures to all its rays may hit, and creates the pipeline traceView needs for them if there
    // is none yet. After prepareRayTracing returned true and before the views are recorded, which several threads may do.
    void prepareTraceView(RenderInfo& renderInfo,
                          PipelineManager& pipelineManager) const;

    // Traces the view into the images of rayTracingOutputDescriptorSet, after prepareTraceView prepared it and
    // recordViewUniforms recorded the view's camera with rayTracing set, as RenderInfo::rayPath says. gbufferSet is the
    // view's G-buffer set, recorded for this frame, for RayTracedPath::rayQueryGBuffer, else null.
    void traceView(const RenderInfo* renderInfo,
                   const std::shared_ptr<PipelineManager>& pipelineManager,
                   const std::shared_ptr<LightingManager>& lightingManager,
                   vk::DescriptorSet rayTracingOutputDescriptorSet,
                   vk::DescriptorSet gbufferSet) const;

    // How the view of viewMask can be ray traced this frame, given what has been submitted: requested, unless something
    // only the ray tracing pipeline draws is in it
    [[nodiscard]] RayTracedChoice chooseViewRayTracedPath(RayTracedPath requested,
                                                          ViewMask viewMask,
                                                          const LightingManager& lightingManager) const;

    // Draws the traced color into the scene pass, and the traced depth only when something renderViewOnly or
    // renderBlended draws tests depth in the view at viewIndex.
    void renderRayTracingComposite(const RenderInfo* renderInfo,
                                   const std::shared_ptr<PipelineManager>& pipelineManager,
                                   vk::DescriptorSet rayTracingImagesDescriptorSet,
                                   size_t viewIndex) const;

    void createNewFrame();

    void enableGrid();

    void disableGrid();

    [[nodiscard]] bool isGridEnabled() const;

    [[nodiscard]] std::shared_ptr<MousePicker> getMousePicker() const;

    // Drawn only in the views viewMask includes (also picked and outlined only there); it casts shadows by the lights'
    // view masks.
    // A null mousePicked submits it without a flag, not pickable by it.
    // pipelineType is one of bumpyCurtain, crosses, curtain, cubeMap, ellipticalDots, magnifyWhirlMosaic,
    // noisyEllipticalDots, object, texturedPlane or snake (isObjectPipeline); any other throws std::invalid_argument.
    // parameters apply to this submission only, and std::monostate (or none) means the pipeline's defaults; another
    // pipeline's parameters throw std::invalid_argument. Objects with equal parameters, model and material share an
    // instanced draw, unless many different values were submitted between them, so submit equal values together.
    // The ray tracer, the shadow maps, picking and outlines do not read the parameters.
    void renderObject(const std::shared_ptr<RenderObject>& renderObject,
                      PipelineType pipelineType,
                      bool* mousePicked = nullptr,
                      ViewMask viewMask = {},
                      const PipelineParameters& parameters = {});

    // The flag reports a frame rendered a few frames earlier (frames in flight), as getPickResult() does.
    // Pickable without a flag: read the outcome through getPickResult(). Drawn only in the views viewMask includes.
    // Accepts the pipeline types renderObject does; any other throws std::invalid_argument.
    // parameters are as renderObject's.
    void renderPickableObject(const std::shared_ptr<RenderObject>& renderObject,
                              PipelineType pipelineType,
                              ViewMask viewMask = {},
                              const PipelineParameters& parameters = {});

    // The same result as submitting each in order with renderObject or renderPickableObject, at a small cost per
    // object, so an application whose objects do not change can keep its array between frames. The renderer does not
    // take ownership: each object must stay alive until the render() that draws it returns (if that render() throws,
    // until a later one returns). Handing it to AssetManager::release meanwhile is fine; dropping the last reference is
    // not. Everything is checked before anything is submitted, so a throw (a null object, or a pipeline or parameters
    // that renderObject would refuse, both std::invalid_argument; std::logic_error after shutdown) submits nothing.
    void renderObjects(std::span<const ObjectSubmission> submissions);

    // Draws every part of the rig, as renderObject would one object: one mousePicked flag, set when any part is under
    // the cursor, which makes the whole pickable, and PickResult::riggedObject is the rig. The renderer shares the rig
    // until the frame's lists are cleared.
    void renderRiggedObject(const std::shared_ptr<RiggedObject>& riggedObject,
                            PipelineType pipelineType,
                            bool* mousePicked = nullptr,
                            ViewMask viewMask = {});

    // Draws the batch's entries this frame, as renderObjects would, ahead of the frame's other submissions and after
    // the batches submitted before it. While the same batches are submitted in the same order, unchanged, the call
    // visits no entry (but to set their mousePicked flags false), and the frame's lists keep what they held of them.
    // A batch is drawn once however often it is submitted in a frame. Submit before render(): one submitted from inside
    // it (a pick callback) is not drawn.
    void renderBatch(const std::shared_ptr<ObjectBatch>& batch);

    // Has the submitted rigs take their new poses, before anything reads where their parts are. How large they look is
    // by the views of the frame before, as this one's are not laid out yet.
    void poseRigs();

    // Brings the frame's lists up to date with the batches submitted, before anything reads them; RenderingManager's
    void finishSubmissions();

    // What the cursor was over a few frames ago: the readback is read once its frame has completed, so it never waits
    // on the GPU but arrives up to the number of frames in flight late.
    [[nodiscard]] std::optional<PickResult> getPickResult() const;

    // Outlines the object for this frame in the given color (alpha included), on top of however the application draws
    // it. The outline also shows where other geometry hides the object, as the outline of a selection usually does.
    // It is drawn from the object's own draw call, so it follows whatever geometry the object draws. Beyond 255
    // different colors in a frame, further colors draw in the last one. Drawn only in the views viewMask includes.
    void renderOutline(const std::shared_ptr<RenderObject>& renderObject,
                       glm::vec4 color,
                       ViewMask viewMask = {});

    // The same for a volume surface under the model matrix, drawn from its chunks' own draw calls.
    void renderOutline(const std::shared_ptr<VolumeSurface>& surface,
                       const glm::mat4& modelMatrix,
                       glm::vec4 color,
                       ViewMask viewMask = {});

    // One outline around the whole rig, as renderOutline draws one around an object
    void renderRiggedOutline(const std::shared_ptr<RiggedObject>& riggedObject,
                             glm::vec4 color,
                             ViewMask viewMask = {});

    // RenderingManager::setParticleSorting
    void setParticleSorting(const bool sorts) { m_sortsParticles = sorts; }
    [[nodiscard]] bool isParticleSortingEnabled() const { return m_sortsParticles; }

    // The frame's choice, held from before compute, which sizes the sort lists, to the draws: an overlay callback may
    // change the setting in between
    void latchParticleSorting() { m_frameSortsParticles = m_sortsParticles; }
    [[nodiscard]] bool sortsParticlesThisFrame() const { return m_frameSortsParticles; }

    // Whether one of the frame's views may claim a particle sort readback, which the first to ask gets, so that the views
    // must be recorded in order
    [[nodiscard]] bool wantsViewsInOrder() const;

    // The draws in the view's own lists, once each however many of its passes record them. After updateSceneData.
    [[nodiscard]] size_t countViewDraws(size_t viewIndex) const;

    // Outline width in pixels of the view as shown, clamped to 1..8.
    void setOutlineWidth(float pixels);

    // Color is RGBA (alpha blended) and width is in pixels of the view as shown. A lifetime above zero keeps the line
    // drawn each frame until that much wall time has passed, whether or not the scene was drawn meanwhile, so submit
    // such a line once rather than every frame; otherwise it is drawn this frame only. Lines are drawn over the ray
    // traced image too, tested against the depth of its first hit. depth chooses how the line meets the scene's depth:
    // tested lines are hidden by nearer geometry, onTop lines are drawn over everything, and xray lines are drawn like
    // tested ones where visible and at 35% of their alpha where hidden. Each depth mode keeps at most 10,000 lines per
    // frame; further ones are not drawn, with one warning. The line is drawn only in the views viewMask includes, for
    // its whole lifetime.
    void renderLine(glm::vec3 start,
                    glm::vec3 end,
                    glm::vec4 color = { 0.0f, 1.0f, 0.0f, 1.0f },
                    float width = 1.0f,
                    float lifetimeSeconds = 0.0f,
                    DebugDepth depth = DebugDepth::tested,
                    ViewMask viewMask = {});

    // Wireframe shapes, drawn as lines in the same batch (see DebugShapes.h for segment counts, all of which count
    // against the line limit). Degenerate input draws less, never garbage. The style applies to every segment. Past the
    // limit of kept lines the oldest are dropped one segment at a time, which can leave older timed shapes partial.
    void renderBox(const glm::mat4& transform, glm::vec3 halfExtents, const DebugStyle& style = {});

    // Axis-aligned box between two corners
    void renderBox(glm::vec3 min, glm::vec3 max, const DebugStyle& style = {});

    void renderSphere(glm::vec3 center, float radius, const DebugStyle& style = {});

    // The segment from a to b is the capsule's core; radius covers the hemispheres.
    void renderCapsule(glm::vec3 a, glm::vec3 b, float radius, const DebugStyle& style = {});

    void renderCylinder(glm::vec3 a, glm::vec3 b, float radius, const DebugStyle& style = {});

    void renderCone(glm::vec3 apex, glm::vec3 baseCenter, float radius, const DebugStyle& style = {});

    void renderArrow(glm::vec3 from, glm::vec3 to, const DebugStyle& style = {});

    // The edges of the volume a view-projection matrix (camera projection times view) maps to the screen.
    void renderFrustum(const glm::mat4& viewProjection, const DebugStyle& style = {});

    // Red X, green Y and blue Z lines of the given length from the transform's origin; the transform's scale applies.
    // Drawn only in the views viewMask includes.
    void renderAxes(const glm::mat4& transform,
                    float length = 1.0f,
                    float width = 2.0f,
                    float lifetimeSeconds = 0.0f,
                    DebugDepth depth = DebugDepth::tested,
                    ViewMask viewMask = {});

    // Drops lines kept for a lifetime, including from the frame being built.
    void clearLines();

    // Takes a destroyed view out of the masks of the lines kept for a lifetime, so a view created later in its slot
    // doesn't inherit them; a line left with no view is dropped. Lines kept for every view keep drawing in every view.
    // RenderingManager::destroyView calls it.
    void forgetView(ViewMask view);

    // Draws the surface this frame under the model matrix, lit by the scene's lights and shadowed by
    // their shadow maps (the surface casts into them unless VolumeSurface::setCastsShadows is false). Drawn in the scene
    // pass, or traced (every displayed chunk, off-screen ones included) with ray tracing on. Chunks outside the view each list is drawn from are
    // skipped. A non-null mousePicked makes the surface pickable and is set as renderObject's flag is, reporting a frame
    // rendered a few frames earlier; read the outcome through getPickResult(). Without a flag the surface is not
    // pickable. Drawn only in the views viewMask includes; it casts shadows by the lights' view masks.
    void renderVolumeSurface(const std::shared_ptr<VolumeSurface>& surface,
                             const glm::mat4& modelMatrix,
                             bool* mousePicked = nullptr,
                             ViewMask viewMask = {});

    // The main pass's chunk counts as of the last updateSceneData: drawn after culling against the camera of the first view
    // rendered that frame, and displayed by the surfaces submitted that frame (outlines not included). A frame with no
    // scene area keeps the previous counts.
    [[nodiscard]] VolumeChunkCounts getVolumeChunkCounts() const;

    // Draws a sword fern this frame, rasterized or ray traced with the rest of the scene. Its fronds sway with the
    // foliage clock (seconds since the renderer was created), which both paths read. It is drawn in every view, as are
    // the smoke systems, the cloud, the grid and the 2D renderer: they take no view mask.
    void renderSwordfern(const Swordfern& swordfern);

    void renderSmokeSystem(const std::shared_ptr<SmokeSystem>& smokeSystem);

    [[nodiscard]] const std::vector<std::shared_ptr<SmokeSystem>>& getSmokeSystems() const;

    // Simulates and draws a particle system this frame under the model matrix, which places its emitter. Drawn over the
    // scene, rasterized in every view (also over a ray traced image), depth tested and not written. A system submitted
    // twice in a frame is simulated and drawn once, with the last matrix and the last mask. Drawn only in the views
    // viewMask includes.
    void renderParticleSystem(const std::shared_ptr<ParticleSystem>& system,
                              const glm::mat4& modelMatrix = glm::mat4(1.0f),
                              ViewMask viewMask = {});

    [[nodiscard]] const std::vector<ParticleSystemSubmission>& getParticleSystems() const;

    // The scene set (set 0 of the object pipelines): the object table at binding 0, the camera at binding 1 and the draw
    // slots at binding 2.
    [[nodiscard]] vk::DescriptorSetLayout getSceneDescriptorSetLayout() const;

    // Set 2 of the velocity pipelines: the previous model matrices by object table slot (binding 0, storage buffer) and
    // the view's current and previous view-projection (binding 1, uniform buffer), vertex stage only.
    [[nodiscard]] vk::DescriptorSetLayout getVelocityDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getNoiseDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getCubeMapDescriptorSetLayout() const;

    [[nodiscard]] vk::DescriptorSetLayout getOutlineColorsDescriptorSetLayout() const;

    // A null cloud draws no cloud.
    void setCloudToRender(std::shared_ptr<Cloud> cloud);

  protected:
    void destroyVulkanObjects() override;

  private:
    std::shared_ptr<AssetManager> m_assetManager;

    vk::raii::CommandPool m_commandPool = nullptr;

    vk::raii::DescriptorPool m_descriptorPool = nullptr;

    std::shared_ptr<MousePicker> m_mousePicker;

    bool m_shouldRenderGrid = true;

    // The frame's render object submissions. A submission's slot is its index there, and its entry in the object table.
    SubmittedObjects m_submitted;

    // The objects renderObject and renderPickableObject submitted, which are kept alive until the lists are cleared;
    // renderObjects takes no share
    std::vector<std::shared_ptr<RenderObject>> m_keptObjects;

    // The rigs submitted, kept as long, and scratch for one rig's parts
    std::vector<std::shared_ptr<RiggedObject>> m_keptRigs;
    // Whether a pipeline draws one of them outside its bounds
    bool m_displacesRigs = false;
    RigVisibility m_rigVisibility;
    std::vector<ObjectSubmission> m_rigSubmissions;

    // What the ray tracer is told of the traced objects, kept between frames; noted only when there is one
    TracedInputs m_tracedInputs;

    TracedSummary m_tracedSummary;

    // Scratch: the masks RayViewClasses tells the views apart by
    std::vector<ViewMask> m_viewMaskScratch;
    std::vector<ViewMask> m_submissionMaskScratch;
    std::vector<ViewMask> m_lightMaskScratch;

    // Which rendered views see what the TLAS holds, assigned by every updateSceneData that ray traces
    RayViewClasses m_rayViewClasses;
    bool m_warnedAboutViewClasses = false;
    bool m_warnedAboutLightClasses = false;
    // Whether each view's rays hit only what its view mask includes, as of the last assignRayViewClasses
    bool m_viewClassesExact = true;

    // The other passes' draws as runs: the scene entries by model for the shadow maps, the pickable ones by model (and
    // by material too when alpha tested) and the outlines by mask value then model (and by material too when alpha
    // tested). The draw slots hold the lists one after another: shadow (each point light's six faces', then each spot
    // light's, each followed by its volume surface list), picking (the volume surfaces' last), then for each view its
    // directional light cascades' (each followed by its volume surface list), its pipelines', its volume surfaces', its
    // outline (the volume surfaces' last).
    //
    // Lists are culled against the view they are drawn from, using the submissions' world bounds: the picking list against
    // the pixels around the cursor in the picking view, a view's outline lists and pipelines' lists (those whose vertex
    // stage keeps geometry within the model's bounds) against its camera, a spot light's shadow list against the light's
    // frustum, a directional light's cascade lists against the cascade's, a point light's face lists against its shadow
    // range and then the face's frustum.
    std::vector<DrawRun> m_pickRuns;
    std::vector<DrawRun> m_pickAlphaTestedRuns;
    std::vector<DrawRun> m_volumePickRuns;

    // What one view draws from its own camera, by position in the frame's rendered views. Kept between frames, so a steady
    // frame allocates nothing.
    struct ViewDrawLists {
      // The view's own mask, which a submission's must include to be in the lists below
      ViewMask viewMask;
      // The fit of each directional light with a shadow map to this view's camera, in the order LightingManager draws them
      std::vector<DirectionalCascades> directionalCascades;
      // Those lights' lists: s_maxShadowCascades each (one per cascade, in cascade order; the unfitted ones are empty), and
      // the volume surface lists by the same index. Only the first directionalShadowCount are current; the rest are kept
      // so that their storage is reused.
      std::vector<std::vector<DrawRun>> directionalShadowRuns;
      std::vector<std::vector<DrawRun>> volumeDirectionalShadowRuns;
      size_t directionalShadowCount = 0;
      // Each pipeline's runs: the same draws as its slots, sorted by material then model
      std::unordered_map<PipelineType, std::vector<DrawRun>> pipelineRuns;
      // The volume surfaces' chunks by mesh, culled against the camera and drawn nearest first
      std::vector<DrawRun> volumeRuns;
      std::vector<DrawRun> outlineRuns;
      std::vector<DrawRun> outlineAlphaTestedRuns;
      std::vector<DrawRun> volumeOutlineRuns;
    };

    // What the view's ray query shader has to hold, given everything its rays may hit
    [[nodiscard]] RayQueryFeatures reachableFeatures(const RenderInfo& renderInfo) const;

    std::vector<ViewDrawLists> m_viewLists;

    // The object lists of the point and spot light shadow maps, and their volume surface lists by the same index, which
    // are built every frame
    KeptShadowLists m_keptShadows;
    std::vector<std::vector<DrawRun>> m_volumePointShadowFaceRuns;
    std::vector<std::vector<DrawRun>> m_volumeSpotShadowRuns;

    CasterViewMasks m_casterViewMasks;

    // Scratch reused by every list build
    std::vector<DrawItem> m_drawItems;

    // Scratch for ordering the scene pass's volume chunk runs front to back
    std::vector<std::pair<float, DrawRun>> m_runOrderScratch;

    // The slot vectors keep the submissions' values between frames, and a slot's are computed again only when
    // m_slotChanges says so; the outlines' are appended to the keys and bounds every frame. m_slotVisits picks the
    // submissions looked at at all.
    SlotChanges m_slotChanges;
    SlotVisits m_slotVisits;

    // By object table slot (submissions, then outlines): the world-space bounds of the slot's model
    std::vector<AABB> m_slotBounds;

    // Boxes around runs of the submissions' m_slotBounds
    SlotBlocks m_slotBlocks;

    // By object table slot (submissions, then outlines): what draws are grouped by
    struct SlotKey {
      const Model* model;
      const Material* material;
      uint32_t variant; // DrawItem::variant
      uint32_t level = 0; // DrawItem::level, set by selectLevels
    };

    std::vector<SlotKey> m_slotKeys;

    // By submission: what the workers found for the part this thread does after them
    std::vector<uint32_t> m_slotFlags;
    std::vector<AlphaCutout> m_slotCutouts;
    LevelScales m_levelScales;

    // Scratch of the lists cut from a kept order: whether each of its slots is in the list being built
    std::vector<uint8_t> m_candidateVisible;

    LevelOfDetail m_levelOfDetail;

    PoseUpdateRate m_poseUpdateRate;
    // Reused: the views of the last frame that rendered any, while the rate is on
    std::vector<LodCamera> m_poseCameras;

    // The frame's outlines whose model has levels of detail to choose from, with what the choice needs
    struct OutlineLevel {
      const RenderObject* object;
      uint32_t slot;
      uint32_t flags; // ObjectData::flags, which the choice adds to
      float scaleSquared;
      bool seen; // Only while the frame notes demand
      uint32_t selected = 0; // Set by the choice
    };

    std::vector<OutlineLevel> m_outlineLevels;

    // By view, for the choice of levels
    std::vector<LodCamera> m_lodCameras;
    std::vector<ViewMask> m_lodViewMasks;

    // By submission: the level its object was given, while the frame notes demand
    std::vector<uint8_t> m_selectedLevels;

    // By submission: computed with the slot, and what the demand walk found for it while the frame notes demand
    std::vector<SlotTexels> m_slotTexels;
    std::vector<SlotDemand> m_slotDemands;

    // By view, for the demand
    std::vector<LodCamera> m_textureCameras;
    std::vector<TextureView> m_textureViews;

    // Whether this frame's objects note what they need of their textures and models
    bool m_notesDemand = false;

    // Rays hit what no view shows
    bool m_tracesObjects = false;

    // This frame's submitted objects drawn with an alpha cutout pipeline, sorted, which the outline mask cuts out the
    // same way, and the m_slotChanges frame they were listed in
    std::vector<std::pair<const RenderObject*, AlphaCutout>> m_alphaCutoutObjects;
    uint64_t m_cutoutsListedAt = 0;

    // Each outlined object with its value in the mask, which is its color's index plus one (zero is no outline), and the
    // views the outline is drawn in
    struct OutlineObject {
      std::shared_ptr<RenderObject> object;
      uint32_t maskValue;
      ViewMask viewMask;
    };

    std::vector<OutlineObject> m_outlineObjects;
    std::vector<glm::vec4> m_outlineColors;
    bool m_warnedAboutOutlineColors = false;
    float m_outlineWidth = 3.0f;

    bool m_sortsParticles = true;
    bool m_frameSortsParticles = true;

    struct TimedLine {
      LineInstance line;
      DebugDepth depth;
      std::chrono::steady_clock::time_point expiry;
    };

    // Per depth mode: this frame's lines, then the unexpired timed lines oldest first, so lines past the limit are the
    // newest timed ones.
    LineBatches m_linesToRender;
    std::deque<TimedLine> m_timedLines;
    LineBatches m_lineBatches;

    // Per depth mode: the union of the view masks of the lines in m_lineBatches
    std::array<ViewMask, s_debugDepthModeCount> m_lineViewMasks;
    std::vector<DebugSegment> m_shapeSegments;

    // A volume surface submission: pickId is its 1-based picking id (0 when not pickable), maskValue its outline color
    // value (0 when it is not an outline) and viewMask the views it is drawn in
    struct VolumeSurfaceDraw {
      std::shared_ptr<VolumeSurface> surface;
      glm::mat4 modelMatrix;
      uint32_t pickId;
      uint32_t maskValue;
      ViewMask viewMask;
    };

    std::vector<VolumeSurfaceDraw> m_volumeSurfacesToRender;
    std::vector<VolumeSurfaceDraw> m_volumeOutlines;

    // Scratch by volume draw (the submissions, then the outlines): its object table entry, shared by all its chunks, and
    // its chunks' range in m_volumeChunks. Rebuilt by every updateSceneData.
    struct VolumeDrawChunks {
      uint32_t slot;
      uint32_t firstChunk;
      uint32_t chunkCount;
    };

    struct VolumeChunk {
      const Mesh* mesh;
      AABB worldBounds;
    };

    std::vector<VolumeDrawChunks> m_volumeDrawChunks;
    std::vector<VolumeChunk> m_volumeChunks;

    // The frame's draw candidates in the order buildDrawRuns sorts a list into (drawsBefore), sorted by
    // sortDrawCandidates: the scene entries' slots keyed by model alone (the shadow lists), each pipeline's slots (the
    // scene pass) and the submitted surfaces' chunks, by draw and chunk index. The lists cut from them don't each sort.
    struct VolumeChunkRef {
      uint32_t draw;
      uint32_t chunk;
    };

    SceneOrder m_shadowOrder;
    std::unordered_map<PipelineType, PipelineOrder> m_pipelineOrders;
    std::vector<VolumeChunkRef> m_volumeChunkOrder;

    // Scratch of sortDrawCandidates: the orders', and the chunks beside their keys
    OrderScratch m_orderScratch;
    std::vector<std::pair<DrawItem, VolumeChunkRef>> m_volumeChunkItems;

    // The displayed chunks of the submitted surfaces, unculled, for the ray tracer's TLAS; empty without ray tracing
    std::vector<TracedVolumeChunk> m_tracedVolumeChunks;

    VolumeChunkCounts m_volumeChunkCounts;

    // Which volume draws a list takes
    enum class VolumeFilter {
      all,
      castsShadows,
      pickable
    };

    // The filter and the view the list is for: a draw whose mask does not include the view is left out. The shadow
    // filter takes a light's mask as the view (shadowsLight).
    struct VolumeSelection {
      VolumeFilter filter = VolumeFilter::all;
      ViewMask view;
    };

    std::vector<Swordfern> m_swordfernsToRender;

    // Every foliage kind is posed at this time, set once per frame by createNewFrame so raster and ray tracing agree
    std::chrono::steady_clock::time_point m_foliageEpoch = std::chrono::steady_clock::now();
    float m_foliageTime = 0.0f;

    // The same moment in double precision, which the objects' textures scroll by
    double m_frameTime = 0.0;

    // The foliage time of the frame before, which the velocity prepass poses the foliage at to find its sway motion
    float m_previousFoliageTime = 0.0f;
    bool m_hasFoliageTime = false;

    // Counts updateSceneData calls, the frames the objects' transform histories are stamped with
    uint64_t m_sceneFrame = 0;
    uint64_t m_renderedSceneFrame = 0;

    // Whether some rendered view of this frame records a velocity prepass, as its RenderInfo::velocity said: only then
    // are the previous models written, in the object table's second buffer
    bool m_velocityActive = false;

    std::vector<std::shared_ptr<SmokeSystem>> m_smokeSystemsToRender;

    std::vector<ParticleSystemSubmission> m_particleSystemsToRender;

    std::shared_ptr<Texture3D> m_noiseTexture;

    std::shared_ptr<TextureCubemap> m_cubeMapTexture;

    std::shared_ptr<ObjectTable> m_objectTable;

    std::shared_ptr<UniformBuffer> m_cameraUniform;

    // The sky of the view being drawn, read by the scene set and the ray tracing set
    std::shared_ptr<UniformBuffer> m_skyUniform;

    std::shared_ptr<DescriptorSet> m_sceneDescriptorSet;

    // The velocity set: previous models (written when a frame first needs them) and the view-projections
    std::shared_ptr<UniformBuffer> m_velocityCameraUniform;

    std::shared_ptr<DescriptorSet> m_velocityDescriptorSet;

    std::shared_ptr<DescriptorSet> m_noiseDescriptorSet;

    std::shared_ptr<DescriptorSet> m_cubeMapDescriptorSet;

    std::shared_ptr<UniformBuffer> m_outlineColorsUniform;

    std::shared_ptr<DescriptorSet> m_outlineColorsDescriptorSet;

    std::unique_ptr<SkinningPass> m_skinningPass;

    // These two are null when ray tracing is unsupported
    std::unique_ptr<SkinTracer> m_skinTracer;

    std::unique_ptr<RayTracer> m_rayTracer;

    std::shared_ptr<Cloud> m_cloudToRender;

    void createCommandPool();

    // One renderObject or renderPickableObject call: validated, kept alive and submitted
    void submit(const std::shared_ptr<RenderObject>& renderObject,
                const ObjectSubmission& submission,
                const char* function);

    void createDescriptorPool();

    void renderShapeSegments(const DebugStyle& style);

    // Empties every view's lists of the frame
    void clearViewLists();

    // Whether the G-buffer holds anything of the lists (gbufferPipelineFor), which the lighting pass then lights
    [[nodiscard]] static bool hasGBufferDraws(const ViewDrawLists& lists);

    // The deferred lighting pass: a full screen triangle that lights the pixels the G-buffer marks and writes their
    // depth (shaders/lighting/DeferredLighting.frag)
    void renderDeferredLighting(const RenderInfo* renderInfo,
                                const std::shared_ptr<PipelineManager>& pipelineManager,
                                const std::shared_ptr<LightingManager>& lightingManager,
                                vk::DescriptorSet gbufferSet) const;

    void renderRenderObjectsByPipeline(const RenderInfo* renderInfo,
                                       const std::shared_ptr<PipelineManager>& pipelineManager,
                                       const std::shared_ptr<LightingManager>& lightingManager,
                                       const ViewDrawLists& lists) const;

    void renderSmokeSystems(const RenderInfo* renderInfo,
                            const std::shared_ptr<PipelineManager>& pipelineManager) const;

    void renderParticleSystems(const RenderInfo* renderInfo,
                               const std::shared_ptr<PipelineManager>& pipelineManager) const;

    void renderVolumeSurfaces(const RenderInfo* renderInfo,
                              const std::shared_ptr<PipelineManager>& pipelineManager,
                              const std::shared_ptr<LightingManager>& lightingManager,
                              const ViewDrawLists& lists) const;

    // The outline mask value of the color, adding the color to the frame's list if it is new
    [[nodiscard]] uint32_t getOutlineMaskValue(glm::vec4 color);

    static void renderGrid(const std::shared_ptr<PipelineManager>& pipelineManager,
                           const RenderInfo* renderInfo);

    void buildLineBatches();

    // Whether anything renderViewOnly or renderBlended draws in the view this frame tests depth: view-only objects,
    // smoke, particle systems, tested or x-ray lines, the grid. Keep in step with both: a depth-tested draw added there
    // must be counted here
    [[nodiscard]] bool viewOnlyDrawsTestDepth(const ViewDrawLists& lists,
                                              const RenderInfo& view) const;

    // The renderer draws the grid and the view shows it
    [[nodiscard]] bool showsGrid(const RenderInfo& view) const;

    // Whether a particle system submission or a tested or x-ray line is drawn in the view
    [[nodiscard]] bool particlesDrawIn(ViewMask view) const;

    [[nodiscard]] bool testedLinesDrawIn(ViewMask view) const;

    // Brings m_tracedInputs up to date with what was noted and the view classes, reading no object that did not change
    void updateTracedInputs();

    // Tells the views apart for the TLAS by what this frame submitted, and warns once when there are too many classes
    void assignRayViewClasses(std::span<const RenderInfo> views,
                              LightingManager& lightingManager,
                              uint32_t currentFrame);

    void renderLinesAndGrid(const RenderInfo* renderInfo,
                            const std::shared_ptr<PipelineManager>& pipelineManager) const;

    void renderRenderObjects(const std::shared_ptr<PipelineManager>& pipelineManager,
                             const std::shared_ptr<LightingManager>& lightingManager,
                             const RenderInfo* renderInfo,
                             PipelineType pipelineType,
                             const std::vector<DrawRun>& runs) const;

    // Fills m_volumeDrawChunks and m_volumeChunks, with every chunk's world bounds computed once
    void gatherVolumeChunks();

    // Fills m_tracedVolumeChunks from the chunks gatherVolumeChunks found; only frames that ray trace call it
    void gatherTracedVolumeChunks();

    void writeObjectTable(std::span<const RenderInfo> views,
                          uint32_t currentFrame);

    // The camera block of the scene set, jittered or not
    void recordSceneCamera(const RenderInfo& viewInfo,
                           bool jittered) const;

    // The scene camera and, for a view that records velocity, the velocity set's (never jittered)
    void recordCameraUniforms(const RenderInfo& viewInfo,
                              bool jittered) const;

    void advanceFoliageTime(std::chrono::steady_clock::time_point now);

    // The table copy a frame writes, and what it was last brought up to date in
    struct TableCopy {
      ObjectData* entries;
      glm::mat4* previous; // Null unless the frame records velocity
      uint64_t entriesWrittenAt;
      uint64_t previousWrittenAt;
    };

    // The render submissions' slots that may differ (m_slotVisits): computes what changed and brings the frame's copy of
    // the table up to date
    void writeSubmissionSlots(uint32_t currentFrame,
                              ObjectData* entries,
                              glm::mat4* previous);

    // Has m_slotVisits pick the slots the write of this copy looks at
    void beginSlotVisits(uint32_t currentFrame,
                         const TableCopy& copy);

    // One of them, which touches its object and its own slot alone, so slots of different objects are written at once.
    // Sets content when what the lists kept between frames hold of it changed (SlotChanges::noteMarked), and marks the
    // slot for the shadow lists when its box did.
    void writeSubmissionSlot(uint32_t slot,
                             const TableCopy& copy,
                             bool& content);

    // Computes a slot's cutout, key, bounds, flags and level scale again, and tells what changed as writeSubmissionSlot
    // does
    void recomputeSlot(uint32_t slot,
                       const RenderObject& object,
                       const SlotState& state,
                       bool& content);

    // Tells m_tracedInputs of a slot whose traced data may differ, before SlotChanges forgets what it was
    void noteTracedSlot(uint32_t slot,
                        const SlotState& state,
                        bool scrolls);

    // Appends an outline's slot, writing its entry. A previousEntry gets the matrix the object had in the frame before.
    void writeObjectEntry(ObjectData& entry,
                          glm::mat4* previousEntry,
                          const RenderObject& object,
                          uint32_t pickId,
                          AlphaCutout cutout);

    // The object's key and world bounds, and its texture scrolled to this frame. Returns the entry's flags.
    [[nodiscard]] uint32_t computeSlot(const RenderObject& object,
                                       AlphaCutout cutout,
                                       SlotKey& key,
                                       AABB& bounds) const;

    // Fills m_alphaCutoutObjects, when what it holds of a slot changed since it was filled
    void listAlphaCutouts();

    // What an outline's slot adds beyond its entry: the demand its object makes and its place among the slots with
    // levels. lodScaleSquared is lodScaleSquaredOf the object.
    void noteOutlineSlot(uint32_t slot,
                         const RenderObject& object,
                         uint32_t flags,
                         bool cutout,
                         float lodScaleSquared);

    // Whether selectLevels has levels of the object's model to choose from
    [[nodiscard]] bool hasLevelsToChoose(const RenderObject& object) const;

    // What selectLevels scales the object's levels by, or a negative value where it has none to choose from
    [[nodiscard]] float lodScaleSquaredOf(const RenderObject& object) const;

    // Once for every view of the frame
    void updateOutlineColors(uint32_t currentFrame);

    // Before writeObjectTable: asks whether to note what this frame's objects need, and takes the views for it
    void prepareDemand(std::span<const RenderInfo> views,
                       bool rayTraced);

    // Notes on the textures how finely the views show what the submissions put on them (SlotDemand.h). While the frame
    // notes demand.
    void noteSubmissionDemand();

    // Chooses the level of detail of every object that has some, one for the whole frame: the finest that a view it
    // is drawn in or can cast a shadow into needs, so that every pass and view draws the same triangles and the shadow
    // maps hold what the views show. What the GPU does not hold of a model is noted as needed, and drawn at the finest
    // level it does.
    void selectLevels(ObjectData* entries);

    // The frame's views as the choice of levels sees them
    void listLodCameras(std::span<const RenderInfo> views);

    // The renderer's side of chooseSlotLevels
    struct LevelPass;

    // Notes on the models the levels selectLevels chose
    void noteLevelDemand();

    // The views a table slot is drawn in
    [[nodiscard]] ViewMask slotViewMask(uint32_t slot) const;

    // Chooses whose vertices recordSkinning writes
    void prepareSkinning(std::span<const RenderInfo> views,
                         const LightingManager& lightingManager,
                         bool rayTraced);

    // Notes what of a rig the frame can show
    void gatherRigVisibility(std::span<const RenderInfo> views,
                             const LightingManager& lightingManager,
                             bool rayTraced);

    void addTracedShadows(const LightingManager& lightingManager);

    void addMappedShadows(std::span<const RenderInfo> views,
                          const LightingManager& lightingManager);

    // For the next frame's poseRigs
    void notePoseCameras(std::span<const RenderInfo> views);

    [[nodiscard]] static bool anyRecordsVelocity(std::span<const RenderInfo> views);

    // Counts the frame, decides m_velocityActive from the views and, when it holds, makes the frame's previous model
    // buffer fit objectCount entries
    void prepareVelocity(std::span<const RenderInfo> views,
                         uint32_t currentFrame,
                         size_t objectCount);

    // Draws one velocity or G-buffer pipeline's runs. pipelineType is the main pass pipeline the runs belong to and
    // variant the pipeline that stands for it in that pass.
    void renderPrepassRuns(const RenderInfo* renderInfo,
                           const std::shared_ptr<PipelineManager>& pipelineManager,
                           PipelineType pipelineType,
                           const VelocityVariant& variant,
                           const std::vector<DrawRun>& runs) const;

    // The view's volume chunks through prepassType, the velocity or the G-buffer pipeline for them
    void renderPrepassVolumeSurfaces(const RenderInfo* renderInfo,
                                     const std::shared_ptr<PipelineManager>& pipelineManager,
                                     PipelineType prepassType,
                                     const ViewDrawLists& lists) const;

    // Fills the draw slots with every pass's runs, each list at the offset the previous one ended at. Returns the
    // number of slots written.
    [[nodiscard]] uint32_t buildDrawLists(uint32_t currentFrame,
                                          std::span<const RenderInfo> views,
                                          size_t pickingView,
                                          const LightingManager& lightingManager,
                                          bool rayTraced);

    // The point and spot light lists, shared by every view, from the start of the frame's draw slots: the objects' (kept
    // between frames), then the volume surfaces'
    [[nodiscard]] uint32_t buildShadowRuns(std::span<uint32_t> drawSlots,
                                           uint32_t currentFrame,
                                           const LightingManager& lightingManager);

    // The volume surface lists of the maps m_keptShadows holds, from offset
    [[nodiscard]] uint32_t buildShadowVolumeRuns(std::span<uint32_t> drawSlots,
                                                 uint32_t offset);

    // The world box of everything that shadows a light of this mask, which its cascades' depth ranges reach back to
    [[nodiscard]] AABB computeCasterBounds(ViewMask lightMask = {}) const;

    // The render objects' part of it for a mask that leaves a view out, slot by slot
    [[nodiscard]] AABB maskedCasterBounds(ViewMask lightMask) const;

    // Fills m_casterViewMasks, for a frame with a shadowed light whose mask leaves a view out
    void gatherCasterViewMasks();

    // Whether the slot's object shadows a light of this mask (shadowsLight)
    [[nodiscard]] bool castsInto(uint32_t slot,
                                 ViewMask lightMask) const;

    // Fits the cascades of each directional light with a shadow map to the view's camera, then builds each cascade's lists,
    // into the view's lists
    [[nodiscard]] uint32_t buildDirectionalShadowRuns(std::span<uint32_t> drawSlots,
                                                      uint32_t offset,
                                                      const RenderInfo& view,
                                                      const AABB& casterBounds,
                                                      const LightingManager& lightingManager,
                                                      ViewDrawLists& lists);

    [[nodiscard]] uint32_t buildPipelineRuns(std::span<uint32_t> drawSlots,
                                             uint32_t offset,
                                             const Frustum& camera,
                                             ViewDrawLists& lists);

    [[nodiscard]] uint32_t buildPickRuns(std::span<uint32_t> drawSlots,
                                         uint32_t offset,
                                         const Frustum& camera,
                                         ViewMask view);

    // Adds to m_drawItems the pickable objects of one pick list that the view draws and camera may see, and to the
    // picker the candidates for them
    void addPickCandidates(const Frustum& camera,
                           ViewMask view,
                           bool alphaTested);

    // How an outlined object is cut out, with a cutoff of 0 for none
    [[nodiscard]] AlphaCutout outlineAlphaCutout(const RenderObject* object) const;

    [[nodiscard]] uint32_t buildOutlineRuns(std::span<uint32_t> drawSlots,
                                            uint32_t offset,
                                            const Frustum& camera,
                                            ViewDrawLists& lists);

    // The picking lists (render objects and volume surfaces): what may cover the pixel under the cursor in the view the
    // picking pass draws, or nothing without a cursor over it
    [[nodiscard]] uint32_t buildPickLists(std::span<uint32_t> drawSlots,
                                          uint32_t offset,
                                          const RenderInfo& pickView);

    // The view's scene pass volume surface list, nearest chunk first. countsDrawn: it is the first rendered view's, whose
    // chunk count getVolumeChunkCounts reports.
    [[nodiscard]] uint32_t buildSceneVolumeRuns(std::span<uint32_t> drawSlots,
                                                uint32_t offset,
                                                const Frustum& camera,
                                                const glm::mat4& viewMatrix,
                                                ViewDrawLists& lists,
                                                bool countsDrawn);

    // Builds runs from the chunks of the volume draws [firstDraw, firstDraw + drawCount) that pass the selection and, unless
    // frustum is null, touch it. Clears runs first. With an eye, each item carries its chunk's squared distance from it,
    // for sortRunsFrontToBack (on m_drawItems, which this leaves as buildDrawRuns sorted it).
    [[nodiscard]] uint32_t buildVolumeRuns(std::span<uint32_t> drawSlots,
                                           uint32_t offset,
                                           size_t firstDraw,
                                           size_t drawCount,
                                           const Frustum* frustum,
                                           VolumeSelection selection,
                                           std::vector<DrawRun>& runs,
                                           const glm::vec3* eye = nullptr);

    [[nodiscard]] const VolumeSurfaceDraw& getVolumeDraw(size_t index) const;

    // Fills m_shadowOrder, m_pipelineOrders and m_volumeChunkOrder for this frame's submissions; before any list is
    // built
    void sortDrawCandidates();

    void sortPipelineOrders();

    void sortVolumeChunks();

    [[nodiscard]] DrawItem makeDrawItem(uint32_t slot,
                                        bool byMaterial,
                                        uint32_t maskValue) const;

    // Whether the draw is in the list the selection describes
    [[nodiscard]] static bool isSelected(const VolumeSurfaceDraw& draw,
                                         const VolumeSelection& selection);

    // Adds the slot's draw to m_drawItems if its bounds touch the frustum
    void addVisibleDrawItem(const Frustum& frustum,
                            uint32_t slot,
                            bool byMaterial,
                            uint32_t maskValue);

    // Pushes the parameters at that index of the submissions' list as pipelineType's constants, through layoutType's
    // layout, which is pipelineType's own except for the velocity variants that declare the same range
    // (VelocityVariant::pushesConstants)
    void pushParameters(const std::shared_ptr<PipelineManager>& pipelineManager,
                        const RenderInfo* renderInfo,
                        PipelineType pipelineType,
                        PipelineType layoutType,
                        uint32_t parameters) const;

    void bindDescriptorSets(const std::shared_ptr<PipelineManager>& pipelineManager,
                            const std::shared_ptr<LightingManager>& lightingManager,
                            const std::shared_ptr<CommandBuffer>& commandBuffer,
                            PipelineType pipelineType,
                            uint32_t currentFrame) const;

    void createDescriptorSets();

    void createSceneDescriptorSet();

    void createVelocityDescriptorSet();

    [[nodiscard]] std::array<vk::WriteDescriptorSet, 4> getSceneDescriptorWrites(vk::DescriptorSet descriptorSet,
                                                                                  size_t frame) const;
  };
} // vke

#endif //VULKANPROJECT_RENDERER3D_H