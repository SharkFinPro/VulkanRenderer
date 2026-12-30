#ifndef VKE_UTF8_H
#define VKE_UTF8_H

#include <cstdint>
#include <string_view>
#include <vector>

namespace vke {

  inline constexpr uint32_t replacementCharacter = 0xFFFD;

  // Every maximal ill-formed subpart, as the Unicode standard defines it, decodes to one replacementCharacter.
  [[nodiscard]] std::vector<uint32_t> decodeUTF8(std::string_view utf8String);

  [[nodiscard]] bool isValidUTF8(std::string_view bytes);

  // A font without U+FFFD still has to show that something was there.
  template<typename GlyphMap>
  [[nodiscard]] auto findGlyph(GlyphMap& glyphs, const uint32_t codepoint)
  {
    const auto it = glyphs.find(codepoint);

    if (it == glyphs.end() && codepoint == replacementCharacter)
    {
      return glyphs.find('?');
    }

    return it;
  }

} // vke

#endif //VKE_UTF8_H
