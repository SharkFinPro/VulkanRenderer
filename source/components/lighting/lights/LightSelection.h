#ifndef VKE_LIGHTSELECTION_H
#define VKE_LIGHTSELECTION_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>
#include <vector>

namespace vke {

  // At most this many point or spot lights are lit in a frame; of more, the brightest at the camera are used
  inline constexpr size_t s_maxLightsPerType = 64;

  inline constexpr size_t s_maxDirectionalLights = 4;

  [[nodiscard]] inline float lightBrightness(const float red,
                                             const float green,
                                             const float blue,
                                             const float ambient,
                                             const float diffuse,
                                             const float specular)
  {
    const float channel = std::max({ std::abs(red), std::abs(green), std::abs(blue) });

    return channel * (std::abs(ambient) + std::abs(diffuse) + std::abs(specular));
  }

  // How bright a light counts as for a camera this far from it: inverse square, whatever its range. A light without a range
  // falls off here too, since its true brightness never does and nearness would not count, and a light whose range holds
  // the camera must not count the same at every distance, or many of them would tie. Always finite and not negative, so
  // that differences of scores are finite; a NaN gives 0.
  [[nodiscard]] inline float lightScore(const float brightness,
                                        const float distance)
  {
    const float score = brightness / (1.0f + distance * distance);

    return score > 0.0f ? std::min(score, std::numeric_limits<float>::max()) : 0.0f;
  }

  // A light's score for several cameras, the best of them, so that each keeps the lights near it. distanceTo(view) is the
  // distance of the light from a camera.
  template <typename Views, typename DistanceTo>
  [[nodiscard]] float bestLightScore(const float brightness,
                                     const Views& views,
                                     DistanceTo&& distanceTo)
  {
    float best = 0.0f;

    for (const auto& view : views)
    {
      best = std::max(best, lightScore(brightness, distanceTo(view)));
    }

    return best;
  }

  // The lights that get a type's slots, in submission order. Reused between frames, so that a warm frame allocates
  // nothing.
  struct LightChoice {
    std::vector<uint32_t> lights;
    // One per light, in [0, 1]: below 1 for a light close to losing its slot
    std::vector<float> strengths;
  };

  // Fills the first entries of lights and strengths with the lights that get the slots, and returns how many. Both hold
  // at least as many entries as there are slots or lights, whichever is fewer. With no more lights than slots, all of
  // them at full strength, and neither the scores nor the scratch is touched. Otherwise the best scored (of equals, the
  // one submitted first), with strengths that reach 0 at the score of the best light left out and 1 at the score of
  // rank slots * 3 / 4, so a light is at 0 when it swaps with another and nothing pops. The scores must not be NaN
  // (lightScore gives none). A single slot has no better rank to fade toward, so its light is always full.
  [[nodiscard]] inline uint32_t chooseLightSlots(const std::span<const float> scores,
                                                 std::vector<uint32_t>& scratch,
                                                 const size_t slots,
                                                 const std::span<uint32_t> lights,
                                                 const std::span<float> strengths)
  {
    if (slots == 0)
    {
      return 0;
    }

    if (scores.size() <= slots)
    {
      const auto count = static_cast<uint32_t>(scores.size());
      std::iota(lights.begin(), lights.begin() + count, 0u);
      std::fill_n(strengths.begin(), count, 1.0f);

      return count;
    }

    scratch.resize(scores.size());
    std::iota(scratch.begin(), scratch.end(), 0u);

    const auto better = [scores](const uint32_t a, const uint32_t b) {
      return scores[a] != scores[b] ? scores[a] > scores[b] : a < b;
    };

    // The best ones, then the best light left out
    std::nth_element(scratch.begin(), scratch.begin() + slots, scratch.end(), better);
    const float cut = scores[scratch[slots]];

    const size_t fullRank = std::max<size_t>(slots * 3 / 4, 1);
    std::nth_element(scratch.begin(), scratch.begin() + (fullRank - 1), scratch.begin() + slots, better);
    const float full = scores[scratch[fullRank - 1]];

    std::sort(scratch.begin(), scratch.begin() + slots);

    for (size_t slot = 0; slot < slots; ++slot)
    {
      const float score = scores[scratch[slot]];
      lights[slot] = scratch[slot];
      // score < full means full > cut
      strengths[slot] = score >= full ? 1.0f : (score - cut) / (full - cut);
    }

    return static_cast<uint32_t>(slots);
  }

  // chooseLightSlots into choice, which gets one entry per light chosen
  inline void chooseLights(const std::span<const float> scores,
                           std::vector<uint32_t>& scratch,
                           const size_t slots,
                           LightChoice& choice)
  {
    const size_t count = std::min(slots, scores.size());
    choice.lights.resize(count);
    choice.strengths.resize(count);

    static_cast<void>(chooseLightSlots(scores, scratch, slots, choice.lights, choice.strengths));
  }

  // Which of a type's chosen lights get a shadow map, and which light each map belongs to. Only chosen lights have one,
  // so there are no more maps in use. Reused between frames, so that a warm frame allocates nothing.
  struct ShadowMapAssignment {
    // The map of each chosen light, in slot order, or -1 when it has none
    std::vector<int32_t> mapOf;
    // The shadow strength of each light with a map
    std::vector<float> strengthOf;
    // The slot of each map's light
    std::vector<uint32_t> lightOf;

    // No maps yet among this many chosen lights
    void reset(const size_t slots)
    {
      mapOf.assign(slots, -1);
      strengthOf.assign(slots, 0.0f);
      lightOf.clear();
      lightOf.reserve(slots);
    }

    // The next map goes to the light in slot
    void give(const uint32_t slot,
              const float strength)
    {
      mapOf[slot] = static_cast<int32_t>(lightOf.size());
      strengthOf[slot] = strength;
      lightOf.push_back(slot);
    }

    [[nodiscard]] uint32_t count() const
    {
      return static_cast<uint32_t>(lightOf.size());
    }
  };

  // Reused between frames, so that a warm frame allocates nothing
  struct ShadowMapScratch {
    std::vector<uint32_t> casters;
    std::vector<float> scores;
    std::vector<uint32_t> order;
    // The casters given the maps, and their strengths
    std::vector<uint32_t> winners;
    std::vector<float> strengths;
  };

  // Fills casters with the lights that compete for the shadow maps, ascending
  template <typename CastsShadows>
  void collectShadowCasters(const size_t maxMaps,
                            const size_t submittedLights,
                            const std::span<const uint32_t> chosen,
                            CastsShadows&& castsShadows,
                            std::vector<uint32_t>& casters)
  {
    casters.clear();

    const auto addCaster = [&](const uint32_t light) {
      if (castsShadows(light))
      {
        casters.push_back(light);
      }
    };

    if (chosen.size() <= maxMaps)
    {
      // Every light in the buffer can have a map, so none needs to be ranked or faded
      std::ranges::for_each(chosen, addCaster);
      return;
    }

    for (uint32_t light = 0; light < submittedLights; ++light)
    {
      addCaster(light);
    }
  }

  // Gives the maps, maxMaps at most, to the best of all the submitted casters, chosen and faded by chooseLights, in
  // submission order; one that is not in the light buffer leaves its map unused. Ranking only the casters in the buffer
  // would make the shadows pop when a caster enters it. A caster that scores 0 gets no map, even when one is free, but
  // is ranked all the same: leaving it out beforehand would change the number of casters, and with it the fade, as
  // scores come and go. chosen holds the submitted light in each slot of the buffer, ascending. castsShadows(i) and
  // score(i) are about submitted light i; scores must not be NaN.
  template <typename CastsShadows, typename Score>
  void assignShadowMaps(const size_t maxMaps,
                        const size_t submittedLights,
                        const std::span<const uint32_t> chosen,
                        CastsShadows&& castsShadows,
                        Score&& score,
                        ShadowMapScratch& scratch,
                        ShadowMapAssignment& assignment)
  {
    assignment.reset(chosen.size());

    if (maxMaps == 0)
    {
      return;
    }

    collectShadowCasters(maxMaps, submittedLights, chosen, castsShadows, scratch.casters);

    scratch.scores.resize(scratch.casters.size());

    for (size_t i = 0; i < scratch.casters.size(); ++i)
    {
      scratch.scores[i] = score(scratch.casters[i]);
    }

    const size_t slots = std::min(maxMaps, scratch.casters.size());
    scratch.winners.resize(slots);
    scratch.strengths.resize(slots);

    const uint32_t count = chooseLightSlots(scratch.scores, scratch.order, maxMaps, scratch.winners, scratch.strengths);

    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t caster = scratch.winners[i];
      const uint32_t light = scratch.casters[caster];
      const auto found = std::lower_bound(chosen.begin(), chosen.end(), light);

      if (found == chosen.end() || *found != light || scratch.scores[caster] <= 0.0f)
      {
        continue;
      }

      assignment.give(static_cast<uint32_t>(found - chosen.begin()), scratch.strengths[i]);
    }
  }

} // namespace vke

#endif //VKE_LIGHTSELECTION_H
