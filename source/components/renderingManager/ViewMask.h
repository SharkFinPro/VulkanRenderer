#ifndef VKE_VIEWMASK_H
#define VKE_VIEWMASK_H

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// Which views draw a submission, with no Vulkan so a headless check can run it (tests/viewMasks).

namespace vke {

  // A set of view slots. Each live view holds one slot (View::getViewMask names it), and a submission is drawn in the
  // views its mask includes. A default-constructed mask includes every view.
  class ViewMask {
  public:
    static constexpr uint32_t s_maxViews = 32;

    constexpr ViewMask() = default;

    [[nodiscard]] static constexpr ViewMask all()
    {
      return ViewMask();
    }

    [[nodiscard]] static constexpr ViewMask none()
    {
      return fromBits(0);
    }

    [[nodiscard]] static constexpr ViewMask fromBits(const uint32_t bits)
    {
      ViewMask mask;
      mask.m_bits = bits;

      return mask;
    }

    [[nodiscard]] static constexpr ViewMask fromSlot(const uint32_t slot)
    {
      assert(slot < s_maxViews);

      return fromBits(1u << slot);
    }

    [[nodiscard]] constexpr uint32_t getBits() const
    {
      return m_bits;
    }

    // The slot of a view's own mask, or the lowest of several; the mask is not none()
    [[nodiscard]] constexpr uint32_t getSlot() const
    {
      assert(m_bits != 0);

      return static_cast<uint32_t>(std::countr_zero(m_bits));
    }

    // Whether the two masks share a view: a submission with this mask is drawn in a view whose own mask it includes
    [[nodiscard]] constexpr bool includes(const ViewMask other) const
    {
      return (m_bits & other.m_bits) != 0;
    }

    [[nodiscard]] constexpr ViewMask without(const ViewMask other) const
    {
      return fromBits(m_bits & ~other.m_bits);
    }

    [[nodiscard]] constexpr ViewMask operator|(const ViewMask other) const
    {
      return fromBits(m_bits | other.m_bits);
    }

    constexpr ViewMask& operator|=(const ViewMask other)
    {
      m_bits |= other.m_bits;

      return *this;
    }

    constexpr bool operator==(const ViewMask& other) const = default;

  private:
    uint32_t m_bits = ~0u;
  };

  // The light mask that casters are tested against: the live views it names, since the slots no view holds are in every
  // mask made with without() and would make hidden casters share a view with the light. The default mask is kept.
  [[nodiscard]] constexpr ViewMask shadowMaskOf(const ViewMask light,
                                                const ViewMask liveViews)
  {
    return light == ViewMask::all() ? light : ViewMask::fromBits(light.getBits() & liveViews.getBits());
  }

  // As shadowMaskOf, for the ray tracer's light classes: none for a light that lights no rendered view, which takes none
  [[nodiscard]] constexpr std::optional<ViewMask> tracedShadowMask(const ViewMask light,
                                                                   const ViewMask liveViews,
                                                                   const ViewMask renderedViews)
  {
    if (!light.includes(renderedViews))
    {
      return std::nullopt;
    }

    return shadowMaskOf(light, liveViews);
  }

  // Whether a caster drawn in the caster's views shadows a light that lights the light's: when the two share a view.
  // A light that keeps the default mask is shadowed by every caster, so that an object left out of a view still casts
  // there.
  [[nodiscard]] constexpr bool shadowsLight(const ViewMask caster,
                                            const ViewMask light)
  {
    return light == ViewMask::all() || caster.includes(light);
  }

  // shadowsLight for the object of a draw slot; casterViewMasks is only read for a light that leaves a view out
  [[nodiscard]] constexpr bool slotShadowsLight(const std::span<const ViewMask> casterViewMasks,
                                                const size_t slot,
                                                const ViewMask light)
  {
    return light == ViewMask::all() || shadowsLight(casterViewMasks[slot], light);
  }

  // Whether a volume surface is drawn into a light's shadow maps
  [[nodiscard]] constexpr bool volumeShadowsLight(const bool castsShadows,
                                                  const ViewMask surface,
                                                  const ViewMask light)
  {
    return castsShadows && shadowsLight(surface, light);
  }

  // The lowest slot no live view uses (usedSlots holds one bit per used slot), or nullopt when all 32 are taken
  [[nodiscard]] constexpr std::optional<uint32_t> chooseViewSlot(const uint32_t usedSlots)
  {
    if (usedSlots == ~0u)
    {
      return std::nullopt;
    }

    return static_cast<uint32_t>(std::countr_one(usedSlots));
  }

} // namespace vke

#endif //VKE_VIEWMASK_H
