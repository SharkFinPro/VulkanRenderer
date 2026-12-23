// Headless checks of which lights are used and which get shadow maps (LightSelection.h). No engine, no GPU: ctest runs
// this.
#include "source/components/lighting/lights/LightSelection.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <vector>

namespace {

  constexpr size_t maxLights = vke::s_maxLightsPerType;
  constexpr float infinity = std::numeric_limits<float>::infinity();
  constexpr float notANumber = std::numeric_limits<float>::quiet_NaN();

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

  struct Point {
    float x = 0.0f;
    float z = 0.0f;
  };

  float distance(const Point a,
                 const Point b)
  {
    return std::hypot(a.x - b.x, a.z - b.z);
  }

  // Lights 5 apart, 20 along x and as many rows as it takes, around the origin
  std::vector<Point> grid(const size_t count)
  {
    std::vector<Point> lights;

    for (size_t i = 0; i < count; ++i)
    {
      lights.push_back({ static_cast<float>(i % 20) * 5.0f - 47.5f, static_cast<float>(i / 20) * 5.0f - 22.5f });
    }

    return lights;
  }

  std::vector<float> scoreAll(const std::vector<Point>& lights,
                              const std::vector<Point>& views)
  {
    std::vector<float> scores;

    for (const Point light : lights)
    {
      scores.push_back(vke::bestLightScore(1.0f, views, [light](const Point view) { return distance(view, light); }));
    }

    return scores;
  }

  // Each light's strength, 0 when not chosen; with fade off, 1 for every chosen light
  std::vector<float> effectiveStrengths(const std::vector<float>& scores,
                                        std::vector<uint32_t>& scratch,
                                        const bool fade = true)
  {
    const auto choice = vke::chooseLights<maxLights>(scores, scratch);
    std::vector<float> strengths(scores.size(), 0.0f);

    for (uint32_t slot = 0; slot < choice.count; ++slot)
    {
      strengths[choice.lights[slot]] = fade ? choice.strengths[slot] : 1.0f;
    }

    return strengths;
  }

  template <size_t Slots>
  bool isAllInOrder(const vke::LightChoice<Slots>& choice,
                    const size_t count)
  {
    bool right = choice.count == count;

    for (uint32_t i = 0; right && i < count; ++i)
    {
      right = choice.lights[i] == i && choice.strengths[i] == 1.0f;
    }

    return right;
  }

  void testUpToTheLimit()
  {
    std::vector<uint32_t> scratch;

    for (const size_t count : { size_t{ 0 }, size_t{ 5 }, maxLights })
    {
      // NaNs would spoil the result if the scores were read
      const std::vector<float> scores(count, notANumber);
      check(isAllInOrder(vke::chooseLights<maxLights>(scores, scratch), count), "lights within the limit are all used");
    }

    check(scratch.empty(), "lights within the limit need no scratch");

    const std::vector<float> directional { notANumber, notANumber, notANumber, notANumber };
    check(isAllInOrder(vke::chooseLights<vke::s_maxDirectionalLights>(directional, scratch), 4),
          "four directional lights are all used");
  }

  bool nearOnesAreFull(const std::vector<Point>& lights,
                       const Point camera,
                       const float radius)
  {
    std::vector<uint32_t> scratch;
    const std::vector<float> strengths = effectiveStrengths(scoreAll(lights, { camera }), scratch);
    bool full = true;

    for (size_t i = 0; i < lights.size(); ++i)
    {
      full = full && (distance(lights[i], camera) >= radius || strengths[i] == 1.0f);
    }

    return full;
  }

  void testNearLights()
  {
    std::vector<Point> lights = grid(200);
    constexpr Point camera { 11.0f, 3.0f };
    constexpr float radius = 15.0f;

    const auto near = std::ranges::count_if(lights, [camera](const Point light) { return distance(light, camera) < 15.0f; });
    check(near > 20 && near < 48, "the radius holds a fair number of lights");

    check(nearOnesAreFull(lights, camera, radius), "every near light is used at full strength");

    std::ranges::reverse(lights);
    check(nearOnesAreFull(lights, camera, radius), "also when they are submitted in reverse");
  }

  struct Sweep {
    float largestChange = 0.0f;
    size_t swaps = 0;
  };

  // Moves the camera across the grid, comparing each light's strength from one step to the next
  Sweep sweepCamera(const bool fade)
  {
    const std::vector<Point> lights = grid(200);
    std::vector<uint32_t> scratch;
    std::vector<float> previous = effectiveStrengths(scoreAll(lights, { { -20.0f, 1.3f } }), scratch, fade);
    Sweep sweep;

    for (int step = 1; step <= 4000; ++step)
    {
      const Point camera { -20.0f + static_cast<float>(step) * 0.01f, 1.3f };
      const std::vector<float> current = effectiveStrengths(scoreAll(lights, { camera }), scratch, fade);

      for (size_t i = 0; i < lights.size(); ++i)
      {
        sweep.largestChange = std::max(sweep.largestChange, std::abs(current[i] - previous[i]));
        sweep.swaps += (current[i] > 0.0f) != (previous[i] > 0.0f) ? 1 : 0;
      }

      previous = current;
    }

    return sweep;
  }

  void testContinuity()
  {
    constexpr float bound = 0.02f;
    const Sweep faded = sweepCamera(true);

    std::cout << "Largest strength change in a step: " << faded.largestChange << ", swaps: " << faded.swaps << '\n';

    check(faded.swaps > 50, "the sweep swaps lights");
    check(faded.largestChange <= bound, "no light's strength jumps as the camera moves");
    check(sweepCamera(false).largestChange > bound, "without the fade the same sweep pops");
  }

  void testTies()
  {
    std::vector<uint32_t> scratch;
    const std::vector<float> scores(100, 0.5f);
    const auto choice = vke::chooseLights<maxLights>(scores, scratch);

    check(isAllInOrder(choice, maxLights), "of equals, the first submitted are used at full strength");

    const auto again = vke::chooseLights<maxLights>(scores, scratch);
    check(again.lights == choice.lights && again.strengths == choice.strengths, "the choice among equals is stable");
  }

  void testScores()
  {
    check(vke::lightScore(2.0f, 0.0f) == 2.0f, "a light at the camera counts in full");
    check(vke::lightScore(2.0f, 1.0f) == 1.0f && vke::lightScore(2.0f, 3.0f) == 0.2f, "and by the inverse square away from it");
    check(vke::lightScore(notANumber, 1.0f) == 0.0f && vke::lightScore(1.0f, notANumber) == 0.0f, "a NaN scores nothing");
    check(vke::lightScore(infinity, 1.0f) == std::numeric_limits<float>::max(), "an infinite score is clamped");
    check(vke::lightScore(infinity, infinity) == 0.0f && vke::lightScore(1.0f, infinity) == 0.0f,
          "an infinitely far light scores nothing");
    check(vke::lightScore(-1.0f, 0.0f) == 0.0f && vke::lightScore(0.0f, 0.0f) == 0.0f,
          "a score is never negative");
    check(vke::lightBrightness(0.5f, -2.0f, 1.0f, -1.0f, 2.0f, 3.0f) == 12.0f,
          "brightness takes the largest channel and every intensity");
  }

  void testOddScores()
  {
    const std::array<float, 5> odd { notANumber, infinity, -5.0f, 0.0f, 1e38f };
    std::vector<float> scores;

    for (size_t i = 0; i < 100; ++i)
    {
      scores.push_back(vke::lightScore(odd[i % odd.size()], 0.0f));
    }

    std::vector<uint32_t> scratch;
    const auto choice = vke::chooseLights<maxLights>(scores, scratch);
    bool inRange = choice.count == maxLights;

    for (uint32_t slot = 0; slot < choice.count; ++slot)
    {
      inRange = inRange && choice.strengths[slot] >= 0.0f && choice.strengths[slot] <= 1.0f;
    }

    check(inRange, "odd intensities give strengths between 0 and 1");
    const auto bright = std::count_if(choice.lights.begin(), choice.lights.end(),
                                      [&scores](const uint32_t light) { return scores[light] > 0.0f; });
    check(bright == 40, "the infinite and huge lights all come before the NaN, negative and zero ones");
  }

  void testTwoViews()
  {
    const std::vector<Point> lights = grid(200);
    const std::vector<Point> views { { -40.0f, -15.0f }, { 40.0f, 15.0f } };
    std::vector<uint32_t> scratch;
    const std::vector<float> both = effectiveStrengths(scoreAll(lights, views), scratch);
    const std::vector<float> first = effectiveStrengths(scoreAll(lights, { views[0] }), scratch);
    bool keepsBoth = true;
    bool firstDropsSome = false;

    for (size_t i = 0; i < lights.size(); ++i)
    {
      const bool near = std::ranges::any_of(views, [&](const Point view) { return distance(view, lights[i]) < 12.0f; });
      keepsBoth = keepsBoth && (!near || both[i] == 1.0f);
      firstDropsSome = firstDropsSome || (near && first[i] == 0.0f);
    }

    check(keepsBoth, "two views keep the lights near each");
    check(firstDropsSome, "one view alone would not");
  }

  // Every map's light names that map back, has a strength, and no other light has a map
  bool isConsistent(const vke::ShadowMapAssignment& assignment)
  {
    uint32_t mapped = 0;

    for (size_t light = 0; light < assignment.mapOf.size(); ++light)
    {
      const int32_t map = assignment.mapOf[light];

      if (map < 0)
      {
        continue;
      }

      ++mapped;

      if (static_cast<uint32_t>(map) >= assignment.count || assignment.lightOf[map] != light)
      {
        return false;
      }
    }

    return mapped == assignment.count && assignment.count <= vke::s_maxShadowMapsPerType;
  }

  void testShadowMapsWithinTheLimit()
  {
    std::vector<uint32_t> scratch;
    int asked = 0;
    const auto score = [&asked](size_t) {
      ++asked;
      return notANumber;
    };

    const auto assignment = vke::assignShadowMaps(40, [](const size_t i) { return i % 4 == 1; }, score, scratch);

    check(assignment.count == 10 && isConsistent(assignment), "only casters get maps");
    check(assignment.mapOf[1] == 0 && assignment.mapOf[5] == 1 && assignment.strengthOf[5] == 1.0f,
          "maps follow slot order at full strength");
    check(asked == 0, "scores are not asked for when every caster has a map");
    check(vke::assignShadowMaps(0, [](size_t) { return true; }, score, scratch).count == 0, "no lights get no maps");
  }

  void testShadowMapsOfChosenLights()
  {
    const std::vector<float> scores = scoreAll(grid(200), { { 0.0f, 0.0f } });
    std::vector<uint32_t> scratch;
    const auto choice = vke::chooseLights<maxLights>(scores, scratch);
    const auto casts = [&choice](const size_t slot) { return choice.lights[slot] % 2 == 0; };
    const auto assignment = vke::assignShadowMaps(choice.count, casts,
                                                  [&](const size_t slot) { return scores[choice.lights[slot]]; }, scratch);

    check(assignment.count == 16 && isConsistent(assignment), "more casters than maps fill the maps");

    float weakestMapped = infinity;
    float strongestLeft = 0.0f;

    for (size_t slot = 0; slot < maxLights; ++slot)
    {
      const float value = scores[choice.lights[slot]];

      if (assignment.mapOf[slot] >= 0)
      {
        check(casts(slot), "a light with a map casts shadows");
        weakestMapped = std::min(weakestMapped, value);
      }
      else if (casts(slot))
      {
        strongestLeft = std::max(strongestLeft, value);
      }
    }

    check(weakestMapped >= strongestLeft, "the maps go to the best scored casters");
  }

  void testAThousandLights()
  {
    const std::vector<float> scores = scoreAll(grid(1000), { { 0.0f, 100.0f } });
    std::vector<uint32_t> scratch;
    const auto choice = vke::chooseLights<maxLights>(scores, scratch);
    const std::vector<float> strengths = effectiveStrengths(scores, scratch);

    std::vector<float> sorted = scores;
    std::ranges::sort(sorted, std::greater{});

    bool best = choice.count == maxLights &&
                std::is_sorted(choice.lights.begin(), choice.lights.end());

    for (size_t i = 0; i < scores.size(); ++i)
    {
      best = best && (scores[i] > sorted[maxLights] || strengths[i] == 0.0f) && (scores[i] < sorted[47] || strengths[i] == 1.0f);
    }

    check(best, "of a thousand lights the best are used, in submission order");
  }

} // namespace

int main()
{
  testUpToTheLimit();
  testNearLights();
  testContinuity();
  testTies();
  testScores();
  testOddScores();
  testTwoViews();
  testShadowMapsWithinTheLimit();
  testShadowMapsOfChosenLights();
  testAThousandLights();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
