// Headless checks of deferred shading: the world position rebuilt from a G-buffer depth value
// (shaders/common/DeferredPosition.glsl with renderingManager/Deferred.h) against 32 bit float and 24 bit depth, which
// neighbor an unmarked pixel is lit as (shaders/common/DeferredNeighbor.glsl), both compiled as C++, and which views
// hold a G-buffer. No engine, no GPU: ctest runs this.
#include "components/renderingManager/Deferred.h"
#include "components/renderingManager/PostProcess.h"
#include "components/renderingManager/Temporal.h"
#include "components/renderingManager/ViewRules.h"
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

// The lighting pass's includes
namespace shader {
  using namespace glm;

#include "shaders/common/DeferredNeighbor.glsl"
#include "shaders/common/DeferredPosition.glsl"
} // namespace shader

namespace {

  using vke::PostDebugView;
  using vke::ViewShading;

  int g_checks = 0;
  int g_failures = 0;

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

  constexpr uint32_t s_width = 1920;
  constexpr uint32_t s_height = 1080;

  // The camera of a view as the renderer builds it: -y is down, and Vulkan's clip space y
  struct Camera {
    glm::mat4 view;
    glm::mat4 projection;
  };

  Camera makeCamera(const float nearPlane,
                    const float farPlane,
                    const glm::vec2 jitter)
  {
    glm::mat4 projection = glm::perspective(glm::radians(45.0f), static_cast<float>(s_width) / s_height, nearPlane,
                                            farPlane);
    projection[1][1] *= -1.0f;

    return { glm::lookAt(glm::vec3(37.0f, -12.0f, 58.0f), glm::vec3(-3.0f, 2.0f, 9.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
             vke::jitterProjection(projection, jitter, s_width, s_height) };
  }

  // What a depth attachment holds of a depth value and a shader reads back
  float storedDepth(const double depth,
                    const bool unorm24)
  {
    constexpr double steps = 16777215.0;

    return static_cast<float>(unorm24 ? std::round(depth * steps) / steps : depth);
  }

  // The world point seen through a pixel's center at a view depth, in double precision
  glm::dvec3 worldPoint(const Camera& camera,
                        const glm::dvec2 pixel,
                        const double viewDepth)
  {
    const glm::dmat4 p(camera.projection);
    const glm::dvec2 ndc = pixel / glm::dvec2(s_width, s_height) * 2.0 - 1.0;
    const glm::dvec4 position((ndc.x + p[2][0]) * viewDepth / p[0][0], (ndc.y + p[2][1]) * viewDepth / p[1][1],
                              -viewDepth, 1.0);

    return glm::dvec3(glm::inverse(glm::dmat4(camera.view)) * position);
  }

  // What the rebuilt position may be off by: the rounding of the stored depth, half a step of 2^-24, which moves the
  // view depth by d * d * (far - near) / (near * far) per unit, and float rounding of a few steps of the coordinates
  double allowedError(const double viewDepth,
                      const double nearPlane,
                      const double farPlane)
  {
    constexpr double step = 1.0 / 16777216.0;
    const double fromDepth = viewDepth * viewDepth * (farPlane - nearPlane) / (nearPlane * farPlane) * step;

    // Along the ray, so longer than the depth step by up to a factor of 1.4 at the corners
    return 1.4 * fromDepth + 8.0 * step * (viewDepth + 70.0);
  }

  // The worst error of the positions rebuilt over the whole view from near to far, as a share of what is allowed
  double worstShare(const float nearPlane,
                    const float farPlane,
                    const bool unorm24,
                    const glm::vec2 jitter)
  {
    const Camera camera = makeCamera(nearPlane, farPlane, jitter);
    const vke::DeferredLightingPush push =
      vke::makeDeferredLightingPush(camera.projection, camera.view, s_width, s_height);
    // The depth terms as the float matrix holds them, which the rasterizer encodes with
    const double scale = camera.projection[2][2];
    const double offset = camera.projection[3][2];
    double worst = 0.0;

    constexpr int depths = 400;

    for (int i = 0; i < depths; ++i)
    {
      const double viewDepth = nearPlane * std::pow(farPlane / nearPlane, (i + 0.5) / depths);

      for (int j = 0; j < 64; ++j)
      {
        const glm::vec2 pixel(0.5f + static_cast<float>((j % 8) * (s_width - 1) / 7),
                              0.5f + static_cast<float>((j / 8) * (s_height - 1) / 7));
        const float depth = storedDepth(offset / viewDepth - scale, unorm24);
        const glm::vec3 rebuilt = shader::deferredPosition(pixel, depth, push.toWorld, push.depthAndScale);
        const double error = glm::length(glm::dvec3(rebuilt) - worldPoint(camera, glm::dvec2(pixel), viewDepth));

        worst = std::max(worst, error / allowedError(viewDepth, nearPlane, farPlane));
      }
    }

    return worst;
  }

  // The largest error at one view depth, in world units
  double errorAt(const double viewDepth,
                 const bool unorm24)
  {
    const Camera camera = makeCamera(0.1f, 1000.0f, {});
    const vke::DeferredLightingPush push =
      vke::makeDeferredLightingPush(camera.projection, camera.view, s_width, s_height);
    double worst = 0.0;

    for (int j = 0; j < 1000; ++j)
    {
      // Depths spread around the one asked, so the rounding takes every value
      const double d = viewDepth * (1.0 + 1e-5 * j);
      const glm::vec2 pixel(0.5f + static_cast<float>(j % s_width), 0.5f + static_cast<float>(j % s_height));
      const float depth = storedDepth(static_cast<double>(camera.projection[3][2]) / d - camera.projection[2][2],
                                      unorm24);
      const glm::vec3 rebuilt = shader::deferredPosition(pixel, depth, push.toWorld, push.depthAndScale);

      worst = std::max(worst, glm::length(glm::dvec3(rebuilt) - worldPoint(camera, glm::dvec2(pixel), d)));
    }

    return worst;
  }

  void testPositions()
  {
    for (const bool unorm24 : { false, true })
    {
      const std::string format = unorm24 ? "24 bit" : "32 bit float";

      for (const auto& [nearPlane, farPlane] : { std::pair { 0.1f, 1000.0f }, std::pair { 0.01f, 100.0f },
                                                 std::pair { 1.0f, 10000.0f } })
      {
        for (const glm::vec2 jitter : { glm::vec2(0.0f), glm::vec2(0.4f, -0.3f) })
        {
          const double share = worstShare(nearPlane, farPlane, unorm24, jitter);

          check(share <= 1.0, "positions from " + format + " depth, near " + std::to_string(nearPlane) + ": "
                                + std::to_string(share) + " of the allowed error");
        }
      }

      std::cout << format << " depth, near 0.1 and far 1000, error at view depth";

      for (const double viewDepth : { 0.15, 1.0, 10.0, 100.0, 999.0 })
      {
        std::cout << ' ' << viewDepth << ": " << errorAt(viewDepth, unorm24) << ',';
      }

      std::cout << " world units\n";
    }

    // Against the vertex pipeline's own float arithmetic, which forward shading's positions are free of
    check(errorAt(1.0, false) < 2e-5 && errorAt(10.0, false) < 1e-4 && errorAt(100.0, false) < 5e-3,
          "positions near the camera are exact to a few float steps");
  }

  void testNeighborOffsets()
  {
    std::array<int, 9> taken {};

    for (int i = 0; i < shader::deferredNeighborCount; ++i)
    {
      const glm::ivec2 offset = shader::deferredNeighborOffset(i);

      check(std::abs(offset.x) <= 1 && std::abs(offset.y) <= 1, "a neighbor is within one pixel");
      check((std::abs(offset.x) + std::abs(offset.y) == 1) == (i < shader::deferredEdgeNeighborCount),
            "the edge neighbors come first, then the diagonal ones");
      ++taken[static_cast<std::size_t>((offset.y + 1) * 3 + offset.x + 1)];
    }

    check(taken == std::array<int, 9> { 1, 1, 1, 1, 0, 1, 1, 1, 1 }, "every neighbor once, and not the pixel");
  }

  int neighborOf(const float ownDepth,
                 std::array<float, 8> depths)
  {
    return shader::deferredNeighbor(ownDepth, depths.data());
  }

  void testNeighborChoice()
  {
    check(neighborOf(0.5f, {}) == -1, "no marked neighbor gives none");
    check(neighborOf(0.5f, { 0.4f, 0.5f, 0.3f, 0.2f, 0.1f, 0.5f, 0.4f, 0.3f }) == -1,
          "none that is not farther than the pixel");
    check(neighborOf(0.5f, { 0.0f, 0.0f, 0.9f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }) == 2, "the one farther neighbor");
    check(neighborOf(0.5f, { 0.9f, 0.7f, 0.8f, 0.4f, 0.0f, 0.0f, 0.0f, 0.0f }) == 1, "the nearest of the farther");
    check(neighborOf(0.5f, { 0.0f, 0.9f, 0.0f, 0.0f, 0.6f, 0.0f, 0.0f, 0.0f }) == 1,
          "an edge neighbor before a nearer diagonal one");
    check(neighborOf(0.5f, { 0.4f, 0.0f, 0.0f, 0.0f, 0.8f, 0.6f, 0.7f, 0.0f }) == 5,
          "with no farther edge neighbor, the nearest diagonal one");
    check(neighborOf(0.5f, { 0.0f, 0.7f, 0.7f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }) == 1, "the earlier of equals");
  }

  void testShading()
  {
    check(vke::isValidViewShading(ViewShading::forward) && vke::isValidViewShading(ViewShading::deferred)
            && !vke::isValidViewShading(static_cast<ViewShading>(2)),
          "forward and deferred are the shadings");
    check(vke::effectiveShading(ViewShading::deferred, false) == ViewShading::deferred
            && vke::effectiveShading(ViewShading::deferred, true) == ViewShading::forward
            && vke::effectiveShading(ViewShading::forward, false) == ViewShading::forward
            && vke::effectiveShading(ViewShading::forward, true) == ViewShading::forward,
          "a ray traced view is shaded forward");

    vke::PostProcessSettings settings;

    check(vke::gbufferWanted(settings, ViewShading::deferred) && vke::velocityWanted(settings, ViewShading::deferred),
          "a deferred view wants the G-buffer, so velocity and depth too");
    check(!vke::gbufferWanted(settings, ViewShading::forward) && !vke::velocityWanted(settings, ViewShading::forward),
          "a forward view wants neither");

    for (const PostDebugView view : { PostDebugView::velocity, PostDebugView::lightTiles,
                                      PostDebugView::gbufferNormal })
    {
      settings.debugView = view;
      check(vke::gbufferWanted(settings, ViewShading::deferred), "a debug view keeps a deferred view's G-buffer");
    }
  }

  // The shader's push block holds DeferredLightingPush's fields, in its order and at its offsets
  void testPushBlock()
  {
    std::ifstream file(VKE_DEFERRED_LIGHTING_FRAG);
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string shader = buffer.str();

    std::size_t place = shader.find("layout(push_constant)");

    for (const char* field : { "mat4 toWorld;", "vec4 depthAndScale;" })
    {
      place = place == std::string::npos ? place : shader.find(field, place);
      check(place != std::string::npos, std::string("DeferredLighting.frag's push block has, in order, ") + field);
    }

    check(offsetof(vke::DeferredLightingPush, toWorld) == 0
            && offsetof(vke::DeferredLightingPush, depthAndScale) == 64
            && sizeof(vke::DeferredLightingPush) == 80,
          "and DeferredLightingPush places them so, within the 128 bytes every device has");
  }

} // namespace

int main()
{
  testPositions();
  testNeighborOffsets();
  testNeighborChoice();
  testShading();
  testPushBlock();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
