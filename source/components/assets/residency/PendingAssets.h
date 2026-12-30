#ifndef VKE_PENDINGASSETS_H
#define VKE_PENDINGASSETS_H

#include <algorithm>
#include <cstddef>
#include <memory>
#include <vector>

namespace vke {

  // Assets that ResidencyManager waits for something of, a few of which are looked at each frame. Held by themselves and
  // not by their index, which another asset may have once one is released. Engine independent: checked by the
  // modelResidency headless test.
  template <typename Asset>
  class PendingAssets {
  public:
    void add(const std::shared_ptr<Asset>& asset)
    {
      m_assets.push_back(asset);
    }

    // Looks at one in 64 of them in turn, up to a limit: what is waited for takes many frames, so sooner is of no use, and
    // each look is a cache miss or two.
    // Forgets those released, and those stillWaits(Asset&) returns false for.
    template <typename StillWaits>
    void look(const StillWaits& stillWaits)
    {
      const size_t count = std::min((m_assets.size() + 63) / 64, s_most);

      for (size_t i = 0; i < count; ++i)
      {
        m_next = m_next < m_assets.size() ? m_next : 0;

        const std::shared_ptr<Asset> asset = m_assets[m_next].lock();

        if (asset && stillWaits(*asset))
        {
          ++m_next;
        }
        else
        {
          m_assets[m_next] = m_assets.back();
          m_assets.pop_back();
        }
      }
    }

    [[nodiscard]] size_t size() const
    {
      return m_assets.size();
    }

  private:
    static constexpr size_t s_most = 64;

    std::vector<std::weak_ptr<Asset>> m_assets;
    size_t m_next = 0;
  };

} // namespace vke

#endif //VKE_PENDINGASSETS_H
