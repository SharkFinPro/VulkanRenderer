// Headless checks of the conservative bounds around a particle system (ParticleBounds.h): particles simulated with the
// C++ mirror of the step stay within the travel bound of their spawn point, every quad corner stays within the half
// extent, the spawn history keeps a superset of its boxes, and the world bounds of local- and world-space systems
// hold the simulated quads. No engine, no GPU: ctest runs this.
#include "components/assets/particleSystems/ParticleBounds.h"
#include "components/assets/particleSystems/ParticleMotion.h"
#include "components/assets/particleSystems/ParticleParams.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

  using vke::AABB;
  using Description = vke::ParticleEmitterDescription;

  constexpr float PI = 3.14159265f;
  constexpr float TOLERANCE = 1e-4f; // relative; float rounding of the summed steps and of the transforms
  constexpr int PARTICLES = 150;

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

  // A fixed-seed generator, so every run draws the same particles
  class Rng {
  public:
    explicit Rng(const uint32_t seed)
      : m_state(seed)
    {
    }

    float next()
    {
      m_state = m_state * 1664525u + 1013904223u;

      return static_cast<float>(m_state >> 8) / 16777216.0f;
    }

    float range(const float low,
                const float high)
    {
      return low + (high - low) * next();
    }

    glm::vec3 unit()
    {
      const float z = range(-1.0f, 1.0f);
      const float angle = range(0.0f, 2.0f * PI);
      const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));

      return { r * std::cos(angle), r * std::sin(angle), z };
    }

  private:
    uint32_t m_state;
  };

  bool contains(const AABB& box,
                const glm::vec3& point)
  {
    const glm::vec3 slack = TOLERANCE * (glm::abs(point) + glm::abs(box.min) + glm::abs(box.max)) + 1e-5f;

    return !box.isEmpty() && glm::all(glm::greaterThanEqual(point, box.min - slack)) &&
           glm::all(glm::lessThanEqual(point, box.max + slack));
  }

  bool contains(const AABB& outer,
                const AABB& inner)
  {
    return contains(outer, inner.min) && contains(outer, inner.max);
  }

  // A point of the shape's spawn volume or surface, in the emitter's local space
  glm::vec3 samplePosition(const vke::ParticleShapeDescription& shape,
                           Rng& rng)
  {
    const bool surface = rng.next() < 0.3f;

    switch (shape.type)
    {
      case vke::ParticleEmitterShape::sphere:
        return rng.unit() * shape.radius * (surface ? 1.0f : std::cbrt(rng.next()));
      case vke::ParticleEmitterShape::cone:
      {
        const float angle = rng.range(0.0f, 2.0f * PI);
        const float disc = surface ? 1.0f : std::sqrt(rng.next());

        return glm::vec3(std::cos(angle), 0.0f, std::sin(angle)) * disc * shape.radius;
      }
      case vke::ParticleEmitterShape::box:
        return glm::vec3(rng.range(-0.5f, 0.5f), rng.range(-0.5f, 0.5f), rng.range(-0.5f, 0.5f)) * shape.boxSize;
      case vke::ParticleEmitterShape::point:
        break;
    }

    return glm::vec3(0.0f);
  }

  Description makeBase()
  {
    Description d;
    d.shape.type = vke::ParticleEmitterShape::point;
    d.shape.radius = 2.0f;
    d.shape.boxSize = { 2.0f, 1.0f, 3.0f };
    d.lifetime = { 0.5f, 2.0f };
    d.speed = { 1.0f, 3.0f };
    d.size = { 0.1f, 0.4f };
    d.velocityStretch = 0.3f;

    return d;
  }

  // Each force and curve alone and together, short and long lifetimes, every shape and facing
  std::vector<Description> makeCases()
  {
    std::vector<Description> cases(8, makeBase());

    cases[0].gravityMultiplier = 1.0f;
    cases[1].shape.type = vke::ParticleEmitterShape::sphere;
    cases[1].constantForce = { 3.0f, -1.0f, 2.0f };
    cases[1].facing = vke::ParticleFacing::horizontal;
    cases[2].shape.type = vke::ParticleEmitterShape::cone;
    cases[2].drag = 0.8f;
    cases[2].noiseStrength = 4.0f;
    cases[2].noiseFrequency = 2.0f;
    cases[2].facing = vke::ParticleFacing::velocity;
    cases[3].shape.type = vke::ParticleEmitterShape::box;
    cases[3].speedOverLife = { { 0.0f, 0.2f }, { 0.5f, 3.0f }, { 1.0f, 1.0f } };
    cases[3].sizeOverLife = { { 0.0f, 0.5f }, { 0.4f, 2.5f }, { 1.0f, 1.0f } };
    cases[3].noiseStrength = 1.0f;
    cases[4].lifetime = { 0.05f, 0.1f };
    cases[4].speed = { 5.0f, 20.0f };
    cases[4].gravityMultiplier = -2.0f;
    cases[4].facing = vke::ParticleFacing::velocity;
    cases[5].lifetime = { 5.0f, 10.0f };
    cases[5].gravityMultiplier = 1.0f;
    cases[5].drag = 0.1f;
    cases[5].speedOverLife = { { 0.0f, 1.0f }, { 1.0f, 4.0f } };
    cases[6].shape.type = vke::ParticleEmitterShape::sphere;
    cases[6].gravityMultiplier = 0.5f;
    cases[6].constantForce = { 0.0f, 2.0f, -1.0f };
    cases[6].drag = 0.3f;
    cases[6].noiseStrength = 2.0f;
    cases[6].speedOverLife = { { 0.0f, 2.0f }, { 1.0f, 0.5f } };
    cases[6].sizeOverLife = { { 0.0f, 3.0f }, { 1.0f, 0.2f } };
    cases[6].facing = vke::ParticleFacing::velocity;
    cases[7].speed = { 0.0f, 0.0f };
    cases[7].noiseStrength = 3.0f;
    cases[7].noiseFrequency = 0.0f;

    return cases;
  }

  std::string label(const Description& d,
                    const size_t index,
                    const std::string& what)
  {
    return what + " (case " + std::to_string(index) + ", lifetime max " +
           std::to_string(d.lifetime.max) + ")";
  }

  // Runs one particle with the mirror: the catch-up to a random age under its lifetime, then random steps (small and
  // as long as the lifetime) while it lives; visit gets every live state
  template<class Visit>
  void simulateParticle(const Description& d,
                        Rng& rng,
                        const glm::vec3& position,
                        const glm::vec3& velocity,
                        Visit&& visit)
  {
    const vke::ParticleForces forces = vke::particleForces(d, static_cast<uint32_t>(rng.next() * 1.0e6f));
    const float lifetime = rng.range(d.lifetime.min, d.lifetime.max);
    const float age = rng.range(0.0f, 0.99f * lifetime);

    vke::ParticleMotion motion = vke::catchUpParticleMotion(forces, { position, 0.0f, velocity, lifetime }, age);

    visit(motion);

    while (true)
    {
      const float dt = rng.next() < 0.5f ? rng.range(0.001f, 0.05f) : rng.range(0.05f, lifetime);

      motion = vke::advanceParticleMotion(forces, motion, dt);

      if (motion.age >= lifetime)
      {
        return;
      }

      visit(motion);
    }
  }

  // The drawn velocity: the stored one scaled by the speed curve at the particle's age
  float drawnSpeed(const Description& d,
                   const vke::ParticleMotion& motion)
  {
    const float t = std::clamp(motion.age / motion.lifetime, 0.0f, 1.0f);

    return glm::length(motion.velocity) * vke::evaluateParticleCurve(d.speedOverLife, t);
  }

  void testSpawnBounds()
  {
    vke::ParticleShapeDescription shape;
    shape.radius = 1.5f;
    shape.boxSize = { 2.0f, 4.0f, 6.0f };

    const std::array<vke::ParticleEmitterShape, 4> types {
      vke::ParticleEmitterShape::point, vke::ParticleEmitterShape::sphere, vke::ParticleEmitterShape::cone,
      vke::ParticleEmitterShape::box
    };
    const std::array<AABB, 4> expected {
      AABB { glm::vec3(0.0f), glm::vec3(0.0f) },
      AABB { glm::vec3(-1.5f), glm::vec3(1.5f) },
      AABB { { -1.5f, 0.0f, -1.5f }, { 1.5f, 0.0f, 1.5f } },
      AABB { { -1.0f, -2.0f, -3.0f }, { 1.0f, 2.0f, 3.0f } }
    };
    Rng rng(11);

    for (size_t i = 0; i < types.size(); ++i)
    {
      shape.type = types[i];

      const AABB bounds = vke::particleSpawnBounds(shape);
      bool inside = true;

      for (int k = 0; k < 500; ++k)
      {
        inside = inside && contains(bounds, samplePosition(shape, rng));
      }

      check(bounds.min == expected[i].min && bounds.max == expected[i].max,
            "spawn bounds of shape " + std::to_string(i) + " are the expected box");
      check(inside, "spawn bounds of shape " + std::to_string(i) + " hold its spawn positions");
    }
  }

  void testCurveMaxima()
  {
    Description d;

    check(vke::particleSpeedCurveMax(d) == 1.0f && vke::particleSizeCurveMax(d) == 1.0f, "no keys: the maximum is 1");

    d.speedOverLife = { { 0.0f, 0.5f }, { 0.5f, 3.0f }, { 1.0f, 2.0f } };
    d.sizeOverLife = { { 0.0f, 0.25f } };

    check(vke::particleSpeedCurveMax(d) == 3.0f, "the speed curve's maximum is its largest key");
    check(vke::particleSizeCurveMax(d) == 0.25f, "the size curve's maximum can be below 1");
  }

  void testAcceleration()
  {
    Description d;
    d.constantForce = { 3.0f, 0.0f, 4.0f };
    d.gravityMultiplier = -2.0f;
    d.noiseStrength = 2.0f;

    const float expected = 5.0f + vke::PARTICLE_GRAVITY * 2.0f + 2.0f * std::sqrt(3.0f);

    check(std::fabs(vke::particleMaxAcceleration(d) - expected) < 1e-4f,
          "the acceleration bound adds the force, gravity and noise");
  }

  void testTravelContainment()
  {
    const std::vector<Description> cases = makeCases();
    Rng rng(7);

    for (size_t c = 0; c < cases.size(); ++c)
    {
      const Description& d = cases[c];
      const float travel = vke::particleMaxTravel(d);
      const float speedMax = vke::particleSpeedCurveMax(d) *
                             (d.speed.max + vke::particleMaxAcceleration(d) * d.lifetime.max);
      bool travelOk = true;
      bool speedOk = true;

      for (int i = 0; i < PARTICLES; ++i)
      {
        const glm::vec3 spawn = samplePosition(d.shape, rng);

        travelOk = travelOk && contains(vke::particleSpawnBounds(d.shape), spawn);

        simulateParticle(d, rng, spawn, rng.unit() * rng.range(d.speed.min, d.speed.max),
                         [&](const vke::ParticleMotion& motion)
        {
          travelOk = travelOk && glm::length(motion.position - spawn) <= travel * (1.0f + TOLERANCE) + 1e-5f;
          speedOk = speedOk && drawnSpeed(d, motion) <= speedMax * (1.0f + TOLERANCE) + 1e-5f;
        });
      }

      check(travelOk, label(d, c, "particles stay within the travel bound"));
      check(speedOk, label(d, c, "drawn speed stays within the speed bound"));
    }
  }

  // The farthest any corner of a quad at the largest size and speed reaches from its center, over random
  // rotations, directions and views; the first sample lies along the view's x axis, where the reach is greatest
  // The drawn world speed is at most the spawn speed and what the forces add, each through its scale: world space
  // scales only the spawn velocity by the model, local space draws the whole velocity through it
  float farthestCorner(const Description& d,
                       const float spawnSpeedScale,
                       const float forceScale,
                       Rng& rng)
  {
    const float size = d.size.max * vke::particleSizeCurveMax(d);
    const float speed = vke::particleSpeedCurveMax(d) *
                        (d.speed.max * spawnSpeedScale + vke::particleMaxAcceleration(d) * d.lifetime.max * forceScale);
    const std::array<glm::vec2, 4> corners { glm::vec2 { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    const auto facing = static_cast<uint32_t>(d.facing);
    float farthest = 0.0f;

    for (int i = 0; i < PARTICLES; ++i)
    {
      const bool first = i == 0;
      const glm::mat4 view = first ? glm::mat4(1.0f)
                                   : glm::lookAt(rng.unit() * 5.0f, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
      const glm::vec3 center = rng.unit() * 3.0f;
      const glm::vec3 velocity = (first ? glm::vec3(1.0f, 0.0f, 0.0f) : rng.unit()) * speed;
      const float rotation = first ? 0.0f : rng.range(0.0f, 2.0f * PI);
      const glm::vec3 viewCenter = glm::vec3(view * glm::vec4(center, 1.0f));

      for (const glm::vec2& corner : corners)
      {
        const glm::vec3 position = vke::particleCornerViewPosition(view, center, velocity, size, rotation, facing,
                                                                   d.velocityStretch, corner);

        farthest = std::max(farthest, glm::length(position - viewCenter));
      }
    }

    return farthest;
  }

  void testHalfExtent()
  {
    const std::array<vke::ParticleFacing, 3> facings {
      vke::ParticleFacing::camera, vke::ParticleFacing::velocity, vke::ParticleFacing::horizontal
    };
    const std::vector<Description> cases = makeCases();
    Rng rng(23);

    for (size_t c = 0; c < cases.size(); ++c)
    {
      for (const vke::ParticleFacing facing : facings)
      {
        // Spawn and force scales: no model, a scaled world-space model, a scaled local-space model
        for (const glm::vec2 scales : { glm::vec2 { 1.0f, 1.0f }, glm::vec2 { 2.5f, 1.0f }, glm::vec2 { 2.5f, 2.5f } })
        {
          Description d = cases[c];
          d.facing = facing;

          const float bound = vke::particleMaxHalfExtent(d, scales.x, scales.y);
          const float reach = farthestCorner(d, scales.x, scales.y, rng);
          const std::string name = "facing " + std::to_string(static_cast<int>(facing)) + " scales " +
                                   std::to_string(scales.x) + ", " + std::to_string(scales.y);

          check(reach <= bound * (1.0f + TOLERANCE), label(d, c, "corners stay within the half extent, " + name));
          check(reach >= bound * (1.0f - TOLERANCE), label(d, c, "the half extent is reached, " + name));
        }
      }
    }
  }

  AABB box(const float low,
           const float high)
  {
    return { glm::vec3(low), glm::vec3(high) };
  }

  void testHistoryRecording()
  {
    vke::ParticleSpawnHistory history;

    check(history.size() == 0 && history.bounds().isEmpty() && history.speedScale() == 1.0f,
          "a new history is empty");

    history.record(1.0, box(0.0f, 1.0f));
    history.record(1.5, box(2.0f, 3.0f), 2.0f);
    history.record(3.0, box(2.0f, 3.0f), 2.0f);

    check(history.size() == 2, "the same box as the newest only raises its time");
    check(history.speedScale() == 2.0f, "the history's speed scale is the largest");

    history.record(3.6, box(5.0f, 6.0f));
    history.expire(3.7, 1.0);

    check(history.size() == 2, "a raised time keeps its box past an older one's expiry");
    check(contains(history.bounds(), box(2.0f, 6.0f)) && !contains(history.bounds(), glm::vec3(0.5f)),
          "expiry drops the old box from the union");

    history.clear();

    check(history.size() == 0 && history.bounds().isEmpty(), "clear empties the history");
  }

  void testHistoryExpiry()
  {
    vke::ParticleSpawnHistory history;

    history.record(1.0, box(0.0f, 1.0f));
    history.record(2.0, box(2.0f, 3.0f));
    history.record(3.0, box(4.0f, 5.0f));
    history.expire(3.0, 1.5);

    check(history.size() == 2 && !contains(history.bounds(), glm::vec3(0.5f)),
          "expiry drops the boxes older than maxAge");

    history.expire(100.0, 1.0);

    check(history.size() == 1 && contains(history.bounds(), box(4.0f, 5.0f)) &&
          !contains(history.bounds(), glm::vec3(2.5f)), "expiry keeps the newest box however old");
  }

  void testHistoryMerge()
  {
    vke::ParticleSpawnHistory history;
    std::vector<AABB> recorded;

    for (int i = 0; i < 40; ++i)
    {
      const auto at = static_cast<float>(i);

      recorded.push_back({ glm::vec3(at, 0.0f, 0.0f), glm::vec3(at + 0.5f, 1.0f, 1.0f) });
      history.record(static_cast<double>(i + 1), recorded.back());
    }

    bool superset = true;

    for (const AABB& each : recorded)
    {
      superset = superset && contains(history.bounds(), each);
    }

    check(history.size() == vke::ParticleSpawnHistory::CAPACITY, "past the capacity the oldest boxes merge");
    check(superset, "the merged history holds every recorded box");

    history.expire(40.0, 5.0);

    bool recent = true;

    for (size_t i = 35; i < recorded.size(); ++i)
    {
      recent = recent && contains(history.bounds(), recorded[i]);
    }

    check(recent, "after expiry the history still holds every box recorded within maxAge");
  }

  // One particle of a system: its quads stay within the bounds (a local-space system draws through drawModel)
  bool quadsStayInside(const Description& d,
                       const AABB& bounds,
                       const glm::mat4& spawnModel,
                       const glm::mat4& drawModel,
                       Rng& rng)
  {
    const bool local = d.space == vke::ParticleSimulationSpace::local;
    const glm::mat4& spawn = local ? glm::mat4(1.0f) : spawnModel;
    const glm::vec3 position = glm::vec3(spawn * glm::vec4(samplePosition(d.shape, rng), 1.0f));
    const glm::vec3 velocity = glm::mat3(spawn) * (rng.unit() * rng.range(d.speed.min, d.speed.max));
    const std::array<glm::vec2, 4> corners { glm::vec2 { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    bool inside = true;

    simulateParticle(d, rng, position, velocity, [&](const vke::ParticleMotion& motion)
    {
      const float t = std::clamp(motion.age / motion.lifetime, 0.0f, 1.0f);
      const float size = rng.range(d.size.min, d.size.max) * vke::evaluateParticleCurve(d.sizeOverLife, t);
      const glm::vec3 center = glm::vec3(drawModel * glm::vec4(motion.position, 1.0f));
      const glm::vec3 drawn = glm::mat3(drawModel) *
                              (motion.velocity * vke::evaluateParticleCurve(d.speedOverLife, t));
      const float rotation = rng.range(0.0f, 2.0f * PI);

      inside = inside && contains(bounds, center);

      for (const glm::vec2& corner : corners)
      {
        inside = inside && contains(bounds, vke::particleCornerViewPosition(glm::mat4(1.0f), center, drawn, size,
                                                                            rotation, static_cast<uint32_t>(d.facing),
                                                                            d.velocityStretch, corner));
      }
    });

    return inside;
  }

  void testLocalWorldBounds()
  {
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), { 3.0f, -2.0f, 5.0f }) *
                            glm::rotate(glm::mat4(1.0f), 0.7f, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f))) *
                            glm::scale(glm::mat4(1.0f), { 2.0f, 0.5f, 1.5f });
    std::vector<Description> cases = makeCases();
    Rng rng(41);

    for (size_t c = 0; c < cases.size(); ++c)
    {
      Description& d = cases[c];
      d.space = vke::ParticleSimulationSpace::local;

      const AABB bounds = vke::particleWorldBounds(d, model);
      bool inside = true;

      for (int i = 0; i < PARTICLES; ++i)
      {
        inside = inside && quadsStayInside(d, bounds, model, model, rng);
      }

      check(inside, label(d, c, "local-space bounds hold the particles and their quads"));
    }
  }

  void testWorldSpaceBounds()
  {
    std::vector<Description> cases = makeCases();
    Rng rng(59);

    for (size_t c = 0; c < cases.size(); ++c)
    {
      Description& d = cases[c];
      d.space = vke::ParticleSimulationSpace::world;

      std::vector<glm::mat4> models;
      vke::ParticleSpawnHistory history;

      for (int step = 0; step < 20; ++step)
      {
        const glm::mat4 model = glm::translate(glm::mat4(1.0f), { 5.0f * static_cast<float>(step), 1.0f, -2.0f }) *
                                glm::scale(glm::mat4(1.0f), glm::vec3(1.0f + 0.1f * static_cast<float>(step)));

        models.push_back(model);
        history.record(0.1 * (step + 1), vke::transformAABB(vke::particleSpawnBounds(d.shape), model),
                       vke::particleModelScale(model));
      }

      const AABB bounds = vke::particleWorldBounds(d, history);
      bool inside = true;

      for (int i = 0; i < PARTICLES; ++i)
      {
        inside = inside && quadsStayInside(d, bounds, models[static_cast<size_t>(i) % models.size()],
                                           glm::mat4(1.0f), rng);
      }

      check(inside, label(d, c, "world-space bounds hold the particles and their quads"));
    }
  }

  void testModelScale()
  {
    const glm::mat4 model = glm::rotate(glm::mat4(1.0f), 0.9f, glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f))) *
                            glm::scale(glm::mat4(1.0f), { 3.0f, 1.0f, 2.0f });
    Rng rng(3);
    bool bounded = true;

    for (int i = 0; i < 200; ++i)
    {
      bounded = bounded && glm::length(glm::mat3(model) * rng.unit()) <=
                           vke::particleModelScale(model) * (1.0f + TOLERANCE);
    }

    check(bounded, "the model scale bounds how far the model stretches a vector");
    check(std::fabs(vke::particleModelScale(glm::scale(glm::mat4(1.0f), glm::vec3(2.0f))) - 2.0f) < 1e-5f,
          "a uniform scale is its own model scale");
  }

}

int main()
{
  testSpawnBounds();
  testCurveMaxima();
  testAcceleration();
  testTravelContainment();
  testHalfExtent();
  testHistoryRecording();
  testHistoryExpiry();
  testHistoryMerge();
  testLocalWorldBounds();
  testWorldSpaceBounds();
  testModelScale();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
