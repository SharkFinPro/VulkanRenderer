#include "ParticleEmitterDescription.h"

#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace vke {
  namespace {
    constexpr float PI = 3.14159265358979f;

    bool finiteAtLeast(const float value,
                       const float lowest)
    {
      return std::isfinite(value) && value >= lowest;
    }

    void checkRange(std::vector<std::string>& problems,
                    const char* name,
                    const ParticleRange& range,
                    const float lowestMin,
                    const bool minExclusive,
                    const char* lowestText)
    {
      const std::string field = name;

      if (!std::isfinite(range.min) || !std::isfinite(range.max))
      {
        problems.push_back(field + " must be finite");
        return;
      }

      if (range.min > range.max)
      {
        problems.push_back(field + ".min must not exceed " + field + ".max");
      }

      if (minExclusive ? range.min <= lowestMin : range.min < lowestMin)
      {
        problems.push_back(field + ".min must be " + (minExclusive ? "greater than " : "at least ") + lowestText);
      }
    }

    // Shared by the three curves: size, ordering and the time of every key.
    template <typename Key>
    void checkKeys(std::vector<std::string>& problems,
                   const char* name,
                   const std::vector<Key>& keys)
    {
      const std::string field = name;

      if (keys.size() > MAX_PARTICLE_CURVE_KEYS)
      {
        problems.push_back(field + " has " + std::to_string(keys.size()) + " keys, more than the maximum of " +
                           std::to_string(MAX_PARTICLE_CURVE_KEYS));
      }

      for (size_t i = 0; i < keys.size(); ++i)
      {
        const float time = keys[i].time;

        if (!std::isfinite(time) || time < 0.0f || time > 1.0f)
        {
          problems.push_back(field + "[" + std::to_string(i) + "].time must be within 0 to 1");
        }
        else if (i > 0 && time < keys[i - 1].time)
        {
          problems.push_back(field + "[" + std::to_string(i) + "].time must not be less than the previous key's");
        }
      }
    }

    void checkEmission(std::vector<std::string>& problems,
                       const ParticleEmitterDescription& description)
    {
      if (description.maxParticles < 1 || description.maxParticles > MAX_PARTICLE_CAPACITY)
      {
        problems.push_back("maxParticles must be within 1 to " + std::to_string(MAX_PARTICLE_CAPACITY));
      }

      if (!std::isfinite(description.duration) || description.duration <= 0.0f)
      {
        problems.push_back("duration must be finite and greater than 0");
      }

      if (!finiteAtLeast(description.rate, 0.0f))
      {
        problems.push_back("rate must be finite and at least 0");
      }

      if (description.bursts.size() > MAX_PARTICLE_BURSTS)
      {
        problems.push_back("bursts has " + std::to_string(description.bursts.size()) +
                           " entries, more than the maximum of " + std::to_string(MAX_PARTICLE_BURSTS));
      }
    }

    void checkBursts(std::vector<std::string>& problems,
                     const ParticleEmitterDescription& description)
    {
      for (size_t i = 0; i < description.bursts.size(); ++i)
      {
        const ParticleBurst& burst = description.bursts[i];
        const std::string field = "bursts[" + std::to_string(i) + "]";

        if (!finiteAtLeast(burst.time, 0.0f) || !(burst.time < description.duration))
        {
          problems.push_back(field + ".time must be finite, at least 0 and less than duration");
        }

        if (burst.count < 1)
        {
          problems.push_back(field + ".count must be at least 1");
        }
      }
    }

    void checkShape(std::vector<std::string>& problems,
                    const ParticleEmitterDescription& description)
    {
      const ParticleShapeDescription& shape = description.shape;

      if (!finiteAtLeast(shape.radius, 0.0f))
      {
        problems.push_back("shape.radius must be finite and at least 0");
      }

      if (!finiteAtLeast(shape.coneAngle, 0.0f) || shape.coneAngle >= PI)
      {
        problems.push_back("shape.coneAngle must be finite, at least 0 and less than pi");
      }

      for (int i = 0; i < 3; ++i)
      {
        if (!finiteAtLeast(shape.boxSize[i], 0.0f))
        {
          problems.push_back("shape.boxSize component " + std::to_string(i) + " must be finite and at least 0");
        }
      }
    }

    void checkRanges(std::vector<std::string>& problems,
                     const ParticleEmitterDescription& description)
    {
      checkRange(problems, "lifetime", description.lifetime, 0.0f, true, "0");
      checkRange(problems, "speed", description.speed, 0.0f, false, "0");
      checkRange(problems, "size", description.size, 0.0f, false, "0");
      checkRange(problems, "rotation", description.rotation, -INFINITY, false, "");
      checkRange(problems, "angularVelocity", description.angularVelocity, -INFINITY, false, "");
    }

    void checkCurves(std::vector<std::string>& problems,
                     const ParticleEmitterDescription& description)
    {
      checkKeys(problems, "colorOverLife", description.colorOverLife);

      for (size_t i = 0; i < description.colorOverLife.size(); ++i)
      {
        const glm::vec4& color = description.colorOverLife[i].color;
        const std::string field = "colorOverLife[" + std::to_string(i) + "].color";

        for (int c = 0; c < 4; ++c)
        {
          if (!finiteAtLeast(color[c], 0.0f))
          {
            problems.push_back(field + " components must be finite and at least 0");
            break;
          }
        }

        if (color.a > 1.0f)
        {
          problems.push_back(field + " alpha must not exceed 1");
        }
      }

      checkKeys(problems, "sizeOverLife", description.sizeOverLife);

      for (size_t i = 0; i < description.sizeOverLife.size(); ++i)
      {
        if (!finiteAtLeast(description.sizeOverLife[i].value, 0.0f))
        {
          problems.push_back("sizeOverLife[" + std::to_string(i) + "].value must be finite and at least 0");
        }
      }

      checkKeys(problems, "speedOverLife", description.speedOverLife);

      for (size_t i = 0; i < description.speedOverLife.size(); ++i)
      {
        if (!finiteAtLeast(description.speedOverLife[i].value, 0.0f))
        {
          problems.push_back("speedOverLife[" + std::to_string(i) + "].value must be finite and at least 0");
        }
      }
    }

    void checkForces(std::vector<std::string>& problems,
                     const ParticleEmitterDescription& description)
    {
      if (!std::isfinite(description.gravityMultiplier))
      {
        problems.push_back("gravityMultiplier must be finite");
      }

      if (!finiteAtLeast(description.drag, 0.0f))
      {
        problems.push_back("drag must be finite and at least 0");
      }

      for (int i = 0; i < 3; ++i)
      {
        if (!std::isfinite(description.constantForce[i]))
        {
          problems.push_back("constantForce component " + std::to_string(i) + " must be finite");
        }
      }

      if (!finiteAtLeast(description.noiseStrength, 0.0f))
      {
        problems.push_back("noiseStrength must be finite and at least 0");
      }

      if (!finiteAtLeast(description.noiseFrequency, 0.0f))
      {
        problems.push_back("noiseFrequency must be finite and at least 0");
      }

      if (!finiteAtLeast(description.velocityStretch, 0.0f))
      {
        problems.push_back("velocityStretch must be finite and at least 0");
      }
    }

    void checkFlipbook(std::vector<std::string>& problems,
                       const ParticleEmitterDescription& description)
    {
      if (description.flipbook.rows < 1)
      {
        problems.push_back("flipbook.rows must be at least 1");
      }

      if (description.flipbook.columns < 1)
      {
        problems.push_back("flipbook.columns must be at least 1");
      }

      if (!finiteAtLeast(description.flipbook.frameRate, 0.0f))
      {
        problems.push_back("flipbook.frameRate must be finite and at least 0");
      }
    }
  }

  std::vector<std::string> findParticleEmitterProblems(const ParticleEmitterDescription& description)
  {
    std::vector<std::string> problems;

    checkEmission(problems, description);
    checkBursts(problems, description);
    checkShape(problems, description);
    checkRanges(problems, description);
    checkCurves(problems, description);
    checkForces(problems, description);
    checkFlipbook(problems, description);

    return problems;
  }

  void validateParticleEmitterDescription(const ParticleEmitterDescription& description)
  {
    const std::vector<std::string> problems = findParticleEmitterProblems(description);

    if (problems.empty())
    {
      return;
    }

    std::string message = "Invalid particle emitter description: ";

    for (size_t i = 0; i < problems.size(); ++i)
    {
      if (i > 0)
      {
        message += "; ";
      }

      message += problems[i];
    }

    throw std::invalid_argument(message);
  }
}
