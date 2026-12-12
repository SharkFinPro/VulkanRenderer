#ifndef VKE_PARTICLEEMITTERCLOCK_H
#define VKE_PARTICLEEMITTERCLOCK_H

#include "ParticleEmitterDescription.h"

#include <cstdint>

namespace vke {
  // Decides how many particles an emitter emits per step; it holds no particles. Only the application advances it.
  class ParticleEmitterClock {
  public:
    // Validates (validateParticleEmitterDescription) and starts playing at time 0.
    explicit ParticleEmitterClock(const ParticleEmitterDescription& description);

    // Advances by seconds (finite and >= 0, else std::invalid_argument) and returns how many particles to emit
    // during this step: rate emission with the fraction carried to the next step, plus every burst whose time the
    // step crosses, saturating at the largest uint32_t (not capped at maxParticles, so a long step keeps its rate).
    // 0 seconds changes nothing and returns 0.
    [[nodiscard]] uint32_t advance(float seconds);

    // Emits again from the start of a cycle (time 0, no carried fraction) when stopped or when a non-looping emitter is
    // past its duration; does nothing while emitting.
    void play();
    // No new particles; live ones finish. Time keeps advancing.
    void stop();
    // Back to time 0, playing, with no carried fraction. Clearing live particles is the owner's job.
    void restart();

    // Validates, then keeps the current time: a looping emitter wraps it into the new duration, a non-looping one
    // keeps it (so it may now be past the end). The carried fraction is kept. Throws std::invalid_argument and
    // leaves the clock unchanged when the description is invalid. Bursts are judged against the kept time, so one
    // moved behind it waits for the next cycle and one moved ahead of it may fire again this cycle.
    void setDescription(const ParticleEmitterDescription& description);

    [[nodiscard]] const ParticleEmitterDescription& getDescription() const;
    [[nodiscard]] float getTime() const; // seconds into the current cycle
    [[nodiscard]] bool isPlaying() const;
    // Emitting: playing and, when not looping, time < duration.
    [[nodiscard]] bool isEmitting() const;
    // Not looping, past its duration and no live particles.
    [[nodiscard]] bool isFinished(uint32_t aliveCount) const;

  private:
    ParticleEmitterDescription m_description;
    double m_time = 0.0;
    double m_carry = 0.0; // fractional particles owed by the rate
    bool m_playing = true;

    // Burst particles a step from t0 of dt seconds crosses, and the part of the step the rate emits over
    [[nodiscard]] double loopingBursts(double t0, double dt, double& rateSeconds) const;
    [[nodiscard]] double oneShotBursts(double t0, double dt, double& rateSeconds) const;
  };
}

#endif
