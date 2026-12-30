#ifndef VKE_DEMANDALERTS_H
#define VKE_DEMANDALERTS_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vke {

  // The assets that draws asked more of than whoever decides about them knew, in the order they did. Written while a
  // frame's draws are gathered, so adding never allocates: one there is no room for is found when it is looked at in turn.
  class DemandAlerts {
  public:
    // For count assets. Not while a frame is drawn.
    void reserve(const size_t count)
    {
      // Doubling, as assets come one by one
      if (count > m_indices.capacity())
      {
        m_indices.reserve(std::max(count, m_indices.capacity() * 2));
      }
    }

    void add(const uint32_t index)
    {
      if (m_indices.size() < m_indices.capacity())
      {
        m_indices.push_back(index);
      }
    }

    [[nodiscard]] std::span<const uint32_t> first(const size_t most) const
    {
      return std::span(m_indices).first(std::min(most, m_indices.size()));
    }

    void removeFirst(const size_t count)
    {
      m_indices.erase(m_indices.begin(), m_indices.begin() + static_cast<std::ptrdiff_t>(count));
    }

  private:
    std::vector<uint32_t> m_indices;
  };

} // namespace vke

#endif //VKE_DEMANDALERTS_H
