#include "../common/testConfig.h"
#include "Bounds.h"
#include "Checks.h"
#include "Exclusion.h"
#include "Finish.h"
#include "FogScene.h"
#include "Motion.h"
#include "Profile.h"
#include "RoomScene.h"
#include "Sort.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/particleSystems/ParticleEmitterClock.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

// Scripted GPU checks of the particle simulation at a fixed 1/60 s step: spawn counts against the CPU clock, a full
// system keeping its live particles, dead slots reused, a prewarm, a freeze, a restart, and 1,000 small systems beside
// one of 65,536, and particle readbacks: two systems with one seed hold the same particles, another seed different
// ones, and advance(0) leaves every particle as it was. Alive counts and readbacks arrive frames late, so every check
// runs a few frames after its systems stopped changing. Prints PASS or FAIL for each and exits non-zero on a failure.
// Motion.cpp checks particle motion against the C++ mirror of the step; Bounds.cpp checks the world bounds a system
// reports and that a system behind the camera is not drawn; Sort.cpp that the sort each of two views runs on an alpha
// system's live particles lists them far to near for that view; Finish.cpp that a one-shot system submitted every
// frame reports isFinished; Exclusion.cpp that particles stay out of exclusion volumes.
// --profile N instead measures N frames of 100,000 live particles (Profile.cpp).
namespace {
  int g_failures = 0;
}

void expect(const bool condition,
            const std::string& what)
{
  std::cout << (condition ? "PASS: " : "FAIL: ") << what << std::endl;

  g_failures += condition ? 0 : 1;
}

int failureCount()
{
  return g_failures;
}

namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t LAST_FRAME = 200;
  constexpr uint32_t MANY_SYSTEMS = 1000;
  constexpr uint32_t MANY_PARTICLES = 100;
  constexpr uint32_t LARGE_PARTICLES = 65536;

  // Particles that outlive the script, from one cycle that ends long after it
  vke::ParticleEmitterDescription longLived(const uint32_t capacity)
  {
    vke::ParticleEmitterDescription description;
    description.maxParticles = capacity;
    description.duration = 100.0f;
    description.looping = false;
    description.rate = 0.0f;
    description.lifetime = { 100.0f, 100.0f };
    description.speed = { 0.1f, 0.2f };
    description.size = { 0.05f, 0.05f };

    return description;
  }

  vke::ParticleEmitterDescription burst(const uint32_t count)
  {
    vke::ParticleEmitterDescription description = longLived(count);
    description.duration = 1.0f;
    description.bursts = { { 0.0f, count } };

    return description;
  }

  struct Systems {
    std::shared_ptr<vke::ParticleSystem> rate;
    std::shared_ptr<vke::ParticleSystem> skipped; // submitted on even frames only
    std::shared_ptr<vke::ParticleSystem> bursts;
    std::shared_ptr<vke::ParticleSystem> full;
    std::shared_ptr<vke::ParticleSystem> prewarm;
    std::shared_ptr<vke::ParticleSystem> longPrewarm; // particles outlive the duration
    std::shared_ptr<vke::ParticleSystem> latePrewarm; // advanced before it is first submitted
    std::shared_ptr<vke::ParticleSystem> large;
    std::vector<std::shared_ptr<vke::ParticleSystem>> many;

    // Two systems with one seed and a third with another, read back after the same steps
    std::shared_ptr<vke::ParticleSystem> twinA;
    std::shared_ptr<vke::ParticleSystem> twinB;
    std::shared_ptr<vke::ParticleSystem> otherSeed;

    vke::ParticleEmitterClock rateReference;
    vke::ParticleEmitterClock burstReference;
    vke::ParticleEmitterClock skippedReference;
    uint32_t rateSpawned = 0;
    uint32_t skippedSpawned = 0;
    uint32_t burstSpawned = 0;
    uint32_t frozenAlive = 0;

    using Readback = std::optional<std::vector<vke::ParticleSnapshot>>;
    Readback twinAParticles;
    Readback twinBParticles;
    Readback otherSeedParticles;
    Readback frozenFirst;
    Readback frozenSecond;
  };

  // Moving, dragged, curved and spread: every term of the step shows in the particles
  vke::ParticleEmitterDescription twinDescription()
  {
    vke::ParticleEmitterDescription description = longLived(2000);
    description.duration = 1.0f;
    description.looping = true;
    description.rate = 200.0f;
    description.lifetime = { 1.0f, 3.0f };
    description.speed = { 1.0f, 3.0f };
    description.shape.type = vke::ParticleEmitterShape::sphere;
    description.gravityMultiplier = 0.5f;
    description.drag = 0.5f;
    description.speedOverLife = { { 0.0f, 1.0f }, { 1.0f, 0.25f } };

    return description;
  }

  vke::ParticleEmitterDescription rateDescription()
  {
    vke::ParticleEmitterDescription description = longLived(10000);
    description.rate = 120.0f;

    return description;
  }

  vke::ParticleEmitterDescription burstsDescription()
  {
    vke::ParticleEmitterDescription description = longLived(1000);
    description.duration = 1.0f;
    description.bursts = { { 0.0f, 50 }, { 0.5f, 70 } };

    return description;
  }

  // Every particle lives 2 s, so the system stays full until then
  vke::ParticleEmitterDescription fullDescription()
  {
    vke::ParticleEmitterDescription description = burst(100);
    description.lifetime = { 2.0f, 2.0f };

    return description;
  }

  // 200 a second living 0.1 s, about 20 alive at a time once there are dead slots
  vke::ParticleEmitterDescription streamDescription()
  {
    vke::ParticleEmitterDescription description = longLived(100);
    description.duration = 1.0f;
    description.looping = true;
    description.rate = 200.0f;
    description.lifetime = { 0.1f, 0.1f };

    return description;
  }

  // 100 a second, prewarmed, with room to spare
  vke::ParticleEmitterDescription prewarmDescription(const float duration,
                                                     const float lifetime)
  {
    vke::ParticleEmitterDescription description = longLived(static_cast<uint32_t>(150.0f * lifetime));
    description.duration = duration;
    description.looping = true;
    description.prewarm = true;
    description.rate = 100.0f;
    description.lifetime = { lifetime, lifetime };

    return description;
  }

  Systems createSystems(vke::AssetManager& assets)
  {
    Systems systems {
      .rate = assets.createParticleSystem(rateDescription(), 1),
      .skipped = assets.createParticleSystem(rateDescription(), 6),
      .bursts = assets.createParticleSystem(burstsDescription(), 2),
      .full = assets.createParticleSystem(fullDescription(), 3),
      .prewarm = assets.createParticleSystem(prewarmDescription(5.0f, 1.0f), 4),
      .longPrewarm = assets.createParticleSystem(prewarmDescription(1.0f, 5.0f), 7),
      .latePrewarm = assets.createParticleSystem(prewarmDescription(5.0f, 1.0f), 8),
      .large = assets.createParticleSystem(burst(LARGE_PARTICLES), 5),
      .many = {},
      .rateReference = vke::ParticleEmitterClock(rateDescription()),
      .burstReference = vke::ParticleEmitterClock(burstsDescription()),
      .skippedReference = vke::ParticleEmitterClock(rateDescription())
    };

    for (uint32_t i = 0; i < MANY_SYSTEMS; ++i)
    {
      systems.many.push_back(assets.createParticleSystem(burst(MANY_PARTICLES), 100 + i));
    }

    systems.twinA = assets.createParticleSystem(twinDescription(), 7);
    systems.twinB = assets.createParticleSystem(twinDescription(), 7);
    systems.otherSeed = assets.createParticleSystem(twinDescription(), 8);

    return systems;
  }

  // The rate system emits for 2 s, then freezes; the reference clock takes the same steps
  void advanceRate(Systems& systems,
                   const uint32_t frame)
  {
    const float seconds = frame < 120 ? STEP : 0.0f;

    systems.rate->advance(seconds);
    systems.rateSpawned += systems.rateReference.advance(seconds);

    if (frame == 170)
    {
      systems.rate->restart();
    }
  }

  void advanceBursts(Systems& systems,
                     const uint32_t frame)
  {
    const float seconds = frame < 72 ? STEP : 0.0f;

    systems.bursts->advance(seconds);
    systems.burstSpawned += systems.burstReference.advance(seconds);
  }

  void advanceSystems(Systems& systems,
                      const uint32_t frame)
  {
    advanceRate(systems, frame);
    advanceBursts(systems, frame);

    // Advanced every frame but simulated every other one, so each simulated step catches up on two
    const float skippedSeconds = frame < 61 ? STEP : 0.0f;

    systems.skipped->advance(skippedSeconds);
    systems.skippedSpawned += systems.skippedReference.advance(skippedSeconds);

    if (frame == 30)
    {
      systems.full->setDescription(streamDescription());
    }

    systems.full->advance(STEP);

    // Frozen from the start: only the prewarm step spawns
    systems.prewarm->advance(0.0f);
    systems.longPrewarm->advance(0.0f);
    systems.latePrewarm->advance(frame == 0 ? 4.0f : 0.0f);

    const float burstStep = frame < 10 ? STEP : 0.0f;

    systems.large->advance(burstStep);

    for (const auto* system : { &systems.twinA, &systems.twinB, &systems.otherSeed })
    {
      (*system)->advance(STEP);
    }

    for (const auto& system : systems.many)
    {
      system->advance(burstStep);
    }
  }

  void checkRateAndFreeze(Systems& systems,
                          const uint32_t frame)
  {
    if (frame == 130)
    {
      const uint32_t alive = systems.rate->getAliveCount();

      expect(alive == systems.rateSpawned, "rate emission spawns what the CPU clock emits (" + std::to_string(alive) +
                                           " alive, " + std::to_string(systems.rateSpawned) + " emitted)");
      expect(std::abs(static_cast<int>(systems.rateSpawned) - 240) <= 1, "120 a second for 2 s is 240 (+-1)");

      systems.frozenAlive = alive;
    }

    if (frame == 165)
    {
      expect(systems.rate->getAliveCount() == systems.frozenAlive && systems.frozenAlive > 0,
             "advance(0) keeps the alive count over 35 frames");
    }

    if (frame == 180)
    {
      expect(systems.rate->getAliveCount() == 0, "a restart empties the system");
    }
  }

  void checkSkipped(const Systems& systems,
                    const uint32_t frame)
  {
    if (frame == 80)
    {
      const uint32_t alive = systems.skipped->getAliveCount();

      expect(alive == systems.skippedSpawned && alive > 0,
             "a system submitted every other frame keeps every particle across the skipped frames (" +
             std::to_string(alive) + " alive, " + std::to_string(systems.skippedSpawned) + " emitted)");
    }
  }

  // Same particles, bit for bit, in some order; withSlots also requires each in the same slot
  bool sameParticles(std::vector<vke::ParticleSnapshot> a,
                     std::vector<vke::ParticleSnapshot> b,
                     const bool withSlots)
  {
    // Bit patterns, so -0 differs from 0 and a NaN still sorts
    const auto fields = [withSlots](const vke::ParticleSnapshot& p) {
      const auto bits = [](const float value) { return std::bit_cast<uint32_t>(value); };

      return std::make_tuple(bits(p.random), bits(p.age), bits(p.lifetime), bits(p.position.x), bits(p.position.y),
                             bits(p.position.z), bits(p.velocity.x), bits(p.velocity.y), bits(p.velocity.z),
                             bits(p.size), bits(p.rotation), bits(p.angularVelocity), withSlots ? p.slot : 0u);
    };

    const auto byFields = [&fields](const vke::ParticleSnapshot& l, const vke::ParticleSnapshot& r) {
      return fields(l) < fields(r);
    };

    std::ranges::sort(a, byFields);
    std::ranges::sort(b, byFields);

    return std::ranges::equal(a, b, [&fields](const vke::ParticleSnapshot& l, const vke::ParticleSnapshot& r) {
      return fields(l) == fields(r);
    });
  }

  void collect(vke::ParticleSystem& system,
               Systems::Readback& into)
  {
    if (!into)
    {
      into = system.takeReadback();
    }
  }

  void requestReadbacks(Systems& systems,
                        const uint32_t frame)
  {
    if (frame == 60)
    {
      systems.twinA->requestReadback();
      systems.twinB->requestReadback();
      systems.otherSeed->requestReadback();
    }

    // Frozen from frame 120 to the restart at 170
    if (frame == 125 || frame == 150)
    {
      systems.rate->requestReadback();
    }

    collect(*systems.twinA, systems.twinAParticles);
    collect(*systems.twinB, systems.twinBParticles);
    collect(*systems.otherSeed, systems.otherSeedParticles);
    collect(*systems.rate, frame < 150 ? systems.frozenFirst : systems.frozenSecond);
  }

  void checkDeterminism(const Systems& systems,
                        const uint32_t frame)
  {
    if (frame != 75)
    {
      return;
    }

    const bool read = systems.twinAParticles && systems.twinBParticles && systems.otherSeedParticles;

    expect(read && !systems.twinAParticles->empty(), "readbacks of three systems arrive (" +
           std::to_string(read ? systems.twinAParticles->size() : 0) + " live particles)");
    expect(read && sameParticles(*systems.twinAParticles, *systems.twinBParticles, false),
           "two systems with one seed hold the same particles, bit for bit");
    expect(read && !sameParticles(*systems.twinAParticles, *systems.otherSeedParticles, false),
           "another seed gives other particles");
  }

  void checkFrozenBuffer(const Systems& systems,
                         const uint32_t frame)
  {
    if (frame != 165)
    {
      return;
    }

    const bool read = systems.frozenFirst && systems.frozenSecond && !systems.frozenFirst->empty();

    expect(read && sameParticles(*systems.frozenFirst, *systems.frozenSecond, true),
           "advance(0) leaves every particle and its slot unchanged over 25 frames");
  }

  void checkBursts(const Systems& systems,
                   const uint32_t frame)
  {
    if (frame == 85)
    {
      expect(systems.burstSpawned == 120 && systems.bursts->getAliveCount() == 120,
             "bursts of 50 and 70 spawn 120 (" + std::to_string(systems.bursts->getAliveCount()) + " alive)");
    }
  }

  void checkFull(const Systems& systems,
                 const uint32_t frame)
  {
    const uint32_t alive = systems.full->getAliveCount();

    if (frame == 90)
    {
      expect(alive == 100, "a full system keeps its live particles and drops new spawns (" + std::to_string(alive) +
                           " of 100 alive)");
    }

    if (frame == 180)
    {
      expect(alive >= 10 && alive <= 30, "dead slots are reused once the first particles die (" +
                                         std::to_string(alive) + " alive, about 20 expected)");
    }
  }

  void checkPrewarm(const Systems& systems,
                    const uint32_t frame)
  {
    if (frame == 20)
    {
      // The oldest of the 100 is born a hair short of its 1 s lifetime and may round to dead
      const uint32_t alive = systems.prewarm->getAliveCount();

      expect(alive == 99 || alive == 100,
             "a prewarm keeps the 100 particles still alive and spends no slot on the dead ones (" +
             std::to_string(alive) + " alive)");

      const uint32_t longAlive = systems.longPrewarm->getAliveCount();

      expect(longAlive == 499 || longAlive == 500,
             "a prewarm whose particles outlive the duration starts with all 500 of them (" +
             std::to_string(longAlive) + " alive)");

      const uint32_t lateAlive = systems.latePrewarm->getAliveCount();

      expect(lateAlive == 99 || lateAlive == 100,
             "a prewarm advanced by 4 s before its first submission keeps its rate (" + std::to_string(lateAlive) +
             " alive)");
    }
  }

  void checkScale(const Systems& systems,
                  const uint32_t frame)
  {
    if (frame != 30)
    {
      return;
    }

    uint32_t complete = 0;

    for (const auto& system : systems.many)
    {
      complete += system->getAliveCount() == MANY_PARTICLES ? 1 : 0;
    }

    expect(complete == MANY_SYSTEMS, std::to_string(complete) + " of 1000 systems hold their 100 particles");
    expect(systems.large->getAliveCount() == LARGE_PARTICLES,
           "one system holds 65536 particles (" + std::to_string(systems.large->getAliveCount()) + " alive)");
  }

  void checkSystems(Systems& systems,
                    const uint32_t frame)
  {
    checkRateAndFreeze(systems, frame);
    checkBursts(systems, frame);
    checkSkipped(systems, frame);
    checkFull(systems, frame);
    checkPrewarm(systems, frame);
    checkScale(systems, frame);
    checkDeterminism(systems, frame);
    checkFrozenBuffer(systems, frame);
  }

  void submitSystems(vke::Renderer3D& renderer3D,
                     const Systems& systems,
                     const uint32_t frame)
  {
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), { 0.0f, 0.0f, 5.0f });

    if (frame % 2 == 0)
    {
      renderer3D.renderParticleSystem(systems.skipped, model);
    }

    for (const auto* system : { &systems.rate, &systems.bursts, &systems.full, &systems.prewarm, &systems.longPrewarm,
                                &systems.latePrewarm, &systems.large })
    {
      renderer3D.renderParticleSystem(*system, model);
    }

    for (const auto& system : systems.many)
    {
      renderer3D.renderParticleSystem(system, model);
    }

    for (const auto* system : { &systems.twinA, &systems.twinB, &systems.otherSeed })
    {
      renderer3D.renderParticleSystem(*system, model);
    }
  }

} // namespace

vke::EngineConfig createParticleEngineConfig(const bool raster)
{
  return {
    .window {
      .width = 800,
      .height = 600,
      .title = "Particle Simulation",
      .closeOnEscape = true
    },
    .rendering {
      .rayTracingEnabled = !raster
    }
  };
}

namespace {

  void runScript(const bool raster)
  {
    vke::VulkanEngine renderer(testConfig(createParticleEngineConfig(raster)));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .camera = renderer.getCamera()
    }));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    Systems systems = createSystems(*renderer.getAssetManager());
    MotionChecks motion(*renderer.getAssetManager());
    BoundsChecks bounds(*renderer.getAssetManager());
    SortChecks sort(*renderer.getAssetManager(), *renderer.getRenderingManager());
    FinishChecks finish(*renderer.getAssetManager());
    ExclusionChecks exclusion(*renderer.getAssetManager());

    const auto renderer3D = renderer.getRenderingManager()->getRenderer3D();
    const auto profiler = renderer.getRenderingManager()->getProfiler();

    uint32_t frame = 0;

    for (; renderer.isActive() && frame <= LAST_FRAME; ++frame)
    {
      advanceSystems(systems, frame);
      requestReadbacks(systems, frame);
      motion.step(frame);
      bounds.step(frame);
      sort.step(frame, *sceneView);
      finish.step(frame);
      exclusion.step(frame);
      checkSystems(systems, frame);
      motion.check(frame);
      bounds.check(frame);
      sort.check(frame);
      finish.check(frame);
      exclusion.check(frame);
      submitSystems(*renderer3D, systems, frame);
      motion.submit(*renderer3D);
      bounds.submit(*renderer3D, frame);
      sort.submit(*renderer3D);
      finish.submit(*renderer3D);
      exclusion.submit(*renderer3D);

      renderer.render();

      bounds.afterRender(frame, profiler->getFrameStatistics());
    }

    expect(frame > LAST_FRAME, "the script ran to its end");
  }

  void suppressCrashDialogs()
  {
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif
  }
} // namespace

namespace {
  struct Options {
    bool raster = false;
    bool fogCheck = false;
    bool room = false;
    bool roomInside = false;
    bool noVolumes = false;
    uint32_t profileFrames = 0; // 0: the scripted checks
  };

  // A positive decimal frame count, or 0 when the text is not one
  uint32_t parseFrameCount(const char* text)
  {
    char* end = nullptr;
    const unsigned long value = std::strtoul(text, &end, 10);

    if (*text < '0' || *text > '9' || *end != '\0' || value > 1000000)
    {
      return 0;
    }

    return static_cast<uint32_t>(value);
  }

  // Sets the option a flag without a value names; false for any other argument
  bool takeOption(const char* argument,
                  Options& options)
  {
    const std::pair<const char*, bool*> switches[] {
      { "--raster", &options.raster },
      { "--fog-check", &options.fogCheck },
      { "--room", &options.room },
      { "--room-inside", &options.roomInside },
      { "--no-volumes", &options.noVolumes }
    };

    for (const auto& [name, value] : switches)
    {
      if (std::strcmp(argument, name) == 0)
      {
        *value = true;
        return true;
      }
    }

    return false;
  }

  // One mode at a time, and only the room has volumes to leave out
  bool areCompatible(const Options& options)
  {
    const std::array modes { options.profileFrames > 0, options.fogCheck, options.room, options.roomInside };

    return std::ranges::count(modes, true) <= 1 && (!options.noVolumes || options.room || options.roomInside);
  }

  bool parseArguments(const int argc,
                      char** argv,
                      Options& options)
  {
    for (int i = 1; i < argc; ++i)
    {
      if (std::strcmp(argv[i], "--profile") == 0 && i + 1 < argc)
      {
        options.profileFrames = parseFrameCount(argv[++i]);

        if (options.profileFrames == 0)
        {
          return false;
        }
      }
      else if (!takeOption(argv[i], options))
      {
        return false;
      }
    }

    return areCompatible(options);
  }
}

// --raster turns ray tracing off; --profile N measures N frames of 100,000 live particles instead of the checks,
// --fog-check shows the still scene of FogScene.h instead, and --room or --room-inside that of RoomScene.h, without its
// exclusion volume when --no-volumes is given
int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  Options options;

  if (!parseArguments(argc, argv, options))
  {
    std::cerr << "Usage: particleSimulation [--raster] [--profile N | --fog-check |"
                 " (--room | --room-inside) [--no-volumes]]\n";
    return EXIT_FAILURE;
  }

  // A failed assertion or an abort must end the run, not wait on a dialog
  suppressCrashDialogs();

  try
  {
    if (options.profileFrames != 0)
    {
      runParticleProfile(options.raster, options.profileFrames);
      return EXIT_SUCCESS;
    }

    if (options.fogCheck)
    {
      runFogScene(options.raster);
      return EXIT_SUCCESS;
    }

    if (options.room || options.roomInside)
    {
      runRoomScene(options.raster, options.roomInside, !options.noVolumes);
      return EXIT_SUCCESS;
    }

    runScript(options.raster);
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  const int failures = failureCount();

  std::cout << (failures == 0 ? "All checks passed" : std::to_string(failures) + " checks failed") << std::endl;

  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
