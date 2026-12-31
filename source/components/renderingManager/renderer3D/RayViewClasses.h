#ifndef VKE_RAYVIEWCLASSES_H
#define VKE_RAYVIEWCLASSES_H

#include "components/renderingManager/ViewMask.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

// How the ray traced scene tells views and lights apart, with no Vulkan so a headless check can run it
// (tests/viewMasks). The TLAS is shared by every view, and a TLAS instance mask has 8 bits. View classes take bits from
// 0 up: a view's rays carry its class's bit as their cull mask. Light classes take bits from 7 down: a light's shadow
// rays carry its class's bit, which the instances that shadow it have. Class 0, bit 7, is shadowed by every caster, so
// with default light masks it is the only one.

namespace vke {

  inline constexpr uint32_t s_instanceMaskBits = 8;
  // The bit of the first light class, which every traced shadow caster has
  inline constexpr uint32_t s_shadowCasterInstanceMask = 0x80u;
  // The most view classes, which leaves the first light class its bit
  inline constexpr uint32_t s_viewClassCount = 7;
  inline constexpr uint32_t s_allViewClassesMask = 0x7Fu;

  // The instance mask bits in use in a frame
  struct RayInstanceBits {
    uint32_t views = s_allViewClassesMask;
    uint32_t lights = s_shadowCasterInstanceMask;

    bool operator==(const RayInstanceBits&) const = default;
  };

  // Groups the rendered views that no traced submission tells apart, so each group gets one visibility bit, and the
  // light masks that no submission tells apart, so each group gets one shadow bit
  class RayViewClasses {
  public:
    // views: the rendered views' own masks, in draw order. submissionMasks: the masks of what the TLAS holds (repeats
    // allowed). lightMasks: those of the lights whose shadows are traced (repeats allowed). Views v and w share a class
    // when every submission mask includes both or neither. Classes past the 7th share the last bit, so those views see
    // each other's submissions; returns false in that case. Light masks share a class when the same submissions shadow
    // both (shadowsLight). The view classes take their bits first; the light masks there is then no bit for share class
    // 0, which every caster has, so casters that should not shadow them do (areLightClassesExact).
    bool assign(const std::span<const ViewMask> views,
                const std::span<const ViewMask> submissionMasks,
                const std::span<const ViewMask> lightMasks = {})
    {
      // An assignment that threw may have changed the answers without counting it
      const bool unfinished = std::exchange(m_unfinished, true);

      // What getVisibility and getCasterBits answer from
      m_previousViewMasks.swap(m_viewMasks);
      m_previousClassOfView.swap(m_classOfView);
      m_previousLightClasses.swap(m_lightClasses);

      const bool viewsExact = assignViews(views, submissionMasks);

      assignLights(submissionMasks, lightMasks);

      if (unfinished || m_viewMasks != m_previousViewMasks || m_classOfView != m_previousClassOfView ||
          m_lightClasses != m_previousLightClasses)
      {
        ++m_answerRevision;
      }

      m_unfinished = false;

      return viewsExact;
    }

    // Goes up when getVisibility or getCasterBits may answer differently
    [[nodiscard]] uint64_t getAnswerRevision() const { return m_answerRevision; }

    [[nodiscard]] bool areLightClassesExact() const
    {
      return m_lightClassesExact;
    }

    // The view's class bit, for the cull mask of its rays
    [[nodiscard]] uint32_t getCullMask(const size_t viewIndex) const
    {
      return 1u << m_classOfView[viewIndex];
    }

    // The class bits of the views the submission includes: the visibility part of its TLAS instance mask
    [[nodiscard]] uint32_t getVisibility(const ViewMask submission) const
    {
      uint32_t visibility = 0;

      for (size_t v = 0; v < m_viewMasks.size(); ++v)
      {
        if (submission.includes(m_viewMasks[v]))
        {
          visibility |= 1u << m_classOfView[v];
        }
      }

      return visibility;
    }

    // The bits of the light classes a caster drawn with this mask shadows: the shadow part of its TLAS instance mask
    [[nodiscard]] uint32_t getCasterBits(const ViewMask caster) const
    {
      uint32_t bits = s_shadowCasterInstanceMask;

      for (size_t c = 1; c < m_lightClasses.size(); ++c)
      {
        if (shadowsLight(caster, m_lightClasses[c]))
        {
          bits |= s_shadowCasterInstanceMask >> c;
        }
      }

      return bits;
    }

    // The cull mask of the shadow rays toward a light of this mask, one of those assign was given
    [[nodiscard]] uint32_t getShadowCullMask(const ViewMask light) const
    {
      const auto found = std::ranges::find(m_lightMasks, light);

      return found == m_lightMasks.end()
        ? s_shadowCasterInstanceMask
        : m_lightCullMasks[static_cast<size_t>(found - m_lightMasks.begin())];
    }

    // Whether some light of those assign was given traces its shadow rays with another mask than bit 7
    [[nodiscard]] bool hasMaskedShadowRays() const
    {
      return std::ranges::any_of(m_lightCullMasks, [](const uint32_t mask) { return mask != s_shadowCasterInstanceMask; });
    }

    [[nodiscard]] RayInstanceBits getInstanceBits() const
    {
      return {
        .views = (1u << std::min<size_t>(m_classRepresentatives.size(), s_viewClassCount)) - 1u,
        .lights = getCasterBits(ViewMask::all())
      };
    }

  private:
    bool assignViews(const std::span<const ViewMask> views,
                     const std::span<const ViewMask> submissionMasks)
    {
      m_viewMasks.assign(views.begin(), views.end());
      m_classOfView.clear();
      m_classRepresentatives.clear();

      bool exact = true;

      for (size_t v = 0; v < views.size(); ++v)
      {
        size_t found = findClass(views, v, submissionMasks);

        if (found == m_classRepresentatives.size())
        {
          m_classRepresentatives.push_back(v);
        }

        if (found >= s_viewClassCount)
        {
          exact = false;
          found = s_viewClassCount - 1;
        }

        m_classOfView.push_back(static_cast<uint32_t>(found));
      }

      return exact;
    }

    void assignLights(const std::span<const ViewMask> submissionMasks,
                      const std::span<const ViewMask> lightMasks)
    {
      m_lightClasses.assign(1, ViewMask::all());
      m_lightMasks.clear();
      m_lightCullMasks.clear();
      m_lightClassesExact = true;

      const size_t available = s_instanceMaskBits - std::min<size_t>(m_classRepresentatives.size(), s_viewClassCount);

      for (const ViewMask light : lightMasks)
      {
        if (std::ranges::find(m_lightMasks, light) == m_lightMasks.end())
        {
          m_lightMasks.push_back(light);
          m_lightCullMasks.push_back(s_shadowCasterInstanceMask >> findLightClass(light, submissionMasks, available));
        }
      }
    }

    // The light class of the mask, added when there is a bit for it
    [[nodiscard]] size_t findLightClass(const ViewMask light,
                                        const std::span<const ViewMask> submissionMasks,
                                        const size_t available)
    {
      for (size_t c = 0; c < m_lightClasses.size(); ++c)
      {
        if (sameShadows(m_lightClasses[c], light, submissionMasks))
        {
          return c;
        }
      }

      if (m_lightClasses.size() >= available)
      {
        m_lightClassesExact = false;

        return 0;
      }

      m_lightClasses.push_back(light);

      return m_lightClasses.size() - 1;
    }

    [[nodiscard]] static bool sameShadows(const ViewMask a,
                                          const ViewMask b,
                                          const std::span<const ViewMask> submissionMasks)
    {
      return a == b || std::ranges::all_of(submissionMasks, [&](const ViewMask submission) {
        return shadowsLight(submission, a) == shadowsLight(submission, b);
      });
    }

    // The class of an earlier view that the view at v is not told apart from, or the number of classes so far
    [[nodiscard]] size_t findClass(const std::span<const ViewMask> views,
                                   const size_t v,
                                   const std::span<const ViewMask> submissionMasks) const
    {
      for (size_t c = 0; c < m_classRepresentatives.size(); ++c)
      {
        if (sameClass(views[m_classRepresentatives[c]], views[v], submissionMasks))
        {
          return c;
        }
      }

      return m_classRepresentatives.size();
    }

    [[nodiscard]] static bool sameClass(const ViewMask a,
                                        const ViewMask b,
                                        const std::span<const ViewMask> submissionMasks)
    {
      return std::ranges::all_of(submissionMasks, [&](const ViewMask submission) {
        return submission.includes(a) == submission.includes(b);
      });
    }

    std::vector<ViewMask> m_viewMasks;
    std::vector<size_t> m_classRepresentatives;
    std::vector<uint32_t> m_classOfView;
    // The mask that stands for each light class, then every distinct light mask and its shadow cull mask
    std::vector<ViewMask> m_lightClasses { ViewMask::all() };
    std::vector<ViewMask> m_lightMasks;
    std::vector<uint32_t> m_lightCullMasks;
    // What the assignment before answered from
    std::vector<ViewMask> m_previousViewMasks;
    std::vector<uint32_t> m_previousClassOfView;
    std::vector<ViewMask> m_previousLightClasses;
    uint64_t m_answerRevision = 0;
    bool m_lightClassesExact = true;
    // From the start of an assignment until it returns
    bool m_unfinished = false;
  };

} // namespace vke

#endif //VKE_RAYVIEWCLASSES_H
