#ifndef VKE_CHANGEMARKS_H
#define VKE_CHANGEMARKS_H

#include "Revision.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace vke {

  // One bit per entry, set from any thread and taken a word at a time, so that reading them is in ascending order and
  // next to free. Engine-independent: checked by the slotChanges headless test.
  class ChangeMarks {
  public:
    static constexpr size_t s_wordBits = 64;

    // Keeps the marks below count, and allocates only when count outgrows what there is room for. Not while another
    // thread marks.
    void resize(const size_t count)
    {
      const size_t words = wordsFor(count);

      if (words > m_words.size())
      {
        std::vector<std::atomic<uint64_t>> grown(std::max(words, m_words.size() * 2));

        for (size_t i = 0; i < m_words.size(); ++i)
        {
          grown[i].store(m_words[i].load(std::memory_order_relaxed), std::memory_order_relaxed);
        }

        m_words.swap(grown);
      }

      // Forgotten, so they are not there when the size grows again
      for (size_t i = count / s_wordBits; i < wordsFor(m_size); ++i)
      {
        const uint64_t kept = i == count / s_wordBits ? (uint64_t { 1 } << (count % s_wordBits)) - 1 : 0;
        m_words[i].fetch_and(kept, std::memory_order_relaxed);
      }

      m_size = count;
    }

    // Any threads at once, for any entries; an index past the end is ignored
    void mark(const size_t index) noexcept
    {
      if (index >= m_size)
      {
        return;
      }

      std::atomic<uint64_t>& word = m_words[index / s_wordBits];
      const uint64_t bit = uint64_t { 1 } << (index % s_wordBits);

      // Mostly set already where it is set again and again, which then writes nothing
      if ((word.load(std::memory_order_relaxed) & bit) == 0)
      {
        word.fetch_or(bit, std::memory_order_relaxed);
      }
    }

    void markAll() noexcept
    {
      for (size_t i = 0; i < wordsFor(m_size); ++i)
      {
        const size_t rest = m_size - i * s_wordBits;
        m_words[i].store(rest < s_wordBits ? (uint64_t { 1 } << rest) - 1 : ~uint64_t { 0 }, std::memory_order_relaxed);
      }
    }

    // The marks of the entries from index * s_wordBits on, which it clears; none past the end
    [[nodiscard]] uint64_t takeWord(const size_t index) noexcept
    {
      if (index >= wordsFor(m_size) || m_words[index].load(std::memory_order_relaxed) == 0)
      {
        return 0;
      }

      return m_words[index].exchange(0, std::memory_order_relaxed);
    }

    [[nodiscard]] size_t size() const { return m_size; }

    [[nodiscard]] static size_t wordsFor(const size_t count) { return (count + s_wordBits - 1) / s_wordBits; }

  private:
    std::vector<std::atomic<uint64_t>> m_words;
    size_t m_size = 0;
  };

  // A Revision that also marks its entry of whoever tracks it, so that none has to look at every object to find the
  // changed ones. The marks are shared, so an object may mark after its tracker is gone or has forgotten it, from any
  // thread and at any time; such a mark only has an entry looked at that did not change. So marks that were given to an
  // object are never resized.
  class MarkedRevision {
  public:
    [[nodiscard]] uint64_t get() const { return m_revision.get(); }

    // Revision::assign, marking the entry when it is a change
    template <typename T>
    bool assign(T& field,
                const T& value)
    {
      if (!m_revision.assign(field, value))
      {
        return false;
      }

      markEntry();

      return true;
    }

    // Revision::advance, marking the entry
    void advance()
    {
      m_revision.advance();
      markEntry();
    }

    // Changes from now on mark index of marks. epoch is for isTracked, one no other tracker uses. Const, as the tracker
    // is handed a const object; one thread at a time for one object.
    void track(const std::shared_ptr<ChangeMarks>& marks,
               const size_t index,
               const uint64_t epoch) const
    {
      // One control block for every object, which is not worth touching when it is the same
      if (m_marks != marks)
      {
        m_marks = marks;
      }

      m_index = index;
      m_epoch = epoch;
    }

    // Whether the last track was with this epoch
    [[nodiscard]] bool isTracked(const uint64_t epoch) const { return m_marks && m_epoch == epoch; }

  private:
    void markEntry() const
    {
      if (m_marks)
      {
        m_marks->mark(m_index);
      }
    }

    Revision m_revision;

    mutable std::shared_ptr<ChangeMarks> m_marks;
    mutable size_t m_index = 0;
    mutable uint64_t m_epoch = 0;
  };

} // namespace vke

#endif //VKE_CHANGEMARKS_H
