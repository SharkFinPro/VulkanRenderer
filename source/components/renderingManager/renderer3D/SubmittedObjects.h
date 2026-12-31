#ifndef VKE_SUBMITTEDOBJECTS_H
#define VKE_SUBMITTEDOBJECTS_H

#include "ObjectSubmission.h"
#include "PickList.h"
#include "PipelineParameters.h"
#include "SceneMembership.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

// The render objects submitted for a frame, in arrays by slot, and what follows from the submissions alone. No Vulkan,
// and no object is read through, so it can be checked headless.

namespace vke {

  // Throws std::invalid_argument, naming function, for a null object, a pipeline that draws no render object or
  // parameters of another pipeline
  void validateSubmissions(std::span<const ObjectSubmission> submissions,
                           const char* function);

  class SubmittedObjects {
  public:
    // Adds the submissions, which validateSubmissions has accepted, in order, giving the pickable ones their ids from
    // picks, or none when it is null. The objects are not owned. Adding them in one call or several gives the same
    // result.
    void add(std::span<const ObjectSubmission> submissions,
             PickList* picks);

    // Empties the lists and keeps their storage
    void clear();

    // A submission's slot is its index in these, and its entry in the object table
    [[nodiscard]] std::span<RenderObject* const> getObjects() const { return m_objects; }
    [[nodiscard]] std::span<const PipelineType> getPipelineTypes() const { return m_pipelineTypes; }
    // The views the submission is drawn, picked and outlined in. Shadows go by getInScene and each
    // light's mask (shadowsLight).
    [[nodiscard]] std::span<const ViewMask> getViewMasks() const { return m_viewMasks; }
    // The index of the submission's resolved pipeline parameters in getParameters
    [[nodiscard]] std::span<const uint32_t> getParameterIndices() const { return m_parameterIndices; }
    [[nodiscard]] const PipelineParameterList& getParameters() const { return m_parameters; }
    // Whether the submission is its object's scene entry, which the shadow maps and the TLAS draw. View-only
    // submissions are not, and an object submitted with several scene pipelines has one, its first.
    [[nodiscard]] std::span<const uint32_t> getInScene() const { return m_inScene; }
    // The submission's picking id, or 0 when it is not picked
    [[nodiscard]] std::span<const uint32_t> getPickIds() const { return m_pickIds; }

    // Each pipeline's slots in submission order; a pipeline keeps its entry, empty, after clear
    [[nodiscard]] const std::unordered_map<PipelineType, std::vector<uint32_t>>& getPipelineSlots() const
    {
      return m_pipelineSlots;
    }

    // The objects of the scene entries, in submission order; what the ray tracer builds the TLAS from
    [[nodiscard]] std::span<RenderObject* const> getTracedObjects() const { return m_tracedObjects; }
    // Parallel to getTracedObjects: the views that see the object, the union of the masks of all its scene submissions
    [[nodiscard]] std::span<const ViewMask> getTracedViewMasks() const { return m_tracedViewMasks; }
    // Parallel to getTracedObjects: the pipeline of the object's entry submission
    [[nodiscard]] std::span<const PipelineType> getTracedPipelineTypes() const { return m_tracedPipelineTypes; }

    // The views that draw a traced object with a pipeline the G-buffer does not hold
    [[nodiscard]] ViewMask getForwardSceneViews() const { return m_forwardSceneViews; }

    // Whether an object was submitted more than once
    [[nodiscard]] bool hasDuplicates() const { return m_hasDuplicates; }

  private:
    // What the consecutive submissions of one pipeline share
    struct PipelineRun {
      PipelineType type {};
      std::vector<uint32_t>* slots = nullptr;
      bool viewOnly = false;
      bool forward = false;
      // The index of the pipeline's default parameters, while the submission before used them
      uint32_t defaultIndex = 0;
      bool hasDefaultIndex = false;
    };

    // The fewest repeated submissions appended together rather than one by one
    static constexpr size_t s_minRepeated = 8;

    void reserve(size_t additional);

    // Makes run the pipeline's, with room for count more slots
    void enterRun(PipelineRun& run,
                  PipelineType type,
                  size_t count);

    // How many of the leading submissions repeat the last list's objects, all different, and share everything but the
    // object and the view mask, with no flag and no parameters given
    [[nodiscard]] size_t countRepeated(std::span<const ObjectSubmission> rest) const;

    // Appends submissions countRepeated counted: the same as append on each, an array at a time
    void appendRepeated(std::span<const ObjectSubmission> submissions,
                        PipelineRun& run,
                        PickList* picks);

    // Makes the submissions from slot on, all of the pipeline, the scene entries of their objects
    void addEntriesFrom(size_t slot,
                        PipelineType type);

    void append(const ObjectSubmission& submission,
                PipelineRun& run,
                PickList* picks);

    // The submission's picking id, or 0; without picks its flag is set to false
    [[nodiscard]] static uint32_t addPick(uint32_t slot,
                                          const ObjectSubmission& submission,
                                          PickList* picks);

    [[nodiscard]] uint32_t addParameters(const ObjectSubmission& submission,
                                         PipelineRun& run);

    // What SceneMembership::admit would answer, without asking it while the list repeats the last one
    [[nodiscard]] SceneAdmission admit(uint32_t slot,
                                       const RenderObject* object,
                                       bool viewOnly);

    void addToScene(const SceneAdmission& admission,
                    const ObjectSubmission& submission,
                    const PipelineRun& run);

    std::vector<RenderObject*> m_objects;
    std::vector<PipelineType> m_pipelineTypes;
    std::vector<ViewMask> m_viewMasks;
    std::vector<uint32_t> m_parameterIndices;
    PipelineParameterList m_parameters;
    std::vector<uint32_t> m_inScene;
    std::vector<uint32_t> m_pickIds;

    // The map's iteration order is the order the pipelines draw in
    std::unordered_map<PipelineType, std::vector<uint32_t>> m_pipelineSlots;

    std::vector<RenderObject*> m_tracedObjects;
    std::vector<ViewMask> m_tracedViewMasks;
    std::vector<PipelineType> m_tracedPipelineTypes;
    ViewMask m_forwardSceneViews = ViewMask::none();

    // While this list repeats the last one's leading objects, which are all different, its own are too, and the
    // membership is not needed; from the first that does not, m_membership holds every object submitted. The last
    // list's pointers may dangle and are only compared.
    std::vector<RenderObject*> m_previousObjects;
    uint32_t m_previousDistinct = 0;
    SceneMembership m_membership;
    bool m_usesMembership = false;
    bool m_hasDuplicates = false;
    // The number of leading objects that are all different, once m_hasDuplicates
    uint32_t m_distinct = 0;
  };

} // namespace vke

#endif //VKE_SUBMITTEDOBJECTS_H
