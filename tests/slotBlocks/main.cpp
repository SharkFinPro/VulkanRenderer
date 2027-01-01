// Headless checks of renderer3D/SlotBlocks.h over frames of random boxes, moves, additions and removals: what a block
// refuses against every box on its own, the caster bounds against their fold, and what is fitted and walked. No engine,
// no GPU: ctest runs this.
#include "components/renderingManager/renderer3D/DrawOrder.h"
#include "components/renderingManager/renderer3D/SlotBlocks.h"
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

    // Rare, as one makes its whole block be tested slot by slot
    if (!odd || below(200) != 0)
    {
      return box;
    }

    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr std::array<float, 6> values { infinity, -infinity, std::numeric_limits<float>::quiet_NaN(),
                                            std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                                            1.0e30f };

    if (below(5) == 0)
    {
      return {};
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
        inScene[slot] = below(4) != 0 ? 1 : 0;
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

        if (below(8) == 0)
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

  void checkFrustum(const Scene& scene,
                    const Frustum& frustum,
                    vke::TouchedBlocks& touched,
                    Counts& counts)
  {
    scene.blocks.query(frustum, touched);

    bool exact = true;
    bool anyHeld = false;

    for (uint32_t slot = 0; slot < scene.bounds.size(); ++slot)
    {
      const bool alone = frustum.intersects(scene.bounds[slot]);
      const bool held = touched.holds(slot);

      exact = exact && (held && alone) == alone;
      anyHeld = anyHeld || held;
      counts.refused += held ? 0 : 1;
      counts.passed += alone ? 1 : 0;
    }

    check(exact, "a refused block holds no box that passes");
    check(touched.any() == anyHeld, "any says whether a block is touched");
  }

  void checkFrames(const bool odd)
  {
    Scene scene;
    scene.odd = odd;
    vke::TouchedBlocks touched;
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
        checkFrustum(scene, randomFrustum(scene.reach), touched, counts);
      }
    }

    check(counts.refused > 100000 && counts.passed > 10000, "blocks were refused and boxes passed");
  }

  // Boxes a hair to either side of a plane, where a rounding difference between a block and a member would show
  void checkAtPlanes()
  {
    Counts counts;
    vke::TouchedBlocks touched;

    for (int trial = 0; trial < 3000; ++trial)
    {
      const float reach = trial % 2 == 0 ? 100.0f : 1.0e7f;
      const Frustum frustum = randomFrustum(reach);
      Scene scene;
      scene.odd = false;
      scene.resize(2 * s_blockSlots);

      for (AABB& box : scene.bounds)
      {
        const glm::vec4 plane = frustum.getPlanes()[below(6)];
        const glm::vec3 normal(plane);
        const glm::vec3 around = point(reach);
        const glm::vec3 onPlane = around - normal * (glm::dot(normal, around) + plane.w);
        const float extent = below(2) == 0 ? 0.0f : uniform(0.0f, 1.0e-6f * reach);

        box = { onPlane - glm::vec3(extent), onPlane + glm::vec3(extent) };
      }

      scene.blocks.markAll();
      scene.marked = { 0, 1 };
      scene.refit();
      checkFrustum(scene, frustum, touched, counts);
    }
  }

  // An order of some of the slots
  vke::SlotOrder randomOrder(const size_t slots)
  {
    std::vector<uint32_t> members;

    for (uint32_t slot = 0; slot < slots; slot += 1 + below(3))
    {
      members.push_back(slot);
    }

    vke::SlotOrder order;
    vke::OrderScratch scratch;
    order.sort(members, slots, [](const uint32_t slot) { return vke::DrawItem { nullptr, nullptr, slot % 3, slot }; },
               scratch);

    return order;
  }

  bool sameRuns(const std::vector<vke::DrawRun>& a,
                const std::vector<vke::DrawRun>& b)
  {
    return std::ranges::equal(a, b, [](const vke::DrawRun& left, const vke::DrawRun& right) {
      return left.firstInstance == right.firstInstance && left.instanceCount == right.instanceCount &&
             left.maskValue == right.maskValue;
    });
  }

  void checkCuts()
  {
    Scene scene;
    scene.odd = false;
    scene.resize(1000);
    scene.refit();

    const vke::SlotOrder order = randomOrder(scene.bounds.size());

    vke::TouchedBlocks touched;
    std::vector<uint8_t> isVisible;
    std::vector<vke::DrawRun> runs;
    std::vector<vke::DrawRun> expectedRuns;
    std::vector<uint32_t> drawSlots(1100);
    std::vector<uint32_t> expectedSlots(1100);
    int unseen = 0;

    for (int i = 0; i < 500; ++i)
    {
      const Frustum frustum = randomFrustum(scene.reach);
      scene.blocks.query(frustum, touched);

      int walks = 0;
      bool onlyHeld = true;
      const auto walk = [&walks](const uint32_t count, auto&& body) {
        ++walks;
        body(0u, count);
      };
      const auto visible = [&](const uint32_t slot) {
        onlyHeld = onlyHeld && touched.holds(slot);
        return frustum.intersects(scene.bounds[slot]);
      };

      runs.clear();
      expectedRuns.clear();
      const uint32_t end = vke::cutTouched(order, touched, visible, walk, isVisible, drawSlots, 5, runs);

      check(onlyHeld, "only the slots of touched blocks are asked about");
      check(walks == (touched.any() ? 1 : 0), "a view that sees no block walks no order");
      unseen += touched.any() ? 0 : 1;

      const uint32_t expectedEnd = order.cut(
        [&](const uint32_t slot) { return frustum.intersects(scene.bounds[slot]); },
        [](const uint32_t count, auto&& body) { body(0u, count); }, isVisible, expectedSlots, 5, expectedRuns);

      check(end == expectedEnd && std::ranges::equal(drawSlots, expectedSlots) &&
              sameRuns(runs, expectedRuns),
            "the list is the one every box on its own gives");
    }

    check(unseen > 0, "some views saw nothing");
  }

  void checkSteadyFrames()
  {
    Scene scene;
    scene.odd = false;
    scene.resize(5000);
    scene.refit();

    vke::TouchedBlocks touched;
    const Frustum frustum = randomFrustum(scene.reach);
    scene.blocks.query(frustum, touched);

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
        scene.blocks.query(frustum, touched);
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
  checkCuts();
  checkSteadyFrames();

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
  }

  std::cout << "All " << g_checks << " checks passed\n";

  return 0;
}
