// Headless checks of a particle system's packed parameters, its curve evaluation, ring spawning and frame history, the
// step's motion, noise, catch-up and space conversion, the exclusion volumes, and the shader constants and uniform block
// they mirror. No engine, no GPU: ctest runs this.
#include "components/assets/particleSystems/ParticleEmitterClock.h"
#include "components/assets/particleSystems/ParticleExclusion.h"
#include "components/assets/particleSystems/ParticleMotion.h"
#include "components/assets/particleSystems/ParticleParams.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <glm/vector_relational.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <regex>
#include <span>
#include <sstream>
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

  bool nearly(const glm::vec4& a,
              const glm::vec4& b)
  {
    return nearly(a.x, b.x) && nearly(a.y, b.y) && nearly(a.z, b.z) && nearly(a.w, b.w);
  }

  using vke::ParticleColorKey;
  using vke::ParticleCurveKey;
  using Description = vke::ParticleEmitterDescription;

  // The colors as given; one check packs them for the linear space
  vke::ParticleParams packForDisplay(const Description& description,
                                     const vke::ParticleStep& step,
                                     const glm::mat4& model,
                                     const uint32_t seed)
  {
    return vke::packParticleParams(description, step, model, seed, vke::LightingSpace::display);
  }

  Description makeDescription()
  {
    Description d;
    d.maxParticles = 500;
    d.duration = 2.0f;
    d.rate = 10.0f;
    d.lifetime = { 1.0f, 3.0f };
    d.speed = { 2.0f, 4.0f };
    d.size = { 0.1f, 0.3f };
    d.rotation = { -1.0f, 1.0f };
    d.angularVelocity = { 0.5f, 1.5f };
    d.drag = 0.25f;
    d.gravityMultiplier = 2.0f;
    d.constantForce = { 1.0f, 2.0f, 3.0f };
    d.shape.radius = 0.75f;
    d.shape.coneAngle = 0.5f;
    d.shape.boxSize = { 2.0f, 3.0f, 4.0f };

    return d;
  }

  void testPackedFields()
  {
    glm::mat4 model { 1.0f };
    model[3] = glm::vec4 { 5.0f, 6.0f, 7.0f, 1.0f };

    Description d = makeDescription();
    d.shape.type = vke::ParticleEmitterShape::cone;

    const vke::ParticleStep step { .seconds = 0.5f, .spawnWindow = 0.25f, .spawnCount = 9, .generation = 11,
                                   .clear = false };
    const vke::ParticleParams p = packForDisplay(d, step, model, 1234);

    check(p.model == model, "the model matrix is copied");
    check(nearly(p.lifetimeSpeed, { 1.0f, 3.0f, 2.0f, 4.0f }), "lifetime and speed ranges");
    check(nearly(p.sizeRotation, { 0.1f, 0.3f, -1.0f, 1.0f }), "size and rotation ranges");
    check(nearly(p.spinDragCone, { 0.5f, 1.5f, 0.25f, 0.5f }), "angular velocity, drag and cone angle");
    check(nearly(p.boxRadius, { 2.0f, 3.0f, 4.0f, 0.75f }), "box size and radius");
    check(nearly(p.timing, { 0.5f, 0.25f, 0.0f, 0.0f }), "seconds and spawn window");
    check(p.spawn == glm::uvec4(500, 9, 1234, 0), "capacity, spawn count and seed");
    check(p.options.x == 2 && p.options.z == 11, "the shape and the generation");
    check(nearly(p.forceGravity, { 1.0f, 2.0f, 3.0f, -2.0f * vke::PARTICLE_GRAVITY }),
          "constant force, and gravity as a downward y acceleration scaled by the multiplier");

    d.gravityMultiplier = -1.0f;
    check(nearly(packForDisplay(d, step, model, 0).forceGravity.w, vke::PARTICLE_GRAVITY),
          "a negative multiplier accelerates upward");
  }

  void testPackedKeys()
  {
    Description d = makeDescription();

    for (uint32_t i = 0; i < 5; ++i)
    {
      d.colorOverLife.push_back({ 0.1f * static_cast<float>(i), glm::vec4 { static_cast<float>(i) } });
    }

    d.sizeOverLife = { { 0.0f, 1.0f }, { 0.4f, 2.0f }, { 1.0f, 3.0f } };
    d.speedOverLife = { { 0.5f, 7.0f } };

    const vke::ParticleParams p = packForDisplay(d, {}, glm::mat4 { 1.0f }, 0);

    check(p.options.w == (5u | (3u << 8) | (1u << 16)), "key counts are packed 8 bits each");
    check(nearly(p.colorKeys[4], glm::vec4 { 4.0f }), "color keys are copied in order");
    check(nearly(p.colorTimes[0].z, 0.2f) && nearly(p.colorTimes[1].x, 0.4f), "color times are packed 4 per vec4");
    check(nearly(p.sizeValues[0].y, 2.0f) && nearly(p.sizeTimes[0].y, 0.4f), "size curve values and times");
    check(nearly(p.speedValues[0].x, 7.0f) && nearly(p.speedTimes[0].x, 0.5f), "speed curve values and times");

    d.colorOverLife = { { 0.0f, glm::vec4 { 0.5f, 1.0f, 0.0f, 0.5f } } };
    const vke::ParticleParams linear =
      vke::packParticleParams(d, {}, glm::mat4 { 1.0f }, 0, vke::LightingSpace::linear);
    check(nearly(linear.colorKeys[0], glm::vec4 { 0.21404f, 1.0f, 0.0f, 0.5f }),
          "color keys are decoded in linear, their alpha is not");

    d.colorOverLife.assign(12, ParticleColorKey {});
    check((packForDisplay(d, {}, glm::mat4 { 1.0f }, 0).options.w & 0xFFu) == 8, "counts clamp to 8");
  }

  void testPackedFlags()
  {
    struct Case {
      const char* name;
      uint32_t expected;
      bool surface;
      bool randomDirection;
      bool local;
      bool clear;
    };

    const Case cases[] {
      { "no flags", 0, false, false, false, false },
      { "surface only", vke::PARTICLE_FLAG_SURFACE_ONLY, true, false, false, false },
      { "random direction", vke::PARTICLE_FLAG_RANDOM_DIRECTION, false, true, false, false },
      { "local space", vke::PARTICLE_FLAG_LOCAL_SPACE, false, false, true, false },
      { "clear", vke::PARTICLE_FLAG_CLEAR, false, false, false, true },
      { "all flags", 15, true, true, true, true }, // each with the sorted flag of the alpha blended default
    };

    {
      const vke::ParticleStep convert { .convert = glm::mat4 { 2.0f } };
      const vke::ParticleParams params = packForDisplay(makeDescription(), convert, glm::mat4 { 1.0f }, 0);

      check(params.options.y == (vke::PARTICLE_FLAG_CONVERT_SPACE | vke::PARTICLE_FLAG_SORTED),
            "a conversion sets its flag");
      check(params.convert == glm::mat4 { 2.0f }, "a conversion packs its matrix");

      const vke::ParticleStep cleared { .clear = true, .convert = glm::mat4 { 2.0f } };

      check(packForDisplay(makeDescription(), cleared, glm::mat4 { 1.0f }, 0).options.y ==
            (vke::PARTICLE_FLAG_CLEAR | vke::PARTICLE_FLAG_SORTED), "a cleared step converts nothing");
      check(packForDisplay(makeDescription(), {}, glm::mat4 { 1.0f }, 0).convert == glm::mat4 { 1.0f },
            "no conversion packs identity");
    }

    for (const Case& c : cases)
    {
      Description d = makeDescription();
      d.shape.surfaceOnly = c.surface;
      d.shape.randomDirection = c.randomDirection;
      d.space = c.local ? vke::ParticleSimulationSpace::local : vke::ParticleSimulationSpace::world;

      const vke::ParticleStep step { .clear = c.clear };

      check(packForDisplay(d, step, glm::mat4 { 1.0f }, 0).options.y == (c.expected | vke::PARTICLE_FLAG_SORTED),
            c.name);
    }
  }

  void testPackedSortFlag()
  {
    Description d = makeDescription();
    const glm::mat4 model { 1.0f };

    check((packForDisplay(d, {}, model, 0).options.y & vke::PARTICLE_FLAG_SORTED) != 0,
          "an alpha blended system sets the sorted flag");

    d.blend = vke::ParticleBlend::additive;

    check((packForDisplay(d, {}, model, 0).options.y & vke::PARTICLE_FLAG_SORTED) == 0,
          "an additive system leaves it off");
  }

  void testPackedSprite()
  {
    Description d = makeDescription();
    d.flipbook = { .rows = 3, .columns = 5, .frameRate = 12.0f };

    const glm::mat4 model { 1.0f };

    check(nearly(packForDisplay(d, {}, model, 0).sprite, { 5.0f, 3.0f, 12.0f, 0.0f }),
          "the flipbook packs columns, rows and frame rate");
    check((packForDisplay(d, {}, model, 0).options.y & vke::PARTICLE_FLAG_TEXTURED) == 0,
          "no texture leaves the textured flag off");

    // Only the pointer's nullness is read, so a pointer that is never dereferenced stands in for a texture
    d.texture = std::shared_ptr<vke::Texture2D>(reinterpret_cast<vke::Texture2D*>(alignof(std::max_align_t)),
                                                [](vke::Texture2D*) {});

    check(packForDisplay(d, {}, model, 0).options.y ==
          (vke::PARTICLE_FLAG_TEXTURED | vke::PARTICLE_FLAG_SORTED),
          "a texture sets the textured flag");
  }

  void testFlipbookOverLife()
  {
    struct Case {
      const char* name;
      uint32_t count;
      float age;
      float lifetime;
      uint32_t expected;
    };

    const Case cases[] {
      { "frame 0 at birth", 4, 0.0f, 2.0f, 0 },
      { "just before a quarter", 4, 0.49f, 2.0f, 0 },
      { "a quarter of the life starts frame 1", 4, 0.5f, 2.0f, 1 },
      { "half of the life starts frame 2", 4, 1.0f, 2.0f, 2 },
      { "three quarters starts frame 3", 4, 1.5f, 2.0f, 3 },
      { "the end of the life is the last frame", 4, 2.0f, 2.0f, 3 },
      { "an age past the lifetime clamps", 4, 9.0f, 2.0f, 3 },
      { "a negative age is frame 0", 4, -1.0f, 2.0f, 0 },
      { "no lifetime is frame 0", 4, 1.0f, 0.0f, 0 },
      { "a single frame is frame 0", 1, 1.5f, 2.0f, 0 },
      { "no frames is frame 0", 0, 1.5f, 2.0f, 0 },
    };

    for (const Case& c : cases)
    {
      check(vke::particleFlipbookFrame(c.count, 0.0f, c.age, c.lifetime) == c.expected, c.name);
    }
  }

  void testFlipbookAtRate()
  {
    struct Case {
      const char* name;
      float age;
      uint32_t expected;
    };

    const Case cases[] {
      { "frame 0 at birth", 0.0f, 0 },
      { "frame 0 until 1 / rate", 0.05f, 0 },
      { "frame 1 after 1 / rate", 0.15f, 1 },
      { "the last frame before the loop", 0.35f, 3 },
      { "a full cycle loops to frame 0", 0.45f, 0 },
      { "later cycles keep looping", 0.75f, 3 },
      { "a negative age is frame 0", -0.3f, 0 },
    };

    for (const Case& c : cases)
    {
      check(vke::particleFlipbookFrame(4, 10.0f, c.age, 1.0f) == c.expected, c.name);
    }

    check(vke::particleFlipbookFrame(1, 10.0f, 0.5f, 1.0f) == 0, "a single frame at a rate is frame 0");
    check(vke::particleFlipbookFrame(4, 10.0f, 0.15f, 0.0f) == 1, "a frame rate ignores the lifetime");
  }

  void testSpriteUv()
  {
    struct Case {
      const char* name;
      glm::vec2 corner;
      uint32_t frame;
      glm::vec2 expected;
    };

    // 4 columns, 2 rows: frame 7 is the last column of the second row
    const Case cases[] {
      { "frame 0, top left", { -1.0f, 1.0f }, 0, { 0.0f, 0.0f } },
      { "frame 0, top right", { 1.0f, 1.0f }, 0, { 0.25f, 0.0f } },
      { "frame 0, bottom left", { -1.0f, -1.0f }, 0, { 0.0f, 0.5f } },
      { "frame 0, bottom right", { 1.0f, -1.0f }, 0, { 0.25f, 0.5f } },
      { "frame 7, top left", { -1.0f, 1.0f }, 7, { 0.75f, 0.5f } },
      { "frame 7, top right", { 1.0f, 1.0f }, 7, { 1.0f, 0.5f } },
      { "frame 7, bottom left", { -1.0f, -1.0f }, 7, { 0.75f, 1.0f } },
      { "frame 7, bottom right", { 1.0f, -1.0f }, 7, { 1.0f, 1.0f } },
      { "frame 5, center", { 0.0f, 0.0f }, 5, { 0.375f, 0.75f } },
    };

    for (const Case& c : cases)
    {
      const glm::vec2 uv = vke::particleSpriteUv(c.corner, c.frame, 4, 2);

      check(nearly(uv.x, c.expected.x) && nearly(uv.y, c.expected.y), c.name);
    }
  }

  void testFlipbookCell()
  {
    struct Case {
      uint32_t frame;
      glm::vec4 expected;
    };

    // 4 columns, 2 rows
    const Case cases[] {
      { 0, { 0.0f, 0.0f, 0.25f, 0.5f } },
      { 3, { 0.75f, 0.0f, 1.0f, 0.5f } },
      { 5, { 0.25f, 0.5f, 0.5f, 1.0f } },
      { 7, { 0.75f, 0.5f, 1.0f, 1.0f } },
    };

    for (const Case& c : cases)
    {
      const glm::vec4 cell = vke::particleFlipbookCell(c.frame, 4, 2);
      const glm::vec2 low = vke::particleSpriteUv({ -1.0f, 1.0f }, c.frame, 4, 2);
      const glm::vec2 high = vke::particleSpriteUv({ 1.0f, -1.0f }, c.frame, 4, 2);

      check(cell == c.expected, "a flipbook cell is its frame's rectangle");
      check(low.x == cell.x && low.y == cell.y && high.x == cell.z && high.y == cell.w,
            "the sprite corners lie on the cell's edges");
    }
  }

  void testFlipbookMaxLod()
  {
    struct Case {
      const char* name;
      glm::vec2 size;
      uint32_t columns;
      uint32_t rows;
      float expected;
    };

    const Case cases[] {
      { "512 square in 4x4: a 128 texel cell", { 512.0f, 512.0f }, 4, 4, 6.0f },
      { "the smaller cell side counts", { 512.0f, 256.0f }, 4, 4, 5.0f },
      { "a 2 texel cell stays at level 0", { 64.0f, 64.0f }, 32, 32, 0.0f },
      { "a 12 texel cell rounds down", { 48.0f, 48.0f }, 4, 4, 2.0f },
      { "a 1 texel cell", { 4.0f, 4.0f }, 4, 4, 0.0f },
      { "a 250 texel cell (not a power of two)", { 1000.0f, 1000.0f }, 4, 4, 6.0f },
      { "a fractional cell counts whole texels", { 30.0f, 30.0f }, 4, 4, 1.0f },
    };

    for (const Case& c : cases)
    {
      check(vke::particleFlipbookMaxLod(c.size, c.columns, c.rows) == c.expected, c.name);
    }
  }

  void testMipLevelSize()
  {
    check(vke::particleMipLevelSize({ 256.0f, 64.0f }, 0) == glm::vec2(256.0f, 64.0f), "level 0 is the base size");
    check(vke::particleMipLevelSize({ 1000.0f, 3.0f }, 3) == glm::vec2(125.0f, 1.0f), "halved and floored, at least 1");
    check(vke::particleMipLevelSize({ 1000.0f, 1000.0f }, 6) == glm::vec2(15.0f), "1000 halved six times is 15");
  }

  void testFlipbookUv()
  {
    const glm::vec4 cell { 0.25f, 0.0f, 0.5f, 0.5f };
    const glm::vec2 size { 256.0f, 256.0f };
    const glm::vec2 inner = vke::particleFlipbookUv({ 0.3f, 0.2f }, cell, size);
    const glm::vec2 edge = vke::particleFlipbookUv({ 0.25f, 0.5f }, cell, size);
    const glm::vec2 coarse = vke::particleFlipbookUv({ 0.25f, 0.5f }, cell, vke::particleMipLevelSize(size, 2));
    const glm::vec2 npot = vke::particleFlipbookUv({ 0.25f, 0.5f }, cell, vke::particleMipLevelSize({ 1000.0f, 1000.0f }, 6));
    const glm::vec2 tiny = vke::particleFlipbookUv({ 0.3f, 0.2f }, cell, { 4.0f, 2.0f });

    check(nearly(inner.x, 0.3f) && nearly(inner.y, 0.2f), "an interior uv is unchanged at level 0");
    check(nearly(edge.x, 0.25f + 0.5f / 256.0f) && nearly(edge.y, 0.5f - 0.5f / 256.0f),
          "a uv on the cell edge moves in by half a texel");
    check(nearly(coarse.x, 0.25f + 2.0f / 256.0f) && nearly(coarse.y, 0.5f - 2.0f / 256.0f),
          "level 2 insets by half of its texel");
    check(nearly(npot.x, 0.25f + 0.5f / 15.0f), "level 6 of 1000 texels is 15 texels wide, not 15.625");
    check(nearly(tiny.x, 0.375f) && nearly(tiny.y, 0.25f), "a cell no wider than the margin gives its center");
  }

  // The raw corner uv of a sprite lies on the cell's edge, so its bilinear footprint at any level reaches into the
  // neighbor; the clamped uv must keep every tap's texel inside the cell.
  bool footprintInsideCell(const glm::vec2 uv,
                           const glm::vec4 cell,
                           const glm::vec2 size,
                           const float lod)
  {
    const float level = std::ceil(lod);
    const float scale = std::exp2(level);
    const glm::vec2 texels = size / scale;
    const glm::vec2 low = (uv - 0.5f / texels) * texels;
    const glm::vec2 high = (uv + 0.5f / texels) * texels;
    const glm::vec2 cellLow = glm::vec2(cell.x, cell.y) * texels;
    const glm::vec2 cellHigh = glm::vec2(cell.z, cell.w) * texels;
    const float slack = 1e-3f;

    const glm::vec2 firstTexel = glm::floor(low + slack);
    const glm::vec2 lastTexel = glm::floor(high - slack);

    return firstTexel.x >= cellLow.x - slack && firstTexel.y >= cellLow.y - slack &&
           lastTexel.x <= cellHigh.x - 1.0f + slack && lastTexel.y <= cellHigh.y - 1.0f + slack;
  }

  void testFlipbookNoBleed()
  {
    const glm::vec2 size { 256.0f, 256.0f };
    const float maxLod = vke::particleFlipbookMaxLod(size, 4, 4);
    check(maxLod == 5.0f, "a 64 texel cell is read down to level 5");
    const float lods[] { 0.0f, 0.5f, 1.0f, 2.7f, maxLod };
    const glm::vec2 corners[] { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
    bool inside = true;
    bool rawBleeds = false;

    for (uint32_t frame = 0; frame < 16; ++frame)
    {
      const glm::vec4 cell = vke::particleFlipbookCell(frame, 4, 4);

      for (const float lod : lods)
      {
        for (const glm::vec2 corner : corners)
        {
          const glm::vec2 uv = vke::particleSpriteUv(corner, frame, 4, 4);

          rawBleeds = rawBleeds || !footprintInsideCell(uv, cell, size, lod);
          const glm::vec2 levelSize = vke::particleMipLevelSize(size, static_cast<uint32_t>(std::ceil(lod)));

          inside = inside && footprintInsideCell(vke::particleFlipbookUv(uv, cell, levelSize), cell, size, lod);
        }
      }
    }

    check(rawBleeds, "the unclamped corner uv reaches the neighboring frames");
    check(inside, "a clamped flipbook uv never samples outside its cell");
  }

  bool near3(const glm::vec3& a,
             const glm::vec3& b,
             const float tolerance)
  {
    return glm::length(a - b) <= tolerance;
  }

  void testNoise()
  {
    bool inRange = true;
    bool smooth = true;
    float spread = 0.0f;

    for (int i = 0; i < 2000; ++i)
    {
      const glm::vec3 point { static_cast<float>(i) * 0.137f - 50.0f, static_cast<float>(i % 37) * 0.31f,
                              static_cast<float>(i % 11) * -0.73f };
      const glm::vec3 value = vke::particleNoise(point, 7);
      const glm::vec3 nearby = vke::particleNoise(point + glm::vec3 { 1e-3f }, 7);

      inRange = inRange && glm::all(glm::lessThanEqual(glm::abs(value), glm::vec3 { 1.0f }));
      smooth = smooth && near3(value, nearby, 0.02f);
      spread = std::max(spread, std::fabs(value.x));
    }

    check(inRange, "noise stays in [-1, 1]");
    check(smooth, "noise is continuous");
    check(spread > 0.5f, "noise spans its range");

    const glm::vec3 point { 3.3f, -1.7f, 0.4f };

    check(vke::particleNoise(point, 7) == vke::particleNoise(point, 7), "noise is a function of point and seed");
    check(vke::particleNoise(point, 7) != vke::particleNoise(point, 8), "the seed picks the field");

    const glm::vec3 channels = vke::particleNoise(point, 7);

    check(channels.x != channels.y && channels.y != channels.z, "each axis has its own channel");
    check(vke::particleNoise(point, 8).x != channels.y && vke::particleNoise(point, 9).x != channels.z,
          "neighboring seeds share no channel");

    const glm::vec3 far = vke::particleNoise(glm::vec3 { 1e30f, -1e30f, 3e12f }, 7);

    check(glm::all(glm::lessThanEqual(glm::abs(far), glm::vec3 { 1.0f })), "a point past the noise limit is clamped");
    check(vke::particleHash(0) == 129708002u, "the hash is the shader's pcg");
  }

  vke::ParticleMotion launched()
  {
    return { .position = { 1.0f, 2.0f, 3.0f }, .velocity = { 0.0f, 4.0f, 1.0f }, .lifetime = 10.0f };
  }

  void testMotionSteps()
  {
    const vke::ParticleForces still {};
    const vke::ParticleMotion moved = vke::advanceParticleMotion(still, launched(), 0.5f);

    check(near3(moved.position, { 1.0f, 4.0f, 3.5f }, 1e-6f) && moved.age == 0.5f, "no forces moves by velocity");

    const vke::ParticleForces dragged { .drag = 2.0f };

    check(near3(vke::advanceParticleMotion(dragged, launched(), 0.5f).velocity, launched().velocity * 0.5f, 1e-6f),
          "drag divides velocity by 1 + drag * dt");

    const std::array<ParticleCurveKey, 1> stopped { { { 0.0f, 0.0f } } };
    const vke::ParticleForces curved { .speedOverLife = stopped };

    check(vke::advanceParticleMotion(curved, launched(), 0.5f).position == launched().position,
          "a speed curve of 0 holds the particle");

    Description noisy = makeDescription();
    noisy.drag = 0.0f;
    noisy.gravityMultiplier = 0.0f;
    noisy.constantForce = glm::vec3 { 0.0f };
    noisy.noiseStrength = 3.0f;
    noisy.noiseFrequency = 0.5f;

    const vke::ParticleForces forces = vke::particleForces(noisy, 7);
    const glm::vec3 expected = 3.0f * vke::particleNoise(launched().position * 0.5f, 7);

    check(near3(vke::particleForceAt(forces, launched().position), expected, 1e-6f),
          "the noise force is strength * noise(position * frequency)");
  }

  void testCatchUp()
  {
    check(vke::particleCatchUpSteps(0.0f) == 0, "no age takes no catch-up step");
    check(vke::particleCatchUpSteps(std::nanf("")) == 0, "a NaN age takes no catch-up step");
    check(vke::particleCatchUpSteps(1.0f / 240.0f) == 1, "a short age takes one step");
    check(vke::particleCatchUpSteps(0.1f) == 12, "0.1 s takes 12 steps of 1/120 s");
    check(vke::particleCatchUpSteps(5.0f) == vke::PARTICLE_CATCH_UP_MAX_STEPS, "a long age takes the most steps");

    const vke::ParticleForces still {};

    check(near3(vke::catchUpParticleMotion(still, launched(), 0.25f).position, { 1.0f, 3.0f, 3.25f }, 1e-5f),
          "a catch-up with no forces moves by velocity * age");

    const vke::ParticleForces falling { .acceleration = { 0.0f, -10.0f, 0.0f } };
    const vke::ParticleMotion fallen = vke::catchUpParticleMotion(falling, launched(), 0.25f);

    check(std::fabs(fallen.position.y - (2.0f + 4.0f * 0.25f - 5.0f * 0.25f * 0.25f)) < 0.02f,
          "a catch-up under gravity is near the closed form");
    check(fallen.age == 0.25f, "a catch-up ends at the spawn's age");

    // A spawn caught up over 0.5 s lands near one stepped there frame by frame, with every force at work
    const std::array<ParticleCurveKey, 2> slowing { { { 0.0f, 1.0f }, { 1.0f, 0.2f } } };
    vke::ParticleForces all = falling;
    all.drag = 0.8f;
    all.noiseStrength = 2.0f;
    all.noiseFrequency = 0.7f;
    all.speedOverLife = slowing;

    vke::ParticleMotion framed = launched();

    for (int i = 0; i < 30; ++i)
    {
      framed = vke::advanceParticleMotion(all, framed, 1.0f / 60.0f);
    }

    const vke::ParticleMotion caught = vke::catchUpParticleMotion(all, launched(), 0.5f);

    check(near3(caught.position, framed.position, 0.02f) && near3(caught.velocity, framed.velocity, 0.05f),
          "a catch-up with drag, curve and noise matches frame steps");
  }

  void testSpaceConversion()
  {
    using Space = vke::ParticleSimulationSpace;

    const glm::mat4 model = glm::mat4 { glm::vec4 { 0.0f, 0.0f, -2.0f, 0.0f }, glm::vec4 { 0.0f, 2.0f, 0.0f, 0.0f },
                                        glm::vec4 { 2.0f, 0.0f, 0.0f, 0.0f }, glm::vec4 { 1.0f, 2.0f, 3.0f, 1.0f } };

    check(vke::particleSpaceConversion(Space::world, Space::world, model) == glm::mat4 { 1.0f },
          "the same space converts by identity");
    check(vke::particleSpaceConversion(Space::local, Space::world, model) == model, "local to world is the model");

    const std::optional<glm::mat4> toLocal = vke::particleSpaceConversion(Space::world, Space::local, model);
    const glm::vec4 world = model * glm::vec4 { 0.5f, -1.0f, 2.0f, 1.0f };

    check(toLocal && near3(glm::vec3 { *toLocal * world }, { 0.5f, -1.0f, 2.0f }, 1e-5f),
          "world to local is the model's inverse");
    check(!vke::particleSpaceConversion(Space::world, Space::local, glm::mat4 { 0.0f }),
          "a model without an inverse has no local space");
  }

  void testCurves()
  {
    check(nearly(vke::evaluateParticleCurve({}, 0.5f), 1.0f), "no curve keys give 1");

    const std::vector<ParticleCurveKey> one { { 0.5f, 3.0f } };
    check(nearly(vke::evaluateParticleCurve(one, 0.0f), 3.0f) && nearly(vke::evaluateParticleCurve(one, 1.0f), 3.0f),
          "one key holds everywhere");

    const std::vector<ParticleCurveKey> ramp { { 0.2f, 1.0f }, { 0.8f, 3.0f } };
    check(nearly(vke::evaluateParticleCurve(ramp, 0.1f), 1.0f), "before the first key is the first value");
    check(nearly(vke::evaluateParticleCurve(ramp, 0.5f), 2.0f), "between keys is linear");
    check(nearly(vke::evaluateParticleCurve(ramp, 0.9f), 3.0f), "after the last key is the last value");
    check(nearly(vke::evaluateParticleCurve(ramp, 0.2f), 1.0f) && nearly(vke::evaluateParticleCurve(ramp, 0.8f), 3.0f),
          "keys are exact at their times");

    const std::vector<ParticleCurveKey> step { { 0.0f, 0.0f }, { 0.5f, 1.0f }, { 0.5f, 5.0f }, { 1.0f, 5.0f } };
    check(nearly(vke::evaluateParticleCurve(step, 0.5f), 5.0f), "equal times take the later key at that time");
    check(nearly(vke::evaluateParticleCurve(step, 0.25f), 0.5f), "equal times leave the part before them alone");
    check(vke::evaluateParticleCurve(step, 0.4999f) < 1.0f, "just before equal times is still below the first key");
  }

  void testGradients()
  {
    check(nearly(vke::evaluateParticleGradient({}, 0.3f), glm::vec4 { 1.0f }), "no color keys give opaque white");

    const std::vector<ParticleColorKey> one { { 0.5f, { 1.0f, 0.0f, 0.0f, 0.5f } } };
    check(nearly(vke::evaluateParticleGradient(one, 0.9f), { 1.0f, 0.0f, 0.0f, 0.5f }), "one key holds everywhere");

    const std::vector<ParticleColorKey> ramp { { 0.0f, { 0.0f, 0.0f, 0.0f, 1.0f } }, { 1.0f, { 1.0f, 1.0f, 1.0f, 0.0f } } };
    check(nearly(vke::evaluateParticleGradient(ramp, 0.5f), { 0.5f, 0.5f, 0.5f, 0.5f }), "the midpoint blends all channels");
    check(nearly(vke::evaluateParticleGradient(ramp, -1.0f), ramp[0].color), "before the first key");
    check(nearly(vke::evaluateParticleGradient(ramp, 2.0f), ramp[1].color), "after the last key");

    const std::vector<ParticleColorKey> step { { 0.5f, glm::vec4 { 0.0f } }, { 0.5f, glm::vec4 { 1.0f } } };
    check(nearly(vke::evaluateParticleGradient(step, 0.5f), glm::vec4 { 1.0f }), "equal times take the later key");
  }

  void testLists()
  {
    check(vke::particleIndexCount(10) == 20, "a dead and an alive list of the capacity each");
    check(vke::particleIndexCount(vke::MAX_PARTICLE_CAPACITY) == 2ull * vke::MAX_PARTICLE_CAPACITY,
          "the largest capacity's lists do not overflow");
    check(vke::particleGroupCount(0) == 0, "no spawns dispatch no groups");

    const vke::ParticleCounters& reset = vke::PARTICLE_COUNTERS_RESET;
    check(reset.vertexCount == vke::PARTICLE_QUAD_VERTICES && reset.instanceCount == 0 && reset.firstVertex == 0 &&
          reset.firstInstance == 0, "a reset step draws one quad per live particle, none yet");
    check(reset.deadCount == 0 && reset.spawnTaken == 0, "a reset step has no listed dead slots or taken spawns");
  }

  bool spanIs(const vke::ParticleSpawnSpan& span,
              const uint32_t count,
              const float window)
  {
    return span.count == count && std::abs(span.window - window) < 1e-5f;
  }

  void testSpawnTrim()
  {
    check(spanIs(vke::trimParticleSpawns({ 500, 5.0f }, 1.0f, 1000), 100, 1.0f),
          "a prewarm keeps the youngest lifetime's worth at its rate");
    check(spanIs(vke::trimParticleSpawns({ 500, 5.0f }, 10.0f, 150), 150, 1.5f),
          "past the capacity the youngest that fit are kept at the same rate");
    check(spanIs(vke::trimParticleSpawns({ 10, 0.5f }, 2.0f, 100), 10, 0.5f), "a span that all fits is unchanged");
    check(spanIs(vke::trimParticleSpawns({ 3, 1.0f }, 0.5f, 100), 2, 2.0f / 3.0f),
          "a part spawn rounds up, so no particle that can be alive is lost");
    check(spanIs(vke::trimParticleSpawns({ 40, 0.0f }, 1.0f, 25), 25, 0.0f), "no window: only the capacity applies");
    check(spanIs(vke::trimParticleSpawns({ 0, 1.0f }, 1.0f, 25), 0, 1.0f), "no spawns");
    check(spanIs(vke::trimParticleSpawns({ UINT32_MAX, 10.0f }, 0.1f, vke::MAX_PARTICLE_CAPACITY),
                 vke::MAX_PARTICLE_CAPACITY, 10.0f * vke::MAX_PARTICLE_CAPACITY / UINT32_MAX),
          "a saturated count is cut to the capacity");
  }

  void testCounts()
  {
    check(vke::particleGroupCount(1) == 1, "one particle needs one group");
    check(vke::particleGroupCount(256) == 1, "a full group");
    check(vke::particleGroupCount(257) == 2, "one more than a group");
    check(vke::particleGroupCount(1000000) == 3907, "a million particles");
  }

  Description prewarmed(const float rate,
                        const float duration,
                        const float lifetime,
                        const std::vector<vke::ParticleBurst>& bursts = {})
  {
    Description d = makeDescription();
    d.looping = true;
    d.prewarm = true;
    d.rate = rate;
    d.duration = duration;
    d.lifetime = { lifetime * 0.5f, lifetime };
    d.bursts = bursts;

    return d;
  }

  void testPrewarm()
  {
    check(spanIs(vke::prewarmSpawns(prewarmed(10.0f, 1.0f, 17.0f), 0.0f), 170, 17.0f),
          "particles that outlive the duration fill their whole lifetime");
    check(spanIs(vke::prewarmSpawns(prewarmed(100.0f, 5.0f, 1.0f), 0.0f), 100, 1.0f),
          "a duration past the lifetime adds nothing");
    check(vke::prewarmSpawns(prewarmed(3.0f, 2.0f, 0.5f), 0.0f).count == 1, "a part spawn rounds down");

    const std::vector<vke::ParticleBurst> bursts { { 0.0f, 5 }, { 1.0f, 7 } };
    check(vke::prewarmSpawns(prewarmed(0.0f, 2.0f, 5.0f, bursts), 0.0f).count == 2 * 5 + 2 * 7,
          "each burst counts once per cycle the lifetime reaches back to");
    check(vke::prewarmSpawns(prewarmed(0.0f, 2.0f, 1.0f, bursts), 0.0f).count == 0, "one exactly a lifetime old is dead");
    check(spanIs(vke::prewarmSpawns(prewarmed(0.0f, 2.0f, 0.5f, bursts), 0.0f), 0, 0.0f),
          "bursts that have died out are left out, and nothing to spawn needs no window");

    const Description rare = prewarmed(0.0f, 10.0f, 5.0f, { { 1.0f, 500 } });
    check(vke::prewarmSpawns(rare, 1.0f).count == 0, "a burst due now has not fired");
    check(vke::prewarmSpawns(rare, 2.0f).count == 500, "this cycle's burst counts while it lives");
    check(vke::prewarmSpawns(rare, 6.0f).count == 0, "and no longer once it is a lifetime old");

    Description d = prewarmed(10.0f, 1.0f, 17.0f);
    d.maxParticles = 25;
    check(vke::prewarmSpawns(d, 0.0f).count == 170, "not capped at the capacity; the step trims it");
    check(vke::prewarmSpawns(prewarmed(4.0e9f, 1.0f, 10.0f), 0.0f).count == UINT32_MAX, "saturates");
  }

  // The clock, run for whole cycles and part of another, emits in its last lifetime what a prewarm there starts with
  void testPrewarmMatchesClock()
  {
    constexpr int stepsPerSecond = 64;

    for (const Description& d : { prewarmed(10.0f, 1.0f, 17.0f), prewarmed(100.0f, 5.0f, 1.0f),
                                  prewarmed(8.0f, 2.0f, 5.0f, { { 0.0f, 5 }, { 1.5f, 7 } }),
                                  prewarmed(0.0f, 4.0f, 3.0f, { { 0.5f, 11 }, { 2.0f, 13 } }) })
    {
      for (const float phase : { 0.0f, 0.375f, 0.75f })
      {
        vke::ParticleEmitterClock clock(d);
        const int steps = static_cast<int>(d.duration * (40.0f + phase) * stepsPerSecond);
        const int counted = static_cast<int>(d.lifetime.max * stepsPerSecond);
        uint32_t emitted = 0;

        for (int i = 0; i < steps; ++i)
        {
          const uint32_t spawns = clock.advance(1.0f / stepsPerSecond);
          emitted += i >= steps - counted ? spawns : 0;
        }

        check(vke::prewarmSpawns(d, clock.getTime()).count == emitted,
              "a prewarm holds what the running emitter would");
      }
    }
  }

  void testHistoryOrder()
  {
    vke::ParticleFrameHistory history(3);

    check(!history.beginSimulation(0, false).has_value(), "the first simulation has no earlier buffer");
    check(history.beginSimulation(1, false) == std::optional<uint32_t> { 0 }, "then the previous slot's");
    check(history.beginSimulation(2, false) == std::optional<uint32_t> { 1 }, "and the one before");
    check(history.beginSimulation(0, false) == std::optional<uint32_t> { 2 }, "wrapping around");

    vke::ParticleFrameHistory skipping(3);
    (void)skipping.beginSimulation(0, false);
    check(skipping.beginSimulation(2, false) == std::optional<uint32_t> { 0 }, "a skipped frame leaves the older slot the latest");

    vke::ParticleFrameHistory lone(3);
    (void)lone.beginSimulation(0, false);
    check(lone.beginSimulation(0, false) == std::optional<uint32_t> { 0 }, "after a full cycle skipped the slot reads itself");
  }

  void testHistoryOrderedReadbacks()
  {
    vke::ParticleFrameHistory history(2);

    check(!history.isCountSettled(), "nothing simulated is not settled");

    (void)history.beginSimulation(0, false);
    (void)history.beginSimulation(1, false);
    check(!history.isCountSettled(), "a simulated step is not settled until its readback is taken");

    check(history.takeReadback(1), "the newer step's readback is taken");
    check(history.isCountSettled(), "an older step left unread does not matter");
    check(!history.takeReadback(0), "and its readback, taken later, would go back in time");
  }

  // Simulates one frame the way ParticleSystem does: the slot's readback is taken, then the step begins in it.
  struct FrameLoop {
    explicit FrameLoop(const uint32_t frames)
      : history(frames), framesInFlight(frames)
    {}

    void step(const bool spawns)
    {
      const uint32_t slot = frame++ % framesInFlight;

      (void)history.takeReadback(slot);
      (void)history.beginSimulation(slot, spawns);
    }

    vke::ParticleFrameHistory history;
    uint32_t framesInFlight;
    uint32_t frame = 0;
  };

  // With the old rule (any step newer than the last taken readback is unread) this never settles for a system
  // submitted every frame, since the slot just begun always holds an unread step.
  void testSettlesWhileSubmittedEveryFrame()
  {
    for (const uint32_t frames : { 2u, 3u })
    {
      FrameLoop loop(frames);

      loop.step(true);
      loop.step(true);

      // The second spawning step's readback is taken when its slot comes round, frames steps later
      bool unsettledUntilThen = true;

      for (uint32_t i = 1; i < frames; ++i)
      {
        loop.step(false);
        unsettledUntilThen = unsettledUntilThen && !loop.history.isCountSettled();
      }

      check(unsettledUntilThen, "not settled while the last spawning step's readback is untaken");

      loop.step(false);
      check(loop.history.isCountSettled(), "settled frames in flight after the last spawning step");

      bool stays = true;

      for (int i = 0; i < 6; ++i)
      {
        loop.step(false);
        stays = stays && loop.history.isCountSettled();
      }

      check(stays, "and settled while steps without spawns go on");
    }
  }

  void testSpawnUnsettles()
  {
    FrameLoop loop(2);

    loop.step(true);
    loop.step(false);
    loop.step(false);
    check(loop.history.isCountSettled(), "settled after the spawning step's readback");

    loop.step(true);
    check(!loop.history.isCountSettled(), "a spawning step begun after a taken readback unsettles it");

    loop.step(false);
    loop.step(false);
    check(loop.history.isCountSettled(), "and it settles again once that step's readback is taken");
  }

  void testInvalidateUnsettles()
  {
    FrameLoop loop(2);

    loop.step(false);
    loop.step(false);
    loop.step(false);
    check(loop.history.isCountSettled(), "settled before a restart");

    loop.history.invalidate();
    check(!loop.history.isCountSettled(), "a restart unsettles");

    loop.step(false);
    loop.step(false);
    check(!loop.history.isCountSettled(), "and stays so until a step of the new epoch is read back");

    loop.step(false);
    check(loop.history.isCountSettled(), "then settles");
  }

  vke::ParticleDeviceLimits limits(const uint64_t range,
                                   const uint32_t groups,
                                   const uint64_t allocation = UINT64_MAX)
  {
    return { .maxStorageBufferRange = range, .maxComputeWorkGroupCountX = groups,
             .maxMemoryAllocationSize = allocation, .framesInFlight = 2 };
  }

  void testCapacityLimits()
  {
    constexpr uint64_t range = 128ull * 1024 * 1024;

    check(vke::findParticleCapacityProblem(1000, limits(range, 65535)).empty(),
          "a small capacity fits the minimum limits");
    check(!vke::findParticleCapacityProblem(static_cast<uint32_t>(range / vke::PARTICLE_BYTES + 1),
                                            limits(range, 65535)).empty(),
          "a capacity past the storage buffer range is refused");
    check(vke::findParticleCapacityProblem(static_cast<uint32_t>(range / vke::PARTICLE_BYTES),
                                           limits(range, 65535)).empty(),
          "a capacity exactly at the storage buffer range fits");
    check(!vke::findParticleCapacityProblem(256 * 101, limits(range, 100)).empty(),
          "more workgroups than allowed are refused");
    check(vke::findParticleCapacityProblem(256 * 100, limits(range, 100)).empty(), "exactly the allowed workgroups fit");

    // Two frames of 56 bytes a particle (48 particle, 8 index), a sort list of 1024 entries of 8 bytes and three slack
    // allowances each
    const uint64_t needed = vke::particleDeviceAllocationBytes(1000, 2);
    check(needed == 2 * (1000ull * 56 + 1024ull * 8 + 3 * vke::PARTICLE_BUFFER_ALIGNMENT_SLACK),
          "the allocation holds every frame's particles, lists and sort list");
    check(vke::findParticleCapacityProblem(1000, limits(range, 65535, needed)).empty(),
          "an allocation exactly at the device's limit fits");
    check(!vke::findParticleCapacityProblem(1000, limits(range, 65535, needed - 1)).empty(),
          "an allocation past the device's maxMemoryAllocationSize is refused");
    check(vke::particleGroupCount(vke::MAX_PARTICLE_CAPACITY) == 65535, "the largest capacity needs 65535 workgroups");
  }

  void testHistoryReadbacks()
  {
    vke::ParticleFrameHistory history(3);

    check(!history.takeReadback(0), "a slot never simulated has no readback");

    (void)history.beginSimulation(1, false);
    check(history.takeReadback(1), "a simulated slot has a readback");
    check(!history.takeReadback(1), "which is taken once");

    (void)history.beginSimulation(0, false);
    (void)history.beginSimulation(1, false);
    history.invalidate();
    check(!history.beginSimulation(2, false).has_value(), "invalidating forgets the latest buffer");
    check(!history.takeReadback(0) && !history.takeReadback(1), "and the readbacks of the earlier epoch");
    check(history.takeReadback(2), "but not the one of the new epoch");

    (void)history.beginSimulation(0, false);
    history.invalidate();
    (void)history.beginSimulation(1, false);
    check(!history.takeReadback(0) && history.takeReadback(1), "a slot simulated before a restart is not read after it");
  }

  void testPackedFacing()
  {
    struct Case {
      const char* name;
      vke::ParticleFacing facing;
      uint32_t mode;
    };

    const Case cases[] {
      { "camera facing", vke::ParticleFacing::camera, vke::PARTICLE_FACING_CAMERA },
      { "velocity facing", vke::ParticleFacing::velocity, vke::PARTICLE_FACING_VELOCITY },
      { "horizontal facing", vke::ParticleFacing::horizontal, vke::PARTICLE_FACING_HORIZONTAL },
    };

    for (const Case& c : cases)
    {
      Description d = makeDescription();
      d.facing = c.facing;
      d.velocityStretch = 0.25f;

      check(nearly(packForDisplay(d, {}, glm::mat4 { 1.0f }, 0).facing, { static_cast<float>(c.mode), 0.25f, 0.0f, 0.0f }),
            c.name);
    }

    check(vke::PARTICLE_FACING_CAMERA == static_cast<uint32_t>(vke::ParticleFacing::camera) &&
          vke::PARTICLE_FACING_VELOCITY == static_cast<uint32_t>(vke::ParticleFacing::velocity) &&
          vke::PARTICLE_FACING_HORIZONTAL == static_cast<uint32_t>(vke::ParticleFacing::horizontal),
          "the facing constants are the enum's values");
  }

  constexpr float HALF_PI = 1.57079632679f;
  constexpr float CORNER_SIZE = 0.8f;
  const glm::vec3 CORNER_CENTER { 1.0f, 0.5f, -2.0f };

  glm::mat4 tiltedView()
  {
    return glm::lookAt(glm::vec3 { 0.0f, 2.0f, 5.0f }, glm::vec3 { 0.0f }, glm::vec3 { 0.0f, 1.0f, 0.0f });
  }

  glm::vec3 cornerAt(const glm::mat4& view,
                     const glm::vec3& velocity,
                     const float rotation,
                     const uint32_t facing,
                     const glm::vec2 corner)
  {
    return vke::particleCornerViewPosition(view, CORNER_CENTER, velocity, CORNER_SIZE, rotation, facing, 0.5f, corner);
  }

  glm::vec3 viewCenterOf(const glm::mat4& view)
  {
    return glm::vec3(view * glm::vec4(CORNER_CENTER, 1.0f));
  }

  void testCameraCorners()
  {
    struct Case {
      const char* name;
      float rotation;
      glm::vec2 corner;
      glm::vec3 offset;
    };

    const float half = CORNER_SIZE * 0.5f;
    const Case cases[] {
      { "rotation 0 keeps the corner on the view x axis", 0.0f, { 1.0f, 0.0f }, { half, 0.0f, 0.0f } },
      { "rotation 0, top left corner", 0.0f, { -1.0f, 1.0f }, { -half, half, 0.0f } },
      { "a quarter turn moves the x corner to view y", HALF_PI, { 1.0f, 0.0f }, { 0.0f, half, 0.0f } },
      { "a quarter turn moves the y corner to view -x", HALF_PI, { 0.0f, 1.0f }, { -half, 0.0f, 0.0f } },
    };

    const glm::mat4 view = tiltedView();

    for (const Case& c : cases)
    {
      const glm::vec3 position = cornerAt(view, glm::vec3 { 0.0f }, c.rotation, vke::PARTICLE_FACING_CAMERA, c.corner);

      check(near3(position, viewCenterOf(view) + c.offset, 1e-4f), c.name);
    }

    check(near3(cornerAt(view, glm::vec3 { 3.0f }, 0.3f, 99, { 1.0f, 1.0f }),
                cornerAt(view, glm::vec3 { 3.0f }, 0.3f, vke::PARTICLE_FACING_CAMERA, { 1.0f, 1.0f }), 1e-6f),
          "an unknown facing mode is camera facing");
  }

  void testHorizontalCorners()
  {
    const glm::mat4 view = tiltedView();
    const glm::mat4 inverse = glm::inverse(view);
    const glm::vec2 corners[] { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f }, { 1.0f, 0.0f } };
    const float rotations[] { 0.0f, 0.7f, HALF_PI };
    bool flat = true;

    for (const float rotation : rotations)
    {
      for (const glm::vec2 corner : corners)
      {
        const glm::vec3 position = cornerAt(view, glm::vec3 { 1.0f, 2.0f, 3.0f }, rotation, vke::PARTICLE_FACING_HORIZONTAL, corner);
        const glm::vec3 world = glm::vec3(inverse * glm::vec4(position, 1.0f));

        flat = flat && std::fabs(world.y - CORNER_CENTER.y) < 1e-4f;
      }
    }

    check(flat, "horizontal corners keep the center's world height at any rotation");

    const auto world = [&](const float rotation) {
      const glm::vec3 position = cornerAt(view, glm::vec3 { 0.0f }, rotation, vke::PARTICLE_FACING_HORIZONTAL, { 1.0f, 0.0f });

      return glm::vec3(inverse * glm::vec4(position, 1.0f));
    };

    const float half = CORNER_SIZE * 0.5f;

    check(near3(world(0.0f), CORNER_CENTER + glm::vec3 { half, 0.0f, 0.0f }, 1e-4f), "horizontal corner (1, 0) lies along world x");
    check(near3(world(HALF_PI), CORNER_CENTER + glm::vec3 { 0.0f, 0.0f, half }, 1e-4f),
          "a quarter turn moves it to world z, about world y");
  }

  void testVelocityCorners()
  {
    const glm::mat4 view = tiltedView();
    const glm::vec3 viewCenter = viewCenterOf(view);
    const glm::mat3 toWorld = glm::transpose(glm::mat3(view));
    const float half = CORNER_SIZE * 0.5f;
    const float stretch = 0.5f; // cornerAt's

    for (const float speed : { 2.0f, 6.0f })
    {
      const glm::vec3 velocity = toWorld * glm::vec3 { speed, 0.0f, 0.0f };
      const float halfLength = 0.5f * (CORNER_SIZE + speed * stretch);

      const glm::vec3 lead = cornerAt(view, velocity, 0.9f, vke::PARTICLE_FACING_VELOCITY, { 0.0f, 1.0f });
      const glm::vec3 side = cornerAt(view, velocity, 0.9f, vke::PARTICLE_FACING_VELOCITY, { 1.0f, 0.0f });
      const glm::vec3 tail = cornerAt(view, velocity, 0.9f, vke::PARTICLE_FACING_VELOCITY, { 0.0f, -1.0f });

      check(near3(lead, viewCenter + glm::vec3 { halfLength, 0.0f, 0.0f }, 1e-4f), "the leading corner is half the length ahead");
      check(near3(tail, viewCenter - glm::vec3 { halfLength, 0.0f, 0.0f }, 1e-4f), "the trailing corner is half the length behind");
      check(near3(side, viewCenter + glm::vec3 { 0.0f, -half, 0.0f }, 1e-4f), "the side corner is half the width across");
    }

    check(glm::length(cornerAt(view, toWorld * glm::vec3 { 6.0f, 0.0f, 0.0f }, 0.0f, vke::PARTICLE_FACING_VELOCITY, { 0.0f, 1.0f }) - viewCenter) >
          glm::length(cornerAt(view, toWorld * glm::vec3 { 2.0f, 0.0f, 0.0f }, 0.0f, vke::PARTICLE_FACING_VELOCITY, { 0.0f, 1.0f }) - viewCenter),
          "a faster particle is longer");
  }

  void testVelocityFallbacks()
  {
    const glm::mat4 view = tiltedView();
    const glm::vec2 corner { 0.6f, -0.9f };
    const glm::vec3 camera = cornerAt(view, glm::vec3 { 0.0f }, 0.4f, vke::PARTICLE_FACING_CAMERA, corner);

    check(near3(cornerAt(view, glm::vec3 { 0.0f }, 0.4f, vke::PARTICLE_FACING_VELOCITY, corner), camera, 1e-6f),
          "velocity facing without motion is camera facing");

    // An unrotated view looking down -z: motion along it has no direction on the view plane
    const glm::mat4 straight = glm::translate(glm::mat4 { 1.0f }, glm::vec3 { 0.0f, 0.0f, -5.0f });
    const glm::vec3 along = cornerAt(straight, glm::vec3 { 0.0f, 0.0f, -3.0f }, 0.4f, vke::PARTICLE_FACING_VELOCITY, corner);

    check(near3(along, cornerAt(straight, glm::vec3 { 0.0f }, 0.4f, vke::PARTICLE_FACING_CAMERA, corner), 1e-6f),
          "velocity facing along the view direction is camera facing");
  }

  void testPackedExclusions()
  {
    const Description d = makeDescription();
    const glm::mat4 model { 1.0f };
    std::vector<glm::mat4> matrices;

    for (uint32_t i = 0; i < vke::MAX_PARTICLE_EXCLUSION_VOLUMES + 1; ++i)
    {
      matrices.push_back(glm::mat4 { static_cast<float>(i + 1) });
    }

    struct Case {
      const char* name;
      uint32_t given;
      uint32_t packed;
      size_t bytes;
    };

    const Case cases[] {
      { "no exclusion volumes", 0, 0, 592 },
      { "one exclusion volume", 1, 1, 656 },
      { "as many exclusion volumes as fit", 16, 16, 1616 },
      { "more exclusion volumes than fit are left out", 17, 16, 1616 },
    };

    for (const Case& c : cases)
    {
      const vke::ParticleStep step { .exclusions = std::span(matrices).first(c.given) };
      const vke::ParticleParams p = packForDisplay(d, step, model, 0);

      check(p.spawn.w == c.packed && vke::particleParamsBytes(p) == c.bytes, c.name);
      check(std::equal(p.exclusions, p.exclusions + c.packed, matrices.begin()), "their matrices are copied in order");
    }
  }

  void testExclusionValidation()
  {
    constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
    constexpr float INFINITE = std::numeric_limits<float>::infinity();

    const vke::ParticleExclusionVolume valid {
      .transform = glm::rotate(glm::translate(glm::mat4 { 1.0f }, { 1e5f, 2.0f, 3.0f }), 0.5f, { 0.0f, 1.0f, 0.0f }),
      .size = { 2.0f, 0.01f, 3.0f }
    };

    struct Case {
      const char* name;
      vke::ParticleExclusionVolume volume;
      const char* problem;
    };

    std::vector<Case> cases {
      { "a NaN transform", valid, "volumes[0].transform must be finite" },
      { "a projective transform", valid, "volumes[0].transform must be affine (last row 0, 0, 0, 1)" },
      { "a flat transform", valid, "volumes[0].transform must be invertible" },
      { "a zero size", valid, "volumes[0].size component 1 must be finite and greater than 0" },
      { "a negative size", valid, "volumes[0].size component 0 must be finite and greater than 0" },
      { "an infinite size", valid, "volumes[0].size component 2 must be finite and greater than 0" },
    };

    cases[0].volume.transform[3][0] = NOT_A_NUMBER;
    cases[1].volume.transform[0][3] = 1.0f;
    cases[2].volume.transform = glm::scale(glm::mat4 { 1.0f }, { 1.0f, 0.0f, 1.0f });
    cases[3].volume.size.y = 0.0f;
    cases[4].volume.size.x = -1.0f;
    cases[5].volume.size.z = INFINITE;

    check(vke::findParticleExclusionProblems({ &valid, 1 }).empty(), "a moved, rotated, thin box is valid");
    check(vke::findParticleExclusionProblems({}).empty(), "no volumes are valid");

    for (const Case& c : cases)
    {
      const std::vector<std::string> problems = vke::findParticleExclusionProblems({ &c.volume, 1 });

      check(problems.size() == 1 && problems[0] == c.problem, c.name);
    }

    const std::vector<vke::ParticleExclusionVolume> most(vke::MAX_PARTICLE_EXCLUSION_VOLUMES, valid);
    std::vector<vke::ParticleExclusionVolume> tooMany = most;
    tooMany.push_back(valid);

    check(vke::findParticleExclusionProblems(most).empty(), "the maximum number of volumes is valid");
    check(vke::findParticleExclusionProblems(tooMany).size() == 1, "one more is not");

    bool threw = false;

    try
    {
      vke::validateParticleExclusionVolumes(tooMany);
    }
    catch (const std::invalid_argument&)
    {
      threw = true;
    }

    check(threw, "validation throws std::invalid_argument");
  }

  glm::mat4 boxFromWorld(const vke::ParticleExclusionVolume& volume)
  {
    return glm::mat4(vke::particleExclusionFromWorld(volume));
  }

  void testExclusionPath()
  {
    struct Case {
      const char* name;
      glm::vec3 from;
      glm::vec3 to;
      bool enters;
    };

    // Against the unit box; a point is a segment of no length
    const Case cases[] {
      { "a point at the center", { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, true },
      { "a point on the +x face", { 0.5f, 0.0f, 0.0f }, { 0.5f, 0.0f, 0.0f }, true },
      { "a point on the -x face", { -0.5f, 0.1f, 0.0f }, { -0.5f, 0.1f, 0.0f }, true },
      { "a point on the +y face", { 0.0f, 0.5f, 0.0f }, { 0.0f, 0.5f, 0.0f }, true },
      { "a point on the -y face", { 0.0f, -0.5f, 0.0f }, { 0.0f, -0.5f, 0.0f }, true },
      { "a point on the +z face", { 0.0f, 0.0f, 0.5f }, { 0.0f, 0.0f, 0.5f }, true },
      { "a point on the -z face", { 0.0f, 0.0f, -0.5f }, { 0.0f, 0.0f, -0.5f }, true },
      { "a point past the +x face", { 0.501f, 0.0f, 0.0f }, { 0.501f, 0.0f, 0.0f }, false },
      { "a point past the -y face", { 0.0f, -0.501f, 0.0f }, { 0.0f, -0.501f, 0.0f }, false },
      { "a point past the +z face", { 0.0f, 0.0f, 0.501f }, { 0.0f, 0.0f, 0.501f }, false },
      { "a segment through the box", { -3.0f, 0.1f, 0.2f }, { 3.0f, 0.1f, 0.2f }, true },
      { "a segment falling through the box", { 0.2f, 5.0f, -0.2f }, { 0.2f, -5.0f, -0.2f }, true },
      { "a segment beside the box", { -3.0f, 0.6f, 0.0f }, { 3.0f, 0.6f, 0.0f }, false },
      { "a segment stopping short", { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.6f, 0.0f }, false },
      { "past the xy edge", { 0.7f, 0.4f, 0.0f }, { 0.4f, 0.7f, 0.0f }, false },
      { "past the yz edge", { 0.0f, 0.7f, 0.4f }, { 0.0f, 0.4f, 0.7f }, false },
      { "past the xz edge", { -0.4f, 0.0f, -0.7f }, { -0.7f, 0.0f, -0.4f }, false },
      { "past a corner", { 0.8f, 0.45f, 0.45f }, { 0.45f, 0.8f, 0.45f }, false },
      { "touching an edge", { 0.6f, 0.4f, 0.0f }, { 0.4f, 0.6f, 0.0f }, true },
    };

    for (const Case& c : cases)
    {
      check(vke::particlePathEntersExclusion(glm::mat4 { 1.0f }, c.from, c.to) == c.enters, c.name);
      check(vke::particlePathEntersExclusion(glm::mat4 { 1.0f }, c.to, c.from) == c.enters, c.name);
    }
  }

  void testExclusionTransforms()
  {
    const auto contains = [](const glm::mat4& box, const glm::vec3 point) {
      return vke::particlePathEntersExclusion(box, point, point);
    };

    const glm::vec3 center { 10.0f, 0.0f, 0.0f };
    const float diagonal = std::sqrt(0.5f);
    const glm::mat4 turned = glm::rotate(glm::translate(glm::mat4 { 1.0f }, center), glm::radians(45.0f),
                                         { 0.0f, 0.0f, 1.0f });
    const glm::mat4 rotated = boxFromWorld({ .transform = glm::scale(turned, { 2.0f, 1.0f, 1.0f }),
                                             .size = { 1.0f, 1.0f, 1.0f } });

    check(contains(rotated, center + 0.9f * glm::vec3(diagonal, diagonal, 0.0f)), "inside along a turned long axis");
    check(!contains(rotated, center + glm::vec3(0.9f, 0.0f, 0.0f)), "outside where only an axis-aligned box reaches");
    check(!contains(rotated, center + 1.1f * glm::vec3(diagonal, diagonal, 0.0f)), "outside past its scaled end");

    const glm::vec3 far(1e5f);
    const glm::mat4 distant = boxFromWorld({ .transform = glm::translate(glm::mat4 { 1.0f }, far), .size = { 1, 1, 1 } });

    check(contains(distant, far) && contains(distant, far + glm::vec3(0.4f, 0.0f, 0.0f)), "a far box holds its inside");
    check(!contains(distant, far + glm::vec3(0.6f, 0.0f, 0.0f)), "a far box does not hold what is past its face");

    const glm::mat4 farTurned = glm::rotate(glm::translate(glm::mat4 { 1.0f }, far), glm::radians(45.0f),
                                            { 0.0f, 0.0f, 1.0f });
    const glm::mat4 distantTurned = boxFromWorld({ .transform = farTurned, .size = { 4.0f, 2.0f, 2.0f } });

    check(contains(distantTurned, far + 1.9f * glm::vec3(diagonal, diagonal, 0.0f)), "inside a far turned box");
    check(!contains(distantTurned, far + 2.1f * glm::vec3(diagonal, diagonal, 0.0f)), "past a far turned box's end");

    // Too small for its matrix to be finite: it holds nothing rather than everything
    const glm::mat4 vanishing = boxFromWorld({ .size = { 1e-39f, 1.0f, 1.0f } });

    check(!contains(vanishing, { 50.0f, 0.0f, 0.0f }), "a vanishing box holds no distant point");
    check(!contains(glm::mat4 { 1.0f }, glm::vec3(std::numeric_limits<float>::quiet_NaN())), "nor any box a NaN");

    // A system in local space: the step takes its points through the model first
    const glm::mat4 model = glm::rotate(glm::translate(glm::mat4 { 1.0f }, { 0.0f, 5.0f, 0.0f }), glm::radians(90.0f),
                                        { 0.0f, 0.0f, 1.0f });
    const vke::ParticleExclusionVolume room { .size = { 1.0f, 1.0f, 1.0f } };
    const glm::mat4 local = glm::mat4(vke::particleExclusionFromWorld(room) * glm::dmat4(model));

    check(contains(local, { -5.0f, 0.0f, 0.0f }), "a local point the model takes into the box");
    check(!contains(local, { 0.0f, 0.0f, 0.0f }), "a local point the model takes away from it");
  }

  // Against dense sampling: a sample inside means the segment enters, and none near the box means it does not
  void testExclusionPathSampled()
  {
    constexpr int SEGMENTS = 4000;
    constexpr int SAMPLES = 1000; // at most 0.0052 apart

    std::mt19937 random(7);
    const auto coordinate = [&random] { return static_cast<float>(random() % 3001) * 0.001f - 1.5f; };
    int missed = 0;
    int invented = 0;
    int inside = 0;

    for (int i = 0; i < SEGMENTS; ++i)
    {
      const glm::vec3 from { coordinate(), coordinate(), coordinate() };
      const glm::vec3 to { coordinate(), coordinate(), coordinate() };
      float nearest = 10.0f; // the smallest largest coordinate of a sample

      for (int s = 0; s <= SAMPLES; ++s)
      {
        const glm::vec3 p = glm::abs(glm::mix(from, to, static_cast<float>(s) / SAMPLES));
        nearest = std::min(nearest, std::max({ p.x, p.y, p.z }));
      }

      const bool enters = vke::particlePathEntersExclusion(glm::mat4 { 1.0f }, from, to);
      inside += nearest < 0.4999f ? 1 : 0;
      missed += nearest < 0.4999f && !enters ? 1 : 0;
      invented += nearest > 0.51f && enters ? 1 : 0;
    }

    check(inside > 100 && inside < SEGMENTS - 100, "the sampled segments both enter and miss the box");
    check(missed == 0, "no segment with a sample inside is missed");
    check(invented == 0, "no segment clear of the box is reported");
  }

  void testExclusions()
  {
    testPackedExclusions();
    testExclusionValidation();
    testExclusionPath();
    testExclusionTransforms();
    testExclusionPathSampled();
  }

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
  }

  // The value of `#define name value`, without a trailing u; empty when it is not defined
  std::string defineValue(const std::string& text,
                          const std::string& name)
  {
    const std::regex pattern("#define\\s+" + name + "\\s+(\\w+?)u?\\s*(\\n|\\r|$)");
    std::smatch match;

    return std::regex_search(text, match, pattern) ? match[1].str() : std::string {};
  }

  // The dead key is hexadecimal, which defineValue's decimal comparison does not read
  void testSortDeadKey(const std::string& glsl)
  {
    std::smatch deadKey;
    const std::regex pattern("#define\\s+PARTICLE_SORT_DEAD_KEY\\s+(0x\\w+?)u?\\s*(\\n|\\r|$)");
    const bool found = std::regex_search(glsl, deadKey, pattern);

    check(found && std::stoul(deadKey[1].str(), nullptr, 16) == vke::PARTICLE_SORT_DEAD_KEY,
          "PARTICLE_SORT_DEAD_KEY");
  }

  void testShaderConstants(const std::string& glsl)
  {
    struct Define {
      const char* name;
      uint32_t value;
    };

    const Define defines[] {
      { "PARTICLE_MAX_KEYS", vke::MAX_PARTICLE_CURVE_KEYS },
      { "PARTICLE_MAX_EXCLUSIONS", vke::MAX_PARTICLE_EXCLUSION_VOLUMES },
      { "PARTICLE_GROUP_SIZE", vke::PARTICLE_GROUP_SIZE },
      { "PARTICLE_PASS_UPDATE", vke::PARTICLE_PASS_UPDATE },
      { "PARTICLE_PASS_SPAWN", vke::PARTICLE_PASS_SPAWN },
      { "PARTICLE_FLAG_CLEAR", vke::PARTICLE_FLAG_CLEAR },
      { "PARTICLE_FLAG_SURFACE_ONLY", vke::PARTICLE_FLAG_SURFACE_ONLY },
      { "PARTICLE_FLAG_RANDOM_DIRECTION", vke::PARTICLE_FLAG_RANDOM_DIRECTION },
      { "PARTICLE_FLAG_LOCAL_SPACE", vke::PARTICLE_FLAG_LOCAL_SPACE },
      { "PARTICLE_FLAG_CONVERT_SPACE", vke::PARTICLE_FLAG_CONVERT_SPACE },
      { "PARTICLE_FLAG_TEXTURED", vke::PARTICLE_FLAG_TEXTURED },
      { "PARTICLE_FLAG_SORTED", vke::PARTICLE_FLAG_SORTED },
      { "PARTICLE_SORT_MODE_BUILD", vke::PARTICLE_SORT_MODE_BUILD },
      { "PARTICLE_SORT_MODE_LOCAL", vke::PARTICLE_SORT_MODE_LOCAL },
      { "PARTICLE_SORT_MODE_GLOBAL", vke::PARTICLE_SORT_MODE_GLOBAL },
      { "PARTICLE_SORT_MODE_MERGE", vke::PARTICLE_SORT_MODE_MERGE },
      { "PARTICLE_SORT_BLOCK", vke::PARTICLE_SORT_BLOCK },
      { "PARTICLE_FACING_CAMERA", vke::PARTICLE_FACING_CAMERA },
      { "PARTICLE_FACING_VELOCITY", vke::PARTICLE_FACING_VELOCITY },
      { "PARTICLE_FACING_HORIZONTAL", vke::PARTICLE_FACING_HORIZONTAL },
      { "PARTICLE_CATCH_UP_MAX_STEPS", vke::PARTICLE_CATCH_UP_MAX_STEPS },
      { "PARTICLE_SHAPE_POINT", static_cast<uint32_t>(vke::ParticleEmitterShape::point) },
      { "PARTICLE_SHAPE_SPHERE", static_cast<uint32_t>(vke::ParticleEmitterShape::sphere) },
      { "PARTICLE_SHAPE_CONE", static_cast<uint32_t>(vke::ParticleEmitterShape::cone) },
      { "PARTICLE_SHAPE_BOX", static_cast<uint32_t>(vke::ParticleEmitterShape::box) },
    };

    for (const Define& define : defines)
    {
      check(defineValue(glsl, define.name) == std::to_string(define.value), define.name);
    }

    std::smatch rate;
    const bool rateFound = std::regex_search(glsl, rate, std::regex("#define\\s+PARTICLE_CATCH_UP_RATE\\s+([0-9.]+)"));

    check(rateFound && std::stof(rate[1].str()) == vke::PARTICLE_CATCH_UP_RATE, "PARTICLE_CATCH_UP_RATE");

    std::smatch limit;
    const bool limitFound = std::regex_search(glsl, limit, std::regex("#define\\s+PARTICLE_NOISE_LIMIT\\s+([0-9.e]+)"));

    check(limitFound && std::stof(limit[1].str()) == vke::PARTICLE_NOISE_LIMIT, "PARTICLE_NOISE_LIMIT");
  }

  // The members of the block or struct whose declaration ends in opening, in order
  std::vector<std::string> blockMembers(const std::string& glsl,
                                        const std::string& opening)
  {
    std::vector<std::string> names;

    const size_t open = glsl.find(opening);
    const size_t close = open == std::string::npos ? open : glsl.find('}', open);

    if (close == std::string::npos)
    {
      return names;
    }

    const std::string block = glsl.substr(open, close - open);
    const std::regex member("(\\w+)\\s*(?:\\[[^\\]]*\\])?\\s*;");

    for (std::sregex_iterator it(block.begin(), block.end(), member), end; it != end; ++it)
    {
      names.push_back((*it)[1].str());
    }

    return names;
  }

  void testShaderBlock(const std::string& glsl)
  {
    // The members of vke::ParticleParams, in declaration order
    const std::vector<std::string> expected {
      "model", "colorKeys", "colorTimes", "sizeValues", "sizeTimes", "speedValues", "speedTimes", "lifetimeSpeed",
      "sizeRotation", "spinDragCone", "forceGravity", "boxRadius", "timing", "spawn", "options", "noise", "convert", "sprite",
      "facing", "exclusions"
    };

    check(blockMembers(glsl, "uniform ParticleParams {") == expected,
          "the shader's ParticleParams block has the C++ struct's members in order");

    // The members of vke::ParticleCounters; the C++ array reserved[2] is two uints in GLSL
    const std::vector<std::string> counters {
      "vertexCount", "instanceCount", "firstVertex", "firstInstance", "deadCount", "spawnTaken", "reserved0",
      "reserved1"
    };

    check(blockMembers(glsl, "struct ParticleCounters {") == counters,
          "the shader's ParticleCounters has the C++ struct's members in order");
  }

}

int main()
{
  testPackedFields();
  testPackedKeys();
  testPackedFlags();
  testPackedSortFlag();
  testPackedSprite();
  testPackedFacing();
  testCameraCorners();
  testHorizontalCorners();
  testVelocityCorners();
  testVelocityFallbacks();
  testFlipbookOverLife();
  testFlipbookAtRate();
  testSpriteUv();
  testFlipbookCell();
  testFlipbookMaxLod();
  testMipLevelSize();
  testFlipbookUv();
  testFlipbookNoBleed();
  testCurves();
  testGradients();
  testNoise();
  testMotionSteps();
  testCatchUp();
  testSpaceConversion();
  testLists();
  testSpawnTrim();
  testCounts();
  testPrewarm();
  testPrewarmMatchesClock();
  testHistoryOrder();
  testHistoryReadbacks();
  testHistoryOrderedReadbacks();
  testSettlesWhileSubmittedEveryFrame();
  testSpawnUnsettles();
  testInvalidateUnsettles();
  testCapacityLimits();
  testExclusions();

  const std::string glsl = readFile(VKE_PARTICLE_PARAMS_GLSL);

  check(!glsl.empty(), "ParticleParams.glsl is readable");
  testShaderConstants(glsl);
  testSortDeadKey(glsl);
  testShaderBlock(glsl);

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
