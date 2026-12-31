#ifndef VKE_TRACEDSUMMARY_H
#define VKE_TRACEDSUMMARY_H

#include "RayQueryShading.h"
#include "SubmittedObjects.h"
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "components/renderingManager/ViewMask.h"
#include "utilities/TraceFeatures.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// What the traced objects of a frame are, by the views that see them: each distinct traced view mask with the features
// (TraceFeatures.h) of its objects. The batches' part is kept from frame to frame, so a still one is not read. No Vulkan,
// and no object is read through but by the caller's function, so it can be checked headless.

namespace vke {

  class TracedSummary {
  public:
    // Summarizes the lists, which SubmittedObjects::finish has made; call it again after they change. featuresOf(object)
    // returns the object's feature bits, and featureChanges is TraceFeatures::getChanges.
    template <typename FeaturesOf>
    void update(const SubmittedObjects& submitted,
                const uint64_t featureChanges,
                FeaturesOf&& featuresOf)
    {
      const size_t count = submitted.getTracedObjects().size();
      const uint32_t kept = submitted.getKeptTracedCount();

      // A widened kept entry has another mask than the kept part was summarized with, so everything is summarized anew
      m_usesKept = !submitted.hasWidenedKeptViews();

      if (m_usesKept && (m_keptRebuilds != submitted.getRebuildCount() || m_keptChanges != featureChanges ||
                         m_keptCount != kept))
      {
        summarize(m_kept, submitted, 0, kept, featuresOf);
        m_keptRebuilds = submitted.getRebuildCount();
        m_keptChanges = featureChanges;
        m_keptCount = kept;
      }

      summarize(m_others, submitted, m_usesKept ? kept : 0, count, featuresOf);
    }

    // The scene's fields that ask the traced objects, for the view of viewMask
    void describe(RayQueryScene& scene,
                  const ViewMask viewMask) const
    {
      const uint32_t seen = featuresSeenBy(viewMask);

      scene.refraction = (seen & s_traceRefractive) != 0;
      scene.twoSidedObjects = (seen & s_traceTwoSided) != 0;
      scene.mirroredObjects = (seen & s_traceMirrored) != 0;
      scene.reflectivityOutOfRange = (seen & s_traceReflectivityRange) != 0;
      // Of every object, whatever the view: the shadow rays of each view meet every caster
      scene.alphaCutouts = hasAny(s_traceAlphaCutout);
    }

    // Whether any traced object, whatever views see it, has one of the features
    [[nodiscard]] bool hasAny(const uint32_t features) const
    {
      uint32_t found = 0;
      forEachGroup([&found](const Group& group) { found |= group.features; });

      return (found & features) != 0;
    }

    // Every distinct traced view mask, perhaps more than once, for RayViewClasses::assign, which asks only whether any
    // or all of them do something
    void appendViewMasks(std::vector<ViewMask>& masks) const
    {
      forEachGroup([&masks](const Group& group) { masks.push_back(group.views); });
    }

  private:
    // The traced entries of one view mask: the features of any of them
    struct Group {
      ViewMask views;
      uint32_t features = 0;
    };

    // The features of the objects the view of viewMask sees
    [[nodiscard]] uint32_t featuresSeenBy(const ViewMask viewMask) const
    {
      uint32_t found = 0;

      forEachGroup([&found, viewMask](const Group& group) {
        found |= group.views.includes(viewMask) ? group.features : 0u;
      });

      return found;
    }

    template <typename F>
    void forEachGroup(F&& visit) const
    {
      if (m_usesKept)
      {
        std::ranges::for_each(m_kept, visit);
      }

      std::ranges::for_each(m_others, visit);
    }

    // The groups of the traced entries [begin, end), one for each distinct mask
    template <typename FeaturesOf>
    static void summarize(std::vector<Group>& groups,
                          const SubmittedObjects& submitted,
                          const size_t begin,
                          const size_t end,
                          FeaturesOf& featuresOf)
    {
      groups.clear();

      for (size_t i = begin; i < end; ++i)
      {
        const ViewMask views = submitted.getTracedViewMasks()[i];
        const uint32_t features = entryFeatures(submitted.getTracedPipelineTypes()[i],
                                                featuresOf(*submitted.getTracedObjects()[i]));

        // Mostly the mask of the one before
        if (!groups.empty() && groups.back().views == views)
        {
          groups.back().features |= features;
        }
        else
        {
          groups.push_back({ views, features });
        }
      }

      merge(groups);
    }

    // The object's features, but the cutout as its entry's pipeline has it, which may ignore the object's cutoff
    [[nodiscard]] static uint32_t entryFeatures(const PipelineType pipelineType,
                                                const uint32_t features)
    {
      // Only whether the cutoff is above 0 matters
      const float cutoff = (features & s_traceAlphaCutout) != 0 ? 1.0f : 0.0f;
      const uint32_t others = features & ~s_traceAlphaCutout;

      return appliedAlphaCutoff(pipelineType, cutoff) > 0.0f ? others | s_traceAlphaCutout : others;
    }

    // Joins the groups of equal masks, by sorting so that many distinct ones do not make it quadratic
    static void merge(std::vector<Group>& groups)
    {
      if (groups.size() < 2)
      {
        return;
      }

      std::ranges::sort(groups, {}, [](const Group& group) { return group.views.getBits(); });

      size_t last = 0;

      for (size_t i = 1; i < groups.size(); ++i)
      {
        if (groups[i].views == groups[last].views)
        {
          groups[last].features |= groups[i].features;
        }
        else
        {
          groups[++last] = groups[i];
        }
      }

      groups.resize(last + 1);
    }

    // Of the batches' entries, and of the rest of this frame (or of all, while the former are not used)
    std::vector<Group> m_kept;
    std::vector<Group> m_others;
    bool m_usesKept = true;

    // What m_kept was summarized from
    uint64_t m_keptRebuilds = 0;
    uint64_t m_keptChanges = 0;
    uint32_t m_keptCount = 0;
  };

} // namespace vke

#endif //VKE_TRACEDSUMMARY_H
