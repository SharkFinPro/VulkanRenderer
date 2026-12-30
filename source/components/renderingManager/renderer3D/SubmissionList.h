#ifndef VKE_SUBMISSIONLIST_H
#define VKE_SUBMISSIONLIST_H

#include <cstdint>

// Whether the renderer's list of submissions holds an object more than once. No Vulkan, so it can be checked headless.

namespace vke {

  // What an object remembers of the last list it was submitted to
  class SubmissionStamp {
  public:
    // Whether the list holds the object already
    [[nodiscard]] bool note(const uint64_t list)
    {
      const bool again = m_list == list;

      m_list = list;

      return again;
    }

  private:
    uint64_t m_list = 0;
  };

  // The list's side. Its number changes only as the list is emptied, however many frames are or are not rendered
  // meanwhile, so an object has the number exactly while the list holds it.
  class SubmissionList {
  public:
    void clear()
    {
      ++m_number;
      m_duplicates = false;
    }

    // For each object added. Object has noteSubmission(list), which answers as SubmissionStamp::note does.
    template <typename Object>
    void add(const Object& object)
    {
      m_duplicates = object.noteSubmission(m_number) || m_duplicates;
    }

    [[nodiscard]] bool hasDuplicates() const { return m_duplicates; }

  private:
    uint64_t m_number = 1;
    bool m_duplicates = false;
  };

} // namespace vke

#endif //VKE_SUBMISSIONLIST_H
