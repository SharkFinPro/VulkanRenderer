// Headless checks of the light hierarchy (LightHierarchy.h): over many scenes, walking its trees with
// shaders/common/LightHierarchy.glsl, compiled as C++, gives every light that reaches a point, each once, and no light
// the point is outside of by more than the leaf's slack. It also checks the trees' form, the walk over one type's
// lights that the hit shaders take, alone and shading in step across a subgroup, that building again allocates nothing,
// and prints build times and nodes visited. No engine, no GPU.
#include "Allocations.h"
#include "components/lighting/lights/LightHierarchy.h"
#include "components/lighting/lights/LightRange.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <vector>

// The shader's include, with the buffer references it declares for itself given here
namespace shader {
  using namespace glm;
  using uint = std::uint32_t;

  struct LightNode;

  struct LightNodes {
    const LightNode* nodes;
  };

  struct LightWords {
    const uint* words;
  };

#define VKE_LIGHT_HIERARCHY_CPP
#include "shaders/common/LightHierarchy.glsl"
} // namespace shader

static_assert(sizeof(shader::LightNode) == sizeof(vke::LightNode) &&
              offsetof(shader::LightNode, boundsMin) == offsetof(vke::LightNode, boundsMin) &&
              offsetof(shader::LightNode, next) == offsetof(vke::LightNode, next) &&
              offsetof(shader::LightNode, boundsMax) == offsetof(vke::LightNode, boundsMax) &&
              offsetof(shader::LightNode, light) == offsetof(vke::LightNode, light));
static_assert(shader::lightNodeWords == vke::s_lightNodeWords);

namespace {

  int g_failures = 0;

  void check(const bool condition,
             const std::string& name,
             const char* what)
  {
    if (!condition && ++g_failures <= 20)
    {
      std::cout << "FAIL: " << name << ": " << what << '\n';
    }
  }

  struct Random {
    std::mt19937 engine { 12345 };

    float uniform(const float low,
                  const float high)
    {
      const double share = static_cast<double>(engine() - engine.min()) /
                           static_cast<double>(engine.max() - engine.min());

      return static_cast<float>(low + (static_cast<double>(high) - low) * share);
    }

    float logUniform(const float low,
                     const float high)
    {
      return std::exp(uniform(std::log(low), std::log(high)));
    }

    uint32_t below(const uint32_t count)
    {
      return static_cast<uint32_t>(engine() % count);
    }

    glm::vec3 direction()
    {
      const float z = uniform(-1.0f, 1.0f);
      const float angle = uniform(0.0f, 2.0f * std::numbers::pi_v<float>);
      const float radius = std::sqrt(std::max(1.0f - z * z, 0.0f));

      return { radius * std::cos(angle), radius * std::sin(angle), z };
    }
  };

  struct Scene {
    std::string name;
    std::vector<vke::LightSphere> points {};
    std::vector<vke::LightSphere> spots {};
  };

  // The buffer as a shader reads it, and the metadata's counts
  struct Buffer {
    std::vector<shader::LightNode> nodes;
    std::vector<uint32_t> words;
    uint32_t pointNodes = 0;
    uint32_t spotNodes = 0;
    uint32_t pointRangeless = 0;
    uint32_t spotRangeless = 0;
  };

  [[nodiscard]] Buffer bufferOf(const vke::LightHierarchy& hierarchy)
  {
    std::vector<vke::LightNode> written(hierarchy.getSlotCount());
    hierarchy.write(written.data());

    Buffer buffer;
    buffer.nodes.resize(written.size());
    buffer.words.resize(written.size() * vke::s_lightNodeWords);

    if (!written.empty())
    {
      std::memcpy(static_cast<void*>(buffer.nodes.data()), written.data(), written.size() * sizeof(vke::LightNode));
      std::memcpy(buffer.words.data(), written.data(), written.size() * sizeof(vke::LightNode));
    }

    buffer.pointNodes = hierarchy.getPointNodeCount();
    buffer.spotNodes = hierarchy.getSpotNodeCount();
    buffer.pointRangeless = hierarchy.getPointRangelessCount();
    buffer.spotRangeless = hierarchy.getSpotRangelessCount();

    return buffer;
  }

  // The lights of one type a shader finds at a position: the listed ones, then the tree's
  void lightsAt(const Buffer& buffer,
                const glm::vec3& position,
                const bool spot,
                std::vector<uint32_t>& lights)
  {
    lights.clear();

    shader::LightWords lists {};
    lists.words = buffer.words.data();
    const uint32_t listed = spot ? buffer.spotRangeless : buffer.pointRangeless;

    for (uint32_t k = 0; k < listed; ++k)
    {
      lights.push_back(shader::rangelessTreeLight(lists, buffer.pointNodes, buffer.spotNodes, buffer.pointRangeless,
                                                  spot, k));
    }

    shader::LightNodes tree {};
    tree.nodes = buffer.nodes.data();
    shader::LightTreeWalk walk = shader::startLightTree(buffer.pointNodes, buffer.spotNodes, spot);

    for (int light = shader::nextTreeLight(tree, walk, position); light >= 0;
         light = shader::nextTreeLight(tree, walk, position))
    {
      lights.push_back(static_cast<uint32_t>(light));
    }
  }

  // Whether the light adds anything at the position, by the shader's float math (lightAttenuation compares squares) or
  // by its C++ mirror's
  [[nodiscard]] bool reaches(const vke::LightSphere& light,
                             const glm::vec3& position)
  {
    if (light.range <= 0.0f)
    {
      return true;
    }

    const glm::vec3 toLight = light.position - position;
    const float distanceSquared = glm::dot(toLight, toLight);

    return distanceSquared < light.range * light.range ||
           vke::lightAttenuation(light.range, std::sqrt(distanceSquared)) > 0.0f;
  }

  // Outside what a leaf may hold: farther than the range by more than the leaf's slack
  [[nodiscard]] bool clearlyOutside(const vke::LightSphere& light,
                                    const glm::vec3& position)
  {
    const glm::vec3 toLight = light.position - position;

    return light.range > 0.0f && glm::dot(toLight, toLight) > light.range * light.range * 1.001f;
  }

  // What a leaf of the light would hold, which the walk must give exactly: the bounds above it may hide no such light
  [[nodiscard]] bool leafHolds(const vke::LightSphere& light,
                               const glm::vec3& position)
  {
    const shader::LightNode leaf { light.position, 0u, { light.range * light.range, 0.0f, 0.0f }, 0 };

    return light.range <= 0.0f || shader::lightNodeHolds(leaf, position);
  }

  void checkPoint(const Scene& scene,
                  const Buffer& buffer,
                  const glm::vec3& position)
  {
    static std::vector<uint32_t> found;

    for (const bool spot : { false, true })
    {
      const std::vector<vke::LightSphere>& lights = spot ? scene.spots : scene.points;
      lightsAt(buffer, position, spot, found);
      std::ranges::sort(found);
      check(std::ranges::adjacent_find(found) == found.end(), scene.name, "a light is found twice");
      check(found.empty() || found.back() < lights.size(), scene.name, "an index past the lights");

      for (uint32_t light = 0; light < lights.size(); ++light)
      {
        const bool held = std::ranges::binary_search(found, light);
        check(held || !reaches(lights[light], position), scene.name, "a light that reaches a point is missed");
        check(held == leafHolds(lights[light], position), scene.name, "the tree finds what testing every leaf does");
        check(!held || !clearlyOutside(lights[light], position), scene.name, "a light is found far from its sphere");
      }
    }
  }

  // Points at a light, on its sphere along the axes, where its bounds are tightest, and in other directions
  void samplesAround(Random& random,
                     const vke::LightSphere& light,
                     std::vector<glm::vec3>& samples)
  {
    samples.push_back(light.position);
    const float range = light.range > 0.0f ? light.range : 1.0f;

    for (int axis = 0; axis < 3; ++axis)
    {
      for (const float side : { -1.0f, 1.0f })
      {
        glm::vec3 edge = light.position;
        edge[axis] += side * range;

        // The rounded sum can lie just past the sphere, and its neighbours toward the light just inside
        for (int step = 0; step < 3; ++step)
        {
          samples.push_back(edge);
          edge[axis] = std::nextafter(edge[axis], light.position[axis]);
        }
      }
    }

    for (const float share : { 0.5f, 0.999999f, 1.0f, 1.00001f })
    {
      samples.push_back(light.position + random.direction() * (range * share));
    }

    // Within the leaf's slack just past the sphere
    for (int axis = 0; axis < 3; ++axis)
    {
      glm::vec3 past = light.position;
      past[axis] += random.below(2) == 0 ? range * 1.00004f : -range * 1.00004f;
      samples.push_back(past);
    }
  }

  // That an interior node's bounds hold the sphere of each leaf below it
  void checkBounds(const Scene& scene,
                   const Buffer& buffer,
                   const std::span<const vke::LightSphere> lights,
                   const uint32_t i,
                   const uint32_t end)
  {
    const shader::LightNode& node = buffer.nodes[i];

    for (uint32_t j = i + 1; j < node.next && j < end; ++j)
    {
      if (buffer.nodes[j].light < 0)
      {
        continue;
      }

      const vke::LightSphere& light = lights[buffer.nodes[j].light];
      const glm::vec3 least = glm::max(light.position - light.range, glm::vec3(std::numeric_limits<float>::lowest()));
      const glm::vec3 most = glm::min(light.position + light.range, glm::vec3(std::numeric_limits<float>::max()));
      check(glm::all(glm::lessThanEqual(node.boundsMin, least)) &&
            glm::all(glm::greaterThanEqual(node.boundsMax, most)),
            scene.name, "an interior node's bounds hold its lights' spheres");
    }
  }

  // A node's links and values, in the tree from first to end
  void checkNode(const Scene& scene,
                 const Buffer& buffer,
                 const uint32_t i,
                 const uint32_t first,
                 const uint32_t end)
  {
    const shader::LightNode& node = buffer.nodes[i];
    check(node.next > i && node.next <= end, scene.name, "a skip link goes forward and stays in its tree");
    check(i != first || node.next == end, scene.name, "the root's skip link ends the tree");
    check(!glm::any(glm::isnan(node.boundsMin)) && !glm::any(glm::isnan(node.boundsMax)), scene.name, "a NaN");

    if (node.light >= 0)
    {
      check(node.next == i + 1, scene.name, "a leaf's skip link is the next node");
      return;
    }

    // Two subtrees that meet and fill it
    const uint32_t second = i + 1 < end ? buffer.nodes[i + 1].next : end;
    check(second < node.next && second < end && buffer.nodes[second].next == node.next, scene.name,
          "an interior node's subtrees");
  }

  // Every node's form and bounds, and one leaf for each light with a range
  void checkTree(const Scene& scene,
                 const Buffer& buffer,
                 const std::span<const vke::LightSphere> lights,
                 const uint32_t first,
                 const uint32_t count)
  {
    const auto ranged = static_cast<size_t>(std::ranges::count_if(lights, [](const auto& l) { return l.range > 0; }));
    check(count == (ranged == 0 ? 0 : 2 * ranged - 1), scene.name, "a tree of n lights has 2n - 1 nodes");
    std::vector<int> leaves(lights.size(), 0);

    for (uint32_t i = first; i < first + count; ++i)
    {
      checkNode(scene, buffer, i, first, first + count);

      if (const int light = buffer.nodes[i].light; light >= 0)
      {
        ++leaves[light];
      }
      else
      {
        checkBounds(scene, buffer, lights, i, first + count);
      }
    }

    for (size_t light = 0; light < lights.size(); ++light)
    {
      check(leaves[light] == (lights[light].range > 0.0f ? 1 : 0), scene.name, "one leaf per ranged light");
    }
  }

  // The earliest place in the walk any invocation waits at, as shadeHierarchyLights (HitShading.glsl) finds it
  [[nodiscard]] uint32_t earliestPlace(const std::span<const shader::LightTypeWalk> walks)
  {
    uint32_t first = 0xFFFFFFFFu;

    for (const shader::LightTypeWalk& walk : walks)
    {
      first = std::min(first, walk.place);
    }

    return first;
  }

  // What each invocation of a walk in step found, against walking alone
  void checkAsAlone(const Scene& scene,
                    const Buffer& buffer,
                    const std::span<const glm::vec3> positions,
                    const bool spot,
                    const std::span<const std::vector<uint32_t>> found)
  {
    std::vector<uint32_t> alone;

    for (size_t i = 0; i < positions.size(); ++i)
    {
      lightsAt(buffer, positions[i], spot, alone);
      check(found[i] == alone, scene.name, "a walk in step finds what a walk alone does");
    }
  }

  // Invocations that shade in step, as a subgroup does, are each given what a walk alone finds, and each light in one
  // step for all that reach it
  void checkInStepWalk(const Scene& scene,
                       const Buffer& buffer,
                       const std::span<const glm::vec3> positions,
                       const bool spot)
  {
    const shader::LightNodes tree { buffer.nodes.data() };
    const shader::LightWords lists { buffer.words.data() };
    const auto next = [&](shader::LightTypeWalk& walk, const glm::vec3& position) {
      return shader::nextLightOfType(tree, lists, buffer.pointNodes, buffer.spotNodes, buffer.pointRangeless, walk,
                                     position);
    };

    std::vector<shader::LightTypeWalk> walks(positions.size(),
      shader::startLightTypeWalk(buffer.pointNodes, buffer.spotNodes, buffer.pointRangeless, buffer.spotRangeless,
                                 spot));
    std::vector<int> waiting;

    for (size_t i = 0; i < walks.size(); ++i)
    {
      waiting.push_back(next(walks[i], positions[i]));
    }

    std::vector<std::vector<uint32_t>> found(positions.size());
    std::vector<uint32_t> steps;

    for (uint32_t first = earliestPlace(walks); first != 0xFFFFFFFFu; first = earliestPlace(walks))
    {
      std::vector<uint32_t> shaded;

      for (size_t i = 0; i < walks.size(); ++i)
      {
        if (walks[i].place == first)
        {
          shaded.push_back(static_cast<uint32_t>(waiting[i]));
          found[i].push_back(static_cast<uint32_t>(waiting[i]));
          waiting[i] = next(walks[i], positions[i]);
        }
      }

      check(std::ranges::count(shaded, shaded.front()) == std::ssize(shaded), scene.name, "a step shades one light");
      steps.push_back(shaded.front());
    }

    checkAsAlone(scene, buffer, positions, spot, found);

    std::ranges::sort(steps);
    check(std::ranges::adjacent_find(steps) == steps.end(), scene.name, "a light is shaded in one step");
  }

  void checkScene(Random& random,
                  const Scene& scene)
  {
    vke::LightHierarchy hierarchy;
    hierarchy.build(scene.points, scene.spots);
    const Buffer buffer = bufferOf(hierarchy);

    const int failures = g_failures;
    checkTree(scene, buffer, scene.points, 0, buffer.pointNodes);
    checkTree(scene, buffer, scene.spots, buffer.pointNodes, buffer.spotNodes);

    // A walk of a malformed tree may not end
    if (g_failures != failures)
    {
      return;
    }

    std::vector<glm::vec3> samples { glm::vec3(0.0f) };
    const size_t lights = scene.points.size() + scene.spots.size();

    for (size_t i = 0; i < std::min<size_t>(lights, 60); ++i)
    {
      const size_t index = lights <= 60 ? i : random.below(static_cast<uint32_t>(lights));
      samplesAround(random, index < scene.points.size() ? scene.points[index]
                                                        : scene.spots[index - scene.points.size()], samples);
    }

    for (const glm::vec3& sample : samples)
    {
      checkPoint(scene, buffer, sample);
    }

    for (size_t first = 0; first + 8 <= samples.size() && first < 400; first += 8)
    {
      const std::span together = std::span(samples).subspan(first, 8);
      checkInStepWalk(scene, buffer, together, false);
      checkInStepWalk(scene, buffer, together, true);
    }

    // The same lights give the same buffer, whatever was built before
    vke::LightHierarchy used;
    used.build(scene.spots, scene.points);
    used.build(scene.points, scene.spots);
    const Buffer again = bufferOf(used);
    check(again.words == buffer.words && again.pointNodes == buffer.pointNodes, scene.name, "a build is determined");
  }

  // A light anywhere within side of center, its range from range / 4 to range, or none
  void addLights(Random& random,
                 Scene& scene,
                 const uint32_t count,
                 const glm::vec3& center,
                 const float side,
                 const float range)
  {
    for (uint32_t i = 0; i < count; ++i)
    {
      const glm::vec3 position = center + glm::vec3(random.uniform(-side, side), random.uniform(-side, side),
                                                    random.uniform(-side, side));
      const float reach = random.below(8) == 0 ? 0.0f : random.uniform(range * 0.25f, range);
      (random.below(2) == 0 ? scene.points : scene.spots).push_back({ position, reach });
    }
  }

  void checkRandomScenes(Random& random)
  {
    for (int i = 0; i < 120; ++i)
    {
      Scene scene { .name = "random " + std::to_string(i) };
      const float side = random.logUniform(0.1f, 1000.0f);
      addLights(random, scene, random.below(i % 10 == 0 ? 400 : 60), random.direction() * (side * 2.0f), side,
                side * random.logUniform(0.01f, 3.0f));
      checkScene(random, scene);
    }
  }

  void checkFewLights(Random& random)
  {
    const vke::LightSphere near { { 1.0f, 2.0f, 3.0f }, 4.0f };
    const vke::LightSphere far { { -100.0f, -2.0f, 30.0f }, 2.0f };
    const vke::LightSphere endless { { 5.0f, 5.0f, 5.0f }, 0.0f };

    checkScene(random, { "no lights", {}, {} });
    checkScene(random, { "one point", { near }, {} });
    checkScene(random, { "one spot", {}, { near } });
    checkScene(random, { "two", { near, far }, { far, near } });
    checkScene(random, { "none ranged", { endless, endless, endless }, { endless } });
    checkScene(random, { "mixed", { endless, near, endless, far }, { far, endless } });

    vke::LightHierarchy hierarchy;
    hierarchy.build({}, {});
    check(hierarchy.getSlotCount() == 0, "no lights", "the buffer is empty");
  }

  // Lights at one position, at coordinates where floats are far apart, with ranges whose squares underflow or overflow,
  // and spaced at every scale
  void checkHardScenes(Random& random)
  {
    Scene together { .name = "coincident" };
    together.points.assign(100, { { -3.0f, 7.0f, -11.0f }, 5.0f });
    together.spots.assign(33, { { -3.0f, 7.0f, -11.0f }, 0.5f });
    checkScene(random, together);

    for (const float place : { -1e6f, 1e9f, -1e18f, 1e30f, 3e38f })
    {
      Scene scene { .name = "coordinates near " + std::to_string(place) };
      addLights(random, scene, 40, glm::vec3(place, -place, place), std::abs(place) * 1e-6f, std::abs(place) * 1e-6f);
      addLights(random, scene, 40, glm::vec3(place), 5.0f, 8.0f);
      checkScene(random, scene);
    }

    for (const float range : { 1e-44f, 1e-30f, 1e-22f, 1e-19f, 1e-6f, 1e6f, 1e19f, 2e19f, 1e30f, 3e38f })
    {
      Scene scene { .name = "range " + std::to_string(std::log10(range)) };
      addLights(random, scene, 30, glm::vec3(0.0f), std::min(range, 1e30f), range);
      addLights(random, scene, 30, glm::vec3(-20.0f), 5.0f, range);
      addLights(random, scene, 30, glm::vec3(0.0f), 5.0f, 3.0f);
      checkScene(random, scene);
    }

    Scene spread { .name = "every scale" };

    for (float at = 1e-30f; at < 1e37f; at *= 3.0f)
    {
      spread.points.push_back({ { at, 0.0f, 0.0f }, at * 0.1f });
    }

    checkScene(random, spread);
  }

  void checkWarmBuilds(Random& random)
  {
    Scene scene { .name = "warm" };
    addLights(random, scene, 2000, glm::vec3(0.0f), 100.0f, 10.0f);
    vke::LightHierarchy hierarchy;
    std::vector<vke::LightNode> written(2 * 2000);
    hierarchy.build(scene.points, scene.spots);

    for (vke::LightSphere& light : scene.points)
    {
      light.position = -light.position;
    }

    const size_t before = allocationCount();

    for (int i = 0; i < 3; ++i)
    {
      hierarchy.build(scene.points, scene.spots);
      hierarchy.write(written.data());
      hierarchy.build(std::span(scene.points).first(scene.points.size() / 2), {});
    }

    check(allocationCount() == before, scene.name, "a warm build allocates nothing");
  }

  // The nodes a walk visits for a position, both trees
  [[nodiscard]] uint32_t visits(const Buffer& buffer,
                                const glm::vec3& position)
  {
    uint32_t count = 0;

    for (const bool spot : { false, true })
    {
      const uint32_t first = spot ? buffer.pointNodes : 0u;
      const uint32_t end = first + (spot ? buffer.spotNodes : buffer.pointNodes);

      for (uint32_t node = first; node < end; ++count)
      {
        node = shader::lightNodeHolds(buffer.nodes[node], position) ? node + 1 : buffer.nodes[node].next;
      }
    }

    return count;
  }

  // The least of a few builds after the first, which allocates
  [[nodiscard]] double warmBuildMilliseconds(vke::LightHierarchy& hierarchy,
                                             const Scene& scene)
  {
    hierarchy.build(scene.points, scene.spots);
    double least = std::numeric_limits<double>::max();

    for (int i = 0; i < 3; ++i)
    {
      const auto start = std::chrono::steady_clock::now();
      hierarchy.build(scene.points, scene.spots);
      const std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
      least = std::min(least, time.count());
    }

    return least;
  }

  // For the record: half points and half spots at one density, scattered, in clusters and in a grid
  void report(Random& random)
  {
    for (const uint32_t count : { 64u, 128u, 1000u, 10000u })
    {
      for (const char* kind : { "scattered", "clustered", "grid" })
      {
        Scene scene { .name = kind };
        const float side = 5.0f * std::cbrt(static_cast<float>(count));
        const auto wide = static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(count))));
        glm::vec3 cluster(0.0f);

        for (uint32_t i = 0; i < count; ++i)
        {
          cluster = i % 50 == 0 ? random.direction() * (side * 2.0f) : cluster;
          glm::vec3 position = random.direction() * random.uniform(0.0f, side);

          if (kind == std::string("clustered"))
          {
            position = cluster + random.direction() * random.uniform(0.0f, 4.0f);
          }
          else if (kind == std::string("grid"))
          {
            position = { 4.0f * static_cast<float>(i % wide), 2.0f, 4.0f * static_cast<float>(i / wide) };
          }

          (i % 2 == 0 ? scene.points : scene.spots).push_back({ position, random.uniform(3.0f, 8.0f) });
        }

        vke::LightHierarchy hierarchy;
        const double time = warmBuildMilliseconds(hierarchy, scene);
        const Buffer buffer = bufferOf(hierarchy);
        uint64_t visited = 0;

        for (int i = 0; i < 1000; ++i)
        {
          const auto& lights = i % 2 == 0 ? scene.points : scene.spots;
          const vke::LightSphere& light = lights[random.below(static_cast<uint32_t>(lights.size()))];
          visited += visits(buffer, light.position + random.direction() * random.uniform(0.0f, light.range));
        }

        std::cout << count << ' ' << kind << " lights: built in " << time << " ms, "
                  << static_cast<double>(visited) / 1000.0 << " nodes visited a point\n";
      }
    }
  }

} // namespace

int main()
{
  Random random;

  // No walk on the CPU shows the slack missing: it is for the GPU, which may round a distance otherwise
  check(shader::lightLeafSlack == 1.0001f, "leaf", "a leaf keeps its slack");

  checkFewLights(random);
  checkHardScenes(random);
  checkRandomScenes(random);
  checkWarmBuilds(random);

  // Nor may a walk of the trees the report builds
  if (g_failures == 0)
  {
    report(random);
  }

  std::cout << (g_failures == 0 ? "The light hierarchy checks passed\n"
                                : std::to_string(g_failures) + " checks failed\n");

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
