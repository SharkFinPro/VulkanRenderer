// Headless checks of which lights are used and which get shadow maps (LightSelection.h, ShadowMapLimits.h). No engine,
// no GPU: ctest runs this.
#include "source/components/lighting/lights/LightSelection.h"
#include "source/components/lighting/lights/ShadowMapLimits.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <numeric>
#include <span>
#include <vector>

namespace {

  constexpr size_t maxLights = vke::s_maxLightsPerType;
  constexpr size_t defaultMaps = vke::ShadowMapLimits{}.pointLights;
  constexpr uint32_t largest = std::numeric_limits<uint32_t>::max();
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

  vke::LightChoice choose(const std::vector<float>& scores,
                          std::vector<uint32_t>& scratch,
                          const size_t slots = maxLights)
  {
    vke::LightChoice choice;
    vke::chooseLights(scores, scratch, slots, choice);

    return choice;
  }

  template <typename CastsShadows, typename Score>
  vke::ShadowMapAssignment assign(const size_t maxMaps,
                                  const size_t submittedLights,
                                  const std::span<const uint32_t> chosen,
                                  CastsShadows&& castsShadows,
                                  Score&& score,
                                  vke::ShadowMapScratch& scratch)
  {
    vke::ShadowMapAssignment assignment;
    vke::assignShadowMaps(maxMaps, submittedLights, chosen, castsShadows, score, scratch, assignment);

    return assignment;
  }

  // Each light's strength, 0 when not chosen; with fade off, 1 for every chosen light
  std::vector<float> effectiveStrengths(const std::vector<float>& scores,
                                        std::vector<uint32_t>& scratch,
                                        const bool fade = true)
  {
    const vke::LightChoice choice = choose(scores, scratch);
    std::vector<float> strengths(scores.size(), 0.0f);

    for (uint32_t slot = 0; slot < choice.lights.size(); ++slot)
    {
      strengths[choice.lights[slot]] = fade ? choice.strengths[slot] : 1.0f;
    }

    return strengths;
  }

  bool isAllInOrder(const vke::LightChoice& choice,
                    const size_t count)
  {
    bool right = choice.lights.size() == count && choice.strengths.size() == count;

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
      check(isAllInOrder(choose(scores, scratch), count), "lights within the limit are all used");
    }

    check(scratch.empty(), "lights within the limit need no scratch");

    const std::vector<float> directional { notANumber, notANumber, notANumber, notANumber };
    check(isAllInOrder(choose(directional, scratch, vke::s_maxDirectionalLights), 4),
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
    const auto choice = choose(scores, scratch);

    check(isAllInOrder(choice, maxLights), "of equals, the first submitted are used at full strength");

    const auto again = choose(scores, scratch);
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
    const auto choice = choose(scores, scratch);
    bool inRange = choice.lights.size() == maxLights;

    for (uint32_t slot = 0; slot < choice.lights.size(); ++slot)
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

      if (static_cast<uint32_t>(map) >= assignment.count() || assignment.lightOf[map] != light)
      {
        return false;
      }
    }

    return mapped == assignment.count() && assignment.count() <= assignment.mapOf.size();
  }

  std::vector<uint32_t> firstLights(const uint32_t count)
  {
    std::vector<uint32_t> lights(count);
    std::iota(lights.begin(), lights.end(), 0u);

    return lights;
  }

  // Every fourth light casts shadows. How much shadow each light shows, its own strength times its map's: ranked among
  // all the casters, or as a control among those in the light buffer alone
  std::vector<float> shownShadows(const std::vector<float>& scores,
                                  const bool rankAll)
  {
    std::vector<uint32_t> order;
    vke::ShadowMapScratch scratch;
    const auto choice = choose(scores, order);
    const auto casts = [](const size_t light) { return light % 4 == 0; };

    const auto assignment = rankAll
      ? assign(defaultMaps, scores.size(), choice.lights, casts,
                              [&](const size_t i) { return scores[i]; }, scratch)
      : assign(defaultMaps, choice.lights.size(), firstLights(static_cast<uint32_t>(choice.lights.size())),
                              [&](const size_t slot) { return casts(choice.lights[slot]); },
                              [&](const size_t slot) { return scores[choice.lights[slot]]; }, scratch);

    std::vector<float> shown(scores.size(), 0.0f);

    for (uint32_t slot = 0; slot < choice.lights.size(); ++slot)
    {
      shown[choice.lights[slot]] = choice.strengths[slot] * assignment.strengthOf[slot];
    }

    return shown;
  }

  float largestShadowChange(const bool rankAll)
  {
    const std::vector<Point> lights = grid(200);
    std::vector<float> previous = shownShadows(scoreAll(lights, { { -20.0f, 1.3f } }), rankAll);
    float largest = 0.0f;

    for (int step = 1; step <= 4000; ++step)
    {
      const std::vector<float> current =
        shownShadows(scoreAll(lights, { { -20.0f + static_cast<float>(step) * 0.01f, 1.3f } }), rankAll);

      for (size_t i = 0; i < lights.size(); ++i)
      {
        largest = std::max(largest, std::abs(current[i] - previous[i]));
      }

      previous = current;
    }

    return largest;
  }

  void testShadowContinuity()
  {
    constexpr float bound = 0.03f;
    const float ranked = largestShadowChange(true);
    const float control = largestShadowChange(false);

    std::cout << "Largest shadow change in a step: " << ranked << ", ranking only the used casters: " << control << '\n';

    check(ranked <= bound, "no shadow jumps when a caster enters or leaves the lights in use");
    check(control > bound, "ranking only the casters in use would pop");
  }

  void testCasterNotInUse()
  {
    // Ten casters, three of them past the lights in use
    vke::ShadowMapScratch scratch;
    const auto assignment = assign(defaultMaps, 100, firstLights(maxLights),
                                                  [](const size_t i) { return i % 10 == 0; },
                                                  [](size_t) { return 1.0f; }, scratch);

    check(assignment.count() == 7 && isConsistent(assignment), "casters that are not in use get no map");
  }

  void testShadowMapsWithinTheLimit()
  {
    vke::ShadowMapScratch scratch;
    int asked = 0;
    const auto score = [&asked](size_t) {
      ++asked;
      return 1.0f;
    };

    const auto assignment = assign(defaultMaps, 40, firstLights(40),
                                                  [](const size_t i) { return i % 4 == 1; }, score, scratch);

    check(assignment.count() == 10 && isConsistent(assignment), "only casters get maps");
    check(assignment.mapOf[1] == 0 && assignment.mapOf[5] == 1 && assignment.strengthOf[5] == 1.0f,
          "maps follow slot order at full strength");
    check(asked == 10, "every caster is rated");
    check(assign(defaultMaps, 0, {}, [](size_t) { return true; }, score, scratch).count() == 0,
          "no lights get no maps");
  }

  void testShadowMapsOfChosenLights()
  {
    const std::vector<float> scores = scoreAll(grid(200), { { 0.0f, 0.0f } });
    std::vector<uint32_t> scratch;
    const auto choice = choose(scores, scratch);
    const auto casts = [](const size_t light) { return light % 2 == 0; };
    vke::ShadowMapScratch shadowScratch;
    const auto assignment = assign(defaultMaps, scores.size(), choice.lights, casts,
                                                  [&](const size_t light) { return scores[light]; }, shadowScratch);

    check(assignment.count() == 16 && isConsistent(assignment), "more casters than maps fill the maps");

    float weakestMapped = infinity;
    float strongestLeft = 0.0f;

    for (size_t slot = 0; slot < maxLights; ++slot)
    {
      const float value = scores[choice.lights[slot]];

      if (assignment.mapOf[slot] >= 0)
      {
        check(casts(choice.lights[slot]), "a light with a map casts shadows");
        weakestMapped = std::min(weakestMapped, value);
      }
      else if (casts(choice.lights[slot]))
      {
        strongestLeft = std::max(strongestLeft, value);
      }
    }

    check(weakestMapped >= strongestLeft, "the maps go to the best scored casters");
  }

  void testZeroScoresWithMapsToSpare()
  {
    const std::vector<float> scores { 1.0f, 0.0f, 3.0f, 0.0f, 2.0f };
    vke::ShadowMapScratch scratch;
    const auto assignment = assign(defaultMaps, scores.size(), firstLights(5),
                                                  [](size_t) { return true; },
                                                  [&scores](const size_t light) { return scores[light]; }, scratch);

    check(assignment.count() == 3 && isConsistent(assignment) && assignment.mapOf[1] == -1 && assignment.mapOf[3] == -1,
          "a caster that scores nothing gets no map, though one is free");
    check(assignment.lightOf[0] == 0 && assignment.lightOf[1] == 2 && assignment.lightOf[2] == 4 &&
            assignment.strengthOf[0] == 1.0f && assignment.strengthOf[2] == 1.0f && assignment.strengthOf[4] == 1.0f,
          "and the others are numbered without gaps, at full strength");
  }

  void testZeroScoresPastTheLimit()
  {
    std::vector<float> scores { 5.0f, 4.0f, 0.0f };
    const auto casts = [](size_t) { return true; };
    const auto score = [&scores](const size_t light) { return scores[light]; };
    vke::ShadowMapScratch scratch;

    const auto ranked = assign(2, scores.size(), firstLights(3), casts, score, scratch);
    check(ranked.count() == 2 && ranked.strengthOf[0] == 1.0f && ranked.strengthOf[1] == 0.8f,
          "a caster that scores nothing still counts in the ranking the others fade by");

    scores = { 0.0f, 5.0f, 0.0f };
    const auto one = assign(2, scores.size(), firstLights(3), casts, score, scratch);
    check(one.count() == 1 && isConsistent(one) && one.lightOf[0] == 1 && one.mapOf[0] == -1,
          "but wins no map");

    scores = { 0.0f, 0.0f, 0.0f };
    check(assign(2, scores.size(), firstLights(3), casts, score, scratch).count() == 0,
          "and casters that all score nothing leave every map unused");
  }

  void testFewerMaps()
  {
    const std::vector<float> scores { 1.0f, 5.0f, 3.0f, 4.0f, 2.0f };
    const auto casts = [](size_t) { return true; };
    const auto score = [&scores](const size_t light) { return scores[light]; };
    vke::ShadowMapScratch scratch;

    const auto two = assign(2, scores.size(), firstLights(5), casts, score, scratch);
    check(two.count() == 2 && isConsistent(two) && two.lightOf[0] == 1 && two.lightOf[1] == 3,
          "with two maps the two best casters get them");
    check(two.strengthOf[1] == 1.0f && two.strengthOf[3] == 0.5f, "and the second fades toward the third");

    const auto one = assign(1, scores.size(), firstLights(5), casts, score, scratch);
    check(one.count() == 1 && one.lightOf[0] == 1 && one.strengthOf[1] == 1.0f,
          "a single map goes to the best, in full");

    const auto none = assign(0, scores.size(), firstLights(5), casts, score, scratch);
    check(none.count() == 0 && isConsistent(none), "a limit of no maps gives none");
  }

  void testMapForEveryLight()
  {
    // Six suns for four slots, all of which can have a map
    const std::vector<float> scores { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    std::vector<uint32_t> order;
    vke::ShadowMapScratch scratch;
    const auto choice = choose(scores, order, vke::s_maxDirectionalLights);
    const auto assignment = assign(4, scores.size(), choice.lights, [](size_t) { return true; },
                                                  [&scores](const size_t light) { return scores[light]; }, scratch);

    check(choice.strengths[0] < 1.0f, "the last light in use is fading");
    check(assignment.count() == 4 && isConsistent(assignment) && assignment.strengthOf[0] == 1.0f,
          "but its shadow is not, when every light in use can have a map");
  }

  void testMoreThanTheDefaultMaps()
  {
    const std::vector<float> scores = scoreAll(grid(300), { { 0.0f, 0.0f } });
    std::vector<uint32_t> order;
    const auto choice = choose(scores, order);
    const auto casts = [](size_t) { return true; };
    const auto score = [&scores](const size_t light) { return scores[light]; };
    vke::ShadowMapScratch scratch;

    for (const size_t maps : { maxLights, size_t{ 200 } })
    {
      const auto all = assign(maps, scores.size(), choice.lights, casts, score, scratch);
      check(all.count() == maxLights && isConsistent(all) && all.strengthOf[maxLights - 1] == 1.0f,
            "with a map for every light in use each has one, in full");
    }

    const auto most = assign(40, scores.size(), choice.lights, casts, score, scratch);
    check(most.count() == 40 && isConsistent(most), "a limit between the default and the lights in use is kept to");
  }

  // Nothing but the constants limits a choice to 64
  void testSeveralHundredSlots()
  {
    constexpr size_t slots = 500;
    constexpr size_t maps = 300;
    const std::vector<float> scores = scoreAll(grid(800), { { 0.0f, 100.0f } });
    std::vector<uint32_t> order;
    const vke::LightChoice choice = choose(scores, order, slots);
    vke::ShadowMapScratch scratch;
    const auto assignment = assign(maps, scores.size(), choice.lights, [](size_t) { return true; },
                                   [&scores](const size_t light) { return scores[light]; }, scratch);

    check(choice.lights.size() == slots && std::is_sorted(choice.lights.begin(), choice.lights.end()),
          "five hundred slots take five hundred lights");
    check(assignment.count() == maps && assignment.mapOf.size() == slots && isConsistent(assignment),
          "and three hundred maps go to three hundred of them");

    const auto all = assign(1000, scores.size(), choice.lights, [](size_t) { return true; },
                            [&scores](const size_t light) { return scores[light]; }, scratch);
    check(all.count() == slots && isConsistent(all), "or one to each, with more maps than that");
  }

  void testLimits()
  {
    constexpr vke::ShadowMapLimits maximum = vke::s_shadowMapCeiling;
    check(vke::isValidShadowMapLimits({}, maximum) && vke::isValidShadowMapLimits({ 0, 0, 0 }, maximum) &&
            vke::isValidShadowMapLimits(maximum, maximum), "the defaults, no maps and the maximum are valid");
    check(!vke::isValidShadowMapLimits({ 257, 0, 0 }, maximum) &&
            !vke::isValidShadowMapLimits({ 0, 257, 0 }, maximum) &&
            !vke::isValidShadowMapLimits({ 0, 0, 65 }, maximum), "more maps than the maximum are refused");
    check(!vke::isValidShadowMapLimits({ 17, 0, 0 }, {}), "whatever the maximum is");
  }

  vke::SamplerLimits limitsOf(const uint32_t value)
  {
    return { .perStageSamplers = value, .perStageSampledImages = value, .perSetSamplers = value,
             .perSetSampledImages = value, .perStageResources = value };
  }

  bool isSame(const vke::ShadowMapLimits& a,
              const vke::ShadowMapLimits& b)
  {
    return a.pointLights == b.pointLights && a.spotLights == b.spotLights && a.directionalLights == b.directionalLights;
  }

  uint32_t total(const vke::ShadowMapLimits& limits)
  {
    return limits.pointLights + limits.spotLights + limits.directionalLights;
  }

  void testDeviceMaximum()
  {
    check(isSame(vke::maxShadowMapLimits(limitsOf(largest)), vke::s_shadowMapCeiling) &&
            isSame(vke::maxShadowMapLimits(limitsOf(1048576)), vke::s_shadowMapCeiling),
          "large limits give the ceilings");
    check(isSame(vke::maxShadowMapLimits(limitsOf(0)), {}) && isSame(vke::maxShadowMapLimits(limitsOf(16)), {}) &&
            isSame(vke::maxShadowMapLimits(limitsOf(vke::s_shadowMapSamplerReserve + 72)), {}),
          "small limits give the defaults");

    bool fits = true;
    bool grows = true;
    vke::ShadowMapLimits previous = vke::maxShadowMapLimits(limitsOf(0));

    for (uint32_t value = 1; value < 3000; ++value)
    {
      const vke::ShadowMapLimits maps = vke::maxShadowMapLimits(limitsOf(value));
      fits = fits && (isSame(maps, {}) || vke::s_shadowMapSamplerReserve + 2 * total(maps) <= value);
      grows = grows && vke::isValidShadowMapLimits(previous, maps) &&
              vke::isValidShadowMapLimits(maps, vke::s_shadowMapCeiling);
      previous = maps;
    }

    check(fits, "past the defaults the maps and as much again fit what the other bindings leave");
    check(grows, "a larger limit never gives fewer, nor more than the ceilings");

    const vke::ShadowMapLimits shared = vke::maxShadowMapLimits(limitsOf(1024));
    check(isSame(shared, { 113, 113, 28 }), "what is left is shared by how far each ceiling is from its default");

    auto limits = limitsOf(largest);
    limits.perStageResources = 1024;
    check(isSame(vke::maxShadowMapLimits(limits), shared), "the smallest limit decides");
  }

  void testMapUsage()
  {
    vke::ShadowMapUsage usage;
    check(usage.use(0, 0) == 0 && usage.use(5, 5) == 5 && usage.use(2, 2) == 5, "an unused map is held for a while");

    for (uint32_t frame = 0; frame < vke::s_shadowMapIdleFrames - 1; ++frame)
    {
      static_cast<void>(usage.use(2, 2));
    }

    check(usage.use(2, 2) == 4 && usage.use(2, 2) == 3 && usage.use(2, 2) == 2 && usage.use(2, 2) == 2,
          "and freed once it was idle long enough, one a frame");
  }

  void testManyMapsUsed()
  {
    vke::ShadowMapUsage usage;
    check(usage.use(64, 64) == 64 && usage.use(200, 200) == 200, "any number of maps is held");

    for (uint32_t frame = 0; frame < vke::s_shadowMapIdleFrames; ++frame)
    {
      static_cast<void>(usage.use(64, 64));
    }

    check(usage.use(64, 64) == 199, "and those past the ones used are freed");
  }

  void testNoMemoryForAMap()
  {
    vke::ShadowMapUsage usage;
    static_cast<void>(usage.use(5, 5));
    check(usage.use(9, 20) == 9, "maps are asked for as before");

    // The eighth could not be made
    static_cast<void>(usage.fail(7));
    check(usage.getMost() == 7 && usage.use(9, 20) == 7 && usage.use(7, 20) == 7,
          "after a failure no more maps are asked for, in use or ahead of need");

    for (uint32_t frame = 0; frame <= vke::s_shadowMapIdleFrames; ++frame)
    {
      static_cast<void>(usage.use(2, 2));
    }

    check(usage.use(20, 20) == 7, "also after some were freed for being idle");
    check(usage.limit(16, 0) == 7 && usage.getMost() > 16 && usage.use(9, 9) == 9, "until the limit is set again");
  }

  void testFailureWhileMapsAreFreed()
  {
    vke::ShadowMapUsage usage;
    static_cast<void>(usage.limit(16, 2));
    usage.startFrame();
    static_cast<void>(usage.use(9, 9));
    check(!usage.fail(3) && usage.getMost() == 3, "right after the limits are set a failure holds for its frame");

    usage.startFrame();
    check(usage.getMost() > 16 && usage.use(9, 9) == 9, "and is tried again in the next");
    check(usage.fail(5), "until the freed maps' memory must be back");

    usage.startFrame();
    check(usage.getMost() == 5 && usage.use(9, 9) == 5, "from when on a failure stands");
  }

  void testMapsUsedNowAndThen()
  {
    vke::ShadowMapUsage usage;
    bool held = true;
    static_cast<void>(usage.use(6, 6));

    for (uint32_t frame = 0; frame < 3 * vke::s_shadowMapIdleFrames; ++frame)
    {
      held = held && usage.use(frame % 50 == 0 ? 6 : 0, 0) == 6;
    }

    check(held, "maps used now and then are kept");
    check(usage.limit(3, 0) == 3 && usage.use(1, 1) == 3, "a lowered limit frees the maps past it at once");
    check(usage.limit(16, 0) == 3, "a raised limit makes none");
  }

  void testMapsKeptOutOfView()
  {
    vke::ShadowMapUsage usage;
    check(usage.use(0, 8) == 1 && usage.use(3, 8) == 3 && usage.use(3, 8) == 4,
          "maps are made at once for the lights in view, and one a frame for the others");

    bool held = usage.use(8, 8) == 8;

    for (uint32_t frame = 0; frame < 3 * vke::s_shadowMapIdleFrames; ++frame)
    {
      held = held && usage.use(0, 8) == 8;
    }

    check(held, "maps are kept while their lights are only out of view");

    for (uint32_t frame = 0; frame < 2 * vke::s_shadowMapIdleFrames; ++frame)
    {
      static_cast<void>(usage.use(0, 5));
    }

    check(usage.use(0, 5) == 5, "and freed down to what the lights left could use");
  }

  void testAThousandLights()
  {
    const std::vector<float> scores = scoreAll(grid(1000), { { 0.0f, 100.0f } });
    std::vector<uint32_t> scratch;
    const auto choice = choose(scores, scratch);
    const std::vector<float> strengths = effectiveStrengths(scores, scratch);

    std::vector<float> sorted = scores;
    std::ranges::sort(sorted, std::greater{});

    bool best = choice.lights.size() == maxLights &&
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
  testShadowContinuity();
  testCasterNotInUse();
  testShadowMapsWithinTheLimit();
  testShadowMapsOfChosenLights();
  testZeroScoresWithMapsToSpare();
  testZeroScoresPastTheLimit();
  testFewerMaps();
  testMapForEveryLight();
  testMoreThanTheDefaultMaps();
  testSeveralHundredSlots();
  testLimits();
  testDeviceMaximum();
  testMapUsage();
  testManyMapsUsed();
  testNoMemoryForAMap();
  testFailureWhileMapsAreFreed();
  testMapsUsedNowAndThen();
  testMapsKeptOutOfView();
  testAThousandLights();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
