#include "ModelReference.h"
#include "components/assets/fonts/Utf8.h"
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>

namespace {

  [[nodiscard]] std::string percentDecode(const std::string_view text)
  {
    std::string decoded;
    decoded.reserve(text.size());

    for (size_t i = 0; i < text.size(); i++)
    {
      uint8_t byte = 0;

      if (text[i] == '%' && i + 2 < text.size() &&
          std::from_chars(text.data() + i + 1, text.data() + i + 3, byte, 16).ptr == text.data() + i + 3)
      {
        decoded += static_cast<char>(byte);
        i += 2;
      }
      else
      {
        decoded += text[i];
      }
    }

    return decoded;
  }

  [[nodiscard]] bool staysInFolder(const std::string_view path)
  {
    size_t depth = 0;

    for (size_t start = 0; start < path.size();)
    {
      const size_t end = std::min(path.find_first_of("/\\", start), path.size());
      const std::string_view part = path.substr(start, end - start);
      start = end + 1;

      if (part.empty() || part == ".")
      {
        continue;
      }

      if (part == "..")
      {
        if (depth == 0)
        {
          return false;
        }

        depth--;
      }
      // Windows drops trailing dots and spaces, so any other name made of them may mean "." or ".."
      else if (part.find_first_not_of(". ") == std::string_view::npos)
      {
        return false;
      }
      else
      {
        depth++;
      }
    }

    return true;
  }

} // namespace

namespace vke {

  std::optional<std::string> decodeModelReference(const std::string_view reference)
  {
    std::string decoded = percentDecode(reference);

    // A colon makes a drive, a scheme or an NTFS stream
    if (decoded == reference || decoded.starts_with('/') || decoded.starts_with('\\') ||
        decoded.find_first_of(std::string_view(":\0", 2)) != std::string::npos ||
        !isValidUTF8(decoded) || !staysInFolder(decoded))
    {
      return std::nullopt;
    }

    return decoded;
  }

} // namespace vke
