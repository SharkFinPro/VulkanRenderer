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

  void checkValidation()
  {
    check(vke::findParticleEmitterProblems(vke::ParticleEmitterDescription {}).empty(), "default description is valid");

    vke::ParticleEmitterDescription d = make();
    d.maxParticles = 0;
    checkOneProblem(d, "maxParticles 0");

    d = make();
    d.maxParticles = vke::MAX_PARTICLE_CAPACITY + 1;
    checkOneProblem(d, "maxParticles above cap");

    d = make();
    d.maxParticles = vke::MAX_PARTICLE_CAPACITY;
    check(vke::findParticleEmitterProblems(d).empty(), "maxParticles at cap is valid");

    d = make();
    d.duration = 0.0f;
    checkOneProblem(d, "duration 0");

    d = make();
    d.duration = NAN_VALUE;
    checkOneProblem(d, "duration NaN");

    d = make();
    d.rate = -1.0f;
    checkOneProblem(d, "negative rate");

    d = make();
    d.bursts.assign(9, vke::ParticleBurst { 0.1f, 1 });
    checkOneProblem(d, "9 bursts");

    d = make();
    d.bursts.push_back(vke::ParticleBurst { 1.0f, 1 });
    checkOneProblem(d, "burst at time == duration");

    d = make();
    d.bursts.push_back(vke::ParticleBurst { 0.5f, 0 });
    checkOneProblem(d, "burst count 0");

    d = make();
    d.shape.radius = -1.0f;
    checkOneProblem(d, "negative radius");

    d = make();
    d.shape.coneAngle = 3.14159265358979f;
    checkOneProblem(d, "coneAngle == pi");

    d = make();
    d.shape.boxSize = glm::vec3 { 1.0f, -1.0f, 1.0f };
    checkOneProblem(d, "negative box size");

    d = make();
    d.speed = vke::ParticleRange { 3.0f, 2.0f };
    checkOneProblem(d, "range min > max");

    d = make();
    d.lifetime = vke::ParticleRange { 0.0f, 1.0f };
    checkOneProblem(d, "lifetime min 0");

    d = make();
    d.size = vke::ParticleRange { -0.1f, 0.2f };
    checkOneProblem(d, "negative size");

    d = make();
    d.colorOverLife.assign(9, vke::ParticleColorKey {});
    checkOneProblem(d, "9 color keys");

    d = make();
    d.colorOverLife = { vke::ParticleColorKey { 0.5f, glm::vec4 { 1.0f } }, vke::ParticleColorKey { 0.2f, glm::vec4 { 1.0f } } };
    checkOneProblem(d, "unsorted color key times");

    d = make();
    d.sizeOverLife = { vke::ParticleCurveKey { 0.0f, 1.0f }, vke::ParticleCurveKey { 1.5f, 1.0f } };
    checkOneProblem(d, "key time above 1");

    d = make();
    d.colorOverLife = { vke::ParticleColorKey { 0.0f, glm::vec4 { 1.0f, 1.0f, 1.0f, 2.0f } } };
    checkOneProblem(d, "alpha above 1");

    d = make();
    d.sizeOverLife = { vke::ParticleCurveKey { 0.0f, -1.0f } };
    checkOneProblem(d, "negative size curve value");

    d = make();
    d.speedOverLife = { vke::ParticleCurveKey { 0.0f, -1.0f } };
    checkOneProblem(d, "negative speed curve value");

    d = make();
    d.drag = -0.5f;
    checkOneProblem(d, "negative drag");

    d = make();
    d.constantForce = glm::vec3 { 0.0f, INF, 0.0f };
    checkOneProblem(d, "infinite constant force");

    d = make();
    d.flipbook.rows = 0;
    checkOneProblem(d, "flipbook rows 0");

    d = make();
    d.maxParticles = 0;
    d.rate = -1.0f;
    d.drag = -1.0f;
    check(vke::findParticleEmitterProblems(d).size() == 3, "three problems reported as three");

    bool threw = false;

    try
    {
      vke::validateParticleEmitterDescription(make());
    }
    catch (const std::invalid_argument&)
    {
      threw = true;
    }

    check(!threw, "validate does not throw for a valid description");

    threw = false;
    std::string message;

    try
    {
      vke::validateParticleEmitterDescription(d);
    }
    catch (const std::invalid_argument& e)
    {
      threw = true;
      message = e.what();
    }

    check(threw, "validate throws invalid_argument for an invalid description");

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

  void checkClock()
  {
    vke::ParticleEmitterDescription bad = make();
    bad.duration = 0.0f;
    check(throwsInvalid([&] { vke::ParticleEmitterClock clock(bad); }), "constructor throws for an invalid description");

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
      check(clock.advance(1.0f) == 5, "emission is capped at maxParticles");
    }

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

  // Edges: exact step boundaries, exact cycle ends, caps with bursts and steps too large for an integer.
  void checkClockEdges()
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

    {
      vke::ParticleEmitterDescription d = make();
      d.rate = 100.0f;
      d.maxParticles = 20;
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 15 });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(0.1f) == 20, "rate and bursts together are capped");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.bursts.push_back(vke::ParticleBurst { 0.0f, 4'000'000'000u });
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1e30f) == 1000, "a huge step is capped, not wrapped");
    }

    {
      vke::ParticleEmitterDescription d = make();
      d.looping = false;
      d.rate = 3e38f;
      d.duration = 1e30f;
      vke::ParticleEmitterClock clock(d);
      check(clock.advance(1e30f) == 1000, "a huge rate is capped, not wrapped");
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
  checkValidation();
  checkClock();
  checkClockEdges();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
