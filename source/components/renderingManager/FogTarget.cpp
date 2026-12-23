#include "FogTarget.h"
#include "RenderTargetFormats.h"
#include "RenderTargetLayouts.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Buffers.h"
#include "utilities/Images.h"
#include <array>
#include <cstring>
#include <utility>

namespace vke {

  namespace {

    // Bindings 1 to 5, in RenderTargetLayouts' order
    std::array<vk::DescriptorImageInfo, 5> fogImages(const RenderTargetLayouts& layouts,
                                                     const vk::ImageView scattering,
                                                     const vk::ImageView integrated,
                                                     const vk::ImageView depthView,
                                                     const vk::ImageView sceneView)
    {
      const auto general = vk::ImageLayout::eGeneral;

      return {{
        { .imageView = scattering, .imageLayout = general },
        { .imageView = integrated, .imageLayout = general },
        {
          .sampler = layouts.getSampler(),
          .imageView = integrated,
          .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal
        },
        {
          .sampler = layouts.getMaskSampler(),
          .imageView = depthView,
          .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal
        },
        { .imageView = sceneView, .imageLayout = general }
      }};
    }

  } // namespace


  FogTarget::FogTarget(const std::shared_ptr<LogicalDevice>& logicalDevice,
                       const RenderTargetLayouts& layouts,
                       const vk::Extent2D viewExtent,
                       const vk::ImageView depthView,
                       const std::span<const vk::ImageView> sceneViews)
    : m_grid(fogGrid(viewExtent.width, viewExtent.height)),
      m_scattering(createVolume(logicalDevice, vk::ImageUsageFlagBits::eStorage)),
      m_integrated(createVolume(logicalDevice,
                                vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled))
  {
    logicalDevice->setObjectName(*m_scattering.image, "fogScattering");
    logicalDevice->setObjectName(*m_integrated.image, "fogIntegrated");

    createFrames(logicalDevice, layouts, sceneViews.size());

    for (size_t i = 0; i < m_frames.size(); ++i)
    {
      writeDescriptorSet(*logicalDevice, layouts, m_frames[i], depthView, sceneViews[i]);
    }
  }

  FogTarget::Volume FogTarget::createVolume(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                            const vk::ImageUsageFlags usage) const
  {
    auto [image, memory] = Images::createImage(
      logicalDevice,
      {
        .extent = { .width = m_grid.width, .height = m_grid.height, .depth = s_fogSliceCount },
        .mipLevels = 1,
        .numSamples = vk::SampleCountFlagBits::e1,
        .format = sceneColorFormat,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = usage,
        .imageType = vk::ImageType::e3D,
        .layerCount = 1,
        .properties = vk::MemoryPropertyFlagBits::eDeviceLocal
      });

    Volume volume;
    volume.memory = std::move(memory);
    volume.image = std::move(image);
    volume.view = Images::createImageView(logicalDevice, *volume.image, sceneColorFormat,
                                          vk::ImageAspectFlagBits::eColor, 1, vk::ImageViewType::e3D, 1);

    return volume;
  }

  void FogTarget::createFrames(const std::shared_ptr<LogicalDevice>& logicalDevice,
                               const RenderTargetLayouts& layouts,
                               const size_t frameCount)
  {
    const auto count = static_cast<uint32_t>(frameCount);

    const std::array<vk::DescriptorPoolSize, 3> poolSizes {{
      { vk::DescriptorType::eUniformBuffer, count },
      { vk::DescriptorType::eStorageImage, 3 * count },
      { vk::DescriptorType::eCombinedImageSampler, 2 * count }
    }};

    m_descriptorPool = logicalDevice->createDescriptorPool({
      .maxSets = count,
      .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
      .pPoolSizes = poolSizes.data()
    });

    const vk::DescriptorSetLayout setLayout = layouts.getFogDescriptorSetLayout();

    m_frames.reserve(frameCount);

    for (size_t i = 0; i < frameCount; ++i)
    {
      Frame& frame = m_frames.emplace_back();

      Buffers::createBuffer(logicalDevice, sizeof(FogUniform), vk::BufferUsageFlagBits::eUniformBuffer,
                            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                            frame.buffer, frame.memory);

      frame.mapped = frame.memory.mapMemory(0, sizeof(FogUniform), vk::MemoryMapFlags{});

      auto sets = logicalDevice->allocateDescriptorSets({
        .descriptorPool = *m_descriptorPool,
        .descriptorSetCount = 1,
        .pSetLayouts = &setLayout
      });

      // The pool frees its sets, so the handle is kept without its RAII owner
      frame.descriptorSet = sets.front().release();
    }
  }

  void FogTarget::writeDescriptorSet(const LogicalDevice& logicalDevice,
                                     const RenderTargetLayouts& layouts,
                                     const Frame& frame,
                                     const vk::ImageView depthView,
                                     const vk::ImageView sceneView) const
  {
    const vk::DescriptorBufferInfo uniform { .buffer = *frame.buffer, .offset = 0, .range = sizeof(FogUniform) };

    const auto images = fogImages(layouts, *m_scattering.view, *m_integrated.view, depthView, sceneView);

    constexpr std::array types {
      vk::DescriptorType::eStorageImage, vk::DescriptorType::eStorageImage, vk::DescriptorType::eCombinedImageSampler,
      vk::DescriptorType::eCombinedImageSampler, vk::DescriptorType::eStorageImage
    };

    std::array<vk::WriteDescriptorSet, 6> writes;
    writes[0] = {
      .dstSet = frame.descriptorSet,
      .dstBinding = 0,
      .descriptorCount = 1,
      .descriptorType = vk::DescriptorType::eUniformBuffer,
      .pBufferInfo = &uniform
    };

    for (uint32_t i = 0; i < images.size(); ++i)
    {
      writes[i + 1] = {
        .dstSet = frame.descriptorSet,
        .dstBinding = i + 1,
        .descriptorCount = 1,
        .descriptorType = types[i],
        .pImageInfo = &images[i]
      };
    }

    logicalDevice.updateDescriptorSets(writes);
  }

  FogGrid FogTarget::getGrid() const
  {
    return m_grid;
  }

  vk::Image FogTarget::getScatteringImage() const
  {
    return *m_scattering.image;
  }

  vk::Image FogTarget::getIntegratedImage() const
  {
    return *m_integrated.image;
  }

  vk::DescriptorSet FogTarget::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_frames.at(currentFrame).descriptorSet;
  }

  void FogTarget::update(const uint32_t currentFrame,
                         const FogUniform& uniform) const
  {
    std::memcpy(m_frames.at(currentFrame).mapped, &uniform, sizeof(FogUniform));
  }

  uint32_t FogTarget::advanceFrame()
  {
    return m_frame++;
  }

} // namespace vke
