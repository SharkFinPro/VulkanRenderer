#include "SwapChain.h"
#include "Surface.h"
#include "SurfaceFormat.h"
#include "Window.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/renderingManager/ImageResource.h"
#include "utilities/Images.h"
#include <limits>
#include <algorithm>
#include <iostream>
#include <utility>

namespace vke {

  namespace {

    // Attachment sizes are rounded up to a multiple of this, so most steps of a window resize can keep them
    constexpr uint32_t ATTACHMENT_SIZE_STEP = 256;

    uint32_t roundAttachmentSize(const uint32_t size)
    {
      return (size + ATTACHMENT_SIZE_STEP - 1) / ATTACHMENT_SIZE_STEP * ATTACHMENT_SIZE_STEP;
    }

    // Every resize makes a new swapchain, so only the first format and a changed one are reported
    void reportSurfaceFormat(const vk::SurfaceFormatKHR& chosen,
                             const vk::SurfaceFormatKHR* previous)
    {
      if (previous && *previous == chosen)
      {
        return;
      }

      std::cout << "Swapchain format: " << vk::to_string(chosen.format) << ", " << vk::to_string(chosen.colorSpace)
                << std::endl;

      if (!showsDisplayColorsUnchanged(chosen))
      {
        std::cerr << "Warning: the surface offers no 8-bit UNORM format with the sRGB nonlinear color space; "
                     "colors may look wrong" << std::endl;
      }
    }

  } // namespace

  SwapChain::SwapChain(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const std::shared_ptr<Window>& window,
                       const std::shared_ptr<Surface>& surface,
                       const vk::CommandPool commandPool,
                       const PresentMode preference,
                       SwapChain* previous)
  {
    createSwapChain(logicalDevice, window, surface, preference, previous);

    createImageViews(logicalDevice);

    createImageResources(logicalDevice, commandPool, previous);
  }

  vk::Extent2D SwapChain::chooseSwapExtent(const vk::SurfaceCapabilitiesKHR& capabilities,
                                           const std::shared_ptr<Window>& window)
  {
    if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max())
    {
      return capabilities.currentExtent;
    }

    int width, height;
    window->getFramebufferSize(&width, &height);

    const vk::Extent2D actualExtent {
      .width = std::clamp(static_cast<uint32_t>(width),
                          capabilities.minImageExtent.width,
                          capabilities.maxImageExtent.width),
      .height = std::clamp(static_cast<uint32_t>(height),
                           capabilities.minImageExtent.height,
                           capabilities.maxImageExtent.height)
    };

    return actualExtent;
  }

  uint32_t SwapChain::chooseSwapImageCount(const vk::SurfaceCapabilitiesKHR& capabilities)
  {
    const uint32_t imageCount = capabilities.minImageCount + 1;

    const bool imageCountExceeded = capabilities.maxImageCount > 0 &&
                                    imageCount > capabilities.maxImageCount;

    return imageCountExceeded ? capabilities.maxImageCount : imageCount;
  }

  void SwapChain::createSwapChain(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                  const std::shared_ptr<Window>& window,
                                  const std::shared_ptr<Surface>& surface,
                                  const PresentMode preference,
                                  const SwapChain* previous)
  {
    const SwapChainSupportDetails swapChainSupport = logicalDevice->getPhysicalDevice()->getSwapChainSupport();

    const vk::SurfaceFormatKHR surfaceFormat = chooseSurfaceFormat(swapChainSupport.formats);
    const vk::PresentModeKHR presentMode = choosePresentMode(preference, swapChainSupport.presentModes);
    const vk::Extent2D extent = chooseSwapExtent(swapChainSupport.capabilities, window);
    const uint32_t imageCount = chooseSwapImageCount(swapChainSupport.capabilities);

    const auto indices = logicalDevice->getPhysicalDevice()->getQueueFamilies();
    const uint32_t queueFamilyIndices[] = {
      indices.graphicsFamily.value(),
      indices.presentFamily.value()
    };

    const bool concurrentSharing = indices.graphicsFamily != indices.presentFamily;

    const vk::SwapchainCreateInfoKHR createInfo {
      .surface = surface->getSurface(),
      .minImageCount = imageCount,
      .imageFormat = surfaceFormat.format,
      .imageColorSpace = surfaceFormat.colorSpace,
      .imageExtent = extent,
      .imageArrayLayers = 1,
      .imageUsage = vk::ImageUsageFlagBits::eColorAttachment,
      .imageSharingMode = concurrentSharing ? vk::SharingMode::eConcurrent : vk::SharingMode::eExclusive,
      .queueFamilyIndexCount = concurrentSharing ? 2u : 1u,
      .pQueueFamilyIndices = concurrentSharing ? queueFamilyIndices : nullptr,
      .preTransform = swapChainSupport.capabilities.currentTransform,
      .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
      .presentMode = presentMode,
      .clipped = vk::True,
      .oldSwapchain = previous ? previous->getSwapChain() : nullptr
    };

    m_swapchain = logicalDevice->createSwapchain(createInfo);

    m_swapChainImages = m_swapchain.getImages();
    m_surfaceFormat = surfaceFormat;
    m_swapChainExtent = extent;
    m_presentMode = presentMode;

    reportSurfaceFormat(surfaceFormat, previous ? &previous->m_surfaceFormat : nullptr);
  }

  void SwapChain::createImageViews(const std::shared_ptr<LogicalDevice>& logicalDevice)
  {
    m_swapChainImageViews.reserve(m_swapChainImages.size());

    for (const auto& image : m_swapChainImages)
    {
      m_swapChainImageViews.push_back(
        Images::createImageView(
          logicalDevice,
          image,
          m_surfaceFormat.format,
          vk::ImageAspectFlagBits::eColor,
          1,
          vk::ImageViewType::e2D,
          1
        )
      );
    }
  }

  void SwapChain::createImageResources(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                       const vk::CommandPool commandPool,
                                       SwapChain* previous)
  {
    m_attachmentExtent = vk::Extent2D {
      .width = roundAttachmentSize(m_swapChainExtent.width),
      .height = roundAttachmentSize(m_swapChainExtent.height)
    };

    if (previous && reuseImageResources(*previous))
    {
      return;
    }

    const ImageResourceConfig imageResourceConfig {
      .logicalDevice = logicalDevice,
      .extent = m_attachmentExtent,
      .commandPool = commandPool,
      .colorFormat = m_surfaceFormat.format,
      .depthFormat = logicalDevice->getPhysicalDevice()->findDepthFormat(),
      .numSamples = logicalDevice->getPhysicalDevice()->getMsaaSamples()
    };

    auto colorImageResourceConfig = imageResourceConfig;
    colorImageResourceConfig.imageResourceType = ImageResourceType::Color;

    auto depthImageResourceConfig = imageResourceConfig;
    depthImageResourceConfig.imageResourceType = ImageResourceType::Depth;

    const auto numImages = m_swapChainImages.size();
    m_colorImageResources.reserve(numImages);
    m_depthImageResources.reserve(numImages);

    for (size_t i = 0; i < numImages; ++i)
    {
      m_colorImageResources.emplace_back(colorImageResourceConfig);
      m_depthImageResources.emplace_back(depthImageResourceConfig);
    }
  }

  bool SwapChain::reuseImageResources(SwapChain& previous)
  {
    if (previous.m_attachmentExtent != m_attachmentExtent ||
        previous.m_surfaceFormat.format != m_surfaceFormat.format ||
        previous.m_colorImageResources.size() < m_swapChainImages.size())
    {
      return false;
    }

    m_colorImageResources = std::move(previous.m_colorImageResources);
    m_depthImageResources = std::move(previous.m_depthImageResources);

    return true;
  }

  void SwapChain::transitionImagePreRender(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                           const vk::Image image)
  {
    // srcStageMask chains after the image-acquire semaphore wait (eColorAttachmentOutput).
    const vk::ImageMemoryBarrier2 imageMemoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .srcAccessMask = vk::AccessFlagBits2::eNone,
      .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .oldLayout = vk::ImageLayout::eUndefined,
      .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &imageMemoryBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  void SwapChain::transitionImagePostRender(const std::shared_ptr<CommandBuffer>& commandBuffer,
                                            const vk::Image image)
  {
    // No destination scope: visibility to the presentation engine is handled by the
    // render-finished semaphore signal.
    const vk::ImageMemoryBarrier2 imageMemoryBarrier {
      .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
      .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
      .dstStageMask = vk::PipelineStageFlagBits2::eNone,
      .dstAccessMask = vk::AccessFlagBits2::eNone,
      .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .newLayout = vk::ImageLayout::ePresentSrcKHR,
      .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
      .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
      .image = image,
      .subresourceRange = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
      }
    };

    const vk::DependencyInfo dependencyInfo {
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &imageMemoryBarrier
    };

    commandBuffer->pipelineBarrier(dependencyInfo);
  }

  PresentMode SwapChain::getPresentMode() const
  {
    return toPresentMode(m_presentMode);
  }

  vk::Format SwapChain::getImageFormat() const
  {
    return m_surfaceFormat.format;
  }

  vk::Extent2D SwapChain::getExtent() const
  {
    return m_swapChainExtent;
  }

  vk::SwapchainKHR SwapChain::getSwapChain() const
  {
    return *m_swapchain;
  }

  const std::vector<vk::raii::ImageView>& SwapChain::getImageViews() const
  {
    return m_swapChainImageViews;
  }

  const std::vector<vk::Image>& SwapChain::getImages() const
  {
    return m_swapChainImages;
  }

  void SwapChain::beginRendering(const uint32_t imageIndex,
                                 const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    static constexpr vk::ClearValue s_clearColor = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f);
    static constexpr vk::ClearValue s_clearDepth = vk::ClearDepthStencilValue{
      .depth = 1.0f,
      .stencil = 0
    };

    transitionImagePreRender(commandBuffer, m_swapChainImages.at(imageIndex));

    vk::RenderingAttachmentInfo colorRenderingAttachmentInfo {
      .imageView = m_colorImageResources.at(imageIndex).getImageView(),
      .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .resolveMode = vk::ResolveModeFlagBits::eAverage,
      .resolveImageView = m_swapChainImageViews.at(imageIndex),
      .resolveImageLayout = vk::ImageLayout::eColorAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eStore,
      .clearValue = s_clearColor
    };

    vk::RenderingAttachmentInfo depthRenderingAttachmentInfo {
      .imageView = m_depthImageResources.at(imageIndex).getImageView(),
      .imageLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
      .loadOp = vk::AttachmentLoadOp::eClear,
      .storeOp = vk::AttachmentStoreOp::eDontCare,
      .clearValue = s_clearDepth
    };

    const vk::RenderingInfo renderingInfo {
      .renderArea = {
        .offset = {0, 0},
        .extent = m_swapChainExtent,
      },
      .layerCount = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments = &colorRenderingAttachmentInfo,
      .pDepthAttachment = &depthRenderingAttachmentInfo,
    };

    commandBuffer->beginRendering(renderingInfo);
  }

  void SwapChain::endRendering(const uint32_t imageIndex,
                               const std::shared_ptr<CommandBuffer>& commandBuffer) const
  {
    commandBuffer->endRendering();

    transitionImagePostRender(commandBuffer, m_swapChainImages.at(imageIndex));
  }

} // namespace vke