#ifndef VKE_TESTS_MULTISAMPLING_H
#define VKE_TESTS_MULTISAMPLING_H

#include <source/components/renderingManager/RenderingManager.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

struct MultisamplingFlags {
  vke::Multisampling choice = vke::Multisampling::automatic;
  // Every how many frames the count flips between 1 and 4; 0 = never
  uint32_t toggleFrames = 0;
};

inline vke::Multisampling parseMultisampling(const std::string_view value)
{
  if (value == "auto")
  {
    return vke::Multisampling::automatic;
  }

  if (value == "off")
  {
    return vke::Multisampling::off;
  }

  if (value == "2")
  {
    return vke::Multisampling::x2;
  }

  if (value == "4")
  {
    return vke::Multisampling::x4;
  }

  if (value == "8")
  {
    return vke::Multisampling::x8;
  }

  throw std::invalid_argument("--msaa takes auto, off, 2, 4 or 8");
}

// Reads --msaa auto|off|2|4|8 and the hidden --msaa-toggle N; false for any other flag
inline bool parseMultisamplingFlag(const int argc,
                                   char** argv,
                                   int& i,
                                   MultisamplingFlags& flags)
{
  const std::string_view flag = argv[i];

  if (flag != "--msaa" && flag != "--msaa-toggle")
  {
    return false;
  }

  if (i + 1 >= argc)
  {
    throw std::invalid_argument(std::string(flag) + " needs a value");
  }

  const std::string value = argv[++i];

  if (flag == "--msaa")
  {
    flags.choice = parseMultisampling(value);
  }
  else
  {
    flags.toggleFrames = static_cast<uint32_t>(std::stoul(value));
  }

  return true;
}

// Before each frame
inline void toggleMultisampling(vke::RenderingManager& renderingManager,
                                const MultisamplingFlags& flags,
                                const uint32_t frame)
{
  if (flags.toggleFrames == 0 || frame == 0 || frame % flags.toggleFrames != 0)
  {
    return;
  }

  renderingManager.setMultisampling(renderingManager.getSampleCount() == vk::SampleCountFlagBits::e1
                                      ? vke::Multisampling::x4
                                      : vke::Multisampling::off);
}

#endif //VKE_TESTS_MULTISAMPLING_H
