#ifndef VKE_MIPSTREAMING_H
#define VKE_MIPSTREAMING_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

namespace vke {

  // The rules TextureStreamer follows, engine independent: checked by the mipChain headless test.

  // Whether an image of underWay levels is still finished when target levels are asked for, both on the same side of the
  // resident ones: only on the way there. Requests that keep changing can so start over only as often as there are
  // levels between, and always get somewhere.
  [[nodiscard]] constexpr bool isOnTheWay(const uint32_t resident,
                                          const uint32_t underWay,
                                          const uint32_t target)
  {
    return resident < target ? underWay <= target : underWay >= target;
  }

  // Whether bytes more fit beside those held. What is larger than the limit goes alone, or it would wait for ever.
  [[nodiscard]] constexpr bool fitsBeside(const uint64_t held,
                                          const uint64_t bytes,
                                          const uint64_t limit)
  {
    return held == 0 || (held < limit && bytes <= limit - held);
  }

  // A share of a total that jobs on any thread hold, given back when this goes. Move-only.
  class ByteShare {
  public:
    using Total = std::atomic<uint64_t>;

    ByteShare() = default;

    ByteShare(std::shared_ptr<Total> total,
              const uint64_t bytes)
      : m_total(std::move(total)),
        m_bytes(bytes)
    {
      *m_total += m_bytes;
    }

    ~ByteShare()
    {
      if (m_total)
      {
        *m_total -= m_bytes;
      }
    }

    ByteShare(ByteShare&& other) noexcept = default;

    ByteShare& operator=(ByteShare&& other) noexcept
    {
      std::swap(m_total, other.m_total);
      std::swap(m_bytes, other.m_bytes);

      return *this;
    }

    // Gives back what is over bytes
    void shrink(const uint64_t bytes)
    {
      if (m_total && bytes < m_bytes)
      {
        *m_total -= m_bytes - bytes;
        m_bytes = bytes;
      }
    }

  private:
    // Null once moved from
    std::shared_ptr<Total> m_total;
    uint64_t m_bytes = 0;
  };

} // namespace vke

#endif //VKE_MIPSTREAMING_H
