// Headless checks of what orders and paces a volume surface's first build (VolumeLoading.h): the chunk order for views,
// the bounded job queue, the frame's mesh time budget with a fake clock, and the pending share near a point. No engine,
// no GPU, no threads: ctest runs this.
#include "source/components/assets/volume/VolumeLoading.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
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
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  // A view at eye looking along direction
  vke::VolumeView viewFrom(const glm::vec3 eye,
                           const glm::vec3 direction,
                           const vke::ViewMask mask = vke::ViewMask::fromSlot(0))
  {
    glm::mat4 projection = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 1000.0f);
    projection[1][1] *= -1.0f;

    return { mask, projection * glm::lookAt(eye, eye + direction, glm::vec3(0.0f, 1.0f, 0.0f)), eye };
  }

  vke::AABB boxAt(const glm::vec3 center)
  {
    return { center - 0.5f, center + 0.5f };
  }

  std::vector<vke::ChunkViewpoint> viewpoints(const std::vector<vke::VolumePlacement>& placements,
                                              const std::vector<vke::VolumeView>& views)
  {
    std::vector<vke::ChunkViewpoint> out;
    vke::makeChunkViewpoints(placements, views, out);

    return out;
  }

  const vke::VolumePlacement identity { glm::mat4(1.0f), vke::ViewMask::all() };

  const glm::vec3 forward { 0.0f, 0.0f, 1.0f };

  void checkKeyOrder()
  {
    const auto looking = viewpoints({ identity }, { viewFrom(glm::vec3(0.0f), forward) });
    const auto key = [&looking](const glm::vec3 center) { return vke::chunkLoadKey(boxAt(center), looking); };

    check(key({ 0, 0, 5 }) < key({ 0, 0, 20 }), "nearer chunks come first");
    check(key({ 0, 0, 0 }) == 0.0f, "the chunk around the camera comes before all");
    check(key({ 0, 0, 10 }) < key({ 0, 0, -10 }), "at one distance a visible chunk comes before a hidden one");
    check(key({ 0, 0, -3 }) < key({ 0, 0, 20 }), "a hidden chunk much nearer comes before a visible one");
    check(key({ 0, 0, -10 }) < key({ 0, 0, 40 }), "so hidden chunks are not left to the end");

    check(vke::chunkLoadKey(boxAt({ 3, 4, 5 }), {}) == 0.0f, "without a view the order given stands");
    check(vke::chunkLoadPriority(0.0f) < 0 && vke::chunkLoadPriority(4.0f) > vke::chunkLoadPriority(400.0f) &&
            vke::chunkLoadPriority(1.0e30f) > -2000,
          "pool priorities stay below an edit's and fall with distance");
  }

  void checkViewpoints()
  {
    const glm::vec3 eye(0.0f);
    const vke::AABB ahead = boxAt({ 0, 0, 10 });
    const vke::AABB behind = boxAt({ 0, 0, -10 });
    const auto keys = [&](const std::vector<vke::ChunkViewpoint>& points) {
      return std::pair(vke::chunkLoadKey(ahead, points), vke::chunkLoadKey(behind, points));
    };

    const auto both = keys(viewpoints({ identity }, { viewFrom(eye, forward), viewFrom(eye, -forward) }));
    check(both.first == both.second, "a chunk visible in any view counts as visible");

    const vke::VolumePlacement firstViewOnly { glm::mat4(1.0f), vke::ViewMask::fromSlot(0) };
    const auto masked = keys(viewpoints(
      { firstViewOnly }, { viewFrom(eye, forward), viewFrom(eye, -forward, vke::ViewMask::fromSlot(1)) }));
    check(masked.first < masked.second, "a view the submission leaves out sees nothing");

    const auto mirrored = keys(viewpoints({ { glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)),
                                              vke::ViewMask::all() } },
                                          { viewFrom(eye, forward) }));
    check(mirrored.second < mirrored.first, "a mirrored surface is ordered where it is drawn");

    const auto scaled = viewpoints({ { glm::scale(glm::mat4(1.0f), glm::vec3(3.0f)), vke::ViewMask::all() } },
                                   { viewFrom(eye, forward) });
    check(vke::chunkLoadKey(ahead, scaled) == 9.0f * 9.5f * 3.0f * 9.5f * 3.0f / 9.0f,
          "distances are in world units under a scale");

    const auto twice = keys(viewpoints(
      { identity, { glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 20.0f)), vke::ViewMask::all() } },
      { viewFrom(eye, forward) }));
    check(twice.first == 90.25f && twice.second == 90.25f, "a surface submitted twice takes its nearer placement");

    check(viewpoints({ { glm::mat4(0.0f), vke::ViewMask::all() } }, { viewFrom(eye, forward) }).empty(),
          "a flattened placement has no viewpoint");
    check(vke::chunkLoadKey(ahead, {}, 1.0e30f) == 1.0e30f, "and its surface can be ranked behind all others");

    // A camera beside the chunk behind, of a view that does not draw the surface
    const vke::VolumeView elsewhere = viewFrom({ 0, 0, -10 }, forward, vke::ViewMask::fromSlot(1));
    const auto drawn = keys(viewpoints({ firstViewOnly }, { elsewhere, viewFrom(eye, forward) }));
    check(drawn.first < drawn.second, "a view that does not draw the surface does not order it");
    check(keys(viewpoints({ firstViewOnly }, { elsewhere })).second == 0.0f, "unless no view does");
    check(viewpoints(std::vector<vke::VolumePlacement>(100, identity), { viewFrom(eye, forward) }).size() ==
            vke::s_maxChunkViewpoints,
          "viewpoints are bounded");
  }

  std::shared_ptr<vke::ChunkJob> firstJob(const uint32_t chunk)
  {
    auto job = std::make_shared<vke::ChunkJob>();
    job->chunk = chunk;
    job->firstBuild = true;

    return job;
  }

  void checkJobQueue()
  {
    vke::VolumeJobQueue queue;
    std::vector<std::shared_ptr<vke::ChunkJob>> jobs;

    for (uint32_t chunk = 0; chunk < 10; ++chunk)
    {
      jobs.push_back(firstJob(chunk));
      queue.add(jobs.back());
    }

    // Chunk c ranks by its distance from the chunk at position
    float position = 9.0f;
    std::vector<uint32_t> submitted;
    const auto release = [&] {
      queue.submitNearest(
        3, [&](const vke::ChunkJob& job) { return std::abs(static_cast<float>(job.chunk) - position); },
        [&](const std::shared_ptr<vke::ChunkJob>& job, const float) { submitted.push_back(job->chunk); });
    };

    release();
    check(submitted == std::vector<uint32_t>({ 9, 8, 7 }), "the nearest jobs are submitted, nearest first");
    release();
    check(submitted.size() == 3 && queue.outstandingCount() == 3, "the window holds back the rest");

    position = 0.0f;
    queue.delivered(*jobs[9]);
    queue.delivered(*jobs[9]);
    release();
    check(submitted.back() == 0, "a camera that moved changes what comes next");

    jobs[1]->firstBuild = false;
    queue.delivered(*jobs[8]);
    release();
    check(submitted.back() == 2, "a job an edit took over is dropped");

    for (int round = 0; round < 10; ++round)
    {
      std::ranges::for_each(jobs, [&queue](const auto& job) { queue.delivered(*job); });
      release();
    }

    check(submitted.size() == 9 && queue.waitingCount() == 0, "every job is submitted once, the farthest too");
  }

  void checkJobQueueClear()
  {
    vke::VolumeJobQueue queue;
    queue.add(firstJob(1));
    queue.clear();
    check(queue.waitingCount() == 0 && queue.outstandingCount() == 0, "clear empties the queue");
  }

  using Kind = vke::VolumeMeshPacer::Kind;

  // Builds meshes of the size for as long as the pacer allows in one frame, each taking seconds of the fake clock
  int buildFrame(vke::VolumeMeshPacer& pacer,
                 const double budget,
                 const double seconds,
                 const size_t bytes)
  {
    double now = 100.0;
    int built = 0;
    pacer.beginFrame(budget);

    while (built < 1000 && pacer.allows(Kind::firstBuild, bytes))
    {
      pacer.build(Kind::firstBuild, bytes, [&now] { return now; }, [&] { now += seconds; ++built; });
    }

    return built;
  }

  void checkMeshPacer()
  {
    // Powers of two, so the clock's sums are exact and the budget's edge is where it says
    constexpr double budget = 1.0 / 512.0;
    constexpr double mesh = 1.0 / 8192.0;
    vke::VolumeMeshPacer pacer;

    pacer.beginFrame(budget);
    pacer.beginFrame(budget);
    check(buildFrame(pacer, budget, mesh, 1000) == 1, "the first frame with meshes builds the minimum, idle ones or not");
    check(buildFrame(pacer, budget, mesh, 1000) == 8, "the second spends half the budget");
    check(buildFrame(pacer, budget, mesh, 1000) == 16, "then meshes are built until the budget is spent");
    check(buildFrame(pacer, budget, mesh, 1000) == 16, "and again the next frame");
    check(buildFrame(pacer, 0.0, mesh, 1000) == 1, "a budget of zero still builds one a frame");
    check(buildFrame(pacer, budget, 0.5, 1000) == 1, "so does a machine slower than the budget");

    vke::VolumeMeshPacer faster;
    buildFrame(faster, budget, mesh / 16.0, 1000);
    buildFrame(faster, budget, mesh / 16.0, 1000);
    check(buildFrame(faster, budget, mesh / 16.0, 1000) == 256, "a faster machine builds more");

    vke::VolumeMeshPacer mixed;
    buildFrame(mixed, budget, mesh, 1000);
    buildFrame(mixed, budget, mesh, 1000);
    check(buildFrame(mixed, budget, mesh, 1000) == 16, "warm");
    mixed.beginFrame(budget);
    check(mixed.allows(Kind::firstBuild, 100'000'000), "the first mesh of a frame is let through whatever its size");
    double now = 0.0;
    mixed.build(Kind::firstBuild, 1000, [&now] { return now; }, [&now] { now += mesh; });
    check(!mixed.allows(Kind::firstBuild, 2'000'000), "a huge mesh that would overrun waits for the next frame");
    check(mixed.allows(Kind::firstBuild, 1000), "while a small one still fits");

    for (uint32_t i = 0; i < vke::s_minimumEditMeshes; ++i)
    {
      check(mixed.allows(Kind::edit, 100'000'000), "an edit's minimum is let through after the budget went elsewhere");
      mixed.build(Kind::edit, 1000, [&now] { return now; }, [&now] { now += 1.0; });
    }

    check(!mixed.allows(Kind::edit, 1000) && !mixed.allows(Kind::firstBuild, 1000), "then nothing more");
    mixed.beginFrame(budget);
    mixed.build(Kind::edit, 1000, [&now] { return now; }, [&now] { now += 1.0; });
    check(mixed.allows(Kind::firstBuild, 1000), "a frame spent on edits still builds one of the first build");
  }

  // Creations that throw, as those the device has no memory for do, each after seconds of the fake clock
  int failFrame(vke::VolumeMeshPacer& pacer,
                const Kind kind,
                const double budget,
                const double seconds)
  {
    double now = 0.0;
    int failed = 0;
    pacer.beginFrame(budget);

    while (failed < 1000 && pacer.allows(kind, 1000))
    {
      try
      {
        pacer.build(kind, 1000, [&now] { return now; }, [&now, seconds] {
          now += seconds;
          throw std::runtime_error("no memory");
        });
      }
      catch (const std::runtime_error&)
      {
        ++failed;
      }
    }

    return failed;
  }

  void checkMeshPacerFailures()
  {
    constexpr double budget = 1.0 / 512.0;
    constexpr double mesh = 1.0 / 8192.0;
    constexpr double wait = 1.0 / 64.0;
    vke::VolumeMeshPacer pacer;

    buildFrame(pacer, budget, mesh, 1000);
    buildFrame(pacer, budget, mesh, 1000);
    check(failFrame(pacer, Kind::firstBuild, budget, wait) == 1, "a mesh that waits for memory and fails ends the frame's");
    check(failFrame(pacer, Kind::edit, budget, wait) == static_cast<int>(vke::s_minimumEditMeshes),
          "edits that fail stop at their minimum");
    check(buildFrame(pacer, budget, mesh, 1000) == 16, "failures leave the prediction as it was");
  }

  void checkPendingShareNear()
  {
    // Chunks of one unit in a row along x
    const auto bounds = [](const uint32_t chunk) {
      return vke::AABB { glm::vec3(static_cast<float>(chunk), 0.0f, 0.0f),
                         glm::vec3(static_cast<float>(chunk) + 1.0f, 1.0f, 1.0f) };
    };
    const auto share = [&bounds](const float x, const float radius) {
      const auto isPending = [](const uint32_t chunk) { return chunk >= 4; };

      return vke::pendingShareNear(8, { x, 0.5f, 0.5f }, radius, bounds, isPending);
    };

    check(share(0.5f, 2.0f) == 0.0f, "nothing pending near the point");
    check(share(4.0f, 0.5f) == 0.5f, "the share of the chunks within the radius");
    check(share(7.5f, 0.1f) == 1.0f, "all of them pending");
    check(share(100.0f, 1.0f) == 0.0f, "no chunk that near");
    check(share(3.0f, 0.0f) == 0.0f && share(4.5f, 0.0f) == 1.0f,
          "a radius of zero asks about the chunks at the point");
    check(share(0.0f, 1000.0f) == 0.5f, "a large radius is the whole surface");
  }

} // namespace

int main()
{
  checkKeyOrder();
  checkViewpoints();
  checkJobQueue();
  checkJobQueueClear();
  checkMeshPacer();
  checkMeshPacerFailures();
  checkPendingShareNear();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
