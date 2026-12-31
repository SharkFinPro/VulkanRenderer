// Headless checks of which lights' shadows matter to the views (ShadowImpact.h). No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/ShadowImpact.h"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

namespace {

  constexpr float infinity = std::numeric_limits<float>::infinity();
  constexpr float notANumber = std::numeric_limits<float>::quiet_NaN();
  constexpr float largest = std::numeric_limits<float>::max();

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

  // A camera looking along direction, as the engine builds its frustum
  vke::CameraView cameraAt(const glm::vec3 position,
                           const glm::vec3 direction)
  {
    glm::mat4 projection = glm::perspective(glm::radians(45.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    projection[1][1] *= -1;
    const glm::mat4 view = glm::lookAt(position, position + direction, glm::vec3(0.0f, 1.0f, 0.0f));

    return { .position = position, .frustum = vke::Frustum::fromViewProjection(projection * view) };
  }

  vke::CameraView forwardCamera()
  {
    return cameraAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
  }

  float pointImpact(const float brightness,
                    const float range,
                    const glm::vec3 position,
                    const std::vector<vke::CameraView>& views)
  {
    const float shadowRange = range > 0.0f ? range : 1000.0f;

    return vke::shadowImpact(brightness, range, { position, shadowRange }, position, views);
  }

  void testOutOfView()
  {
    const std::vector<vke::CameraView> views { forwardCamera() };

    check(pointImpact(5.0f, 8.0f, { 0.0f, 0.0f, -20.0f }, views) == 0.0f, "a light behind the camera scores nothing");
    check(pointImpact(5.0f, 8.0f, { 0.0f, 0.0f, 20.0f }, views) > 0.0f, "a light in view scores");
    check(pointImpact(5.0f, 8.0f, { 18.0f, 0.0f, 20.0f }, views) > 0.0f &&
            pointImpact(5.0f, 1.0f, { 18.0f, 0.0f, 20.0f }, views) == 0.0f,
          "a light off to the side scores while its range reaches into the view");
    check(vke::viewVisibility(views[0].frustum, { { 0.0f, 0.0f, 20.0f }, 1.0f }) == 1.0f,
          "a center in view is fully visible");
  }

  void testAgreesWithFrustum()
  {
    const vke::CameraView view = cameraAt({ 3.0f, 5.0f, -2.0f }, glm::normalize(glm::vec3(0.4f, -0.3f, 1.0f)));
    std::mt19937 random(1234);
    std::uniform_real_distribution<float> place(-80.0f, 80.0f);
    std::uniform_real_distribution<float> size(0.1f, 30.0f);
    bool agrees = true;
    int visible = 0;
    constexpr int spheres = 100000;

    for (int i = 0; i < spheres; ++i)
    {
      const glm::vec3 center(place(random), place(random), place(random));
      const float radius = size(random);
      const float visibility = vke::viewVisibility(view.frustum, { center, radius });

      agrees = agrees && visibility >= 0.0f && visibility <= 1.0f &&
               (visibility > 0.0f) == view.frustum.intersects(center, radius);
      visible += visibility > 0.0f ? 1 : 0;
    }

    check(agrees, "a sphere is visible exactly when the frustum does not reject it");
    check(visible > 1000 && visible < spheres - 1000, "with spheres on both sides");
  }

  struct SpotCase {
    float shadowRange;
    float lightRange;
  };

  // How far the farthest sampled point of the cone's lit and shadowed part is from the sphere's center, over its radius
  float farthestInCone(const float degrees,
                       const SpotCase spot,
                       std::mt19937& random)
  {
    const glm::vec3 apex(2.0f, -3.0f, 4.0f);
    const glm::vec3 axis = glm::normalize(glm::vec3(1.0f, -2.0f, 0.5f));
    const glm::vec3 across = glm::normalize(glm::cross(axis, glm::vec3(0.0f, 0.0f, 1.0f)));
    const glm::vec3 other = glm::cross(axis, across);
    const float halfAngle = glm::radians(degrees);
    const vke::ShadowVolume volume = vke::spotShadowVolume(apex, axis, spot.shadowRange, spot.lightRange, halfAngle);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    float farthest = 0.0f;

    for (int i = 0; i < 20000; ++i)
    {
      // Every fourth point on the rim, every second one at the far end
      const float angle = i % 4 == 0 ? halfAngle : halfAngle * unit(random);
      const float turn = unit(random) * 6.2831853f;
      float length = spot.shadowRange / std::cos(angle);
      length = spot.lightRange > 0.0f ? std::min(length, spot.lightRange) : length;
      length *= i % 2 == 0 ? 1.0f : unit(random);

      const glm::vec3 direction = axis * std::cos(angle) +
                                  (across * std::cos(turn) + other * std::sin(turn)) * std::sin(angle);
      farthest = std::max(farthest, glm::distance(apex + direction * length, volume.center) / volume.radius);
    }

    return farthest;
  }

  void testSpotVolume()
  {
    std::mt19937 random(99);
    bool contains = true;
    bool tight = true;

    for (const float degrees : { 0.1f, 1.0f, 15.0f, 35.0f, 44.9f, 45.0f, 45.1f, 60.0f, 80.0f, 89.0f, 89.9f })
    {
      // A light range within the shadow range, none, and one past it
      for (const SpotCase spot : { SpotCase{ 12.0f, 12.0f }, SpotCase{ 12.0f, 0.0f }, SpotCase{ 12.0f, 14.0f } })
      {
        const float farthest = farthestInCone(degrees, spot, random);
        contains = contains && farthest <= 1.0001f;
        tight = tight && (spot.lightRange == 14.0f || farthest > 0.999f);
      }
    }

    check(contains, "the spot sphere holds its cone at every angle");
    check(tight, "and no smaller one would");
  }

  void testRanking()
  {
    const std::vector<vke::CameraView> views { forwardCamera() };
    const glm::vec3 ahead(0.0f, 0.0f, 30.0f);

    check(pointImpact(1.0f, 20.0f, ahead, views) > pointImpact(2.0f, 1.0f, ahead, views),
          "a large dim light counts for more than a small bright one");
    check(pointImpact(20.0f, 1.0f, ahead, views) > pointImpact(1.0f, 20.0f, ahead, views),
          "unless the small one is far brighter");
    check(pointImpact(1.0f, 8.0f, { 0.0f, 0.0f, 10.0f }, views) > pointImpact(1.0f, 8.0f, ahead, views),
          "a nearer light counts for more");
    check(pointImpact(1.0f, 0.0f, ahead, views) > pointImpact(1.0f, 12.0f, ahead, views),
          "a distant light without a range counts for more than one with");
    check(pointImpact(1.0f, 0.0f, { 0.0f, 0.0f, 10.0f }, views) > pointImpact(1.0f, 0.0f, ahead, views),
          "and of two without, the nearer");
    check(pointImpact(2.0f, 0.0f, ahead, views) > pointImpact(1.0f, 0.0f, { 0.0f, 0.0f, 10.0f }, views),
          "brightness before nearness, without a range");
  }

  void testTwoViews()
  {
    const vke::CameraView front = forwardCamera();
    const vke::CameraView back = cameraAt(glm::vec3(0.0f), { 0.0f, 0.0f, -1.0f });
    const glm::vec3 behind(0.0f, 0.0f, -20.0f);
    const float alone = pointImpact(3.0f, 8.0f, behind, { back });

    check(pointImpact(3.0f, 8.0f, behind, { front }) == 0.0f && alone > 0.0f &&
            pointImpact(3.0f, 8.0f, behind, { front, back }) == alone,
          "the best of two views counts");
    check(pointImpact(3.0f, 8.0f, behind, {}) == 0.0f, "no view sees nothing");
  }

  bool isFiniteImpact(const float impact)
  {
    return std::isfinite(impact) && impact >= 0.0f;
  }

  void testExtremes()
  {
    const std::vector<vke::CameraView> views { forwardCamera() };
    bool finite = true;

    for (const float brightness : { 0.0f, 1.0f, largest, infinity, notANumber, -1.0f })
    {
      for (const float range : { 0.0f, 0.2f, 1e20f, largest })
      {
        for (const float distance : { 0.0f, 1.0f, 1e20f, -1e30f })
        {
          finite = finite && isFiniteImpact(pointImpact(brightness, range, { 0.0f, 0.0f, distance }, views));
        }
      }
    }

    check(finite, "extreme lights give finite impacts, never negative");
    check(pointImpact(notANumber, 8.0f, { 0.0f, 0.0f, 5.0f }, views) == 0.0f, "a NaN scores nothing");
    check(pointImpact(infinity, 8.0f, { 0.0f, 0.0f, 5.0f }, views) == largest, "an infinite impact is clamped");
    check(vke::directionalShadowImpact(2.5f) == 2.5f && vke::directionalShadowImpact(infinity) == largest,
          "a directional light's impact is its brightness, clamped");
    check(vke::directionalShadowImpact(notANumber) == 0.0f && vke::directionalShadowImpact(-1.0f) == 0.0f,
          "and is never negative or a NaN");

    const vke::ShadowVolume wide = vke::spotShadowVolume({}, { 0.0f, 0.0f, 1.0f }, largest, 0.0f, glm::radians(89.9f));
    check(std::isfinite(wide.radius) && std::isfinite(wide.center.z) && wide.radius > 0.0f,
          "the widest spot with the longest shadow range has a finite sphere");
  }

  // A light counts only the views it lights, and lights none when its mask includes no rendered view
  void testViewMasks()
  {
    const vke::ViewMask first = vke::ViewMask::fromSlot(0);
    const vke::ViewMask second = vke::ViewMask::fromSlot(1);
    vke::CameraView near = forwardCamera();
    near.viewMask = first;
    vke::CameraView far = cameraAt({ 0.0f, 0.0f, -20.0f }, { 0.0f, 0.0f, 1.0f });
    far.viewMask = second;
    const std::vector<vke::CameraView> views { near, far };

    const glm::vec3 position(0.0f, 0.0f, 5.0f);
    const auto impact = [&](const vke::ViewMask lightMask) {
      return vke::shadowImpact(1.0f, 8.0f, { position, 8.0f }, position, views, lightMask);
    };

    check(impact(vke::ViewMask::all()) == impact(first), "the nearer view decides");
    check(impact(second) > 0.0f && impact(second) < impact(first), "a light counts only the views it lights");
    check(impact(vke::ViewMask::fromSlot(2)) == 0.0f, "a light of no rendered view scores nothing");
    check(vke::isLitView(views, second) && !vke::isLitView(views, vke::ViewMask::fromSlot(2)) &&
          vke::isLitView(views, vke::ViewMask::all()), "isLitView asks every rendered view");
  }

} // namespace

int main()
{
  testOutOfView();
  testAgreesWithFrustum();
  testSpotVolume();
  testRanking();
  testTwoViews();
  testExtremes();
  testViewMasks();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
