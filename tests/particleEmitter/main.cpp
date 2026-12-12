// Headless checks of the particle emitter description's validation and the emission clock. No engine, no GPU: ctest
// runs this.
#include "components/assets/particleSystems/ParticleEmitterClock.h"
#include "components/assets/particleSystems/ParticleEmitterDescription.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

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

  bool nearly(const float a,
            const float b)
  {
    return std::fabs(a - b) < 1e-4f;
  }

  constexpr float INF = std::numeric_limits<float>::infinity();
  constexpr float NAN_VALUE = std::numeric_limits<float>::quiet_NaN();

  vke::ParticleEmitterDescription make()
  {
    vke::ParticleEmitterDescription d;
    d.rate = 10.0f;
    d.duration = 1.0f;
    d.maxParticles = 1000;
    return d;
  }

  // Exactly one problem expected
  void checkOneProblem(const vke::ParticleEmitterDescription& d,
                       const char* name)
  {
    const std::vector<std::string> problems = vke::findParticleEmitterProblems(d);
    check(problems.size() == 1, name);
  }

  using Description = vke::ParticleEmitterDescription;

  // Each breaks one rule of a valid description, so it must report exactly one problem.
  struct OneProblemCase {
    const char* name;
    void (*breakRule)(Description&);
  };

  const OneProblemCase ONE_PROBLEM_CASES[] {
    { "maxParticles 0", [](Description& d) { d.maxParticles = 0; } },
    { "maxParticles above cap", [](Description& d) { d.maxParticles = vke::MAX_PARTICLE_CAPACITY + 1; } },
    { "duration 0", [](Description& d) { d.duration = 0.0f; } },
    { "duration NaN", [](Description& d) { d.duration = NAN_VALUE; } },
    { "negative rate", [](Description& d) { d.rate = -1.0f; } },
    { "9 bursts", [](Description& d) { d.bursts.assign(9, vke::ParticleBurst { 0.1f, 1 }); } },
    { "burst at time == duration", [](Description& d) { d.bursts.push_back(vke::ParticleBurst { 1.0f, 1 }); } },
    { "burst count 0", [](Description& d) { d.bursts.push_back(vke::ParticleBurst { 0.5f, 0 }); } },
    { "negative radius", [](Description& d) { d.shape.radius = -1.0f; } },
    { "coneAngle == pi", [](Description& d) { d.shape.coneAngle = 3.14159265358979f; } },
    { "negative box size", [](Description& d) { d.shape.boxSize = glm::vec3 { 1.0f, -1.0f, 1.0f }; } },
    { "range min > max", [](Description& d) { d.speed = vke::ParticleRange { 3.0f, 2.0f }; } },
    { "lifetime min 0", [](Description& d) { d.lifetime = vke::ParticleRange { 0.0f, 1.0f }; } },
    { "negative size", [](Description& d) { d.size = vke::ParticleRange { -0.1f, 0.2f }; } },
    { "9 color keys", [](Description& d) { d.colorOverLife.assign(9, vke::ParticleColorKey {}); } },
    { "unsorted color key times", [](Description& d) {
      d.colorOverLife = { vke::ParticleColorKey { 0.5f, glm::vec4 { 1.0f } },
                          vke::ParticleColorKey { 0.2f, glm::vec4 { 1.0f } } };
    } },
    { "key time above 1", [](Description& d) {
      d.sizeOverLife = { vke::ParticleCurveKey { 0.0f, 1.0f }, vke::ParticleCurveKey { 1.5f, 1.0f } };
    } },
    { "alpha above 1", [](Description& d) {
      d.colorOverLife = { vke::ParticleColorKey { 0.0f, glm::vec4 { 1.0f, 1.0f, 1.0f, 2.0f } } };
    } },
    { "negative size curve value", [](Description& d) { d.sizeOverLife = { vke::ParticleCurveKey { 0.0f, -1.0f } }; } },
    { "negative speed curve value", [](Description& d) {
      d.speedOverLife = { vke::ParticleCurveKey { 0.0f, -1.0f } };
    } },
    { "negative drag", [](Description& d) { d.drag = -0.5f; } },
    { "negative velocity stretch", [](Description& d) { d.velocityStretch = -0.1f; } },
    { "infinite velocity stretch", [](Description& d) { d.velocityStretch = INF; } },
    { "NaN velocity stretch", [](Description& d) { d.velocityStretch = NAN_VALUE; } },
    { "infinite constant force", [](Description& d) { d.constantForce = glm::vec3 { 0.0f, INF, 0.0f }; } },
    { "flipbook rows 0", [](Description& d) { d.flipbook.rows = 0; } }
  };

  void checkValidationRules()
  {
    check(vke::findParticleEmitterProblems(Description {}).empty(), "default description is valid");

    Description atCap = make();
    atCap.maxParticles = vke::MAX_PARTICLE_CAPACITY;
    check(vke::findParticleEmitterProblems(atCap).empty(), "maxParticles at cap is valid");

    for (const OneProblemCase& oneProblemCase : ONE_PROBLEM_CASES)
    {
      Description d = make();
      oneProblemCase.breakRule(d);
      checkOneProblem(d, oneProblemCase.name);
    }
  }

  // The thrown message, or empty when validation does not throw invalid_argument
  std::string validationMessage(const Description& d)
  {
    try
    {
      vke::validateParticleEmitterDescription(d);
    }
    catch (const std::invalid_argument& e)
    {
      return e.what();
    }

    return {};
  }

  void checkValidationReport()
  {
    Description d = make();
    d.maxParticles = 0;
    d.rate = -1.0f;
    d.drag = -1.0f;
    check(vke::findParticleEmitterProblems(d).size() == 3, "three problems reported as three");

    check(validationMessage(make()).empty(), "validate does not throw for a valid description");

    const std::string message = validationMessage(d);
    check(!message.empty(), "validate throws invalid_argument for an invalid description");

    bool containsAll = true;

    for (const std::string& problem : vke::findParticleEmitterProblems(d))
    {
      containsAll = containsAll && message.find(problem) != std::string::npos;
    }

    check(containsAll, "exception message contains each problem");
  }

  template <typename Fn>
  bool throwsInvalid(Fn&& fn)
  {
    try
    {
      fn();
    }
    catch (const std::invalid_argument&)
    {
      return true;
    }

    return false;
  }

  // Rate emission, its carried fraction and the step argument
  void checkClockRate()
  {
    vke::ParticleEmitterDescription bad = make();
    bad.duration = 0.0f;
    check(throwsInvalid([&] { vke::ParticleEmitterClock clock(bad); }),
          "constructor throws for an invalid description");

    {
      vke::ParticleEmitterClock clock(make());
      check(clock.advance(1.0f) == 10, "rate 10 for 1 s emits 10");
    }

    {
      vke::ParticleEmitterClock clock(make());
      uint32_t total = 0;

      for (int i = 0; i < 100; ++i)
      {
        total += clock.advance(0.01f);
      }

      check(total == 10, "100 steps of 0.01 s at rate 10 emit 10 in total");
    }

    {
      vke::ParticleEmitterClock clock(make());
      check(clock.advance(0.25f) == 2, "carry: 0.25 s at rate 10 emits 2");
      check(clock.advance(0.25f) == 3, "carry: next 0.25 s emits 3");
    }

    {
      vke::ParticleEmitterClock clock(make());
      check(clock.advance(0.3f) == 3, "advance before zero step");
      const float t = clock.getTime();
      check(clock.advance(0.0f) == 0, "advance(0) returns 0");
      check(clock.getTime() == t, "advance(0) leaves time unchanged");
      check(throwsInvalid([&] { (void)clock.advance(-1.0f); }), "negative seconds throw");
      check(throwsInvalid([&] { (void)clock.advance(NAN_VALUE); }), "NaN seconds throw");
      check(throwsInvalid([&] { (void)clock.advance(INF); }), "infinite seconds throw");
      check(clock.getTime() == t, "throwing advance leaves time unchanged");
    }
  }

  // Bursts within a cycle and across cycles
  void checkClockBursts()
  {
    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 7 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.1f) == 7, "burst at 0 fires on the first step");
      check(clock.advance(0.1f) == 0, "burst at 0 does not fire again in the same cycle");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.5f, 4 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.4f) == 0, "burst at 0.5 does not fire in an earlier step");
      check(clock.advance(0.2f) == 4, "burst at 0.5 fires in the step crossing it");
      check(clock.advance(0.3f) == 0, "burst at 0.5 does not fire after crossing");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.5f, 1 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(2.5f) == 2, "looping long step fires the burst once per cycle crossed");
      check(nearly(clock.getTime(), 0.5f), "looping long step ends at 0.5");
    }

    {
      vke::ParticleEmitterClock clock(make());
      check(clock.advance(3.0f) == 30, "looping 3 s step emits 30");
      check(clock.isEmitting(), "looping emitter keeps emitting");
      check(!clock.isFinished(0), "looping emitter is never finished");
    }
  }

  // A non-looping emitter ends after its duration
  void checkClockOneShot()
  {
    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      vke::ParticleEmitterClock clock(d);
      check(clock.isEmitting(), "non-looping emitter emits at the start");
      check(clock.advance(3.0f) == 10, "non-looping 3 s step emits only over the duration");
      check(nearly(clock.getTime(), 3.0f), "non-looping time is not wrapped");
      check(!clock.isEmitting(), "non-looping emitter stops emitting past its duration");
      check(clock.advance(1.0f) == 0, "non-looping emitter emits nothing further");
      check(!clock.isFinished(5), "not finished while particles are alive");
      check(clock.isFinished(0), "finished past duration with none alive");
      clock.play();
      check(nearly(clock.getTime(), 0.0f) && clock.isEmitting(), "play on a finished emitter starts a new cycle");
      check(clock.advance(0.5f) == 5, "a replayed non-looping emitter emits again");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.5f, 3 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.6f) == 3, "non-looping burst fires once");
      check(clock.advance(0.6f) == 0, "non-looping burst does not fire again");
    }
  }

  // stop, play, restart and a long step
  void checkClockPlayback()
  {
    {
      vke::ParticleEmitterDescription d = make();
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 5 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.2f) == 7, "rate and burst add up");
      clock.stop();
      check(!clock.isPlaying() && !clock.isEmitting(), "stop stops emitting");
      check(clock.advance(0.5f) == 0, "stopped clock emits nothing");
      check(nearly(clock.getTime(), 0.7f), "time keeps advancing while stopped");
      clock.play();
      check(clock.isPlaying(), "play resumes");
      check(nearly(clock.getTime(), 0.0f), "play after stop restarts at time 0");
      check(clock.advance(0.1f) == 6, "play fires the time-0 burst again");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 0.0f;
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.4f) == 0, "advance with no rate emits nothing");
      clock.play();
      check(nearly(clock.getTime(), 0.4f), "play while playing changes nothing");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 2 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.25f) == 4, "first step before restart");
      clock.restart();
      check(nearly(clock.getTime(), 0.0f), "restart resets time");
      check(clock.advance(0.25f) == 4, "restart resets the carry and refires the burst");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 1000.0f;
      d.maxParticles = 5;
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1.0f) == 1000, "a long step keeps its rate past maxParticles");
    }
  }

  // setDescription on a running clock
  void checkClockDescription()
  {
    {
      vke::ParticleEmitterDescription d = make();
      d.duration = 2.0f;
      vke::ParticleEmitterClock clock(d);
      (void)clock.advance(1.5f);
      d.duration = 1.0f;
      clock.setDescription(d);
      check(nearly(clock.getTime(), 0.5f), "setDescription wraps a looping time into the new duration");
      check(clock.getDescription().duration == 1.0f, "setDescription replaces the description");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.duration = 2.0f;
      vke::ParticleEmitterClock clock(d);
      (void)clock.advance(1.5f);
      vke::ParticleEmitterDescription invalid = make();
      invalid.rate = -1.0f;
      check(throwsInvalid([&] { clock.setDescription(invalid); }), "setDescription throws for an invalid description");
      check(clock.getDescription().duration == 2.0f, "invalid setDescription keeps the old description");
      check(nearly(clock.getTime(), 1.5f), "invalid setDescription keeps the time");
    }
  }

  // Bursts at exact step and cycle boundaries, and a stopped clock wrapping
  void checkClockBoundaries()
  {
    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.5f, 1 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.25f) == 0, "looping burst not before its time");
      check(clock.advance(0.25f) == 0, "looping burst not in a step ending at its time");
      check(clock.advance(0.25f) == 1, "looping burst in the step starting at its time");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 1 });
      d.bursts.push_back(vke::ParticleBurst { 0.5f, 2 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.5f) == 1, "non-looping step ending at a burst fires only the earlier one");
      check(clock.advance(0.25f) == 2, "non-looping burst in the step starting at its time");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 0.0f;
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 1 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1.0f) == 1, "a whole-cycle step fires the time-0 burst once");
      check(nearly(clock.getTime(), 0.0f), "a whole-cycle step ends at time 0");
      check(clock.advance(1.0f) == 1, "the next whole cycle fires it once again");
    }

    {
      vke::ParticleEmitterClock clock(make());
      clock.stop();
      static_cast<void>(clock.advance(2.25f));
      check(nearly(clock.getTime(), 0.25f), "a stopped looping clock wraps its time");
    }
  }

  // Caps with bursts, steps too large for an integer, and replaying
  void checkClockCaps()
  {
    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 100.0f;
      d.maxParticles = 20;
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 15 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.1f) == 25, "rate and bursts add up past maxParticles");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 4'000'000'000u });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1e30f) == UINT32_MAX, "a huge step saturates, not wraps");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      d.rate = 3e38f;
      d.duration = 1e30f;
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1e30f) == UINT32_MAX, "a huge rate saturates, not wraps");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      d.rate = 1.5f;
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1.0f) == 1, "one-shot emits the whole part");
      clock.play();
      check(clock.advance(0.5f) == 0, "replaying drops the previous cycle's carried fraction");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      vke::ParticleEmitterClock clock(d);
      static_cast<void>(clock.advance(0.5f));
      d.duration = 0.25f;
      clock.setDescription(d);
      check(nearly(clock.getTime(), 0.5f) && !clock.isEmitting(), "a shorter one-shot keeps its time and ends");
    }
  }
}

int main()
{
  checkValidationRules();
  checkValidationReport();
  checkClockRate();
  checkClockBursts();
  checkClockOneShot();
  checkClockPlayback();
  checkClockDescription();
  checkClockBoundaries();
  checkClockCaps();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
