// Headless checks of the swapchain format choice. No engine, no GPU: ctest runs this.
#include "source/components/window/SurfaceFormat.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using F = vk::Format;
  using Cs = vk::ColorSpaceKHR;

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

  vk::SurfaceFormatKHR entry(const F format,
                             const Cs colorSpace = Cs::eSrgbNonlinear)
  {
    return { .format = format, .colorSpace = colorSpace };
  }

  void checkChoice(const std::vector<vk::SurfaceFormatKHR>& available,
                   const vk::SurfaceFormatKHR expected,
                   const char* name)
  {
    check(vke::chooseSurfaceFormat(available) == expected, name);
  }

  void checkTypicalSurfaces()
  {
    checkChoice({ entry(F::eB8G8R8A8Unorm), entry(F::eB8G8R8A8Srgb), entry(F::eR8G8B8A8Unorm),
                  entry(F::eR8G8B8A8Srgb), entry(F::eA2B10G10R10UnormPack32) },
                entry(F::eR8G8B8A8Unorm), "NVIDIA/AMD: RGBA UNORM wherever it is listed");

    checkChoice({ entry(F::eB8G8R8A8Unorm), entry(F::eB8G8R8A8Srgb) },
                entry(F::eB8G8R8A8Unorm), "Intel: BGRA UNORM");

    checkChoice({ entry(F::eB8G8R8A8Srgb), entry(F::eB8G8R8A8Unorm) },
                entry(F::eB8G8R8A8Unorm), "Mesa X11: BGRA UNORM, not the sRGB entry listed first");

    checkChoice({ entry(F::eB8G8R8A8Srgb), entry(F::eB8G8R8A8Unorm), entry(F::eR8G8B8A8Srgb),
                  entry(F::eR8G8B8A8Unorm), entry(F::eA8B8G8R8SrgbPack32), entry(F::eA8B8G8R8UnormPack32) },
                entry(F::eR8G8B8A8Unorm), "lavapipe: RGBA UNORM");

    checkChoice({ entry(F::eB8G8R8A8Srgb), entry(F::eA8B8G8R8UnormPack32) },
                entry(F::eA8B8G8R8UnormPack32), "the packed 8-bit UNORM layout beats sRGB");

    checkChoice({ entry(F::eA8B8G8R8UnormPack32), entry(F::eB8G8R8A8Unorm) },
                entry(F::eB8G8R8A8Unorm), "BGRA comes before the packed layout");
  }

  void checkColorSpaces()
  {
    checkChoice({ entry(F::eR8G8B8A8Unorm, Cs::eHdr10St2084EXT), entry(F::eB8G8R8A8Unorm, Cs::eDisplayP3NonlinearEXT),
                  entry(F::eB8G8R8A8Srgb), entry(F::eB8G8R8A8Unorm) },
                entry(F::eB8G8R8A8Unorm), "UNORM entries with another color space are passed over");

    checkChoice({ entry(F::eA2B10G10R10UnormPack32, Cs::eHdr10St2084EXT),
                  entry(F::eR8G8B8A8Unorm, Cs::eHdr10St2084EXT) },
                entry(F::eA2B10G10R10UnormPack32, Cs::eHdr10St2084EXT), "only HDR color spaces: the first entry");
  }

  void checkFallbacks()
  {
    checkChoice({ entry(F::eB8G8R8A8Srgb), entry(F::eR8G8B8A8Srgb) },
                entry(F::eB8G8R8A8Srgb), "only sRGB: the first entry");

    checkChoice({ entry(F::eUndefined) }, entry(F::eR8G8B8A8Unorm), "a lone UNDEFINED allows any format");

    bool threw = false;

    try
    {
      static_cast<void>(vke::chooseSurfaceFormat({}));
    }
    catch (const std::runtime_error&)
    {
      threw = true;
    }

    check(threw, "an empty list throws");
  }

  void checkPredicate()
  {
    check(vke::showsDisplayColorsUnchanged(entry(F::eR8G8B8A8Unorm)), "RGBA UNORM shows colors unchanged");
    check(vke::showsDisplayColorsUnchanged(entry(F::eB8G8R8A8Unorm)), "BGRA UNORM shows colors unchanged");
    check(vke::showsDisplayColorsUnchanged(entry(F::eA8B8G8R8UnormPack32)), "packed UNORM shows colors unchanged");
    check(!vke::showsDisplayColorsUnchanged(entry(F::eB8G8R8A8Srgb)), "an sRGB format encodes colors again");
    check(!vke::showsDisplayColorsUnchanged(entry(F::eR8G8B8A8Unorm, Cs::eHdr10St2084EXT)),
          "an HDR color space reads colors differently");
  }

  // The choice only matters if the swapchain asks for it
  void checkWiring()
  {
    std::ifstream file(VKE_SWAPCHAIN_CPP);
    const std::string source{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };

    check(source.find("chooseSurfaceFormat(swapChainSupport.formats)") != std::string::npos,
          "SwapChain.cpp chooses with chooseSurfaceFormat");
    check(!source.empty() && source.find("chooseSwapSurfaceFormat") == std::string::npos,
          "SwapChain.cpp keeps no choice of its own");
  }

} // namespace

int main()
{
  checkTypicalSurfaces();
  checkColorSpaces();
  checkFallbacks();
  checkPredicate();
  checkWiring();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
