#include "ObjectBatch.h"
#include "SubmittedObjects.h"
#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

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

  } // namespace

  ObjectBatch::Entry ObjectBatch::add(const BatchedSubmission& submission)
  {
    return add(std::span(&submission, 1)).front();
  }

  std::vector<ObjectBatch::Entry> ObjectBatch::add(const std::span<const BatchedSubmission> submissions)
  {
    // What can throw comes before the batch changes
    std::vector<Owned> owned;
    owned.reserve(submissions.size());

    for (const BatchedSubmission& submission : submissions)
    {
      const ObjectSubmission checked = toSubmission(submission);
      validateSubmissions({ &checked, 1 }, "ObjectBatch::add");
      owned.push_back(own(submission));
    }

    std::vector<Entry> entries(submissions.size());
    reserve(submissions.size());

    for (size_t i = 0; i < submissions.size(); ++i)
    {
      entries[i] = insert(submissions[i], std::move(owned[i]));
    }

    if (!submissions.empty())
    {
      noteEdit();
    }

    return entries;
  }

  void ObjectBatch::update(const Entry entry,
                           const BatchedSubmission& submission)
  {
    const size_t position = positionOf(entry, "ObjectBatch::update");
    const ObjectSubmission checked = toSubmission(submission);
    validateSubmissions({ &checked, 1 }, "ObjectBatch::update");

    Owned owned = own(submission);
    owned.handle = entry.index;
    place(position, submission, std::move(owned));

    noteEdit();
  }

  void ObjectBatch::remove(const Entry entry)
  {
    const size_t position = positionOf(entry, "ObjectBatch::remove");

    m_submissions[position] = {};
    m_owned[position] = {};
    m_handles[entry.index].stamp = 0;
    m_freeHandles.push_back(entry.index);
    ++m_holes;

    // So that a batch that is edited but not submitted does not grow without end
    if (m_holes * 2 > m_submissions.size())
    {
      compact();
    }

    noteEdit();
  }

  void ObjectBatch::clear()
  {
    m_submissions.clear();
    m_owned.clear();
    m_holes = 0;
    m_handles.clear();
    m_freeHandles.clear();

    noteEdit();
  }

  std::span<const ObjectSubmission> ObjectBatch::getSubmissions()
  {
    compact();

    return m_submissions;
  }

  void ObjectBatch::appendShares(std::vector<std::shared_ptr<RenderObject>>& shares) const
  {
    for (const Owned& owned : m_owned)
    {
      if (owned.object)
      {
        shares.push_back(owned.object);
      }
    }
  }

  void ObjectBatch::resetFlags()
  {
    if (m_flagsStale)
    {
      m_flags.clear();

      for (const ObjectSubmission& submission : m_submissions)
      {
        if (submission.mousePicked)
        {
          m_flags.push_back(submission.mousePicked);
        }
      }

      m_flagsStale = false;
    }

    for (bool* const flag : m_flags)
    {
      *flag = false;
    }
  }

  ObjectSubmission ObjectBatch::toSubmission(const BatchedSubmission& submission)
  {
    return { .object = submission.object.get(), .pipelineType = submission.pipelineType,
             .viewMask = submission.viewMask, .pickable = submission.pickable,
             .mousePicked = submission.mousePicked, .parameters = submission.parameters };
  }

  ObjectBatch::Owned ObjectBatch::own(const BatchedSubmission& submission)
  {
    Owned owned { .object = submission.object };

    if (submission.parameters && !std::holds_alternative<std::monostate>(*submission.parameters))
    {
      owned.parameters = std::make_unique<PipelineParameters>(*submission.parameters);
    }

    return owned;
  }

  void ObjectBatch::reserve(const size_t additional)
  {
    reserveFor(m_submissions, additional);
    reserveFor(m_owned, additional);
    reserveFor(m_handles, additional);

    // Room for every handle, so that remove allocates nothing and cannot fail half way
    m_freeHandles.reserve(m_handles.capacity());
  }

  ObjectBatch::Entry ObjectBatch::insert(const BatchedSubmission& submission,
                                         Owned owned) noexcept
  {
    uint32_t index = static_cast<uint32_t>(m_handles.size());

    if (m_freeHandles.empty())
    {
      m_handles.emplace_back();
    }
    else
    {
      index = m_freeHandles.back();
      m_freeHandles.pop_back();
    }

    const size_t position = m_submissions.size();
    m_handles[index] = { .stamp = Revision{}.get(), .position = static_cast<uint32_t>(position) };
    owned.handle = index;

    m_submissions.emplace_back();
    m_owned.emplace_back();
    place(position, submission, std::move(owned));

    return { .index = index, .stamp = m_handles[index].stamp };
  }

  void ObjectBatch::place(const size_t position,
                          const BatchedSubmission& submission,
                          Owned owned) noexcept
  {
    m_submissions[position] = toSubmission(submission);
    m_submissions[position].parameters = owned.parameters.get();
    m_owned[position] = std::move(owned);
  }

  size_t ObjectBatch::positionOf(const Entry entry,
                                 const char* function) const
  {
    if (entry.stamp == 0 || entry.index >= m_handles.size() || m_handles[entry.index].stamp != entry.stamp)
    {
      throw std::invalid_argument(std::string(function) + ": the entry is not one of this batch's");
    }

    return m_handles[entry.index].position;
  }

  void ObjectBatch::compact() noexcept
  {
    if (m_holes == 0)
    {
      return;
    }

    size_t kept = 0;

    for (size_t i = 0; i < m_submissions.size(); ++i)
    {
      if (!m_submissions[i].object)
      {
        continue;
      }

      if (kept != i)
      {
        m_submissions[kept] = m_submissions[i];
        m_owned[kept] = std::move(m_owned[i]);
        m_handles[m_owned[kept].handle].position = static_cast<uint32_t>(kept);
      }

      ++kept;
    }

    m_submissions.resize(kept);
    m_owned.resize(kept);
    m_holes = 0;
  }

  void ObjectBatch::noteEdit() noexcept
  {
    m_revision.advance();
    m_flagsStale = true;
  }

} // namespace vke
