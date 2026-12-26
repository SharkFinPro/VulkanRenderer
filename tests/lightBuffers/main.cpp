// Headless checks of how the light buffers grow (BufferGrowth.h) and that choosing a warm frame's shadow maps
// (LightSelection.h, ShadowFade.h) allocates nothing. No engine, no GPU: ctest runs this.
#include "Allocations.h"
#include "source/components/lighting/lights/LightSelection.h"
#include "source/components/lighting/lights/ShadowFade.h"
#include "source/utilities/BufferGrowth.h"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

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

  void testGrowth()
  {
    check(vke::grownCapacity(0, 1, 8) == 8, "a first buffer holds the minimum");
    check(vke::grownCapacity(8, 8, 8) == 8 && vke::grownCapacity(64, 1, 8) == 64, "what fits keeps the buffer");
    check(vke::grownCapacity(8, 9, 8) == 16 && vke::grownCapacity(16, 100, 8) == 128,
          "and what does not takes the next power of two");

    size_t capacity = 0;
    size_t replaced = 0;

    for (size_t count = 1; count <= 1000; ++count)
    {
      const size_t grown = vke::grownCapacity(capacity, count, 8);
      replaced += grown != capacity ? 1 : 0;
      capacity = grown;
    }

    check(capacity == 1024 && replaced == 8, "growing one at a time replaces the buffer geometrically");
  }

  void testStorageRange()
  {
    const auto refused = [](const size_t capacity) {
      try
      {
        vke::requireStorageRange(capacity, 64, 128u << 20, "lights of a type");
      }
      catch (const std::runtime_error& error)
      {
        return std::string(error.what()).find("lights of a type") != std::string::npos;
      }

      return false;
    };

    // Two million 64 byte entries fill 128 MiB
    check(!refused(1u << 21) && refused((1u << 21) + 1) && refused(std::numeric_limits<size_t>::max()),
          "a buffer past the storage range is refused by name, and one that fills it is not");
  }

  // One type's storage, as LightingManager reuses it between frames
  struct Choosing {
    std::vector<float> scores;
    vke::ShadowMapScratch scratch;
    vke::ShadowMapAssignment target;
    vke::ShadowMapAssignment shown;
    vke::ShadowFade fade;

    void frame(const size_t lights,
               const size_t maps,
               const size_t turn)
    {
      scores.resize(lights);

      for (size_t i = 0; i < lights; ++i)
      {
        scores[i] = static_cast<float>(1 + (i * 37 + turn * 101) % 997);
      }

      vke::assignShadowMaps(maps, lights, [](const size_t light) { return light % 5 != 0; },
                            [this](const size_t light) { return scores[light]; }, scratch, target);
      fade.apply(maps, target, scratch, [](const size_t light) { return uint64_t{ light + 1 }; }, 1.0f / 60.0f,
                 shown);
    }
  };

  // The allocations of a run of frames that has been made once before
  size_t warmAllocations(const size_t lights,
                         const size_t maps)
  {
    Choosing choosing;
    const auto run = [&] {
      for (size_t frame = 0; frame < 200; ++frame)
      {
        // Still for ten frames, then the ranking changes
        choosing.frame(lights, maps, frame / 10);
      }
    };

    run();
    const size_t before = allocationCount();
    run();

    return allocationCount() - before;
  }

  void testWarmFrames()
  {
    const size_t before = allocationCount();
    // Static, so that the compiler can't remove the allocation as unused
    static std::vector<int> probe;
    probe.resize(100);
    check(allocationCount() > before, "allocations are counted");

    check(warmAllocations(10, 16) == 0, "a map for every caster allocates nothing once warm");
    check(warmAllocations(200, 16) == 0, "nor do more casters than maps");
    check(warmAllocations(4000, 256) == 0, "nor do thousands of lights and hundreds of maps");
  }

} // namespace

int main()
{
  testGrowth();
  testStorageRange();
  testWarmFrames();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
