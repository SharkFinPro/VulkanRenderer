// Headless checks of how shown shadows follow the ones asked for over time (ShadowFade.h), with the camera turning
// through lights rated as LightingManager rates them. No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightSelection.h"
#include "source/components/lighting/lights/ShadowFade.h"
#include "source/components/lighting/lights/ShadowImpact.h"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <random>
#include <unordered_map>
#include <vector>

namespace {

  constexpr float frameSeconds = 1.0f / 60.0f;
  constexpr float step = frameSeconds / vke::s_shadowFadeSeconds;
  constexpr float rounding = 1e-5f;
  constexpr size_t defaultMaps = 16;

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

  struct Light {
    uint64_t id = 0;
    float impact = 1.0f;
    bool casts = true;
  };

  // One type's frames as LightingManager makes them: the first lights of the submission are the ones lit
  struct Frames {
    vke::ShadowFade fade;
    vke::ShadowMapScratch scratch;
    vke::ShadowMapAssignment target;
    vke::ShadowMapAssignment shown;
    size_t slots = vke::s_maxLightsPerType;

    void next(const std::vector<Light>& lights,
              const size_t maxMaps,
              const float seconds = frameSeconds)
    {
      std::vector<uint32_t> lit(std::min(lights.size(), slots));
      std::iota(lit.begin(), lit.end(), 0u);

      vke::assignShadowMaps(maxMaps, lights.size(), lit, [&](const size_t i) { return lights[i].casts; },
                            [&](const size_t i) { return lights[i].impact; }, scratch, target);
      fade.apply(maxMaps, lit, target, scratch, [&](const size_t i) { return lights[i].id; }, seconds, shown);
    }
  };

  float strengthOf(const vke::ShadowMapAssignment& assignment,
                   const size_t slot)
  {
    return assignment.mapOf[slot] >= 0 ? assignment.strengthOf[slot] : 0.0f;
  }

  bool isNear(const float a,
              const float b)
  {
    return std::abs(a - b) <= rounding;
  }

  // Every held map names its light back, and no light is without its number
  bool isConsistent(const vke::ShadowMapAssignment& assignment,
                    const size_t maxMaps)
  {
    uint32_t mapped = 0;

    for (size_t slot = 0; slot < assignment.mapOf.size(); ++slot)
    {
      const int32_t map = assignment.mapOf[slot];

      if (map >= 0 && (static_cast<uint32_t>(map) >= assignment.count() || assignment.lightOf[map] != slot))
      {
        return false;
      }

      mapped += map >= 0 ? 1 : 0;
    }

    return mapped == assignment.count() && assignment.count() <= maxMaps;
  }

  // Two lights for one map, the first at full strength
  Frames settledPair(std::vector<Light>& lights)
  {
    lights = { { .id = 1, .impact = 2.0f }, { .id = 2, .impact = 1.0f } };
    Frames frames;
    frames.next(lights, 1);

    return frames;
  }

  void testFirstFrame()
  {
    std::vector<Light> lights;
    const Frames frames = settledPair(lights);

    check(strengthOf(frames.shown, 0) == 1.0f && strengthOf(frames.shown, 1) == 0.0f,
          "the first frame shows what it asks for");
  }

  void testHandOver()
  {
    std::vector<Light> lights;
    Frames frames = settledPair(lights);
    std::swap(lights[0].impact, lights[1].impact);
    bool gradual = true;
    float previousFirst = 1.0f;
    float previousSecond = 0.0f;
    int handedAt = 0;

    for (int frame = 1; frame <= 60; ++frame)
    {
      frames.next(lights, 1);
      const float first = strengthOf(frames.shown, 0);
      const float second = strengthOf(frames.shown, 1);
      gradual = gradual && isConsistent(frames.shown, 1) && std::abs(first - previousFirst) <= step + rounding &&
                std::abs(second - previousSecond) <= step + rounding && (first == 0.0f || second == 0.0f);
      handedAt = handedAt == 0 && frames.shown.mapOf[1] >= 0 ? frame : handedAt;
      previousFirst = first;
      previousSecond = second;
    }

    check(gradual, "a map changes hands a step at a time, one light holding it");
    check(handedAt >= 15 && handedAt <= 17, "once the old light's shadow is out, a quarter of a second on");
    check(previousSecond == 1.0f, "and the new one ends in full");

    frames.next(lights, 1, 0.0f);
    check(strengthOf(frames.shown, 1) == 1.0f, "no time changes nothing");
  }

  // The second light outranks the first; then something happens to the first
  template <typename Change>
  float secondAfter(const Change change)
  {
    std::vector<Light> lights;
    Frames frames = settledPair(lights);
    std::swap(lights[0].impact, lights[1].impact);
    frames.next(lights, 1);
    change(lights);
    frames.next(lights, 1);

    const size_t second = static_cast<size_t>(std::ranges::find(lights, uint64_t{ 2 }, &Light::id) - lights.begin());

    return strengthOf(frames.shown, second);
  }

  void testReleasedAtOnce()
  {
    // Fading in after the first leaves, rather than at once: it was in view all along
    check(isNear(secondAfter([](auto& lights) { lights[0].impact = 0.0f; }), step),
          "a light no view can see gives its map up at once");
    check(isNear(secondAfter([](auto& lights) { lights[0].casts = false; }), step),
          "so does one that stops casting");
    check(isNear(secondAfter([](auto& lights) { lights.erase(lights.begin()); }), step), "and one not submitted");
    check(secondAfter([](auto&) {}) == 0.0f, "while another waits for the holder's shadow to fade");
  }

  void testShownAtOnce()
  {
    for (const bool stopsCasting : { false, true })
    {
      std::vector<Light> lights;
      Frames frames = settledPair(lights);
      Light& first = lights[0];
      first.casts = !stopsCasting;
      first.impact = stopsCasting ? first.impact : 0.0f;
      frames.next(lights, 2);
      first = { .id = 1, .impact = 2.0f };
      frames.next(lights, 2);

      check(strengthOf(frames.shown, 0) == 1.0f, "a light back in view, or casting again, shows at once");
    }

    std::vector<Light> lights;
    Frames frames = settledPair(lights);
    std::swap(lights[0].impact, lights[1].impact);
    frames.next(lights, 0);
    check(frames.shown.count() == 0, "a frame that draws no maps shows none");

    frames.next(lights, 1);
    check(strengthOf(frames.shown, 1) == 1.0f, "and the next shows its own at once");

    std::swap(lights[0].impact, lights[1].impact);
    frames.fade.reset();
    frames.next(lights, 1);
    check(strengthOf(frames.shown, 0) == 1.0f, "as does the frame after a reset");
  }

  void testNewLightAtTheSameAddress()
  {
    std::vector<Light> lights;
    Frames frames = settledPair(lights);

    // The first is destroyed and another made where it was
    lights[0].id = 3;
    frames.next(lights, 1);

    check(strengthOf(frames.shown, 0) == 1.0f && frames.shown.count() == 1, "a new light starts as new");

    lights[0] = { .id = 4, .impact = 0.5f };
    frames.next(lights, 1);
    check(isNear(strengthOf(frames.shown, 1), step), "and takes nothing over from the one before");
  }

  void testFreeMapsGoByImpact()
  {
    std::vector<Light> lights { { 1, 5.0f }, { 2, 4.0f }, { 3, 1.0f }, { 4, 1.0f } };
    Frames frames;
    frames.next(lights, 2);
    lights[0].impact = 1.0f;
    lights[1].impact = 1.0f;
    lights[2].impact = 4.0f;
    lights[3].impact = 5.0f;
    frames.next(lights, 2);
    lights.erase(lights.begin());
    frames.next(lights, 2);

    check(frames.shown.mapOf[2] >= 0 && frames.shown.mapOf[1] < 0, "a free map goes to the light of most impact");
  }

  void testSubmittedTwice()
  {
    Frames frames;
    frames.next({ { .id = 1, .impact = 2.0f }, { .id = 2, .impact = 3.0f } }, 2);

    const std::vector<Light> lights {
      { .id = 1, .impact = 2.0f }, { .id = 1, .impact = 2.0f }, { .id = 2, .impact = 3.0f }
    };
    bool kept = true;

    for (int frame = 0; frame < 60; ++frame)
    {
      frames.next(lights, 2);
      kept = kept && strengthOf(frames.shown, 2) == 1.0f && isConsistent(frames.shown, 2);
    }

    check(kept, "a light submitted twice takes no map from another");

    Frames steady;
    bool full = true;

    for (int frame = 0; frame < 10; ++frame)
    {
      steady.next(lights, 3);
      full = full && strengthOf(steady.shown, 0) == 1.0f && strengthOf(steady.shown, 1) == 1.0f;
    }

    check(full, "and has a shadow for each time while there are maps");
  }

  void testReordered()
  {
    std::mt19937 random(5);
    std::vector<Light> lights;

    for (uint64_t id = 1; id <= 40; ++id)
    {
      lights.push_back({ id, static_cast<float>(id) });
    }

    std::vector<Light> shuffled = lights;
    Frames straight;
    Frames mixed;
    bool same = true;

    for (int frame = 0; frame < 200; ++frame)
    {
      for (Light& light : lights)
      {
        light.impact = 1.0f + static_cast<float>((light.id * 7 + static_cast<uint64_t>(frame / 20) * 13) % 41);
      }

      std::ranges::shuffle(shuffled, random);

      for (Light& light : shuffled)
      {
        light.impact = lights[light.id - 1].impact;
      }

      straight.next(lights, 8);
      mixed.next(shuffled, 8);

      for (size_t slot = 0; slot < shuffled.size(); ++slot)
      {
        same = same && isNear(strengthOf(mixed.shown, slot), strengthOf(straight.shown, shuffled[slot].id - 1));
      }
    }

    check(same, "the order of submission changes nothing");
  }

  // More maps than the default, from fewer than the lights in the buffer to more than there are
  void testManyMaps()
  {
    for (const size_t maxMaps : { size_t{ 40 }, vke::s_maxLightsPerType, size_t{ 200 } })
    {
      std::vector<Light> lights;

      for (uint64_t id = 1; id <= 100; ++id)
      {
        lights.push_back({ id, static_cast<float>(101 - id) });
      }

      Frames frames;
      frames.next(lights, maxMaps);
      const size_t most = std::min(maxMaps, vke::s_maxLightsPerType);
      check(frames.shown.count() == most && isConsistent(frames.shown, most), "a map for each light up to the limit");

      // The first light in the buffer gives its map to none, the rest keep theirs
      lights[0].casts = false;
      frames.next(lights, maxMaps);
      check(frames.shown.mapOf[0] < 0 && isConsistent(frames.shown, most) && strengthOf(frames.shown, 1) == 1.0f,
            "and one that stops casting gives it up");
    }
  }

  // Nothing but the constants limits the lights to 64: hundreds of lights and maps fade as a few do
  void testSeveralHundred()
  {
    constexpr size_t maxMaps = 300;
    std::vector<Light> lights;

    for (uint64_t id = 1; id <= 700; ++id)
    {
      lights.push_back({ id, static_cast<float>(701 - id) });
    }

    Frames frames;
    frames.slots = 500;
    frames.next(lights, maxMaps);
    check(frames.shown.count() == maxMaps && isConsistent(frames.shown, maxMaps), "three hundred maps are shown");

    for (size_t i = 0; i < 100; ++i)
    {
      lights[i].impact = 0.5f;
    }

    frames.next(lights, maxMaps);
    check(isConsistent(frames.shown, maxMaps) && isNear(strengthOf(frames.shown, 0), 1.0f - step) &&
            strengthOf(frames.shown, 300) == 0.0f, "a hundred of them hand theirs over a step at a time");

    for (int frame = 0; frame < 60; ++frame)
    {
      frames.next(lights, maxMaps);
    }

    check(frames.shown.mapOf[0] < 0 && strengthOf(frames.shown, 300) == 1.0f && isConsistent(frames.shown, maxMaps),
          "and end with them handed over");
  }

  struct Caster {
    glm::vec3 position;
    float range;
    float brightness;
  };

  std::vector<Caster> scatter(const size_t count)
  {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> place(-50.0f, 50.0f);
    std::uniform_real_distribution<float> range(3.0f, 14.0f);
    std::uniform_real_distribution<float> brightness(1.0f, 6.0f);
    std::vector<Caster> casters;

    for (size_t i = 0; i < count; ++i)
    {
      casters.push_back({ { place(random), 3.0f, place(random) }, range(random), brightness(random) });
    }

    return casters;
  }

  // The casters rated by a camera that has turned so far, moving as it turns
  std::vector<Light> seenFrom(const std::vector<Caster>& casters,
                              const float degrees)
  {
    const float turn = glm::radians(degrees);
    const glm::vec3 position(15.0f * std::cos(turn * 0.5f), 4.0f, 15.0f * std::sin(turn * 0.5f));
    glm::mat4 projection = glm::perspective(glm::radians(45.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    projection[1][1] *= -1;
    const glm::mat4 look = glm::lookAt(position, position + glm::vec3(std::sin(turn), -0.1f, std::cos(turn)),
                                       glm::vec3(0.0f, 1.0f, 0.0f));
    const vke::CameraView view { .position = position,
                                 .frustum = vke::Frustum::fromViewProjection(projection * look) };
    std::vector<Light> lights;

    for (size_t i = 0; i < casters.size(); ++i)
    {
      const Caster& caster = casters[i];
      lights.push_back({ i + 1, vke::shadowImpact(caster.brightness, caster.range, { caster.position, caster.range },
                                                  caster.position, { &view, 1 }) });
    }

    return lights;
  }

  struct Turn {
    float shownChange = 0.0f; // Largest in a frame, of a light seen in both
    float askedChange = 0.0f; // The same of what is asked for
    size_t swaps = 0;
    bool consistent = true;
  };

  float changeOf(const vke::ShadowMapAssignment& from,
                 const vke::ShadowMapAssignment& to,
                 const size_t slot)
  {
    return std::abs(strengthOf(to, slot) - strengthOf(from, slot));
  }

  Turn turnCamera(const float degreesPerSecond)
  {
    const std::vector<Caster> casters = scatter(60);
    std::vector<Light> previous = seenFrom(casters, 0.0f);
    Frames frames;
    frames.next(previous, defaultMaps);
    Turn turn;
    const int steps = static_cast<int>(720.0f / (degreesPerSecond * frameSeconds));

    for (int i = 1; i <= steps; ++i)
    {
      const std::vector<Light> lights = seenFrom(casters, static_cast<float>(i) * degreesPerSecond * frameSeconds);
      const vke::ShadowMapAssignment shown = frames.shown;
      const vke::ShadowMapAssignment asked = frames.target;
      frames.next(lights, defaultMaps);
      turn.consistent = turn.consistent && isConsistent(frames.shown, defaultMaps);

      for (size_t slot = 0; slot < lights.size(); ++slot)
      {
        if (previous[slot].impact > 0.0f && lights[slot].impact > 0.0f)
        {
          turn.shownChange = std::max(turn.shownChange, changeOf(shown, frames.shown, slot));
          turn.askedChange = std::max(turn.askedChange, changeOf(asked, frames.target, slot));
          turn.swaps += (shown.mapOf[slot] >= 0) != (frames.shown.mapOf[slot] >= 0) ? 1 : 0;
        }
      }

      previous = lights;
    }

    return turn;
  }

  void testTurning()
  {
    for (const float speed : { 60.0f, 180.0f })
    {
      const Turn turn = turnCamera(speed);

      std::cout << "Turning " << speed << " degrees a second: shown " << turn.shownChange << " a frame, asked for "
                << turn.askedChange << ", " << turn.swaps << " maps taken or given up in view\n";

      check(turn.consistent, "never more maps than the limit, each with one light");
      check(turn.swaps > 20, "maps move between lights in view");
      check(turn.shownChange <= step + rounding, "no shadow in view changes faster than the fade");
      check(turn.askedChange > 2.0f * step, "which what is asked for does");
    }
  }

  void testSettles()
  {
    const std::vector<Caster> casters = scatter(60);
    Frames frames;

    for (int i = 0; i <= 90; ++i)
    {
      frames.next(seenFrom(casters, static_cast<float>(i) * 3.0f), defaultMaps);
    }

    for (int i = 0; i < 60; ++i)
    {
      frames.next(seenFrom(casters, 270.0f), defaultMaps);
    }

    bool plain = frames.shown.count() > 0;

    for (size_t slot = 0; slot < casters.size(); ++slot)
    {
      plain = plain && isNear(strengthOf(frames.shown, slot), strengthOf(frames.target, slot));
    }

    check(plain, "a second after the camera stops, the plain ranking is shown");
  }

} // namespace

int main()
{
  testFirstFrame();
  testHandOver();
  testReleasedAtOnce();
  testShownAtOnce();
  testNewLightAtTheSameAddress();
  testFreeMapsGoByImpact();
  testSubmittedTwice();
  testReordered();
  testManyMaps();
  testSeveralHundred();
  testTurning();
  testSettles();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
