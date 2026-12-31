// Headless checks of the size a view is rendered at (renderExtent) and of the settings rules. No engine, no GPU: ctest
// runs this.
#include "components/renderingManager/RenderResolution.h"
#include <cmath>
#include <iostream>
#include <limits>

namespace {

  using namespace vke;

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

  bool isExtent(const vk::Extent2D extent,
                const uint32_t width,
                const uint32_t height)
  {
    return extent.width == width && extent.height == height;
  }

  void testScale()
  {
    check(isExtent(renderExtent({ 1280, 720 }, {}), 1280, 720), "the default is the shown size");
    check(isExtent(renderExtent({ 1280, 720 }, { .scale = 0.5f }), 640, 360), "half of each side");
    check(isExtent(renderExtent({ 1281, 721 }, { .scale = 0.5f }), 641, 361), "a half rounds up");
    check(isExtent(renderExtent({ 1001, 999 }, { .scale = 0.25f }), 250, 250), "rounds to the nearest");
    check(isExtent(renderExtent({ 1, 1 }, { .scale = 0.25f }), 1, 1), "at least one pixel");
    check(isExtent(renderExtent({ 3, 10000 }, { .scale = 0.25f }), 1, 2500), "a thin view");
    check(isExtent(renderExtent({ 0, 720 }, { .scale = 0.5f }), 0, 0), "no area");
    check(isExtent(renderExtent({ 1280, 0 }, { .targetHeight = 64 }), 0, 0), "no area with a target height");
  }

  void testTargetHeight()
  {
    check(isExtent(renderExtent({ 1920, 1080 }, { .targetHeight = 720 }), 1280, 720), "the width follows");
    check(isExtent(renderExtent({ 1000, 1080 }, { .targetHeight = 720 }), 667, 720), "the width rounds");
    check(isExtent(renderExtent({ 1920, 1080 }, { .scale = 0.25f, .targetHeight = 720 }), 1280, 720),
          "the scale is ignored");
    check(isExtent(renderExtent({ 800, 600 }, { .targetHeight = 720 }), 800, 600), "never above the shown size");
    check(isExtent(renderExtent({ 800, 720 }, { .targetHeight = 720 }), 800, 720), "the shown height itself");
    check(isExtent(renderExtent({ 2, 4000 }, { .targetHeight = 64 }), 1, 64), "a tall view is one pixel wide");
    check(isExtent(renderExtent({ 16000, 100 }, { .targetHeight = 64 }), 10240, 64), "a wide view");
    check(isExtent(renderExtent({ 5000, 32 }, { .targetHeight = 64 }), 5000, 32), "a view flatter than the target");
  }

  void testStaleImages()
  {
    check(!renderImagesStale({ 1280, 720 }, { 1280, 720 }, {}), "images of the asked size are kept");
    check(renderImagesStale({ 1280, 720 }, { 1280, 720 }, { .scale = 0.5f }), "lowered");
    check(renderImagesStale({ 1280, 720 }, { 640, 360 }, {}), "raised");
    check(renderImagesStale({ 1920, 1080 }, { 1920, 1080 }, { .targetHeight = 720 }), "a target height");
    check(!renderImagesStale({ 800, 600 }, { 800, 600 }, { .targetHeight = 720 }), "a change that changes nothing");
    check(!renderImagesStale({ 0, 0 }, { 1280, 720 }, { .scale = 0.5f }), "a view never shown");
    check(!renderImagesStale({ 1280, 720 }, { 0, 0 }, { .scale = 0.5f }), "no images");
  }

  void testMaxDimension()
  {
    check(isExtent(limitExtent({ 16384, 100 }, 16384), 16384, 100), "the largest side fits");
    check(isExtent(limitExtent({ 20000, 100 }, 16384), 16384, 82), "too wide keeps the aspect ratio");
    check(isExtent(limitExtent({ 100, 20000 }, 16384), 82, 16384), "too tall keeps the aspect ratio");
    check(isExtent(limitExtent({ 4000000000u, 1 }, 16384), 16384, 1), "at least one pixel");
    check(isExtent(renderExtent({ 40000, 40000 }, { .scale = 0.5f }, 16384), 16384, 16384), "after the scale");
    check(isExtent(renderExtent({ 20000, 100 }, { .scale = 0.5f }, 16384), 10000, 50), "the scaled size fits");
    check(!renderImagesStale({ 20000, 100 }, { 16384, 82 }, {}, 16384), "limited images are kept");

    check(framebufferPixels(200.5f, 2.0f) == 401, "rounded down");
    check(framebufferPixels(-1.0f, 1.0f) == 0, "no size below none");
    check(framebufferPixels(std::numeric_limits<float>::max(), 2.0f) == std::numeric_limits<uint32_t>::max(),
          "saturated");
  }

  void testRules()
  {
    check(isValidRenderResolution({}), "the default");
    check(isValidRenderResolution({ .scale = 0.25f }), "the smallest scale");
    check(!isValidRenderResolution({ .scale = 0.2f }), "a scale below the smallest");
    check(!isValidRenderResolution({ .scale = 1.5f }), "a scale above one");
    check(!isValidRenderResolution({ .scale = std::numeric_limits<float>::quiet_NaN() }), "a scale that is no number");
    check(isValidRenderResolution({ .targetHeight = s_minTargetHeight }), "the smallest height");
    check(isValidRenderResolution({ .targetHeight = s_maxTargetHeight }), "the largest height");
    check(!isValidRenderResolution({ .targetHeight = s_minTargetHeight - 1 }), "a height below the smallest");
    check(!isValidRenderResolution({ .targetHeight = s_maxTargetHeight + 1 }), "a height above the largest");
  }

} // namespace

int main()
{
  testScale();
  testTargetHeight();
  testStaleImages();
  testMaxDimension();
  testRules();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
