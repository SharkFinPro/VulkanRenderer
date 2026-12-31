#include "SubmittedObjects.h"
#include "ObjectBatch.h"
#include "utilities/RequireArgument.h"
#include <algorithm>
#include <numeric>
#include <optional>

namespace vke {

  namespace {

    template <typename T>
    void reserveFor(std::vector<T>& values,
                    const size_t additional)
    {
      if (values.size() + additional > values.capacity())
      {
        values.reserve(std::max(values.size() + additional, values.capacity() * 2));
      }
    }

    // Appends count values from first on, each one more than the last
    void appendSequence(std::vector<uint32_t>& values,
                        const uint32_t first,
                        const size_t count)
    {
      values.resize(values.size() + count);
      std::iota(values.end() - static_cast<std::ptrdiff_t>(count), values.end(), first);
    }

  } // namespace

  void validateSubmissions(const std::span<const ObjectSubmission> submissions,
                           const char* function)
  {
    // The last pipeline accepted, since equal ones mostly follow each other
    PipelineType accepted = PipelineType::object;

    for (const ObjectSubmission& submission : submissions)
    {
      requireArgument(submission.object, function, "object");

      if (submission.pipelineType != accepted)
      {
        requireObjectPipeline(submission.pipelineType, function);
        accepted = submission.pipelineType;
      }

      if (submission.parameters)
      {
        // Throws for another pipeline's parameters
        static_cast<void>(resolvePipelineParameters(submission.pipelineType, *submission.parameters));
      }
    }
  }

  void SubmittedObjects::add(const std::span<const ObjectSubmission> submissions,
                             PickList* picks)
  {
    reserve(submissions.size());

    if (picks)
    {
      picks->reserve(submissions.size());
    }

    PipelineRun run;

    for (size_t i = 0; i < submissions.size();)
    {
      const std::span<const ObjectSubmission> rest = submissions.subspan(i);
      const size_t repeated = countRepeated(rest);

      if (repeated >= s_minRepeated)
      {
        appendRepeated(rest.first(repeated), run, picks);
        i += repeated;
        continue;
      }

      // Those too few to be worth it as well, so that they are counted once
      for (const size_t end = i + std::max<size_t>(repeated, 1); i < end; ++i)
      {
        append(submissions[i], run, picks);
      }
    }
  }

  void SubmittedObjects::addBatch(const std::shared_ptr<ObjectBatch>& batch)
  {
    batch->resetFlags();

    if (std::ranges::find(m_batches, batch) == m_batches.end())
    {
      m_batches.push_back(batch);
    }
  }

  uint32_t SubmittedObjects::finish(PickList& picks,
                                    const bool picking)
  {
    if (matchesPrefix(picking))
    {
      return 0;
    }

    try
    {
      return rebuild(picks, picking);
    }
    catch (...)
    {
      // Half built lists must not pass for the batches' in a later frame, so that one starts from nothing
      forgetPrefix();
      m_prefix.shares.clear();
      picks.clear();
      throw;
    }
  }

  uint32_t SubmittedObjects::rebuild(PickList& picks,
                                     const bool picking)
  {
    const uint32_t oldSize = m_prefix.size;
    const uint32_t oldPicks = m_prefix.picks;

    saveOthers();
    buildPrefix(picking);

    // The calls add made after the prefix's stay, behind the new prefix's
    picks.replaceFront(oldPicks, m_batchPicks, m_prefix.size - oldSize);

    const uint32_t pickShift = m_prefix.picks - oldPicks;
    appendOthers(pickShift);
    ++m_rebuildCount;

    return pickShift;
  }

  void SubmittedObjects::clear()
  {
    const size_t others = m_objects.size() - m_prefix.size;
    m_previousDistinct = m_hasDuplicates ? m_distinct : static_cast<uint32_t>(others);

    // Without a prefix the arrays trade places, which copies nothing
    if (m_prefix.size == 0)
    {
      m_previousObjects.swap(m_objects);
    }
    else
    {
      m_previousObjects.assign(m_objects.begin() + m_prefix.size, m_objects.end());
    }

    cutToPrefix();
    m_batches.clear();
  }

  bool SubmittedObjects::matchesPrefix(const bool picking) const
  {
    if (m_batches.size() != m_prefix.revisions.size())
    {
      return false;
    }

    // Without batches there is no prefix, whatever picking does
    return m_batches.empty() ||
           (picking == m_prefix.picking &&
            std::ranges::equal(m_batches, m_prefix.revisions, {},
                               [](const std::shared_ptr<ObjectBatch>& batch) { return batch->getRevision(); }));
  }

  void SubmittedObjects::saveOthers()
  {
    m_others.clear();
    m_otherParameters.clear();
    m_otherPickIds.assign(m_pickIds.begin() + m_prefix.size, m_pickIds.end());

    for (size_t slot = m_prefix.size; slot < m_objects.size(); ++slot)
    {
      m_others.push_back({ .object = m_objects[slot], .pipelineType = m_pipelineTypes[slot],
                           .viewMask = m_viewMasks[slot] });
      m_otherParameters.push_back(m_parameters[m_parameterIndices[slot]]);
    }

    // Only once the parameters stay where they are
    for (size_t i = 0; i < m_others.size(); ++i)
    {
      m_others[i].parameters = &m_otherParameters[i];
    }
  }

  void SubmittedObjects::forgetPrefix()
  {
    m_prefix.revisions.clear();
    m_prefix.membership.clear();
    m_prefix.size = 0;
    m_prefix.traced = 0;
    m_prefix.parameters = 1;
    m_prefix.picks = 0;
    m_prefix.forwardViews = ViewMask::none();
    m_prefix.duplicates = false;
    m_joinedViews.clear();
    cutToPrefix();
    m_previousDistinct = 0;
  }

  void SubmittedObjects::buildPrefix(const bool picking)
  {
    forgetPrefix();
    m_batchPicks.clear();

    for (const std::shared_ptr<ObjectBatch>& batch : m_batches)
    {
      add(batch->getSubmissions(), picking ? &m_batchPicks : nullptr);
    }

    commitPrefix(picking);
  }

  void SubmittedObjects::commitPrefix(const bool picking)
  {
    // The new shares are taken before the old ones go
    std::vector<std::shared_ptr<RenderObject>> shares;
    shares.reserve(m_objects.size());

    for (const std::shared_ptr<ObjectBatch>& batch : m_batches)
    {
      batch->appendShares(shares);
      m_prefix.revisions.push_back(batch->getRevision());
    }

    m_prefix.shares.swap(shares);
    m_prefix.picking = picking;
    m_prefix.size = static_cast<uint32_t>(m_objects.size());
    m_prefix.traced = static_cast<uint32_t>(m_tracedObjects.size());
    m_prefix.parameters = static_cast<uint32_t>(m_parameters.size());
    m_prefix.picks = static_cast<uint32_t>(m_batchPicks.size());
    m_prefix.forwardViews = m_forwardSceneViews;
    m_prefix.duplicates = m_hasDuplicates;

    // The membership of the batches' objects is the one just built
    std::swap(m_prefix.membership, m_membership);
    m_membership.clear();
    m_usesMembership = false;
    m_hasDuplicates = false;
  }

  void SubmittedObjects::appendOthers(const uint32_t pickShift)
  {
    add(m_others, nullptr);

    for (size_t i = 0; i < m_otherPickIds.size(); ++i)
    {
      m_pickIds[m_prefix.size + i] = m_otherPickIds[i] == 0 ? 0 : m_otherPickIds[i] + pickShift;
    }
  }

  void SubmittedObjects::cutToPrefix()
  {
    m_objects.resize(m_prefix.size);
    m_pipelineTypes.resize(m_prefix.size);
    m_viewMasks.resize(m_prefix.size);
    m_parameterIndices.resize(m_prefix.size);
    m_inScene.resize(m_prefix.size);
    m_tracedIndices.resize(m_prefix.size);
    m_pickIds.resize(m_prefix.size);
    m_parameters.truncate(m_prefix.parameters);

    for (auto& [_, slots] : m_pipelineSlots)
    {
      // Ascending, so the prefix's lead
      slots.erase(std::ranges::lower_bound(slots, m_prefix.size), slots.end());
    }

    for (auto joined = m_joinedViews.rbegin(); joined != m_joinedViews.rend(); ++joined)
    {
      m_tracedViewMasks[joined->first] = joined->second;
    }

    m_joinedViews.clear();
    m_tracedObjects.resize(m_prefix.traced);
    m_tracedViewMasks.resize(m_prefix.traced);
    m_tracedPipelineTypes.resize(m_prefix.traced);
    m_forwardSceneViews = m_prefix.forwardViews;

    m_membership.clear();
    m_usesMembership = false;
    m_hasDuplicates = false;
  }

  void SubmittedObjects::reserve(const size_t additional)
  {
    reserveFor(m_objects, additional);
    reserveFor(m_pipelineTypes, additional);
    reserveFor(m_viewMasks, additional);
    reserveFor(m_parameterIndices, additional);
    reserveFor(m_inScene, additional);
    reserveFor(m_tracedIndices, additional);
    reserveFor(m_pickIds, additional);
    reserveFor(m_tracedObjects, additional);
    reserveFor(m_tracedViewMasks, additional);
    reserveFor(m_tracedPipelineTypes, additional);
  }

  void SubmittedObjects::enterRun(PipelineRun& run,
                                  const PipelineType type,
                                  const size_t count)
  {
    if (!run.slots || run.type != type)
    {
      run = { .type = type, .slots = &m_pipelineSlots[type], .viewOnly = isViewOnlyPipeline(type),
              .forward = !gbufferPipelineFor(type).has_value() };
    }

    reserveFor(*run.slots, count);
  }

  size_t SubmittedObjects::countRepeated(const std::span<const ObjectSubmission> rest) const
  {
    // Among the submissions after the prefix
    const size_t index = m_objects.size() - m_prefix.size;

    if (m_usesMembership || index >= m_previousDistinct)
    {
      return 0;
    }

    const ObjectSubmission& first = rest.front();
    const RenderObject* const* previous = m_previousObjects.data() + index;
    const size_t limit = std::min(rest.size(), m_previousDistinct - index);
    size_t count = 0;

    while (count < limit && rest[count].object == previous[count] && rest[count].pipelineType == first.pipelineType &&
           rest[count].pickable == first.pickable && !rest[count].mousePicked && !rest[count].parameters)
    {
      ++count;
    }

    return count;
  }

  void SubmittedObjects::appendRepeated(const std::span<const ObjectSubmission> submissions,
                                        PipelineRun& run,
                                        PickList* picks)
  {
    const ObjectSubmission& first = submissions.front();
    const size_t begin = m_objects.size();
    const size_t end = begin + submissions.size();

    // What can throw comes first; every list written below has its room
    enterRun(run, first.pipelineType, submissions.size());
    const uint32_t parameters = addParameters(first, run);

    const auto objects = std::span(m_previousObjects).subspan(begin - m_prefix.size, submissions.size());
    m_objects.insert(m_objects.end(), objects.begin(), objects.end());
    m_pipelineTypes.resize(end, first.pipelineType);
    m_parameterIndices.resize(end, parameters);
    m_inScene.resize(end, run.viewOnly ? 0 : 1);
    appendSequence(*run.slots, static_cast<uint32_t>(begin), submissions.size());

    // Mostly one mask for all, which leaves nothing to copy
    m_viewMasks.resize(end, first.viewMask);
    ViewMask views = first.viewMask;

    for (size_t i = 0; i < submissions.size(); ++i)
    {
      const ViewMask viewMask = submissions[i].viewMask;

      if (viewMask != first.viewMask)
      {
        m_viewMasks[begin + i] = viewMask;
        views |= viewMask;
      }
    }

    if (picks && first.pickable)
    {
      appendSequence(m_pickIds, picks->addSequence(static_cast<uint32_t>(begin), submissions.size()),
                     submissions.size());
    }
    else
    {
      m_pickIds.resize(end, 0);
    }

    if (!run.viewOnly)
    {
      m_forwardSceneViews |= run.forward ? views : ViewMask::none();
      addEntriesFrom(begin, first.pipelineType);
    }
    else
    {
      m_tracedIndices.resize(end, s_untraced);
    }
  }

  void SubmittedObjects::addEntriesFrom(const size_t slot,
                                        const PipelineType type)
  {
    const auto offset = static_cast<std::ptrdiff_t>(slot);

    appendSequence(m_tracedIndices, static_cast<uint32_t>(m_tracedObjects.size()), m_objects.size() - slot);
    m_tracedObjects.insert(m_tracedObjects.end(), m_objects.begin() + offset, m_objects.end());
    m_tracedViewMasks.insert(m_tracedViewMasks.end(), m_viewMasks.begin() + offset, m_viewMasks.end());
    m_tracedPipelineTypes.resize(m_tracedObjects.size(), type);
  }

  void SubmittedObjects::append(const ObjectSubmission& submission,
                                PipelineRun& run,
                                PickList* picks)
  {
    const auto slot = static_cast<uint32_t>(m_objects.size());

    // What can throw comes first; every list written below has its room
    enterRun(run, submission.pipelineType, 1);
    const uint32_t parameters = addParameters(submission, run);
    const SceneAdmission admission = admit(slot, submission.object, run.viewOnly);

    run.slots->push_back(slot);

    m_objects.push_back(submission.object);
    m_pipelineTypes.push_back(submission.pipelineType);
    m_viewMasks.push_back(submission.viewMask);
    m_parameterIndices.push_back(parameters);
    m_inScene.push_back(admission.isEntry ? 1 : 0);
    m_tracedIndices.push_back(admission.isEntry ? static_cast<uint32_t>(m_tracedObjects.size()) : s_untraced);
    m_pickIds.push_back(addPick(slot, submission, picks));

    addToScene(admission, submission, run);
  }

  uint32_t SubmittedObjects::addPick(const uint32_t slot,
                                     const ObjectSubmission& submission,
                                     PickList* picks)
  {
    if (picks && (submission.pickable || submission.mousePicked))
    {
      return picks->add(slot, submission.mousePicked, submission.object);
    }

    if (submission.mousePicked)
    {
      *submission.mousePicked = false;
    }

    return 0;
  }

  uint32_t SubmittedObjects::addParameters(const ObjectSubmission& submission,
                                           PipelineRun& run)
  {
    if (submission.parameters && !std::holds_alternative<std::monostate>(*submission.parameters))
    {
      run.hasDefaultIndex = false;

      return m_parameters.add(*submission.parameters);
    }

    // The list looks back over a limited number of entries, so only an index the submission just before got is sure to
    // be the one add would give
    if (!run.hasDefaultIndex)
    {
      run.defaultIndex = m_parameters.add(defaultPipelineParameters(run.type));
      run.hasDefaultIndex = true;
    }

    return run.defaultIndex;
  }

  SceneAdmission SubmittedObjects::admit(const uint32_t slot,
                                         const RenderObject* object,
                                         const bool viewOnly)
  {
    if (!m_usesMembership)
    {
      const uint32_t index = slot - m_prefix.size;

      if (index < m_previousDistinct && m_previousObjects[index] == object)
      {
        const auto entry = static_cast<uint32_t>(m_tracedObjects.size());

        return { .isEntry = !viewOnly, .entry = viewOnly ? SceneMembership::s_noEntry : entry, .again = false };
      }

      for (uint32_t i = m_prefix.size; i < slot; ++i)
      {
        static_cast<void>(m_membership.admit(m_objects[i], isViewOnlyPipeline(m_pipelineTypes[i])));
      }

      m_usesMembership = true;
    }

    const SceneAdmission admission = admitAfterPrefix(object, viewOnly);

    if (admission.again && !m_hasDuplicates)
    {
      m_hasDuplicates = true;
      m_distinct = slot - m_prefix.size;
    }

    return admission;
  }

  SceneAdmission SubmittedObjects::admitAfterPrefix(const RenderObject* object,
                                                    const bool viewOnly)
  {
    const std::optional<uint32_t> batched = m_prefix.membership.find(object);

    // The object's scene entry is the batches'
    if (batched && *batched != SceneMembership::s_noEntry)
    {
      return { .isEntry = false, .entry = viewOnly ? SceneMembership::s_noEntry : *batched, .again = true };
    }

    SceneAdmission admission = m_membership.admit(object, viewOnly);
    admission.again = admission.again || batched.has_value();

    // The membership counts from the first entry after the prefix's
    if (admission.entry != SceneMembership::s_noEntry)
    {
      admission.entry += m_prefix.traced;
    }

    return admission;
  }

  void SubmittedObjects::joinViews(const uint32_t entry,
                                   const ViewMask views)
  {
    ViewMask joined = m_tracedViewMasks[entry];
    joined |= views;

    if (joined == m_tracedViewMasks[entry])
    {
      return;
    }

    if (entry < m_prefix.traced)
    {
      m_joinedViews.emplace_back(entry, m_tracedViewMasks[entry]);
    }

    m_tracedViewMasks[entry] = joined;
  }

  void SubmittedObjects::addToScene(const SceneAdmission& admission,
                                    const ObjectSubmission& submission,
                                    const PipelineRun& run)
  {
    // Membership is per submission: the first scene submission of an object is its entry for shadows and the TLAS,
    // whatever pipelines follow, and the TLAS instance comes from the object alone, never from the pipeline. The
    // instance is seen by the views any of the object's scene submissions are drawn in.
    if (admission.entry == SceneMembership::s_noEntry)
    {
      return;
    }

    if (run.forward)
    {
      m_forwardSceneViews |= submission.viewMask;
    }

    if (admission.isEntry)
    {
      m_tracedObjects.push_back(submission.object);
      m_tracedViewMasks.push_back(submission.viewMask);
      m_tracedPipelineTypes.push_back(submission.pipelineType);
    }
    else
    {
      joinViews(admission.entry, submission.viewMask);
    }
  }

} // namespace vke
