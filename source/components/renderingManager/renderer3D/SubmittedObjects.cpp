#include "SubmittedObjects.h"
#include "utilities/RequireArgument.h"
#include <algorithm>
#include <numeric>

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

  void SubmittedObjects::clear()
  {
    m_previousDistinct = m_hasDuplicates ? m_distinct : static_cast<uint32_t>(m_objects.size());
    m_previousObjects.swap(m_objects);

    m_objects.clear();
    m_pipelineTypes.clear();
    m_viewMasks.clear();
    m_parameterIndices.clear();
    m_inScene.clear();
    m_pickIds.clear();
    m_parameters.clear();

    for (auto& [_, slots] : m_pipelineSlots)
    {
      slots.clear();
    }

    m_tracedObjects.clear();
    m_tracedViewMasks.clear();
    m_tracedPipelineTypes.clear();
    m_forwardSceneViews = ViewMask::none();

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
    const size_t slot = m_objects.size();

    if (m_usesMembership || slot >= m_previousDistinct)
    {
      return 0;
    }

    const ObjectSubmission& first = rest.front();
    const RenderObject* const* previous = m_previousObjects.data() + slot;
    const size_t limit = std::min(rest.size(), m_previousDistinct - slot);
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

    const auto objects = std::span(m_previousObjects).subspan(begin, submissions.size());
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
  }

  void SubmittedObjects::addEntriesFrom(const size_t slot,
                                        const PipelineType type)
  {
    const auto offset = static_cast<std::ptrdiff_t>(slot);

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
      if (slot < m_previousDistinct && m_previousObjects[slot] == object)
      {
        const auto entry = static_cast<uint32_t>(m_tracedObjects.size());

        return { .isEntry = !viewOnly, .entry = viewOnly ? SceneMembership::s_noEntry : entry, .again = false };
      }

      for (uint32_t i = 0; i < slot; ++i)
      {
        static_cast<void>(m_membership.admit(m_objects[i], isViewOnlyPipeline(m_pipelineTypes[i])));
      }

      m_usesMembership = true;
    }

    const SceneAdmission admission = m_membership.admit(object, viewOnly);

    if (admission.again && !m_hasDuplicates)
    {
      m_hasDuplicates = true;
      m_distinct = slot;
    }

    return admission;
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
      m_tracedViewMasks[admission.entry] |= submission.viewMask;
    }
  }

} // namespace vke
