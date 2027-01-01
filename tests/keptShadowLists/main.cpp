// Headless checks of renderer3D/KeptShadowLists.h: in every frame the runs, and the slots they cover in that frame's
// copy of the draw slots, against lists built from nothing. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer3D/KeptShadowLists.h"
#include "../objectSubmission/Allocations.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <new>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

  using vke::AABB;
  using vke::ViewMask;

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

  // Stand-ins for models and materials, which only their addresses tell apart
  std::array<int, 3> g_models {};
  std::array<int, 3> g_materials {};

  struct Object {
    int model = 0;
    int material = 0;
    uint32_t variant = 0;
    uint32_t level = 0;
    bool inScene = true;
    AABB box;
    ViewMask mask {};
  };

  struct Light {
    glm::vec3 position { 0.0f };
    float range = 20.0f;
    ViewMask mask {};
  };

  [[nodiscard]] AABB boxAt(const glm::vec3& center,
                           const float half = 0.5f)
  {
    return { center - half, center + half };
  }

  [[nodiscard]] vke::ShadowListKey pointKey(const Light& light,
                                            const vke::ShadowQuality& quality)
  {
    std::array<glm::mat4, 6> viewProjections {};

    for (size_t face = 0; face < 6; ++face)
    {
      // A box around the light that reaches another distance for each face
      viewProjections[face] = glm::ortho(-light.range, light.range, -light.range, light.range, -light.range,
                                         static_cast<float>(face + 1)) *
                              glm::translate(glm::mat4(1.0f), -light.position);
    }

    return vke::pointShadowKey(light.position, light.range, viewProjections, light.mask, quality);
  }

  [[nodiscard]] vke::ShadowListKey spotKey(const Light& light,
                                           const vke::ShadowQuality& quality)
  {
    const glm::mat4 viewProjection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, light.range) *
                                     glm::lookAt(light.position, light.position + glm::vec3(1, 0, 0),
                                                 glm::vec3(0, 1, 0));

    return vke::spotShadowKey(light.position, light.range, viewProjection, 30.0f, light.mask, quality);
  }

  // The renderer's part: the slots, what SlotChanges is told of them, and a draw slot buffer per frame in flight
  struct Scene {
    struct Copy {
      std::vector<uint32_t> slots;
      uint64_t generation = 0;
    };

    std::vector<Object> objects;
    std::vector<Light> points;
    std::vector<Light> spots;
    vke::ShadowQuality quality;
    std::vector<Copy> copies;

    vke::SlotChanges changes;
    // What the mutators changed since the last frame
    vke::SlotNotes notes;
    std::vector<AABB> bounds;
    std::vector<uint32_t> order;
    std::vector<uint32_t> inScene;
    std::vector<ViewMask> entryMasks;
    vke::CasterViewMasks viewMasks;
    vke::KeptShadowLists kept;

    explicit Scene(const size_t copyCount,
                   const size_t capacity = 4096)
    {
      copies.resize(copyCount);

      for (size_t i = 0; i < copyCount; ++i)
      {
        replaceBuffer(i, capacity);
      }
    }

    void replaceBuffer(const size_t copy,
                       const size_t capacity)
    {
      copies[copy].slots.assign(capacity, ~0u);
      ++copies[copy].generation;
    }

    void add(const AABB& box)
    {
      objects.push_back({ .box = box });
      notes.content = true;
    }

    void move(const size_t slot,
              const AABB& box)
    {
      objects[slot].box = box;
      notes.bounds = true;
    }

    // For a change of what the lists hold of the slot
    [[nodiscard]] Object& change(const size_t slot)
    {
      notes.content = true;

      return objects[slot];
    }

    [[nodiscard]] vke::DrawItem item(const uint32_t slot) const
    {
      const Object& object = objects[slot];
      const bool cutout = (object.variant & vke::s_alphaCutoutVariantBit) != 0;

      return { .model = reinterpret_cast<const vke::Model*>(&g_models[object.model]),
               .material = cutout ? reinterpret_cast<const vke::Material*>(&g_materials[object.material]) : nullptr,
               .maskValue = 0,
               .slot = slot,
               .level = object.level,
               .variant = object.variant };
    }

    void prepare()
    {
      changes.beginFrame(objects.size());
      changes.note(std::exchange(notes, {}));

      bounds.clear();
      order.clear();
      inScene.clear();
      entryMasks.clear();

      for (uint32_t slot = 0; slot < objects.size(); ++slot)
      {
        bounds.push_back(objects[slot].box);
        inScene.push_back(objects[slot].inScene ? 1u : 0u);

        if (objects[slot].inScene)
        {
          order.push_back(slot);
          entryMasks.push_back(objects[slot].mask);
        }
      }

      std::ranges::sort(order, [this](const uint32_t a, const uint32_t b) { return vke::drawsBefore(item(a), item(b)); });
    }

    [[nodiscard]] bool isMasked() const
    {
      const auto masked = [](const Light& light) { return light.mask != ViewMask::all(); };

      return std::ranges::any_of(points, masked) || std::ranges::any_of(spots, masked);
    }

    // The renderer's glue; returns the offset after the shadow lists. A write of stopsAfter maps throws after them.
    uint32_t writeLists(const size_t copy,
                        const size_t stopsAfter = ~size_t { 0 })
    {
      if (isMasked())
      {
        viewMasks.gather(inScene, entryMasks, changes.getFrame());
      }

      kept.begin(static_cast<uint32_t>(copy), copies[copy].generation, copies[copy].slots, points.size(), spots.size());

      const vke::ShadowCasters casters { order, bounds, viewMasks, changes };
      const auto makeItem = [this](const uint32_t slot) { return item(slot); };

      for (size_t map = 0; map < points.size() + spots.size(); ++map)
      {
        if (map == stopsAfter)
        {
          return 0;
        }

        kept.add(map < points.size() ? pointKey(points[map], quality) : spotKey(spots[map - points.size()], quality),
                 casters, makeItem);
      }

      return kept.finish();
    }

    // One face's list from nothing
    uint32_t buildReference(const vke::ShadowListKey& key,
                            const uint32_t face,
                            std::vector<uint32_t>& slots,
                            const uint32_t offset,
                            std::vector<vke::DrawRun>& runs) const
    {
      const vke::Frustum frustum = vke::Frustum::fromViewProjection(key.viewProjections[face]);
      std::vector<vke::DrawItem> items;

      for (uint32_t slot = 0; slot < objects.size(); ++slot)
      {
        const Object& object = objects[slot];
        const bool shadows = key.lightMask == ViewMask::all() || object.mask.includes(key.lightMask);
        const bool inRange = key.faces != 6 || vke::intersectsSphere(object.box, key.position, key.range);

        if (object.inScene && shadows && inRange && frustum.intersects(object.box) &&
            !vke::isSmallShadowCaster(object.box, key.position, key.texelPerDepth, key.minCasterTexels))
        {
          items.push_back(item(slot));
        }
      }

      return vke::buildDrawRuns(items, slots, offset, runs);
    }

    // Whether every list and its slots in the copy are those built from nothing
    void compare(const size_t copy,
                 const uint32_t end,
                 const std::string& name) const
    {
      check(kept.getPointLists().size() == points.size() * 6 && kept.getSpotLists().size() == spots.size(),
            name + ": a list per face");

      std::vector<uint32_t> expected(copies[copy].slots.size());
      uint32_t offset = 0;

      const auto compareLight = [&](const vke::ShadowListKey& key, const std::span<const std::vector<vke::DrawRun>> lists) {
        for (uint32_t face = 0; face < key.faces; ++face)
        {
          std::vector<vke::DrawRun> runs;
          offset = buildReference(key, face, expected, offset, runs);
          check(std::ranges::equal(lists[face], runs, isSameRun), name + ": the runs of a list");
        }
      };

      for (size_t map = 0; map < points.size() && g_failures == 0; ++map)
      {
        compareLight(pointKey(points[map], quality), kept.getPointLists().subspan(map * 6, 6));
      }

      for (size_t map = 0; map < spots.size() && g_failures == 0; ++map)
      {
        compareLight(spotKey(spots[map], quality), kept.getSpotLists().subspan(map, 1));
      }

      check(g_failures > 0 || end == offset, name + ": the lists end where they would");
      check(std::ranges::equal(std::span(copies[copy].slots).first(offset), std::span(expected).first(offset)),
            name + ": the slots");
    }

    [[nodiscard]] static bool isSameRun(const vke::DrawRun& a,
                                        const vke::DrawRun& b)
    {
      return a.model == b.model && a.material == b.material && a.level == b.level && a.variant == b.variant &&
             a.firstInstance == b.firstInstance && a.instanceCount == b.instanceCount;
    }

    // A whole frame. The lists of other passes then take what is after the shadow lists.
    void frame(const size_t copy,
               const std::string& name)
    {
      prepare();
      const uint32_t end = writeLists(copy);
      compare(copy, end, name);
      std::fill(copies[copy].slots.begin() + end, copies[copy].slots.end(), ~0u);
    }
  };

  // Objects in a row along x, seen by point lights at the origin and a spot light looking along the row
  void fillRow(Scene& scene)
  {
    for (int i = 0; i < 40; ++i)
    {
      scene.add(boxAt({ 2.0f + 0.2f * static_cast<float>(i), 0.0f, 0.0f }, 0.05f));
      scene.objects.back().model = i % 3;
    }

    scene.points = { { .range = 5.0f }, { .range = 7.0f } };
    scene.spots = { { .range = 20.0f } };
  }

  void warm(Scene& scene,
            const std::string& name)
  {
    for (size_t i = 0; i < scene.copies.size() * 2; ++i)
    {
      scene.frame(i % scene.copies.size(), name);
    }
  }

  // Maps built and slots written by a frame of each copy
  [[nodiscard]] std::pair<uint64_t, uint64_t> costOf(Scene& scene,
                                                     const std::string& name)
  {
    const uint64_t builds = scene.kept.getBuildCount();
    const uint64_t written = scene.kept.getWrittenSlotCount();

    warm(scene, name);

    return { scene.kept.getBuildCount() - builds, scene.kept.getWrittenSlotCount() - written };
  }

  void checkCosts(const size_t copies)
  {
    Scene scene(copies);
    fillRow(scene);
    warm(scene, "first frames");

    const std::pair<uint64_t, uint64_t> nothing { 0, 0 };
    check(costOf(scene, "still") == nothing, "a still frame builds no list and writes no slot");

    // The frame itself, without the reference the comparison builds
    scene.prepare();
    failAllocation(0);
    bool allocated = false;

    try
    {
      static_cast<void>(scene.writeLists(0));
    }
    catch (const std::bad_alloc&)
    {
      allocated = true;
    }

    failAllocation(-1);
    check(!allocated, "a still frame allocates nothing");

    scene.points[1].position.y = 0.25f;
    check(costOf(scene, "light move").first == 1, "a moving light builds its own map alone");

    scene.spots[0].position.y = 0.25f;
    check(costOf(scene, "spot move").first == 1, "a moving spot light builds its own map alone");

    scene.move(3, boxAt({ 3.0f, 0.5f, 0.0f }, 0.05f));
    check(costOf(scene, "caster move").first == 3, "a moving caster builds every map");

    scene.change(4).level = 1;
    check(costOf(scene, "level").first == 3, "a level builds every map");
  }

  // The factories against values computed here, with settings that a swap of one for another would show
  void checkFactories()
  {
    const vke::ShadowQuality quality { .pointMapSize = 512, .spotMapSize = 2048, .minCasterTexels = 3.0f };
    const glm::vec3 position(1.0f, 2.0f, 3.0f);
    std::array<glm::mat4, 6> viewProjections {};

    for (size_t face = 0; face < 6; ++face)
    {
      viewProjections[face] = glm::mat4(static_cast<float>(face + 2));
    }

    const ViewMask mask = ViewMask::fromBits(5);
    const vke::ShadowListKey point = vke::pointShadowKey(position, 7.0f, viewProjections, mask, quality);

    check(point.position == position && point.range == 7.0f && point.viewProjections == viewProjections &&
            point.faces == 6 && point.lightMask == mask,
          "the point light's key holds its light");
    check(point.texelPerDepth == 2.0f / 512.0f && point.minCasterTexels == 3.0f, "the point light's key's quality");

    const vke::ShadowListKey spot = vke::spotShadowKey(position, 9.0f, viewProjections[1], 30.0f, mask, quality);

    check(spot.position == position && spot.range == 9.0f && spot.viewProjections[0] == viewProjections[1] &&
            spot.faces == 1 && spot.lightMask == mask,
          "the spot light's key holds its light");
    // A cone of 30 degrees to either side of the axis
    check(std::abs(spot.texelPerDepth - 2.0f * std::tan(glm::radians(30.0f)) / 2048.0f) < 1e-7f &&
            spot.minCasterTexels == 3.0f,
          "the spot light's key's quality");
  }

  void checkKeyFields()
  {
    const std::array<void (*)(Scene&), 6> changes {
      [](Scene& scene) { scene.points[0].position.x += 0.5f; },
      [](Scene& scene) { scene.points[0].range += 1.0f; },
      [](Scene& scene) { scene.points[0].mask = ViewMask::fromBits(1); },
      [](Scene& scene) { scene.quality.pointMapSize = 128; },
      [](Scene& scene) { scene.quality.minCasterTexels = 32.0f; },
      [](Scene& scene) { scene.move(2, boxAt({ 2.4f, 0.4f, 0.0f })); }
    };

    for (size_t i = 0; i < changes.size(); ++i)
    {
      Scene scene(2);
      fillRow(scene);
      warm(scene, "key");
      changes[i](scene);
      check(costOf(scene, "key " + std::to_string(i)).first > 0, "change " + std::to_string(i) + " builds");
    }

    vke::ShadowListKey key = pointKey({}, {});
    const vke::ShadowListKey original = key;
    key.viewProjections[5][3][0] += 1.0f;
    check(key != original, "the view-projections are part of the key");
  }

  void checkMasks()
  {
    Scene scene(2);
    fillRow(scene);
    scene.points[0].mask = ViewMask::fromBits(1);
    warm(scene, "masked");

    check(costOf(scene, "masked still").first == 0, "a masked light keeps its lists");

    scene.objects[1].mask = ViewMask::fromBits(2);
    check(costOf(scene, "caster mask").first == 1, "a caster's view mask builds the masked light alone");
  }

  // A map that left and returns finds its old record, whose slots other lists have taken
  void checkReturningMaps(const size_t copies)
  {
    Scene scene(copies);
    fillRow(scene);
    warm(scene, "three maps");

    const std::vector<Light> points = scene.points;
    scene.points.pop_back();
    warm(scene, "a map less");
    scene.points = points;
    warm(scene, "the map again");
  }

  // A write that stops after an earlier map has grown over the later ones
  void checkUnfinishedWrite(const size_t copies)
  {
    Scene scene(copies);
    fillRow(scene);
    warm(scene, "before");

    const float range = scene.points[0].range;
    scene.points[0].range = 12.0f;

    for (size_t copy = 0; copy < copies; ++copy)
    {
      scene.prepare();
      static_cast<void>(scene.writeLists(copy, 1));
    }

    scene.points[0].range = range;
    warm(scene, "after an unfinished write");
  }

  class RandomFrames {
  public:
    RandomFrames(const size_t copies,
                 const uint32_t seed)
      : m_scene(copies), m_random(seed)
    {}

    void run()
    {
      for (int frame = 0; frame < 1500 && g_failures == 0; ++frame)
      {
        const size_t changes = chance(3) ? 0 : 1 + below(4);

        for (size_t i = 0; i < changes; ++i)
        {
          mutate();
        }

        const size_t copy = below(m_scene.copies.size());

        if (chance(4))
        {
          failingFrame(copy);
        }
        else if (chance(10))
        {
          // A frame that is not rendered
          m_scene.prepare();
        }
        else
        {
          m_scene.frame(copy, "random frame " + std::to_string(frame));
        }
      }

      check(m_failed > 10, "allocations failed in some frames");
    }

  private:
    [[nodiscard]] size_t below(const size_t limit)
    {
      return m_random() % limit;
    }

    [[nodiscard]] bool chance(const size_t oneIn)
    {
      return below(oneIn) == 0;
    }

    [[nodiscard]] float coordinate()
    {
      return static_cast<float>(below(25)) - 12.0f;
    }

    [[nodiscard]] AABB randomBox()
    {
      return boxAt({ coordinate(), coordinate() * 0.3f, coordinate() * 0.3f });
    }

    void failingFrame(const size_t copy)
    {
      m_scene.prepare();

      // Lists that own nothing yet allocate at every step, so that any of them can fail
      if (chance(3))
      {
        m_scene.kept = {};
      }

      failAllocation(static_cast<int>(below(chance(2) ? 8 : 60)));

      try
      {
        const uint32_t end = m_scene.writeLists(copy);
        failAllocation(-1);
        m_scene.compare(copy, end, "a frame no allocation failed in");
      }
      catch (const std::bad_alloc&)
      {
        failAllocation(-1);
        ++m_failed;
      }
    }

    void mutateObject()
    {
      if (m_scene.objects.empty())
      {
        return;
      }

      const size_t slot = below(m_scene.objects.size());

      switch (below(7))
      {
        case 0: m_scene.move(slot, randomBox()); break;
        case 1: m_scene.change(slot).model = static_cast<int>(below(3)); break;
        case 2:
          m_scene.change(slot).material = static_cast<int>(below(3));
          m_scene.objects[slot].variant = static_cast<uint32_t>(below(4));
          break;
        case 3: m_scene.change(slot).level = static_cast<uint32_t>(below(3)); break;
        case 4: m_scene.change(slot).inScene = !m_scene.objects[slot].inScene; break;
        // A view mask is no change of the slot
        case 5: m_scene.objects[slot].mask = ViewMask::fromBits(static_cast<uint32_t>(below(4))); break;
        default:
          for (size_t i = 0; i < m_scene.objects.size(); ++i)
          {
            m_scene.move(i, randomBox());
          }
          break;
      }
    }

    void mutateLights(std::vector<Light>& lights)
    {
      if (lights.empty() || (lights.size() < 4 && chance(4)))
      {
        lights.push_back({ .position = { coordinate(), 0.0f, 0.0f } });
        return;
      }

      Light& light = lights[below(lights.size())];

      switch (below(5))
      {
        case 0: light.position = { coordinate(), coordinate() * 0.3f, 0.0f }; break;
        case 1: light.range = 5.0f + static_cast<float>(below(4)) * 5.0f; break;
        case 2: light.mask = chance(2) ? ViewMask::all() : ViewMask::fromBits(static_cast<uint32_t>(1 + below(3))); break;
        case 3: std::swap(light, lights[below(lights.size())]); break;
        default: lights.erase(lights.begin() + static_cast<std::ptrdiff_t>(below(lights.size()))); break;
      }
    }

    void mutate()
    {
      switch (below(10))
      {
        case 0:
          for (size_t i = below(8); i > 0; --i)
          {
            m_scene.add(randomBox());
          }
          break;
        case 1:
          m_scene.objects.resize(m_scene.objects.size() - below(m_scene.objects.size() / 4 + 1));
          m_scene.notes.content = true;
          break;
        case 2: mutateLights(m_scene.points); break;
        case 3: mutateLights(m_scene.spots); break;
        case 4:
          if (chance(4))
          {
            m_scene.replaceBuffer(below(m_scene.copies.size()), chance(3) ? 20 + below(100) : 8192);
          }
          break;
        case 5:
          if (chance(8))
          {
            m_scene.quality.minCasterTexels = chance(2) ? 0.0f : 40.0f;
          }
          break;
        default: mutateObject(); break;
      }
    }

    Scene m_scene;
    std::mt19937 m_random;
    int m_failed = 0;
  };

} // namespace

int main()
{
  checkFactories();
  checkKeyFields();
  checkMasks();

  for (const size_t copies : { 2u, 3u })
  {
    checkCosts(copies);
    checkReturningMaps(copies);
    checkUnfinishedWrite(copies);

    for (const uint32_t seed : { 1u, 77u, 4321u })
    {
      RandomFrames(copies, seed).run();
    }
  }

  if (g_failures > 0)
  {
    std::cout << "keptShadowLists: " << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
  }

  std::cout << "keptShadowLists: " << g_checks << " checks passed\n";
  return 0;
}
