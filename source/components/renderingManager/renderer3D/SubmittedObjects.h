#ifndef VKE_SUBMITTEDOBJECTS_H
#define VKE_SUBMITTEDOBJECTS_H

#include "ObjectSubmission.h"
#include "PickList.h"
#include "PipelineParameters.h"
#include "SceneMembership.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

// The render objects submitted for a frame, in arrays by slot, and what follows from the submissions alone. No Vulkan,
// and no object is read through, so it can be checked headless.

namespace vke {

  class ObjectBatch;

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

    // Notes that the frame draws the batch's entries, ahead of what add is given, and sets their mousePicked flags to
    // false; once more in a frame draws them no more often
    void addBatch(const std::shared_ptr<ObjectBatch>& batch);

    // Makes the lists those of the frame's batches, in the order addBatch got them, followed by what add got: the same
    // as adding the batches' entries first to an empty list. The lists keep what the last frame's batches gave, so
    // this visits no entry while the same batches come unchanged and picking stays on or off, and needs calling
    // before the lists of a frame are read. picks is the list add was given, or what it would have been given when
    // picking. Returns how far the ids in picks that are not the batches' moved (modulo 2^32). The order of
    // getPipelineSlots alone may differ, as it follows the pipelines' first use. When it throws, the frame's lists and
    // picks are empty, and the next finish builds them from the batches again.
    uint32_t finish(PickList& picks,
                    bool picking);

    // Empties the lists but for what the batches gave, and keeps their storage. The pick list is to be cut back to
    // getBatchPickCount.
    void clear();

    // How many of the leading pick ids are the batches'
    [[nodiscard]] uint32_t getBatchPickCount() const { return m_prefix.picks; }

    // How many times finish has had to visit the batches' entries
    [[nodiscard]] uint64_t getRebuildCount() const { return m_rebuildCount; }

    // How many of the leading slots the batches' entries are, which stay as they are until a rebuild
    [[nodiscard]] uint32_t getKeptCount() const { return m_prefix.size; }

    // How many of the leading traced entries are the batches', which stay as they are until a rebuild, but for the views
    // that hasWidenedKeptViews tells of
    [[nodiscard]] uint32_t getKeptTracedCount() const { return m_prefix.traced; }

    // Whether a later submission of an object of theirs added views to its traced entry, until clear
    [[nodiscard]] bool hasWidenedKeptViews() const { return !m_joinedViews.empty(); }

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

    // By slot, the submission's index in getTracedObjects, or s_untraced
    [[nodiscard]] std::span<const uint32_t> getTracedIndices() const { return m_tracedIndices; }

    static constexpr uint32_t s_untraced = ~0u;

    // The objects of the scene entries, in submission order; what the ray tracer builds the TLAS from
    [[nodiscard]] std::span<RenderObject* const> getTracedObjects() const { return m_tracedObjects; }
    // Parallel to getTracedObjects: the views that see the object, the union of the masks of all its scene submissions
    [[nodiscard]] std::span<const ViewMask> getTracedViewMasks() const { return m_tracedViewMasks; }
    // Parallel to getTracedObjects: the pipeline of the object's entry submission
    [[nodiscard]] std::span<const PipelineType> getTracedPipelineTypes() const { return m_tracedPipelineTypes; }

    // The views that draw a traced object with a pipeline the G-buffer does not hold
    [[nodiscard]] ViewMask getForwardSceneViews() const { return m_forwardSceneViews; }

    // Whether an object was submitted more than once
    [[nodiscard]] bool hasDuplicates() const { return m_hasDuplicates || m_prefix.duplicates; }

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

    // What the batches gave: the leading part of every list, kept from frame to frame
    struct Prefix {
      // Of the batches it was built from, which name their contents
      std::vector<uint64_t> revisions;
      // A share of each entry's object, so that the lists never name one that is gone
      std::vector<std::shared_ptr<RenderObject>> shares;
      SceneMembership membership;
      bool picking = false;
      uint32_t size = 0;
      uint32_t traced = 0;
      uint32_t parameters = 1;
      uint32_t picks = 0;
      ViewMask forwardViews = ViewMask::none();
      bool duplicates = false;
    };

    // The fewest repeated submissions appended together rather than one by one
    static constexpr size_t s_minRepeated = 8;

    void reserve(size_t additional);

    [[nodiscard]] bool matchesPrefix(bool picking) const;

    // finish, once the prefix is not what the frame needs
    uint32_t rebuild(PickList& picks,
                     bool picking);

    // Empties every list, the prefix included, but keeps its shares
    void forgetPrefix();

    // Copies out what add gave this frame, which follows the prefix
    void saveOthers();

    void appendOthers(uint32_t pickShift);

    // Builds the prefix from the frame's batches, in empty lists
    void buildPrefix(bool picking);

    // Takes what the lists hold as the prefix
    void commitPrefix(bool picking);

    void cutToPrefix();

    // SceneMembership::admit among the submissions after the prefix, knowing what the prefix holds
    [[nodiscard]] SceneAdmission admitAfterPrefix(const RenderObject* object,
                                                  bool viewOnly);

    // Adds the views to the object's scene entry, noting what clear has to undo
    void joinViews(uint32_t entry,
                   ViewMask views);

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
    std::vector<uint32_t> m_tracedIndices;
    std::vector<uint32_t> m_pickIds;

    // The map's iteration order is the order the pipelines draw in
    std::unordered_map<PipelineType, std::vector<uint32_t>> m_pipelineSlots;

    std::vector<RenderObject*> m_tracedObjects;
    std::vector<ViewMask> m_tracedViewMasks;
    std::vector<PipelineType> m_tracedPipelineTypes;
    ViewMask m_forwardSceneViews = ViewMask::none();

    // While the submissions after the prefix repeat the last frame's leading ones, which are all different and not in
    // the prefix, theirs are too, and the membership is not needed; from the first that does not, m_membership holds
    // every object submitted after the prefix. The last list's pointers may dangle and are only compared.
    std::vector<RenderObject*> m_previousObjects;
    uint32_t m_previousDistinct = 0;
    SceneMembership m_membership;
    bool m_usesMembership = false;
    bool m_hasDuplicates = false;
    // The number of leading objects after the prefix that are all different, once m_hasDuplicates
    uint32_t m_distinct = 0;

    // The frame's batches, in the order they were submitted
    std::vector<std::shared_ptr<ObjectBatch>> m_batches;
    Prefix m_prefix;
    uint64_t m_rebuildCount = 0;
    // The prefix's scene entries whose views later submissions widened, and what they were
    std::vector<std::pair<uint32_t, ViewMask>> m_joinedViews;

    // Scratch of a rebuild
    std::vector<ObjectSubmission> m_others;
    std::vector<PipelineParameters> m_otherParameters;
    std::vector<uint32_t> m_otherPickIds;
    PickList m_batchPicks;
  };

} // namespace vke

#endif //VKE_SUBMITTEDOBJECTS_H
