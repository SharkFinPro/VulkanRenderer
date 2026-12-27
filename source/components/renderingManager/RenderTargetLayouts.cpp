#include "RenderTargetLayouts.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include <array>
#include <cstdint>

namespace {

  [[nodiscard]] vk::SamplerCreateInfo makeSamplerInfo(const vk::Filter filter,
                                                      const vk::SamplerMipmapMode mipmapMode)
  {
    return {
      .magFilter = filter,
      .minFilter = filter,
      .mipmapMode = mipmapMode,
      .addressModeU = vk::SamplerAddressMode::eClampToEdge,
      .addressModeV = vk::SamplerAddressMode::eClampToEdge,
      .addressModeW = vk::SamplerAddressMode::eClampToEdge,
      .mipLodBias = 0.0f,
      .anisotropyEnable = vk::False,
      .maxAnisotropy = 1.0f,
      .compareEnable = vk::False,
      .compareOp = vk::CompareOp::eAlways,
      .minLod = 0.0f,
      .maxLod = 0.0f,
      .borderColor = vk::BorderColor::eIntOpaqueBlack,
      .unnormalizedCoordinates = vk::False
    };
  }

  [[nodiscard]] constexpr vk::DescriptorSetLayoutBinding makeBinding(const uint32_t binding,
                                                                     const vk::DescriptorType type,
                                                                     const vk::ShaderStageFlags stages)
  {
    return {
      .binding = binding,
      .descriptorType = type,
      .descriptorCount = 1,
      .stageFlags = stages
    };
  }

  [[nodiscard]] vk::raii::DescriptorSetLayout createLayout(
    const vke::LogicalDevice& logicalDevice,
    const vk::ArrayProxy<const vk::DescriptorSetLayoutBinding>& bindings)
  {
    return logicalDevice.createDescriptorSetLayout({
      .bindingCount = bindings.size(),
      .pBindings = bindings.data()
    });
  }

  constexpr vk::ShaderStageFlags fragment = vk::ShaderStageFlagBits::eFragment;
  constexpr vk::ShaderStageFlags raygen = vk::ShaderStageFlagBits::eRaygenKHR;

  constexpr vk::DescriptorSetLayoutBinding sampledImage =
    makeBinding(0, vk::DescriptorType::eCombinedImageSampler, fragment);

  constexpr std::array<vk::DescriptorSetLayoutBinding, 2> sampledImages {{
    sampledImage,
    makeBinding(1, vk::DescriptorType::eCombinedImageSampler, fragment)
  }};

  constexpr std::array<vk::DescriptorSetLayoutBinding, 2> storageImages {{
    makeBinding(0, vk::DescriptorType::eStorageImage, raygen | vk::ShaderStageFlagBits::eCompute),
    makeBinding(1, vk::DescriptorType::eStorageImage, raygen | vk::ShaderStageFlagBits::eCompute)
  }};

  constexpr vk::ShaderStageFlags compute = vk::ShaderStageFlagBits::eCompute;

  constexpr std::array<vk::DescriptorSetLayoutBinding, 3> exposureBindings {{
    makeBinding(0, vk::DescriptorType::eCombinedImageSampler, compute),
    makeBinding(1, vk::DescriptorType::eStorageBuffer, compute),
    makeBinding(2, vk::DescriptorType::eStorageBuffer, compute | fragment)
  }};

  // The velocity and depth images are read by the debug pass and by a later compute or fragment consumer
  constexpr std::array<vk::DescriptorSetLayoutBinding, 2> velocityImages {{
    makeBinding(0, vk::DescriptorType::eCombinedImageSampler, fragment | compute),
    makeBinding(1, vk::DescriptorType::eCombinedImageSampler, fragment | compute)
  }};

  // Read by the debug pass and by a later lighting pass
  constexpr std::array<vk::DescriptorSetLayoutBinding, 4> gbufferBindings {{
    makeBinding(0, vk::DescriptorType::eCombinedImageSampler, fragment | compute),
    makeBinding(1, vk::DescriptorType::eCombinedImageSampler, fragment | compute),
    makeBinding(2, vk::DescriptorType::eCombinedImageSampler, fragment | compute),
    makeBinding(3, vk::DescriptorType::eCombinedImageSampler, fragment | compute)
  }};

  constexpr std::array<vk::DescriptorSetLayoutBinding, 5> fogBindings {{
    makeBinding(0, vk::DescriptorType::eUniformBuffer, fragment | compute),
    makeBinding(1, vk::DescriptorType::eStorageImage, compute),
    makeBinding(2, vk::DescriptorType::eStorageImage, compute),
    makeBinding(3, vk::DescriptorType::eCombinedImageSampler, fragment),
    makeBinding(4, vk::DescriptorType::eCombinedImageSampler, fragment)
  }};

  // Defined as the ImGui Vulkan backend defines its texture sets
  constexpr vk::DescriptorSetLayoutBinding imGuiImage = makeBinding(0, vk::DescriptorType::eSampledImage, fragment);

} // namespace

namespace vke {

  RenderTargetLayouts::RenderTargetLayouts(const std::shared_ptr<LogicalDevice>& logicalDevice)
    : m_sampler(logicalDevice->createSampler(makeSamplerInfo(vk::Filter::eLinear, vk::SamplerMipmapMode::eLinear))),
      m_maskSampler(
        logicalDevice->createSampler(makeSamplerInfo(vk::Filter::eNearest, vk::SamplerMipmapMode::eNearest))),
      m_offscreenImageLayout(createLayout(*logicalDevice, sampledImage)),
      m_imGuiImageLayout(createLayout(*logicalDevice, imGuiImage)),
      m_outlineMaskLayout(createLayout(*logicalDevice, sampledImage)),
      m_rayTracingImagesLayout(createLayout(*logicalDevice, sampledImages)),
      m_exposureLayout(createLayout(*logicalDevice, exposureBindings)),
      m_velocityImagesLayout(createLayout(*logicalDevice, velocityImages)),
      m_fogLayout(createLayout(*logicalDevice, fogBindings)),
      m_gbufferLayout(createLayout(*logicalDevice, gbufferBindings))
  {
    // Its stages are ray tracing stages, which a device without ray tracing has none of
    if (logicalDevice->getPhysicalDevice()->supportsRayTracing())
    {
      m_rayTracingOutputLayout = createLayout(*logicalDevice, storageImages);
    }
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getOffscreenImageDescriptorSetLayout() const
  {
    return *m_offscreenImageLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getImGuiImageDescriptorSetLayout() const
  {
    return *m_imGuiImageLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getOutlineMaskDescriptorSetLayout() const
  {
    return *m_outlineMaskLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getRayTracingImagesDescriptorSetLayout() const
  {
    return *m_rayTracingImagesLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getRayTracingOutputDescriptorSetLayout() const
  {
    return *m_rayTracingOutputLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getExposureDescriptorSetLayout() const
  {
    return *m_exposureLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getVelocityImagesDescriptorSetLayout() const
  {
    return *m_velocityImagesLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getFogDescriptorSetLayout() const
  {
    return *m_fogLayout;
  }

  vk::DescriptorSetLayout RenderTargetLayouts::getGBufferDescriptorSetLayout() const
  {
    return *m_gbufferLayout;
  }

  vk::Sampler RenderTargetLayouts::getSampler() const
  {
    return *m_sampler;
  }

  vk::Sampler RenderTargetLayouts::getMaskSampler() const
  {
    return *m_maskSampler;
  }

} // namespace vke
