#include "MousePicker.h"
#include "components/assets/objects/Material.h"
#include "components/assets/objects/Model.h"
#include "components/assets/objects/Mesh.h"
#include "components/assets/objects/RenderObject.h"
#include "components/assets/volume/VolumeSurface.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "utilities/Buffers.h"
#include "utilities/Frustum.h"
#include "utilities/RequireArgument.h"
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vke {

  MousePicker::MousePicker(std::shared_ptr<LogicalDevice> logicalDevice)
    : DeviceObject(std::move(logicalDevice))
  {
    createReadbackSlots();
  }

  void MousePicker::createReadbackSlots()
  {
    constexpr vk::DeviceSize bufferSize = sizeof(uint32_t) * 4;

    const uint32_t slotCount = m_logicalDevice->getMaxFramesInFlight();
    m_readbackSlots.resize(slotCount);

    for (auto& slot : m_readbackSlots)
    {
      Buffers::createReadbackBuffer(m_logicalDevice, bufferSize, slot.buffer, slot.memory);

      // Stays mapped while the slot holds the memory
      slot.mapped = slot.memory.map();
    }
  }

  void MousePicker::destroyVulkanObjects()
  {
    m_pickRequests = {};
    m_picks.clear();
    m_candidates.clear();
    m_pick.reset();

    // Each buffer before the memory it is bound to
    for (auto& slot : m_readbackSlots)
    {
      slot.mapped = nullptr;
      slot.callbacks.clear();
      slot.candidates.clear();
      slot.buffer.clear();
      slot.memory.clear();
    }

    m_readbackSlots.clear();
  }

  void MousePicker::setPickMode(const PickMode pickMode)
  {
    m_pickMode = pickMode;
  }

  PickMode MousePicker::getPickMode() const
  {
    return m_pickMode;
  }

  void MousePicker::requestPick(PickCallback callback)
  {
    requireActive("MousePicker::requestPick");
    requireArgument(callback, "MousePicker::requestPick", "callback");

    m_pickRequests.request(std::move(callback));
  }

  bool MousePicker::hasActiveRequest() const
  {
    return m_pickRequests.hasActive();
  }

  bool MousePicker::isPicking() const
  {
    return m_pickMode == PickMode::continuous || hasActiveRequest();
  }

  void MousePicker::updateCanMousePick()
  {
    m_canMousePick = findCursorPixel().has_value();
  }

  bool MousePicker::canMousePick() const
  {
    return m_canMousePick;
  }

  std::optional<PickResult> MousePicker::getPickResult() const
  {
    if (!m_pick)
    {
      return std::nullopt;
    }

    auto renderObject = m_pick->renderObject.lock();
    auto volumeSurface = m_pick->volumeSurface.lock();
    auto riggedObject = m_pick->riggedObject.lock();

    // Whichever was picked has been destroyed
    if (!renderObject && !riggedObject && !volumeSurface)
    {
      return std::nullopt;
    }

    return PickResult {
      .renderObject = std::move(renderObject),
      .riggedObject = std::move(riggedObject),
      .volumeSurface = std::move(volumeSurface),
      .triangleIndex = m_pick->triangleIndex,
      .worldPosition = m_pick->worldPosition,
      .depth = m_pick->depth,
      .level = m_pick->level
    };
  }

  void MousePicker::beginFrame()
  {
    m_canMousePick = false;
    m_pick.reset();
    m_recordedReadback.reset();
  }

  void MousePicker::clearObjectsToMousePick(const uint32_t keptPicks)
  {
    m_candidates.clear();

    m_pickRequests.promote();

    // Ids restart after the batches' each frame
    m_picks.truncate(keptPicks);
  }

  void MousePicker::shiftCandidateIds(const uint32_t shift)
  {
    for (PickCandidate& candidate : m_candidates)
    {
      candidate.id += shift;
    }
  }

  void MousePicker::setViewportExtent(const vk::Extent2D viewportExtent)
  {
    m_viewportExtent = viewportExtent;
  }

  void MousePicker::setViewportPos(const ImVec2 viewportPos)
  {
    m_viewportPos = viewportPos;
  }

  void MousePicker::setViewportDisplaySize(const ImVec2 viewportDisplaySize)
  {
    m_viewportDisplaySize = viewportDisplaySize;
  }

  void MousePicker::setSceneHovered(const bool sceneHovered)
  {
    m_sceneHovered = sceneHovered;
  }

  PickList* MousePicker::getPickList()
  {
    return isPicking() ? &m_picks : nullptr;
  }

  uint32_t MousePicker::renderVolumeSurface(const std::shared_ptr<VolumeSurface>& surface,
                                            bool* mousePicked)
  {
    if (!isPicking())
    {
      if (mousePicked)
      {
        *mousePicked = false;
      }

      return 0;
    }

    const uint32_t objectID = m_picks.add(PickList::s_noSlot, mousePicked, surface.get());
    m_candidates.push_back({ objectID, nullptr, surface });

    return objectID;
  }

  void MousePicker::render(const RenderInfo* renderInfo,
                           const std::shared_ptr<PipelineManager>& pipelineManager,
                           const vk::DescriptorSet sceneDescriptorSet,
                           const std::span<const DrawRun> plainRuns,
                           const std::span<const DrawRun> alphaTestedRuns,
                           const std::span<const DrawRun> volumeRuns) const
  {
    m_viewMatrix = renderInfo->viewMatrix;
    m_projectionMatrix = renderInfo->getProjectionMatrix();

    renderRuns(renderInfo, pipelineManager, sceneDescriptorSet, plainRuns, false);
    renderRuns(renderInfo, pipelineManager, sceneDescriptorSet, alphaTestedRuns, true);

    if (!volumeRuns.empty())
    {
      constexpr auto pipelineType = PipelineType::volumeSurfaceMousePicking;

      pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, pipelineType);

      pipelineManager->bindGraphicsPipelineDescriptorSet(renderInfo->commandBuffer, pipelineType, sceneDescriptorSet, 0);

      for (const DrawRun& run : volumeRuns)
      {
        run.mesh->draw(renderInfo->commandBuffer, run.firstInstance, run.instanceCount);
      }
    }
  }

  void MousePicker::renderRuns(const RenderInfo* renderInfo,
                               const std::shared_ptr<PipelineManager>& pipelineManager,
                               const vk::DescriptorSet sceneDescriptorSet,
                               const std::span<const DrawRun> runs,
                               const bool alphaTested) const
  {
    if (runs.empty())
    {
      return;
    }

    const auto pipelineType = alphaTested ? PipelineType::mousePickingAlphaTested : PipelineType::mousePicking;

    PipelineVariant bound = variantOf(runs.front());

    pipelineManager->bindGraphicsPipeline(renderInfo->commandBuffer, pipelineType, bound);

    pipelineManager->bindGraphicsPipelineDescriptorSet(renderInfo->commandBuffer, pipelineType, sceneDescriptorSet, 0);

    // Only alpha-tested picking samples a texture, so only it needs a material set
    const Material* boundMaterial = nullptr;

    for (const DrawRun& run : runs)
    {
      pipelineManager->bindVariant(renderInfo->commandBuffer, pipelineType, variantOf(run), bound);

      if (alphaTested && run.material != boundMaterial)
      {
        boundMaterial = run.material;

        pipelineManager->bindGraphicsPipelineDescriptorSet(
          renderInfo->commandBuffer,
          pipelineType,
          boundMaterial->getDescriptorSet(renderInfo->currentFrame),
          1
        );
      }

      run.model->draw(renderInfo->commandBuffer, run.firstInstance, run.instanceCount, run.level);
    }
  }

  void MousePicker::resolveReadback(const uint32_t currentFrame)
  {
    auto& slot = m_readbackSlots[currentFrame];

    if (!slot.pending && slot.callbacks.empty())
    {
      return;
    }

    if (slot.pending)
    {
      slot.pending = false;

      std::array<uint32_t, 4> pixel {};
      std::memcpy(pixel.data(), slot.mapped, sizeof(pixel));

      storePick(slot, pixel);
    }

    // Before the candidates are dropped, so a picked object the application has already released is still reported.
    // m_pick was reset for this frame, so a slot that could not pick reports nothing.
    if (!slot.callbacks.empty())
    {
      PickRequests<PickResult>::fire(slot.callbacks, getPickResult());
    }

    // Drops the objects; the vector keeps its capacity for the next swap.
    slot.candidates.clear();
  }

  void MousePicker::storePick(const ReadbackSlot& slot,
                              const std::array<uint32_t, 4>& pixel)
  {
    const auto [objectID, triangleIndex, depthBits, _] = pixel;

    const auto found = std::ranges::find(slot.candidates, objectID, &PickCandidate::id);

    // Id 0 is empty space, which no candidate has
    if (found == slot.candidates.end())
    {
      return;
    }

    float depth;
    std::memcpy(&depth, &depthBits, sizeof(depth));

    m_pick = Pick {
      // A rig's part is never reported itself
      .renderObject = found->rig ? std::shared_ptr<RenderObject>() : found->object,
      .volumeSurface = found->surface,
      .triangleIndex = triangleIndex,
      .worldPosition = getWorldPosition(slot, depth),
      .depth = depth,
      .level = found->level,
      .riggedObject = found->rig
    };

    // The ids belong to an earlier frame, so this frame's submissions are matched by object or surface
    m_picks.flag(found->object ? static_cast<const void*>(found->object.get()) : found->surface.get());
  }

  void MousePicker::recordReadback(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   const vk::Image image,
                                   const uint32_t currentFrame)
  {
    // Checked even with nothing to pick, so canMousePick() still says whether the cursor is over the scene.
    const std::optional<glm::ivec2> pixel = findCursorPixel();

    m_canMousePick = pixel.has_value();

    m_recordedReadback = RecordedReadback { .slot = currentFrame, .copies = pixel && !m_picks.empty() };

    if (!m_recordedReadback->copies)
    {
      return;
    }

    auto& slot = m_readbackSlots[currentFrame];
    slot.mouseX = pixel->x;
    slot.mouseY = pixel->y;
    slot.extent = m_viewportExtent;
    slot.viewMatrix = m_viewMatrix;
    slot.projectionMatrix = m_projectionMatrix;

    // An identifier buffer rather than a ray query: it works without ray tracing and matches exactly what was
    // rasterized.
    recordPixelCopy(*commandBuffer, image, slot);
  }

  void MousePicker::submitted()
  {
    if (!m_recordedReadback)
    {
      return;
    }

    auto& slot = m_readbackSlots[m_recordedReadback->slot];

    // The frame's requests resolve with it, with nothing when it could not pick
    m_pickRequests.take(slot.callbacks);

    if (m_recordedReadback->copies)
    {
      slot.pending = true;

      // The slot's previous candidates were resolved and cleared, so this hands back an empty vector with capacity
      slot.candidates.swap(m_candidates);
    }

    m_recordedReadback.reset();
  }

  std::optional<glm::ivec2> MousePicker::findCursorPixel() const
  {
    const ImVec2 mousePos = ImGui::GetIO().MousePos;

    // ImGui reports an invalid position when no mouse is available/positioned (e.g. this frame's window lost the
    // mouse). The cursor can also lie within the scene image while another window covers it there.
    if (!m_sceneHovered || m_viewportExtent.width == 0 || m_viewportExtent.height == 0 ||
        m_viewportDisplaySize.x <= 0.0f || m_viewportDisplaySize.y <= 0.0f || !ImGui::IsMousePosValid(&mousePos))
    {
      return std::nullopt;
    }

    // Both mousePos and m_viewportPos are absolute screen coordinates, so this holds whichever OS window (main or
    // a detached viewport) the cursor and the scene image are actually in. The offset is then scaled from the size
    // the image is displayed at to the picking image's pixels, which differ on high-density displays.
    const float scaleX = static_cast<float>(m_viewportExtent.width) / m_viewportDisplaySize.x;
    const float scaleY = static_cast<float>(m_viewportExtent.height) / m_viewportDisplaySize.y;

    const float pixelX = std::floor((mousePos.x - m_viewportPos.x) * scaleX);
    const float pixelY = std::floor((mousePos.y - m_viewportPos.y) * scaleY);

    // Checked as floats so a cursor far outside the image can't overflow the conversion to a pixel index.
    if (pixelX >= 0.0f && pixelX < static_cast<float>(m_viewportExtent.width) &&
        pixelY >= 0.0f && pixelY < static_cast<float>(m_viewportExtent.height))
    {
      return glm::ivec2(static_cast<int32_t>(pixelX), static_cast<int32_t>(pixelY));
    }

    return std::nullopt;
  }

  glm::mat4 MousePicker::getPixelZoom(const glm::ivec2 pixel) const
  {
    return pixelZoom(pixel, { static_cast<float>(m_viewportExtent.width), static_cast<float>(m_viewportExtent.height) });
  }

  glm::vec3 MousePicker::getWorldPosition(const ReadbackSlot& slot,
                                          const float depth)
  {
    // The projection already flips Y for Vulkan, so framebuffer rows map straight to NDC y.
    const glm::vec4 ndc {
      2.0f * (static_cast<float>(slot.mouseX) + 0.5f) / static_cast<float>(slot.extent.width) - 1.0f,
      2.0f * (static_cast<float>(slot.mouseY) + 0.5f) / static_cast<float>(slot.extent.height) - 1.0f,
      depth,
      1.0f
    };

    const glm::vec4 world = glm::inverse(slot.projectionMatrix * slot.viewMatrix) * ndc;

    return glm::vec3(world) / world.w;
  }

  void MousePicker::recordPixelCopy(const CommandBuffer& commandBuffer,
                                    const vk::Image image,
                                    const ReadbackSlot& slot)
  {
    transitionImageForReading(commandBuffer, image);

    const vk::BufferImageCopy region {
      .bufferOffset = 0,
      .bufferRowLength = 0,
      .bufferImageHeight = 0,
      .imageSubresource = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .imageOffset = { slot.mouseX, slot.mouseY, 0 },
      .imageExtent = { 1, 1, 1 }
    };

    commandBuffer.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, *slot.buffer, region);

    transitionImageForWriting(commandBuffer, image);

    makeReadbackVisibleToHost(commandBuffer, *slot.buffer);
  }

  void MousePicker::makeReadbackVisibleToHost(const CommandBuffer& commandBuffer,
                                              const vk::Buffer buffer)
  {
    const vk::BufferMemoryBarrier2 bufferMemoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
      .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eHost,
      .dstAccessMask = vk::AccessFlagBits2::eHostRead,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .buffer = buffer,
      .offset = 0,
      .size = vk::WholeSize
    };

    const vk::DependencyInfo dependencyInfo {
      .bufferMemoryBarrierCount = 1,
      .pBufferMemoryBarriers = &bufferMemoryBarrier
    };

    commandBuffer.pipelineBarrier(dependencyInfo);
  }

  void MousePicker::transitionImageForReading(const CommandBuffer& commandBuffer,
                                              const vk::Image image)
  {
    const vk::ImageMemoryBarrier2 imageMemoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
      .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
      .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .newLayout = vk::ImageLayout::eTransferSrcOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &imageMemoryBarrier
    };

    commandBuffer.pipelineBarrier(dependencyInfo);
  }

  void MousePicker::transitionImageForWriting(const CommandBuffer& commandBuffer,
                                              const vk::Image image)
  {
    const vk::ImageMemoryBarrier2 imageMemoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
      .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
      .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
      .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &imageMemoryBarrier
    };

    commandBuffer.pipelineBarrier(dependencyInfo);
  }
} // namespace vke