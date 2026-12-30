#include "Utf8.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

namespace vke {

  namespace {

    // The well-formed byte sequences of the Unicode standard. The narrower second-byte ranges are what rule out
    // overlong forms, surrogates and values above U+10FFFF.
    struct Utf8Sequence {
      uint8_t leadMin, leadMax;
      uint8_t secondMin, secondMax;
      uint8_t length;
    };

    constexpr std::array<Utf8Sequence, 8> utf8Sequences {{
      { 0xC2, 0xDF, 0x80, 0xBF, 2 },
      { 0xE0, 0xE0, 0xA0, 0xBF, 3 },
      { 0xE1, 0xEC, 0x80, 0xBF, 3 },
      { 0xED, 0xED, 0x80, 0x9F, 3 },
      { 0xEE, 0xEF, 0x80, 0xBF, 3 },
      { 0xF0, 0xF0, 0x90, 0xBF, 4 },
      { 0xF1, 0xF3, 0x80, 0xBF, 4 },
      { 0xF4, 0xF4, 0x80, 0x8F, 4 }
    }};

    // Decodes the character starting at index, which it moves past the bytes it used. Nothing if they are ill-formed.
    std::optional<uint32_t> decodeCharacter(const std::string_view bytes, size_t& index)
    {
      const auto lead = static_cast<uint8_t>(bytes[index++]);

      if (lead <= 0x7F)
      {
        return lead;
      }

      const auto sequence = std::ranges::find_if(utf8Sequences, [lead](const Utf8Sequence& candidate) {
        return lead >= candidate.leadMin && lead <= candidate.leadMax;
      });

      if (sequence == utf8Sequences.end())
      {
        return std::nullopt;
      }

      uint32_t codepoint = lead & (0x7Fu >> sequence->length);
      uint8_t minimum = sequence->secondMin;
      uint8_t maximum = sequence->secondMax;

      for (uint8_t i = 1; i < sequence->length; ++i)
      {
        if (index >= bytes.size())
        {
          return std::nullopt;
        }

        const auto byte = static_cast<uint8_t>(bytes[index]);

        if (byte < minimum || byte > maximum)
        {
          return std::nullopt;
        }

        codepoint = (codepoint << 6) | (byte & 0x3Fu);
        minimum = 0x80;
        maximum = 0xBF;
        ++index;
      }

      return codepoint;
    }

  } // namespace

  std::vector<uint32_t> decodeUTF8(const std::string_view utf8String)
  {
    std::vector<uint32_t> codepoints;
    codepoints.reserve(utf8String.size());

    size_t index = 0;

    while (index < utf8String.size())
    {
      codepoints.push_back(decodeCharacter(utf8String, index).value_or(replacementCharacter));
    }

    return codepoints;
  }

  bool isValidUTF8(const std::string_view bytes)
  {
    for (size_t index = 0; index < bytes.size();)
    {
      if (!decodeCharacter(bytes, index))
      {
        return false;
      }
    }

    return true;
  }

} // vke
