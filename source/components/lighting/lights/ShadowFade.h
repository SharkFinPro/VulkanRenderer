#ifndef VKE_SHADOWFADE_H
#define VKE_SHADOWFADE_H

#include "LightSelection.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vke {

  // A shadow takes this long to fade fully in or out
  inline constexpr float s_shadowFadeSeconds = 0.25f;

  // Turns the assignment a frame asks for (assignShadowMaps) into the one it shows, over time: each shadow strength
  // moves toward what is asked for at most seconds / s_shadowFadeSeconds a frame, and a light holds its map until its
  // strength is 0, so a map changes hands unseen. Lights are told apart by ids that are never reused.
  //
  // There is no fade where it would not be seen or would be wrong. A light that no view can see (impact 0), casts no
  // shadows or is not in the light buffer gives its map up at once. One that was so in the frame before, and every
  // light after reset(), starts at what is asked for.
  class ShadowFade {
  public:
    // Forgets the shown shadows: the next frame shows what it asks for
    void reset()
    {
      m_previous.clear();
    }

    // chosen holds the submitted light in each slot of the light buffer, ascending, and target and rated are what
    // assignShadowMaps made of them with the same maxMaps. idOf(i) is the id of submitted light i. seconds is the time
    // since the frame before. With no maps, as in a frame that draws none, this resets.
    template <typename IdOf>
    [[nodiscard]] ShadowMapAssignment apply(const size_t maxMaps,
                                            const std::span<const uint32_t> chosen,
                                            const ShadowMapAssignment& target,
                                            const ShadowMapScratch& rated,
                                            IdOf&& idOf,
                                            const float seconds)
    {
      if (maxMaps == 0)
      {
        reset();
        return {};
      }

      gather(chosen, target, rated, idOf);

      const float step = seconds / s_shadowFadeSeconds;
      grantMaps(maxMaps - keepHolders(maxMaps, step), step);

      return show(chosen.size());
    }

  private:
    struct Entry {
      uint64_t id = 0;
      uint32_t slot = 0;
      float shown = 0.0f;
      bool holds = false;
      // Taken over by a light of the next frame
      bool claimed = false;
    };

    // A light in the buffer that the views can see the shadows of
    struct Current {
      Entry entry;
      float impact = 0.0f;
      float target = 0.0f;
      const Entry* previous = nullptr;
    };

    // Sorted by id, then slot
    std::vector<Entry> m_previous;
    // Reused between frames, so that a warm frame allocates nothing
    std::vector<Current> m_current;
    std::vector<uint32_t> m_waiting;

    // The light's entry of the frame before, if it had one. A light submitted twice has two, one for each.
    [[nodiscard]] const Entry* claim(const uint64_t id)
    {
      auto found = std::ranges::lower_bound(m_previous, id, {}, &Entry::id);

      while (found != m_previous.end() && found->id == id && found->claimed)
      {
        ++found;
      }

      if (found == m_previous.end() || found->id != id)
      {
        return nullptr;
      }

      found->claimed = true;

      return &*found;
    }

    template <typename IdOf>
    void gather(const std::span<const uint32_t> chosen,
                const ShadowMapAssignment& target,
                const ShadowMapScratch& rated,
                IdOf&& idOf)
    {
      m_current.clear();

      for (uint32_t slot = 0; slot < chosen.size(); ++slot)
      {
        const auto caster = std::ranges::lower_bound(rated.casters, chosen[slot]);

        if (caster == rated.casters.end() || *caster != chosen[slot])
        {
          continue;
        }

        const float impact = rated.scores[static_cast<size_t>(caster - rated.casters.begin())];

        if (impact > 0.0f)
        {
          const uint64_t id = idOf(chosen[slot]);
          m_current.push_back({ .entry = { .id = id, .slot = slot },
                                .impact = impact,
                                .target = target.mapOf[slot] >= 0 ? target.strengthOf[slot] : 0.0f,
                                .previous = claim(id) });
        }
      }
    }

    [[nodiscard]] static float moveToward(const float from,
                                          const float to,
                                          const float step)
    {
      return from + std::clamp(to - from, -step, step);
    }

    // Moves the strength of every light that holds a map; returns how many keep theirs
    [[nodiscard]] size_t keepHolders(const size_t maxMaps,
                                     const float step)
    {
      size_t held = 0;

      for (Current& light : m_current)
      {
        if (!light.previous || !light.previous->holds || held == maxMaps)
        {
          continue;
        }

        light.entry.shown = moveToward(light.previous->shown, light.target, step);
        light.entry.holds = light.entry.shown > 0.0f || light.target > 0.0f;
        held += light.entry.holds ? 1 : 0;
      }

      return held;
    }

    // Gives the free maps to the lights that ask for one, those of most impact first
    void grantMaps(size_t free,
                   const float step)
    {
      m_waiting.clear();

      for (uint32_t i = 0; i < m_current.size(); ++i)
      {
        if (!m_current[i].entry.holds && m_current[i].target > 0.0f)
        {
          m_waiting.push_back(i);
        }
      }

      std::ranges::sort(m_waiting, [this](const uint32_t a, const uint32_t b) {
        return m_current[a].impact != m_current[b].impact ? m_current[a].impact > m_current[b].impact : a < b;
      });

      for (size_t i = 0; i < m_waiting.size() && free > 0; ++i, --free)
      {
        Current& light = m_current[m_waiting[i]];
        light.entry.holds = true;
        light.entry.shown = light.previous ? moveToward(0.0f, light.target, step) : light.target;
      }
    }

    // Keeps the frame's lights for the next one and numbers the held maps in slot order
    [[nodiscard]] ShadowMapAssignment show(const size_t slots)
    {
      ShadowMapAssignment shown;
      m_previous.clear();

      for (const Current& light : m_current)
      {
        m_previous.push_back(light.entry);

        if (light.entry.holds && light.entry.slot < slots)
        {
          shown.mapOf[light.entry.slot] = static_cast<int32_t>(shown.count);
          shown.strengthOf[light.entry.slot] = light.entry.shown;
          shown.lightOf[shown.count++] = light.entry.slot;
        }
      }

      std::ranges::sort(m_previous, [](const Entry& a, const Entry& b) {
        return a.id != b.id ? a.id < b.id : a.slot < b.slot;
      });

      return shown;
    }
  };

} // namespace vke

#endif //VKE_SHADOWFADE_H
