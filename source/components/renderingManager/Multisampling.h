#ifndef VKE_MULTISAMPLING_H
#define VKE_MULTISAMPLING_H

#include <vulkan/vulkan_raii.hpp>
#include <cstdint>

namespace vke {

  // How many samples the views' scene passes take per pixel. automatic is 1 while every live view shades deferred,
  // which multisampling does nothing for, and 4 once one shades forward.
  enum class Multisampling : uint8_t { automatic, off, x2, x4, x8 };

  [[nodiscard]] constexpr bool isValidMultisampling(const Multisampling multisampling)
  {
    return multisampling <= Multisampling::x8;
  }

  // The count the choice asks for, whether or not the device has it
  [[nodiscard]] constexpr vk::SampleCountFlagBits requestedSampleCount(const Multisampling multisampling,
                                                                       const bool anyViewForward)
  {
    switch (multisampling)
    {
      case Multisampling::off: return vk::SampleCountFlagBits::e1;
      case Multisampling::x2: return vk::SampleCountFlagBits::e2;
      case Multisampling::x4: return vk::SampleCountFlagBits::e4;
      case Multisampling::x8: return vk::SampleCountFlagBits::e8;
      default: return anyViewForward ? vk::SampleCountFlagBits::e4 : vk::SampleCountFlagBits::e1;
    }
  }

  // The count in effect: the requested one, or the next lower one of the supported counts
  [[nodiscard]] constexpr vk::SampleCountFlagBits chooseSampleCount(const Multisampling multisampling,
                                                                    const vk::SampleCountFlags supported,
                                                                    const bool anyViewForward)
  {
    const vk::SampleCountFlagBits requested = requestedSampleCount(multisampling, anyViewForward);

    for (const auto count : { vk::SampleCountFlagBits::e8, vk::SampleCountFlagBits::e4, vk::SampleCountFlagBits::e2 })
    {
      if (count <= requested && (supported & count))
      {
        return count;
      }
    }

    return vk::SampleCountFlagBits::e1;
  }

} // namespace vke

#endif //VKE_MULTISAMPLING_H
