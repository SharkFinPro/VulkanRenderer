#ifndef VKE_OBJECTBATCH_H
#define VKE_OBJECTBATCH_H

#include "ObjectSubmission.h"
#include "utilities/Revision.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// Submissions the application fills once and submits by handle (Renderer3D::renderBatch). No Vulkan, and no object is
// read through, so it can be checked headless.

namespace vke {

  // One entry of an ObjectBatch; the fields mean what ObjectSubmission's do
  struct BatchedSubmission {
    // The batch takes a share, until the entry is removed or given another object
    std::shared_ptr<RenderObject> object;
    PipelineType pipelineType = PipelineType::object;
    ViewMask viewMask;
    bool pickable = false;
    // Must stay valid while the entry exists
    bool* mousePicked = nullptr;
    // Null for the pipeline's defaults; copied
    const PipelineParameters* parameters = nullptr;
  };

  // Entries draw in the order they were added, which update keeps. Not thread safe: edit and submit on one thread. An
  // edit shows in the next render() to begin, one made from inside render() (a pick callback) in the frame after, and
  // until then the renderer keeps its own share of what it draws. The calls that take a submission or an entry throw
  // std::invalid_argument for a null object, for a pipeline or parameters renderObject would refuse, and for an entry
  // that was removed or is another batch's; a call that throws leaves the batch as it was.
  class ObjectBatch {
  public:
    ObjectBatch() = default;

    // The renderer knows a batch by its address and revision, which a move would leave behind on an emptied one
    ObjectBatch(const ObjectBatch&) = delete;
    ObjectBatch& operator=(const ObjectBatch&) = delete;

    // A handle of an entry, good until it is removed
    struct Entry {
      uint32_t index = 0;
      // No other entry of any batch has the same, so a reused place or another batch's handle is refused
      uint64_t stamp = 0;

      [[nodiscard]] bool operator==(const Entry&) const = default;
    };

    Entry add(const BatchedSubmission& submission);

    // In order, all or none
    std::vector<Entry> add(std::span<const BatchedSubmission> submissions);

    void update(Entry entry,
                const BatchedSubmission& submission);

    void remove(Entry entry);

    void clear();

    [[nodiscard]] size_t size() const { return m_submissions.size() - m_holes; }

    // Names the exact contents: every edit gives a value no batch had before (utilities/Revision.h)
    [[nodiscard]] uint64_t getRevision() const { return m_revision.get(); }

  private:
    friend class SubmittedObjects;

    struct Handle {
      uint64_t stamp = 0;
      uint32_t position = 0;
    };

    // What an entry's submission points into
    struct Owned {
      std::shared_ptr<RenderObject> object;
      std::unique_ptr<PipelineParameters> parameters;
      uint32_t handle = 0;
    };

    // The entries in draw order, without gaps
    [[nodiscard]] std::span<const ObjectSubmission> getSubmissions();

    // Appends a share of each entry's object
    void appendShares(std::vector<std::shared_ptr<RenderObject>>& shares) const;

    // Sets every entry's mousePicked flag to false
    void resetFlags();

    [[nodiscard]] static ObjectSubmission toSubmission(const BatchedSubmission& submission);

    [[nodiscard]] static Owned own(const BatchedSubmission& submission);

    void reserve(size_t additional);

    // Allocates nothing after reserve
    [[nodiscard]] Entry insert(const BatchedSubmission& submission,
                               Owned owned) noexcept;

    void place(size_t position,
               const BatchedSubmission& submission,
               Owned owned) noexcept;

    [[nodiscard]] size_t positionOf(Entry entry,
                                    const char* function) const;

    // Closes the gaps removed entries left
    void compact() noexcept;

    void noteEdit() noexcept;

    // By position; a removed entry leaves a gap, a null object, until compact
    std::vector<ObjectSubmission> m_submissions;
    std::vector<Owned> m_owned;
    size_t m_holes = 0;

    std::vector<Handle> m_handles;
    std::vector<uint32_t> m_freeHandles;

    // The flags of the entries, gathered again after an edit
    std::vector<bool*> m_flags;
    bool m_flagsStale = false;

    Revision m_revision;
  };

} // namespace vke

#endif //VKE_OBJECTBATCH_H
