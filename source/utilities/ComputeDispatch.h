#ifndef VKE_COMPUTEDISPATCH_H
#define VKE_COMPUTEDISPATCH_H

#include <cstdint>

namespace vke {

  // Workgroups needed to cover itemCount items, rounding up; groupSize must be positive. Shaders
  // bounds-check the surplus invocations.
  [[nodiscard]] constexpr uint32_t dispatchGroupCount(const uint32_t itemCount,
                                                      const uint32_t groupSize)
  {
    return itemCount / groupSize + (itemCount % groupSize != 0 ? 1U : 0U);
  }

} // namespace vke

#endif // VKE_COMPUTEDISPATCH_H
