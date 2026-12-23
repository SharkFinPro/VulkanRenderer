#ifndef VKE_SMOKECAPACITY_H
#define VKE_SMOKECAPACITY_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string>

namespace vke {

  inline constexpr uint32_t SMOKE_PARTICLE_BYTES = 32;

  // Equals local_size_x in Smoke.comp
  inline constexpr uint32_t SMOKE_WORKGROUP_SIZE = 256;

  // The device limits a smoke system's particle count must fit
  struct SmokeDeviceLimits {
    uint64_t maxStorageBufferRange = 0;
    uint32_t maxComputeWorkGroupCountX = 0;
    uint64_t maxMemoryAllocationSize = 0;
  };

  struct SmokeLimit {
    const char* name;
    uint64_t value;
    uint64_t particles; // the most this limit allows
  };

  [[nodiscard]] constexpr SmokeLimit tightestSmokeLimit(const SmokeDeviceLimits& limits)
  {
    const std::array<SmokeLimit, 3> all {{
      { "maxStorageBufferRange", limits.maxStorageBufferRange, limits.maxStorageBufferRange / SMOKE_PARTICLE_BYTES },
      { "maxComputeWorkGroupCount", limits.maxComputeWorkGroupCountX,
        static_cast<uint64_t>(limits.maxComputeWorkGroupCountX) * SMOKE_WORKGROUP_SIZE },
      { "maxMemoryAllocationSize", limits.maxMemoryAllocationSize,
        limits.maxMemoryAllocationSize / SMOKE_PARTICLE_BYTES }
    }};

    return *std::min_element(all.begin(), all.end(), [](const SmokeLimit& a, const SmokeLimit& b) {
      return a.particles < b.particles;
    });
  }

  [[nodiscard]] constexpr uint32_t maxSmokeParticles(const SmokeDeviceLimits& limits)
  {
    return static_cast<uint32_t>(std::min<uint64_t>(tightestSmokeLimit(limits).particles,
                                                    std::numeric_limits<uint32_t>::max()));
  }

  // Why a device cannot hold numParticles smoke particles, or empty when it can.
  [[nodiscard]] inline std::string findSmokeCapacityProblem(const uint32_t numParticles,
                                                            const SmokeDeviceLimits& limits)
  {
    const uint32_t largest = maxSmokeParticles(limits);

    if (numParticles == 0)
    {
      return "numParticles 0 is not allowed, it must be from 1 to " + std::to_string(largest);
    }

    if (numParticles <= largest)
    {
      return {};
    }

    const SmokeLimit limit = tightestSmokeLimit(limits);
    const uint64_t bytes = static_cast<uint64_t>(numParticles) * SMOKE_PARTICLE_BYTES;

    return "numParticles " + std::to_string(numParticles) + " needs " + std::to_string(bytes) +
           " bytes of storage buffer, over the device's " + limit.name + " of " + std::to_string(limit.value) +
           "; the largest number allowed is " + std::to_string(largest);
  }

} // namespace vke

#endif // VKE_SMOKECAPACITY_H
