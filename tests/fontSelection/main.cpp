// Headless checks of FontSelection, which holds Renderer2D's text font. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer2D/FontSelection.h"
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  struct FakeFont {
    std::string name;
    uint32_t size;
  };

  int g_lookups = 0;

  // Like AssetManager::getFont: an unregistered name throws, and here so does a size nothing could load.
  std::shared_ptr<FakeFont> lookup(const std::string& name, const uint32_t size)
  {
    ++g_lookups;

    if (name != "roboto" && name != "a font with a name past the small string buffer")
    {
      throw std::runtime_error("Font not found: " + name);
    }

    if (size > 1000)
    {
      throw std::runtime_error("Failed to load the font");
    }

    return std::make_shared<FakeFont>(FakeFont { name, size });
  }

  template<typename Error, typename Call>
  bool throws(Call&& call)
  {
    try
    {
      call();
    }
    catch (const Error&)
    {
      return true;
    }
    catch (...)
    {
      return false;
    }

    return false;
  }

  bool holds(const vke::FontSelection<FakeFont>& selection,
             const std::string& name,
             const uint32_t size)
  {
    const auto& font = *selection.require("check");

    return selection.name() == name && selection.size() == size && font.name == name && font.size == size;
  }

  void checkNoFont()
  {
    vke::FontSelection<FakeFont> selection;

    std::string message;

    try
    {
      static_cast<void>(selection.require("Renderer2D::text"));
    }
    catch (const std::logic_error& error)
    {
      message = error.what();
    }

    check(message.find("Renderer2D::text") != std::string::npos && message.find("textFont") != std::string::npos,
          "text before textFont throws, naming the function and textFont");
  }

  void checkSizeBeforeFont()
  {
    vke::FontSelection<FakeFont> selection;
    g_lookups = 0;

    selection.resize(25, lookup);

    check(g_lookups == 0 && selection.size() == 25, "a size before any font is stored without a lookup");
    check(throws<std::logic_error>([&] { static_cast<void>(selection.require("check")); }),
          "a size alone selects no font");

    selection.select("roboto", selection.size(), lookup);

    check(holds(selection, "roboto", 25), "the stored size applies to the chosen font");
  }

  void checkFailedCallsKeepTheSelection()
  {
    vke::FontSelection<FakeFont> selection;
    selection.select("roboto", 20, lookup);

    check(throws<std::runtime_error>([&] { selection.select("missing", 20, lookup); }), "an unknown name throws");
    check(holds(selection, "roboto", 20), "a failed name keeps the selection");

    check(throws<std::runtime_error>([&] { selection.select("missing", 30, lookup); }), "an unknown name and size");
    check(holds(selection, "roboto", 20), "a failed name keeps the size too");

    check(throws<std::runtime_error>([&] { selection.resize(5000, lookup); }), "a size that cannot load throws");
    check(holds(selection, "roboto", 20), "a failed size keeps the selection");

    g_lookups = 0;

    check(throws<std::invalid_argument>([&] { selection.resize(0, lookup); }), "textSize refuses 0");
    check(throws<std::invalid_argument>([&] { selection.select("roboto", 0, lookup); }), "textFont refuses 0");
    check(g_lookups == 0 && holds(selection, "roboto", 20), "0 is refused before the lookup");
  }

  void checkSuccessfulCalls()
  {
    vke::FontSelection<FakeFont> selection;
    check(selection.size() == 12, "the size starts at 12");
    check(throws<std::invalid_argument>([&] { selection.resize(0, lookup); }) && selection.size() == 12,
          "0 is refused before any font too");

    selection.select("a font with a name past the small string buffer", 12, lookup);
    check(holds(selection, "a font with a name past the small string buffer", 12), "a long name is selected");

    selection.select("roboto", 40, lookup);
    check(holds(selection, "roboto", 40), "another font replaces it");

    selection.resize(41, lookup);
    check(holds(selection, "roboto", 41), "a new size looks the font up again");
  }

} // namespace

int main()
{
  checkNoFont();
  checkSizeBeforeFont();
  checkFailedCallsKeepTheSelection();
  checkSuccessfulCalls();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
