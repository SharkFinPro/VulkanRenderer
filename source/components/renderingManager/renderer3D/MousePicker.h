#ifndef VKE_MOUSEPICKER_H
#define VKE_MOUSEPICKER_H

#include "components/logicalDevice/PooledMemory.h"
#include "DrawRun.h"
#include "components/logicalDevice/DeviceObject.h"
#include "PickList.h"
#include "PickRequests.h"
#include "PickResult.h"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <imgui.h>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace vke {

  class CommandBuffer;
  class LogicalDevice;
  class PipelineManager;
  enum class PipelineType;
  struct RenderInfo;
  class RenderObject;
  class RiggedObject;
  class VolumeSurface;

  // continuous picks every frame the cursor is over the scene and something pickable was submitted. onRequest picks only
  // in frames that a requestPick call asked for, and skips the picking pass, its readback and the per-submission
  // bookkeeping in every other frame.
  enum class PickMode {
    continuous,
    onRequest
  };

  // Receives what the cursor was over in the picked frame, or nullopt (see MousePicker::requestPick).
  using PickCallback = std::function<void(const std::optional<PickResult>&)>;

  class MousePicker final : public DeviceObject {
  public:
    explicit MousePicker(std::shared_ptr<LogicalDevice> logicalDevice);

    // Continuous by default. In onRequest mode the flags passed to renderObject/renderVolumeSurface and getPickResult
    // only update for frames that picked, so use requestPick to read a result.
    void setPickMode(PickMode pickMode);

    [[nodiscard]] PickMode getPickMode() const;

    // Takes a pick in the first frame whose objects are submitted after the render() that follows this call, using the
    // cursor position in that frame, and calls callback exactly once, from inside render(), when that frame's readback
    // resolves (up to the frames in flight later). It receives what getPickResult would report for that frame, or
    // nullopt over empty space, when the cursor is not over the scene or nothing pickable was submitted, or once the
    // object has been destroyed. A request made while frames never reach their readback (a minimized window, an
    // abandoned frame) waits for the next frame that does. Works in both modes; in continuous mode it
    // attaches to the next frame's readback. In onRequest mode only pickable submissions are drawn into the pick: render
    // objects through Renderer3D::renderPickableObject (or renderObject with a non-null flag), volume surfaces with a
    // non-null flag; renderObject with a null flag is not pickable. Frame thread only. A request made from inside a callback is active for the
    // very next frame. Callbacks still queued when the picker is destroyed are dropped without firing, so one that
    // captures a shared_ptr back to the engine would keep it alive forever. getPickResult and the flags describe a
    // pick only in the application iteration right after the render() that resolved it, so in onRequest mode read the
    // result in the callback. Throws std::invalid_argument for an empty callback.
    void requestPick(PickCallback callback);

    // Whether the frame being rendered has a request to take
    [[nodiscard]] bool hasActiveRequest() const;

    // Whether the cursor was over the picking view's image in the most recently rendered frame, whether or not anything pickable
    // was submitted. False after a frame that never reached the picking pass (zero-sized scene, abandoned frame). It
    // describes a newer frame than getPickResult, so a pick can still be reported for a moment after this turns false.
    [[nodiscard]] bool canMousePick() const;

    // What the cursor was over in a frame rendered a few frames ago: nullopt over empty space, off the scene, when no
    // result has arrived, or once the object has been destroyed. Only objects submitted as pickable are picked (a
    // non-null flag, or renderPickableObject). The one-pixel readback is recorded into the frame's command buffer and
    // read when that frame-in-flight slot comes around again, so the answer lags by up to the number of frames in flight and nothing waits on the GPU. Like the
    // flags, it is set while the frame renders, so read it before submitting this frame's objects.
    [[nodiscard]] std::optional<PickResult> getPickResult() const;

    // Called before each frame's rendering, so a frame that never reaches the picking readback (a zero-sized scene
    // view, an abandoned frame) reports that it can't pick rather than the previous answer.
    void beginFrame();

    // Reads the result recorded when this frame-in-flight slot was last used, once the frame has completed (call after
    // FrameScheduler::beginFrame and beginFrame). Sets the pick result and the flags of this frame's submissions of the
    // picked object, then calls the callbacks of the requests that frame carried.
    void resolveReadback(uint32_t currentFrame);

    // At the end of every frame: drops its submissions but the first keptPicks ids, the retained batches'
    // (SubmittedObjects), and activates the requests made so far for the next frame.
    void clearObjectsToMousePick(uint32_t keptPicks);

    // Moves the ids of the volume surfaces submitted so far, which a change of the batches' ids ahead of them did
    void shiftCandidateIds(uint32_t shift);

    void setViewportExtent(vk::Extent2D viewportExtent);

    void setViewportPos(ImVec2 viewportPos);

    // The size the picking view's image is displayed at, in the same ImGui screen coordinates as its position and the cursor.
    // It differs from the viewport extent (the picking image's pixels) wherever window coordinates aren't pixels.
    void setViewportDisplaySize(ImVec2 viewportDisplaySize);

    // Whether the picking view is the UI element under the cursor, rather than covered by another window.
    void setSceneHovered(bool sceneHovered);

    // sceneDescriptorSet is the frame's scene set (set 0), which holds the object table and draw slots the runs index.
    // Renderer3D builds the runs from the pick list: plainRuns for the objects drawn as opaque, alphaTestedRuns
    // (grouped by material too) for those whose texture cuts them out, volumeRuns for the volume surfaces' chunks.
    void render(const RenderInfo* renderInfo,
                const std::shared_ptr<PipelineManager>& pipelineManager,
                vk::DescriptorSet sceneDescriptorSet,
                std::span<const DrawRun> plainRuns,
                std::span<const DrawRun> alphaTestedRuns,
                std::span<const DrawRun> volumeRuns) const;

    // Once the command buffer recordReadback recorded into is submitted: the frame's requests go with it. Without it,
    // they wait for the next frame that picks.
    void submitted();

    // Records the one-pixel copy under the cursor into the frame's command buffer, after the picking pass has ended.
    // Only the host read after the frame completes uses the result. Also updates canMousePick.
    void recordReadback(const std::shared_ptr<CommandBuffer>& commandBuffer,
                        vk::Image image,
                        uint32_t currentFrame);

  protected:
    // Drops pending pick requests without calling them, so an application waiting on one at shutdown gets no callback.
    void destroyVulkanObjects() override;

  private:
    // Only Renderer3D submits to the pick list, since each render submission needs the object table slot it gave it,
    // and it reads the list to build the picking draws.
    friend class Renderer3D;

    // Whether this frame's submissions are picked: always in continuous mode, otherwise only with a request active.
    [[nodiscard]] bool isPicking() const;

    // The pixel of the picking image under the cursor; nullopt when it is not over the scene. The same throughout a
    // frame's rendering.
    [[nodiscard]] std::optional<glm::ivec2> findCursorPixel() const;

    // Of what the picking view draws, the pixel read back and the ones around it: a matrix for its view-projection to
    // be multiplied with, whose frustum then holds just what can be picked
    [[nodiscard]] glm::mat4 getPixelZoom(glm::ivec2 pixel) const;

    // Refreshes canMousePick for a frame that skips picking.
    void updateCanMousePick();

    // The list the frame's pickable submissions enter, or null when the frame is not picking. A submission's
    // mousePicked flag, which may be null, is set to whether the object was under the cursor in the frame the readback
    // describes (see getPickResult), on every submission of that object this frame. The id the list gives is what the
    // table entry of the submission's slot must carry, which the picking shaders write.
    [[nodiscard]] PickList* getPickList();

    // Enters a volume surface submission; the picking id comes from the surface's table entry, shared by its chunks.
    // Returns 0 when the frame is not picking.
    [[nodiscard]] uint32_t renderVolumeSurface(const std::shared_ptr<VolumeSurface>& surface,
                                               bool* mousePicked);

    vk::Extent2D m_viewportExtent { 1, 1 };

    ImVec2 m_viewportPos {0, 0};

    ImVec2 m_viewportDisplaySize {0, 0};

    bool m_sceneHovered = false;

    PickMode m_pickMode = PickMode::continuous;

    PickRequests<PickResult> m_pickRequests;

    // What a pick id can be reported as: the volume surfaces submitted, and the render objects the picking pass draws,
    // which alone are shared, so that one released after its frame is still reported
    struct PickCandidate {
      uint32_t id;
      std::shared_ptr<RenderObject> object;
      std::shared_ptr<VolumeSurface> surface;
      // PickResult::level
      uint32_t level = 0;
      // Where object is a rig's part: what is reported in its place
      std::shared_ptr<RiggedObject> rig;
    };

    PickList m_picks;
    std::vector<PickCandidate> m_candidates;

    // The matrices the latest picking pass used, for turning a depth back into a world position.
    mutable glm::mat4 m_viewMatrix { 1.0f };
    mutable glm::mat4 m_projectionMatrix { 1.0f };

    struct Pick {
      std::weak_ptr<RenderObject> renderObject;
      std::weak_ptr<VolumeSurface> volumeSurface;
      uint32_t triangleIndex;
      glm::vec3 worldPosition;
      float depth;
      uint32_t level = 0;
      std::weak_ptr<RiggedObject> riggedObject;
    };
    std::optional<Pick> m_pick;

    bool m_canMousePick = false;

    // One per frame in flight: the readback buffer (persistently mapped) and what is needed to interpret it. The
    // candidates are the frame's, swapped in so nothing is copied; they keep the objects alive for at most the frames
    // in flight after the application stops submitting them. The application's flags are not kept. The callbacks are
    // the requests the frame carries, fired when it resolves, also when the frame could not pick.
    struct ReadbackSlot {
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      const void* mapped = nullptr;
      bool pending = false;
      int32_t mouseX = 0;
      int32_t mouseY = 0;
      vk::Extent2D extent { 1, 1 };
      glm::mat4 viewMatrix { 1.0f };
      glm::mat4 projectionMatrix { 1.0f };
      std::vector<PickCandidate> candidates;
      std::vector<PickCallback> callbacks;
    };
    std::vector<ReadbackSlot> m_readbackSlots;

    // What recordReadback left for submitted: the slot, and whether the copy was recorded
    struct RecordedReadback {
      uint32_t slot = 0;
      bool copies = false;
    };
    std::optional<RecordedReadback> m_recordedReadback;

    void createReadbackSlots();

    void renderRuns(const RenderInfo* renderInfo,
                    const std::shared_ptr<PipelineManager>& pipelineManager,
                    vk::DescriptorSet sceneDescriptorSet,
                    std::span<const DrawRun> runs,
                    bool alphaTested) const;

    void storePick(const ReadbackSlot& slot,
                   const std::array<uint32_t, 4>& pixel);

    [[nodiscard]] static glm::vec3 getWorldPosition(const ReadbackSlot& slot,
                                                    float depth);

    static void recordPixelCopy(const CommandBuffer& commandBuffer,
                                vk::Image image,
                                const ReadbackSlot& slot);

    static void transitionImageForReading(const CommandBuffer& commandBuffer,
                                          vk::Image image);

    static void transitionImageForWriting(const CommandBuffer& commandBuffer,
                                          vk::Image image);

    static void makeReadbackVisibleToHost(const CommandBuffer& commandBuffer,
                                          vk::Buffer buffer);
  };

} // namespace vke

#endif //VKE_MOUSEPICKER_H
