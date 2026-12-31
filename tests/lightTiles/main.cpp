// Headless checks of the light tiles (LightTiles.h): over many scenes and cameras, what a fragment walks (its tile's
// mask within its depth bin, and the lights with no range) holds every light that reaches it, and not much more.
// shaders/common/LightTiles.glsl, compiled as C++, must write the same masks, and the walk the lit shaders loop over
// must give the same lights, for the froxels' sample points of the fog too. No engine, no GPU: ctest runs this.
#include "components/lighting/lights/LightRange.h"
#include "components/lighting/lights/LightTiles.h"
#include "components/renderingManager/Fog.h"
#include "components/renderingManager/Temporal.h"
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/integer.hpp>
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
#include <type_traits>
#include <vector>

// The shader's include, with the buffer it declares for itself given here
namespace shader {
  using namespace glm;
  using uint = std::uint32_t;

  uint* lightTiles = nullptr;

#define VKE_LIGHT_TILES_CPP
#include "shaders/common/LightTiles.glsl"
} // namespace shader

namespace {

  // Where a view's words start in the shader's buffer here
  constexpr uint32_t s_base = 17;

  int g_checks = 0;
  int g_failures = 0;

  // name is text, or a function that makes it, called only for a failure
  template <typename Name>
  void check(const bool condition,
             const Name& name)
  {
    ++g_checks;

    if (condition || ++g_failures > 20)
    {
      return;
    }

    if constexpr (std::is_invocable_v<const Name&>)
    {
      std::cout << "FAIL: " << name() << '\n';
    }
    else
    {
      std::cout << "FAIL: " << name << '\n';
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

  // viewScale scales the camera's view space, worldScale the world before it
  [[nodiscard]] Scene randomScene(Random& random,
                                  const uint32_t points,
                                  const uint32_t spots,
                                  const glm::mat4& viewScale = glm::mat4(1.0f),
                                  const glm::mat4& worldScale = glm::mat4(1.0f))
  {
    Scene scene { .name = "random " + std::to_string(points) + "+" + std::to_string(spots) };
    scene.camera = randomCamera(random, scene.eye);
    scene.camera.view = viewScale * scene.camera.view * worldScale;
    scene.eye = toWorld(scene, glm::dvec3(0.0));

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
    return vke::lightAttenuation(light.range, glm::length(light.position - world)) > 0.0f;
  }

  // The slots of one type that a fragment at the sample walks, replacing what slots held
  void walk(const std::span<const uint32_t> data,
            const Sample& sample,
            const bool spot,
            std::vector<uint32_t>& slots)
  {
    const uint32_t first = data[vke::s_lightRangelessOffset] + (spot ? data[vke::s_lightRangelessPointCount] : 0);
    const uint32_t count = data[spot ? vke::s_lightRangelessSpotCount : vke::s_lightRangelessPointCount];
    slots.assign(data.begin() + first, data.begin() + first + count);

    vke::walkLightTile(data, sample.pixel, depthOf(data, sample.world), spot, [&](const uint32_t ordered) {
      const uint32_t lightsFirst = spot ? data[vke::s_lightPointCount] : 0;
      const uint32_t lights = data[spot ? vke::s_lightSpotCount : vke::s_lightPointCount];
      check(ordered >= lightsFirst && ordered < lightsFirst + lights, "a bin holds only its own type's lights");
      slots.push_back(data[data[vke::s_lightOrderOffset] + ordered]);
    });
  }

  void checkType(const Scene& scene,
                 const std::span<const uint32_t> data,
                 const Sample& sample,
                 const bool spot,
                 Totals& totals)
  {
    const std::vector<vke::LightSphere>& lights = spot ? scene.spots : scene.points;
    static std::vector<uint32_t> slots;
    walk(data, sample, spot, slots);
    totals.walked += slots.size();
    std::ranges::sort(slots);
    check(std::ranges::adjacent_find(slots) == slots.end(),
          [&] { return scene.name + ": no light is walked twice"; });

    for (uint32_t slot = 0; slot < lights.size(); ++slot)
    {
      if (reaches(lights[slot], sample.world))
      {
        ++totals.reaching;
        check(std::ranges::binary_search(slots, slot), [&] {
          return scene.name + ": light " + std::to_string(slot) + (spot ? " (spot)" : " (point)") +
                 " reaches a point in pixel " + std::to_string(sample.pixel.x) + "," + std::to_string(sample.pixel.y) +
                 " of " + std::to_string(scene.camera.width) + "x" + std::to_string(scene.camera.height) +
                 " at depth " + std::to_string(depthOf(data, sample.world)) + " and is not walked";
        });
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
          const double stretch = vke::light_tiles::viewStretch(camera.view);
          const double radius = light.range * stretch * 1.001 + 1e-5 * (glm::length(scene.eye) * stretch + distance);
          const double angle = std::acos(std::clamp(glm::dot(axis, center / distance), -1.0, 1.0));

          check(distance <= radius || half > 1.4 || angle <= std::asin(radius / distance) + half + 3e-3,
                [&] { return scene.name + ": a tile's mask holds a light far from the tile's rays"; });
        }
      }
    }
  }

  // The compute pass as the shader has it, over one view's words at s_base
  [[nodiscard]] std::vector<uint32_t> shaderData(const std::span<const uint32_t> data)
  {
    std::vector<uint32_t> words(s_base, 0u);
    words.insert(words.end(), data.begin(), data.end());
    std::fill(words.begin() + s_base + data[vke::s_lightMaskOffset], words.end(), 0xdeadbeefu);
    shader::lightTiles = words.data();

    for (uint32_t y = 0; y < data[vke::s_lightTilesY]; ++y)
    {
      for (uint32_t x = 0; x < data[vke::s_lightTilesX]; ++x)
      {
        const glm::uvec2 tile(x, y);
        const shader::LightTileCone cone = shader::lightTileCone(s_base, tile);

        for (uint32_t word = 0; word < data[vke::s_lightTileWords]; ++word)
        {
          words[shader::lightTileMask(s_base, tile * shader::lightTileSize) + word] =
            shader::lightMaskWord(s_base, tile, word, cone);
        }
      }
    }

    return words;
  }

  // The slots of one type that a fragment at the sample walks, by the loop the lit shaders run, sorted
  void shaderWalk(const Sample& sample,
                  const bool spot,
                  std::vector<uint32_t>& slots)
  {
    const float depth = shader::lightViewDepth(s_base, sample.world);
    shader::LightWalk lights = shader::startLightWalk(s_base, sample.pixel, depth, spot);
    slots.clear();

    for (int i = shader::nextLight(lights); i >= 0; i = shader::nextLight(lights))
    {
      slots.push_back(static_cast<uint32_t>(i));
    }

    check(shader::nextLight(lights) == -1, "a finished walk stays finished");
    std::ranges::sort(slots);
  }

  // A helper invocation can lie past the view, where it walks as the edge pixel does
  void checkOutsideView(const Scene& scene,
                        const Sample& sample)
  {
    std::vector<uint32_t> inside;
    std::vector<uint32_t> outside;
    const glm::uvec2 last(scene.camera.width - 1, scene.camera.height - 1);

    for (const bool spot : { false, true })
    {
      shaderWalk({ sample.world, last }, spot, inside);
      shaderWalk({ sample.world, last + 1u }, spot, outside);
      check(inside == outside, [&] { return scene.name + ": a pixel past the view walks as its edge"; });
    }
  }

  void checkShaderAgrees(const Scene& scene,
                         const std::span<const uint32_t> data,
                         const std::span<const Sample> samples)
  {
    const std::vector<uint32_t> words = shaderData(data);
    check(std::equal(data.begin(), data.end(), words.begin() + s_base),
          [&] { return scene.name + ": the shader writes the C++ masks"; });

    std::vector<uint32_t> expected;
    std::vector<uint32_t> slots;

    for (const Sample& sample : samples)
    {
      for (const bool spot : { false, true })
      {
        walk(data, sample, spot, expected);
        std::ranges::sort(expected);
        shaderWalk(sample, spot, slots);
        check(slots == expected, [&] { return scene.name + ": the shader walks the lights C++ does"; });
      }

      checkOutsideView(scene, sample);
    }
  }

  void checkScene(Random& random,
                  const Scene& scene,
                  Totals& totals)
  {
    const std::vector<uint32_t> data = buildData(scene);

    const std::vector<Sample> samples = samplesOf(random, scene);

    for (const Sample& sample : samples)
    {
      ++totals.samples;
      checkType(scene, data, sample, false, totals);
      checkType(scene, data, sample, true, totals);
    }

    checkMasksAreTight(scene, data);
    checkShaderAgrees(scene, data, samples);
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

  [[nodiscard]] glm::mat4 scaleBy(const double x,
                                  const double y,
                                  const double z)
  {
    return glm::scale(glm::mat4(1.0f), glm::vec3(x, y, z));
  }

  // A froxel's sample point as the fog's inject pass makes it (post/FogInject.glsl)
  struct Froxel {
    glm::vec3 direction; // In view space
    glm::vec3 world;
  };

  // The middle of a column of the grid and of a slice along its ray, from the projection without the jitter
  [[nodiscard]] Froxel froxelAt(const vke::LightTileCamera& camera,
                                const glm::mat4& unjittered,
                                const vke::FogRange& range,
                                const glm::uvec3& froxel)
  {
    const vke::FogGrid grid = vke::fogGrid(camera.width, camera.height);
    const glm::vec2 uv = (glm::vec2(froxel) + 0.5f) / glm::vec2(grid.width, grid.height);
    const glm::vec4 target = glm::inverse(unjittered) * glm::vec4(uv * 2.0f - 1.0f, 1.0f, 1.0f);
    const glm::vec3 direction = glm::normalize(glm::vec3(target) / target.w);
    const glm::mat4 inverseView = glm::inverse(camera.view);
    const float distance = vke::fogSliceDistance(static_cast<float>(froxel.z) + 0.5f, range);

    return { direction, glm::vec3(inverseView[3]) + glm::normalize(glm::mat3(inverseView) * direction) * distance };
  }

  // Froxels of the image's corners and anywhere, in the first slices, which toward the corners lie before the near plane,
  // in the last and anywhere
  [[nodiscard]] std::vector<Froxel> froxelsOf(Random& random,
                                              const vke::LightTileCamera& camera,
                                              const glm::mat4& unjittered,
                                              const vke::FogRange& range)
  {
    const vke::FogGrid grid = vke::fogGrid(camera.width, camera.height);
    std::vector<Froxel> froxels;

    for (uint32_t i = 0; i < 400; ++i)
    {
      const glm::uvec3 froxel(i % 2 == 0 ? (i % 4 == 0 ? 0 : grid.width - 1) : random.below(grid.width),
                              i % 3 == 0 ? (i % 6 == 0 ? 0 : grid.height - 1) : random.below(grid.height),
                              i % 5 < 2 ? i % 5 : i % 5 == 2 ? vke::s_fogSliceCount - 1
                                                             : random.below(vke::s_fogSliceCount));
      froxels.push_back(froxelAt(camera, unjittered, range, froxel));
    }

    return froxels;
  }

  // Small lights around some of the sample points, which only a tile and bin that hold the point can give it
  void addLightsAt(Random& random,
                   const std::vector<Froxel>& froxels,
                   Scene& scene)
  {
    for (size_t i = 0; i < froxels.size(); i += 7)
    {
      const float reach = static_cast<float>(random.logUniform(0.001, 0.2)) *
                          glm::length(froxels[i].world - glm::vec3(scene.eye));
      const glm::vec3 position = froxels[i].world + glm::vec3(random.direction()) * (reach * 0.5f);

      (i % 2 == 0 ? scene.points : scene.spots).push_back({ position, reach });
    }
  }

  // The fog pass walks the tile its sample point is seen in (lightTilePixel) and the point's bin
  void checkFroxel(const Scene& scene,
                   const std::span<const uint32_t> data,
                   const Froxel& froxel,
                   Totals& totals)
  {
    const float depth = shader::lightViewDepth(s_base, froxel.world);
    const glm::uvec2 pixel = shader::lightTilePixel(s_base, froxel.direction);
    const glm::vec4 clip = scene.camera.projection * glm::vec4(froxel.direction, 1.0f);
    const glm::vec2 seen = (glm::vec2(clip) / clip.w * 0.5f + 0.5f) *
                           glm::vec2(scene.camera.width, scene.camera.height);

    check(std::abs(pixel.x + 0.5f - seen.x) < 1.0f && std::abs(pixel.y + 0.5f - seen.y) < 1.0f,
          "lightTilePixel is the pixel the projection puts the direction in");
    // Far from the origin the float depth rounds, as far as the lights' spheres are widened
    const auto rounding = static_cast<float>(1e-6 * glm::length(scene.eye));
    check(depth >= scene.camera.nearPlane * 0.999f - rounding && depth <= scene.camera.farPlane * 1.001f + rounding,
          "a froxel's sample point lies within the tiles' depth planes");

    for (const bool spot : { false, true })
    {
      static std::vector<uint32_t> slots;
      shaderWalk({ froxel.world, pixel }, spot, slots);
      const std::vector<vke::LightSphere>& lights = spot ? scene.spots : scene.points;

      for (uint32_t slot = 0; slot < lights.size(); ++slot)
      {
        if (reaches(lights[slot], froxel.world))
        {
          ++totals.reaching;
          check(std::ranges::binary_search(slots, slot),
                [&] { return "fog: light " + std::to_string(slot) + " reaches a froxel and is not walked"; });
        }
      }

      totals.walked += slots.size();
    }
  }

  // The fog's sample points, which the tiles of a view with fog are widened to hold
  void checkFogScene(Random& random,
                     const int index,
                     Totals& totals)
  {
    Scene scene { .name = "fog" };
    scene.camera = randomCamera(random, scene.eye);
    vke::LightTileCamera& camera = scene.camera;
    const glm::mat4 unjittered = camera.projection;
    camera.projection = vke::jitterProjection(unjittered,
                                              { static_cast<float>(random.uniform(-0.5, 0.5)),
                                                static_cast<float>(random.uniform(-0.5, 0.5)) },
                                              camera.width, camera.height);

    // Some views scale the world; some have a far plane too close for the fog's range to stay within
    if (index % 4 == 0)
    {
      const double size = random.logUniform(0.05, 20.0);
      camera.view = scaleBy(size, size * 0.5, size) * camera.view;
      scene.eye = toWorld(scene, glm::dvec3(0.0));
    }

    camera.farPlane = index % 5 == 0 ? camera.nearPlane * 1.2f : camera.farPlane;

    const vke::FogRange range = vke::fogRange(camera.nearPlane, camera.farPlane,
                                              static_cast<float>(random.logUniform(camera.nearPlane, 2000.0)));
    const std::vector<Froxel> froxels = froxelsOf(random, camera, unjittered, range);
    addLightsAt(random, froxels, scene);

    const vke::LightTileCamera view = camera;
    camera = vke::coveringRayDistances(view, range.start, range.end);
    check(camera.nearPlane <= view.nearPlane && camera.farPlane >= view.farPlane, "the depth planes only move out");

    const std::vector<uint32_t> data = buildData(scene);
    std::vector<uint32_t> words = shaderData(data);
    shader::lightTiles = words.data(); // What the froxels' lookups read

    for (const Froxel& froxel : froxels)
    {
      ++totals.samples;
      checkFroxel(scene, data, froxel, totals);
    }
  }

  void checkFog()
  {
    Random random;
    Totals totals;

    for (int i = 0; i < 100; ++i)
    {
      checkFogScene(random, i, totals);
    }

    check(totals.reaching > 3000, "lights reach froxels often enough to prove anything");
    std::cout << "Fog froxels: " << totals.samples << " points, " << totals.reaching << " lights reaching them, "
              << totals.walked << " walked\n";
  }

  // The stretch bound holds every direction, and is 1 for a view that only turns, moves or mirrors
  void checkStretch(Random& random,
                    const Scene& scene,
                    const bool rigid)
  {
    const double stretch = vke::light_tiles::viewStretch(scene.camera.view);

    for (int i = 0; i < 100; ++i)
    {
      const double length = glm::length(glm::dmat3(glm::mat4(scene.camera.view)) * random.direction());
      check(length <= stretch * (1.0 + 1e-9), "no direction is stretched past the bound");
    }

    check(!rigid || std::abs(stretch - 1.0) < 1e-5, "a rigid or mirrored view is not stretched");
  }

  // Views that mirror or scale the world, evenly or not, which raster draws as they are
  void checkScaledViews()
  {
    Random random;
    Totals mirrored;
    Totals scaled;

    for (int i = 0; i < 60; ++i)
    {
      const int kind = i % 4;
      const double even = random.logUniform(0.02, 50.0);
      const glm::mat4 turn = glm::rotate(glm::mat4(1.0f), static_cast<float>(random.uniform(0.0, 6.0)),
                                         glm::vec3(random.direction()));
      const glm::mat4 uneven = scaleBy(random.logUniform(0.1, 10.0), -random.logUniform(0.1, 10.0),
                                       random.logUniform(0.1, 10.0)) * turn;
      const glm::mat4 world = kind == 0 ? scaleBy(-1.0, 1.0, 1.0) : kind == 1 ? scaleBy(even, even, even) : uneven;
      const bool onView = kind == 3;
      const Scene scene = randomScene(random, random.below(40), random.below(40), onView ? world : glm::mat4(1.0f),
                                      onView ? glm::mat4(1.0f) : world);

      checkStretch(random, scene, kind == 0);
      checkScene(random, scene, kind == 0 ? mirrored : scaled);
    }

    check(scaled.reaching > 1000 && mirrored.reaching > 1000, "scaled views reach their points");
    std::cout << "Scaled views: " << scaled.reaching << " lights reaching points, " << scaled.walked << " walked\n";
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

  // Every ranged light of a type whose position is in view is in the order once, order[first, last) being that type's
  void checkListedOnce(const Scene& scene,
                       const std::vector<uint32_t>& data,
                       const std::vector<vke::LightSphere>& lights,
                       const uint32_t first,
                       const uint32_t last)
  {
    std::vector<uint32_t> listed(lights.size(), 0);

    for (uint32_t i = first; i < last; ++i)
    {
      ++listed[data[data[vke::s_lightOrderOffset] + i]];
    }

    size_t inView = 0;
    bool once = true;

    for (size_t light = 0; light < lights.size(); ++light)
    {
      Sample sample {};

      if (lights[light].range > 0.0f && pixelOf(scene.camera, lights[light].position, sample))
      {
        ++inView;
        once = once && listed[light] == 1;
      }
    }

    check(inView > 1000 && once, "every light in view is in the order once");
  }

  // Thousands of lights: each in view is in the order once, and each without a range is listed
  void checkThousandsAreListed()
  {
    Scene scene = gridScene(64, 4.0f);

    for (int i = 0; i < 200; ++i)
    {
      (i % 2 == 0 ? scene.points : scene.spots).push_back({ glm::vec3(0.0f), 0.0f });
    }

    const std::vector<uint32_t> data = buildData(scene);
    const uint32_t points = data[vke::s_lightPointCount];

    check(data[vke::s_lightRangelessPointCount] == 100 && data[vke::s_lightRangelessSpotCount] == 100,
          "every light without a range is listed");
    checkListedOnce(scene, data, scene.points, 0, points);
    checkListedOnce(scene, data, scene.spots, points, points + data[vke::s_lightSpotCount]);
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

        std::vector<uint32_t> slots;
        walk(data, sample, false, slots);

        for (const uint32_t slot : slots)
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

  // A view lists only the lights that light it, those with a range and those without alike
  void checkViewMasks()
  {
    const vke::ViewMask view = vke::ViewMask::fromSlot(1);
    const vke::ViewMask other = vke::ViewMask::fromSlot(0);
    Scene scene = gridScene(2, 4.0f);
    scene.camera.viewMask = view;
    scene.points = { { glm::vec3(0.0f, 0.0f, 20.0f), 2.0f, other }, { glm::vec3(0.0f, 0.0f, 20.0f), 2.0f, view },
                     { glm::vec3(0.0f, 0.0f, 20.0f), 2.0f }, { glm::vec3(5.0f, 0.0f, 0.0f), 0.0f, other },
                     { glm::vec3(5.0f, 0.0f, 0.0f), 0.0f, view } };
    scene.spots = { { glm::vec3(0.0f, 0.0f, 20.0f), 2.0f, vke::ViewMask::all().without(view) },
                    { glm::vec3(0.0f, 0.0f, 0.0f), 0.0f, vke::ViewMask::none() } };
    const std::vector<uint32_t> data = buildData(scene);
    const uint32_t order = data[vke::s_lightOrderOffset];

    check(data[vke::s_lightPointCount] == 2 && data[vke::s_lightSpotCount] == 0, "ranged lights of other views are left out");
    check(data[order] == 1 && data[order + 1] == 2, "the ranged lights of the view and of every view are listed");
    check(data[vke::s_lightRangelessPointCount] == 1 && data[vke::s_lightRangelessSpotCount] == 0 &&
          data[data[vke::s_lightRangelessOffset]] == 4, "rangeless lights of other views are left out");
  }

  [[nodiscard]] std::string readFile(const char* path)
  {
    std::ifstream file(path, std::ios::binary);
    check(file.good(), std::string("can read ") + path);

    return { std::istreambuf_iterator(file), std::istreambuf_iterator<char>() };
  }

  void checkShaderConstants()
  {
    const std::array<std::pair<uint32_t, uint32_t>, 22> words {{
      { shader::lightTileSize, vke::s_lightTileSize }, { shader::lightDepthBins, vke::s_lightDepthBins },
      { shader::lightTilesX, vke::s_lightTilesX }, { shader::lightTilesY, vke::s_lightTilesY },
      { shader::lightTileWords, vke::s_lightTileWords }, { shader::lightPointCount, vke::s_lightPointCount },
      { shader::lightSpotCount, vke::s_lightSpotCount },
      { shader::lightRangelessPointCount, vke::s_lightRangelessPointCount },
      { shader::lightRangelessSpotCount, vke::s_lightRangelessSpotCount },
      { shader::lightOrderOffset, vke::s_lightOrderOffset },
      { shader::lightRangelessOffset, vke::s_lightRangelessOffset },
      { shader::lightRecordOffset, vke::s_lightRecordOffset }, { shader::lightMaskOffset, vke::s_lightMaskOffset },
      { shader::lightViewWidth, vke::s_lightViewWidth }, { shader::lightViewHeight, vke::s_lightViewHeight },
      { shader::lightDepthScale, vke::s_lightDepthScale }, { shader::lightDepthBias, vke::s_lightDepthBias },
      { shader::lightDepthPlane, vke::s_lightDepthPlane }, { shader::lightProjection, vke::s_lightProjection },
      { shader::lightBinOffset, vke::s_lightBinOffset }, { shader::lightBinWords, vke::s_lightBinWords },
      { shader::lightRecordWords, vke::s_lightRecordWords }
    }};

    for (const auto& [glsl, cpp] : words)
    {
      check(glsl == cpp, "LightTiles.glsl's layout is the C++ one");
    }

    check(shader::lightConeSlack == vke::s_lightConeSlack, "LightTiles.glsl's cone slack is the C++ one");

    const std::string compute = readFile(VKE_LIGHT_TILES_COMP);
    const std::string size = std::to_string(vke::s_lightTileGroup);
    check(compute.find("local_size_x = " + size + ", local_size_y = " + size) != std::string::npos,
          "the compute pass's workgroup is as many tiles as the dispatch assumes");
    check(compute.find("lightMaskWord(base, tile, word, lightTileCone(base, tile))") != std::string::npos,
          "the compute pass writes the include's mask words");

    // The shaders' loop walks from the given pixel and the point's depth, a fragment's from its own pixel
    const std::string walk = readFile(VKE_LIGHT_WALK_GLSL);
    check(walk.find("startLightWalk(base, pixel, lightViewDepth(base, position), spot)") != std::string::npos,
          "LightWalk.glsl starts the walk at the pixel and the point");
    check(walk.find("lightWalkAt(uvec2(gl_FragCoord.xy), fragPos, spot)") != std::string::npos,
          "LightWalk.glsl walks a fragment from its own pixel");

    const std::regex push(R"(uniform LightTileDebug \{\s*uint base;[^\n]*\s*uint walked;\s*float fullScaleLights;)"
                          R"(\s*float depthScale;[^\n]*\s*float depthOffset;\s*\})");
    check(std::regex_search(readFile(VKE_LIGHT_TILE_DEBUG_FRAG), push),
          "the debug shader's push block is LightTileDebugPush");
  }

  // What checkFog assumes of the fog's shader, and of the engine, which has to give each view with fog tiles that hold its
  // froxels
  void checkFogSources()
  {
    const std::string fog = readFile(VKE_FOG_INJECT_GLSL);

    for (const char* line : { "uvec2 pixel = lightTilePixel(camera.lightTileBase, direction);",
                              "vec3 direction = fogViewDirection(uv);",
                              "position = fog.inverseView[3].xyz + viewDirection * "
                              "fogSliceDistance(float(froxel.z) + 0.5);",
                              "pointLightWalkAt(pixel, position)", "spotLightWalkAt(pixel, position)" })
    {
      check(fog.find(line) != std::string::npos, "the fog walks the tile its froxel's sample point is seen in");
    }

    const std::string manager = readFile(VKE_RENDERING_MANAGER_CPP);

    for (const char* line : { "if (!lit && !info.fogSet && !showsLightTiles(",
                              "m_lightTileCameras.push_back(lightTileCamera(i));",
                              "return coveringRayDistances(camera, range.start, range.end);" })
    {
      check(manager.find(line) != std::string::npos, "a view with fog gets light tiles that hold its froxels");
    }
  }

} // namespace

int main()
{
  checkShaderConstants();
  checkFogSources();
  checkOrder();
  checkViewMasks();
  checkEmpty();
  checkEqualDepths();
  checkBinsAreTight();
  checkGridIsTight();
  checkThousandsAreListed();
  checkScaledViews();
  checkRandomScenes();
  checkFog();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
