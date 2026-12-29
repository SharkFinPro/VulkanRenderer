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
#include "utilities/RequireArgument.h"
#include <glm/ext/matrix_projection.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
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
      Buffers::createBuffer(
        m_logicalDevice,
        bufferSize,
        vk::BufferUsageFlagBits::eTransferDst,
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
        slot.buffer,
        slot.memory
      );

      // Stays mapped while the slot holds the memory
      slot.mapped = slot.memory.map();
    }
  }

  void MousePicker::destroyVulkanObjects()
  {
    m_pickRequests = {};
    m_renderObjectsToMousePick.clear();
    m_mousePickingFlags.clear();
    m_pick.reset();

    // Each buffer before the memory it is bound to
    for (auto& slot : m_readbackSlots)
    {
      slot.mapped = nullptr;
      slot.callbacks.clear();
      slot.entries.clear();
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

  bool MousePicker::isPicking() const
  {
    return m_pickMode == PickMode::continuous || m_pickRequests.hasActive();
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

    // Whichever was picked has been destroyed
    if (!renderObject && !volumeSurface)
    {
      return std::nullopt;
    }

    return PickResult {
      .renderObject = std::move(renderObject),
      .volumeSurface = std::move(volumeSurface),
      .triangleIndex = m_pick->triangleIndex,
      .worldPosition = m_pick->worldPosition,
      .depth = m_pick->depth
    };
  }

  void MousePicker::beginFrame()
  {
    m_canMousePick = false;
    m_pick.reset();
  }

  void MousePicker::clearObjectsToMousePick()
  {
    m_renderObjectsToMousePick.clear();

    m_pickRequests.promote();

    // Ids restart at 1 each frame, and the pointers belong to the application, which may free them once it stops
    // submitting an object.
    m_mousePickingFlags.clear();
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

  uint32_t MousePicker::renderObject(const std::shared_ptr<RenderObject>& renderObject,
                                     bool* mousePicked,
                                     const uint32_t slot)
  {
    if (!isPicking())
    {
      if (mousePicked)
      {
        *mousePicked = false;
      }

      return 0;
    }

    const auto objectID = static_cast<uint32_t>(m_renderObjectsToMousePick.size()) + 1;
    m_renderObjectsToMousePick.push_back({ renderObject, slot });
    m_mousePickingFlags.push_back(mousePicked);

    if (mousePicked)
    {
      *mousePicked = false;
    }

    return objectID;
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

    const auto objectID = static_cast<uint32_t>(m_renderObjectsToMousePick.size()) + 1;
    m_renderObjectsToMousePick.push_back({ nullptr, 0, surface });
    m_mousePickingFlags.push_back(mousePicked);

    if (mousePicked)
    {
      *mousePicked = false;
    }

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

    // Before the entries are dropped, so a picked object the application has already released is still reported.
    // m_pick was reset for this frame, so a slot that could not pick reports nothing.
    if (!slot.callbacks.empty())
    {
      PickRequests<PickResult>::fire(slot.callbacks, getPickResult());
    }

    // Drops the objects; the vector keeps its capacity for the next swap.
    slot.entries.clear();
  }

  void MousePicker::storePick(const ReadbackSlot& slot,
                              const std::array<uint32_t, 4>& pixel)
  {
    const auto [objectID, triangleIndex, depthBits, _] = pixel;

    if (objectID == 0 || objectID > slot.entries.size())
    {
      return;
    }

    float depth;
    std::memcpy(&depth, &depthBits, sizeof(depth));

    const PickEntry& entry = slot.entries[objectID - 1];

    m_pick = Pick {
      .renderObject = entry.object,
      .volumeSurface = entry.surface,
      .triangleIndex = triangleIndex,
      .worldPosition = getWorldPosition(slot, depth),
      .depth = depth
    };

    flagCurrentSubmissions(entry.object.get(), entry.surface.get());
  }

  void MousePicker::flagCurrentSubmissions(const RenderObject* pickedObject,
                                           const VolumeSurface* pickedSurface)
  {
    // The ids belong to an earlier frame, so match this frame's submissions by object or surface.
    for (size_t i = 0; i < m_renderObjectsToMousePick.size(); i++)
    {
      const PickEntry& entry = m_renderObjectsToMousePick[i];

      if (entry.object.get() == pickedObject && entry.surface.get() == pickedSurface && m_mousePickingFlags[i])
      {
        *m_mousePickingFlags[i] = true;
      }
    }
  }

  void MousePicker::recordReadback(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                   const vk::Image image,
                                   const uint32_t currentFrame)
  {
    // Checked even with nothing to pick, so canMousePick() still says whether the cursor is over the scene.
    const std::optional<glm::ivec2> pixel = findCursorPixel();

    m_canMousePick = pixel.has_value();

    auto& slot = m_readbackSlots[currentFrame];

    // The frame's requests resolve with it, with nothing when it could not pick.
    m_pickRequests.take(slot.callbacks);

    if (!pixel || m_renderObjectsToMousePick.empty())
    {
      return;
    }

    slot.pending = true;
    slot.mouseX = pixel->x;
    slot.mouseY = pixel->y;
    slot.extent = m_viewportExtent;
    slot.viewMatrix = m_viewMatrix;
    slot.projectionMatrix = m_projectionMatrix;

    // The slot's previous entries were resolved and cleared, so this hands back an empty vector with capacity.
    slot.entries.swap(m_renderObjectsToMousePick);

    // An identifier buffer rather than a ray query: it works without ray tracing and matches exactly what was
    // rasterized.
    recordPixelCopy(*commandBuffer, image, slot);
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
    // The rows of a Vulkan framebuffer follow NDC y, as glm assumes of its window coordinates
    const glm::vec4 viewport(0.0f, 0.0f, static_cast<float>(m_viewportExtent.width),
                             static_cast<float>(m_viewportExtent.height));

    return glm::pickMatrix(glm::vec2(pixel) + 0.5f, glm::vec2(3.0f), viewport);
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