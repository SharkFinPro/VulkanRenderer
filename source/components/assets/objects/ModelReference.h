#ifndef VKE_MODEL_REFERENCE_H
#define VKE_MODEL_REFERENCE_H

#include <optional>
#include <string>
#include <string_view>

namespace vke {

  // The relative path a percent-encoded file reference of a model stands for, decoded once, with malformed escapes left
  // as they are. Nothing when there is nothing to decode, or the result is not a UTF-8 path that stays in the folder it
  // is relative to. It looks at the name only: links are the caller's to check.
  [[nodiscard]] std::optional<std::string> decodeModelReference(std::string_view reference);

} // namespace vke

#endif //VKE_MODEL_REFERENCE_H
