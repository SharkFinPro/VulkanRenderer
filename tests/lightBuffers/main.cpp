// Headless checks of how the light buffers grow (BufferGrowth.h) and that choosing a warm frame's lights and shadow
// maps (LightSelection.h, ShadowFade.h) allocates nothing. No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightSelection.h"
#include "source/components/lighting/lights/ShadowFade.h"
#include "source/utilities/BufferGrowth.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <span>
#include <vector>

namespace {
  std::atomic<size_t> g_allocations = 0;
}

// Counts every allocation of the program; the other forms of new and delete go through these two
void* operator new(const size_t size)
{
  ++g_allocations;

  if (void* memory = std::malloc(size > 0 ? size : 1))
  {
    return memory;
  }

  throw std::bad_alloc();
}

void operator delete(void* memory) noexcept
{
  std::free(memory);
}

void operator delete(void* memory,
                     size_t) noexcept
{
  std::free(memory);
}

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

  // One type's storage, as LightingManager reuses it between frames
  struct Choosing {
    std::vector<float> scores;
    std::vector<uint32_t> order;
    vke::LightChoice choice;
    vke::ShadowMapScratch scratch;
    vke::ShadowMapAssignment target;
    vke::ShadowMapAssignment shown;
    vke::ShadowFade fade;

    void frame(const size_t lights,
               const size_t slots,
               const size_t maps,
               const size_t turn)
    {
      scores.resize(lights);

      for (size_t i = 0; i < lights; ++i)
      {
        scores[i] = static_cast<float>(1 + (i * 37 + turn * 101) % 997);
      }

      vke::chooseLights(scores, order, slots, choice);
      vke::assignShadowMaps(maps, lights, choice.lights, [](const size_t light) { return light % 5 != 0; },
                            [this](const size_t light) { return scores[light]; }, scratch, target);
      fade.apply(maps, choice.lights, target, scratch, [](const size_t light) { return uint64_t{ light + 1 }; },
                 1.0f / 60.0f, shown);
    }
  };

  // The allocations of a run of frames that has been made once before
  size_t warmAllocations(const size_t lights,
                         const size_t slots,
                         const size_t maps)
  {
    Choosing choosing;
    const auto run = [&] {
      for (size_t frame = 0; frame < 200; ++frame)
      {
        // Still for ten frames, then the ranking changes
        choosing.frame(lights, slots, maps, frame / 10);
      }
    };

    run();
    const size_t before = g_allocations;
    run();

    return g_allocations - before;
  }

  void testWarmFrames()
  {
    const size_t before = g_allocations;
    // Static, so that the compiler can't remove the allocation as unused
    static std::vector<int> probe;
    probe.resize(100);
    check(g_allocations > before, "allocations are counted");

    check(warmAllocations(40, 64, 16) == 0, "lights within the limit allocate nothing once warm");
    check(warmAllocations(200, 64, 16) == 0, "nor do more than the limit");
    check(warmAllocations(900, 500, 300) == 0, "nor do hundreds of lights and maps");
  }

} // namespace

int main()
{
  testGrowth();
  testWarmFrames();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
