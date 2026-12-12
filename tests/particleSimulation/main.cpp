#include <source/components/assets/AssetManager.h>
#include <source/components/assets/particleSystems/ParticleEmitterClock.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

// Scripted GPU checks of the particle simulation at a fixed 1/60 s step: spawn counts against the CPU clock, a full
// system keeping its live particles, dead slots reused, a prewarm, a freeze, a restart, and 1,000 small systems beside
// one of 65,536. Alive counts are read back frames late, so every check runs a few frames after its systems stopped
// changing. Prints PASS or FAIL for each and exits non-zero on a failure.
namespace {

  constexpr float STEP = 1.0f / 60.0f;
  constexpr uint32_t LAST_FRAME = 200;
  constexpr uint32_t MANY_SYSTEMS = 1000;
  constexpr uint32_t MANY_PARTICLES = 100;
  constexpr uint32_t LARGE_PARTICLES = 65536;

  int g_failures = 0;

  void expect(const bool condition,
              const std::string& what)
  {
    std::cout << (condition ? "PASS: " : "FAIL: ") << what << std::endl;

    g_failures += condition ? 0 : 1;
  }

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
    std::shared_ptr<vke::ParticleSystem> large;
    std::vector<std::shared_ptr<vke::ParticleSystem>> many;

    vke::ParticleEmitterClock rateReference;
    vke::ParticleEmitterClock burstReference;
    vke::ParticleEmitterClock skippedReference;
    uint32_t rateSpawned = 0;
    uint32_t skippedSpawned = 0;
    uint32_t burstSpawned = 0;
    uint32_t frozenAlive = 0;
  };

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

  // A prewarm spawns 500 over 5 s of which the youngest 100 are still alive, and fewer than the capacity of 150
  vke::ParticleEmitterDescription prewarmDescription()
  {
    vke::ParticleEmitterDescription description = longLived(150);
    description.duration = 5.0f;
    description.looping = true;
    description.prewarm = true;
    description.rate = 100.0f;
    description.lifetime = { 1.0f, 1.0f };

    return description;
  }

  Systems createSystems(vke::AssetManager& assets)
  {
    Systems systems {
      .rate = assets.createParticleSystem(rateDescription(), 1),
      .skipped = assets.createParticleSystem(rateDescription(), 6),
      .bursts = assets.createParticleSystem(burstsDescription(), 2),
      .full = assets.createParticleSystem(fullDescription(), 3),
      .prewarm = assets.createParticleSystem(prewarmDescription(), 4),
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

    const float burstStep = frame < 10 ? STEP : 0.0f;

    systems.large->advance(burstStep);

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

    for (const auto* system : { &systems.rate, &systems.bursts, &systems.full, &systems.prewarm, &systems.large })
    {
      renderer3D.renderParticleSystem(*system, model);
    }

    for (const auto& system : systems.many)
    {
      renderer3D.renderParticleSystem(system, model);
    }
  }

  vke::EngineConfig createEngineConfig(const bool raster)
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

  void runScript(const bool raster)
  {
    vke::VulkanEngine renderer(createEngineConfig(raster));

    const auto sceneView = renderer.getRenderingManager()->createView({ .name = "Scene View", .camera = renderer.getCamera() });

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    Systems systems = createSystems(*renderer.getAssetManager());

    const auto renderer3D = renderer.getRenderingManager()->getRenderer3D();

    uint32_t frame = 0;

    for (; renderer.isActive() && frame <= LAST_FRAME; ++frame)
    {
      advanceSystems(systems, frame);
      checkSystems(systems, frame);
      submitSystems(*renderer3D, systems, frame);

      renderer.render();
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

// --raster turns ray tracing off
int main(const int argc,
         char** argv)
{
  const bool raster = argc == 2 && std::strcmp(argv[1], "--raster") == 0;

  if (argc > 2 || (argc == 2 && !raster))
  {
    std::cerr << "Usage: particleSimulation [--raster]\n";
    return EXIT_FAILURE;
  }

  // A failed assertion or an abort must end the run, not wait on a dialog
  suppressCrashDialogs();

  try
  {
    runScript(raster);
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  std::cout << (g_failures == 0 ? "All checks passed" : std::to_string(g_failures) + " checks failed") << std::endl;

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
