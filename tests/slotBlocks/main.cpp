// Headless checks of renderer3D/SlotBlocks.h over frames of random boxes, moves, additions and removals: what a block
// refuses against every box on its own, the caster bounds against their fold, and what is fitted. No engine, no GPU:
// ctest runs this.
#include "components/renderingManager/renderer3D/SlotBlocks.h"
#include "components/renderingManager/renderer3D/SlotChanges.h"
#include "../objectSubmission/Allocations.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <new>
#include <random>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

  using vke::AABB;
  using vke::Frustum;
  using vke::s_blockSlots;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    // Only the first few, as one mistake in the simulation fails it in frame after frame
    if (!condition && ++g_failures <= 20)
    {
      std::cout << "FAIL: " << name << '\n';
    }
  }

  std::mt19937 g_random { 8 };

  [[nodiscard]] float uniform(const float low,
                              const float high)
  {
    return std::uniform_real_distribution(low, high)(g_random);
  }

  [[nodiscard]] uint32_t below(const uint32_t count)
  {
    return std::uniform_int_distribution<uint32_t>(0, count - 1)(g_random);
  }

  [[nodiscard]] glm::vec3 point(const float reach)
  {
    return { uniform(-reach, reach), uniform(-reach, reach), uniform(-reach, reach) };
  }

  // A box about center, mostly; sometimes one that is empty, is not finite or is so large that a plane's distance to it
  // overflows
  [[nodiscard]] AABB randomBox(const glm::vec3& center,
                               const bool odd)
  {
    AABB box { center - glm::vec3(uniform(0.0f, 3.0f)), center + glm::vec3(uniform(0.0f, 3.0f)) };

    // Rare, as one makes every frustum touch its block
    if (!odd || below(200) != 0)
    {
      return box;
    }

    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr std::array<float, 6> values { infinity, -infinity, std::numeric_limits<float>::quiet_NaN(),
                                            std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                                            1.0e30f };

    // Empty, as a default box or around a point that it must not add
    if (below(3) == 0)
    {
      const glm::vec3 apart = point(200.0f);

      return below(2) == 0 ? AABB{} : AABB { apart + glm::vec3(1.0f), apart - glm::vec3(1.0f) };
    }

    for (uint32_t i = 0, count = 1 + below(3); i < count; ++i)
    {
      glm::vec3& corner = below(2) == 0 ? box.min : box.max;
      corner[static_cast<int>(below(3))] = values[below(values.size())];
    }

    return box;
  }

  [[nodiscard]] Frustum randomFrustum(const float reach)
  {
    const glm::vec3 eye = point(reach);
    const glm::mat4 view = glm::lookAt(eye, eye + point(1.0f) + glm::vec3(0.01f), glm::vec3(0.0f, 1.0f, 0.0f));
    const float size = uniform(1.0f, reach);

    const glm::mat4 projection = below(3) == 0
      ? glm::ortho(-size, size, -size, size, 0.1f, 2.0f * size)
      : glm::perspective(uniform(0.3f, 2.0f), uniform(0.5f, 2.0f), 0.1f, uniform(2.0f, 3.0f * reach));

    return Frustum::fromViewProjection(projection * view);
  }

  // The slots as Renderer3D keeps them, and the blocks whose slots were marked since the last refit
  struct Scene {
    std::vector<AABB> bounds;
    std::vector<uint32_t> inScene;
    vke::SlotBlocks blocks;
    std::set<uint32_t> marked;
    float reach = 100.0f;
    bool odd = true;

    // Slots near each other in submission order are near each other, so that blocks can be refused
    [[nodiscard]] glm::vec3 home(const size_t slot) const
    {
      const auto block = static_cast<float>(slot / s_blockSlots);

      return glm::vec3(block * 25.0f - reach, std::fmod(block * 7.0f, 30.0f), 0.0f) + point(8.0f);
    }

    // Every other block has all of its slots in the scene, as most have
    [[nodiscard]] static bool isWhole(const size_t slot) { return slot / s_blockSlots % 2 == 0; }

    void mark(const size_t slot)
    {
      blocks.mark(slot);
      marked.insert(static_cast<uint32_t>(slot / s_blockSlots));
    }

    void resize(const size_t count)
    {
      const size_t before = bounds.size();
      bounds.resize(count);
      inScene.resize(count);
      blocks.resize(count);

      for (size_t slot = before; slot < count; ++slot)
      {
        bounds[slot] = randomBox(home(slot), odd);
        inScene[slot] = isWhole(slot) || below(4) != 0 ? 1 : 0;
      }

      marked.erase(marked.lower_bound(static_cast<uint32_t>((count + s_blockSlots - 1) / s_blockSlots)), marked.end());

      if (count != before)
      {
        for (size_t block = std::min(before, count) / s_blockSlots; block * s_blockSlots < count; ++block)
        {
          marked.insert(static_cast<uint32_t>(block));
        }
      }
    }

    void change(const size_t movers)
    {
      for (size_t i = 0; i < movers && !bounds.empty(); ++i)
      {
        const uint32_t slot = below(static_cast<uint32_t>(bounds.size()));

        if (!isWhole(slot) && below(8) == 0)
        {
          inScene[slot] ^= 1u;
          mark(slot);
          continue;
        }

        // Now and then far from its block's others
        const AABB box = randomBox(below(16) == 0 ? point(reach) : home(slot), odd);

        if (vke::isAnotherBox(bounds[slot], box))
        {
          bounds[slot] = box;
          mark(slot);
        }
      }
    }

    // From threads, as the write's workers mark
    void moveAll()
    {
      for (size_t slot = 0; slot < bounds.size(); ++slot)
      {
        bounds[slot] = randomBox(home(slot), odd);
        marked.insert(static_cast<uint32_t>(slot / s_blockSlots));
      }

      std::vector<std::thread> threads;

      for (size_t thread = 0; thread < 4; ++thread)
      {
        threads.emplace_back([this, thread] {
          for (size_t slot = thread; slot < bounds.size(); slot += 4)
          {
            blocks.mark(slot);
          }
        });
      }

      for (std::thread& thread : threads)
      {
        thread.join();
      }
    }

    void refit()
    {
      // In two halves and out of order, as the pool's workers may take them
      blocks.refit(bounds, inScene, [](const uint32_t count, auto&& body) {
        body(count / 2, count);
        body(0u, count / 2);
      });

      const std::span<const uint32_t> refitted = blocks.getRefitted();
      check(std::ranges::equal(refitted, marked), "the blocks with marked slots are fitted again, and no others");
      marked.clear();
    }
  };

  void checkBounds(const Scene& scene)
  {
    AABB expected;

    // The slots in scene in any order, as the shadow order holds them in its own
    for (size_t slot = scene.bounds.size(); slot-- > 0;)
    {
      if (const AABB& box = scene.bounds[slot]; scene.inScene[slot] && !box.isEmpty())
      {
        expected.expand(box.min);
        expected.expand(box.max);
      }
    }

    const AABB bounds = scene.blocks.getSceneBounds();
    check(bounds.min == expected.min && bounds.max == expected.max,
          "the caster bounds are the fold of the scene's boxes");
  }

  struct Counts {
    int refused = 0;
    int passed = 0;
  };

  // Whether the frustum touches the box of some block, or a block with a box that is not finite
  [[nodiscard]] bool touchesBlock(const Scene& scene,
                                  const Frustum& frustum)
  {
    for (size_t first = 0; first < scene.bounds.size(); first += s_blockSlots)
    {
      AABB all;
      bool finite = true;

      for (size_t slot = first; slot < std::min(scene.bounds.size(), first + s_blockSlots); ++slot)
      {
        if (const AABB& box = scene.bounds[slot]; !box.isEmpty())
        {
          finite = finite && std::isfinite(glm::dot(box.min, glm::vec3(0.0f)) + glm::dot(box.max, glm::vec3(0.0f)));
          all.expand(box.min);
          all.expand(box.max);
        }
      }

      if (!finite || frustum.intersects(all))
      {
        return true;
      }
    }

    return false;
  }

  void checkFrustum(const Scene& scene,
                    const Frustum& frustum,
                    Counts& counts)
  {
    const bool touched = scene.blocks.mayTouch(frustum);
    const bool passes = std::ranges::any_of(scene.bounds, [&](const AABB& box) { return frustum.intersects(box); });

    check(touched || !passes, "a frustum that touches no block passes no box");
    check(touched == touchesBlock(scene, frustum), "a frustum touches what its blocks' boxes say");

    counts.refused += touched ? 0 : 1;
    counts.passed += passes ? 1 : 0;
  }

  void checkFrames(const bool odd)
  {
    Scene scene;
    scene.odd = odd;
    Counts counts;

    for (int frame = 0; frame < 3000; ++frame)
    {
      const uint32_t event = below(100);

      if (event < 8)
      {
        // Additions and removals, by one, by a block and across blocks
        const std::array<size_t, 6> sizes { 0, scene.bounds.size() + 1, scene.bounds.size() + s_blockSlots,
                                            std::max<size_t>(scene.bounds.size(), 1) - 1, below(700),
                                            (scene.bounds.size() / s_blockSlots) * s_blockSlots };
        scene.resize(sizes[below(sizes.size())]);
      }
      else if (event < 10)
      {
        scene.moveAll();
      }
      else if (event < 13)
      {
        // A write that threw: slots changed that no mark tells of
        for (AABB& box : scene.bounds)
        {
          box = randomBox(point(scene.reach), odd);
        }

        scene.blocks.markAll();

        for (uint32_t block = 0; block * s_blockSlots < scene.bounds.size(); ++block)
        {
          scene.marked.insert(block);
        }
      }

      scene.change(below(3) == 0 ? below(40) : below(3));

      // Frames whose marks wait for a later refit
      if (below(5) == 0)
      {
        continue;
      }

      scene.refit();
      checkBounds(scene);

      for (int i = 0; i < 4; ++i)
      {
        checkFrustum(scene, randomFrustum(scene.reach), counts);
      }
    }

    check(counts.refused > 500 && counts.passed > 500, "some frusta saw nothing and others something");
  }

  // A few boxes a hair to either side of one plane, where a rounding difference between a block and a member would show
  void checkAtPlanes()
  {
    Counts counts;

    for (int trial = 0; trial < 20000; ++trial)
    {
      const float reach = trial % 2 == 0 ? 100.0f : 1.0e7f;
      const Frustum frustum = randomFrustum(reach);
      Scene scene;
      scene.odd = false;
      scene.resize(3);

      const glm::vec4 plane = frustum.getPlanes()[below(6)];
      const glm::vec3 normal(plane);

      // Near one point of it, or their union would reach far to its inner side
      const glm::vec3 around = point(reach);
      const glm::vec3 onPlane = around - normal * (glm::dot(normal, around) + plane.w);
      const float hair = 4.0e-7f * reach;

      for (AABB& box : scene.bounds)
      {
        const glm::vec3 center = onPlane + point(hair);
        const float extent = below(2) == 0 ? 0.0f : uniform(0.0f, hair);

        box = { center - glm::vec3(extent), center + glm::vec3(extent) };
      }

      scene.blocks.markAll();
      scene.marked = { 0 };
      scene.refit();
      checkFrustum(scene, frustum, counts);
    }

    check(counts.refused > 500 && counts.passed > 500, "boxes at a plane were refused and passed");
  }

  void checkSteadyFrames()
  {
    Scene scene;
    scene.odd = false;
    scene.resize(5000);
    scene.refit();

    const Frustum frustum = randomFrustum(scene.reach);

    bool allocated = false;
    const auto serial = [](const uint32_t count, auto&& body) { body(0u, count); };

    for (int frame = 0; frame < 10; ++frame)
    {
      for (size_t slot = 0; slot < scene.bounds.size(); slot += frame % 2 == 0 ? 1 : 700)
      {
        scene.blocks.mark(slot);
      }

      failAllocation(0);

      try
      {
        scene.blocks.resize(scene.bounds.size());
        scene.blocks.refit(scene.bounds, scene.inScene, serial);
        static_cast<void>(scene.blocks.mayTouch(frustum));
        static_cast<void>(scene.blocks.getSceneBounds());
      }
      catch (const std::bad_alloc&)
      {
        allocated = true;
      }

      failAllocation(-1);
    }

    check(!allocated, "a steady frame allocates nothing");

    scene.blocks.refit(scene.bounds, scene.inScene, serial);
    check(scene.blocks.getRefitted().empty(), "a frame with nothing marked fits nothing");

    scene.blocks.mark(129);
    scene.blocks.refit(scene.bounds, scene.inScene, serial);
    check(scene.blocks.getRefitted().size() == 1 && scene.blocks.getRefitted()[0] == 2, "one mover fits one block");
  }

} // namespace

int main()
{
  checkFrames(false);
  checkFrames(true);
  checkAtPlanes();
  checkSteadyFrames();

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
  }

  std::cout << "All " << g_checks << " checks passed\n";

  return 0;
}
