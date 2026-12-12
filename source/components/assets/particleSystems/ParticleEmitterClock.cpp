#include "ParticleEmitterClock.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace vke {
  namespace {
    double wrapTime(const double time,
                    const double duration)
    {
      double wrapped = std::fmod(time, duration);

      if (wrapped < 0.0)
      {
        wrapped += duration;
      }

      return wrapped >= duration ? 0.0 : wrapped;
    }
  }

  ParticleEmitterClock::ParticleEmitterClock(const ParticleEmitterDescription& description)
    : m_description(description)
  {
    validateParticleEmitterDescription(m_description);
  }

  uint32_t ParticleEmitterClock::advance(const float seconds)
  {
    if (!std::isfinite(seconds) || seconds < 0.0f)
    {
      throw std::invalid_argument("ParticleEmitterClock::advance needs finite seconds of at least 0");
    }

    if (seconds == 0.0f)
    {
      return 0;
    }

    const double dt = seconds;
    const double t0 = m_time;

    m_time = m_description.looping ? wrapTime(t0 + dt, m_description.duration) : t0 + dt;

    if (!m_playing)
    {
      return 0;
    }

    // Counted in double and clamped before converting: a huge step or a tiny duration overflows any integer.
    double rateSeconds = 0.0;
    double total = m_description.looping ? loopingBursts(t0, dt, rateSeconds) : oneShotBursts(t0, dt, rateSeconds);

    if (rateSeconds > 0.0)
    {
      const double owed = static_cast<double>(m_description.rate) * rateSeconds + m_carry;
      // Float steps such as 0.01 sum to a hair under the exact count, so floor with a small absolute tolerance.
      const double whole = std::floor(owed + 1e-5);
      total += whole;
      m_carry = std::clamp(owed - whole, 0.0, 1.0);
    }

    // Saturating: the system keeps only the spawns that can be alive (trimParticleSpawns), at the rate they came in
    return static_cast<uint32_t>(std::min(total, static_cast<double>(std::numeric_limits<uint32_t>::max())));
  }

  double ParticleEmitterClock::loopingBursts(const double t0,
                                             const double dt,
                                             double& rateSeconds) const
  {
    const double duration = m_description.duration;
    double total = 0.0;

    for (const ParticleBurst& burst : m_description.bursts)
    {
      // Cycles k >= 0 with t0 <= time + k * duration < t0 + dt
      const double crossed = std::ceil((t0 + dt - burst.time) / duration) - std::ceil((t0 - burst.time) / duration);
      total += std::max(0.0, crossed) * burst.count;
    }

    rateSeconds = dt;
    return total;
  }

  double ParticleEmitterClock::oneShotBursts(const double t0,
                                             const double dt,
                                             double& rateSeconds) const
  {
    const double end = std::min(t0 + dt, static_cast<double>(m_description.duration));
    double total = 0.0;

    for (const ParticleBurst& burst : m_description.bursts)
    {
      if (t0 <= burst.time && burst.time < end)
      {
        total += burst.count;
      }
    }

    rateSeconds = std::max(0.0, end - t0);
    return total;
  }

  void ParticleEmitterClock::play()
  {
    if (!isEmitting())
    {
      m_playing = true;
      m_time = 0.0;
      m_carry = 0.0;
    }
  }

  void ParticleEmitterClock::stop()
  {
    m_playing = false;
  }

  void ParticleEmitterClock::restart()
  {
    m_time = 0.0;
    m_carry = 0.0;
    m_playing = true;
  }

  void ParticleEmitterClock::setDescription(const ParticleEmitterDescription& description)
  {
    validateParticleEmitterDescription(description);

    m_description = description;

    if (m_description.looping)
    {
      m_time = wrapTime(m_time, m_description.duration);
    }
  }

  const ParticleEmitterDescription& ParticleEmitterClock::getDescription() const
  {
    return m_description;
  }

  float ParticleEmitterClock::getTime() const
  {
    return static_cast<float>(m_time);
  }

  bool ParticleEmitterClock::isPlaying() const
  {
    return m_playing;
  }

  bool ParticleEmitterClock::isEmitting() const
  {
    return m_playing && (m_description.looping || m_time < m_description.duration);
  }

  bool ParticleEmitterClock::isFinished(const uint32_t aliveCount) const
  {
    return !m_description.looping && m_time >= m_description.duration && aliveCount == 0;
  }
}
