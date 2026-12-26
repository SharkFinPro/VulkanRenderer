// Headless checks of the light tiles (LightTiles.h): over many scenes and cameras, what a fragment walks (its tile's
// mask within its depth bin, and the lights with no range) holds every light that reaches it, and not much more; and
// shaders/common/LightTiles.glsl and its users hold the same constants. No engine, no GPU: ctest runs this.
#include "components/lighting/lights/LightCull.h"
#include "components/lighting/lights/LightTiles.h"
#include "components/renderingManager/Temporal.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numbers>
#include <random>
#include <regex>
#include <span>
#include <string>
#include <vector>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      if (++g_failures <= 20)
      {
        std::cout << "FAIL: " << name << '\n';
      }
    }
  }

  struct Random {
    std::mt19937 engine { 12345 };

    double uniform(const double low,
                   const double high)
    {
      return low + (high - low) * (static_cast<double>(engine() - engine.min()) /
                                   static_cast<double>(engine.max() - engine.min()));
    }

    double logUniform(const double low,
                      const double high)
    {
      return std::exp(uniform(std::log(low), std::log(high)));
    }

    uint32_t below(const uint32_t count)
    {
      return static_cast<uint32_t>(engine() % count);
    }

    glm::dvec3 direction()
    {
      const double z = uniform(-1.0, 1.0);
      const double angle = uniform(0.0, 2.0 * std::numbers::pi);
      const double radius = std::sqrt(std::max(1.0 - z * z, 0.0));

      return { radius * std::cos(angle), radius * std::sin(angle), z };
    }
  };

  struct Scene {
    std::string name;
    vke::LightTileCamera camera {};
    glm::dvec3 eye {};
    std::vector<vke::LightSphere> points;
    std::vector<vke::LightSphere> spots;
  };

  // What the walks found, summed over every point
  struct Totals {
    uint64_t samples = 0;
    uint64_t reaching = 0;
    uint64_t walked = 0;
  };

  [[nodiscard]] vke::LightTileCamera randomCamera(Random& random,
                                                  glm::dvec3& eye)
  {
    const bool far = random.below(5) == 0;
    eye = random.direction() * random.uniform(0.0, far ? 5000.0 : 50.0);
    const glm::dvec3 forward = random.direction();
    const glm::dvec3 up = std::abs(forward.y) > 0.9 ? glm::dvec3(1.0, 0.0, 0.0) : glm::dvec3(0.0, 1.0, 0.0);

    vke::LightTileCamera camera {};
    camera.view = glm::mat4(glm::lookAt(eye, eye + forward, up));
    camera.width = random.below(8) == 0 ? 1 + random.below(70) : 33 + random.below(900);
    camera.height = random.below(8) == 0 ? 1 + random.below(70) : 33 + random.below(600);
    camera.nearPlane = static_cast<float>(random.logUniform(0.005, 5.0));
    camera.farPlane = camera.nearPlane * static_cast<float>(random.logUniform(2.0, 100000.0));

    const uint32_t kind = random.below(6);
    const double fov = kind == 0 ? random.uniform(150.0, 178.0) : kind == 1 ? random.uniform(1.0, 8.0)
                                                                           : random.uniform(25.0, 100.0);
    glm::mat4 projection = glm::perspective(glm::radians(static_cast<float>(fov)),
                                            static_cast<float>(camera.width) / static_cast<float>(camera.height),
                                            camera.nearPlane, camera.farPlane);
    projection[1][1] *= -1.0f;

    const glm::vec2 jitter(static_cast<float>(random.uniform(-0.5, 0.5)),
                           static_cast<float>(random.uniform(-0.5, 0.5)));
    camera.projection = vke::jitterProjection(projection, jitter, camera.width, camera.height);

    // An off-center view, as one eye of a pair has
    if (random.below(4) == 0)
    {
      camera.projection[2][0] += static_cast<float>(random.uniform(-0.4, 0.4));
      camera.projection[2][1] += static_cast<float>(random.uniform(-0.4, 0.4));
    }

    return camera;
  }

  [[nodiscard]] glm::dvec3 toWorld(const Scene& scene,
                                   const glm::dvec3& viewPosition)
  {
    return glm::dvec3(glm::inverse(glm::dmat4(scene.camera.view)) * glm::dvec4(viewPosition, 1.0));
  }

  // The view space point at this depth on the ray through a pixel position
  [[nodiscard]] glm::dvec3 unproject(const vke::LightTileCamera& camera,
                                     const double x,
                                     const double y,
                                     const double depth)
  {
    const glm::dmat4 p(camera.projection);
    const double ndcX = x / camera.width * 2.0 - 1.0;
    const double ndcY = y / camera.height * 2.0 - 1.0;

    return { depth * (ndcX + p[2][0]) / p[0][0], depth * (ndcY + p[2][1]) / p[1][1], -depth };
  }

  // A light around, behind, ahead of or far off to a side of the camera, its range from tiny to huge
  [[nodiscard]] vke::LightSphere randomLight(Random& random,
                                             const Scene& scene)
  {
    const vke::LightTileCamera& camera = scene.camera;
    const double depth = random.logUniform(camera.nearPlane * 0.5, std::min(camera.farPlane * 1.5, 3000.0));
    const double range = random.logUniform(0.002, 200.0);
    glm::dvec3 view = unproject(camera, random.uniform(-0.5, 1.5) * camera.width,
                                random.uniform(-0.5, 1.5) * camera.height, depth);
    double reach = range;

    switch (random.below(8))
    {
      case 0: view = random.direction() * random.uniform(0.0, range); break;      // Holds the eye
      case 1: view.z = -view.z; break;                                            // Behind
      case 2: view = random.direction() * random.logUniform(0.1, 500.0); break;   // Anywhere
      case 3: view.z = -camera.nearPlane + random.uniform(-1.0, 1.0) * range; break; // Across the near plane
      case 4: reach = random.below(2) == 0 ? 1e4 : 0.0; break;                    // Huge, or no range
      default: break;
    }

    return { glm::vec3(toWorld(scene, view)), static_cast<float>(reach) };
  }

  [[nodiscard]] Scene randomScene(Random& random,
                                  const uint32_t points,
                                  const uint32_t spots)
  {
    Scene scene { .name = "random " + std::to_string(points) + "+" + std::to_string(spots) };
    scene.camera = randomCamera(random, scene.eye);

    for (uint32_t i = 0; i < points + spots; ++i)
    {
      (i < points ? scene.points : scene.spots).push_back(randomLight(random, scene));
    }

    return scene;
  }

  // One view's data as the GPU holds it after the compute pass
  [[nodiscard]] std::vector<uint32_t> buildData(const Scene& scene)
  {
    vke::LightTileList list;
    list.build(scene.camera, scene.points, scene.spots);
    std::vector<uint32_t> data(list.inputWords() + list.maskWords(), 0xdeadbeefu);
    list.write(std::span(data).first(list.inputWords()));
    vke::fillLightMasks(data);

    return data;
  }

  struct Sample {
    glm::vec3 world;
    glm::uvec2 pixel;
  };

  // The pixel a fragment at this world position is in, when it is in view
  [[nodiscard]] bool pixelOf(const vke::LightTileCamera& camera,
                             const glm::vec3& world,
                             Sample& sample)
  {
    const glm::vec4 clip = camera.projection * camera.view * glm::vec4(world, 1.0f);

    if (!(clip.w >= camera.nearPlane && clip.w <= camera.farPlane))
    {
      return false;
    }

    const double x = (static_cast<double>(clip.x) / clip.w * 0.5 + 0.5) * camera.width;
    const double y = (static_cast<double>(clip.y) / clip.w * 0.5 + 0.5) * camera.height;

    if (x < 0.0 || y < 0.0 || x >= camera.width || y >= camera.height)
    {
      return false;
    }

    sample = { world, glm::uvec2(x, y) };

    return true;
  }

  // Points anywhere in view, on tile corners and screen edges too
  void sampleView(Random& random,
                  const Scene& scene,
                  std::vector<Sample>& samples)
  {
    const vke::LightTileCamera& camera = scene.camera;
    Sample sample {};

    for (int i = 0; i < 300; ++i)
    {
      double x = random.uniform(0.0, camera.width);
      double y = random.uniform(0.0, camera.height);

      if (i % 4 == 0)
      {
        x = std::floor(x / vke::s_lightTileSize) * vke::s_lightTileSize + (i % 8 == 0 ? 0.01 : -0.01);
        y = i % 12 == 0 ? camera.height - 0.01 : y;
      }

      const double depth = i % 10 == 0 ? (i % 20 == 0 ? camera.nearPlane * 1.001 : camera.farPlane * 0.999)
                                       : random.logUniform(camera.nearPlane, camera.farPlane);

      if (pixelOf(camera, glm::vec3(toWorld(scene, unproject(camera, x, y, depth))), sample))
      {
        samples.push_back(sample);
      }
    }
  }

  // Points anywhere in view, and points within the lights' reach
  [[nodiscard]] std::vector<Sample> samplesOf(Random& random,
                                              const Scene& scene)
  {
    const vke::LightTileCamera& camera = scene.camera;
    std::vector<Sample> samples;
    sampleView(random, scene, samples);
    Sample sample {};

    const size_t lights = scene.points.size() + scene.spots.size();

    for (size_t i = 0; i < std::min<size_t>(lights * 8, 1600); ++i)
    {
      const size_t index = i % lights;
      const vke::LightSphere& light =
        index < scene.points.size() ? scene.points[index] : scene.spots[index - scene.points.size()];
      const double out = i % 3 == 0 ? 0.9999 : std::cbrt(random.uniform(0.0, 1.0));
      const glm::dvec3 offset = random.direction() * (out * (light.range > 0.0f ? light.range : 10.0));

      if (pixelOf(camera, glm::vec3(glm::dvec3(light.position) + offset), sample))
      {
        samples.push_back(sample);
      }
    }

    return samples;
  }

  // The view depth the reading shader computes
  [[nodiscard]] float depthOf(const std::span<const uint32_t> data,
                              const glm::vec3& world)
  {
    glm::vec4 plane;

    for (int i = 0; i < 4; ++i)
    {
      plane[i] = std::bit_cast<float>(data[vke::s_lightDepthPlane + i]);
    }

    return glm::dot(plane, glm::vec4(world, 1.0f));
  }

  [[nodiscard]] bool reaches(const vke::LightSphere& light,
                             const glm::vec3& world)
  {
    const vke::LightCullEntry entry { { light.position.x, light.position.y, light.position.z },
                                      vke::cullRangeSquared(light.range) };

    return !vke::outOfRange(entry, { world.x, world.y, world.z });
  }

  // The slots of one type that a fragment at the sample walks
  [[nodiscard]] std::vector<uint32_t> walk(const std::span<const uint32_t> data,
                                           const Sample& sample,
                                           const bool spot)
  {
    std::vector<uint32_t> slots;
    const uint32_t first = data[vke::s_lightRangelessOffset] + (spot ? data[vke::s_lightRangelessPointCount] : 0);
    const uint32_t count = data[spot ? vke::s_lightRangelessSpotCount : vke::s_lightRangelessPointCount];
    slots.assign(data.begin() + first, data.begin() + first + count);

    vke::walkLightTile(data, sample.pixel, depthOf(data, sample.world), spot, [&](const uint32_t ordered) {
      const uint32_t lightsFirst = spot ? data[vke::s_lightPointCount] : 0;
      const uint32_t lights = data[spot ? vke::s_lightSpotCount : vke::s_lightPointCount];
      check(ordered >= lightsFirst && ordered < lightsFirst + lights, "a bin holds only its own type's lights");
      slots.push_back(data[data[vke::s_lightOrderOffset] + ordered]);
    });

    return slots;
  }

  void checkType(const Scene& scene,
                 const std::span<const uint32_t> data,
                 const Sample& sample,
                 const bool spot,
                 Totals& totals)
  {
    const std::vector<vke::LightSphere>& lights = spot ? scene.spots : scene.points;
    std::vector<uint32_t> slots = walk(data, sample, spot);
    totals.walked += slots.size();
    std::ranges::sort(slots);
    check(std::ranges::adjacent_find(slots) == slots.end(), scene.name + ": no light is walked twice");

    for (uint32_t slot = 0; slot < lights.size(); ++slot)
    {
      if (reaches(lights[slot], sample.world))
      {
        ++totals.reaching;
        check(std::ranges::binary_search(slots, slot),
              scene.name + ": light " + std::to_string(slot) + (spot ? " (spot)" : " (point)") +
              " reaches a point in pixel " + std::to_string(sample.pixel.x) + "," + std::to_string(sample.pixel.y) +
              " of " + std::to_string(scene.camera.width) + "x" + std::to_string(scene.camera.height) +
              " at depth " + std::to_string(depthOf(data, sample.world)) + " and is not walked");
      }
    }
  }

  // Every light with a bit in a tile must come near its rays, by a bound found here on its own: its sphere, seen from
  // the eye, within the angle of the tile a few pixels wider
  void checkMasksAreTight(const Scene& scene,
                          const std::span<const uint32_t> data)
  {
    const vke::LightTileCamera& camera = scene.camera;
    const uint32_t lights = data[vke::s_lightPointCount] + data[vke::s_lightSpotCount];
    const glm::dmat4 view(camera.view);
    const double pad = 4.0;

    for (uint32_t y = 0; y < data[vke::s_lightTilesY]; y += 1 + data[vke::s_lightTilesY] / 7)
    {
      for (uint32_t x = 0; x < data[vke::s_lightTilesX]; x += 1 + data[vke::s_lightTilesX] / 7)
      {
        const double left = x * double(vke::s_lightTileSize) - pad;
        const double top = y * double(vke::s_lightTileSize) - pad;
        const double size = vke::s_lightTileSize + 2.0 * pad;
        const glm::dvec3 axis = glm::normalize(unproject(camera, left + size / 2, top + size / 2, 1.0));
        double half = 0.0;

        for (const auto& [cx, cy] : { std::pair { 0.0, 0.0 }, { 1.0, 0.0 }, { 0.0, 1.0 }, { 1.0, 1.0 } })
        {
          const glm::dvec3 corner = glm::normalize(unproject(camera, left + cx * size, top + cy * size, 1.0));
          half = std::max(half, std::acos(std::clamp(glm::dot(axis, corner), -1.0, 1.0)));
        }

        const size_t mask = data[vke::s_lightMaskOffset] + (static_cast<size_t>(y) * data[vke::s_lightTilesX] + x) *
                                                             data[vke::s_lightTileWords];

        for (uint32_t i = 0; i < lights; ++i)
        {
          if ((data[mask + i / 32] >> (i % 32) & 1u) == 0)
          {
            continue;
          }

          const uint32_t slot = data[data[vke::s_lightOrderOffset] + i];
          const vke::LightSphere& light =
            i < data[vke::s_lightPointCount] ? scene.points[slot] : scene.spots[slot];
          const glm::dvec3 center(view * glm::dvec4(light.position, 1.0));
          const double distance = glm::length(center);
          const double radius = light.range * 1.001 + 1e-5 * (glm::length(scene.eye) + distance);
          const double angle = std::acos(std::clamp(glm::dot(axis, center / distance), -1.0, 1.0));

          check(distance <= radius || half > 1.4 || angle <= std::asin(radius / distance) + half + 3e-3,
                scene.name + ": a tile's mask holds a light far from the tile's rays");
        }
      }
    }
  }

  void checkScene(Random& random,
                  const Scene& scene,
                  Totals& totals)
  {
    const std::vector<uint32_t> data = buildData(scene);

    for (const Sample& sample : samplesOf(random, scene))
    {
      ++totals.samples;
      checkType(scene, data, sample, false, totals);
      checkType(scene, data, sample, true, totals);
    }

    checkMasksAreTight(scene, data);
  }

  void checkRandomScenes()
  {
    Random random;
    Totals totals;

    for (int i = 0; i < 150; ++i)
    {
      checkScene(random, randomScene(random, random.below(40), random.below(40)), totals);
    }

    // Around a mask word's edge, and many
    for (const uint32_t count : { 0u, 1u, 31u, 32u, 33u, 1000u })
    {
      for (int i = 0; i < (count == 1000 ? 1 : 8); ++i)
      {
        checkScene(random, randomScene(random, count, 0), totals);
        checkScene(random, randomScene(random, 0, count), totals);
        checkScene(random, randomScene(random, count / 2, count - count / 2), totals);
      }
    }

    check(totals.reaching > 100000, "the points are reached often enough to prove anything");
    check(totals.walked < totals.reaching * 3 / 2, "what is walked stays near what reaches the point");
    std::cout << "Random scenes: " << totals.samples << " points, " << totals.reaching << " lights reaching them, "
              << totals.walked << " walked\n";
  }

  // A camera like a test app's, over lights of one range on a ground plane
  [[nodiscard]] Scene gridScene(const uint32_t side,
                                const float range)
  {
    Scene scene { .name = "grid " + std::to_string(side * side) };
    scene.eye = { 0.0, 40.0, -60.0 };
    scene.camera.view = glm::mat4(glm::lookAt(scene.eye, glm::dvec3(0.0), glm::dvec3(0.0, 1.0, 0.0)));
    scene.camera.width = 1917;
    scene.camera.height = 1061;
    scene.camera.nearPlane = 0.1f;
    scene.camera.farPlane = 1000.0f;
    glm::mat4 projection = glm::perspective(glm::radians(45.0f), 1917.0f / 1061.0f, 0.1f, 1000.0f);
    projection[1][1] *= -1.0f;
    scene.camera.projection = projection;

    for (uint32_t i = 0; i < side * side; ++i)
    {
      const glm::vec3 position((static_cast<float>(i % side) / (side - 1) - 0.5f) * 80.0f, 1.0f,
                               (static_cast<float>(i / side) / (side - 1) - 0.5f) * 80.0f);
      (i % 2 == 0 ? scene.points : scene.spots).push_back({ position, range });
    }

    return scene;
  }

  // Points on the ground of a grid scene: what is walked stays near what reaches them
  void checkGridIsTight()
  {
    Random random;
    const Scene scene = gridScene(32, 4.0f);
    const std::vector<uint32_t> data = buildData(scene);
    Totals totals;

    for (int i = 0; i < 4000; ++i)
    {
      Sample sample {};

      if (pixelOf(scene.camera, glm::vec3(random.uniform(-40.0, 40.0), 0.0, random.uniform(-40.0, 40.0)), sample))
      {
        ++totals.samples;
        checkType(scene, data, sample, false, totals);
        checkType(scene, data, sample, true, totals);
      }
    }

    const double reaching = static_cast<double>(totals.reaching) / static_cast<double>(totals.samples);
    const double walked = static_cast<double>(totals.walked) / static_cast<double>(totals.samples);
    std::cout << "1024 lights over a ground: " << reaching << " reach a point, " << walked << " are walked\n";
    check(walked < 2.5 * reaching + 2.0, "what is walked stays near what reaches the point");
  }

  // With one range for all, a bin's lights are exactly those whose depths meet it, so a fragment walks no other
  void checkBinsAreTight()
  {
    Random random;

    for (int scenes = 0; scenes < 40; ++scenes)
    {
      Scene scene { .name = "one range" };
      scene.camera = randomCamera(random, scene.eye);
      const float range = static_cast<float>(random.logUniform(0.5, 20.0));

      for (int i = 0; i < 200; ++i)
      {
        const vke::LightSphere light = randomLight(random, scene);
        scene.points.push_back({ light.position, range });
      }

      const std::vector<uint32_t> data = buildData(scene);
      const double scale = std::bit_cast<float>(data[vke::s_lightDepthScale]);
      const double bias = std::bit_cast<float>(data[vke::s_lightDepthBias]);

      for (const Sample& sample : samplesOf(random, scene))
      {
        const float depth = depthOf(data, sample.world);
        const uint32_t bin = vke::lightDepthBin(depth, static_cast<float>(scale), static_cast<float>(bias));
        const double low = bin == 0 ? -1e30 : std::exp((bin - bias) / scale);
        const double high = bin + 1 == vke::s_lightDepthBins ? 1e30 : std::exp((bin + 1 - bias) / scale);

        for (const uint32_t slot : walk(data, sample, false))
        {
          const double center = -(glm::dmat4(scene.camera.view) * glm::dvec4(scene.points[slot].position, 1.0)).z;
          const double reach = range * 1.01 + 1e-4 * glm::length(scene.eye);
          check(center + reach >= low * 0.99 && center - reach <= high * 1.01, "a bin holds no light of other depths");
        }
      }
    }
  }

  // Lights that share one view depth, more than a mask word of them
  void checkEqualDepths()
  {
    Random random;
    Totals totals;

    for (int scenes = 0; scenes < 20; ++scenes)
    {
      Scene scene { .name = "equal depths" };
      scene.camera = randomCamera(random, scene.eye);
      scene.camera.view = glm::mat4(1.0f);
      scene.eye = glm::dvec3(0.0);
      const double depth = random.uniform(scene.camera.nearPlane, std::min(scene.camera.farPlane, 100.0f));

      for (int i = 0; i < 70; ++i)
      {
        const glm::dvec3 view = unproject(scene.camera, random.uniform(0.0, scene.camera.width),
                                          random.uniform(0.0, scene.camera.height), depth);
        (i < 40 ? scene.points : scene.spots)
          .push_back({ glm::vec3(view), static_cast<float>(random.logUniform(0.01, 5.0)) });
      }

      checkScene(random, scene, totals);
    }
  }

  // Lights that cannot reach the view are not ordered, the others are, by type and then depth
  void checkOrder()
  {
    Scene scene = gridScene(2, 4.0f);
    scene.points = { { glm::vec3(0.0f, 0.0f, 20.0f), 2.0f }, { glm::vec3(0.0f, 0.0f, -20.0f), 2.0f },
                     { glm::vec3(0.0f, 80.0f, -120.0f), 2.0f }, { glm::vec3(5.0f, 0.0f, 0.0f), 0.0f } };
    scene.spots = { { glm::vec3(2000.0f, 0.0f, 0.0f), 2.0f }, { glm::vec3(0.0f, 0.0f, 0.0f), 2.0f } };
    const std::vector<uint32_t> data = buildData(scene);
    const uint32_t order = data[vke::s_lightOrderOffset];

    check(data[vke::s_lightPointCount] == 2 && data[vke::s_lightSpotCount] == 1, "lights out of view are dropped");
    check(data[order] == 1 && data[order + 1] == 0 && data[order + 2] == 1, "points by depth, then spots");
    check(data[vke::s_lightRangelessPointCount] == 1 && data[vke::s_lightRangelessSpotCount] == 0 &&
          data[data[vke::s_lightRangelessOffset]] == 3, "a light with no range is listed apart");
  }

  // With no light there is no mask and every bin is empty; depths outside the bins are in the end ones
  void checkEmpty()
  {
    Scene scene = gridScene(2, 4.0f);
    scene.points.clear();
    scene.spots.clear();
    const std::vector<uint32_t> none = buildData(scene);
    check(none.size() == vke::s_lightOrderStart && none[vke::s_lightTileWords] == 0, "no light takes no mask");

    for (uint32_t bin = 0; bin < 2 * vke::s_lightDepthBins; ++bin)
    {
      check(none[vke::s_lightBinOffset + bin * vke::s_lightBinWords] == vke::s_lightNoFirst &&
            none[vke::s_lightBinOffset + bin * vke::s_lightBinWords + 1] == 0, "an empty bin holds an empty range");
    }

    check(vke::lightDepthBin(-1.0f, 1.0f, 0.0f) == 0 && vke::lightDepthBin(0.0f, 1.0f, 0.0f) == 0 &&
          vke::lightDepthBin(1e30f, 1.0f, 0.0f) == vke::s_lightDepthBins - 1, "depths outside are in the end bins");
  }

  [[nodiscard]] std::string readFile(const char* path)
  {
    std::ifstream file(path, std::ios::binary);
    check(file.good(), std::string("can read ") + path);

    return { std::istreambuf_iterator(file), std::istreambuf_iterator<char>() };
  }

  void checkConstant(const std::string& source,
                     const std::string& name,
                     const double value)
  {
    const std::regex pattern("const (?:uint|float) " + name + " = ([0-9.e+-]+)u?;");
    std::smatch match;

    check(std::regex_search(source, match, pattern) && std::abs(std::stod(match[1]) - value) <= value * 1e-6,
          "LightTiles.glsl's " + name + " is the C++ one");
  }

  void checkShaderConstants()
  {
    const std::string source = readFile(VKE_LIGHT_TILES_GLSL);
    const std::array<std::pair<const char*, double>, 23> constants {{
      { "lightTileSize", vke::s_lightTileSize }, { "lightDepthBins", vke::s_lightDepthBins },
      { "lightTilesX", vke::s_lightTilesX },
      { "lightTilesY", vke::s_lightTilesY }, { "lightTileWords", vke::s_lightTileWords },
      { "lightPointCount", vke::s_lightPointCount }, { "lightSpotCount", vke::s_lightSpotCount },
      { "lightRangelessPointCount", vke::s_lightRangelessPointCount },
      { "lightRangelessSpotCount", vke::s_lightRangelessSpotCount }, { "lightOrderOffset", vke::s_lightOrderOffset },
      { "lightRangelessOffset", vke::s_lightRangelessOffset }, { "lightRecordOffset", vke::s_lightRecordOffset },
      { "lightMaskOffset", vke::s_lightMaskOffset }, { "lightViewWidth", vke::s_lightViewWidth },
      { "lightViewHeight", vke::s_lightViewHeight }, { "lightDepthScale", vke::s_lightDepthScale },
      { "lightDepthBias", vke::s_lightDepthBias }, { "lightDepthPlane", vke::s_lightDepthPlane },
      { "lightProjection", vke::s_lightProjection }, { "lightBinOffset", vke::s_lightBinOffset },
      { "lightBinWords", vke::s_lightBinWords }, { "lightRecordWords", vke::s_lightRecordWords },
      { "lightConeSlack", vke::s_lightConeSlack }
    }};

    for (const auto& [name, value] : constants)
    {
      checkConstant(source, name, value);
    }

    const std::string compute = readFile(VKE_LIGHT_TILES_COMP);
    const std::string size = std::to_string(vke::s_lightTileGroup);
    check(compute.find("local_size_x = " + size + ", local_size_y = " + size) != std::string::npos,
          "the compute pass's workgroup is as many tiles as the dispatch assumes");

    const std::regex push(R"(uniform LightTileDebug \{\s*uint base;[^\n]*\s*uint walked;\s*float fullScaleLights;)"
                          R"(\s*float depthScale;[^\n]*\s*float depthOffset;\s*\})");
    check(std::regex_search(readFile(VKE_LIGHT_TILE_DEBUG_FRAG), push),
          "the debug shader's push block is LightTileDebugPush");
  }

} // namespace

int main()
{
  checkShaderConstants();
  checkOrder();
  checkEmpty();
  checkEqualDepths();
  checkBinsAreTight();
  checkGridIsTight();
  checkRandomScenes();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
