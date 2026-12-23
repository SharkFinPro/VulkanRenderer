// Headless checks of the 2D renderer's run building: shapes are drawn in call order, neighbors of one kind with one
// call. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer2D/Draw2DRuns.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>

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

  void checkEmptyFrame()
  {
    const std::vector<vke::Draw2DRun> runs;

    check(runs.empty(), "a frame with no shape has no run");
  }

  void checkOneKindIsOneRun()
  {
    std::vector<vke::Draw2DRun> runs;

    for (int i = 0; i < 1000; ++i)
    {
      vke::appendShape2D(runs, vke::Shape2D::rect);
    }

    check(runs.size() == 1, "1000 shapes of one kind are one run");
    check(runs.size() == 1 && runs[0].first == 0 && runs[0].count == 1000, "the run covers every instance");
  }

  void checkCallOrder()
  {
    using enum vke::Shape2D;

    const std::vector<vke::Shape2D> calls { rect, rect, ellipse, rect, triangle, triangle, glyph, ellipse };
    std::vector<vke::Draw2DRun> runs;

    for (const vke::Shape2D kind : calls)
    {
      vke::appendShape2D(runs, kind);
    }

    check(runs.size() == 6, "only neighbors of one kind join");

    size_t instance = 0;

    for (const vke::Draw2DRun& run : runs)
    {
      check(run.first == instance, "runs are contiguous and in call order");

      for (uint32_t i = 0; i < run.count && instance < calls.size(); ++i, ++instance)
      {
        check(calls[instance] == run.kind, "a run holds the kind of the calls it covers");
      }
    }

    check(instance == calls.size(), "every shape is in a run");
  }

  void checkAlternatingKinds()
  {
    std::vector<vke::Draw2DRun> runs;

    for (int i = 0; i < 10; ++i)
    {
      vke::appendShape2D(runs, i % 2 == 0 ? vke::Shape2D::rect : vke::Shape2D::ellipse);
    }

    check(runs.size() == 10, "alternating kinds do not join");
  }

  void checkFonts()
  {
    // Stand-ins for the asset manager's fonts, one object per face and size
    const auto roboto12 = std::make_shared<int>(12);
    const auto roboto40 = std::make_shared<int>(40);
    const auto serif12 = std::make_shared<int>(12);
    std::vector<std::shared_ptr<int>> fonts;
    std::vector<vke::Draw2DRun> runs;

    for (const auto& font : { roboto12, roboto12, roboto40, serif12, roboto12 })
    {
      vke::appendShape2D(runs, vke::Shape2D::glyph, vke::internFont2D(fonts, font));
    }

    check(fonts.size() == 3, "each font is held once");
    check(runs.size() == 4, "glyph runs split by size and by face");
    check(runs.size() == 4 && runs[0].count == 2, "one font's neighboring glyphs share a run");
    check(runs.size() == 4 && fonts[runs[0].font] == roboto12 && fonts[runs[1].font] == roboto40 &&
          fonts[runs[2].font] == serif12 && fonts[runs[3].font] == roboto12, "each run names its own font");
  }

} // namespace

int main()
{
  checkEmptyFrame();
  checkOneKindIsOneRun();
  checkCallOrder();
  checkAlternatingKinds();
  checkFonts();

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return EXIT_FAILURE;
  }

  std::cout << g_checks << " checks passed\n";
  return EXIT_SUCCESS;
}
