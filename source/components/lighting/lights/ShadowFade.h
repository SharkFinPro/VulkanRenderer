#ifndef VKE_SHADOWFADE_H
#define VKE_SHADOWFADE_H

#include "LightSelection.h"
#include <algorithm>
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
  // shadows or is not submitted gives its map up at once. One that was so in the frame before, and every
  // light after reset(), starts at what is asked for.
  class ShadowFade {
  public:
    // Forgets the shown shadows: the next frame shows what it asks for
    void reset()
    {
      m_previous.clear();
    }

    // target and rated are what assignShadowMaps made of the frame's lights with the same maxMaps. idOf(i) is the id of
    // submitted light i. seconds is the time since the frame before. With no maps, as in a frame that draws none, this
    // resets. shown, which is not target, gets what the frame shows.
    template <typename IdOf>
    void apply(const size_t maxMaps,
               const ShadowMapAssignment& target,
               const ShadowMapScratch& rated,
               IdOf&& idOf,
               const float seconds,
               ShadowMapAssignment& shown)
    {
      if (maxMaps == 0)
      {
        reset();
        shown.reset(target.mapOf.size());
        return;
      }

      gather(target, rated, idOf);

      const float step = seconds / s_shadowFadeSeconds;
      grantMaps(maxMaps - keepHolders(maxMaps, step), step);

      show(target.mapOf.size(), shown);
    }

  private:
    struct Entry {
      uint64_t id = 0;
      uint32_t light = 0;
      float shown = 0.0f;
      bool holds = false;
      // Taken over by a light of the next frame
      bool claimed = false;
    };

    // A light that the views can see the shadows of
    struct Current {
      Entry entry;
      float impact = 0.0f;
      float target = 0.0f;
      const Entry* previous = nullptr;
    };

    // Sorted by id, then light
    std::vector<Entry> m_previous;
    // Reused between frames, so that a warm frame allocates nothing
    std::vector<Current> m_current;
    std::vector<uint32_t> m_waiting;

    // The light's entry of the frame before, if it had one. A light submitted twice has two, one for each.
    [[nodiscard]] const Entry* claim(const uint64_t id)
    {
      // The claimed entries of an id come before its others
      const auto found = std::ranges::partition_point(m_previous, [id](const Entry& entry) {
        return entry.id < id || (entry.id == id && entry.claimed);
      });

      if (found == m_previous.end() || found->id != id)
      {
        return nullptr;
      }

      found->claimed = true;

      return &*found;
    }

    template <typename IdOf>
    void gather(const ShadowMapAssignment& target,
                const ShadowMapScratch& rated,
                IdOf&& idOf)
    {
      m_current.clear();

      for (size_t caster = 0; caster < rated.casters.size(); ++caster)
      {
        const uint32_t light = rated.casters[caster];

        if (const float impact = rated.scores[caster]; impact > 0.0f)
        {
          const uint64_t id = idOf(light);
          m_current.push_back({ .entry = { .id = id, .light = light },
                                .impact = impact,
                                .target = target.mapOf[light] >= 0 ? target.strengthOf[light] : 0.0f,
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

    // Keeps the frame's lights for the next one and numbers the held maps in submission order
    void show(const size_t lights,
              ShadowMapAssignment& shown)
    {
      shown.reset(lights);
      m_previous.clear();

      for (const Current& light : m_current)
      {
        m_previous.push_back(light.entry);

        if (light.entry.holds)
        {
          shown.give(light.entry.light, light.entry.shown);
        }
      }

      std::ranges::sort(m_previous, [](const Entry& a, const Entry& b) {
        return a.id != b.id ? a.id < b.id : a.light < b.light;
      });
    }
  };

} // namespace vke

#endif //VKE_SHADOWFADE_H
