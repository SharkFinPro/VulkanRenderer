// Headless checks of the smoke motion: the shader's own functions compiled as C++, moving alike wherever the system
// stands, and Smoke.comp passing them the offset from the system. No engine, no GPU: ctest runs this.
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/trigonometric.hpp>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <string>

namespace shader {
  using namespace glm;
#include "shaders/SmokeMotion.glsl"
} // namespace shader

namespace {

  int g_checks = 0;
  int g_failures = 0;

  // SmokeSystem's defaults
  constexpr float SPREAD_FACTOR = 0.3f;
  constexpr float MAX_SPREAD_DISTANCE = 7.0f;
  constexpr float WIND_STRENGTH = 0.4f;

  constexpr float STEP = 0.02f;
  constexpr int LIFETIME_STEPS = 400;

  // Floats near 1000 are 6e-5 apart, and each step rounds the world position to that
  constexpr float TOLERANCE = 0.02f;

  const glm::vec3 ORIGIN(0.0f);
  const glm::vec3 FAR_AWAY(1000.0f, 0.0f, -1000.0f);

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

  bool isFinite(const glm::vec3& v)
  {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
  }

  struct Particle {
    glm::vec3 position;
    glm::vec3 velocity;
    float ttl = 0.0f;
  };

  // One step of Smoke.comp for a living particle
  void step(Particle& particle,
            const glm::vec3& systemPosition)
  {
    particle.ttl += STEP;

    const glm::vec3 offset = particle.position - systemPosition;
    const glm::vec3 wind = shader::smokeWind(offset, particle.ttl, WIND_STRENGTH);
    const glm::vec3 spread = shader::smokeSpreadForce(offset, particle.ttl, SPREAD_FACTOR, MAX_SPREAD_DISTANCE);

    particle.velocity += (wind + spread) * STEP;
    particle.position += particle.velocity * STEP;
  }

  // Runs the same particle at the origin and far from it, comparing the offsets; returns the last one at the origin
  glm::vec3 checkSameEverywhere(const glm::vec3& startOffset,
                                const glm::vec3& velocity,
                                const std::string& name)
  {
    Particle near { .position = ORIGIN + startOffset, .velocity = velocity };
    Particle far { .position = FAR_AWAY + startOffset, .velocity = velocity };

    float worst = 0.0f;
    bool finite = true;

    for (int i = 0; i < LIFETIME_STEPS; i++)
    {
      step(near, ORIGIN);
      step(far, FAR_AWAY);

      finite = finite && isFinite(near.position) && isFinite(near.velocity) && isFinite(far.position)
               && isFinite(far.velocity);
      worst = glm::max(worst, glm::length((far.position - FAR_AWAY) - near.position));
    }

    check(finite, name + ": finite over the lifetime");
    check(worst < TOLERANCE, name + ": the same offsets wherever the system stands");

    return near.position;
  }

  void checkMotion()
  {
    const glm::vec3 last = checkSameEverywhere({ 1.0f, 0.0f, 0.0f }, glm::vec3(0.0f), "a particle at +x");
    check(last.x > 1.0f, "a particle at +x is pushed further along +x");

    const glm::vec3 force = shader::smokeSpreadForce({ 1.0f, 0.0f, 0.0f }, 2.0f, SPREAD_FACTOR, MAX_SPREAD_DISTANCE);
    check(force.x > 0.0f && force.y == 0.0f && force.z == 0.0f, "the spread force points away from the source");

    for (int i = 0; i < 16; i++)
    {
      const float seed = static_cast<float>(i) * 0.37f;

      checkSameEverywhere(shader::smokeInitialOffset(seed), shader::smokeInitialVelocity(seed),
                          "newborn " + std::to_string(i));
    }
  }

  void checkRange()
  {
    // The pull grows with the distance past the range and outweighs the spread, at most 0.5, from 10 units past it
    const glm::vec3 offsets[] = { { 20.0f, 0.0f, 0.0f }, { -18.0f, 12.0f, 3.0f }, { 0.0f, 0.0f, -30.0f } };

    for (const auto& offset : offsets)
    {
      const glm::vec3 force = shader::smokeSpreadForce(offset, 4.0f, SPREAD_FACTOR, MAX_SPREAD_DISTANCE);
      check(glm::dot(force, offset) < 0.0f, "past the range the force points back to the source");
    }

    // Just past the range the pull only weakens the spread
    const glm::vec3 offset(-8.0f, 4.0f, 1.0f);
    const glm::vec3 pull = shader::smokeSpreadForce(offset, 4.0f, SPREAD_FACTOR, MAX_SPREAD_DISTANCE)
                           - shader::smokeSpreadForce(offset, 4.0f, SPREAD_FACTOR, 100.0f);

    check(glm::dot(glm::normalize(pull), glm::normalize(offset)) < -0.999f, "the range's pull is toward the source");
  }

  void checkNewborn()
  {
    // The offset the shader computes for a particle born on a far system's center
    const glm::vec3 zero = (glm::vec3(0.0f) + FAR_AWAY) - FAR_AWAY;

    for (int i = 0; i <= LIFETIME_STEPS; i++)
    {
      const float ttl = static_cast<float>(i) * STEP;
      const glm::vec3 direction = shader::smokeSpreadDirection(zero, ttl);

      check(isFinite(direction) && std::abs(glm::length(direction) - 1.0f) < 1e-4f,
            "a zero offset has a unit direction at ttl " + std::to_string(ttl));
      check(isFinite(shader::smokeSpreadForce(zero, ttl, SPREAD_FACTOR, MAX_SPREAD_DISTANCE))
            && isFinite(shader::smokeWind(zero, ttl, WIND_STRENGTH)),
            "a zero offset has finite forces at ttl " + std::to_string(ttl));
    }
  }

  void checkShaderWiring()
  {
    std::ifstream file(VKE_SMOKE_COMP);
    const std::string source { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };

    const auto found = [&source](const char* pattern) {
      return std::regex_search(source, std::regex(pattern));
    };

    check(!source.empty(), "Smoke.comp is readable");
    check(found(R"(vec3 offset = position - smoke\.systemPosition;)"), "Smoke.comp measures from the system");
    check(found(R"(smokeWind\(offset,)"), "the wind takes the offset");
    check(found(R"(smokeSpreadForce\(offset,)"), "the spread force takes the offset");
    check(!found(R"(smoke(Wind|SpreadDirection|SpreadForce)\s*\(\s*position\b)"), "no motion takes the position");
    check(found(R"(position = smokeInitialOffset\(seed\) \+ smoke\.systemPosition;)"),
          "a respawned particle starts at the system");
    check(!found(R"(position\.x \+ position\.y)"), "the respawn seed is not taken from the position");
  }

} // namespace

int main()
{
  checkMotion();
  checkRange();
  checkNewborn();
  checkShaderWiring();

  std::cout << g_checks - g_failures << '/' << g_checks << " smoke motion checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
