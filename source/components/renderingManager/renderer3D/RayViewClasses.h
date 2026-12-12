#ifndef VKE_RAYVIEWCLASSES_H
#define VKE_RAYVIEWCLASSES_H

#include "components/renderingManager/ViewMask.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// How the ray traced scene tells views apart, with no Vulkan so a headless check can run it (tests/viewMasks). The TLAS is
// shared by every view, and a TLAS instance mask has 8 bits: bit 7 marks a shadow caster and bits 0..6 are the
// visibility bits of up to 7 view classes. A view's rays carry its class's bit as their cull mask; shadow rays carry
// s_shadowCasterInstanceMask, so shadows ignore the views.

namespace vke {

  inline constexpr uint32_t s_shadowCasterInstanceMask = 0x80u;
  inline constexpr uint32_t s_viewClassCount = 7;
  inline constexpr uint32_t s_allViewClassesMask = 0x7Fu;

  // Groups the rendered views that no traced submission tells apart, so each group gets one visibility bit
  class RayViewClasses {
  public:
    // views: the rendered views' own masks, in draw order. submissionMasks: the masks of what the TLAS holds (repeats
    // allowed). Views v and w share a class when every submission mask includes both or neither. Classes past the 7th
    // share the last bit, so those views see each other's submissions; returns false in that case.
    bool assign(const std::span<const ViewMask> views,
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

  private:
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
  };

} // namespace vke

#endif //VKE_RAYVIEWCLASSES_H
