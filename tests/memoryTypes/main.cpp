// Headless checks of the memory type choice. No engine, no GPU: ctest runs this.
#include "source/utilities/MemoryTypes.h"
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <optional>

namespace {

  using P = vk::MemoryPropertyFlagBits;

  const vk::MemoryPropertyFlags DEVICE = P::eDeviceLocal;
  const vk::MemoryPropertyFlags COMBINED = P::eHostVisible | P::eHostCoherent;
  const vk::MemoryPropertyFlags CACHED = COMBINED | P::eHostCached;
  const vk::MemoryPropertyFlags INCOHERENT = P::eHostVisible | P::eHostCached;

  constexpr uint32_t ALL_TYPES = ~0u;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  vk::PhysicalDeviceMemoryProperties table(const std::initializer_list<vk::MemoryPropertyFlags> types)
  {
    vk::PhysicalDeviceMemoryProperties properties;

    for (const vk::MemoryPropertyFlags flags : types)
    {
      properties.memoryTypes[properties.memoryTypeCount++].propertyFlags = flags;
    }

    return properties;
  }

  std::optional<uint32_t> readbackType(const vk::PhysicalDeviceMemoryProperties& properties,
                                       const uint32_t typeBits = ALL_TYPES)
  {
    return vke::findMemoryTypeIndex(properties, typeBits, vke::s_readbackRequiredMemory,
                                    vke::s_readbackPreferredMemory);
  }

  void checkDiscrete()
  {
    const auto discrete = table({ DEVICE, COMBINED, CACHED, DEVICE | COMBINED });

    check(vke::findMemoryTypeIndex(discrete, ALL_TYPES, vke::s_readbackRequiredMemory) == 1u,
          "control: the required properties alone pick the write-combined type");
    check(readbackType(discrete) == 2u, "discrete: readback takes the cached type");
    check(readbackType(discrete, 0b1011u) == 1u, "discrete: a disallowed cached type falls back");
    check(readbackType(discrete, 0b1000u) == 3u, "discrete: only the allowed type is taken");
    check(!readbackType(discrete, 0b0001u), "discrete: nothing allowed is host visible");
    check(!readbackType(discrete, 0u), "no type allowed");
    check(vke::findMemoryTypeIndex(discrete, ALL_TYPES, COMBINED, DEVICE) == 3u,
          "a device-local preference takes the device-local host-visible type");
    check(vke::findMemoryTypeIndex(discrete, ALL_TYPES, DEVICE) == 0u, "no preference: the first required type");
  }

  void checkOtherDevices()
  {
    const auto unified = table({ DEVICE | COMBINED, DEVICE | CACHED });
    check(readbackType(unified) == 1u, "unified: readback takes the cached type");

    const auto uncached = table({ DEVICE, COMBINED, DEVICE | COMBINED });
    check(readbackType(uncached) == 1u, "no cached type: the first coherent one");

    const auto incoherent = table({ DEVICE, COMBINED, INCOHERENT });
    check(readbackType(incoherent) == 1u, "cached but not coherent is not taken");
    check(!readbackType(incoherent, 0b0100u), "cached but not coherent alone does not fit");

    check(!readbackType(table({})), "an empty table");
  }

} // namespace

int main()
{
  checkDiscrete();
  checkOtherDevices();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
