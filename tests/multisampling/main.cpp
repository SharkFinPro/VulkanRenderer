// Headless check of which sample count a multisampling choice means. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/Multisampling.h"
#include <iostream>

namespace {

  using vke::Multisampling;
  using Count = vk::SampleCountFlagBits;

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

  const vk::SampleCountFlags upTo8 = Count::e1 | Count::e2 | Count::e4 | Count::e8;
  const vk::SampleCountFlags upTo4 = Count::e1 | Count::e4;

  void checkAutomatic()
  {
    check(vke::chooseSampleCount(Multisampling::automatic, upTo8, false) == Count::e1,
          "automatic takes one sample while every view is deferred");
    check(vke::chooseSampleCount(Multisampling::automatic, upTo8, true) == Count::e4,
          "automatic takes four samples once a view shades forward");
    check(vke::chooseSampleCount(Multisampling::automatic, Count::e1 | Count::e2, true) == Count::e2,
          "automatic falls to two on a device without four");
  }

  void checkExplicit()
  {
    for (const bool forward : { false, true })
    {
      check(vke::chooseSampleCount(Multisampling::off, upTo8, forward) == Count::e1, "off is one sample");
      check(vke::chooseSampleCount(Multisampling::x2, upTo8, forward) == Count::e2, "2 is two samples");
      check(vke::chooseSampleCount(Multisampling::x4, upTo8, forward) == Count::e4, "4 is four samples");
      check(vke::chooseSampleCount(Multisampling::x8, upTo8, forward) == Count::e8, "8 is eight samples");
    }
  }

  void checkUnsupported()
  {
    check(vke::chooseSampleCount(Multisampling::x8, upTo4, false) == Count::e4,
          "8 falls to the next lower supported count");
    check(vke::chooseSampleCount(Multisampling::x2, upTo4, false) == Count::e1,
          "a missing 2 falls to one, not up to 4");
    check(vke::chooseSampleCount(Multisampling::x4, Count::e1, true) == Count::e1,
          "a device without multisampling takes one sample");
    check(vke::chooseSampleCount(Multisampling::x8, upTo8 | Count::e16, false) == Count::e8,
          "a device with more samples than asked for takes what was asked for");
  }

  void checkValidity()
  {
    check(vke::isValidMultisampling(Multisampling::automatic), "automatic is a choice");
    check(vke::isValidMultisampling(Multisampling::x8), "8 is a choice");
    check(!vke::isValidMultisampling(static_cast<Multisampling>(5)), "a value past the last choice is none");
  }

} // namespace

int main()
{
  checkAutomatic();
  checkExplicit();
  checkUnsupported();
  checkValidity();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
