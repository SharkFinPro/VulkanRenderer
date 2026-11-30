// Headless checks of the GPU preference order. No engine, no GPU: ctest runs this.
#include "source/components/physicalDevice/DeviceRanking.h"
#include <cstdlib>
#include <iostream>

namespace {

  using vke::DeviceRank;
  using Type = vk::PhysicalDeviceType;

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

  constexpr vk::DeviceSize GiB = 1024ull * 1024 * 1024;

  void checkTypeOrder()
  {
    check(vke::rankDeviceType(Type::eDiscreteGpu) < vke::rankDeviceType(Type::eIntegratedGpu), "discrete before integrated");
    check(vke::rankDeviceType(Type::eIntegratedGpu) < vke::rankDeviceType(Type::eVirtualGpu), "integrated before virtual");
    check(vke::rankDeviceType(Type::eVirtualGpu) < vke::rankDeviceType(Type::eOther), "virtual before other");
    check(vke::rankDeviceType(Type::eOther) < vke::rankDeviceType(Type::eCpu), "a software implementation comes last");
  }

  void checkPreference()
  {
    const DeviceRank discrete { .type = Type::eDiscreteGpu, .rayTracing = false, .deviceLocalMemory = 4 * GiB };
    const DeviceRank integratedRayTracing { .type = Type::eIntegratedGpu, .rayTracing = true, .deviceLocalMemory = 16 * GiB };
    const DeviceRank cpu { .type = Type::eCpu, .rayTracing = true, .deviceLocalMemory = 64 * GiB };

    check(vke::isPreferredDevice(discrete, integratedRayTracing), "a discrete GPU beats an integrated one with ray tracing and more memory");
    check(!vke::isPreferredDevice(integratedRayTracing, discrete), "an integrated GPU does not replace a discrete one");
    check(vke::isPreferredDevice(integratedRayTracing, cpu), "any GPU beats a software implementation");

    const DeviceRank discreteRayTracing { .type = Type::eDiscreteGpu, .rayTracing = true, .deviceLocalMemory = 2 * GiB };
    check(vke::isPreferredDevice(discreteRayTracing, discrete), "within a type, ray tracing beats more memory");
    check(!vke::isPreferredDevice(discrete, discreteRayTracing), "within a type, more memory does not beat ray tracing");

    const DeviceRank biggerDiscrete { .type = Type::eDiscreteGpu, .rayTracing = false, .deviceLocalMemory = 12 * GiB };
    check(vke::isPreferredDevice(biggerDiscrete, discrete), "otherwise more device-local memory wins");
    check(!vke::isPreferredDevice(discrete, biggerDiscrete), "less device-local memory does not win");

    check(!vke::isPreferredDevice(discrete, discrete), "a tie keeps the device found first");
  }

} // namespace

int main()
{
  checkTypeOrder();
  checkPreference();

  std::cout << g_checks - g_failures << '/' << g_checks << " device ranking checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
