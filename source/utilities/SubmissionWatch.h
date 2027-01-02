#ifndef VKE_SUBMISSIONWATCH_H
#define VKE_SUBMISSIONWATCH_H

#include <cstdint>
#include <utility>

namespace vke {

  // Tells when commands that were recorded never ran, as when a later part of the frame threw and it was abandoned, so
  // that what they were to write is not taken as written. Engine-independent: checked by the blasRefits headless test.
  class SubmissionWatch {
  public:
    // At the start of a frame, when submit may come in frames that record nothing: what is open now is lost
    void beginFrame()
    {
      m_losses += std::exchange(m_open, false) ? 1 : 0;
    }

    // Before each recording
    void record()
    {
      m_losses += std::exchange(m_open, true) ? 1 : 0;
    }

    // Once what was recorded is submitted
    void submit()
    {
      m_open = false;
    }

    // Only ever grows. What was written when it was another number may be lost.
    [[nodiscard]] uint64_t getLosses() const
    {
      return m_losses;
    }

  private:
    bool m_open = false;
    uint64_t m_losses = 0;
  };

} // namespace vke

#endif //VKE_SUBMISSIONWATCH_H
