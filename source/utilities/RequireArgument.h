#ifndef VKE_REQUIREARGUMENT_H
#define VKE_REQUIREARGUMENT_H

#include <stdexcept>
#include <string>

namespace vke {

  // Throws std::invalid_argument naming the call and its argument when pointer is null or an empty std::function. The
  // message is built only then, so a per-frame call pays one branch.
  template <typename Pointer>
  void requireArgument(const Pointer& pointer,
                       const char* function,
                       const char* argument)
  {
    if (!pointer)
    {
      throw std::invalid_argument(std::string(function) + ": " + argument + " must not be null");
    }
  }

} // namespace vke

#endif //VKE_REQUIREARGUMENT_H
