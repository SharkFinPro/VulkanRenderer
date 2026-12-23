// Headless checks of decodeUTF8 and findGlyph. No engine, no GPU: ctest runs this. Every input is decoded from a heap
// buffer of exactly its size, so AddressSanitizer sees a read past the end.
#include "source/components/assets/fonts/Utf8.h"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  constexpr uint32_t bad = 0xFFFD;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  std::vector<uint32_t> decodeExact(const std::string_view text)
  {
    const auto buffer = std::make_unique<char[]>(text.size());

    if (!text.empty())
    {
      std::memcpy(buffer.get(), text.data(), text.size());
    }

    return vke::decodeUTF8(std::string_view(buffer.get(), text.size()));
  }

  struct Case {
    const char* name;
    std::string_view input;
    std::vector<uint32_t> expected;
  };

  void run(const std::vector<Case>& cases)
  {
    for (const auto& [name, input, expected] : cases)
    {
      check(decodeExact(input) == expected, name);
    }
  }

  void checkValid()
  {
    using namespace std::string_view_literals;

    run({
      { "empty", ""sv, {} },
      { "ascii", "Hi!"sv, { 'H', 'i', '!' } },
      { "embedded NUL", "a\0b"sv, { 'a', 0, 'b' } },
      { "two bytes", "\xC2\x80\xDF\xBF"sv, { 0x80, 0x7FF } },
      { "three bytes", "\xE0\xA0\x80\xE2\x82\xAC\xED\x9F\xBF"sv, { 0x800, 0x20AC, 0xD7FF } },
      { "around the surrogates", "\xEE\x80\x80\xEF\xBF\xBF"sv, { 0xE000, 0xFFFF } },
      { "four bytes", "\xF0\x90\x80\x80\xF0\x9F\x98\x80\xF4\x8F\xBF\xBF"sv, { 0x10000, 0x1F600, 0x10FFFF } },
      { "a real replacement character", "\xEF\xBF\xBD"sv, { bad } }
    });
  }

  void checkTruncated()
  {
    using namespace std::string_view_literals;

    run({
      { "lone two byte lead", "\xC3"sv, { bad } },
      { "lone three byte lead", "\xE2"sv, { bad } },
      { "three byte with one continuation", "\xE2\x82"sv, { bad } },
      { "lone four byte lead", "\xF0"sv, { bad } },
      { "four byte with one continuation", "\xF0\x9F"sv, { bad } },
      { "four byte with two continuations", "\xF0\x9F\x98"sv, { bad } },
      { "truncated after text", "ok\xF0\x9F\x98"sv, { 'o', 'k', bad } },
      { "two byte lead before ascii", "\xC3("sv, { bad, '(' } },
      { "three byte cut by ascii", "\xE2\x82z"sv, { bad, 'z' } },
      { "three byte cut by a lead", "\xE2\xC2\xA9"sv, { bad, 0xA9 } },
      { "four byte cut by a lead", "\xF0\x9F\x98\xE2\x82\xAC"sv, { bad, 0x20AC } }
    });
  }

  void checkMalformed()
  {
    using namespace std::string_view_literals;

    run({
      { "stray continuation", "a\x80z"sv, { 'a', bad, 'z' } },
      { "stray continuations", "\x80\xBF"sv, { bad, bad } },
      { "overlong two bytes", "\xC0\xAF\xC1\xBF"sv, { bad, bad, bad, bad } },
      { "overlong three bytes", "\xE0\x80\xAF"sv, { bad, bad, bad } },
      { "overlong four bytes", "\xF0\x80\x80\xAF"sv, { bad, bad, bad, bad } },
      { "high surrogate", "\xED\xA0\x80"sv, { bad, bad, bad } },
      { "low surrogate", "\xED\xBF\xBF"sv, { bad, bad, bad } },
      { "above U+10FFFF", "\xF4\x90\x80\x80"sv, { bad, bad, bad, bad } },
      { "lead above F4", "\xF5\x80\x80\x80"sv, { bad, bad, bad, bad } },
      { "bytes that never occur", "\xF8\xFE\xFF"sv, { bad, bad, bad } },
      // The example of maximal subparts in chapter 3 of the Unicode standard
      { "maximal subparts", "\x61\xF1\x80\x80\xE1\x80\xC2\x62\x80\x63\x80\xBF\x64"sv,
        { 0x61, bad, bad, bad, 0x62, bad, 0x63, bad, bad, 0x64 } }
    });
  }

  void appendEncoded(std::string& text,
                     const uint32_t codepoint)
  {
    if (codepoint < 0x80)
    {
      text += static_cast<char>(codepoint);
      return;
    }

    const int continuations = codepoint < 0x800 ? 1 : codepoint < 0x10000 ? 2 : 3;
    constexpr uint32_t leads[] { 0xC0, 0xE0, 0xF0 };

    text += static_cast<char>(leads[continuations - 1] | (codepoint >> (6 * continuations)));

    for (int i = continuations - 1; i >= 0; --i)
    {
      text += static_cast<char>(0x80 | ((codepoint >> (6 * i)) & 0x3F));
    }
  }

  void checkEveryScalarValue()
  {
    std::string text;
    std::vector<uint32_t> expected;

    for (uint32_t codepoint = 0; codepoint <= 0x10FFFF; ++codepoint)
    {
      if (codepoint < 0xD800 || codepoint > 0xDFFF)
      {
        appendEncoded(text, codepoint);
        expected.push_back(codepoint);
      }
    }

    check(decodeExact(text) == expected, "every scalar value round trips");
  }

  bool isScalarValue(const uint32_t codepoint)
  {
    return codepoint <= 0x10FFFF && (codepoint < 0xD800 || codepoint > 0xDFFF);
  }

  bool decodesSanely(const std::string_view input)
  {
    const auto codepoints = decodeExact(input);

    if (codepoints.size() > input.size())
    {
      return false;
    }

    for (const uint32_t codepoint : codepoints)
    {
      if (!isScalarValue(codepoint))
      {
        return false;
      }
    }

    return true;
  }

  void checkRandom()
  {
    std::mt19937 random(20240611);
    int failures = 0;

    for (int i = 0; i < 100'000; ++i)
    {
      std::string input(random() % 16, '\0');

      for (char& byte : input)
      {
        // Three in four have the high bit set, so that sequences get far before they fail
        byte = static_cast<char>(random() % 4 == 0 ? random() % 0x80 : 0x80 + random() % 0x80);
      }

      failures += decodesSanely(input) ? 0 : 1;
    }

    check(failures == 0, "random strings decode to scalar values, at most one per byte");
  }

  void checkGlyphFallback()
  {
    std::unordered_map<uint32_t, int> glyphs { { '?', 1 } };

    check(vke::findGlyph(glyphs, bad)->second == 1, "a font without U+FFFD draws '?'");
    check(vke::findGlyph(glyphs, 'x') == glyphs.end(), "other missing glyphs stay missing");

    glyphs.emplace(bad, 2);
    check(vke::findGlyph(glyphs, bad)->second == 2, "a font with U+FFFD draws it");

    glyphs.clear();
    check(vke::findGlyph(glyphs, bad) == glyphs.end(), "a font with neither draws nothing");
  }

} // namespace

int main()
{
  checkValid();
  checkTruncated();
  checkMalformed();
  checkEveryScalarValue();
  checkRandom();
  checkGlyphFallback();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
