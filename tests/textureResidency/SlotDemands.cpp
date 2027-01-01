// The demand walk over slot arrays and its fold by material (SlotDemand.h), against noting every slot one by one
#include "Check.h"
#include "components/renderingManager/renderer3D/SlotDemand.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

namespace {

  constexpr float s_infinity = std::numeric_limits<float>::infinity();
  constexpr float s_nan = std::numeric_limits<float>::quiet_NaN();

  // Which textures a material's slots note: some are shared, and a material may use one as both
  using TextureUse = std::pair<uint32_t, uint32_t>;

  constexpr std::array<TextureUse, 5> s_materials { { { 0, 1 }, { 2, 3 }, { 4, 4 }, { 0, 5 }, { 6, 1 } } };

  struct Slot {
    glm::mat4 model { 1.0f };
    glm::vec2 textureScale { 1.0f };
    vke::AABB bounds;
    float density = 0.0f;
    vke::ViewMask viewMask;
    uint32_t material = 0;
    bool cutout = false;
    bool unscaled = true; // Whether its pipeline shows textures as finely as the surface
  };

  struct Frame {
    std::vector<Slot> slots;
    std::vector<vke::LodCamera> cameras;
    std::vector<vke::TextureView> views;
    bool traced = false;
  };

  class Random {
  public:
    explicit Random(const uint32_t seed) : m_engine(seed) {}

    uint32_t below(const uint32_t count)
    {
      return m_engine() % count;
    }

    bool oneIn(const uint32_t count)
    {
      return below(count) == 0;
    }

    float in(const float low,
             const float high)
    {
      return std::uniform_real_distribution(low, high)(m_engine);
    }

    // Now and then one that no arithmetic should be done with
    float scale()
    {
      constexpr std::array odd { 0.0f, -2.0f, s_infinity, s_nan, 1e30f, 1e-30f };

      return oneIn(12) ? odd[below(odd.size())] : in(0.05f, 20.0f);
    }

    glm::vec3 point(const float reach)
    {
      return { in(-reach, reach), in(-reach, reach), in(-reach, reach) };
    }

  private:
    std::mt19937 m_engine;
  };

  void addView(Frame& frame,
               Random& random)
  {
    const glm::vec3 position = random.oneIn(20) ? glm::vec3(s_nan) : random.point(30.0f);
    const glm::mat4 projection = random.oneIn(4) ? glm::ortho(-10.0f, 10.0f, -10.0f, 10.0f, 0.1f, 500.0f)
                                                 : glm::perspective(1.0f, 1.5f, 0.1f, 500.0f);
    const glm::mat4 view = glm::lookAt(random.point(30.0f), random.point(5.0f), glm::vec3(0.0f, 1.0f, 0.0f));

    frame.cameras.push_back(vke::makeTextureCamera(position, projection, random.in(200.0f, 2000.0f)));
    frame.views.push_back({ vke::Frustum::fromViewProjection(projection * view),
                            vke::ViewMask::fromSlot(static_cast<uint32_t>(frame.views.size())) });
  }

  Slot makeSlot(Random& random)
  {
    Slot slot;
    const glm::vec3 center = random.point(40.0f);
    // Some hold a camera, which is then at no distance from them
    const float half = random.oneIn(15) ? 60.0f : random.in(0.1f, 3.0f);

    slot.model = glm::scale(glm::translate(glm::mat4(1.0f), center),
                            glm::vec3(random.scale(), random.scale(), random.scale()));
    slot.textureScale = { random.scale(), random.scale() };
    slot.bounds = { center - half, center + half };
    // A square, so never negative
    slot.density = random.oneIn(10) ? 0.0f : std::abs(random.scale());
    slot.viewMask = vke::ViewMask::fromBits(random.below(16));
    slot.cutout = random.oneIn(5);
    slot.unscaled = !random.oneIn(8);

    return slot;
  }

  Frame makeFrame(Random& random)
  {
    Frame frame;

    for (uint32_t i = random.below(4); i > 0; --i)
    {
      addView(frame, random);
    }

    frame.traced = random.oneIn(6);

    // In runs of a material, as objects are submitted, some of one slot
    uint32_t material = 0;

    for (uint32_t i = random.below(300); i > 0; --i)
    {
      material = random.oneIn(3) ? random.below(s_materials.size()) : material;
      frame.slots.push_back(makeSlot(random));
      frame.slots.back().material = material;
    }

    return frame;
  }

  struct Textures {
    std::array<vke::TextureDemand, 7> demands;
    vke::DemandAlerts alerts;

    void note(const uint32_t material,
              const float coords,
              const bool seen)
    {
      demands[s_materials[material].first].note(coords, seen);
      demands[s_materials[material].second].note(coords, seen);
    }
  };

  void armAlerts(Textures& noted,
                 Textures& folded,
                 Random& random)
  {
    for (Textures* textures : { &noted, &folded })
    {
      textures->alerts.reserve(textures->demands.size());
    }

    for (uint32_t i = 0; i < noted.demands.size(); ++i)
    {
      const float alertBelow = random.oneIn(4) ? 0.0f : random.in(0.0f, 0.01f);

      for (Textures* textures : { &noted, &folded })
      {
        textures->demands[i].alertBelow = alertBelow;
        textures->demands[i].alertIndex = i;
        textures->demands[i].alerts = &textures->alerts;
      }
    }
  }

  // The formula as a single slot is noted, reading its model matrix. Returns whether the slot is seen.
  bool noteAlone(const Frame& frame,
                 const Slot& slot,
                 Textures& textures)
  {
    bool seen = frame.traced;

    for (const vke::TextureView& view : frame.views)
    {
      seen = seen || (slot.viewMask.includes(view.mask) && view.frustum.intersects(slot.bounds));
    }

    const float pixel = vke::allowedLodErrorSquared(frame.cameras, slot.bounds, slot.cutout, [&](const size_t view) {
      return slot.viewMask.includes(frame.views[view].mask);
    });

    if (pixel != std::numeric_limits<float>::max())
    {
      textures.note(slot.material,
                    slot.unscaled ? vke::coordsPerPixelSquared(pixel, slot.density,
                                                               vke::largestScaleSquared(slot.model), slot.textureScale)
                                  : 0.0f,
                    seen);
    }

    return seen;
  }

  // Ranges of grain slots, the last one first, as workers may take them
  std::vector<vke::SlotDemand> walk(const Frame& frame,
                                    const size_t grain)
  {
    std::vector<vke::SlotDemand> demands(frame.slots.size());

    for (size_t end = demands.size(); end > 0; end -= std::min(grain, end))
    {
      for (size_t i = end - std::min(grain, end); i < end; ++i)
      {
        const Slot& slot = frame.slots[i];
        const vke::SlotTexels texels =
          slot.unscaled ? vke::SlotTexels { slot.density, vke::largestScaleSquared(slot.model), slot.textureScale }
                        : vke::SlotTexels {};

        demands[i] = vke::slotDemandOf(texels, slot.bounds, slot.viewMask, slot.cutout, frame.cameras, frame.views,
                                       frame.traced);
      }
    }

    return demands;
  }

  bool isSame(const Textures& noted,
              const Textures& folded)
  {
    bool same = true;

    for (size_t i = 0; i < noted.demands.size(); ++i)
    {
      same = same && noted.demands[i].coordsPerPixelSquared == folded.demands[i].coordsPerPixelSquared &&
             noted.demands[i].seen == folded.demands[i].seen &&
             noted.demands[i].alertBelow == folded.demands[i].alertBelow;
    }

    // Each is on the list once, whatever the order within a run
    return same && std::ranges::is_permutation(noted.alerts.first(noted.demands.size()),
                                               folded.alerts.first(folded.demands.size()));
  }

  void checkRandomFrames()
  {
    Random random(7);
    bool demands = true;
    bool seen = true;

    for (int i = 0; i < 2000; ++i)
    {
      const Frame frame = makeFrame(random);
      const size_t grain = random.oneIn(3) ? frame.slots.size() + 1 : 1 + random.below(50);

      Textures noted;
      Textures folded;
      armAlerts(noted, folded, random);

      const std::vector<vke::SlotDemand> walked = walk(frame, grain);

      for (size_t slot = 0; slot < frame.slots.size(); ++slot)
      {
        const bool alone = noteAlone(frame, frame.slots[slot], noted);
        seen = seen && walked[slot].seen == alone;
      }

      vke::foldSlotDemands(walked,
                           [&](const uint32_t slot) { return frame.slots[slot].material; },
                           [&](const uint32_t material, const float coords, const bool inView) {
                             folded.note(material, coords, inView);
                           });

      demands = demands && isSame(noted, folded);
    }

    check(demands, "folded slots ask of every texture what noting each slot does");
    check(seen, "and each slot is seen as it is alone");
  }

  void checkRuns()
  {
    constexpr float none = vke::SlotDemand::s_none;
    const std::vector<vke::SlotDemand> demands { { none, true }, { 4.0f, false }, { none, true }, { 2.0f, true },
                                                 { 3.0f, false }, { 5.0f, false }, { none, false } };
    // Of the slots that demand nothing, whose material ends no run
    constexpr std::array<uint32_t, 7> materials { 9, 1, 9, 1, 1, 2, 9 };

    std::vector<std::pair<uint32_t, vke::SlotDemand>> notes;

    vke::foldSlotDemands(demands,
                         [&](const uint32_t slot) { return materials[slot]; },
                         [&](const uint32_t material, const float coords, const bool seen) {
                           notes.push_back({ material, { coords, seen } });
                         });

    check(notes.size() == 2 && notes[0].first == 1 && notes[0].second.coords == 2.0f && notes[0].second.seen &&
            notes[1].first == 2 && notes[1].second.coords == 5.0f && !notes[1].second.seen,
          "a run of one material is noted once, and what demands nothing not at all");
  }

} // namespace

void checkSlotDemands()
{
  checkRandomFrames();
  checkRuns();
}
