// Headless checks of the smoke particle count limits (SmokeCapacity.h). No engine, no GPU: ctest runs this.
#include "source/components/assets/particleSystems/SmokeCapacity.h"
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  constexpr uint32_t UINT32_LARGEST = std::numeric_limits<uint32_t>::max();
  constexpr uint64_t UINT64_LARGEST = std::numeric_limits<uint64_t>::max();

  // The smallest limits Vulkan guarantees
  constexpr vke::SmokeDeviceLimits MINIMUM_LIMITS {
    .maxStorageBufferRange = 1ULL << 27,
    .maxComputeWorkGroupCountX = 65535,
    .maxMemoryAllocationSize = 1ULL << 30
  };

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

  bool contains(const std::string& text,
                const char* part)
  {
    return text.find(part) != std::string::npos;
  }

  // The limits' own largest count fits, and one more is refused naming it, the limit and its value
  void checkBoundary(const vke::SmokeDeviceLimits& limits,
                     const uint32_t largest,
                     const char* limitAndValue,
                     const char* name)
  {
    check(vke::maxSmokeParticles(limits) == largest, name);
    check(vke::findSmokeCapacityProblem(largest, limits).empty(), name);

    const std::string problem = vke::findSmokeCapacityProblem(largest + 1, limits);
    const std::string asked = "numParticles " + std::to_string(largest + 1) + " ";
    const std::string allowed = "allowed is " + std::to_string(largest);

    check(contains(problem, asked.c_str()), name);
    check(contains(problem, limitAndValue), name);
    check(contains(problem, allowed.c_str()), name);
  }

  void checkEachLimit()
  {
    checkBoundary({ .maxStorageBufferRange = 3200, .maxComputeWorkGroupCountX = 65535, .maxMemoryAllocationSize = 1ULL << 30 },
                  100, "maxStorageBufferRange of 3200", "storage buffer range decides");

    checkBoundary({ .maxStorageBufferRange = 1ULL << 27, .maxComputeWorkGroupCountX = 2, .maxMemoryAllocationSize = 1ULL << 30 },
                  512, "maxComputeWorkGroupCount of 2", "workgroup count decides");

    checkBoundary({ .maxStorageBufferRange = 1ULL << 27, .maxComputeWorkGroupCountX = 65535, .maxMemoryAllocationSize = 6400 + 65536 },
                  200, "maxMemoryAllocationSize of 71936", "allocation size decides");

    const std::string groups = vke::findSmokeCapacityProblem(513, {
      .maxStorageBufferRange = 1ULL << 27, .maxComputeWorkGroupCountX = 2, .maxMemoryAllocationSize = 1ULL << 30
    });

    check(contains(groups, "needs 3 workgroups,"), "the workgroup limit is compared with workgroups");

    check(vke::maxSmokeParticles({ .maxStorageBufferRange = 1ULL << 27, .maxComputeWorkGroupCountX = 65535, .maxMemoryAllocationSize = 1 }) == 0,
          "an allocation limit under the slack allows none");
  }

  void checkMinimumLimits()
  {
    checkBoundary(MINIMUM_LIMITS, 4'194'304, "maxStorageBufferRange of 134217728", "minimum limits");

    const std::string problem = vke::findSmokeCapacityProblem(5'000'000, MINIMUM_LIMITS);

    check(contains(problem, "160000000 bytes"), "5,000,000 names the bytes it needs");
    check(contains(problem, "4194304"), "5,000,000 is refused and names the largest");

    check(vke::findSmokeCapacityProblem(vke::SMOKE_DEFAULT_PARTICLES, MINIMUM_LIMITS).empty(), "the default fits");
  }

  void checkExtremes()
  {
    const std::string zero = vke::findSmokeCapacityProblem(0, MINIMUM_LIMITS);

    check(contains(zero, "from 1 to 4194304"), "zero is refused with the range");

    constexpr vke::SmokeDeviceLimits unlimited {
      .maxStorageBufferRange = UINT64_LARGEST,
      .maxComputeWorkGroupCountX = UINT32_LARGEST,
      .maxMemoryAllocationSize = UINT64_LARGEST
    };

    check(vke::maxSmokeParticles(unlimited) == UINT32_LARGEST, "the largest count is clamped to uint32_t");
    check(vke::findSmokeCapacityProblem(UINT32_LARGEST, unlimited).empty(), "UINT32_MAX fits large limits");

    const std::string problem = vke::findSmokeCapacityProblem(UINT32_LARGEST, MINIMUM_LIMITS);

    check(contains(problem, "137438953440 bytes"), "UINT32_MAX bytes do not overflow");
  }

}

int main()
{
  checkEachLimit();
  checkMinimumLimits();
  checkExtremes();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
